#include "wallflow/settings_form.hpp"

#include <algorithm>

#include <cmath>
#include <cwctype>
#include <iterator>

#include "wallflow/loop_range.hpp"

namespace wallflow {

namespace {

std::wstring_view trim(std::wstring_view text) {
    while (!text.empty() && std::iswspace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::iswspace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

bool same_name(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) {
            return false;
        }
    }
    return true;
}

constexpr wchar_t kTimeHelp[] = L"Use seconds (90 or 4.5) or minutes:seconds (1:30).";

}  // namespace

std::wstring time_text(double seconds) {
    const std::string text = format_time(seconds);  // ASCII only: digits, ':' and '.'
    return std::wstring(text.begin(), text.end());
}

std::wstring time_text(std::optional<double> seconds) {
    return seconds ? time_text(*seconds) : std::wstring();
}

std::wstring seconds_text(double seconds) {
    // Whole milliseconds, then trailing zeros dropped: 2.5 -> "2.5", 300 -> "300".
    const auto ms = static_cast<long long>(std::llround(seconds * 1000));
    std::wstring text = std::to_wstring(ms / 1000);
    if (ms % 1000 != 0) {
        std::wstring fraction = std::to_wstring(1000 + ms % 1000).substr(1);  // 5 -> "005"
        while (fraction.back() == L'0') {
            fraction.pop_back();
        }
        text += L"." + fraction;
    }
    return text;
}

IntervalField read_interval(std::wstring_view text) {
    text = trim(text);
    if (text.empty()) {
        return {std::nullopt, L"Enter how many seconds each video plays, for example 300."};
    }
    const std::optional<double> seconds = parse_time(text);
    if (!seconds) {
        return {std::nullopt, L"Not a number of seconds. Type for example 30 or 300."};
    }
    if (*seconds < kMinInterval) {
        return {std::nullopt, L"Each video plays at least 10 seconds."};
    }
    return {seconds, {}};
}

bool time_char_allowed(wchar_t c, bool decimals) {
    return (c >= L'0' && c <= L'9') || c == L':' || (decimals && c == L'.');
}

std::optional<std::wstring> pasted_time_text(std::wstring_view text, bool decimals) {
    text = trim(text);
    for (const wchar_t c : text) {
        if (!time_char_allowed(c, decimals)) {
            return std::nullopt;
        }
    }
    return std::wstring(text);
}

LoopFields read_loop(std::wstring_view start_text, std::wstring_view end_text) {
    start_text = trim(start_text);
    end_text = trim(end_text);
    LoopSetting loop;
    if (!start_text.empty()) {
        loop.start = parse_time(start_text);
        if (!loop.start) {
            return {std::nullopt, std::wstring(L"The loop start is not a time. ") + kTimeHelp};
        }
    }
    if (!end_text.empty()) {
        loop.end = parse_time(end_text);
        if (!loop.end) {
            return {std::nullopt, std::wstring(L"The loop end is not a time. ") + kTimeHelp};
        }
    }
    // Same rule as resolve_loop(), told to the user instead of silently looping the whole video.
    // (Whether the times fit inside the video is only known once it plays.)
    if (loop.start && loop.end && *loop.end < *loop.start + kMinLoopSeconds) {
        return {std::nullopt, L"The loop end must be at least half a second after the start."};
    }
    return {loop, {}};
}

void set_loop(Settings& settings, const std::wstring& file_name, const LoopSetting& loop) {
    // std::erase_if on a map (C++20): removes every entry the lambda says yes to.
    std::erase_if(settings.loops, [&](const auto& entry) { return same_name(entry.first, file_name); });
    if (loop.start || loop.end) {
        settings.loops[file_name] = loop;
    }
}

void set_compatible(Settings& settings, const std::wstring& file_name, bool on) {
    std::erase_if(settings.compatible_decoding, [&](const std::wstring& name) { return same_name(name, file_name); });
    if (on) {
        settings.compatible_decoding.insert(file_name);
    }
}

std::vector<VideoRow> video_rows(const std::vector<std::filesystem::path>& videos,
                                 const Settings& settings, std::size_t monitors) {
    std::vector<VideoRow> rows;
    rows.reserve(videos.size());
    for (const std::filesystem::path& video : videos) {
        const LoopSetting loop = settings.loop_for(video);
        const std::wstring name = video.filename().wstring();
        rows.push_back({name, time_text(loop.start), time_text(loop.end), settings.compatible_for(video)});
    }
    refresh_only_marks(rows, settings, monitors);
    return rows;
}

void refresh_only_marks(std::vector<VideoRow>& rows, const Settings& settings, std::size_t monitors) {
    for (VideoRow& row : rows) {
        row.only = same_name(row.name, settings.only_video);
        row.only_on.clear();
        if (!settings.only_video.empty() || !Settings::per_monitor_counts(monitors)) {
            continue;  // one video on all monitors, or one monitor: the groups' own do not play
        }
        for (const auto& [letter, file] : settings.only_videos) {
            if (same_name(file, row.name)) {
                row.only_on += (row.only_on.empty() ? L"" : L", ") + letter;
            }
        }
    }
}

bool nothing_rotates(const std::vector<VideoRow>& rows, std::span<const MonitorGroup> groups,
                     const Settings& settings, std::size_t monitors) {
    auto plays_one = [&](const MonitorGroup& group) {
        const std::wstring only = settings.only_video_for(group.letter, monitors);
        return !only.empty() &&
               std::any_of(rows.begin(), rows.end(), [&](const VideoRow& row) { return same_name(row.name, only); });
    };
    return !groups.empty() && std::all_of(groups.begin(), groups.end(), plays_one);
}

std::wstring options_text(const VideoRow& row) {
    const std::wstring only = row.only ? L"Only this" : row.only_on.empty() ? L"" : L"Only on " + row.only_on;
    if (!only.empty() && row.compatible) {
        return (row.only ? std::wstring(L"Only") : only) + L", compatible";
    }
    if (!only.empty()) {
        return only;
    }
    return row.compatible ? L"Compatible" : L"";
}

std::optional<std::wstring> only_choice(const Settings& settings, std::wstring_view file) {
    if (same_name(settings.only_video, file)) {
        return std::wstring();
    }
    if (!settings.only_video.empty()) {
        return std::nullopt;  // another video plays on all monitors: this one nowhere
    }
    for (const auto& [letter, pinned] : settings.only_videos) {
        if (same_name(pinned, file)) {
            return letter;
        }
    }
    return std::nullopt;
}

void set_only_choice(Settings& settings, const std::wstring& file,
                     const std::optional<std::wstring>& letter) {
    if (same_name(settings.only_video, file)) {
        settings.only_video.clear();
    }
    std::erase_if(settings.only_videos, [&](const auto& entry) { return same_name(entry.second, file); });
    if (!letter) {
        return;  // off
    }
    if (letter->empty()) {
        settings.only_video = file;
        settings.only_videos.clear();
    } else {
        settings.only_video.clear();
        settings.only_videos[*letter] = file;
    }
}

}  // namespace wallflow
