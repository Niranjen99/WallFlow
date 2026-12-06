#include "wallflow/win/app.hpp"

#include <wtsapi32.h>

#include <algorithm>
#include <cstring>
#include <random>
#include <set>
#include <utility>
#include <stdexcept>
#include <string>

#include "wallflow/coverage.hpp"
#include "wallflow/rotation.hpp"
#include "wallflow/win/autostart.hpp"
#include "wallflow/win/desktop.hpp"
#include "wallflow/win/log.hpp"
#include "wallflow/win/monitor_list.hpp"
#include "wallflow/win/settings_file.hpp"
#include "wallflow/win/theme.hpp"

namespace wallflow::win {

namespace {

constexpr wchar_t kClassName[] = L"WallFlow.Controller";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kPlayerMessage = WM_APP + 2;  // mpv has events waiting
constexpr UINT kFolderMessage = WM_APP + 3;  // something changed in the video folder
constexpr UINT kSettingsMessage = WM_APP + 4;  // something changed in %APPDATA%\WallFlow
constexpr UINT_PTR kAttachTimer = 1;
constexpr UINT kAttachRetryMs = 500;
// 60 seconds: when WallFlow starts with Windows, Explorer may still be busy logging in.
constexpr int kMaxAttachAttempts = 120;
constexpr UINT_PTR kCoverageTimer = 2;
// Timer 3 was the single engine's preload timer; each Group now has its own (100, 101, ...).
constexpr UINT_PTR kFolderTimer = 4;
// Copying a video into the folder sends many change events. Rescan once, this long after the
// last one.
constexpr UINT kFolderDelayMs = 1000;
constexpr UINT_PTR kSettingsTimer = 5;
// Editors may write a file in several steps; read it once they are done.
constexpr UINT kSettingsDelayMs = 300;
// Window events come in bursts (dragging a window sends dozens). The check runs once, this
// long after the last event of a burst.
constexpr UINT kCoverageDelayMs = 200;
constexpr UINT_PTR kStackingTimer = 6;
// Second check after a resume/unlock: Explorer may still be redrawing the desktop at first.
constexpr UINT kStackingDelayMs = 3000;
constexpr UINT_PTR kLayerTimer = 7;
// Explorer shows a new wallpaper layer (Spotlight's new picture): check the order once its burst
// of window changes is over.
constexpr UINT kLayerDelayMs = 200;
constexpr UINT_PTR kPlacementTimer = 8;
// The desktop window moved: check our windows once its burst of moves is over.
constexpr UINT kPlacementDelayMs = 100;
constexpr UINT_PTR kDesktopWatchTimer = 9;
// How long after a display change the desktop window's moves are watched. Explorer moved it
// about 0.35 s after WM_DISPLAYCHANGE in tests; this leaves room for a slow PC.
constexpr UINT kDesktopWatchMs = 5000;
// Memory saving mode: how long all of a group's monitors must stay covered before its video is
// unloaded. Long enough that maximizing a window for a moment, or Alt+Tab out of a game and
// back, does not unload and reload (a reload shows the normal wallpaper for ~0.6 s).
constexpr UINT kReleaseDelayMs = 60'000;
// The engine could not release yet (a first frame or a switch was still loading): try again.
constexpr UINT kReleaseRetryMs = 5'000;

Rect primary_monitor() {
    MONITORINFO info{};
    info.cbSize = sizeof info;
    ::GetMonitorInfoW(::MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &info);
    return {info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.bottom};
}

}  // namespace

App::App(HINSTANCE instance, CommandLine start) : instance_(instance), start_(std::move(start)) {
    // Explorer broadcasts this message to all top-level windows whenever the taskbar is
    // (re)created, which is how apps learn that Explorer restarted.
    taskbar_created_ = ::RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = window_proc<App>;
    wc.hInstance = instance;
    wc.lpszClassName = kClassName;
    if (::RegisterClassExW(&wc) == 0) {
        throw std::runtime_error("RegisterClassExW failed for the controller window");
    }
    // Never shown. WS_EX_TOOLWINDOW keeps it out of the taskbar and Alt+Tab regardless.
    ::CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"WallFlow", WS_OVERLAPPED, 0, 0, 0, 0,
                      nullptr, nullptr, instance, this);
    if (hwnd_ == nullptr) {
        throw std::runtime_error("CreateWindowExW failed for the controller window");
    }

    follow_system_theme_for_menus();  // before the first menu is shown
    tray_ = std::make_unique<TrayIcon>(hwnd_, kTrayMessage);
    tray_->show();

    // Lock and unlock arrive as WM_WTSSESSION_CHANGE; display on/off as WM_POWERBROADCAST.
    // Both are notifications Windows pushes to us: nothing is polled.
    ::WTSRegisterSessionNotification(hwnd_, NOTIFY_FOR_THIS_SESSION);
    display_notify_ = ::RegisterPowerSettingNotification(hwnd_, &GUID_CONSOLE_DISPLAY_STATE,
                                                         DEVICE_NOTIFY_WINDOW_HANDLE);
    events_ = std::make_unique<WindowEvents>(hwnd_, kCoverageTimer, kCoverageDelayMs, kLayerTimer,
                                             kLayerDelayMs);

    // Settings first: they decide what plays. A failure here (no AppData?) is not fatal: the
    // defaults apply and nothing is saved.
    try {
        settings_file_ = settings_folder() / L"settings.json";
        load_settings();
        HWND controller = hwnd_;
        settings_watcher_ = std::make_unique<FolderWatcher>(
            settings_file_.parent_path(),
            [controller] { ::PostMessageW(controller, kSettingsMessage, 0, 0); });
    } catch (const std::exception& e) {
        log(L"settings file not available: " + to_wide(e.what()));
    }

    update_monitors();
    start_wallpaper();  // also checks whether something is already maximized
}

