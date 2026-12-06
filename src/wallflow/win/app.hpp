#pragma once

#include <windows.h>

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "wallflow/command_line.hpp"
#include "wallflow/groups.hpp"
#include "wallflow/monitors.hpp"
#include "wallflow/playlist.hpp"
#include "wallflow/settings.hpp"
#include "wallflow/win/folder_watcher.hpp"
#include "wallflow/win/settings_window.hpp"
#include "wallflow/win/tray_icon.hpp"
#include "wallflow/win/video_engine.hpp"
#include "wallflow/win/window_events.hpp"
#include "wallflow/win/window_proc.hpp"

namespace wallflow::win {

// The whole app: a hidden controller window that receives tray clicks and system
// notifications, the tray icon, and one video engine per monitor.
//
// The controller is a normal (hidden) top-level window, not a message-only window, because
// Windows sends the "TaskbarCreated" broadcast only to top-level windows.
class App {
public:
    // What plays comes from settings.json, unless the command line names a video or folder
    // (then the command line wins for what plays; the file still sets everything else).
    App(HINSTANCE instance, CommandLine start);
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Runs the message loop until the user quits. Returns the exit code.
    int run();

private:
    template <typename T>
    friend LRESULT CALLBACK window_proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT on_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

    // Monitors with the same Video letter and the engine that plays their video (one window
    // and player per monitor, in sync). Owned through unique_ptr so its address stays the same
    // when the list changes: the engine's "next video" function points back at its Group.
    struct Group {
        std::wstring letter;
        std::vector<MonitorInfo> monitors;  // in display order
        int timer = 1;      // groups on the same timer switch at the same moment (plan_groups)
        double offset = 0;  // its first switch comes offset x interval later (plan_groups)
        UINT_PTR preload_timer = 0;  // WM_TIMER ids of this engine's timers
        UINT_PTR sync_timer = 0;
        UINT_PTR release_timer = 0;  // "free memory when covered": fires after kReleaseDelayMs
        bool release_armed = false;
        std::unique_ptr<VideoEngine> engine;
        bool playing = false;  // play() was called
        bool paused = false;   // what was last sent to the engine (set_paused)
        bool only = false;     // plays only one video, no rotation (only_video_for)
        std::vector<bool> covered;  // per monitor: a maximized or full-screen window covers it
        std::optional<VideoSource> before_preview;  // what played when a preview started

        [[nodiscard]] std::vector<Rect> areas() const;
        [[nodiscard]] bool all_covered() const;
    };

    // (Re)creates one engine per group and attaches them; retries on a timer if the desktop
    // is not ready yet (e.g. right after Explorer restarts).
    void start_wallpaper();
    void try_attach();
    void quit();
    // Starts every group that is not playing yet. If none plays, the folder is read again
    // (new playlist) first.
    void start_players();
    void start_player(Group& group, const VideoSource& video);
    void rescan_folder();

    // Where the videos come from: the command line if it names a video or folder, else the
    // settings file.
    [[nodiscard]] bool command_line_decides() const;
    [[nodiscard]] std::filesystem::path folder() const;
    [[nodiscard]] double interval() const;
    // How long a video plays on this group: its timer's own duration, or the interval.
    [[nodiscard]] double interval_for(const Group& group) const;
    [[nodiscard]] std::optional<VideoSource> source_for(const std::filesystem::path& video) const;
    // (Re)builds the playlist and the folder watcher for folder(). Returns the first video.
    std::optional<VideoSource> open_folder();
    // The next video of the playlist that no monitor shows (or is about to show) and that is
    // not in `avoid`. For `group` (its rotation): nothing if all videos are on screen, so it
    // keeps its own. With no group, or for a group that shows nothing yet: a video that is
    // already on another monitor if there is no other (more monitors than videos).
    std::optional<VideoSource> pick_video(const Group* group,
                                          std::vector<std::filesystem::path> avoid);
    VideoEngine::NextVideo next_video_function(Group* group);
    // The folder, shuffle or "only" video changed: every monitor switches to the new playlist.
    void restart_from_folder();

