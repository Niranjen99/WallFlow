#pragma once

#include <span>
#include <string>
#include <vector>

#include "wallflow/coverage.hpp"  // Rect

namespace wallflow {

// One monitor as Windows reports it, collected by the Win32 code (win/monitor_list). Plain
// data, so the rules below can be tested with made-up layouts.
struct MonitorInfo {
    // Stays the same while the same monitor is plugged into the same port, across replugs and
    // restarts (the monitor's device interface path). Settings are stored under it.
    std::wstring id;
    // "\\.\DISPLAY2": what Windows calls the output right now. Can change; for logs only.
    std::wstring device;
    Rect rect;          // screen coordinates in real pixels (may be negative: left of / above the main one)
    unsigned dpi = 96;  // 96 = 100% scaling, 144 = 150%
    bool primary = false;
    friend bool operator==(const MonitorInfo&, const MonitorInfo&) = default;
};

// The monitors in the order the user sees them numbered (Monitor 1, 2, ...): left to right,
// and top to bottom for monitors that start at the same x.
std::vector<MonitorInfo> in_display_order(std::span<const MonitorInfo> monitors);

// Where `monitor` is, in words, for the settings window and the tray: "main" for the primary
// one, else "left" / "right" / "above" / "below" the main one (whichever its centre is
// furthest towards), with "far " added for each monitor that is between it and the main one
// in the same direction ("far left").
std::wstring position_name(const MonitorInfo& monitor, std::span<const MonitorInfo> monitors);

// "left, 2560×1440": position_name() plus the size, for labels and the log.
std::wstring describe(const MonitorInfo& monitor, std::span<const MonitorInfo> monitors);

// `screen` (screen coordinates) relative to a window whose top-left corner is at `origin` on
// the screen: where a child window must be placed inside that parent. Our wallpaper windows
// are children of Progman, whose top-left follows the left-most / top-most monitor.
Rect to_window_coords(const Rect& screen, long origin_x, long origin_y);

// What changed between two monitor lists, matched by id.
struct MonitorChanges {
    std::vector<MonitorInfo> added;    // in `now`, not in `before`
    std::vector<MonitorInfo> removed;  // in `before`, not in `now`
    std::vector<MonitorInfo> moved;    // in both, with another rectangle, scaling or primary flag (as in `now`)
    std::vector<MonitorInfo> same;     // in both, unchanged
    [[nodiscard]] bool any() const { return !added.empty() || !removed.empty() || !moved.empty(); }
};
MonitorChanges compare_monitors(std::span<const MonitorInfo> before, std::span<const MonitorInfo> now);

}  // namespace wallflow
