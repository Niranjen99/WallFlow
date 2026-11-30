#include <vector>

#include <gtest/gtest.h>

#include "wallflow/desktop_layout.hpp"

using wallflow::AttachPlan;
using wallflow::describe_desktop;
using wallflow::DesktopLayout;
using wallflow::plan_attach;
using wallflow::WindowInfo;

// Window trees are listed top-level first in z-order (topmost first), with each window's
// direct children after it, the way the real snapshot code builds them.

TEST(DesktopLayout, ModernLayoutFromARealSnapshot) {
    // Shape of this machine's desktop on 2026-11-27 (Windows build 26300), with Lively
    // Wallpaper's mpv window already attached. Handles shortened.
    const std::vector<WindowInfo> windows{
        {0x538, 0, L"WorkerW"},   // unrelated hidden WorkerW windows (Explorer, RuntimeBroker...)
        {0x5E8, 0, L"WorkerW"},
        {0x1B8, 0, L"Progman"},
        {0x1C2, 0x1B8, L"SHELLDLL_DefView"},
        {0xC70, 0x1B8, L"mpv"},
        {0x200, 0x1B8, L"WorkerW"},
    };
    const auto plan = plan_attach(windows);
    ASSERT_TRUE(plan.has_value());
    EXPECT_EQ(plan->layout, DesktopLayout::Modern);
    EXPECT_EQ(plan->parent, 0x1B8u);        // child of Progman
    EXPECT_EQ(plan->insert_after, 0x1C2u);  // directly below the icons
}

TEST(DesktopLayout, ClassicLayoutUsesTheWorkerWBehindTheIcons) {
    const std::vector<WindowInfo> windows{
        {0x10, 0, L"WorkerW"},                  // an unrelated WorkerW above the icons
        {0x20, 0, L"WorkerW"},                  // holds the icons
        {0x21, 0x20, L"SHELLDLL_DefView"},
        {0x30, 0, L"Notepad"},
        {0x40, 0, L"WorkerW"},                  // the wallpaper layer
        {0x50, 0, L"WorkerW"},
        {0x60, 0, L"Progman"},
    };
    const auto plan = plan_attach(windows);
    ASSERT_TRUE(plan.has_value());
    EXPECT_EQ(plan->layout, DesktopLayout::Classic);
    EXPECT_EQ(plan->parent, 0x40u);
    EXPECT_EQ(plan->insert_after, 0u);
}

TEST(DesktopLayout, ClassicWithoutAWallpaperLayerIsNotReady) {
    const std::vector<WindowInfo> windows{
        {0x60, 0, L"Progman"},
        {0x20, 0, L"WorkerW"},
        {0x21, 0x20, L"SHELLDLL_DefView"},
    };
    EXPECT_FALSE(plan_attach(windows).has_value());
}

TEST(DesktopLayout, IconsInProgmanWithoutAWallpaperLayerIsNotReady) {
    // What the desktop looks like before Explorer has been asked to create the layer.
    const std::vector<WindowInfo> windows{
        {0x60, 0, L"Progman"},
        {0x61, 0x60, L"SHELLDLL_DefView"},
    };
    EXPECT_FALSE(plan_attach(windows).has_value());
}

TEST(DesktopLayout, FriendsLaptopBeforeAndAfterTheLayerAppears) {
    // A friend's laptop on 2026-11-27 (build 26300, Windows animations off): after 0x052C with
    // (0, 0) Progman still held only the icons, so WallFlow gave up. After (0xD, 1) the
    // WorkerW child appeared. Handles from that report.
    std::vector<WindowInfo> windows{
        {0xD063E, 0, L"WorkerW"},  // unrelated hidden WorkerW windows
        {0x10166, 0, L"WorkerW"},
        {0x1014C, 0, L"Progman"},
        {0x10152, 0x1014C, L"SHELLDLL_DefView"},
    };
    EXPECT_FALSE(plan_attach(windows).has_value());

    windows.push_back({0x20000, 0x1014C, L"WorkerW"});
    const auto plan = plan_attach(windows);
    ASSERT_TRUE(plan.has_value());
    EXPECT_EQ(plan->layout, DesktopLayout::Modern);
    EXPECT_EQ(plan->parent, 0x1014Cu);
    EXPECT_EQ(plan->insert_after, 0x10152u);
}

TEST(DesktopLayout, DescribeShowsProgmanAndWorkerWWithChildren) {
    const std::vector<WindowInfo> windows{
        {0x10, 0, L"WorkerW"},
        {0x11, 0, L"WorkerW"},
        {0x20, 0, L"WorkerW"},
        {0x21, 0x20, L"SHELLDLL_DefView"},
        {0x30, 0, L"Notepad"},
        {0x60, 0, L"Progman"},
        {0x61, 0x60, L"SHELLDLL_DefView"},
        {0x62, 0x60, L"WorkerW"},
    };
    EXPECT_EQ(describe_desktop(windows),
              L"WorkerW [SHELLDLL_DefView]; Progman [SHELLDLL_DefView, WorkerW]; 2 empty WorkerW");
}

TEST(DesktopLayout, DescribeWithoutExplorer) {
    EXPECT_EQ(describe_desktop(std::vector<WindowInfo>{{0x10, 0, L"Notepad"}}),
              L"no Progman; 0 empty WorkerW");
}