void App::update_monitors() {
    std::vector<MonitorInfo> now = in_display_order(list_monitors());
    const MonitorChanges changes = compare_monitors(monitors_, now);
    // One log line per monitor: number, place, size, position, scaling, id.
    auto line = [&now](const wchar_t* what, const MonitorInfo& m) {
        const auto at = std::find(now.begin(), now.end(), m);
        const std::wstring number = at == now.end() ? L"-" : std::to_wstring(at - now.begin() + 1);
        log(std::wstring(what) + L"monitor " + number + L": " + describe(m, now) + L" at (" +
            std::to_wstring(m.rect.left) + L"," + std::to_wstring(m.rect.top) + L"), " +
            std::to_wstring(m.dpi * 100 / 96) + L"%, " + m.device + L", id " + m.id);
    };
    if (monitors_.empty()) {
        for (const MonitorInfo& m : now) {
            line(L"", m);
        }
    } else {
        for (const MonitorInfo& m : changes.added) {
            line(L"added ", m);
        }
        for (const MonitorInfo& m : changes.removed) {
            log(L"removed monitor: " + m.device + L", id " + m.id);
        }
        for (const MonitorInfo& m : changes.moved) {
            line(L"changed ", m);
        }
    }
    monitors_ = std::move(now);
    if (settings_window_) {
        settings_window_->monitors_changed(screen_monitors());
    }
}

std::vector<MonitorInfo> App::screen_monitors() const {
    if (!monitors_.empty()) {
        return monitors_;
    }
    // Windows listed no monitor (should not happen): fall back to the primary monitor's area,
    // as before multi-monitor support.
    MonitorInfo primary;
    primary.device = L"primary";
    primary.rect = primary_monitor();
    primary.primary = true;
    return {primary};
}

std::vector<Rect> App::Group::areas() const {
    std::vector<Rect> result;
    for (const MonitorInfo& monitor : monitors) {
        result.push_back(monitor.rect);
    }
    return result;
}

bool App::Group::all_covered() const {
    return std::all_of(covered.begin(), covered.end(), [](bool c) { return c; });
}

std::unique_ptr<App::Group> App::make_group(const MonitorGroup& plan,
                                            const std::vector<MonitorInfo>& monitors) {
    auto group = std::make_unique<Group>();
    group->letter = plan.letter;
    for (const std::size_t index : plan.monitors) {
        group->monitors.push_back(monitors[index]);
    }
    group->timer = plan.timer;
    group->offset = plan.offset;
    group->covered.assign(group->monitors.size(), false);
    group->preload_timer = next_timer_id_++;
    group->sync_timer = next_timer_id_++;
    group->release_timer = next_timer_id_++;
    group->engine = std::make_unique<VideoEngine>(instance_, hwnd_, kPlayerMessage,
                                                  group->preload_timer, group->sync_timer,
                                                  group->monitors.size());
    return group;
}

std::wstring App::monitor_name(const MonitorInfo& monitor) const {
    const std::vector<MonitorInfo> all = screen_monitors();
    if (all.size() <= 1) {
        return L"monitor";
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].id == monitor.id) {
            return L"monitor " + std::to_wstring(i + 1);
        }
    }
    return L"monitor";
}

std::wstring App::group_label(const Group& group) const {
    if (groups_.size() <= 1 && screen_monitors().size() <= 1) {
        return {};
    }
    std::wstring numbers;
    for (const MonitorInfo& monitor : group.monitors) {
        const std::wstring name = monitor_name(monitor);  // "monitor 2"
        const auto space = name.find(L' ');
        numbers += (numbers.empty() ? L"" : L"+") +
                   (space == std::wstring::npos ? name : name.substr(space + 1));
    }
    return (group.monitors.size() > 1 ? L"monitors " : L"monitor ") + numbers + L": ";
}

void App::relabel() {
    for (const auto& group : groups_) {
        group->engine->set_label(group_label(*group));
        std::vector<std::wstring> names;
        for (const MonitorInfo& monitor : group->monitors) {
            names.push_back(monitor_name(monitor));
        }
        group->engine->set_output_names(std::move(names));
    }
}

bool App::any_playing() const {
    return std::any_of(groups_.begin(), groups_.end(),
                       [](const auto& group) { return group->playing; });
}

bool App::all_alive() const {
    return !groups_.empty() && std::all_of(groups_.begin(), groups_.end(), [](const auto& g) {
        return g->engine->alive();
    });
}

App::~App() {
    // The controller window is a raw HWND, so it is destroyed by hand, after everything that
    // still uses it.
    settings_window_.reset();
    groups_.clear();
    tray_.reset();
    if (hwnd_ != nullptr) {
        ::DestroyWindow(hwnd_);
    }
}

