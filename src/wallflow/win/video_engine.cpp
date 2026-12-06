#include "wallflow/win/video_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <string>

#include "wallflow/win/desktop.hpp"
#include "wallflow/win/log.hpp"

namespace wallflow::win {

namespace {

// Catching up: how far ahead of the lead an uncovered output seeks first. If the exact seek
// takes longer than that (a 4K video far from a keyframe), it arrives late and tries again with
// twice the lead, up to kMaxCatchUpLead.
constexpr double kCatchUpLead = 0.5;
constexpr double kMaxCatchUpLead = 4.0;
// Late or early by at most this much counts as in step (a timer fires to about 15 ms).
constexpr double kInStep = 0.03;

// Seconds on a steady clock (never jumps when the PC's time is changed), for Rotation.
double now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::wstring name_of(const VideoSource& video) {
    return video.file.filename().wstring();
}

UINT to_ms(double seconds) {
    return static_cast<UINT>(std::max(1L, std::lround(seconds * 1000)));
}

}  // namespace

// --- Slot: the same call on every output

void VideoEngine::Slot::load(const VideoSource& source) {
    for (Output& out : outputs) {
        out.player->load(source.file, source.loop, true, source.compatible);
    }
    video = source;
}

void VideoEngine::Slot::rewind() {
    for (Output& out : outputs) {
        out.player->rewind();
    }
}

void VideoEngine::Slot::unload() {
    for (Output& out : outputs) {
        out.player->unload();
    }
    video.reset();
}

void VideoEngine::Slot::reveal() {
    for (Output& out : outputs) {
        out.window->reveal();
    }
}

void VideoEngine::Slot::hide() {
    for (Output& out : outputs) {
        out.window->hide();
    }
}

bool VideoEngine::Slot::ready() const {
    return std::all_of(outputs.begin(), outputs.end(),
                       [](const Output& out) { return out.player->ready(); });
}

bool VideoEngine::Slot::loaded() const {
    return std::all_of(outputs.begin(), outputs.end(),
                       [](const Output& out) { return out.player->loaded(); });
}

std::optional<std::string> VideoEngine::Slot::error() const {
    for (const Output& out : outputs) {
        if (out.player->last_error() && !out.player->ready()) {
            return out.player->last_error();
        }
    }
    return std::nullopt;
}

// --- Engine

VideoEngine::VideoEngine(HINSTANCE instance, HWND controller, UINT player_message,
                         UINT_PTR preload_timer, UINT_PTR sync_timer, std::size_t outputs)
    : controller_(controller),
      player_message_(player_message),
      preload_timer_(preload_timer),
      sync_timer_(sync_timer),
      outputs_(std::max<std::size_t>(1, outputs)),
      state_(outputs_) {
    for (Slot& slot : slots_) {
        slot.outputs.resize(outputs_);
        for (Output& out : slot.outputs) {
            out.window = std::make_unique<WallpaperWindow>(instance);
        }
    }
}

VideoEngine::~VideoEngine() {
    ::KillTimer(controller_, preload_timer_);
    ::KillTimer(controller_, sync_timer_);
}

std::optional<DesktopLayout> VideoEngine::attach(std::span<const Rect> areas) {
    std::optional<DesktopLayout> layout;
    for (Slot& slot : slots_) {
        for (std::size_t i = 0; i < outputs_ && i < areas.size(); ++i) {
            layout = slot.outputs[i].window->attach(areas[i]);
            if (!layout) {
                return std::nullopt;
            }
        }
    }
    return layout;
}

bool VideoEngine::placed_at(std::span<const Rect> areas) const {
    for (const Slot& slot : slots_) {
        for (std::size_t i = 0; i < outputs_; ++i) {
            if (i >= areas.size() || slot.outputs[i].window->screen_rect() != areas[i]) {
                return false;
            }
        }
    }
    return true;
}

HWND VideoEngine::parent() const {
    HWND parent = ::GetAncestor(slots_[0].outputs[0].window->hwnd(), GA_PARENT);
    return parent == ::GetDesktopWindow() ? nullptr : parent;  // not attached yet
}

bool VideoEngine::below_wallpaper_layer() const {
    for (const Slot& slot : slots_) {
        for (const Output& out : slot.outputs) {
            if (is_below_wallpaper_layer(out.window->hwnd())) {
                return true;
            }
        }
    }
    return false;
}

bool VideoEngine::alive() const noexcept {
    for (const Slot& slot : slots_) {
        for (const Output& out : slot.outputs) {
            if (!out.window->alive()) {
                return false;
            }
        }
    }
    return true;
}

std::size_t VideoEngine::lead() const {
    for (std::size_t i = 0; i < outputs_; ++i) {
        if (!state_[i].covered && state_[i].in_step) {
            return i;
        }
    }
    for (std::size_t i = 0; i < outputs_; ++i) {
        if (!state_[i].covered) {
            return i;
        }
    }
    return 0;
}

std::wstring VideoEngine::output_name(std::size_t i) const {
    return i < output_names_.size() ? output_names_[i] : L"output " + std::to_wstring(i + 1);
}

void VideoEngine::say(const std::wstring& text) const {
    log(label_.empty() ? text : label_ + text);
}

void VideoEngine::play(const VideoSource& first, bool paused, std::optional<double> interval,
                       NextVideo next, double first_delay) {
    // The wakeup runs on an mpv thread: it only posts a message, and the UI thread does the
    // work in on_player_message(). Capturing the HWND by value is safe: PostMessageW to a
    // window that no longer exists just fails.
    HWND controller = controller_;
    const UINT message = player_message_;
    for (Slot& slot : slots_) {
        for (Output& out : slot.outputs) {
            if (!out.player) {
                out.player = std::make_unique<MpvPlayer>(
                    out.window->hwnd(), [controller, message] {
                        ::PostMessageW(controller, message, 0, 0);
                    });
            }
        }
    }
    set_audio(muted_, volume_, audio_output_);
    paused_ = paused;
    playing_ = true;
    saving_ = Saving::Off;  // a new start replaces an unloaded video
    const bool wait = rotation_.wait_for_loop_end();
    rotation_ = Rotation(next ? interval : std::nullopt);
    rotation_.set_wait_for_loop_end(wait);
    next_ = std::move(next);
    rotation_.start_video(now(), paused, first_delay);
    // Every output loads paused; start_outputs() starts them together once all show their
    // first frame, so a group's monitors begin in step.
    shown().load(first);
    starting_ = true;
    for (OutputState& state : state_) {
        state.in_step = true;
        state.catch_up_at.reset();
    }
    say(L"playing " + name_of(first) +
        (first_delay > 0 ? std::format(L" (first switch {:.0f} s later)", first_delay)
                         : std::wstring()));
    // The waiting players stay empty until shortly before the loop end (arm_preload).
}

void VideoEngine::start_outputs() {
    for (std::size_t i = 0; i < outputs_; ++i) {
        OutputState& state = state_[i];
        state.catch_up_at.reset();
        // All players of the slot are at the same frame: they are in step while they move
        // together. A covered one stays paused while the others play, so it falls behind.
        const bool play = !paused_ && !state.covered;
        state.in_step = paused_ || !state.covered;
        shown().outputs[i].player->set_paused(!play);
    }
}

void VideoEngine::set_paused(bool paused) {
    if (!playing_ || paused == paused_) {
        return;
    }
    paused_ = paused;
    rotation_.set_paused(paused, now());
    if (paused) {
        for (std::size_t i = 0; i < outputs_; ++i) {
            shown().outputs[i].player->set_paused(true);
            if (state_[i].catch_up_at) {
                state_[i].catch_up_at.reset();  // the catch-up is off; it starts again on resume
                state_[i].in_step = false;
            }
        }
        // The timer counts wall-clock time, the loop only advances while playing: stop it and
        // start it again with the real time left on resume.
        ::KillTimer(controller_, preload_timer_);
        ::KillTimer(controller_, sync_timer_);
        timer_armed_ = false;
        return;
    }
    reload();  // if it was unloaded while paused: load it again
    if (starting_ || saving_ == Saving::Reloading) {
        return;  // start_outputs() / swap() start the players once their frames are ready
    }
    resume_outputs();
    if (!waiting().video && lead_player().ready()) {
        arm_preload();
    } else if (mid_loop_switch_ && !switch_now_) {
        // The next video is loaded and waits for its moment: count down the time left again.
        const double remaining = lead_player().remaining().value_or(0);
        const double length = lead_player().loop_length().value_or(0);
        if (const auto due = rotation_.switch_before_loop_end(now(), remaining, length)) {
            arm_switch(*due);
        } else {
            mid_loop_switch_ = false;  // now it falls on the loop end: the normal swap does it
        }
    }
}

void VideoEngine::resume_outputs() {
    // A covered output will not play now: it is out of step from here on.
    bool lead_found = false;
    for (std::size_t i = 0; i < outputs_; ++i) {
        if (state_[i].covered) {
            state_[i].in_step = false;
        } else if (state_[i].in_step) {
            lead_found = true;
        }
    }
    if (!lead_found) {
        // Every visible output fell behind at a different moment: the first one sets the pace.
        for (std::size_t i = 0; i < outputs_; ++i) {
            if (!state_[i].covered) {
                state_[i].in_step = true;
                break;
            }
        }
    }
    for (std::size_t i = 0; i < outputs_; ++i) {
        if (!state_[i].covered && state_[i].in_step) {
            shown().outputs[i].player->set_paused(false);
        }
    }
    for (std::size_t i = 0; i < outputs_; ++i) {
        if (!state_[i].covered && !state_[i].in_step) {
            catch_up(i);
        }
    }
}

void VideoEngine::set_covered(std::size_t output, bool covered) {
    if (output >= outputs_ || state_[output].covered == covered) {
        return;
    }
    OutputState& state = state_[output];
    state.covered = covered;
    if (!playing_ || starting_ || paused_) {
        return;  // start_outputs() / resume_outputs() apply it
    }
    if (covered) {
        shown().outputs[output].player->set_paused(true);
        state.in_step = false;
        state.catch_up_at.reset();
        return;
    }
    if (!state.in_step) {
        catch_up(output);
    }
}

bool VideoEngine::release() {
    if (!playing_ || gave_up_ || !shown().video || saving_ != Saving::Off) {
        return true;  // nothing loaded to free, or already done
    }
    if (!paused_ || starting_ || switch_now_) {
        return false;  // visible, or a first frame / a switch is still loading: later
    }
    // Hidden first: an unloaded player leaves its window empty. Behind it is the normal Windows
    // wallpaper, which is what shows when the monitor is uncovered, until the video is back.
    // (Not seamless. A still picture of the frame was tried: on an HDR display mpv draws the
    // video brighter than a normal picture, so the colours jumped at the swap; 2026-12-05.)
    for (Slot& slot : slots_) {
        slot.hide();
        for (Output& out : slot.outputs) {
            out.player->unload();  // frees the decoder and its frames, GPU memory included
        }
    }
    // A next video loaded for a coming switch is dropped too; the rotation clock (paused) still
    // knows when to switch, and plans it again once the video is back.
    waiting().video.reset();
    waiting_is_switch_ = false;
    mid_loop_switch_ = false;
    timer_is_switch_ = false;
    ::KillTimer(controller_, preload_timer_);
    ::KillTimer(controller_, sync_timer_);
    timer_armed_ = false;
    for (OutputState& state : state_) {
        state.catch_up_at.reset();
        state.catch_up_lead = 0;
    }
    saving_ = Saving::Released;
    say(L"memory saving: unloaded " + name_of(*shown().video));
    return true;
}

void VideoEngine::reload() {
    if (saving_ != Saving::Released) {
        return;
    }
    // Into the waiting (invisible) players, from the loop start; swap() reveals them once the
    // first frame is ready, like a loop restart.
    saving_ = Saving::Reloading;
    waiting().load(*shown().video);
    waiting_is_switch_ = false;
    switch_now_ = true;
    say(L"memory saving: loading " + name_of(*shown().video) + L" again");
}

void VideoEngine::catch_up(std::size_t i) {
    const std::size_t pace = lead();
    if (pace == i || state_[pace].covered) {
        return;
    }
    MpvPlayer& lead_p = *shown().outputs[pace].player;
    const std::optional<double> pos = lead_p.position();
    const std::optional<double> remaining = lead_p.remaining();
    double ahead = state_[i].catch_up_lead > 0 ? state_[i].catch_up_lead : kCatchUpLead;
    if (!pos || !remaining || *remaining < ahead + 0.5) {
        // Too close to the loop end: the next swap starts every output together anyway.
        state_[i].catch_up_at.reset();
        say(output_name(i) + L" waits for the loop end to get back in step");
        return;
    }
    state_[i].catch_up_lead = ahead;
    state_[i].catch_up_at = *pos + ahead;
    shown().outputs[i].player->seek(*pos + ahead);  // stays paused
}

void VideoEngine::finish_catch_ups() {
    ::KillTimer(controller_, sync_timer_);
    std::optional<double> next_check;
    for (std::size_t i = 0; i < outputs_; ++i) {
        OutputState& state = state_[i];
        MpvPlayer& player = *shown().outputs[i].player;
        if (!state.catch_up_at || !player.ready()) {
            continue;
        }
        const std::optional<double> pos = shown().outputs[lead()].player->position();
        if (!pos) {
            continue;
        }
        const double wait = *state.catch_up_at - *pos;
        if (wait > kInStep / 2) {
            next_check = next_check ? std::min(*next_check, wait) : wait;  // not yet: wait there
            continue;
        }
        if (-wait > kInStep && state.catch_up_lead < kMaxCatchUpLead) {
            // The seek took longer than the lead: the lead is already past. Try again further
            // ahead (bounded: at most 0.5 -> 1 -> 2 -> 4 s).
            say(output_name(i) + std::format(L" missed its catch-up point by {:.0f} ms, trying {:.1f} s ahead",
                                             -wait * 1000, state.catch_up_lead * 2));
            state.catch_up_lead *= 2;
            catch_up(i);
            continue;
        }
        player.set_paused(false);
        state.in_step = true;
        state.catch_up_at.reset();
        state.catch_up_lead = 0;
        say(output_name(i) + std::format(L" back in step ({:+.0f} ms)", -wait * 1000));
    }
    if (next_check) {
        ::SetTimer(controller_, sync_timer_, to_ms(*next_check), nullptr);
    }
}

void VideoEngine::on_sync_timer() {
    ::KillTimer(controller_, sync_timer_);
    if (playing_ && !paused_) {
        finish_catch_ups();
    }
}

void VideoEngine::set_audio(bool muted, int volume, std::optional<std::size_t> audio_output) {
    muted_ = muted;
    volume_ = volume;
    audio_output_ = audio_output;
    for (Slot& slot : slots_) {
        for (std::size_t i = 0; i < outputs_; ++i) {
            if (slot.outputs[i].player) {
                const bool silent = muted || audio_output != i;
                slot.outputs[i].player->set_audio(silent, volume);
            }
        }
    }
}

void VideoEngine::set_rotation(std::optional<double> interval, NextVideo next) {
    rotation_.set_interval(next ? interval : std::nullopt);
    next_ = std::move(next);
    failures_.retry();  // settings changed: worth trying again if loading had stopped
    replan();  // an on-time switch may now be earlier, later, or not happen at all
}

void VideoEngine::restart_clock(double first_delay) {
    if (!playing_) {
        return;
    }
    rotation_.start_video(now(), paused_, first_delay);
    replan();
}

void VideoEngine::retry() {
    if (!failures_.stopped()) {
        return;
    }
    failures_.retry();
    say(L"trying again after failed loads");
    replan();
}

void VideoEngine::set_wait_for_loop_end(bool wait) {
    if (wait == rotation_.wait_for_loop_end()) {
        return;
    }
    rotation_.set_wait_for_loop_end(wait);
    replan();
}

void VideoEngine::replan() {
    if (!playing_ || gave_up_ || paused_ || switch_now_ || starting_) {
        return;  // not playing, or resuming / starting plans anyway
    }
    if (mid_loop_switch_ && waiting().video) {
        // A next video is loaded for an on-time switch that may no longer apply: drop it.
        ::KillTimer(controller_, preload_timer_);
        timer_armed_ = false;
        mid_loop_switch_ = false;
        timer_is_switch_ = false;
        waiting_is_switch_ = false;
        waiting().unload();
    }
    if (!waiting().video && lead_player().ready()) {
        ::KillTimer(controller_, preload_timer_);
        timer_armed_ = false;
        arm_preload();
    }
}

void VideoEngine::arm_switch(double delay) {
    ::KillTimer(controller_, preload_timer_);
    timer_is_switch_ = true;
    ::SetTimer(controller_, preload_timer_, to_ms(delay), nullptr);
    timer_armed_ = true;
}

void VideoEngine::switch_now(const VideoSource& video, double clock_delay) {
    if (!playing_ || gave_up_) {
        return;
    }
    if (saving_ == Saving::Released) {
        // Nothing is loaded: this video is the one reload() brings back.
        shown().video = video;
        rotation_.start_video(now(), paused_, clock_delay);
        say(L"switched (while unloaded) to " + name_of(video));
        return;
    }

    ::KillTimer(controller_, preload_timer_);
    timer_armed_ = false;
    timer_is_switch_ = false;
    mid_loop_switch_ = false;
    waiting().load(video);
    waiting_is_switch_ = true;
    switch_now_ = true;
    switch_clock_delay_ = clock_delay;
    say(L"switching now to " + name_of(video));
}

bool VideoEngine::skip() {
    if (!playing_ || gave_up_ || !next_ || !shown().video) {
        return false;
    }
    if (waiting_is_switch_ && waiting().video) {
        // The next video is already in the waiting players: switch to it now instead of at its
        // planned moment. A click during a switch that is already under way lands here too.
        ::KillTimer(controller_, preload_timer_);
        timer_armed_ = false;
        timer_is_switch_ = false;
        mid_loop_switch_ = false;
        switch_now_ = true;
        say(L"next wallpaper: " + name_of(*waiting().video));
        if (waiting().ready() && !starting_) {
            swap();
        }
        return true;
    }
    const std::optional<VideoSource> next = next_();
    if (!next || *next == *shown().video) {
        return false;
    }
    switch_now(*next);
    return true;
}

std::optional<VideoSource> VideoEngine::current() const {
    return shown().video;
}

std::optional<VideoSource> VideoEngine::coming() const {
    return waiting_is_switch_ ? slots_[1 - shown_].video : std::nullopt;
}

void VideoEngine::on_player_message() {
    if (!playing_) {
        return;
    }
    for (Slot& slot : slots_) {
        for (Output& out : slot.outputs) {
            out.player->process_events();
        }
    }
    if (saving_ == Saving::Released) {
        return;  // events of the unloaded files: nothing to do until reload()
    }
    handle_errors();
    if (gave_up_) {
        return;
    }

    Slot& on = shown();
    if (starting_) {
        if (!on.ready()) {
            return;  // wait until every output shows its first frame
        }
        starting_ = false;
        on.reveal();
        start_outputs();
        say(L"first frame ready: wallpaper revealed");
    }
    if (!paused_) {
        finish_catch_ups();
    }
    MpvPlayer& pace = lead_player();
    if (pace.ready() && !waiting().video && !timer_armed_ && !paused_) {
        arm_preload();
    }
    if (switch_now_ && waiting().ready()) {
        swap();
        return;
    }
    if (pace.at_end()) {
        if (!waiting().video) {
            prepare_waiting();  // the preload did not happen in time: hold the last frame
        } else if (waiting().ready()) {
            swap();
        }
    }
}

void VideoEngine::on_preload_timer() {
    ::KillTimer(controller_, preload_timer_);  // Windows timers repeat; this one is one-shot
    timer_armed_ = false;
    if (!playing_ || gave_up_ || starting_ || saving_ != Saving::Off) {
        return;
    }
    if (timer_is_switch_) {
        // Time is up: swap in the preloaded next video now (or as soon as it is ready).
        timer_is_switch_ = false;
        switch_now_ = true;
        if (waiting().ready()) {
            swap();
        }
        return;
    }
    if (!waiting().video) {
        prepare_waiting();
    }
}

void VideoEngine::arm_preload() {
    const std::optional<double> remaining = lead_player().remaining();
    const std::optional<double> length = lead_player().loop_length();
    // Unknown length (some streams), or a loop too short to unload in between: load now.
    if (!remaining || !length || Rotation::keep_waiting_loaded(*length)) {
        prepare_waiting();
        return;
    }
    // Whichever comes first: the loop end, or the time to switch (on-time switching).
    const auto due = rotation_.switch_before_loop_end(now(), *remaining, *length);
    const double delay = Rotation::preload_delay(due.value_or(*remaining));
    if (delay <= 0) {
        prepare_waiting();
        return;
    }
    timer_is_switch_ = false;
    ::SetTimer(controller_, preload_timer_, to_ms(delay), nullptr);
    timer_armed_ = true;
}

void VideoEngine::prepare_waiting() {
    if (failures_.stopped()) {
        return;  // hold the last frame; retry() or a settings change starts loading again
    }
    Slot& on = shown();
    Slot& wait = waiting();
    const double remaining = lead_player().remaining().value_or(0);
    const double length = lead_player().loop_length().value_or(0);

    // On time: the switch comes before the loop end, so load the next video now and swap it
    // in when the time is up (a timer), in the middle of the loop.
    if (const auto due = rotation_.switch_before_loop_end(now(), remaining, length); due && next_) {
        if (const auto next = next_(); next && *next != *on.video) {
            wait.load(*next);
            waiting_is_switch_ = true;
            switch_clock_delay_ = 0;  // a rotation switch: a full interval
            mid_loop_switch_ = true;
            arm_switch(*due);
            say(L"preloading next video (on time): " + name_of(*next));
            return;
        }
        // Only one video: nothing to switch to. Count again from now and wait for the loop end.
        rotation_.start_video(now(), paused_);
        arm_preload();
        return;
    }

    // Paused time does not count towards the interval, so this decision, made a little before
    // the loop end, is the same one that would be made at the loop end.
    // The file on screen is gone (its loop start failed to load): switch whatever the time.
    std::optional<VideoSource> target;
    if (next_ && (failures_.must_switch() || rotation_.switch_at_loop_end(now(), remaining))) {
        target = next_();
    }
    waiting_is_switch_ = target.has_value() && *target != *on.video;  // one video: just loop
    switch_clock_delay_ = 0;  // a rotation switch (or a loop restart): a full interval
    if (!waiting_is_switch_) {
        if (failures_.must_switch()) {
            // Its loop cannot restart and there is no other video: hold its last frame.
            failures_.stop();
            say(L"the video on screen cannot be loaded again and there is no other: "
                L"holding its last frame");
            return;
        }
        target = on.video;
    }

    if (wait.video == target && wait.loaded()) {
        wait.rewind();  // already has this loop (short loops stay loaded): just seek
    } else {
        wait.load(*target);
    }
    say(waiting_is_switch_ ? L"preloading next video: " + name_of(*target)
                           : std::wstring(L"preloading the loop start"));
}

void VideoEngine::swap() {
    Slot& from = shown();
    Slot& to = waiting();
    // Order matters: start the waiting player, make it opaque, and only then make the old one
    // transparent. For an instant both are opaque (the one higher in z-order shows), never
    // neither. All outputs start together, so the group is in step again (a covered output
    // stays paused and is out of step until it is visible).
    for (std::size_t i = 0; i < outputs_; ++i) {
        OutputState& state = state_[i];
        const bool play = !paused_ && !state.covered;
        state.in_step = paused_ || !state.covered;
        state.catch_up_at.reset();
        state.catch_up_lead = 0;
        to.outputs[i].player->set_paused(!play);
        to.outputs[i].window->reveal();
        from.outputs[i].window->hide();
    }
    ::KillTimer(controller_, sync_timer_);
    shown_ = 1 - shown_;

    if (waiting_is_switch_) {
        rotation_.start_video(now(), paused_, switch_clock_delay_);
        failures_.switched();
        say(L"switched to " + name_of(*to.video));
    } else if (saving_ == Saving::Reloading) {
        say(L"memory saving: video back on screen");
    } else {
        say(L"loop restart");
    }
    waiting_is_switch_ = false;
    switch_now_ = false;
    switch_clock_delay_ = 0;
    mid_loop_switch_ = false;
    timer_is_switch_ = false;
    saving_ = Saving::Off;
    ::KillTimer(controller_, preload_timer_);  // e.g. a switch timer when the loop end came first
    timer_armed_ = false;

    // The old players are now the waiting ones. Free them, unless the new loop is too short.
    Slot& old = waiting();
    const std::optional<double> length = lead_player().loop_length();
    if (!length || Rotation::keep_waiting_loaded(*length)) {
        prepare_waiting();  // rewinds if it already holds the right loop
    } else {
        old.unload();
        if (!paused_) {
            arm_preload();
        }
    }
}

void VideoEngine::handle_errors() {
    Slot& on = shown();
    Slot& wait = waiting();

    // The first video (or the one after a failed one) could not be played.
    if (const auto error = on.error(); error && on.video) {
        say(L"cannot play " + name_of(*on.video) + L": " + to_wide(*error));
        std::optional<VideoSource> next;
        if (failures_.shown_failed() == LoadFailures::Next::LoadAgain && next_) {
            next = next_();
        }
        if (next && *next != *on.video) {
            on.load(*next);
            starting_ = true;  // starts together once loaded, like play()
            rotation_.start_video(now(), paused_);
            say(L"playing " + name_of(*next));
        } else {
            on.unload();
            gave_up_ = true;
            say(L"nothing playable: the normal wallpaper stays");
        }
        return;
    }

    // The waiting players failed to load: the next video (skip it), or the loop start of the
    // video on screen (its file was deleted: switch to another video). The shown ones keep
    // holding their last frame if the loop has already ended, so nothing visible goes wrong.
    if (const auto error = wait.error(); error && wait.video) {
        const bool was_loop_start = !waiting_is_switch_;
        say(L"cannot play " + name_of(*wait.video) +
            (was_loop_start ? L" again (deleted?), switching: " : L", skipping it: ") +
            to_wide(*error));
        wait.unload();
        switch_now_ = false;  // a forced switch to a broken file is dropped
        waiting_is_switch_ = false;
        if (failures_.waiting_failed(was_loop_start) == LoadFailures::Next::Stop) {
            // Load nothing more until the folder or the settings change (retry()). Before
            // v0.5.4 this retried at once, forever: a busy loop.
            say(L"too many failed loads in a row: holding the last frame until the folder or "
                L"the settings change");
            return;
        }
        prepare_waiting();
        if (saving_ == Saving::Reloading && waiting().video) {
            switch_now_ = true;  // coming back from memory saving: swap as soon as it is ready
        }
    }
}

}  // namespace wallflow::win
