#include <gtest/gtest.h>

#include <vector>

#include "wallflow/groups.hpp"

using wallflow::MonitorGroup;
using wallflow::MonitorInfo;
using wallflow::plan_groups;
using wallflow::Rect;
using wallflow::Settings;

namespace {

// Three monitors in display order (left, main, right), as the app passes them.
std::vector<MonitorInfo> three() {
    return {MonitorInfo{L"left", L"", Rect{-2560, 0, 0, 1440}, 120, false},
            MonitorInfo{L"main", L"", Rect{0, 0, 1920, 1080}, 96, true},
            MonitorInfo{L"right", L"", Rect{1920, 0, 3840, 1080}, 96, false}};
}

}  // namespace

TEST(Groups, ByDefaultEveryMonitorHasItsOwnVideoAndTimer) {
    const auto groups = plan_groups(three(), Settings{});
    ASSERT_EQ(groups.size(), 3u);
    EXPECT_EQ(groups[0], (MonitorGroup{L"A", {0}, 1, 0.0}));
    EXPECT_EQ(groups[1].letter, L"B");
    EXPECT_EQ(groups[1].timer, 2);
    EXPECT_DOUBLE_EQ(groups[1].offset, 1.0 / 3);
    EXPECT_EQ(groups[2].letter, L"C");
    EXPECT_DOUBLE_EQ(groups[2].offset, 2.0 / 3);
}

TEST(Groups, OneMonitorIsOneGroupWithNoOffset) {
    const auto groups = plan_groups(std::vector<MonitorInfo>{three()[1]}, Settings{});
    ASSERT_EQ(groups.size(), 1u);
    EXPECT_EQ(groups[0], (MonitorGroup{L"A", {0}, 1, 0.0}));
}

TEST(Groups, SameLetterSharesOneVideo) {
    Settings s;
    s.monitor_videos = {{L"left", L"A"}, {L"right", L"A"}};
    const auto groups = plan_groups(three(), s);
    ASSERT_EQ(groups.size(), 2u);
    EXPECT_EQ(groups[0].letter, L"A");
    EXPECT_EQ(groups[0].monitors, (std::vector<std::size_t>{0, 2}));
    // The unlisted main monitor gets the first free letter.
    EXPECT_EQ(groups[1].letter, L"B");
    EXPECT_EQ(groups[1].monitors, (std::vector<std::size_t>{1}));
    EXPECT_DOUBLE_EQ(groups[1].offset, 0.5);  // two timers: the second one half an interval later
}

TEST(Groups, NewMonitorsSkipLettersAlreadyChosen) {
    Settings s;
    s.monitor_videos = {{L"right", L"A"}};  // only the right one was set (others plugged in later)
    const auto groups = plan_groups(three(), s);
    ASSERT_EQ(groups.size(), 3u);
    EXPECT_EQ(groups[0].monitors, (std::vector<std::size_t>{2}));  // A = right
    EXPECT_EQ(groups[1].monitors, (std::vector<std::size_t>{0}));  // B = left
    EXPECT_EQ(groups[2].monitors, (std::vector<std::size_t>{1}));  // C = main
}

TEST(Groups, SwitchTogetherPutsEveryGroupOnTimer1) {
    Settings s;
    s.switch_together = true;
    for (const MonitorGroup& group : plan_groups(three(), s)) {
        EXPECT_EQ(group.timer, 1);
        EXPECT_DOUBLE_EQ(group.offset, 0.0);
    }
}

TEST(Groups, CustomTimersMixTogetherAndApart) {
    Settings s;
    s.video_timers = {{L"A", 1}, {L"B", 1}};  // A and B together; C not listed: its own timer
    const auto groups = plan_groups(three(), s);
    ASSERT_EQ(groups.size(), 3u);
    EXPECT_EQ(groups[0].timer, 1);
    EXPECT_EQ(groups[1].timer, 1);
    EXPECT_EQ(groups[2].timer, 2);
    EXPECT_DOUBLE_EQ(groups[0].offset, 0.0);
    EXPECT_DOUBLE_EQ(groups[1].offset, 0.0);
    EXPECT_DOUBLE_EQ(groups[2].offset, 0.5);
}

TEST(Groups, TimerNumbersOnlyOrderTheSwitches) {
    Settings s;
    s.video_timers = {{L"A", 4}, {L"B", 2}, {L"C", 4}};  // gaps in the numbers do not matter
    const auto groups = plan_groups(three(), s);
    EXPECT_DOUBLE_EQ(groups[1].offset, 0.0);  // timer 2 comes first
    EXPECT_DOUBLE_EQ(groups[0].offset, 0.5);
    EXPECT_DOUBLE_EQ(groups[2].offset, 0.5);
}

TEST(Groups, BadLettersAndUnknownMonitorsAreIgnored) {
    Settings s;
    s.monitor_videos = {{L"left", L"a"}, {L"gone", L"B"}, {L"main", L"AB"}};
    const auto groups = plan_groups(three(), s);
    ASSERT_EQ(groups.size(), 3u);  // all defaults: A, B, C
    EXPECT_EQ(groups[0].monitors, (std::vector<std::size_t>{0}));
    EXPECT_FALSE(wallflow::is_video_letter(L"a"));
    EXPECT_TRUE(wallflow::is_video_letter(L"Z"));
}

TEST(Groups, NoMonitorsNoGroups) {
    EXPECT_TRUE(plan_groups(std::vector<MonitorInfo>{}, Settings{}).empty());
}