int App::run() {
    MSG msg{};
    // GetMessage waits without using CPU until a message arrives. It returns 0 for WM_QUIT
    // and -1 on error.
    // quitting_ as well as WM_QUIT: if Quit happens while another message loop runs (the folder
    // picker's), that loop can swallow WM_QUIT, and this one would then wait forever.
    while (!quitting_ && ::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        // Keyboard navigation in the settings window (Tab, Enter, Esc) happens here.
        if (settings_window_ && settings_window_->handle_dialog_message(msg)) {
            continue;
        }
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void App::start_wallpaper() {
    ::KillTimer(hwnd_, kAttachTimer);
    attached_ = false;
    // After an Explorer restart the old windows are usually already gone.
    groups_.clear();
    rebuild_groups();
    attach_attempts_ = 0;
    try_attach();
}

bool App::rebuild_groups() {
    const std::vector<MonitorInfo> monitors = screen_monitors();
    const std::vector<MonitorGroup> plan = plan_groups(monitors, settings_);
    // A group that stays (same letter, same monitors) keeps its engine; the rest of `old` is
    // destroyed at the end of this function (its windows go, Progman repaints).
    std::vector<std::unique_ptr<Group>> old = std::move(groups_);
    groups_.clear();  // a moved-from vector is valid but unspecified: make it empty
    bool changed = false;
    carry_over_.clear();
    for (const auto& group : old) {
        if (group->playing && !previewing_) {
            if (const auto video = group->engine->current()) {
                carry_over_[group->letter] = *video;
            }
        }
    }
    for (const MonitorGroup& planned : plan) {
        const auto same = std::find_if(old.begin(), old.end(), [&](const auto& group) {
            if (!group || group->letter != planned.letter ||
                group->monitors.size() != planned.monitors.size()) {
                return false;
            }
            for (std::size_t i = 0; i < planned.monitors.size(); ++i) {
                if (group->monitors[i].id != monitors[planned.monitors[i]].id) {
                    return false;
                }
            }
            return true;
        });
        if (same != old.end()) {
            Group& kept = **same;
            for (std::size_t i = 0; i < planned.monitors.size(); ++i) {
                kept.monitors[i] = monitors[planned.monitors[i]];  // new position, size, scaling
            }
            kept.timer = planned.timer;
            kept.offset = planned.offset;
            groups_.push_back(std::move(*same));  // leaves a nullptr in `old`
        } else {
            groups_.push_back(make_group(planned, monitors));
            changed = true;
        }
    }
    changed = changed || std::any_of(old.begin(), old.end(), [](const auto& g) { return g != nullptr; });
    relabel();
    apply_audio(settings_.mute, settings_.volume);
    check_coverage();  // something may already be maximized: then it starts paused
    return changed;
}

void App::try_attach() {
    ++attach_attempts_;
    std::optional<DesktopLayout> layout;
    for (const auto& group : groups_) {
        layout = group->engine->attach(group->areas());
        if (!layout) {
            break;
        }
    }
    if (layout) {
        ::KillTimer(hwnd_, kAttachTimer);
        attached_ = true;
        const std::size_t monitors = screen_monitors().size();
        log(std::wstring(L"attached behind the icons (") +
            (*layout == DesktopLayout::Modern ? L"modern" : L"classic") + L" layout), attempt " +
            std::to_wstring(attach_attempts_) +
            (monitors > 1 ? L", " + std::to_wstring(monitors) + L" monitors in " +
                                std::to_wstring(groups_.size()) + L" groups"
                          : std::wstring()));
        start_players();
        return;
    }
    if (attach_attempts_ >= kMaxAttachAttempts) {
        ::KillTimer(hwnd_, kAttachTimer);
        log(L"desktop not found, giving up. Desktop: " + describe_desktop(snapshot_desktop()));
        ::MessageBoxW(nullptr, L"WallFlow could not find the desktop to draw on.", L"WallFlow",
                      MB_OK | MB_ICONWARNING);
        return;
    }
    // SetTimer with the same id replaces the existing timer, so calling this again is safe.
    ::SetTimer(hwnd_, kAttachTimer, kAttachRetryMs, nullptr);
}

bool App::command_line_decides() const {
    return !start_.video.empty() || !start_.folder.empty();
}

std::filesystem::path App::folder() const {
    return command_line_decides() ? start_.folder : settings_.folder;
}

double App::interval() const {
    return command_line_decides() ? start_.interval : settings_.interval;
}

double App::interval_for(const Group& group) const {
    return command_line_decides() ? start_.interval : settings_.interval_for_timer(group.timer, monitors_.size());
}

std::optional<std::filesystem::path> App::only_video() const {
    if (!start_.video.empty() || settings_.only_video.empty() || folder().empty()) {
        return std::nullopt;
    }
    const std::filesystem::path file = folder() / settings_.only_video;
    std::error_code error;  // e.g. the folder is gone: treat as "not there", do not throw
    if (!std::filesystem::is_regular_file(file, error)) {
        return std::nullopt;
    }
    return file;
}

std::optional<std::filesystem::path> App::only_video_for(const Group& group) const {
    if (!start_.video.empty() || folder().empty()) {
        return std::nullopt;
    }
    const std::wstring name = settings_.only_video_for(group.letter, monitors_.size());
    if (name.empty()) {
        return std::nullopt;
    }
    const std::filesystem::path file = folder() / name;
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) {
        return std::nullopt;
    }
    return file;
}

void App::apply_rotation() {
    if (!start_.video.empty()) {
        return;  // a single video from the command line never rotates
    }
    for (const auto& group : groups_) {
        group->only = only_video_for(*group).has_value();
        group->engine->set_wait_for_loop_end(settings_.wait_for_loop_end);
        if (group->only) {
            group->engine->set_rotation(std::nullopt, {});  // loop the one video forever
        } else {
            group->engine->set_rotation(interval_for(*group), next_video_function(group.get()));
        }
    }
}

void App::apply_pins() {
    apply_rotation();
    for (const auto& group : groups_) {
        if (!group->playing || !group->only) {
            continue;  // rotating again: goes on from the video it shows
        }
        const auto only = only_video_for(*group);
        const auto current = group->engine->current();
        if (only && (!current || current->file != *only)) {
            group->engine->switch_now(*source_for(*only));
        }
    }
}

void App::play_now(const std::wstring& name, const std::optional<std::wstring>& letter) {
    if (!start_.video.empty() || !playlist_ || folder().empty()) {
        return;  // a video from the command line: nothing else plays
    }
    const std::filesystem::path file = folder() / name;
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) {
        log(L"play now: " + name + L" is not in the folder");
        return;
    }
    end_preview();
    const std::optional<VideoSource> video = source_for(file);
    std::set<int> restarted;  // timers of the groups that switch
    bool showing = false;     // a group already shows it
    for (const auto& group : groups_) {
        if ((letter && group->letter != *letter) || !group->playing || group->only) {
            continue;
        }
        if (const auto current = group->engine->current();
            current && current->file == file && !group->engine->coming()) {
            showing = true;  // nothing to load (a second click on the button, say)
            continue;
        }
        // One group: a full duration from now. All: each keeps its place in the spread, as
        // when they started.
        group->engine->switch_now(*video, letter ? 0.0 : group->offset * interval_for(*group));
        restarted.insert(group->timer);
    }
    if (restarted.empty()) {
        log(showing ? L"play now: " + name + L" is already on screen"
                    : L"play now: no monitor to play " + name + L" on");
        return;
    }
    playlist_->continue_after(file);
    log(L"play now: " + name + (letter ? L" on Video " + *letter : L" on all monitors"));
    // Same timer, same moment: the other groups on that timer count from now too (they keep
    // their video).
    for (const auto& group : groups_) {
        if (letter && group->letter != *letter && group->playing && !group->only &&
            restarted.count(group->timer) != 0) {
            group->engine->restart_clock(0);
        }
    }
}

