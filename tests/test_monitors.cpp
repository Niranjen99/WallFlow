#include <gtest/gtest.h>

#include <vector>

#include "wallflow/monitors.hpp"

using wallflow::MonitorInfo;
using wallflow::Rect;

namespace {

MonitorInfo monitor(const wchar_t* id, long left, long top, long width, long height, bool primary = false,
                    unsigned dpi = 96) {
    return MonitorInfo{id, L"\\\\.\\DISPLAY", Rect{left, top, left + width, top + height}, dpi, primary};
}

// The layout used for the live tests (step 0): 2560x1440 left of a 1920x1080 main, 1920x1080 right.
std::vector<MonitorInfo> three_in_a_row() {
    return {monitor(L"main", 0, 0, 1920, 1080, true), monitor(L"left", -2560, 0, 2560, 1440),
            monitor(L"right", 1920, 0, 1920, 1080)};
}

}  // namespace

TEST(Monitors, DisplayOrderIsLeftToRightThenTopToBottom) {
    const auto sorted = wallflow::in_display_order(three_in_a_row());
    ASSERT_EQ(sorted.size(), 3u);
    EXPECT_EQ(sorted[0].id, L"left");
    EXPECT_EQ(sorted[1].id, L"main");
    EXPECT_EQ(sorted[2].id, L"right");

    // Two monitors stacked at the same x: the upper one first.
    const std::vector<MonitorInfo> stacked{monitor(L"low", 0, 0, 1920, 1080, true), monitor(L"high", 0, -1080, 1920, 1080)};
    EXPECT_EQ(wallflow::in_display_order(stacked)[0].id, L"high");
}

TEST(Monitors, PositionNamesAreRelativeToTheMainMonitor) {
    const auto monitors = three_in_a_row();
    EXPECT_EQ(wallflow::position_name(monitors[0], monitors), L"main");
    EXPECT_EQ(wallflow::position_name(monitors[1], monitors), L"left");
    EXPECT_EQ(wallflow::position_name(monitors[2], monitors), L"right");
}

TEST(Monitors, AboveAndBelowWinWhenTheyAreTheLongerWay) {
    const std::vector<MonitorInfo> monitors{monitor(L"main", 0, 0, 1920, 1080, true),
                                            monitor(L"top", 200, -1440, 2560, 1440),  // a little right, mostly up
                                            monitor(L"bottom", 0, 1080, 1920, 1080)};
    EXPECT_EQ(wallflow::position_name(monitors[1], monitors), L"above");
    EXPECT_EQ(wallflow::position_name(monitors[2], monitors), L"below");
}

TEST(Monitors, AMonitorBehindAnotherIsFar) {
    const std::vector<MonitorInfo> monitors{monitor(L"main", 0, 0, 1920, 1080, true),
                                            monitor(L"near", -1920, 0, 1920, 1080),
                                            monitor(L"far", -3840, 0, 1920, 1080)};
    EXPECT_EQ(wallflow::position_name(monitors[1], monitors), L"left");
    EXPECT_EQ(wallflow::position_name(monitors[2], monitors), L"far left");
}

TEST(Monitors, DescribeAddsTheSize) {
    const auto monitors = three_in_a_row();
    EXPECT_EQ(wallflow::describe(monitors[1], monitors), L"left, 2560×1440");
    // No primary in the list (should not happen): just the size, never a wrong name.
    const std::vector<MonitorInfo> none{monitor(L"a", 0, 0, 1280, 720)};
    EXPECT_EQ(wallflow::describe(none[0], none), L"1280×720");
}

TEST(Monitors, WindowCoordsAreRelativeToTheParentsCorner) {
    // Progman starts at the left-most monitor (-2560, 0): the main monitor sits at x = 2560 inside it.
    EXPECT_EQ(wallflow::to_window_coords(Rect{0, 0, 1920, 1080}, -2560, 0), (Rect{2560, 0, 4480, 1080}));
    EXPECT_EQ(wallflow::to_window_coords(Rect{-2560, 0, 0, 1440}, -2560, 0), (Rect{0, 0, 2560, 1440}));
    // A monitor above the main one moves Progman's top up.
    EXPECT_EQ(wallflow::to_window_coords(Rect{0, 0, 1920, 1080}, 0, -1440), (Rect{0, 1440, 1920, 2520}));
    // One monitor: nothing to shift.
    EXPECT_EQ(wallflow::to_window_coords(Rect{0, 0, 1920, 1080}, 0, 0), (Rect{0, 0, 1920, 1080}));
}

TEST(Monitors, CompareMatchesByIdNotByOrderOrName) {
    auto before = three_in_a_row();
    auto now = three_in_a_row();
    now[2].device = L"\\\\.\\DISPLAY9";  // Windows renumbered the output: still the same monitor
    std::swap(now[0], now[1]);           // listed in another order
    const auto same = wallflow::compare_monitors(before, now);
    EXPECT_FALSE(same.any());
    EXPECT_EQ(same.same.size(), 3u);  // the output name is not compared, only id, place, scaling
}

TEST(Monitors, CompareFindsAddedRemovedAndMoved) {
    const auto before = three_in_a_row();
    std::vector<MonitorInfo> now{before[0], before[1]};  // "right" unplugged
    now[1].rect = Rect{-2560, -360, 0, 1080};             // "left" moved up
    now.push_back(monitor(L"new", 1920, 0, 3840, 2160, false, 144));
    const auto changes = wallflow::compare_monitors(before, now);
    ASSERT_EQ(changes.added.size(), 1u);
    EXPECT_EQ(changes.added[0].id, L"new");
    ASSERT_EQ(changes.removed.size(), 1u);
    EXPECT_EQ(changes.removed[0].id, L"right");
    ASSERT_EQ(changes.moved.size(), 1u);
    EXPECT_EQ(changes.moved[0].rect.top, -360);  // reported with its new rectangle
    ASSERT_EQ(changes.same.size(), 1u);
    EXPECT_EQ(changes.same[0].id, L"main");
    EXPECT_TRUE(changes.any());
}

TEST(Monitors, ScalingOrPrimaryChangeCountsAsMoved) {
    const auto before = three_in_a_row();
    auto now = before;
    now[2].dpi = 144;  // 150%
    EXPECT_EQ(wallflow::compare_monitors(before, now).moved.size(), 1u);
    now = before;
    now[0].primary = false;
    now[2].primary = true;  // "Make this my main display" on the right one
    EXPECT_EQ(wallflow::compare_monitors(before, now).moved.size(), 2u);
}

TEST(Monitors, FirstListingIsAllAdded) {
    const auto changes = wallflow::compare_monitors({}, three_in_a_row());
    EXPECT_EQ(changes.added.size(), 3u);
    EXPECT_TRUE(changes.removed.empty());
}
