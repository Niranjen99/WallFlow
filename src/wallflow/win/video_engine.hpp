#pragma once

#include <windows.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "wallflow/coverage.hpp"  // Rect
#include "wallflow/desktop_layout.hpp"
#include "wallflow/load_failures.hpp"
#include "wallflow/loop_range.hpp"
#include "wallflow/rotation.hpp"
#include "wallflow/win/mpv_player.hpp"
#include "wallflow/win/wallpaper_window.hpp"

namespace wallflow::win {

// One video and the part of it to loop.
struct VideoSource {
    std::filesystem::path file;
    LoopSetting loop;
    bool compatible = false;  // decode with Vulkan instead of DirectX (see MpvPlayer::load)

    friend bool operator==(const VideoSource&, const VideoSource&) = default;
};

// Plays one video on one or more monitors ("outputs"), in sync: a group of monitors with the
// same Video letter. Each output has its own window and player; they load, start and swap
// together.
//
// Two slots, each with a window + player per output, on top of each other. One slot is shown
// and plays. Shortly before its loop ends, the other one (invisible, opacity 0) loads what comes
// next and waits, paused, on its first frame: the loop start of the same video, or the next
// video when it is time to switch.
//
// At the loop end the shown players hold their last frame. The engine starts the waiting
// players and swaps the windows' opacity in one go, so the screen goes from the last frame
// straight to the first: no black frame, no stall while a seek decodes from the previous
// keyframe. The old players then unload, which frees their decoder memory until the next
// preload. Loops too short for that (see Rotation::keep_waiting_loaded) keep both loaded.
//
// Covered monitors: set_covered() pauses only that output (nobody sees it, e.g. a game runs
// there) while the others play on. When it is uncovered it catches up: it seeks a little ahead
// of the output that kept playing (the "lead"), waits there paused, and starts at the moment
// the lead reaches that point. set_paused() pauses everything (all monitors covered, locked,
// display off); only then does the playing time stop counting.
//
// Threading: UI thread only. All players post `player_message` to `controller`; the timers
// `preload_timer` and `sync_timer` fire there as WM_TIMER. The app calls on_player_message(),
// on_preload_timer() and on_sync_timer() for them.
class VideoEngine {
public:
    // Returns the next video to play, or nothing if there is none.
    using NextVideo = std::function<std::optional<VideoSource>()>;

    VideoEngine(HINSTANCE instance, HWND controller, UINT player_message, UINT_PTR preload_timer,
                UINT_PTR sync_timer, std::size_t outputs);
    ~VideoEngine();

    VideoEngine(const VideoEngine&) = delete;
    VideoEngine& operator=(const VideoEngine&) = delete;

    [[nodiscard]] std::size_t outputs() const noexcept { return outputs_; }

    // Puts the windows behind the desktop icons, output i over areas[i] (screen coordinates;
    // one area per output). Again after a layout change. Returns nothing if the desktop is not
    // ready yet.
    std::optional<DesktopLayout> attach(std::span<const Rect> areas);

    // True if every output's windows cover exactly its area right now.
    [[nodiscard]] bool placed_at(std::span<const Rect> areas) const;

    // The window ours are children of (Progman, or WorkerW in the classic layout), or null
    // before the first attach.
    [[nodiscard]] HWND parent() const;

    // Put in front of this engine's log lines ("monitor 2: "), so the log of several monitors
    // can be told apart. Empty with one monitor.
    void set_label(std::wstring label) { label_ = std::move(label); }
    // Names of the outputs for log lines ("monitor 2"), one per output.
    void set_output_names(std::vector<std::wstring> names) { output_names_ = std::move(names); }

    // True if Explorer's static wallpaper layer ended up above one of our windows.
    [[nodiscard]] bool below_wallpaper_layer() const;

    // False once a window is gone (Explorer restarted and took it down).
    [[nodiscard]] bool alive() const noexcept;

    // Starts looping `first`, paused if `paused`. With an `interval` and a `next` function it
    // moves on to next() after that much playing time, plus `first_delay` for this first
    // video (spreads the switches of several groups); otherwise it loops `first` forever.
    // Creates the players on first use.
    void play(const VideoSource& first, bool paused, std::optional<double> interval,
              NextVideo next, double first_delay = 0);

    // Pauses or resumes everything. Paused time does not count towards the interval.
    void set_paused(bool paused);

    // Output `output`'s monitor is covered (paused alone) or visible again (catches up).
    void set_covered(std::size_t output, bool covered);

    // Memory saving, while nobody sees the video (paused, e.g. a game covers its monitors):
    // hides the windows and unloads every player, which frees the decoder and its frames, GPU
    // memory included (a paused 4K video on an RTX 3070: 553 MB of GPU memory -> 0; measured
    // 2026-12-05). Returns false if it cannot right now (not paused, or a first frame or a
    // switch is still loading); true once done, or if there is nothing to free.
    bool release();
    // Brings the video back (resuming does this by itself): loads it into the invisible
    // players at the loop start and swaps them in like a loop restart once the first frame is
    // ready. Not seamless: until then (about 0.6 s for a 4K video) the normal Windows wallpaper
    // shows. Does nothing if not released.
    void reload();
    [[nodiscard]] bool released() const noexcept { return saving_ != Saving::Off; }

    // Audio for all players, now and for every video after (see MpvPlayer::set_audio). Only
    // `audio_output` has sound (several copies of one sound would echo); none = all silent.
    void set_audio(bool muted, int volume, std::optional<std::size_t> audio_output);