std::optional<VideoSource> App::source_for(const std::filesystem::path& video) const {
    if (!start_.video.empty()) {
        return VideoSource{video, start_.loop, settings_.compatible_for(video)};
    }
    return VideoSource{video, settings_.loop_for(video), settings_.compatible_for(video)};
}

std::optional<VideoSource> App::open_folder() {
    const std::filesystem::path dir = folder();
    const bool shuffle = command_line_decides() ? start_.shuffle : settings_.shuffle;
    // A different order every run: seed the shuffle from the OS's random source.
    playlist_ = std::make_unique<Playlist>(shuffle, std::random_device{}());
    if (watched_folder_ != dir) {
        folder_watcher_.reset();
        watched_folder_.clear();
        if (!dir.empty()) {
            try {
                // Runs on the watcher's thread: only post. The HWND is copied, not `this`.
                HWND controller = hwnd_;
                folder_watcher_ = std::make_unique<FolderWatcher>(
                    dir, [controller] { ::PostMessageW(controller, kFolderMessage, 0, 0); });
                watched_folder_ = dir;
            } catch (const std::exception& e) {
                log(L"not watching the folder: " + to_wide(e.what()));
            }
        }
    }
    if (dir.empty()) {
        log(L"no video folder set: choose one in the settings (click the tray icon)");
        return std::nullopt;
    }
    playlist_->set_videos(scan_folder(dir));
    log(L"folder " + dir.wstring() + L": " + std::to_wstring(playlist_->size()) + L" videos");
    if (const auto only = only_video()) {
        log(L"playing only " + only->filename().wstring());
        return source_for(*only);
    }
    if (const auto video = playlist_->next()) {
        return source_for(*video);
    }
    return std::nullopt;
}

std::optional<VideoSource> App::pick_video(const Group* group,
                                           std::vector<std::filesystem::path> avoid) {
    if (!playlist_) {
        return std::nullopt;
    }
    if (group != nullptr) {
        // What every group shows or is about to show, this one included (its own video is
        // what it switches away from).
        for (const auto& other : groups_) {
            for (const auto& video : {other->engine->current(), other->engine->coming()}) {
                if (video) {
                    avoid.push_back(video->file);
                }
            }
        }
    }
    if (const auto video = playlist_->next_avoiding(avoid)) {
        return source_for(*video);
    }
    if (group != nullptr && group->engine->current()) {
        return std::nullopt;  // all videos are on screen: keep looping this one
    }
    // A group with nothing yet, and fewer videos than groups: show one twice rather than
    // leave the monitor empty.
    if (const auto video = playlist_->next()) {
        return source_for(*video);
    }
    return std::nullopt;
}

VideoEngine::NextVideo App::next_video_function(Group* group) {
    // The engine calls this when it is time for the next video. `this` and `group` outlive
    // the engine (the Group owns the engine, App owns the Group), it is only called on the
    // UI thread, and it reads playlist_ at call time, so it keeps working when the playlist is
    // rebuilt.
    return [this, group]() { return pick_video(group, {}); };
}

void App::start_players() {
    std::optional<VideoSource> first;
    if (start_.video.empty() && !any_playing()) {
        first = open_folder();  // a new playlist
        if (!first) {
            return;  // nothing to play: the normal wallpaper stays
        }
    }
    // Given to a group in this loop, or kept by a rebuilt group (reserved up front, so another
    // group does not get it as `first`: after Duplicate -> Extend both groups are new and the
    // playlist's first video can be the one a letter carries over).
    std::vector<std::filesystem::path> taken;
    for (const auto& group : groups_) {
        if (const auto kept = carry_over_.find(group->letter); !group->playing && kept != carry_over_.end()) {
            taken.push_back(kept->second.file);
        }
        // That group's own: the others start with something else. Also for a group already
        // playing: a monitor plugged back in brings its pin back, and the group switches to it
        // right after (App::on_display_change).
        if (const auto only = only_video_for(*group); only && settings_.only_video.empty()) {
            taken.push_back(*only);
        }
    }
    if (first && std::find(taken.begin(), taken.end(), first->file) != taken.end()) {
        first.reset();  // already on a monitor: the next group picks another one below
    }
    for (const auto& group : groups_) {
        if (group->playing) {
            continue;
        }
        std::optional<VideoSource> video;
        if (!start_.video.empty()) {
            video = source_for(start_.video);
        } else if (const auto only = only_video_for(*group)) {
            video = source_for(*only);
        } else if (const auto kept = carry_over_.find(group->letter); kept != carry_over_.end()) {
            video = kept->second;  // its letter played this before it was rebuilt
        } else if (first) {
            video = std::exchange(first, std::nullopt);
        } else {
            video = pick_video(group.get(), taken);
        }
        if (video) {
            taken.push_back(video->file);
            start_player(*group, *video);
        }
    }
    carry_over_.clear();
}

