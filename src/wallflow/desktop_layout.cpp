#include "wallflow/desktop_layout.hpp"

#include <algorithm>
#include <string_view>
#include <vector>

namespace wallflow {

namespace {

constexpr std::wstring_view kProgman = L"Progman";
constexpr std::wstring_view kWorkerW = L"WorkerW";
constexpr std::wstring_view kIcons = L"SHELLDLL_DefView";

const WindowInfo* find_child(std::span<const WindowInfo> windows, std::uintptr_t parent,
                             std::wstring_view class_name) {
    for (const auto& w : windows) {
        if (w.parent == parent && w.class_name == class_name) {
            return &w;
        }
    }
    return nullptr;
}

}  // namespace

std::optional<AttachPlan> plan_attach(std::span<const WindowInfo> windows) {
    std::vector<const WindowInfo*> top_level;
    for (const auto& w : windows) {
        if (w.parent == 0) {
            top_level.push_back(&w);
        }
    }

    // Classic: find the top-level WorkerW holding the icons; the wallpaper layer is the next
    // top-level WorkerW after it in z-order (directly behind it on screen).
    for (std::size_t i = 0; i < top_level.size(); ++i) {
        const WindowInfo& w = *top_level[i];
        if (w.class_name != kWorkerW || find_child(windows, w.handle, kIcons) == nullptr) {
            continue;
        }
        for (std::size_t j = i + 1; j < top_level.size(); ++j) {
            if (top_level[j]->class_name == kWorkerW) {
                return AttachPlan{DesktopLayout::Classic, top_level[j]->handle, 0};
            }
        }
        return std::nullopt;  // icons found, but no wallpaper layer behind them yet
    }

    // Modern: Progman holds both the icons and the wallpaper layer. Our window goes directly
    // below the icons, so it covers the static wallpaper but not the icons.
    for (const WindowInfo* w : top_level) {
        if (w->class_name != kProgman) {
            continue;
        }
        const WindowInfo* icons = find_child(windows, w->handle, kIcons);
        const WindowInfo* layer = find_child(windows, w->handle, kWorkerW);
        if (icons != nullptr && layer != nullptr) {
            return AttachPlan{DesktopLayout::Modern, w->handle, icons->handle};
        }
    }
    return std::nullopt;
}

bool below_wallpaper_layer(std::span<const WindowInfo> windows, std::uintptr_t window) {
    std::uintptr_t parent = 0;
    for (const auto& w : windows) {
        if (w.handle == window) {
            parent = w.parent;
            break;
        }
    }
    if (parent == 0) {
        return false;
    }
    const bool parent_is_progman = std::any_of(windows.begin(), windows.end(), [&](const auto& w) {
        return w.handle == parent && w.parent == 0 && w.class_name == kProgman;
    });
    if (!parent_is_progman) {
        return false;
    }
    // Walk the siblings from the top down: meeting a WorkerW before ourselves means it covers us.
    for (const auto& w : windows) {
        if (w.parent != parent) {
            continue;
        }
        if (w.handle == window) {
            return false;
        }
        if (w.class_name == kWorkerW) {
            return true;
        }
    }
    return false;
}

bool is_wallpaper_layer(std::wstring_view class_name, std::wstring_view parent_class,
                        bool parent_is_top_level) {
    return parent_is_top_level && class_name == kWorkerW && parent_class == kProgman;
}

std::wstring describe_desktop(std::span<const WindowInfo> windows) {
    std::wstring text;
    std::size_t other_workerw = 0;
    for (const auto& top : windows) {
        if (top.parent != 0) {
            continue;
        }
        std::wstring children;
        for (const auto& child : windows) {
            if (child.parent == top.handle) {
                children += (children.empty() ? L"" : L", ") + child.class_name;
            }
        }
        if (top.class_name == kProgman || (top.class_name == kWorkerW && !children.empty())) {
            text += top.class_name + L" [" + children + L"]; ";
        } else if (top.class_name == kWorkerW) {
            ++other_workerw;
        }
    }
    if (text.empty()) {
        text = L"no Progman; ";
    }
    return text + std::to_wstring(other_workerw) + L" empty WorkerW";
}

}  // namespace wallflow
