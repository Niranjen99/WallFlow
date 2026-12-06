#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "wallflow/groups.hpp"
#include "wallflow/settings.hpp"

namespace wallflow {

// The settings window's logic, without any window: what a typed field means, and how an edit
// changes the settings. Kept here so it can be unit tested.

// A time as the window shows it: 90 -> L"1:30". Nothing -> empty text.
std::wstring time_text(double seconds);
std::wstring time_text(std::optional<double> seconds);
// A number of seconds as plain text: 300 -> L"300", 2.5 -> L"2.5".
std::wstring seconds_text(double seconds);

// The "play each video for ... seconds" field: seconds (300), or minutes:seconds (5:00) also
// works. Either `seconds` is set, or `error` says what is wrong.
struct IntervalField {
    std::optional<double> seconds;
    std::wstring error;
};
IntervalField read_interval(std::wstring_view text);

// What the time fields accept as typed or pasted: digits and ':' (minutes:seconds), and '.' too
// when `decimals` (the loop fields: 4.5). The duration field takes whole seconds only.
bool time_char_allowed(wchar_t c, bool decimals);
// What a paste puts into a time field: `text` without surrounding spaces, or nothing (the paste
// is refused) if it has a character the field does not accept. Refused rather than filtered:
// dropping the '.' from "4.5" would paste 45.
std::optional<std::wstring> pasted_time_text(std::wstring_view text, bool decimals);

// The loop start and end fields of one video. An empty field means "not set" (start of the
// video / end of the video); both empty means the whole video loops.
struct LoopFields {
    std::optional<LoopSetting> loop;
    std::wstring error;
};
LoopFields read_loop(std::wstring_view start, std::wstring_view end);

// Sets the loop of the video named `file_name`, replacing an entry that differs only in case
// ("Clip.MP4" vs "clip.mp4"). A loop with neither start nor end removes the entry.
void set_loop(Settings& settings, const std::wstring& file_name, const LoopSetting& loop);

// Turns compatible (Vulkan) decoding on or off for the video named `file_name`, replacing an
// entry that differs only in case.
void set_compatible(Settings& settings, const std::wstring& file_name, bool on);

// One line of the window's video list.
struct VideoRow {
    std::wstring name;   // file name, e.g. L"goku.mp4"
    std::wstring start;  // loop start as text, empty = from the beginning
    std::wstring end;    // loop end as text, empty = to the end
    bool compatible = false;
    bool only = false;  // the one video that plays (Settings::only_video)
    std::wstring only_on;  // Video letters of the groups that play only this video: "B", "A, C"
};

// "Play only this video" with several monitors. The choice for `file`: nothing = off, an
// empty letter = all monitors (Settings::only_video), else the Video letter of the group that
// plays only it (Settings::only_videos; the first one if several do).
std::optional<std::wstring> only_choice(const Settings& settings, std::wstring_view file);
// Sets that choice. All monitors replaces every group's own "only" video (it would override
// them anyway); one group turns "all monitors" off. Names match ignoring case.
void set_only_choice(Settings& settings, const std::wstring& file,
                     const std::optional<std::wstring>& letter);

// The list's "Options" column for a row: "Only this" / "Only on B", "Compatible", both, or
// empty.
std::wstring options_text(const VideoRow& row);
// `monitors`: how many are connected (with one, no row is marked "Only on A": see
// Settings::per_monitor_counts).
std::vector<VideoRow> video_rows(const std::vector<std::filesystem::path>& videos,
                                 const Settings& settings, std::size_t monitors);
// True when no monitor rotates: every group plays only one video (Settings::only_video_for)
// that is in the list. Then Duration, Shuffle and Wait for the loop do nothing, and the window
// greys them out. A pin to a file that is not in the folder does not count: that group rotates.
bool nothing_rotates(const std::vector<VideoRow>& rows, std::span<const MonitorGroup> groups,
                     const Settings& settings, std::size_t monitors);

// Sets every row's `only` and `only_on` from `settings` again (after an "only" choice or the
// number of monitors changed).
void refresh_only_marks(std::vector<VideoRow>& rows, const Settings& settings, std::size_t monitors);

}  // namespace wallflow