void App::start_player(Group& group, const VideoSource& video) {
    VideoEngine::NextVideo next;  // empty = no rotation: loop the one video
    group.only = only_video_for(group).has_value();
    if (start_.video.empty() && !group.only) {
        next = next_video_function(&group);
    }
    try {
        // If it should be paused right now (e.g. Explorer restarted while a game runs), it
        // loads paused: the first frame is shown, nothing more is decoded.
        group.paused = group.all_covered() || locked_ || display_off_;
        group.engine->set_wait_for_loop_end(settings_.wait_for_loop_end);
        for (std::size_t i = 0; i < group.covered.size(); ++i) {
            group.engine->set_covered(i, group.covered[i]);
        }
        group.engine->play(video, group.paused, interval_for(group), std::move(next),
                           group.offset * interval_for(group));
        group.playing = true;
        update_release();  // already covered at the start (a game was running): count from now
    } catch (const std::exception& e) {
        // Keep the engine (its windows stay invisible): an Explorer restart tries again.
        log(group_label(group) + L"player failed: " + to_wide(e.what()));
    }
}

void App::restart_from_folder() {
    const std::optional<VideoSource> first = open_folder();
    if (!first) {
        return;
    }
    apply_rotation();
    // Not avoiding what the monitors show now: that is the old playlist. A group's own "only"
    // video is reserved for it.
    std::vector<std::filesystem::path> taken;
    std::optional<VideoSource> next_first = first;
    for (const auto& group : groups_) {
        if (const auto only = only_video_for(*group); only && settings_.only_video.empty()) {
            taken.push_back(*only);
        }
    }
    if (next_first && std::find(taken.begin(), taken.end(), next_first->file) != taken.end()) {
        next_first.reset();
    }
    for (const auto& group : groups_) {
        if (!group->playing) {
            continue;
        }
        std::optional<VideoSource> video;
        if (const auto only = only_video_for(*group)) {
            video = source_for(*only);
        } else if (next_first) {
            video = std::exchange(next_first, std::nullopt);
        } else {
            video = pick_video(nullptr, taken);
        }
        if (video) {
            taken.push_back(video->file);
            group->engine->switch_now(*video);
        }
    }
    start_players();  // a group that had nothing to play may have something now
}

void App::rescan_folder() {
    if (settings_window_) {
        settings_window_->videos_changed();
    }
    if (!playlist_ || folder().empty()) {
        return;
    }
    const std::size_t before = playlist_->size();
    playlist_->set_videos(scan_folder(folder()));
    log(L"folder changed: " + std::to_wstring(before) + L" -> " +
        std::to_wstring(playlist_->size()) + L" videos");
    // The folder was empty and now has videos: start. (Otherwise the engines pick the new
    // list up by themselves at the next switch.)
    if (!any_playing()) {
        if (all_alive()) {
            start_players();
        }
        return;
    }
    // Loading may have stopped after failures (e.g. the last other video was deleted): a new
    // file in the folder may fix that.
    for (const auto& group : groups_) {
        if (group->playing) {
            group->engine->retry();
        }
    }
    // An "only" video was added to or deleted from the folder: play it, or rotate again.
    const bool pins_changed = std::any_of(groups_.begin(), groups_.end(), [this](const auto& group) {
        return only_video_for(*group).has_value() != group->only;
    });
    if (!previewing_ && pins_changed) {
        apply_pins();
    }
    start_players();  // a group that had nothing to play (more groups than videos)
}

void App::load_settings() {
    const std::optional<std::string> text = read_text_file(settings_file_);
    if (!text) {
        // First run (or the file was deleted): write the defaults so there is something to edit.
        log(L"creating " + settings_file_.wstring());
        if (!write_text_file(settings_file_, settings_to_json(settings_))) {
            log(L"could not write the settings file");
        }
        apply_general_settings();
        return;
    }
    const ParsedSettings parsed = parse_settings(*text);
    for (const std::string& warning : parsed.warnings) {
        log(L"settings.json: " + to_wide(warning));
    }
    if (!parsed.valid_json) {
        // Probably saved halfway through an edit: keep what we have until it is valid again.
        return;
    }
    apply_settings(parsed.settings);
}

void App::apply_settings(const Settings& changed) {
    // std::exchange: settings_ becomes `changed`, and `old` gets what settings_ was before.
    const Settings old = std::exchange(settings_, changed);
    // Also on an unchanged file: at start this puts the exe's current path in the Run key.
    apply_general_settings();
    if (old == changed) {
        return;  // e.g. the file was saved without changes
    }
    log(L"settings changed");
    if (settings_window_) {
        settings_window_->update(settings_);  // e.g. settings.json edited by hand
    }
    if (groups_.empty()) {
        return;  // still starting: start_wallpaper() reads the new settings
    }
    if (old.memory_saving_mode != changed.memory_saving_mode) {
        update_release();  // on: covered groups start counting; off: released ones load again
    }
    // Which monitors share a video, and when they switch. Applies with the command line too.
    if (old.monitor_videos != changed.monitor_videos ||
        old.switch_together != changed.switch_together ||
        old.video_timers != changed.video_timers) {
        if (rebuild_groups()) {
            log(L"monitor groups changed");
            attach_attempts_ = 0;
            try_attach();  // attaches the new groups and starts them
        }
        // Spread the switches again from now, with the new timers.
        for (const auto& group : groups_) {
            group->engine->restart_clock(group->offset * interval_for(*group));
        }
        // A group on another timer may have another duration now. After the clocks restart:
        // with the old clock a switch could look due and load a video for nothing.
        if (!command_line_decides() && any_playing()) {
            apply_rotation();
        }
    }
    if (command_line_decides()) {
        return;  // the command line decides what plays
    }

    if (old.folder != changed.folder || old.shuffle != changed.shuffle ||
        old.only_video != changed.only_video) {
        if (!any_playing()) {
            start_players();
        } else {
            restart_from_folder();
        }
        return;
    }
    if (old.only_videos != changed.only_videos && any_playing()) {
        apply_pins();  // only the groups whose "only" video changed switch
    }
    if (any_playing() && (old.interval != changed.interval ||
                          old.wait_for_loop_end != changed.wait_for_loop_end ||
                          old.timer_durations != changed.timer_durations)) {
        apply_rotation();
    }
    if (old.loops != changed.loops || old.compatible_decoding != changed.compatible_decoding) {
        // A new loop range or decoder for a video on screen applies right away (seamlessly).
        for (const auto& group : groups_) {
            if (!group->playing) {
                continue;
            }
            if (const auto now_playing = group->engine->current()) {
                const auto wanted = source_for(now_playing->file);
                if (wanted && *wanted != *now_playing) {
                    group->engine->switch_now(*wanted);
                }
            }
        }
    }
}

