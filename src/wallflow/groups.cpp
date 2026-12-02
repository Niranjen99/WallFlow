#include "wallflow/groups.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace wallflow {

bool is_video_letter(std::wstring_view letter) {
    return letter.size() == 1 && letter[0] >= L'A' && letter[0] <= L'Z';
}

std::vector<MonitorGroup> plan_groups(std::span<const MonitorInfo> monitors,
                                      const Settings& settings) {
    // 1. A letter for every monitor.
    std::vector<std::wstring> letters(monitors.size());
    std::set<std::wstring> taken;
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        const auto set = settings.monitor_videos.find(monitors[i].id);
        if (set != settings.monitor_videos.end() && is_video_letter(set->second)) {
            letters[i] = set->second;
            taken.insert(set->second);
        }
    }
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        if (!letters[i].empty()) {
            continue;
        }
        std::wstring letter = L"A";
        // At most 26 letters; with more monitors than that the rest share Z (never happens).
        while (taken.count(letter) != 0 && letter[0] < L'Z') {
            ++letter[0];
        }
        letters[i] = letter;
        taken.insert(letter);
    }

    // 2. One group per letter; std::map keeps the letters sorted.
    std::map<std::wstring, MonitorGroup> by_letter;
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        MonitorGroup& group = by_letter[letters[i]];
        group.letter = letters[i];
        group.monitors.push_back(i);
    }

    // 3. A timer for every group.
    std::set<int> used_timers;
    for (const auto& [letter, group] : by_letter) {
        if (const auto t = settings.video_timers.find(letter); t != settings.video_timers.end()) {
            used_timers.insert(t->second);
        }
    }
    for (auto& [letter, group] : by_letter) {
        if (const auto t = settings.video_timers.find(letter); t != settings.video_timers.end()) {
            group.timer = t->second;
        } else if (settings.switch_together) {
            group.timer = 1;
        } else {
            int timer = 1;
            while (used_timers.count(timer) != 0) {
                ++timer;
            }
            group.timer = timer;
        }
        used_timers.insert(group.timer);
    }

    // 4. Offsets: the timers actually in use, in order, spread evenly over the interval.
    std::set<int> in_use;
    for (const auto& [letter, group] : by_letter) {
        in_use.insert(group.timer);
    }
    std::vector<MonitorGroup> groups;
    for (auto& [letter, group] : by_letter) {
        const auto index = std::distance(in_use.begin(), in_use.find(group.timer));
        group.offset = static_cast<double>(index) / static_cast<double>(in_use.size());
        groups.push_back(std::move(group));
    }
    return groups;
}

}  // namespace wallflow