    // settings.json: read it (creating it with defaults the first time) and apply changes.
    void load_settings();
    void apply_settings(const Settings& changed);
    void open_settings_window();
    // A change made in the settings window: save it to settings.json and apply it.
    void change_settings(const Settings& changed);
    // Preview from the settings window: show `video` on the desktop now, looping, with no
    // rotation, until end_preview() (Apply, or the window closes) brings back what was playing.
    void preview(const VideoSource& video);
    void end_preview();
    // Tray "Next wallpaper": whether it can do anything now, and doing it (every monitor).
    [[nodiscard]] bool can_skip() const;
    // All groups, or only groups_[*group].
    void next_wallpaper(std::optional<std::size_t> group = std::nullopt);
    // "Monitor 2" / "Monitors 1 + 3": a group's name in the tray menu.
    [[nodiscard]] std::wstring group_title(const Group& group) const;
    // The video to play alone on all monitors (settings "only_video"), if it is set and in
    // the folder.
    [[nodiscard]] std::optional<std::filesystem::path> only_video() const;
    // The video `group` plays alone (only_video, else its "only_videos" entry), if it is set
    // and in the folder.
    [[nodiscard]] std::optional<std::filesystem::path> only_video_for(const Group& group) const;
    // "Play now" from the settings window: the video named `name` (in the folder) plays now on
    // every group, or on the group with Video `letter`; the rotation goes on from it. Groups
    // that play only one video keep it.
    void play_now(const std::wstring& name, const std::optional<std::wstring>& letter);
    // only_videos changed: groups that now play only one video switch to it, the others rotate.
    void apply_pins();
    // Tells the engines what comes next: nothing (only one video) or the folder's playlist.
    void apply_rotation();
    // The settings window closed: end a preview, and go back to the applied audio (the window
    // plays mute/volume changes at once, before they are applied).
    void settings_window_closed();
    // Settings that apply whatever plays: audio, start with Windows.
    void apply_general_settings();
    // Sound comes from the main monitor's video only (several at once would mix).
    void apply_audio(bool muted, int volume);

    // Pause rule, per monitor: re-checks which monitors a window covers, then applies all
    // reasons.
    void check_coverage();
    void update_pause();
    // Memory saving mode: a group whose monitors have all been covered for a while
    // unloads its video (VideoEngine::release); uncovered, or the setting off, loads it again.
    // Starts or stops each group's timer for that.
    void update_release();
    void on_release_timer(Group& group);

    // After sleep, unlock or display on, Explorer's static wallpaper can end up above our
    // video. Checks now and once more a little later (Explorer may reorder after us), and
    // puts our windows back below the icons if needed.
    void check_stacking(const wchar_t* reason);
    void check_stacking_now();
    // Lists the monitors again and logs what changed (all of them the first time).
    void update_monitors();
    // Monitors added, removed or moved: groups again, then attach all of them.
    void on_display_change();
    // One group per Video letter for the monitors now (plan_groups). A group with the same
    // letter and the same monitors keeps its engine and what it plays; others are new.
    // Returns true if a group was added or removed (then the caller attaches again).
    bool rebuild_groups();
    // Puts every engine whose windows are not exactly on its monitor there again. Needed
    // because Explorer moves the desktop window (and our windows inside it) AFTER a display
    // change, sometimes while we are attaching (a monitor added on the left: 2026-12-02).
    void check_placement(const wchar_t* reason);

    [[nodiscard]] std::vector<MonitorInfo> screen_monitors() const;
    std::unique_ptr<Group> make_group(const MonitorGroup& plan,
                                      const std::vector<MonitorInfo>& monitors);
    // "monitor 2: " in front of each engine's log lines, or nothing with one monitor.
    void relabel();
    // "monitor" with one monitor, "monitor 2" with several: for log lines.
    [[nodiscard]] std::wstring monitor_name(const MonitorInfo& monitor) const;
    // "" with one group, else "monitor 2: " / "monitors 1+3: ": log prefix for a group.
    [[nodiscard]] std::wstring group_label(const Group& group) const;
    [[nodiscard]] bool any_playing() const;
    [[nodiscard]] bool all_alive() const;

    HINSTANCE instance_;
    HWND hwnd_ = nullptr;
    UINT taskbar_created_ = 0;  // message number Windows assigns to "TaskbarCreated"
    CommandLine start_;
    std::unique_ptr<TrayIcon> tray_;
    std::vector<std::unique_ptr<Group>> groups_;  // sorted by letter
    // A group rebuilt with other monitors (a letter changed) goes on with the video its
    // letter played before, instead of jumping to a new one. Used once by start_players().
    std::map<std::wstring, VideoSource> carry_over_;
    // Timer ids for the next Group: 100, 101, ... (the app's own timers are 1-9).
    UINT_PTR next_timer_id_ = 100;
    std::unique_ptr<Playlist> playlist_;  // with --folder
    std::vector<MonitorInfo> monitors_;   // as last listed (start, display changes)
    std::unique_ptr<FolderWatcher> folder_watcher_;
    std::filesystem::path watched_folder_;  // the folder folder_watcher_ watches
    Settings settings_;
    std::filesystem::path settings_file_;
    std::unique_ptr<FolderWatcher> settings_watcher_;
    std::unique_ptr<SettingsWindow> settings_window_;  // created the first time it is opened
    int attach_attempts_ = 0;
    bool attached_ = false;  // the last attach of all groups succeeded
    bool quitting_ = false;  // the controller window is gone: leave the message loop
    bool previewing_ = false;

    std::unique_ptr<WindowEvents> events_;
    HPOWERNOTIFY display_notify_ = nullptr;
    // Reasons to pause for every monitor (each also has its own `covered`).
    bool locked_ = false;        // the session is locked (lock screen)
    bool display_off_ = false;   // the monitor is off (power saving)
};

}  // namespace wallflow::win