void App::apply_general_settings() {
    apply_audio(settings_.mute, settings_.volume);
    // Registered with this exe's path every time, so moving WallFlow keeps autostart working.
    const std::wstring command = own_command_line();
    const auto registered = autostart_command(L"WallFlow");
    const bool want = settings_.start_with_windows;
    if (want != registered.has_value() || (want && *registered != command)) {
        if (set_autostart(L"WallFlow", command, want)) {
            log(want ? L"start with Windows: on" : L"start with Windows: off");
        } else {
            log(L"could not change start with Windows");
        }
    }
}

void App::apply_audio(bool muted, int volume) {
    // Sound only from the main monitor (one output of one group).
    for (const auto& group : groups_) {
        std::optional<std::size_t> audio_output;
        for (std::size_t i = 0; i < group->monitors.size(); ++i) {
            if (group->monitors[i].primary) {
                audio_output = i;
            }
        }
        group->engine->set_audio(muted, volume, audio_output);
    }
}

void App::open_settings_window() {
    if (!settings_window_) {
        settings_window_ = std::make_unique<SettingsWindow>(
            instance_, [this](const Settings& changed) { change_settings(changed); },
            [this](const std::filesystem::path& file, const LoopSetting& loop, bool compatible) {
                preview({file, loop, compatible});
            },
            [this](const std::wstring& name, const std::optional<std::wstring>& letter) {
                play_now(name, letter);
            },
            [this](bool muted, int volume) { apply_audio(muted, volume); },
            [this] { settings_window_closed(); });
    }
    settings_window_->show(settings_, screen_monitors());
}

void App::preview(const VideoSource& video) {
    if (!all_alive()) {
        return;
    }
    log(L"preview: " + video.file.filename().wstring());
    if (!any_playing()) {
        // Nothing was playing (no folder yet): play the preview alone. end_preview() rebuilds
        // the wallpaper, which then plays whatever the settings say (maybe nothing).
        for (const auto& group : groups_) {
            group->paused = group->all_covered() || locked_ || display_off_;
            group->engine->play(video, group->paused, std::nullopt, {});
            group->playing = true;
        }
        previewing_ = true;
        return;
    }
    for (const auto& group : groups_) {
        if (!group->playing) {
            continue;
        }
        if (!previewing_) {
            group->before_preview = group->engine->current();
        }
        group->engine->set_rotation(std::nullopt, {});  // stay on the preview: no switching
        group->engine->switch_now(video);
    }
    previewing_ = true;
}

bool App::can_skip() const {
    const bool rotating =
        std::any_of(groups_.begin(), groups_.end(), [](const auto& g) { return g->playing && !g->only; }) &&
        start_.video.empty() && !previewing_ && playlist_;
    return Rotation::can_skip(rotating, playlist_ ? playlist_->size() : 0);
}

std::wstring App::group_title(const Group& group) const {
    const std::vector<MonitorInfo> all = screen_monitors();
    std::wstring numbers;
    for (const MonitorInfo& monitor : group.monitors) {
        const auto at = std::find_if(all.begin(), all.end(), [&](const auto& m) { return m.id == monitor.id; });
        numbers += (numbers.empty() ? L"" : L" + ") + std::to_wstring(at - all.begin() + 1);
    }
    return (group.monitors.size() > 1 ? L"Monitors " : L"Monitor ") + numbers;
}

void App::next_wallpaper(std::optional<std::size_t> only) {
    // Checked again: the folder may have changed while the menu was open.
    if (!can_skip() || (only && *only >= groups_.size())) {
        return;
    }
    bool any = false;
    for (std::size_t i = 0; i < groups_.size(); ++i) {
        const Group& group = *groups_[i];
        if ((!only || *only == i) && group.playing && group.engine->skip()) {
            any = true;
        }
    }
    if (!any) {
        log(L"next wallpaper: nothing to switch to");
    }
}

void App::settings_window_closed() {
    end_preview();
    apply_audio(settings_.mute, settings_.volume);  // what is applied
}

void App::end_preview() {
    if (!previewing_) {
        return;
    }
    previewing_ = false;
    log(L"preview ended");
    // What each group should play now: what it played before the preview (with the loop
    // range and decoder as set now), the "only" video, or the command line's video.
    std::vector<std::optional<VideoSource>> back;
    bool any_back = false;
    for (const auto& group : groups_) {
        std::optional<VideoSource> video;
        if (!start_.video.empty()) {
            video = source_for(start_.video);
        } else if (const auto only = only_video_for(*group)) {
            video = source_for(*only);
        } else if (group->before_preview) {
            video = source_for(group->before_preview->file);
        }
        group->before_preview.reset();
        any_back = any_back || (group->playing && video);
        back.push_back(std::move(video));
    }
    if (!any_back) {
        start_wallpaper();  // the preview was all that played
        return;
    }
    apply_rotation();
    for (std::size_t i = 0; i < groups_.size(); ++i) {
        Group& group = *groups_[i];
        if (group.playing && back[i] && group.engine->current() != back[i]) {
            group.engine->switch_now(*back[i]);
        }
    }
}

void App::change_settings(const Settings& changed) {
    end_preview();  // Apply: back to the normal wallpaper, with the new settings
    // Saved first, then applied. The folder watcher then reports our own write; reading it
    // back finds nothing new, so nothing happens twice.
    if (!settings_file_.empty() && !write_text_file(settings_file_, settings_to_json(changed))) {
        log(L"could not save the settings file");
    }
    apply_settings(changed);
}

