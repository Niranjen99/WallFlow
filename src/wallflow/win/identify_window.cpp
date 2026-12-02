#include "wallflow/win/identify_window.hpp"

#include <algorithm>
#include <array>

#include "wallflow/win/window_proc.hpp"

namespace wallflow::win {

namespace {

constexpr wchar_t kClassName[] = L"WallFlow.Identify";
constexpr UINT_PTR kCloseTimer = 1;
constexpr int kSize = 220;    // the mark at 96 DPI: a square this wide
constexpr int kOffset = 40;   // from the monitor's top-left corner
constexpr int kBorder = 6;

}  // namespace

COLORREF group_color(std::wstring_view letter, bool dark) {
    static constexpr std::array<COLORREF, 8> on_dark{
        RGB(150, 128, 255), RGB(79, 179, 255), RGB(255, 181, 71), RGB(111, 208, 140),
        RGB(255, 122, 154), RGB(95, 211, 200), RGB(201, 160, 255), RGB(255, 148, 102)};
    static constexpr std::array<COLORREF, 8> on_light{
        RGB(98, 70, 234), RGB(10, 116, 194), RGB(184, 110, 0), RGB(46, 139, 78),
        RGB(194, 53, 95), RGB(29, 140, 131), RGB(138, 85, 214), RGB(194, 87, 31)};
    const std::size_t index = letter.empty() || letter[0] < L'A' ? 0 : static_cast<std::size_t>(letter[0] - L'A') % 8;
    return dark ? on_dark[index] : on_light[index];
}

IdentifyOverlay::IdentifyOverlay(HINSTANCE instance) : instance_(instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = window_proc<MarkWindow>;
    wc.hInstance = instance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    ::RegisterClassExW(&wc);  // fails harmlessly if already registered
}

IdentifyOverlay::~IdentifyOverlay() {
    windows_.clear();  // destroys the windows before their class goes
    ::UnregisterClassW(kClassName, instance_);
}

void IdentifyOverlay::show(const std::vector<Mark>& marks) {
    windows_.clear();
    for (const Mark& mark : marks) {
        windows_.push_back(std::make_unique<MarkWindow>(instance_, mark));
    }
}

IdentifyOverlay::MarkWindow::MarkWindow(HINSTANCE instance, const Mark& mark) : mark_(mark) {
    const int size = ::MulDiv(kSize, static_cast<int>(mark.dpi), 96);
    const int offset = ::MulDiv(kOffset, static_cast<int>(mark.dpi), 96);
    // TOPMOST: above other windows; TOOLWINDOW: no taskbar button; NOACTIVATE: never takes the
    // focus; LAYERED + TRANSPARENT: clicks go through to whatever is below.
    ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
                      kClassName, L"", WS_POPUP, static_cast<int>(mark.monitor.left) + offset,
                      static_cast<int>(mark.monitor.top) + offset, size, size, nullptr, nullptr, instance, this);
    if (hwnd_ == nullptr) {
        return;
    }
    ::SetLayeredWindowAttributes(hwnd_, 0, 235, LWA_ALPHA);
    ::ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    ::SetTimer(hwnd_, kCloseTimer, kShowMs, nullptr);
}

IdentifyOverlay::MarkWindow::~MarkWindow() {
    if (hwnd_ != nullptr) {
        ::DestroyWindow(hwnd_);
    }
}

void IdentifyOverlay::MarkWindow::paint(HDC dc, const RECT& area) const {
    const auto scale = [this](int value) { return ::MulDiv(value, static_cast<int>(mark_.dpi), 96); };
    HBRUSH border = ::CreateSolidBrush(mark_.color);
    ::FillRect(dc, &area, border);
    ::DeleteObject(border);
    RECT inner = area;
    ::InflateRect(&inner, -scale(kBorder), -scale(kBorder));
    HBRUSH fill = ::CreateSolidBrush(RGB(32, 32, 32));
    ::FillRect(dc, &inner, fill);
    ::DeleteObject(fill);

    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, RGB(255, 255, 255));
    HFONT big = ::CreateFontW(-scale(120), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                              CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT small = ::CreateFontW(-scale(22), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                                CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ old = ::SelectObject(dc, big);
    RECT number = inner;
    number.bottom -= scale(40);
    ::DrawTextW(dc, mark_.number.c_str(), -1, &number, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    ::SelectObject(dc, small);
    RECT caption{inner.left, inner.bottom - scale(52), inner.right, inner.bottom - scale(16)};
    ::DrawTextW(dc, mark_.caption.c_str(), -1, &caption, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    ::SelectObject(dc, old);
    ::DeleteObject(big);
    ::DeleteObject(small);
}

LRESULT IdentifyOverlay::MarkWindow::on_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_NCCREATE:
            hwnd_ = hwnd;
            break;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = ::BeginPaint(hwnd, &ps);
            RECT client{};
            ::GetClientRect(hwnd, &client);
            paint(dc, client);
            ::EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_TIMER:
            if (wparam == kCloseTimer) {
                ::KillTimer(hwnd, kCloseTimer);
                ::DestroyWindow(hwnd);  // the object stays until the next show() or the overlay goes
            }
            return 0;
        case WM_NCDESTROY:
            hwnd_ = nullptr;
            break;
        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace wallflow::win
