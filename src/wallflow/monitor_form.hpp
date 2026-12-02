#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include "wallflow/coverage.hpp"  // Rect
#include "wallflow/groups.hpp"
#include "wallflow/monitors.hpp"
#include "wallflow/settings.hpp"

namespace wallflow {

// The settings window's Monitors section, without any window: what its controls show and how
// an edit changes the settings. Kept here so it can be unit tested. `monitors` is always the
// list in display order (Monitor 1, 2, ...), as in_display_order gives it.

// What the "Switch all groups at the same time" switch shows.
enum class Timing {
    Together,  // on: every group on one timer
    Spread,    // off: every group on its own timer (the default)
    Custom,    // some groups share a timer, some do not (set in Advanced timing)
};
Timing timing_of(std::span<const MonitorGroup> groups);

// The Video letters the window offers: one per monitor ("A", "B", ... for 3 monitors: A to C),
// which is enough for every monitor to have its own.
std::vector<std::wstring> letter_choices(std::size_t monitor_count);

// Monitor `index` shows the video of `letter` from now on. All monitors' letters are stored
// explicitly (so no other monitor's default letter shifts), and timers of letters no monitor
// uses any more are dropped.
void set_monitor_letter(Settings& settings, std::span<const MonitorInfo> monitors,
                        std::size_t index, const std::wstring& letter);

// The switch: on = all groups on one timer, off = each group on its own. Either way the
// Advanced timing choices are cleared (the switch is the simple version of them).
void set_switch_together(Settings& settings, bool on);

// Advanced timing: the group with `letter` switches on `timer`. Every group's timer is stored
// explicitly, so the others keep the timers they had.
void set_group_timer(Settings& settings, std::span<const MonitorInfo> monitors,
                     const std::wstring& letter, int timer);

// "Monitor 2" or "Monitors 1 + 3": the monitors of a group, numbered in display order.
std::wstring group_monitors_text(const MonitorGroup& group);

// The layout picture: every monitor's rectangle scaled into a box of width x height (whole
// pixels, centred, aspect ratio kept, `gap` pixels between monitors that touch, so they read as
// separate screens).
std::vector<Rect> fit_layout(std::span<const MonitorInfo> monitors, int width, int height, int gap);

}  // namespace wallflow