void App::check_coverage() {
    const std::vector<WindowState> windows = snapshot_windows();  // once for all monitors
    for (const auto& group : groups_) {
        for (std::size_t i = 0; i < group->monitors.size(); ++i) {
            const bool covered = is_monitor_covered(group->monitors[i].rect, windows);
            if (covered != group->covered[i]) {
                group->covered[i] = covered;
                log(monitor_name(group->monitors[i]) +
                    (covered ? L" covered by a window" : L" uncovered"));
            }
        }
    }
    update_pause();
}

void App::update_pause() {
    for (const auto& group : groups_) {
        if (!group->playing) {
            continue;
        }
        // A group pauses when nobody can see it: all its monitors covered, locked, display
        // off. With some monitors covered, only those pause (the engine catches them up later).
        const bool pause = group->all_covered() || locked_ || display_off_;
        if (pause && !group->paused) {
            group->engine->set_paused(true);
        }
        for (std::size_t i = 0; i < group->covered.size(); ++i) {
            group->engine->set_covered(i, group->covered[i]);
        }
        if (!pause && group->paused) {
            group->engine->set_paused(false);
        }
        if (pause != group->paused) {
            group->paused = pause;
            log(group_label(*group) + (pause ? L"paused" : L"playing"));
        }
    }
    update_release();
}

void App::update_release() {
    for (const auto& group : groups_) {
        const bool want =
            settings_.memory_saving_mode && group->playing && group->all_covered();
        if (want) {
            if (!group->release_armed && !group->engine->released()) {
                ::SetTimer(hwnd_, group->release_timer, kReleaseDelayMs, nullptr);
                group->release_armed = true;
            }
            continue;
        }
        if (group->release_armed) {
            ::KillTimer(hwnd_, group->release_timer);
            group->release_armed = false;
        }
        group->engine->reload();  // does nothing unless it was released
    }
}

void App::on_release_timer(Group& group) {
    ::KillTimer(hwnd_, group.release_timer);  // one-shot
    group.release_armed = false;
    if (!settings_.memory_saving_mode || !group.playing || !group.all_covered()) {
        return;
    }
    log(group_label(group) + L"covered for 60 s: freeing memory");
    if (!group.engine->release()) {
        ::SetTimer(hwnd_, group.release_timer, kReleaseRetryMs, nullptr);
        group.release_armed = true;
    }
}

void App::check_stacking(const wchar_t* reason) {
    log(std::wstring(L"checking the window order (") + reason + L")");
    check_stacking_now();
    // SetTimer with the same id restarts it, so a burst of triggers gives one late check.
    ::SetTimer(hwnd_, kStackingTimer, kStackingDelayMs, nullptr);
}

void App::check_stacking_now() {
    // Only while attached: during an attach retry the engines are not behind the icons yet.
    if (!all_alive() || !any_playing()) {
        return;
    }
    const bool covered = std::any_of(groups_.begin(), groups_.end(), [](const auto& group) {
        return group->playing && group->engine->below_wallpaper_layer();
    });
    if (covered) {
        log(L"Windows' static wallpaper covered the video: putting the video back on top of it");
        for (const auto& group : groups_) {
            group->engine->attach(group->areas());
        }
    }
}

void App::on_display_change() {
    update_monitors();
    if (!all_alive()) {
        return;  // Explorer is restarting: TaskbarCreated rebuilds everything
    }
    // Explorer moves the desktop window in answer to the same change, maybe after we have
    // placed our windows: watch it for a few seconds, then check once more and stop watching.
    if (events_) {
        events_->watch_desktop(groups_.front()->engine->parent(), kPlacementTimer,
                               kPlacementDelayMs);
    }
    ::SetTimer(hwnd_, kDesktopWatchTimer, kDesktopWatchMs, nullptr);
    rebuild_groups();
    // Resolution or monitor layout changed: fit every monitor again, start the new groups.
    attach_attempts_ = 0;
    try_attach();
    // A group that stays keeps its engine, set up for the old number of monitors: per-monitor
    // settings (only_videos, timer_durations) count only with 2+ monitors, so a pinned group
    // rotates again on one monitor, and is pinned again when a monitor comes back.
    apply_pins();
}

void App::check_placement(const wchar_t* reason) {
    if (!attached_ || !all_alive()) {
        return;  // attaching (again) right now: it places everything anyway
    }
    for (const auto& group : groups_) {
        if (!group->engine->placed_at(group->areas())) {
            log(group_label(*group) + L"video not on its monitor (" + reason +
                L"): placing it again");
            group->engine->attach(group->areas());
        }
    }
}

void App::quit() {
    // Remove the wallpaper and the tray icon while the controller window still exists (the
    // tray icon is identified by its owner window), then end the message loop.
    ::KillTimer(hwnd_, kAttachTimer);
    ::KillTimer(hwnd_, kStackingTimer);
    ::KillTimer(hwnd_, kFolderTimer);
    ::KillTimer(hwnd_, kSettingsTimer);
    ::KillTimer(hwnd_, kPlacementTimer);
    ::KillTimer(hwnd_, kDesktopWatchTimer);
    if (settings_window_) {
        // Not destroyed here: we may be running inside its folder picker right now (Quit
        // chosen from the tray while the picker is open). Only the picker is told to close.
        settings_window_->cancel_folder_picker();
    }
    folder_watcher_.reset();  // stops its thread
    settings_watcher_.reset();
    events_.reset();
    if (display_notify_ != nullptr) {
        ::UnregisterPowerSettingNotification(display_notify_);
        display_notify_ = nullptr;
    }
    ::WTSUnRegisterSessionNotification(hwnd_);
    groups_.clear();
    tray_.reset();
    ::DestroyWindow(hwnd_);  // WM_DESTROY posts WM_QUIT
}

