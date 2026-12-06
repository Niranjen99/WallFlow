#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "wallflow/loop_range.hpp"

namespace wallflow {

// Everything the user can set. Stored as %APPDATA%\WallFlow\settings.json, for example:
//
//   {
//     "folder": "C:\\Users\\me\\Videos\\Wallpapers",
//     "interval": "5:00",
//     "shuffle": true,
//     "mute": true,
//     "volume": 50,
//     "lock_screen_picture": false,
//     "start_with_windows": false,
//     "memory_saving_mode": false,
//     "videos": {
//       "goku-hero.mp4": { "start": "0:02", "end": "0:05" },
//       "glitchy.mp4": { "compatible_decoding": true }
//     },
//     "monitors": { "<monitor id>": "A", "<other monitor id>": "A" },
//     "switch_together": false,
//     "timers": { "A": 1, "B": 2 },
//     "timer_durations": { "2": "10:00" },
//     "only_videos": { "B": "koi-pond.webm" }
//   }
//
// Every field is optional; a missing or invalid one keeps its default.
struct Settings {
    std::filesystem::path folder;    // videos to rotate through; empty = none chosen yet
    double interval = 300;           // seconds of playing time per video
    bool shuffle = false;
    // false: switch when the interval is up, even mid-video. true: only at the end of a loop.
    bool wait_for_loop_end = false;
    bool mute = true;
    int volume = 50;                 // 0 to 100, used when not muted
    bool lock_screen_picture = false;
    bool start_with_windows = false;
    // Memory saving mode (experimental): unload the video of monitors a window has covered for
    // a while (a game), which frees its GPU memory and some RAM. Not seamless: it comes back
    // from its loop start, and the normal Windows wallpaper shows while it loads (about 0.6 s).
    bool memory_saving_mode = false;
    // Loop range per video, by file name (matched ignoring case).
    std::map<std::wstring, LoopSetting> loops;
    // Videos decoded with Vulkan instead of DirectX, by file name (matched ignoring case).
    // For videos the GPU's DirectX decoder shows with corrupted blocks.
    std::set<std::wstring> compatible_decoding;
    // Play only this video of the folder (file name), looping, with no rotation. Empty, or a
    // file that is not in the folder: rotate through the folder as usual.
    std::wstring only_video;
    // Video letter per monitor (MonitorInfo::id): monitors with the same letter show the same
    // video (see plan_groups). Monitors not listed get a letter of their own.
    std::map<std::wstring, std::wstring> monitor_videos;
    // true: every group switches at the same moment. false: each on its own timer, spread
    // over the interval (lighter: the switches do not all load at once).
    bool switch_together = false;
    // Advanced timing: timer per Video letter (groups on the same timer switch together).
    // Letters not listed follow switch_together.
    std::map<std::wstring, int> video_timers;
    // Advanced timing: seconds per timer (1 to 26), at least kMinInterval. A timer not listed
    // switches every `interval`.
    std::map<int, double> timer_durations;
    // Play only one video on one group of monitors, by Video letter (file names). The other
    // groups keep rotating. only_video (all monitors), when set, comes first.
    std::map<std::wstring, std::wstring> only_videos;

    // The loop setting for `video`, or none.
    [[nodiscard]] LoopSetting loop_for(const std::filesystem::path& video) const;
    [[nodiscard]] bool compatible_for(const std::filesystem::path& video) const;
    // How long a video plays on `timer` with `monitors` monitors connected: its own duration,
    // or the interval.
    [[nodiscard]] double interval_for_timer(int timer, std::size_t monitors) const;
    // The one video the group with Video `letter` plays (only_video, else only_videos), or
    // empty: it rotates.
    [[nodiscard]] std::wstring only_video_for(std::wstring_view letter, std::size_t monitors) const;
    // The per-monitor settings (timer_durations, only_videos) count only with 2 or more
    // monitors. With one monitor the window shows no control for them, so a leftover from a
    // multi-monitor setup would act without the user being able to see or change it. They stay
    // in the file and count again when a second monitor comes back.
    [[nodiscard]] static bool per_monitor_counts(std::size_t monitors) { return monitors > 1; }

    friend bool operator==(const Settings&, const Settings&) = default;
};

inline constexpr double kMinInterval = 10;  // seconds; shorter is almost certainly a typo

struct ParsedSettings {
    Settings settings;
    bool valid_json = true;             // false: the text was not JSON at all (e.g. mid-edit)
    std::vector<std::string> warnings;  // one per value that was ignored, for the log
};

// Reads settings from JSON text. Never throws. Comments (// and /* */) are allowed, so users
// can annotate the file.
ParsedSettings parse_settings(std::string_view json);

// Writes settings as indented JSON, times as "m:ss".
std::string settings_to_json(const Settings& settings);

// 90 -> "1:30", 3723.5 -> "1:02:03.5", 5 -> "0:05". parse_time() reads it back.
std::string format_time(double seconds);

}  // namespace wallflow