TEST(DesktopLayout, NoDesktopAtAll) {
    // Explorer is not running (it crashed or is restarting).
    EXPECT_FALSE(plan_attach(std::vector<WindowInfo>{}).has_value());
    EXPECT_FALSE(plan_attach(std::vector<WindowInfo>{{0x10, 0, L"Notepad"}}).has_value());
}

TEST(DesktopLayout, ChildrenOfOtherWindowsAreIgnored) {
    // An icon view inside some other app's WorkerW child must not be mistaken for the desktop.
    const std::vector<WindowInfo> windows{
        {0x10, 0, L"SomeApp"},
        {0x11, 0x10, L"WorkerW"},
        {0x12, 0x11, L"SHELLDLL_DefView"},
        {0x60, 0, L"Progman"},
        {0x61, 0x60, L"SHELLDLL_DefView"},
        {0x62, 0x60, L"WorkerW"},
    };
    const auto plan = plan_attach(windows);
    ASSERT_TRUE(plan.has_value());
    EXPECT_EQ(plan->layout, DesktopLayout::Modern);
    EXPECT_EQ(plan->parent, 0x60u);
}

// Shape of this machine's desktop after sleep and resume (2026-11-29): Explorer's WorkerW
// had moved above both WallFlow windows, so the static wallpaper hid the video.
TEST(BelowWallpaperLayer, DetectsTheStaticWallpaperAboveUs) {
    const std::vector<WindowInfo> windows{
        {0xA01, 0, L"WorkerW"},
        {0x206, 0, L"Progman"},
        {0x2D5, 0x206, L"SHELLDLL_DefView"},
        {0x540, 0x206, L"WorkerW"},
        {0x1E0, 0x206, L"WallFlow.Wallpaper"},
        {0xC00, 0x206, L"WallFlow.Wallpaper"},
    };
    EXPECT_TRUE(wallflow::below_wallpaper_layer(windows, 0x1E0));
    EXPECT_TRUE(wallflow::below_wallpaper_layer(windows, 0xC00));
}

TEST(BelowWallpaperLayer, CorrectOrderIsNotReported) {
    const std::vector<WindowInfo> windows{
        {0x206, 0, L"Progman"},
        {0x2D5, 0x206, L"SHELLDLL_DefView"},
        {0x1E0, 0x206, L"WallFlow.Wallpaper"},
        {0xC00, 0x206, L"WallFlow.Wallpaper"},
        {0x540, 0x206, L"WorkerW"},
    };
    EXPECT_FALSE(wallflow::below_wallpaper_layer(windows, 0x1E0));
    EXPECT_FALSE(wallflow::below_wallpaper_layer(windows, 0xC00));
}

TEST(BelowWallpaperLayer, OnlyTheCoveredWindowIsReported) {
    const std::vector<WindowInfo> windows{
        {0x206, 0, L"Progman"},
        {0x2D5, 0x206, L"SHELLDLL_DefView"},
        {0x1E0, 0x206, L"WallFlow.Wallpaper"},
        {0x540, 0x206, L"WorkerW"},
        {0xC00, 0x206, L"WallFlow.Wallpaper"},
    };
    EXPECT_FALSE(wallflow::below_wallpaper_layer(windows, 0x1E0));
    EXPECT_TRUE(wallflow::below_wallpaper_layer(windows, 0xC00));
}

TEST(BelowWallpaperLayer, ClassicLayoutAndUnknownWindowsAreNeverCovered) {
    const std::vector<WindowInfo> windows{
        {0x20, 0, L"WorkerW"},
        {0x21, 0x20, L"SHELLDLL_DefView"},
        {0x40, 0, L"WorkerW"},              // wallpaper layer: our window is its child
        {0x41, 0x40, L"WallFlow.Wallpaper"},
        {0x60, 0, L"Progman"},
    };
    EXPECT_FALSE(wallflow::below_wallpaper_layer(windows, 0x41));
    EXPECT_FALSE(wallflow::below_wallpaper_layer(windows, 0x999));  // not in the snapshot
    EXPECT_FALSE(wallflow::below_wallpaper_layer(std::vector<WindowInfo>{}, 0x41));
}

// Windows Spotlight's new picture (2026-11-30): Explorer shows a new WorkerW inside Progman.
TEST(IsWallpaperLayer, WorkerWInsideTopLevelProgman) {
    EXPECT_TRUE(wallflow::is_wallpaper_layer(L"WorkerW", L"Progman", true));
}

TEST(IsWallpaperLayer, OtherChildWindowsAreIgnored) {
    EXPECT_FALSE(wallflow::is_wallpaper_layer(L"SHELLDLL_DefView", L"Progman", true));
    EXPECT_FALSE(wallflow::is_wallpaper_layer(L"WallFlow.Wallpaper", L"Progman", true));
    EXPECT_FALSE(wallflow::is_wallpaper_layer(L"WorkerW", L"WorkerW", true));    // classic layout
    EXPECT_FALSE(wallflow::is_wallpaper_layer(L"WorkerW", L"Progman", false));   // not the real Progman
    EXPECT_FALSE(wallflow::is_wallpaper_layer(L"Chrome_RenderWidgetHostHWND", L"Chrome_WidgetWin_1", true));
}