LRESULT App::on_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    // RegisterWindowMessage numbers are only known at run time, so this cannot be a case label.
    if (msg == taskbar_created_ && taskbar_created_ != 0) {
        log(L"Explorer restarted: re-adding the tray icon and re-attaching");
        tray_->show();
        start_wallpaper();
        return 0;
    }

    switch (msg) {
        case WM_NCCREATE:
            hwnd_ = hwnd;
            break;

        case kTrayMessage:
            if (LOWORD(lparam) == WM_LBUTTONUP) {
                open_settings_window();
            } else if (LOWORD(lparam) == WM_RBUTTONUP) {
                std::vector<std::wstring> titles;
                for (const auto& group : groups_) {
                    titles.push_back(group_title(*group));
                }
                const UINT chosen = tray_->show_menu(can_skip(), titles);
                if (chosen >= TrayIcon::kNextGroup && chosen < TrayIcon::kNextGroup + titles.size()) {
                    next_wallpaper(chosen - TrayIcon::kNextGroup);
                    return 0;
                }
                switch (chosen) {
                    case TrayIcon::kNextWallpaper:
                        next_wallpaper();
                        break;
                    case TrayIcon::kOpenSettings:
                        open_settings_window();
                        break;
                    case TrayIcon::kQuit:
                        quit();
                        break;
                    default:
                        break;
                }
            }
            return 0;

        case kPlayerMessage:
            // Every player posts the same message: let each engine read its players' events
            // (cheap when there are none).
            for (const auto& group : groups_) {
                group->engine->on_player_message();
            }
            return 0;

        case kSettingsMessage:
            ::SetTimer(hwnd, kSettingsTimer, kSettingsDelayMs, nullptr);
            return 0;

        case kFolderMessage:
            // Restarts the countdown: the rescan runs once a burst of changes is over.
            ::SetTimer(hwnd, kFolderTimer, kFolderDelayMs, nullptr);
            return 0;

        case WM_TIMER:
            if (wparam == kAttachTimer) {
                try_attach();
            } else if (wparam == kSettingsTimer) {
                ::KillTimer(hwnd, kSettingsTimer);
                load_settings();
            } else if (wparam == kFolderTimer) {
                ::KillTimer(hwnd, kFolderTimer);
                rescan_folder();
            } else if (wparam == kCoverageTimer) {
                ::KillTimer(hwnd, kCoverageTimer);  // timers repeat; this one should fire once
                check_coverage();
            } else if (wparam == kStackingTimer) {
                ::KillTimer(hwnd, kStackingTimer);
                check_stacking_now();
            } else if (wparam == kLayerTimer) {
                ::KillTimer(hwnd, kLayerTimer);
                check_stacking(L"Windows showed a new wallpaper layer");
            } else if (wparam == kPlacementTimer) {
                ::KillTimer(hwnd, kPlacementTimer);
                check_placement(L"the desktop moved");
            } else if (wparam == kDesktopWatchTimer) {
                ::KillTimer(hwnd, kDesktopWatchTimer);
                if (events_) {
                    events_->stop_watching_desktop();
                }
                check_placement(L"after a display change");
            } else {
                bool known = false;
                for (const auto& group : groups_) {
                    if (wparam == group->preload_timer) {
                        group->engine->on_preload_timer();
                    } else if (wparam == group->sync_timer) {
                        group->engine->on_sync_timer();
                    } else if (wparam == group->release_timer) {
                        on_release_timer(*group);
                    } else {
                        continue;
                    }
                    known = true;
                    break;
                }
                if (!known) {
                    // A timer of a group that is gone (monitors changed): Windows timers
                    // repeat until killed.
                    ::KillTimer(hwnd, wparam);
                }
            }
            return 0;

        case WM_WTSSESSION_CHANGE:
            if (wparam == WTS_SESSION_LOCK || wparam == WTS_SESSION_UNLOCK) {
                locked_ = wparam == WTS_SESSION_LOCK;
                log(locked_ ? L"session locked" : L"session unlocked");
                update_pause();
                if (!locked_) {
                    check_stacking(L"unlocked");
                }
            }
            return 0;

        case WM_POWERBROADCAST:
            // Sent to every top-level window after sleep or hibernate (classic S3/S4 sleep;
            // Modern Standby PCs may only send "display on", handled below).
            if (wparam == PBT_APMRESUMEAUTOMATIC) {
                log(L"resumed from sleep");
                check_stacking(L"resumed");
                return TRUE;
            }
            if (wparam == PBT_POWERSETTINGCHANGE) {
                // lparam points at a block Windows owns, valid only during this message.
                const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(lparam);
                if (setting->PowerSetting == GUID_CONSOLE_DISPLAY_STATE &&
                    setting->DataLength == sizeof(DWORD)) {
                    // Data is a DWORD: 0 = off, 1 = on, 2 = dimmed (still visible).
                    DWORD state = 0;
                    std::memcpy(&state, setting->Data, sizeof state);
                    display_off_ = state == 0;
                    log(display_off_ ? L"display off" : L"display on");
                    update_pause();
                    if (!display_off_) {
                        check_stacking(L"display on");
                    }
                }
                return TRUE;
            }
            break;

        case WM_SETTINGCHANGE:
            if (wparam == SPI_SETDESKWALLPAPER) {
                check_stacking(L"Windows wallpaper changed");
            }
            if (is_theme_change(lparam)) {
                log(apps_use_dark_theme() ? L"theme: dark" : L"theme: light");
                refresh_menu_theme();
            }
            break;

        case WM_DISPLAYCHANGE:
            on_display_change();
            return 0;

        case WM_CLOSE:
            // Someone asked us to close (Windows shutting down, an installer, a script).
            // Clean up exactly like the tray menu's Quit.
            quit();
            return 0;

        case WM_DESTROY:
            quitting_ = true;
            ::PostQuitMessage(0);
            return 0;

        case WM_NCDESTROY:
            hwnd_ = nullptr;
            break;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace wallflow::win
