#include "wallflow/monitor_form.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace wallflow {

Timing timing_of(std::span<const MonitorGroup> groups) {
    std::set<int> timers;
    for (const MonitorGroup& group : groups) {
        timers.insert(group.timer);
    }
    if (timers.size() <= 1) {
        return Timing::Together;
    }
    return timers.size() == groups.size() ? Timing::Spread : Timing::Custom;
}

std::vector<std::wstring> letter_choices(std::size_t monitor_count) {
    std::vector<std::wstring> letters;
    for (std::size_t i = 0; i < std::min<std::size_t>(std::max<std::size_t>(monitor_count, 1), 26); ++i) {
        letters.push_back(std::wstring(1, static_cast<wchar_t>(L'A' + i)));
    }
    return letters;
}

void set_monitor_letter(Settings& settings, std::span<const MonitorInfo> monitors,
                        std::size_t index, const std::wstring& letter) {
    if (index >= monitors.size() || !is_video_letter(letter)) {
        return;
    }
    // Pin every monitor's letter as the window shows it now, then change the one.
    for (const MonitorGroup& group : plan_groups(monitors, settings)) {
        for (const std::size_t i : group.monitors) {
            settings.monitor_videos[monitors[i].id] = group.letter;
        }
    }
    settings.monitor_videos[monitors[index].id] = letter;

    std::set<std::wstring> used;
    for (const MonitorInfo& monitor : monitors) {
        used.insert(settings.monitor_videos[monitor.id]);
    }
    std::erase_if(settings.video_timers, [&used](const auto& entry) { return used.count(entry.first) == 0; });
}

void set_switch_together(Settings& settings, bool on) {
    settings.switch_together = on;
    settings.video_timers.clear();
}

void set_group_timer(Settings& settings, std::span<const MonitorInfo> monitors,
                     const std::wstring& letter, int timer) {
    if (timer < 1 || timer > 26) {
        return;
    }
    for (const MonitorGroup& group : plan_groups(monitors, settings)) {
        settings.video_timers[group.letter] = group.timer;
    }
    settings.video_timers[letter] = timer;
}

std::wstring group_monitors_text(const MonitorGroup& group) {
    std::wstring numbers;
    for (const std::size_t i : group.monitors) {
        numbers += (numbers.empty() ? L"" : L" + ") + std::to_wstring(i + 1);
    }
    return (group.monitors.size() == 1 ? L"Monitor " : L"Monitors ") + numbers;
}

std::vector<Rect> fit_layout(std::span<const MonitorInfo> monitors, int width, int height, int gap) {
    if (monitors.empty() || width <= 0 || height <= 0) {
        return {};
    }
    Rect all = monitors.front().rect;
    for (const MonitorInfo& m : monitors) {
        all.left = std::min(all.left, m.rect.left);
        all.top = std::min(all.top, m.rect.top);
        all.right = std::max(all.right, m.rect.right);
        all.bottom = std::max(all.bottom, m.rect.bottom);
    }
    const double scale = std::min(static_cast<double>(width) / (all.right - all.left),
                                  static_cast<double>(height) / (all.bottom - all.top));
    const long used_w = std::lround(static_cast<double>(all.right - all.left) * scale);
    const long used_h = std::lround(static_cast<double>(all.bottom - all.top) * scale);
    const long x0 = (width - used_w) / 2;
    const long y0 = (height - used_h) / 2;
    auto at_x = [&](long x) { return x0 + std::lround(static_cast<double>(x - all.left) * scale); };
    auto at_y = [&](long y) { return y0 + std::lround(static_cast<double>(y - all.top) * scale); };

    // Does another monitor share this edge (same line, overlapping along it)?
    auto touches = [&monitors](const Rect& a, int side) {
        return std::any_of(monitors.begin(), monitors.end(), [&](const MonitorInfo& other) {
            const Rect& b = other.rect;
            const bool along_y = a.top < b.bottom && b.top < a.bottom;
            const bool along_x = a.left < b.right && b.left < a.right;
            switch (side) {
                case 0: return along_y && b.right == a.left;
                case 1: return along_x && b.bottom == a.top;
                case 2: return along_y && b.left == a.right;
                default: return along_x && b.top == a.bottom;
            }
        });
    };
    const long half = gap / 2;
    const long rest = gap - half;
    std::vector<Rect> result;
    for (const MonitorInfo& m : monitors) {
        Rect r{at_x(m.rect.left), at_y(m.rect.top), at_x(m.rect.right), at_y(m.rect.bottom)};
        if (touches(m.rect, 0)) r.left += half;
        if (touches(m.rect, 1)) r.top += half;
        if (touches(m.rect, 2)) r.right -= rest;
        if (touches(m.rect, 3)) r.bottom -= rest;
        result.push_back(r);
    }
    return result;
}

}  // namespace wallflow
