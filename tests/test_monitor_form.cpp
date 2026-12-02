#include <gtest/gtest.h>

#include <vector>

#include "wallflow/monitor_form.hpp"

using wallflow::MonitorInfo;
using wallflow::plan_groups;
using wallflow::Rect;
using wallflow::Settings;
using wallflow::Timing;

namespace {

// Three monitors in display order (left, main, right).
std::vector<MonitorInfo> three() {
    return {MonitorInfo{L"left", L"", Rect{-2560, 0, 0, 1440}, 120, false},
            MonitorInfo{L"main", L"", Rect{0, 0, 1920, 1080}, 96, true},
            MonitorInfo{L"right", L"", Rect{1920, 0, 3840, 1080}, 96, false}};
}

Timing timing(const Settings& settings) {
    return wallflow::timing_of(plan_groups(three(), settings));
}

}  // namespace

TEST(MonitorForm, TimingFollowsTheSettings) {
    Settings settings;
    EXPECT_EQ(timing(settings), Timing::Spread);  // the default: each group its own timer
    wallflow::set_switch_together(settings, true);
    EXPECT_EQ(timing(settings), Timing::Together);
    wallflow::set_switch_together(settings, false);
    EXPECT_EQ(timing(settings), Timing::Spread);
    // A and B together, C alone: neither all together nor all apart.
    wallflow::set_group_timer(settings, three(), L"B", 1);
    EXPECT_EQ(timing(settings), Timing::Custom);
    // The switch turns it back into the simple version.
    wallflow::set_switch_together(settings, true);
    EXPECT_TRUE(settings.video_timers.empty());
    EXPECT_EQ(timing(settings), Timing::Together);
}

TEST(MonitorForm, SettingATimerKeepsTheOtherGroupsTimers) {
    Settings settings;  // A=1, B=2, C=3
    wallflow::set_group_timer(settings, three(), L"C", 1);
    const auto groups = plan_groups(three(), settings);
    EXPECT_EQ(groups[0].timer, 1);
    EXPECT_EQ(groups[1].timer, 2);
    EXPECT_EQ(groups[2].timer, 1);
    EXPECT_FALSE(settings.switch_together);
}

TEST(MonitorForm, SettingALetterPinsTheOthersAndGroupsMonitors) {
    Settings settings;  // A, B, C
    wallflow::set_monitor_letter(settings, three(), 2, L"A");  // right monitor shows A's video
    EXPECT_EQ(settings.monitor_videos.at(L"left"), L"A");
    EXPECT_EQ(settings.monitor_videos.at(L"main"), L"B");
    EXPECT_EQ(settings.monitor_videos.at(L"right"), L"A");
    const auto groups = plan_groups(three(), settings);
    ASSERT_EQ(groups.size(), 2u);
    EXPECT_EQ(groups[0].monitors, (std::vector<std::size_t>{0, 2}));
    EXPECT_EQ(wallflow::group_monitors_text(groups[0]), L"Monitors 1 + 3");
    EXPECT_EQ(wallflow::group_monitors_text(groups[1]), L"Monitor 2");
}

TEST(MonitorForm, TimersOfUnusedLettersAreDropped) {
    Settings settings;
    wallflow::set_group_timer(settings, three(), L"C", 1);
    ASSERT_EQ(settings.video_timers.count(L"C"), 1u);
    wallflow::set_monitor_letter(settings, three(), 2, L"B");  // nobody shows C any more
    EXPECT_EQ(settings.video_timers.count(L"C"), 0u);
    EXPECT_EQ(settings.video_timers.count(L"B"), 1u);
}

TEST(MonitorForm, BadInputChangesNothing) {
    Settings settings;
    wallflow::set_monitor_letter(settings, three(), 5, L"A");
    wallflow::set_monitor_letter(settings, three(), 0, L"a");
    wallflow::set_group_timer(settings, three(), L"A", 0);
    EXPECT_EQ(settings, Settings{});
}

TEST(MonitorForm, OneLetterPerMonitor) {
    EXPECT_EQ(wallflow::letter_choices(3), (std::vector<std::wstring>{L"A", L"B", L"C"}));
    EXPECT_EQ(wallflow::letter_choices(0).size(), 1u);
    EXPECT_EQ(wallflow::letter_choices(40).size(), 26u);
}

TEST(MonitorForm, LayoutPictureKeepsProportionsAndGaps) {
    // 6400 x 1440 desktop into 320 x 100: scale 0.05 (width decides), 72 px high, centred.
    const auto rects = wallflow::fit_layout(three(), 320, 100, 4);
    ASSERT_EQ(rects.size(), 3u);
    EXPECT_EQ(rects[0], (Rect{0, 14, 126, 86}));    // left: right edge gives up 2 px
    EXPECT_EQ(rects[1], (Rect{130, 14, 222, 68}));  // main: 2 px off both inner sides
    EXPECT_EQ(rects[2], (Rect{226, 14, 320, 68}));  // right: left edge gives up 2 px
    EXPECT_TRUE(wallflow::fit_layout({}, 320, 100, 4).empty());
}
