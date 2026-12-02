#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "wallflow/coverage.hpp"  // Rect

namespace wallflow::win {

// The colour of a Video letter (group) in the settings window and on the Identify marks:
// A violet (the logo's), B blue, C orange, D green, ... (repeats after 8). The light theme
// gets darker shades, so a dot on a light background still stands out.
COLORREF group_color(std::wstring_view letter, bool dark);

// "Identify": for a few seconds, a big monitor number in the top-left corner of every monitor,
// framed in its group's colour, so the user can tell which monitor is "Monitor 2". The marks
// let clicks through and never take the focus.
class IdentifyOverlay {
public:
    struct Mark {
        Rect monitor;       // the monitor, in screen pixels
        UINT dpi = 96;      // its scaling, so the mark is the same size on every monitor
        std::wstring number;  // "2"
        std::wstring caption; // "Video B"
        COLORREF color = 0;
    };

    explicit IdentifyOverlay(HINSTANCE instance);
    ~IdentifyOverlay();

    IdentifyOverlay(const IdentifyOverlay&) = delete;
    IdentifyOverlay& operator=(const IdentifyOverlay&) = delete;

    // Replaces the marks on screen (if any) with these, for kShowMs.
    void show(const std::vector<Mark>& marks);

    static constexpr UINT kShowMs = 3000;

private:
    // One mark window. Owned by the overlay through unique_ptr, so its address (stored in the
    // window, see window_proc) stays the same while the vector changes.
    class MarkWindow {
    public:
        MarkWindow(HINSTANCE instance, const Mark& mark);
        ~MarkWindow();
        MarkWindow(const MarkWindow&) = delete;
        MarkWindow& operator=(const MarkWindow&) = delete;

        template <typename T>
        friend LRESULT CALLBACK window_proc(HWND, UINT, WPARAM, LPARAM);

    private:
        LRESULT on_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
        void paint(HDC dc, const RECT& area) const;

        Mark mark_;
        HWND hwnd_ = nullptr;
    };

    HINSTANCE instance_;
    std::vector<std::unique_ptr<MarkWindow>> windows_;
};

}  // namespace wallflow::win
