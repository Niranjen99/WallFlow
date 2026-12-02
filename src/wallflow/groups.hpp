#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include "wallflow/monitors.hpp"
#include "wallflow/settings.hpp"

namespace wallflow {

// Monitors that show the same video: one group per Video letter (settings "monitors"). A group
// plays one video on all its monitors, in sync, and switches on its timer.
struct MonitorGroup {
    std::wstring letter;                 // "A", "B", ...
    std::vector<std::size_t> monitors;   // indices into the monitor list, in that list's order
    int timer = 1;                       // groups with the same timer switch at the same moment
    // How much later than the interval this group's FIRST switch comes, as a fraction of the
    // interval (0 <= offset < 1). Timer i of n timers in use gets i / n, so the switches are
    // spread evenly over the interval instead of all loading at once.
    double offset = 0;

    friend bool operator==(const MonitorGroup&, const MonitorGroup&) = default;
};

// The groups for `monitors` (in display order, as in_display_order gives them), sorted by letter.
//
// Letters: a monitor listed in settings.monitor_videos gets its letter; every other monitor
// gets the first letter no other monitor has, in display order (so by default every monitor
// has its own video: A, B, C).
//
// Timers: a letter listed in settings.video_timers gets that timer. Every other group gets
// timer 1 if settings.switch_together, else the smallest timer no other group has (so by
// default every group has its own timer: switches spread out).
std::vector<MonitorGroup> plan_groups(std::span<const MonitorInfo> monitors,
                                      const Settings& settings);

// True for a valid Video letter: one character, A to Z.
bool is_video_letter(std::wstring_view letter);

}  // namespace wallflow
