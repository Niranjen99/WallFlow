#include "wallflow/monitors.hpp"

#include <algorithm>
#include <cstdlib>

namespace wallflow {

namespace {

// Twice the centre, so it stays a whole number (only differences and signs are used).
long centre2_x(const Rect& r) { return r.left + r.right; }
long centre2_y(const Rect& r) { return r.top + r.bottom; }

enum class Side { Left, Right, Above, Below };

// Which side of `reference` the centre of `r` is on: the axis it is further along wins, so a
// monitor diagonally up-left but mostly left counts as "left".
Side side_of(const Rect& r, const Rect& reference) {
    const long dx = centre2_x(r) - centre2_x(reference);
    const long dy = centre2_y(r) - centre2_y(reference);
    if (std::labs(dx) >= std::labs(dy)) {
        return dx < 0 ? Side::Left : Side::Right;
    }
    return dy < 0 ? Side::Above : Side::Below;
}

// How far `r` is from `reference` along the axis of `side`.
long distance(const Rect& r, const Rect& reference, Side side) {
    return side == Side::Left || side == Side::Right ? std::labs(centre2_x(r) - centre2_x(reference))
                                                     : std::labs(centre2_y(r) - centre2_y(reference));
}

const wchar_t* side_name(Side side) {
    switch (side) {
        case Side::Left:
            return L"left";
        case Side::Right:
            return L"right";
        case Side::Above:
            return L"above";
        case Side::Below:
            return L"below";
    }
    return L"";
}

}  // namespace

std::vector<MonitorInfo> in_display_order(std::span<const MonitorInfo> monitors) {
    std::vector<MonitorInfo> sorted(monitors.begin(), monitors.end());
    std::stable_sort(sorted.begin(), sorted.end(), [](const MonitorInfo& a, const MonitorInfo& b) {
        if (a.rect.left != b.rect.left) {
            return a.rect.left < b.rect.left;
        }
        return a.rect.top < b.rect.top;
    });
    return sorted;
}

std::wstring position_name(const MonitorInfo& monitor, std::span<const MonitorInfo> monitors) {
    if (monitor.primary) {
        return L"main";
    }
    const auto main = std::find_if(monitors.begin(), monitors.end(), [](const MonitorInfo& m) { return m.primary; });
    if (main == monitors.end()) {
        return L"";  // Windows always has a primary monitor; nothing sensible to say without one
    }
    const Side side = side_of(monitor.rect, main->rect);
    const long mine = distance(monitor.rect, main->rect, side);
    std::wstring name;
    for (const MonitorInfo& other : monitors) {
        if (other.primary || other.id == monitor.id) {
            continue;
        }
        if (side_of(other.rect, main->rect) == side && distance(other.rect, main->rect, side) < mine) {
            name += L"far ";  // another monitor sits between this one and the main one
        }
    }
    return name + side_name(side);
}

std::wstring describe(const MonitorInfo& monitor, std::span<const MonitorInfo> monitors) {
    const std::wstring position = position_name(monitor, monitors);
    const std::wstring size = std::to_wstring(monitor.rect.right - monitor.rect.left) + L"×" +
                              std::to_wstring(monitor.rect.bottom - monitor.rect.top);
    return position.empty() ? size : position + L", " + size;
}

Rect to_window_coords(const Rect& screen, long origin_x, long origin_y) {
    return {screen.left - origin_x, screen.top - origin_y, screen.right - origin_x, screen.bottom - origin_y};
}

MonitorChanges compare_monitors(std::span<const MonitorInfo> before, std::span<const MonitorInfo> now) {
    auto find = [](std::span<const MonitorInfo> list, const std::wstring& id) {
        return std::find_if(list.begin(), list.end(), [&](const MonitorInfo& m) { return m.id == id; });
    };
    MonitorChanges changes;
    for (const MonitorInfo& m : now) {
        const auto old = find(before, m.id);
        if (old == before.end()) {
            changes.added.push_back(m);
        } else if (old->rect != m.rect || old->dpi != m.dpi || old->primary != m.primary) {
            changes.moved.push_back(m);
        } else {
            changes.same.push_back(m);
        }
    }
    for (const MonitorInfo& m : before) {
        if (find(now, m.id) == now.end()) {
            changes.removed.push_back(m);
        }
    }
    return changes;
}

}  // namespace wallflow