    // Changes the rotation while playing (settings changed). The time played so far counts.
    void set_rotation(std::optional<double> interval, NextVideo next);

    // Starts counting the playing time of the video on screen again, with `first_delay` (the
    // timing settings changed: the switches are spread again from now).
    void restart_clock(double first_delay);

    // true: switch only at a loop end; false: on time, mid-loop if need be (Rotation).
    void set_wait_for_loop_end(bool wait);

    // Switches to `video` as soon as it is ready, without waiting for the loop end. The same
    // seamless swap: it loads into the waiting players first. Used when the settings change
    // what should play (another folder, a new loop range for the video on screen).
    // The next switch comes `clock_delay` seconds after a full interval from the swap ("Play
    // now" on all monitors keeps each group's spread offset that way).
    void switch_now(const VideoSource& video, double clock_delay = 0);

    // "Next wallpaper": switches to the next video of the rotation now. If the next video is
    // already loaded (or loading) for a coming switch, that one is used, so the playlist does
    // not skip a video. false if there is nothing to switch to.
    bool skip();

    // Something changed that may help after too many failed loads (videos added to or
    // deleted from the folder): try again. Does nothing if loading has not stopped.
    void retry();

    // The video on screen (or loading for the screen), if any.
    [[nodiscard]] std::optional<VideoSource> current() const;
    // The next video, if it is already loading or loaded for a coming switch.
    [[nodiscard]] std::optional<VideoSource> coming() const;

    void on_player_message();
    void on_preload_timer();
    void on_sync_timer();

private:
    // Members are destroyed in reverse order: the player (which draws into the window) goes
    // before the window.
    struct Output {
        std::unique_ptr<WallpaperWindow> window;
        std::unique_ptr<MpvPlayer> player;
    };
    // One video on every output.
    struct Slot {
        std::vector<Output> outputs;
        std::optional<VideoSource> video;  // what the players have loaded

        void load(const VideoSource& source);  // paused, on every output
        void rewind();
        void unload();
        void reveal();
        void hide();
        [[nodiscard]] bool ready() const;   // every output shows its target frame
        [[nodiscard]] bool loaded() const;
        // The first error of an output that could not load, if any.
        [[nodiscard]] std::optional<std::string> error() const;
    };
    // Per output: covered, and whether it plays in step with the lead.
    struct OutputState {
        bool covered = false;
        bool in_step = true;
        std::optional<double> catch_up_at;  // seeking to this position to catch up
        double catch_up_lead = 0;           // how far ahead of the lead it seeks
    };

    Slot& shown() { return slots_[shown_]; }
    Slot& waiting() { return slots_[1 - shown_]; }
    const Slot& shown() const { return slots_[shown_]; }
    // The output whose player sets the pace: the first visible output that is in step.
    [[nodiscard]] std::size_t lead() const;
    MpvPlayer& lead_player() { return *shown().outputs[lead()].player; }

    // Starts the preload timer for what comes first, the loop end or an on-time switch, or
    // loads at once if there is no time.
    void arm_preload();
    // After a rotation change: plan again, unless the waiting player is already loaded.
    void replan();
    // Starts the timer that swaps in the preloaded next video in the middle of the loop.
    void arm_switch(double delay);
    // Decides what comes after the shown loop and gets the waiting players ready for it.
    void prepare_waiting();
    void swap();
    // The shown (or waiting) players could not load their video: try the next one.
    void handle_errors();
    // Starts the shown players that should play (visible outputs), all at the same moment,
    // and marks the others out of step.
    void start_outputs();
    // Resuming after set_paused(true): visible outputs in step start together, the others
    // catch up.
    void resume_outputs();
    // Output `i` (visible, out of step) seeks ahead of the lead and waits there.
    void catch_up(std::size_t i);
    // Starts outputs that have reached their catch-up point, or arms the sync timer for them.
    void finish_catch_ups();
    // log() with label_ in front.
    void say(const std::wstring& text) const;
    [[nodiscard]] std::wstring output_name(std::size_t i) const;

    HWND controller_;
    UINT player_message_;
    UINT_PTR preload_timer_;
    UINT_PTR sync_timer_;
    std::size_t outputs_;
    std::array<Slot, 2> slots_;
    std::vector<OutputState> state_;  // one per output
    int shown_ = 0;  // index of the slot on screen
    bool paused_ = false;
    bool playing_ = false;   // play() was called
    bool starting_ = false;  // the shown players load paused; they start together when all are ready
    bool timer_armed_ = false;
    bool waiting_is_switch_ = false;  // the waiting players hold the next video
    bool switch_now_ = false;         // swap as soon as the waiting players are ready
    double switch_clock_delay_ = 0;   // switch_now's clock_delay, used by the swap
    bool mid_loop_switch_ = false;    // the next video swaps in on time, not at the loop end
    bool timer_is_switch_ = false;    // the armed timer swaps (instead of preloading)
    bool muted_ = true;
    int volume_ = 50;
    std::optional<std::size_t> audio_output_;
    LoadFailures failures_;  // failed loads in a row; never retry forever
    bool gave_up_ = false;   // nothing playable: stop trying
    // Memory saving (release / reload): unloaded (shown().video is what comes back), or
    // loading it again into the waiting slot.
    enum class Saving { Off, Released, Reloading };
    Saving saving_ = Saving::Off;
    Rotation rotation_{std::nullopt};
    NextVideo next_;
    std::wstring label_;
    std::vector<std::wstring> output_names_;
};

}  // namespace wallflow::win
