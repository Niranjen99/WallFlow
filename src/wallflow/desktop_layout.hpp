#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace wallflow {

// One window in a snapshot of the desktop. Handles are stored as plain numbers so the
// decision below can be unit-tested with made-up window trees, without real windows.
struct WindowInfo {
    std::uintptr_t handle = 0;
    std::uintptr_t parent = 0;  // 0 for a top-level window
    std::wstring class_name;
};

enum class DesktopLayout {
    // Before Windows 11 24H2: the icons live in a top-level WorkerW window, and the
    // wallpaper layer is the next top-level WorkerW below it.
    Classic,
    // Windows 11 24H2 and later: the icons (SHELLDLL_DefView) and the wallpaper layer
    // (WorkerW) are both children of Progman.
    Modern,
};

struct AttachPlan {
    DesktopLayout layout = DesktopLayout::Modern;
    std::uintptr_t parent = 0;        // make our window a child of this window
    std::uintptr_t insert_after = 0;  // put ours directly below this sibling; 0 = on top
};

// `windows` lists top-level windows and the direct children of Progman and WorkerW windows.
// Top-level windows must be in z-order (topmost first), the order EnumWindows reports.
// Returns where a wallpaper window has to go to appear behind the desktop icons, or nothing
// if the desktop is not ready (for example, Explorer has not created the wallpaper layer).
std::optional<AttachPlan> plan_attach(std::span<const WindowInfo> windows);

// True if `window` is a child of Progman with a WorkerW sibling ABOVE it in z-order: the
// static wallpaper then covers our video (seen after sleep and resume, 2026-11-29).
// Children must be listed in z-order (topmost first), as EnumChildWindows reports them.
// False when the window is not in the snapshot or not a child of Progman (classic layout).
bool below_wallpaper_layer(std::span<const WindowInfo> windows, std::uintptr_t window);

// True for Explorer's wallpaper layer of the modern layout: a WorkerW whose parent is the
// top-level Progman. Explorer creates a NEW one on top of its siblings whenever it changes the
// picture without telling apps (Windows Spotlight's daily picture, "Next background"; seen
// 2026-11-30), so seeing one appear means our video may be covered.
bool is_wallpaper_layer(std::wstring_view class_name, std::wstring_view parent_class,
                        bool parent_is_top_level);

// A short text picture of the parts of the snapshot plan_attach() looks at: every Progman
// and every WorkerW that has children, with those children. Written to the log when attaching
// fails, so a bug report from another PC shows its desktop layout.
std::wstring describe_desktop(std::span<const WindowInfo> windows);

}  // namespace wallflow
