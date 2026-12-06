#include "wallflow/win/settings_window.hpp"

#include <shobjidl.h>  // IFileOpenDialog
#include <uxtheme.h>   // SetWindowTheme
#include <windowsx.h>
#include <wrl/client.h>  // Microsoft::WRL::ComPtr

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

// GDI+ uses unqualified min/max, which NOMINMAX removes from <windows.h>: give it std's.
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

#include "wallflow/groups.hpp"
#include "wallflow/monitor_form.hpp"
#include "wallflow/playlist.hpp"
#include "wallflow/version.hpp"
#include "wallflow/win/theme.hpp"

namespace wallflow::win {

namespace {

constexpr wchar_t kClassName[] = L"WallFlow.Settings";
// Sent to ourselves after a loop field loses focus: by then the focus has moved, so we can
// tell "moved to the other loop field" (do not apply half a loop yet) from "left the loop".
constexpr UINT kLoopFocusMessage = WM_APP + 1;
// Posted after a Video letter or Timer was picked: the section is rebuilt once the combo box
// has finished handling its own selection (it may be one of the controls rebuilt).
constexpr UINT kRefreshMonitorsMessage = WM_APP + 2;
// Posted when something other than resize_to_fit gave the window another size: Windows does
// that around a display change (a new DPI's suggested size, or sizes it restores when a
// monitor comes back). The window cannot be resized by hand, so its size is always ours.
constexpr UINT kRefitMessage = WM_APP + 3;

Gdiplus::Color to_gdiplus(COLORREF color) {
    return Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color));
}

// GDI draws curves without anti-aliasing (stair-stepped edges); GDI+ smooths them.
// PixelOffsetModeHalf puts pixel centres at x.5, so shapes on whole coordinates stay sharp.
void smooth(Gdiplus::Graphics& g) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
}

enum ControlId : int {
    kFolder = 100,
    kBrowse,
    kInterval,
    kWaitForLoopEnd,
    kShuffle,
    kMute,
    kVolume,
    kStartWithWindows,
    kVideoList,
    kLoopStart,
    kLoopEnd,
    kResetLoop,
    kCompatible,
    kOnlyVideo,
    kPreview,
    kApply,
    kIdentify = kApply + 2,  // 116 was the Close button (the title bar's X does that); the
                             // ids after it stay the same for the test scripts
    kTogether,
    kAdvanced,
    kMemorySaving,
    kPlayNow,
    kOnlyChoice,
    kMonitorLetter = 300,  // + monitor index
    kGroupTimer = 400,     // + group index
    kGroupSeconds = 500,   // + group index
};

// Client area size in pixels at 100% scaling (96 DPI); scale() converts.
constexpr int kWidth = 520;
constexpr int kHeight = 672;
constexpr int kMargin = 20;
// With 2+ monitors a second column (the Monitors section) to the right of the first.
constexpr int kColumnWidth = 460;
constexpr int kMonitorRow = 32;
// Space the status line and the Apply/Close row take at the bottom.
constexpr int kBottomRows = 92;
// A switch (draw_toggle, fit_toggle), at 96 DPI: pill offset and width, gap before the text,
// and the space the focus rectangle needs around the text (half on each side).
constexpr int kPillLeft = 1;
constexpr int kPillWidth = 40;
constexpr int kPillGap = 10;
constexpr int kFocusPad = 6;

// Windows 11 style colours. The accent is the logo's violet, so the window matches the icon.
constexpr COLORREF kLightBackground = RGB(243, 243, 243);
constexpr COLORREF kDarkBackground = RGB(32, 32, 32);

constexpr wchar_t kLoopTooltip[] =
    L"Seconds (2, 4.5) or minutes:seconds (1:30). Empty: the start or end of the video.\n\n"
    L"Memory: a loop of 4 seconds or less keeps a second video player loaded all the time, "
    L"which roughly doubles WallFlow's memory use. Longer loops load it only for the last "
    L"2 seconds of each loop.";

constexpr wchar_t kCompatibleTooltip[] =
    L"Turn on if this video shows glitches (blocks of wrong colours): some GPU drivers decode "
    L"some videos wrongly through DirectX. Decodes it with Vulkan instead, which costs a little "
    L"more (measured with a 4K video on an RTX 3070: about +1.5% CPU, +250 MB).";
constexpr wchar_t kOnlyTooltip[] = L"No rotation: this video loops until you turn this off.";
constexpr wchar_t kOnlyChoiceTooltip[] =
    L"No rotation where it plays: this video loops until you turn this off.\n\n"
    L"On all monitors: every monitor plays it. On one monitor (or group): only those loop it, "
    L"the others keep rotating.";
constexpr wchar_t kPlayNowTooltip[] =
    L"Plays this video now, on all monitors or one (with 2+ monitors a menu asks), and the "
    L"rotation goes on from it. Not a setting: nothing to apply.";
constexpr wchar_t kTimerSecondsTooltip[] =
    L"How long each video plays on this timer, in seconds. Empty: the Duration.\n\n"
    L"Timers with different seconds sometimes switch at the same moment, which uses more CPU, "
    L"GPU and memory at once (like switching all groups at the same time).";
constexpr wchar_t kTogetherTooltip[] =
    L"On: all groups load and switch at the same moment, which uses more CPU, GPU and memory "
    L"at once.\n\nOff (lighter): the switches are spread out over the duration.";
constexpr wchar_t kMemorySavingTooltip[] =
    L"Experimental, not seamless. When a game or another full-screen or maximized window has "
    L"covered the wallpaper for 60 seconds, the video is unloaded. This frees its GPU memory "
    L"(about 560 MB for a 4K video) and some RAM.\n\n"
    L"When the desktop shows again, the video takes about half a second to load: your normal "
    L"Windows wallpaper (or a black frame) may show for a split second, then the video starts "
    L"from its loop start.";
// Ids of the tooltip tools that cover a switch by its rectangle (see create_controls).
constexpr UINT_PTR kCompatibleTip = 1;
constexpr UINT_PTR kOnlyTip = 2;
constexpr UINT_PTR kTogetherTip = 3;
constexpr UINT_PTR kMemorySavingTip = 4;

// `color` mixed into `base`: amount 0 = base, 1 = color.
COLORREF blend(COLORREF base, COLORREF color, double amount) {
    auto mix = [amount](int a, int b) { return static_cast<BYTE>(std::lround(a + (b - a) * amount)); };
    return RGB(mix(GetRValue(base), GetRValue(color)), mix(GetGValue(base), GetGValue(color)),
               mix(GetBValue(base), GetBValue(color)));
}

// The standard Windows folder picker. COM: CoCreateInstance makes the dialog object;
// ComPtr calls Release() on each interface when it goes out of scope, like a unique_ptr for
// COM's reference counting. `open` points at the dialog while it is shown, so the app can
// close it when quitting.
std::optional<std::filesystem::path> pick_folder(HWND owner, const std::filesystem::path& start,
                                                 IFileDialog*& open) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&dialog)))) {
        return std::nullopt;
    }
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(L"Choose the folder with your wallpaper videos");
    if (!start.empty()) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(::SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
            dialog->SetFolder(folder.Get());
        }
    }
    // Show() runs its own message loop until the user picks or cancels (the wallpaper keeps
    // playing meanwhile). Cancel returns an error HRESULT.
    open = dialog.Get();
    const HRESULT shown = dialog->Show(owner);
    open = nullptr;
    if (shown != S_OK) {
        return std::nullopt;
    }
    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        return std::nullopt;
    }
    std::filesystem::path result(path);
    ::CoTaskMemFree(path);  // COM allocated the string; COM's allocator frees it
    return result;
}

HICON load_app_icon(int size) {
    return static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(kAppIconId),
                                           IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
}

}  // namespace

SettingsWindow::SettingsWindow(HINSTANCE instance, ChangeHandler on_change, PreviewHandler on_preview,
                               PlayNowHandler on_play_now, AudioHandler on_audio, Action on_closed)
    : instance_(instance),
      on_change_(std::move(on_change)),
      on_preview_(std::move(on_preview)),
      on_play_now_(std::move(on_play_now)),
      on_audio_(std::move(on_audio)),
      on_closed_(std::move(on_closed)) {
    // The list view and the slider live in comctl32; this registers their window classes.
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES};
    ::InitCommonControlsEx(&controls);

    // GDI+ needs a session open while it draws; it is closed in the destructor.
    const Gdiplus::GdiplusStartupInput gdiplus_input;
    Gdiplus::GdiplusStartup(&gdiplus_, &gdiplus_input, nullptr);

    big_icon_ = load_app_icon(::GetSystemMetrics(SM_CXICON));
    small_icon_ = load_app_icon(::GetSystemMetrics(SM_CXSMICON));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = window_proc<SettingsWindow>;
    wc.hInstance = instance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = big_icon_;
    wc.hIconSm = small_icon_;
    wc.lpszClassName = kClassName;
    ::RegisterClassExW(&wc);  // fails harmlessly if already registered
}

SettingsWindow::~SettingsWindow() {
    if (hwnd_ != nullptr) {
        ::DestroyWindow(hwnd_);
    }
    ::UnregisterClassW(kClassName, instance_);
    if (gdiplus_ != 0) {
        Gdiplus::GdiplusShutdown(gdiplus_);  // after the window is gone: nothing draws any more
    }
    for (HICON icon : {big_icon_, small_icon_}) {
        if (icon != nullptr) {
            ::DestroyIcon(icon);
        }
    }
}

void SettingsWindow::show(const Settings& settings, const std::vector<MonitorInfo>& monitors) {
    if (hwnd_ == nullptr || settings_ == applied_) {
        settings_ = settings;  // (an open window with unapplied edits keeps them)
    }
    applied_ = settings;
    if (hwnd_ != nullptr && monitors != monitors_) {
        monitors_changed(monitors);
    }
    monitors_ = monitors;
    if (hwnd_ == nullptr) {
        create_window();
        ::ShowWindow(hwnd_, SW_SHOW);
    } else {
        fill_from_settings();
        if (::IsIconic(hwnd_)) {
            ::ShowWindow(hwnd_, SW_RESTORE);
        }
    }
    ::SetForegroundWindow(hwnd_);
}

void SettingsWindow::update(const Settings& settings) {
    if (settings == applied_) {
        return;  // our own Apply coming back from the app
    }
    const bool pending = settings_ != applied_;
    applied_ = settings;
    if (pending) {
        // settings.json was edited by hand while the window has unapplied edits: keep the
        // edits (Apply would overwrite the file), but say so.
        if (hwnd_ != nullptr) {
            set_status(L"settings.json changed meanwhile. Apply will replace it with what you see here.", true);
            update_apply_button();
        }
        return;
    }
    settings_ = settings;
    if (hwnd_ != nullptr) {
        fill_from_settings();
    }
}

void SettingsWindow::monitors_changed(const std::vector<MonitorInfo>& monitors) {
    monitors_ = monitors;
    if (hwnd_ != nullptr) {
        rebuild_monitor_rows();
        refresh_monitors();
        show_only_marks();  // "Only on A" shows (and counts) only with 2+ monitors
    }
}

void SettingsWindow::videos_changed() {
    if (hwnd_ != nullptr) {
        fill_video_list();
    }
}

bool SettingsWindow::handle_dialog_message(MSG& msg) {
    return hwnd_ != nullptr && ::IsDialogMessageW(hwnd_, &msg) != FALSE;
}

int SettingsWindow::scale(int value) const {
    return ::MulDiv(value, static_cast<int>(dpi_), 96);
}

std::wstring SettingsWindow::text_of(HWND control) const {
    std::wstring text(static_cast<std::size_t>(::GetWindowTextLengthW(control)) + 1, L'\0');
    text.resize(static_cast<std::size_t>(::GetWindowTextW(control, text.data(), static_cast<int>(text.size()))));
    return text;
}

// ---- Creating and laying out -----------------------------------------------------------

void SettingsWindow::create_window() {
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    // Created hidden at size 0 first: only then do we know the DPI of the monitor it is on.
    ::CreateWindowExW(WS_EX_CONTROLPARENT, kClassName, L"WallFlow settings", style, CW_USEDEFAULT,
                      CW_USEDEFAULT, 0, 0, nullptr, nullptr, instance_, this);
    if (hwnd_ == nullptr) {
        return;
    }

    // Centre on the monitor with the mouse (where the tray icon was just clicked).
    POINT cursor{};
    ::GetCursorPos(&cursor);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    ::GetMonitorInfoW(::MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &monitor);
    // Move onto that monitor first, so GetDpiForWindow reports its DPI.
    ::SetWindowPos(hwnd_, nullptr, monitor.rcWork.left, monitor.rcWork.top, 0, 0,
                   SWP_NOZORDER | SWP_NOACTIVATE);
    dpi_ = ::GetDpiForWindow(hwnd_);

    create_fonts();
    create_controls();
    rebuild_monitor_rows();
    refresh_monitors();  // creates the group rows, so the size below is right
    const SIZE size = wanted_size();
    width_ = size.cx;
    height_ = size.cy;
    RECT frame{0, 0, scale(width_), scale(height_)};
    ::AdjustWindowRectExForDpi(&frame, style, FALSE, WS_EX_CONTROLPARENT, dpi_);
    const int width = frame.right - frame.left;
    const int height = frame.bottom - frame.top;
    const RECT& work = monitor.rcWork;
    ::SetWindowPos(hwnd_, nullptr, work.left + (work.right - work.left - width) / 2,
                   work.top + (work.bottom - work.top - height) / 2, width, height,
                   SWP_NOZORDER | SWP_NOACTIVATE);

    layout();
    apply_theme();  // before the window is first shown, so it never flashes white in dark mode
    fill_from_settings();
}

void SettingsWindow::create_fonts() {
    // The font Windows uses for message boxes and dialogs (Segoe UI 9 pt), at this DPI.
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof metrics;
    ::SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, dpi_);
    font_.reset(::CreateFontIndirectW(&metrics.lfMessageFont));
    LOGFONTW heading = metrics.lfMessageFont;
    heading.lfWeight = FW_SEMIBOLD;
    heading.lfHeight = ::MulDiv(heading.lfHeight, 120, 100);
    heading_font_.reset(::CreateFontIndirectW(&heading));
}

HWND SettingsWindow::add(const wchar_t* type, const wchar_t* text, DWORD style, int id, DWORD ex_style) {
    HWND control = ::CreateWindowExW(ex_style, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, hwnd_,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    ::SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font_.get()), FALSE);
    return control;
}

void SettingsWindow::create_controls() {
    constexpr DWORD label = SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX;
    constexpr DWORD field = ES_AUTOHSCROLL | WS_TABSTOP;
    // Toggles are owner-drawn buttons: we paint the switch ourselves (draw_toggle), because a
    // standard checkbox ignores the text colour we set and stays black in dark mode.
    constexpr DWORD toggle = BS_OWNERDRAW | WS_TABSTOP;

    // Created in tab order.
    folder_heading_ = add(WC_STATICW, L"Videos folder", label);
    folder_ = add(WC_EDITW, L"", field | ES_READONLY, kFolder, WS_EX_CLIENTEDGE);
    browse_ = add(WC_BUTTONW, L"Browse...", BS_PUSHBUTTON | WS_TABSTOP, kBrowse);
    interval_label_ = add(WC_STATICW, L"Duration", label);
    interval_ = add(WC_EDITW, L"", field, kInterval, WS_EX_CLIENTEDGE);
    interval_hint_ = add(WC_STATICW, L"seconds", label);
    wait_loop_ = add(WC_BUTTONW, L"Wait for the loop to end before switching", toggle, kWaitForLoopEnd);
    shuffle_ = add(WC_BUTTONW, L"Shuffle", toggle, kShuffle);
    mute_ = add(WC_BUTTONW, L"Mute", toggle, kMute);
    volume_label_ = add(WC_STATICW, L"Volume", label);
    volume_ = add(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | TBS_BOTH | WS_TABSTOP, kVolume);
    ::SendMessageW(volume_, TBM_SETRANGE, FALSE, MAKELPARAM(0, 100));
    ::SendMessageW(volume_, TBM_SETPAGESIZE, 0, 10);
    volume_value_ = add(WC_STATICW, L"", label);
    autostart_ = add(WC_BUTTONW, L"Run on startup", toggle, kStartWithWindows);
    memory_saving_ = add(WC_BUTTONW, L"Memory saving mode", toggle, kMemorySaving);

    videos_heading_ = add(WC_STATICW, L"Videos", label);
    list_ = add(WC_LISTVIEWW, L"",
                LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | WS_TABSTOP, kVideoList);
    ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    const wchar_t* columns[] = {L"Video", L"Loop start", L"Loop end", L"Options"};
    for (int i = 0; i < 4; ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT;
        column.pszText = const_cast<wchar_t*>(columns[i]);  // the API is not const-correct
        ListView_InsertColumn(list_, i, &column);
    }
    // The header (column titles) belongs to the list, and so do its notifications; this
    // "subclass" lets us see them (to colour the header text in dark mode).
    ::SetWindowSubclass(list_, &SettingsWindow::list_proc, 1, reinterpret_cast<DWORD_PTR>(this));
    ::SetWindowSubclass(volume_, &SettingsWindow::slider_proc, 1, reinterpret_cast<DWORD_PTR>(this));
    // Time fields take only digits and ':' (and '.' in the loop fields): data = decimals.
    ::SetWindowSubclass(interval_, &SettingsWindow::time_field_proc, 1, FALSE);

    loop_start_label_ = add(WC_STATICW, L"Loop start", label);
    loop_start_ = add(WC_EDITW, L"", field, kLoopStart, WS_EX_CLIENTEDGE);
    loop_end_label_ = add(WC_STATICW, L"Loop end", label);
    loop_end_ = add(WC_EDITW, L"", field, kLoopEnd, WS_EX_CLIENTEDGE);
    for (HWND edit : {loop_start_, loop_end_}) {
        ::SetWindowSubclass(edit, &SettingsWindow::time_field_proc, 1, TRUE);
    }
    reset_loop_ = add(WC_BUTTONW, L"Reset", BS_PUSHBUTTON | WS_TABSTOP, kResetLoop);
    compatible_ = add(WC_BUTTONW, L"Compatible decoding", toggle, kCompatible);
    preview_ = add(WC_BUTTONW, L"Preview", BS_PUSHBUTTON | WS_TABSTOP, kPreview);
    play_now_ = add(WC_BUTTONW, L"Play now", BS_PUSHBUTTON | WS_TABSTOP, kPlayNow);
    only_ = add(WC_BUTTONW, L"Play only this video", toggle, kOnlyVideo);
    // With 2+ monitors the switch is replaced by a drop-down (refresh_monitors shows one).
    only_label_ = add(WC_STATICW, L"Play only this video", label | SS_NOTIFY);
    only_choice_ = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, kOnlyChoice);
    // Not SS_CENTERIMAGE (that keeps it to one line): a long message wraps to a second line.
    status_ = add(WC_STATICW, L"", SS_LEFT | SS_NOPREFIX);
    version_ = add(WC_STATICW, (L"Version " + std::wstring(version())).c_str(), label);
    apply_ = add(WC_BUTTONW, L"Apply", BS_PUSHBUTTON | WS_TABSTOP, kApply);

    // The Monitors section's fixed parts (hidden with one monitor). The rows come and go with
    // the monitors and groups (rebuild_monitor_rows, refresh_monitors).
    monitors_heading_ = add(WC_STATICW, L"Monitors", label);
    identify_ = add(WC_BUTTONW, L"Identify", BS_PUSHBUTTON | WS_TABSTOP, kIdentify);
    layout_ = add(WC_STATICW, L"", SS_OWNERDRAW);  // the picture of the monitors, draw_layout
    together_ = add(WC_BUTTONW, L"Switch all groups at the same time", toggle, kTogether);
    advanced_ = add(WC_BUTTONW, L"Advanced timing", BS_OWNERDRAW | WS_TABSTOP, kAdvanced);
    advanced_hint_ = add(WC_STATICW, L"Same timer = same moment. Empty seconds: the Duration.", label);

    for (HWND heading : {folder_heading_, videos_heading_, monitors_heading_}) {
        ::SendMessageW(heading, WM_SETFONT, reinterpret_cast<WPARAM>(heading_font_.get()), FALSE);
    }

    // The memory note, shown when the mouse rests on the loop fields.
    tooltip_ = ::CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                 WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, hwnd_, nullptr,
                                 instance_, nullptr);
    ::SendMessageW(tooltip_, TTM_SETMAXTIPWIDTH, 0, scale(320));
    ::SendMessageW(tooltip_, TTM_SETDELAYTIME, TTDT_AUTOPOP, 20000);
    const std::pair<HWND, const wchar_t*> control_tips[] = {
        {loop_start_label_, kLoopTooltip}, {loop_start_, kLoopTooltip},
        {loop_end_label_, kLoopTooltip},    {loop_end_, kLoopTooltip},
        {only_label_, kOnlyChoiceTooltip},  {only_choice_, kOnlyChoiceTooltip},
        {play_now_, kPlayNowTooltip}};
    for (const auto& [tool, text] : control_tips) {
        TOOLINFOW info{};
        info.cbSize = sizeof info;
        // TTF_IDISHWND: the tool is the whole control; TTF_SUBCLASS: the tooltip watches the
        // control's mouse messages itself.
        info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        info.hwnd = hwnd_;
        info.uId = reinterpret_cast<UINT_PTR>(tool);
        info.lpszText = const_cast<wchar_t*>(text);
        ::SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    }
    // The two per-video switches are disabled until a video is picked, and a disabled control
    // gets no mouse messages: they go to the window under it, ours. So each switch gets two
    // tools: the control itself (while enabled) and its rectangle on our window (while
    // disabled; the rectangle is set in layout()).
    const std::tuple<HWND, const wchar_t*, UINT_PTR> switch_tips[] = {
        {compatible_, kCompatibleTooltip, kCompatibleTip},
        {only_, kOnlyTooltip, kOnlyTip},
        {together_, kTogetherTooltip, kTogetherTip},
        {memory_saving_, kMemorySavingTooltip, kMemorySavingTip}};
    for (const auto& [control, text, rect_id] : switch_tips) {
        TOOLINFOW info{};
        info.cbSize = sizeof info;
        info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        info.hwnd = hwnd_;
        info.uId = reinterpret_cast<UINT_PTR>(control);
        info.lpszText = const_cast<wchar_t*>(text);
        ::SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
        info.uFlags = TTF_SUBCLASS;
        info.uId = rect_id;
        ::SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    }
    // Labels only get mouse messages (and so tooltips) with SS_NOTIFY.
    for (HWND tool : {loop_start_label_, loop_end_label_}) {
        ::SetWindowLongPtrW(tool, GWL_STYLE, ::GetWindowLongPtrW(tool, GWL_STYLE) | SS_NOTIFY);
    }
}

void SettingsWindow::fit_toggle(HWND toggle) {
    // A switch is as wide as what draw_toggle paints: the pill, the gap, the text, and room for
    // the focus rectangle. Wider, and clicks far to the right of the text would flip it.
    const std::wstring text = text_of(toggle);
    HDC dc = ::GetDC(toggle);
    HGDIOBJ old_font = ::SelectObject(dc, font_.get());
    SIZE size{};
    ::GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    ::SelectObject(dc, old_font);
    ::ReleaseDC(toggle, dc);

    RECT rect{};
    ::GetWindowRect(toggle, &rect);
    ::MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&rect), 2);
    const int width = scale(kPillLeft + kPillWidth + kPillGap + kFocusPad) + size.cx;
    ::MoveWindow(toggle, rect.left, rect.top, width, rect.bottom - rect.top, FALSE);
}

void SettingsWindow::layout() {
    // Positions at 96 DPI, scaled. One place for the whole layout, so a DPI change (window
    // dragged to another monitor) just runs this again.
    auto place = [this](HWND control, int x, int y, int width, int height) {
        ::MoveWindow(control, scale(x), scale(y), scale(width), scale(height), FALSE);
    };
    constexpr int m = kMargin;
    constexpr int right = kWidth - kMargin;
    constexpr int row = 26;

    place(folder_heading_, m, 14, 300, 24);
    place(folder_, m, 42, 372, row);
    place(browse_, right - 96, 41, 96, 28);

    place(interval_label_, m, 84, 64, row);
    place(interval_, m + 68, 84, 70, row);
    place(interval_hint_, m + 148, 84, 200, row);
    place(wait_loop_, m, 118, 420, row);
    place(shuffle_, m, 150, 420, row);
    place(mute_, m, 182, 110, row);
    place(volume_label_, m + 130, 182, 56, row);
    place(volume_, m + 186, 182, 230, row);
    place(volume_value_, m + 424, 182, 40, row);
    place(autostart_, m, 214, 300, row);
    place(memory_saving_, m + 200, 214, 280, row);

    place(videos_heading_, m, 256, 400, 24);
    place(list_, m, 284, right - m, 196);
    place(loop_start_label_, m, 492, 70, row);
    place(loop_start_, m + 72, 492, 80, row);
    place(loop_end_label_, m + 170, 492, 62, row);
    place(loop_end_, m + 234, 492, 80, row);
    place(reset_loop_, right - 110, 491, 110, 28);
    place(compatible_, m, 524, 360, row);
    place(preview_, right - 110, 523, 110, 28);
    place(play_now_, right - 110, 555, 110, 28);
    place(only_, m, 556, 300, row);
    place(only_label_, m, 556, 134, row);
    place(only_choice_, m + 138, 557, 200, 240);  // a combo box's height includes its list

    // The bottom rows span the whole window (both columns with 2+ monitors).
    const int bottom = height_ > 0 ? height_ : kHeight;
    const int far_right = (width_ > 0 ? width_ : kWidth) - kMargin;
    {
        // Two lines high, the first exactly where a centred one-line label would be (as
        // before), so a long message (a file name) wraps instead of being cut off.
        HDC dc = ::GetDC(status_);
        HGDIOBJ old_font = ::SelectObject(dc, font_.get());
        TEXTMETRICW tm{};
        ::GetTextMetricsW(dc, &tm);
        ::SelectObject(dc, old_font);
        ::ReleaseDC(status_, dc);
        const int top = scale(bottom - 82) + (scale(22) - tm.tmHeight) / 2;
        ::MoveWindow(status_, scale(m), top, scale(far_right - m), 2 * tm.tmHeight, FALSE);
    }
    place(version_, m, bottom - 39, 160, 22);
    place(apply_, far_right - 96, bottom - 44, 96, 30);

    if (has_monitors()) {
        // The second column: x from kWidth (the first column's right margin is the gap).
        constexpr int c = kWidth;
        constexpr int c_right = kWidth + kColumnWidth - kMargin;
        const Column col = column();
        place(monitors_heading_, c, 14, 200, 24);
        place(identify_, c_right - 96, 11, 96, 28);
        place(layout_, c, 48, c_right - c, 100);
        for (std::size_t i = 0; i < monitor_rows_.size(); ++i) {
            const MonitorRow& r = monitor_rows_[i];
            const int y = col.rows_top + static_cast<int>(i) * kMonitorRow;
            place(r.name, c, y, 104, row);
            place(r.where, c + 108, y, 176, row);
            place(r.video_label, c + 292, y, 44, row);
            place(r.letter, c + 340, y + 1, 70, 240);  // a combo box's height includes its list
        }
        place(together_, c, col.together, 420, row);
        place(advanced_, c, col.advanced, 160, row);
        place(advanced_hint_, c, col.hint, c_right - c, 22);
        for (std::size_t i = 0; i < group_rows_.size(); ++i) {
            const GroupRow& r = group_rows_[i];
            const int y = col.groups_top + static_cast<int>(i) * kMonitorRow;
            place(r.name, c, y, 80, row);
            place(r.monitors, c + 84, y, 150, row);
            place(r.timer, c + 240, y + 1, 96, 240);
            place(r.seconds, c + 344, y, 64, row);
            place(r.unit, c + 412, y, 24, row);
        }
    }

    for (HWND toggle : {wait_loop_, shuffle_, mute_, autostart_, memory_saving_, compatible_, only_, together_}) {
        fit_toggle(toggle);
    }
    for (const auto& [control, id] : {std::pair{compatible_, kCompatibleTip}, std::pair{only_, kOnlyTip},
                                      std::pair{together_, kTogetherTip}, std::pair{memory_saving_, kMemorySavingTip}}) {
        TOOLINFOW info{};
        info.cbSize = sizeof info;
        info.hwnd = hwnd_;
        info.uId = id;
        ::GetWindowRect(control, &info.rect);
        // Screen coordinates -> our client coordinates (2 points: the rectangle's corners).
        ::MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&info.rect), 2);
        ::SendMessageW(tooltip_, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&info));
    }

    // Columns: the loop columns fixed, the name takes what is left (minus a scrollbar).
    RECT list{};
    ::GetClientRect(list_, &list);
    const int time_column = scale(76);
    const int decoding_column = scale(110);
    // Room for the scrollbar, unless the list shows it already (then the client area is
    // narrower by it): layout() runs again once the list is filled.
    const bool has_scrollbar = (::GetWindowLongPtrW(list_, GWL_STYLE) & WS_VSCROLL) != 0;
    const int scrollbar = has_scrollbar ? 0 : ::GetSystemMetricsForDpi(SM_CXVSCROLL, dpi_);
    ListView_SetColumnWidth(list_, 0, std::max(scale(100), static_cast<int>(list.right) - 2 * time_column -
                                                                decoding_column - scrollbar));
    ListView_SetColumnWidth(list_, 1, time_column);
    ListView_SetColumnWidth(list_, 2, time_column);
    ListView_SetColumnWidth(list_, 3, decoding_column);

    // Inner padding for the text fields.
    std::vector<HWND> edits{folder_, interval_, loop_start_, loop_end_};
    for (const GroupRow& r : group_rows_) {
        edits.push_back(r.seconds);
    }
    for (HWND edit : edits) {
        ::SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(scale(4), scale(4)));
    }
    ::InvalidateRect(hwnd_, nullptr, TRUE);
}

// ---- Light and dark ---------------------------------------------------------------------

void SettingsWindow::apply_theme() {
    dark_ = apps_use_dark_theme();
    palette_ = dark_ ? Palette{kDarkBackground, RGB(255, 255, 255), RGB(170, 170, 170), RGB(45, 45, 45),
                               RGB(95, 95, 95), RGB(150, 128, 255), RGB(255, 255, 255), RGB(255, 153, 164)}
                     : Palette{kLightBackground, RGB(26, 26, 26), RGB(96, 96, 96), RGB(255, 255, 255),
                               RGB(190, 190, 190), RGB(98, 70, 234), RGB(255, 255, 255), RGB(196, 43, 28)};
    background_brush_.reset(::CreateSolidBrush(palette_.background));
    field_brush_.reset(::CreateSolidBrush(palette_.field));

    set_dark_title_bar(hwnd_, dark_);
    // Theme classes with a "DarkMode_" prefix are the dark versions of the standard ones,
    // the same ones File Explorer uses. nullptr = back to the control's normal theme.
    const wchar_t* button_theme = dark_ ? L"DarkMode_Explorer" : nullptr;
    for (HWND button : {browse_, reset_loop_, preview_, play_now_, apply_}) {
        ::SetWindowTheme(button, button_theme, nullptr);
    }
    for (HWND edit : {folder_, interval_, loop_start_, loop_end_}) {
        ::SetWindowTheme(edit, dark_ ? L"DarkMode_CFD" : nullptr, nullptr);
    }
    ::SetWindowTheme(list_, dark_ ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    ::SetWindowTheme(ListView_GetHeader(list_), dark_ ? L"DarkMode_ItemsView" : L"ItemsView", nullptr);
    ::SetWindowTheme(tooltip_, dark_ ? L"DarkMode_Explorer" : nullptr, nullptr);
    theme_monitor_controls();
    // The slider caches its background; a theme reset (WM_THEMECHANGED) makes it drop that.
    ::SetWindowTheme(volume_, nullptr, nullptr);
    ListView_SetBkColor(list_, palette_.field);
    ListView_SetTextBkColor(list_, palette_.field);
    ListView_SetTextColor(list_, palette_.text);

    ::RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

// ---- Showing the settings ---------------------------------------------------------------

void SettingsWindow::fill_from_settings() {
    ::SetWindowTextW(folder_, settings_.folder.empty() ? L"(none chosen)" : settings_.folder.c_str());
    ::SetWindowTextW(interval_, seconds_text(settings_.interval).c_str());
    ::SendMessageW(volume_, TBM_SETPOS, TRUE, settings_.volume);
    ::SetWindowTextW(volume_value_, std::to_wstring(settings_.volume).c_str());
    ::EnableWindow(volume_, !settings_.mute);
    for (HWND toggle : {wait_loop_, shuffle_, mute_, autostart_, memory_saving_}) {
        ::InvalidateRect(toggle, nullptr, FALSE);
    }
    fill_video_list();
    refresh_monitors();
    update_apply_button();
}

void SettingsWindow::update_apply_button() {
    ::EnableWindow(apply_, settings_ != applied_ || fields_edited());
}

bool SettingsWindow::fields_edited() const {
    // Text typed into a field counts as a change before the field is left: otherwise Apply
    // stays greyed out while typing, and a click on a disabled button does not even move the
    // focus out of the field. apply() checks and stores the fields first.
    if (text_of(interval_) != seconds_text(settings_.interval)) {
        return true;
    }
    for (const GroupRow& r : group_rows_) {
        if (text_of(r.seconds) != timer_seconds_text(r.timer_number)) {
            return true;
        }
    }
    const int row = selected_row();
    return row >= 0 && (text_of(loop_start_) != rows_[row].start || text_of(loop_end_) != rows_[row].end);
}

void SettingsWindow::fill_video_list() {
    // Keep the selection on the same video across a refresh.
    const int selected = selected_row();
    const std::wstring selected_name = selected >= 0 ? rows_[selected].name : std::wstring();

    rows_ = video_rows(settings_.folder.empty() ? std::vector<std::filesystem::path>{}
                                                : scan_folder(settings_.folder),
                       settings_, monitors_.size());
    ::SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list_);
    int reselect = -1;
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        VideoRow& row = rows_[i];
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.pszText = row.name.data();
        ListView_InsertItem(list_, &item);
        ListView_SetItemText(list_, i, 1, row.start.data());
        ListView_SetItemText(list_, i, 2, row.end.data());
        std::wstring options = options_text(row);
        ListView_SetItemText(list_, i, 3, options.data());
        if (row.name == selected_name) {
            reselect = i;
        }
    }
    if (reselect >= 0) {
        ListView_SetItemState(list_, reselect, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    ::SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
    ::InvalidateRect(list_, nullptr, TRUE);

    std::wstring heading = L"Videos";
    if (settings_.folder.empty()) {
        heading += L" (choose a folder first)";
    } else if (rows_.empty()) {
        heading += L" (none in this folder)";
    } else {
        heading += L" in this folder (" + std::to_wstring(rows_.size()) + L")";
    }
    ::SetWindowTextW(videos_heading_, heading.c_str());
    show_selected_loop();
    update_rotation_controls();
}

int SettingsWindow::selected_row() const {
    const int row = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
    return row >= 0 && row < static_cast<int>(rows_.size()) ? row : -1;
}

void SettingsWindow::show_selected_loop() {
    const int row = selected_row();
    const bool any = row >= 0;
    ::SetWindowTextW(loop_start_, any ? rows_[row].start.c_str() : L"");
    ::SetWindowTextW(loop_end_, any ? rows_[row].end.c_str() : L"");
    for (HWND control : {loop_start_, loop_end_, reset_loop_, compatible_, preview_, play_now_, only_,
                         only_choice_}) {
        ::EnableWindow(control, any);
    }
    ::InvalidateRect(compatible_, nullptr, FALSE);
    ::InvalidateRect(only_, nullptr, FALSE);
    fill_only_choice();
}

void SettingsWindow::set_status(const std::wstring& text, bool error) {
    status_error_ = error;
    ::SetWindowTextW(status_, text.c_str());
    ::InvalidateRect(status_, nullptr, TRUE);
}

bool SettingsWindow::toggle_on(int id) const {
    switch (id) {
        case kWaitForLoopEnd:
            return settings_.wait_for_loop_end;
        case kShuffle:
            return settings_.shuffle;
        case kMute:
            return settings_.mute;
        case kStartWithWindows:
            return settings_.start_with_windows;
        case kMemorySaving:
            return settings_.memory_saving_mode;
        case kTogether:
            return timing_of(plan_groups(monitors_, settings_)) == Timing::Together;
        case kCompatible: {
            const int row = selected_row();
            return row >= 0 && rows_[row].compatible;
        }
        case kOnlyVideo: {
            const int row = selected_row();
            return row >= 0 && rows_[row].only;
        }
        default:
            return false;
    }
}

// ---- Changing the settings --------------------------------------------------------------

void SettingsWindow::changed(const std::wstring& status) {
    update_apply_button();
    set_status(settings_ == applied_ ? std::wstring() : status, false);
}

bool SettingsWindow::apply() {
    // Fields that were typed in but not left yet count too.
    if (!commit_interval() || !commit_loop() || !commit_timer_seconds()) {
        return false;  // the red message says what is wrong; nothing is applied
    }
    if (settings_ == applied_) {
        set_status(L"Nothing to apply.", false);
        update_apply_button();
        return true;
    }
    applied_ = settings_;
    on_change_(settings_);
    update_apply_button();
    set_status(L"Applied.", false);
    return true;
}

void SettingsWindow::close_asking() {
    // Also catches text typed into a field that was not left yet.
    const bool fields_ok = commit_interval() && commit_loop() && commit_timer_seconds();
    if (!fields_ok || settings_ != applied_) {
        const int answer = ::MessageBoxW(hwnd_, L"Apply your changes before closing?", L"WallFlow settings",
                                         MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDCANCEL || (answer == IDYES && !apply())) {
            return;  // stay open (after a failed Apply the red message says why)
        }
        if (answer == IDNO) {
            settings_ = applied_;  // discard
        }
    }
    ::DestroyWindow(hwnd_);
}

void SettingsWindow::on_command(int id, int code) {
    switch (id) {
        case kBrowse:
            browse_folder();
            break;
        case kWaitForLoopEnd:
        case kShuffle:
        case kMute:
        case kStartWithWindows:
        case kMemorySaving:
        case kCompatible:
        case kOnlyVideo:
        case kTogether:
            // A quick second click on an owner-drawn button arrives as a double-click.
            if (code == BN_CLICKED || code == BN_DOUBLECLICKED) {
                toggle(id);
            }
            break;
        case kInterval:
            if (code == EN_KILLFOCUS) {
                commit_interval();
            } else if (code == EN_CHANGE) {
                update_apply_button();
            }
            break;
        case kLoopStart:
        case kLoopEnd:
            if (code == EN_KILLFOCUS) {
                ::PostMessageW(hwnd_, kLoopFocusMessage, 0, 0);
            } else if (code == EN_CHANGE) {
                update_apply_button();
            }
            break;
        case kResetLoop:
            clear_loop();
            break;
        case kPreview:
            preview();
            break;
        case kPlayNow:
            play_now();
            break;
        case kOnlyChoice:
            if (code == CBN_SELCHANGE) {
                pick_only_choice();
            }
            break;
        case kIdentify:
            identify();
            break;
        case kAdvanced:
            if (code == BN_CLICKED || code == BN_DOUBLECLICKED) {
                advanced_open_ = !advanced_open_;
                refresh_monitors();
            }
            break;
        case IDOK:  // Enter (sent by IsDialogMessage)
        case kApply:
            apply();
            break;
        case IDCANCEL:  // Esc still closes, like the title bar's X
            close_asking();
            break;
        default:
            if (code == CBN_SELCHANGE && id >= kMonitorLetter &&
                id < kMonitorLetter + static_cast<int>(monitor_rows_.size())) {
                pick_letter(static_cast<std::size_t>(id - kMonitorLetter));
            } else if (code == CBN_SELCHANGE && id >= kGroupTimer &&
                       id < kGroupTimer + static_cast<int>(group_rows_.size())) {
                pick_timer(static_cast<std::size_t>(id - kGroupTimer));
            } else if (id >= kGroupSeconds && id < kGroupSeconds + static_cast<int>(group_rows_.size())) {
                if (code == EN_KILLFOCUS) {
                    commit_timer_seconds();
                } else if (code == EN_CHANGE) {
                    update_apply_button();
                }
            }
            break;
    }
}

void SettingsWindow::toggle(int id) {
    std::wstring status;
    switch (id) {
        case kWaitForLoopEnd:
            settings_.wait_for_loop_end = !settings_.wait_for_loop_end;
            status = settings_.wait_for_loop_end
                         ? L"Switches wait for the end of a loop (a video may play longer)."
                         : L"Switches happen on time, even in the middle of a video.";
            break;
        case kShuffle:
            settings_.shuffle = !settings_.shuffle;
            status = settings_.shuffle ? L"Shuffle on." : L"Shuffle off: videos play in name order.";
            break;
        case kMute:
            settings_.mute = !settings_.mute;
            ::EnableWindow(volume_, !settings_.mute);
            if (on_audio_) {
                on_audio_(settings_.mute, settings_.volume);  // hear it now
            }
            status = settings_.mute ? L"Muted (the audio is not even decoded)." : L"Sound on.";
            break;
        case kStartWithWindows:
            settings_.start_with_windows = !settings_.start_with_windows;
            status = settings_.start_with_windows ? L"WallFlow will start when you log in."
                                                  : L"WallFlow will not start by itself.";
            break;
        case kMemorySaving:
            settings_.memory_saving_mode = !settings_.memory_saving_mode;
            status = settings_.memory_saving_mode
                         ? L"Memory saving on: the video unloads after 60 s covered."
                         : L"Memory saving off: the video stays loaded while covered.";
            break;
        case kCompatible: {
            const int row = selected_row();
            if (row < 0) {
                return;
            }
            VideoRow& video = rows_[row];
            video.compatible = !video.compatible;
            set_compatible(settings_, video.name, video.compatible);
            std::wstring options = options_text(video);
            ListView_SetItemText(list_, row, 3, options.data());
            status = video.compatible ? L"Compatible decoding for " + video.name + L"."
                                      : L"Normal decoding for " + video.name + L".";
            break;
        }
        case kOnlyVideo: {
            const int row = selected_row();
            if (row < 0) {
                return;
            }
            const bool on = !rows_[row].only;
            // The same as "On all monitors" in the multi-monitor drop-down: on replaces any
            // per-monitor "only" video left from a multi-monitor setup, off turns it off.
            set_only_choice(settings_, rows_[row].name, on ? std::optional<std::wstring>(L"") : std::nullopt);
            show_only_marks();
            status = on ? std::wstring(L"Only this video will play, looping.")
                        : std::wstring(L"All videos in the folder will play again.");
            break;
        }
        case kTogether: {
            // From off or custom: all together. From all together: each group on its own.
            set_switch_together(settings_, !toggle_on(kTogether));
            status = settings_.switch_together ? L"All groups switch at the same time."
                                               : L"Groups switch one after another.";
            refresh_monitors();
            break;
        }
        default:
            return;
    }
    ::InvalidateRect(::GetDlgItem(hwnd_, id), nullptr, FALSE);
    changed(status);
}

bool SettingsWindow::commit_interval() {
    const IntervalField field = read_interval(text_of(interval_));
    if (!field.seconds) {
        set_status(field.error, true);
        return false;
    }
    ::SetWindowTextW(interval_, seconds_text(*field.seconds).c_str());  // "5:00" -> "300"
    if (*field.seconds != settings_.interval) {
        settings_.interval = *field.seconds;
        changed(L"Each video plays for " + seconds_text(*field.seconds) + L" seconds.");
        refresh_monitors();  // the timers' empty seconds fields show the Duration
    }
    return true;
}

std::wstring SettingsWindow::timer_seconds_text(int timer) const {
    const auto own = settings_.timer_durations.find(timer);
    return own != settings_.timer_durations.end() ? seconds_text(own->second) : std::wstring();
}

bool SettingsWindow::commit_timer_seconds() {
    Settings next = settings_;
    std::wstring status;
    for (const GroupRow& r : group_rows_) {
        const std::wstring text = text_of(r.seconds);
        if (text == timer_seconds_text(r.timer_number)) {
            continue;  // unchanged (another row on the same timer may have changed it)
        }
        const std::wstring timer = L"Timer " + std::to_wstring(r.timer_number);
        if (text.empty()) {
            next.timer_durations.erase(r.timer_number);
            status = timer + L" uses the Duration again.";
            continue;
        }
        const IntervalField field = read_interval(text);
        if (!field.seconds) {
            set_status(timer + L": " + field.error, true);
            return false;
        }
        next.timer_durations[r.timer_number] = *field.seconds;
        status = timer + L": each video plays " + seconds_text(*field.seconds) + L" seconds.";
    }
    if (next != settings_) {
        settings_ = std::move(next);
        refresh_monitors();  // rows on the same timer show the new value too
        changed(status);
    } else if (status_error_) {
        set_status(L"", false);  // the mistake was fixed
    }
    return true;
}

bool SettingsWindow::commit_loop() {
    const int row = selected_row();
    if (row < 0) {
        return true;
    }
    const LoopFields fields = read_loop(text_of(loop_start_), text_of(loop_end_));
    if (!fields.loop) {
        set_status(fields.error, true);
        return false;
    }
    Settings next = settings_;
    set_loop(next, rows_[row].name, *fields.loop);
    // Show the times as stored ("2" -> "0:02").
    ::SetWindowTextW(loop_start_, time_text(fields.loop->start).c_str());
    ::SetWindowTextW(loop_end_, time_text(fields.loop->end).c_str());
    if (next == settings_) {
        if (status_error_) {
            set_status(L"", false);  // the mistake was fixed by typing the old value again
        }
        return true;
    }
    settings_ = std::move(next);
    rows_[row].start = time_text(fields.loop->start);
    rows_[row].end = time_text(fields.loop->end);
    ListView_SetItemText(list_, row, 1, rows_[row].start.data());
    ListView_SetItemText(list_, row, 2, rows_[row].end.data());
    changed(fields.loop->start || fields.loop->end ? L"New loop for " + rows_[row].name + L"."
                                                    : L"Loop reset for " + rows_[row].name + L".");
    return true;
}

void SettingsWindow::clear_loop() {
    ::SetWindowTextW(loop_start_, L"");
    ::SetWindowTextW(loop_end_, L"");
    commit_loop();
}

void SettingsWindow::cancel_folder_picker() {
    if (picker_ != nullptr) {
        picker_->Close(HRESULT_FROM_WIN32(ERROR_CANCELLED));  // Show() returns this
    }
}

void SettingsWindow::update_rotation_controls() {
    // One video on all monitors, or every monitor group pinned to its own: nothing rotates.
    // Greyed only: the values stay as they are and count again when a monitor rotates.
    const bool alone = std::any_of(rows_.begin(), rows_.end(), [](const VideoRow& row) { return row.only; }) ||
                       nothing_rotates(rows_, plan_groups(monitors_, settings_), settings_, monitors_.size());
    for (HWND control : {interval_, wait_loop_, shuffle_}) {
        ::EnableWindow(control, !alone);
        ::InvalidateRect(control, nullptr, FALSE);
    }
}

void SettingsWindow::preview() {
    const int row = selected_row();
    if (row < 0 || !commit_loop()) {
        return;  // nothing selected, or the loop fields have a mistake (shown in red)
    }
    const VideoRow& video = rows_[row];
    on_preview_(settings_.folder / video.name, settings_.loop_for(video.name), video.compatible);
    set_status(L"Showing " + video.name + L" on the desktop. Apply or close the window to go back.", false);
}

void SettingsWindow::play_now() {
    const int row = selected_row();
    if (row < 0 || !on_play_now_) {
        return;
    }
    const std::wstring name = rows_[row].name;
    if (settings_.folder != applied_.folder) {
        set_status(L"Apply the new folder first: Play now plays from the folder in use.", true);
        return;
    }
    // What plays now is what was applied: those groups, and their "only" videos.
    const std::vector<MonitorGroup> groups = plan_groups(monitors_, applied_);
    auto alone = [this](const MonitorGroup& group) {
        return !applied_.only_video_for(group.letter, monitors_.size()).empty();
    };
    const bool all_alone = !groups.empty() && std::all_of(groups.begin(), groups.end(), alone);
    if (all_alone) {
        // Name the video: the selected row is often not the one that has the switch on.
        const std::wstring only = applied_.only_video.empty()
                                      ? applied_.only_video_for(groups.front().letter, monitors_.size())
                                      : applied_.only_video;
        set_status(groups.size() > 1 && applied_.only_video.empty()
                       ? L"Every monitor plays only one video: set Play only this video to Off for one "
                         L"(and apply) to play another."
                       : L"Play only this video is on for " + only + L": turn it off (and apply) to play "
                         L"another.",
                   true);
        return;
    }
    std::optional<std::wstring> letter;
    std::wstring where = L"";
    if (groups.size() > 1) {
        constexpr UINT kAll = 1;
        constexpr UINT kFirstGroup = 2;
        HMENU menu = ::CreatePopupMenu();
        ::AppendMenuW(menu, MF_STRING, kAll, L"All monitors");
        ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        for (std::size_t k = 0; k < groups.size(); ++k) {
            const std::wstring text =
                group_monitors_text(groups[k]) + (alone(groups[k]) ? L" (plays only one video)" : L"");
            ::AppendMenuW(menu, MF_STRING | (alone(groups[k]) ? MF_GRAYED : 0), kFirstGroup + k, text.c_str());
        }
        RECT button{};
        ::GetWindowRect(play_now_, &button);
        // TPM_RETURNCMD: returns the picked item's id (0 = closed without a pick) instead of
        // sending WM_COMMAND, so the pick is handled right here.
        const UINT chosen = static_cast<UINT>(::TrackPopupMenu(
            menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, button.left, button.bottom, 0,
            hwnd_, nullptr));
        ::DestroyMenu(menu);
        if (chosen == 0) {
            return;
        }
        if (chosen >= kFirstGroup) {
            letter = groups[chosen - kFirstGroup].letter;
            where = L" on " + group_monitors_text(groups[chosen - kFirstGroup]);
        } else {
            where = L" on all monitors";
        }
    }
    on_play_now_(name, letter);
    set_status(L"Playing " + name + where + L" now. The rotation goes on from it.", false);
}

void SettingsWindow::fill_only_choice() {
    if (!has_monitors()) {
        return;  // one monitor: the switch
    }
    const int row = selected_row();
    const std::vector<MonitorGroup> groups = plan_groups(monitors_, settings_);
    ::SendMessageW(only_choice_, CB_RESETCONTENT, 0, 0);
    only_letters_.clear();
    auto item = [this](const std::wstring& text) {
        ::SendMessageW(only_choice_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    };
    item(L"Off");
    item(L"On all monitors");
    if (groups.size() > 1) {
        for (const MonitorGroup& group : groups) {
            item(L"On " + group_monitors_text(group));
            only_letters_.push_back(group.letter);
        }
    }
    int index = 0;
    if (row >= 0) {
        if (const auto choice = only_choice(settings_, rows_[row].name)) {
            if (choice->empty()) {
                index = 1;
            } else {
                const auto at = std::find(only_letters_.begin(), only_letters_.end(), *choice);
                if (at == only_letters_.end()) {
                    // A letter no monitor has now (settings.json, or a monitor unplugged).
                    item(L"On Video " + *choice + L" (no monitor now)");
                    only_letters_.push_back(*choice);
                    index = static_cast<int>(only_letters_.size()) + 1;
                } else {
                    index = static_cast<int>(at - only_letters_.begin()) + 2;
                }
            }
        }
    }
    ::SendMessageW(only_choice_, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
}

void SettingsWindow::pick_only_choice() {
    const int row = selected_row();
    if (row < 0) {
        return;
    }
    const auto index = static_cast<int>(::SendMessageW(only_choice_, CB_GETCURSEL, 0, 0));
    std::optional<std::wstring> choice;
    std::wstring status = L"All videos in the folder will play again.";
    if (index == 1) {
        choice = std::wstring();
        status = L"Only this video will play, on all monitors.";
    } else if (index >= 2 && index - 2 < static_cast<int>(only_letters_.size())) {
        choice = only_letters_[static_cast<std::size_t>(index - 2)];
        status = L"Only this video will play on Video " + *choice + L"; the others rotate.";
    }
    set_only_choice(settings_, rows_[row].name, choice);
    if (choice && !choice->empty() &&
        nothing_rotates(rows_, plan_groups(monitors_, settings_), settings_, monitors_.size())) {
        status = L"Only this video will play on Video " + *choice + L". Every monitor now plays one video.";
    }
    show_only_marks();
    changed(status);
}

void SettingsWindow::show_only_marks() {
    refresh_only_marks(rows_, settings_, monitors_.size());
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        std::wstring options = options_text(rows_[i]);
        ListView_SetItemText(list_, i, 3, options.data());
    }
    ::InvalidateRect(only_, nullptr, FALSE);  // the switch shows the selected row's mark
    update_rotation_controls();
}

void SettingsWindow::browse_folder() {
    const auto folder = pick_folder(hwnd_, settings_.folder, picker_);
    if (!folder || *folder == settings_.folder) {
        return;
    }
    settings_.folder = *folder;
    ::SetWindowTextW(folder_, settings_.folder.c_str());
    fill_video_list();
    changed(L"New folder.");
}

// ---- Painting ---------------------------------------------------------------------------

void SettingsWindow::draw_toggle(const DRAWITEMSTRUCT& item) {
    HDC dc = item.hDC;
    const RECT& area = item.rcItem;
    ::FillRect(dc, &area, background_brush_.get());

    // A switch like Windows 11's: a pill, filled with the accent colour when on, with a knob
    // that sits on the right when on and on the left when off.
    const bool on = toggle_on(static_cast<int>(item.CtlID));
    // "Custom" (only the timing switch): a dashed pill with the knob in the middle.
    const bool mixed = item.CtlID == kTogether && together_mixed();
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const int height = scale(20);
    const int width = scale(kPillWidth);
    const int top = area.top + (area.bottom - area.top - height) / 2;
    const RECT pill{area.left + scale(kPillLeft), top, area.left + scale(kPillLeft) + width, top + height};

    const COLORREF accent = disabled ? palette_.track : palette_.accent;
    const COLORREF line = disabled ? palette_.track : palette_.secondary;
    {
        Gdiplus::Graphics g(dc);
        smooth(g);
        // The outline is centred on the path: inset by half its width so it stays inside.
        const float pen = static_cast<float>(std::max(1, scale(1)));
        const float x = static_cast<float>(pill.left) + pen / 2;
        const float y = static_cast<float>(pill.top) + pen / 2;
        const float w = static_cast<float>(width) - pen;
        const float h = static_cast<float>(height) - pen;
        // A pill: two half circles joined by straight lines (CloseFigure adds them).
        Gdiplus::GraphicsPath path;
        path.AddArc(x, y, h, h, 90, 180);
        path.AddArc(x + w - h, y, h, h, 270, 180);
        path.CloseFigure();
        Gdiplus::SolidBrush fill(to_gdiplus(on ? accent : palette_.background));
        g.FillPath(&fill, &path);
        Gdiplus::Pen outline(to_gdiplus(on || mixed ? accent : line), pen);
        if (mixed) {
            outline.SetDashStyle(Gdiplus::DashStyleDash);
        }
        g.DrawPath(&outline, &path);

        const float knob = static_cast<float>(height - scale(10));
        float knob_left = on ? static_cast<float>(pill.right - scale(5)) - knob
                             : static_cast<float>(pill.left + scale(5));
        if (mixed) {
            knob_left = static_cast<float>(pill.left) + (static_cast<float>(width) - knob) / 2;
        }
        const float knob_top = static_cast<float>(pill.top) + (static_cast<float>(height) - knob) / 2;
        Gdiplus::SolidBrush knob_fill(to_gdiplus(on ? palette_.knob : mixed ? accent : line));
        g.FillEllipse(&knob_fill, knob_left, knob_top, knob, knob);
    }  // the Graphics object is done with the DC before GDI draws the text

    const std::wstring text = text_of(item.hwndItem);
    RECT text_area{pill.right + scale(kPillGap), area.top, area.right, area.bottom};
    HGDIOBJ old_font = ::SelectObject(dc, font_.get());
    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, disabled ? palette_.secondary : palette_.text);
    ::DrawTextW(dc, text.c_str(), -1, &text_area, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    if ((item.itemState & ODS_FOCUS) != 0 && (item.itemState & ODS_NOFOCUSRECT) == 0) {
        RECT focus = text_area;
        ::DrawTextW(dc, text.c_str(), -1, &focus, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
        focus.top = area.top + scale(2);
        focus.bottom = area.bottom - scale(2);
        ::InflateRect(&focus, scale(kFocusPad / 2), 0);
        ::DrawFocusRect(dc, &focus);
    }
    ::SelectObject(dc, old_font);
}

LRESULT SettingsWindow::draw_slider(const NMCUSTOMDRAW& draw) {
    // The slider asks before painting each part; we paint the track and the knob ourselves
    // (the standard ones are light grey in both themes) and leave the rest to it.
    if (draw.dwDrawStage == CDDS_PREPAINT) {
        // Our own background too: the slider keeps a copy of the brush it got from
        // WM_CTLCOLORSTATIC, so after a light/dark switch it would paint the old colour.
        ::FillRect(draw.hdc, &draw.rc, background_brush_.get());
        return CDRF_NOTIFYITEMDRAW;
    }
    if (draw.dwDrawStage != CDDS_ITEMPREPAINT) {
        return CDRF_DODEFAULT;
    }
    const bool enabled = ::IsWindowEnabled(volume_) != FALSE;
    const COLORREF accent = enabled ? palette_.accent : palette_.track;
    if (draw.dwItemSpec == TBCD_CHANNEL) {
        RECT thumb{};
        ::SendMessageW(volume_, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        const int middle = (draw.rc.top + draw.rc.bottom) / 2;
        const int half = std::max(1, scale(2));
        const int split = (thumb.left + thumb.right) / 2;
        const RECT done{draw.rc.left, middle - half, split, middle + half};
        const RECT rest{split, middle - half, draw.rc.right, middle + half};
        UniqueGdi<HBRUSH> done_fill(::CreateSolidBrush(accent));
        UniqueGdi<HBRUSH> rest_fill(::CreateSolidBrush(palette_.track));
        ::FillRect(draw.hdc, &done, done_fill.get());
        ::FillRect(draw.hdc, &rest, rest_fill.get());
        return CDRF_SKIPDEFAULT;
    }
    if (draw.dwItemSpec == TBCD_THUMB) {
        const RECT& r = draw.rc;
        const int size = std::min(r.right - r.left, r.bottom - r.top) - scale(2);
        const int left = (r.left + r.right - size) / 2;
        const int top = (r.top + r.bottom - size) / 2;
        // A ring in the field colour with an accent dot inside, like Windows 11's slider.
        Gdiplus::Graphics g(draw.hdc);
        smooth(g);
        const auto outer = static_cast<float>(size);
        const auto ring = static_cast<float>(scale(3));
        Gdiplus::SolidBrush ring_fill(to_gdiplus(palette_.field));
        g.FillEllipse(&ring_fill, static_cast<float>(left), static_cast<float>(top), outer, outer);
        Gdiplus::SolidBrush dot(to_gdiplus(accent));
        g.FillEllipse(&dot, static_cast<float>(left) + ring, static_cast<float>(top) + ring,
                      outer - 2 * ring, outer - 2 * ring);
        return CDRF_SKIPDEFAULT;
    }
    return CDRF_DODEFAULT;
}

LRESULT CALLBACK SettingsWindow::list_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                           UINT_PTR, DWORD_PTR self_data) {
    auto* self = reinterpret_cast<SettingsWindow*>(self_data);
    if (msg == WM_NOTIFY) {
        // The header's "about to paint" notifications: give the column titles our text colour.
        const auto* header = reinterpret_cast<const NMHDR*>(lparam);
        if (header->hwndFrom == ListView_GetHeader(hwnd) && header->code == NM_CUSTOMDRAW) {
            const auto* draw = reinterpret_cast<const NMCUSTOMDRAW*>(lparam);
            if (draw->dwDrawStage == CDDS_PREPAINT) {
                return CDRF_NOTIFYITEMDRAW;
            }
            if (draw->dwDrawStage == CDDS_ITEMPREPAINT) {
                ::SetTextColor(draw->hdc, self->palette_.text);
                return CDRF_DODEFAULT;
            }
        }
    } else if (msg == WM_NCDESTROY) {
        ::RemoveWindowSubclass(hwnd, &SettingsWindow::list_proc, 1);
    }
    return ::DefSubclassProc(hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK SettingsWindow::time_field_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                                 UINT_PTR, DWORD_PTR decimals) {
    if (msg == WM_CHAR) {
        const auto c = static_cast<wchar_t>(wparam);
        // Below 32 are keys like Backspace and Ctrl+A/C/V/X: let the edit control have them.
        if (c >= 32 && !time_char_allowed(c, decimals != FALSE)) {
            ::MessageBeep(MB_OK);
            return 0;  // swallowed: the character never reaches the field
        }
    } else if (msg == WM_PASTE) {
        // A paste skips WM_CHAR: check the clipboard text ourselves.
        std::optional<std::wstring> text;
        if (::OpenClipboard(hwnd)) {
            if (HANDLE data = ::GetClipboardData(CF_UNICODETEXT)) {
                if (const auto* chars = static_cast<const wchar_t*>(::GlobalLock(data))) {
                    text = pasted_time_text(chars, decimals != FALSE);
                    ::GlobalUnlock(data);
                }
            }
            ::CloseClipboard();
        }
        if (text) {
            // TRUE: the paste can be undone (Ctrl+Z), like a normal one.
            ::SendMessageW(hwnd, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(text->c_str()));
        } else {
            ::MessageBeep(MB_OK);
        }
        return 0;
    } else if (msg == WM_NCDESTROY) {
        ::RemoveWindowSubclass(hwnd, &SettingsWindow::time_field_proc, 1);
    }
    return ::DefSubclassProc(hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK SettingsWindow::slider_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                             UINT_PTR, DWORD_PTR self_data) {
    auto* self = reinterpret_cast<SettingsWindow*>(self_data);
    if (msg == WM_LBUTTONDOWN) {
        // A standard slider moves one page (10) towards a click on its track. Like Windows 11's
        // sliders, jump to the clicked point instead. The knob is then under the mouse, so the
        // default handling below starts a drag from there.
        RECT channel{};
        RECT thumb{};
        ::SendMessageW(hwnd, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
        ::SendMessageW(hwnd, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        const POINT click{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        if (::PtInRect(&thumb, click) == FALSE) {
            // The knob's centre travels from channel.left + half a knob to channel.right - half.
            const int half = (thumb.right - thumb.left) / 2;
            const int from = channel.left + half;
            const int span = std::max(1, static_cast<int>(channel.right - channel.left) - 2 * half);
            const auto low = static_cast<int>(::SendMessageW(hwnd, TBM_GETRANGEMIN, 0, 0));
            const auto high = static_cast<int>(::SendMessageW(hwnd, TBM_GETRANGEMAX, 0, 0));
            const int clamped = std::clamp(static_cast<int>(click.x) - from, 0, span);
            const int position = low + static_cast<int>(std::lround(
                                           static_cast<double>(clamped) * (high - low) / span));
            ::SendMessageW(hwnd, TBM_SETPOS, TRUE, position);
            self->volume_moved();
        }
    } else if (msg == WM_NCDESTROY) {
        ::RemoveWindowSubclass(hwnd, &SettingsWindow::slider_proc, 1);
    }
    return ::DefSubclassProc(hwnd, msg, wparam, lparam);
}

void SettingsWindow::volume_moved() {
    // The slider itself repaints only where the knob was and is; our track is coloured up to
    // the knob, so the whole control must be repainted or the old colour stays behind.
    ::InvalidateRect(volume_, nullptr, FALSE);
    const auto volume = static_cast<int>(::SendMessageW(volume_, TBM_GETPOS, 0, 0));
    if (volume != settings_.volume) {
        settings_.volume = volume;
        ::SetWindowTextW(volume_value_, std::to_wstring(volume).c_str());
        if (on_audio_) {
            on_audio_(settings_.mute, settings_.volume);  // hear it now
        }
        changed(L"Volume " + std::to_wstring(volume) + L".");
    }
}

// ---- Monitors section ---------------------------------------------------------------------

SettingsWindow::Column SettingsWindow::column() const {
    Column col{};
    col.rows_top = 160;
    col.together = col.rows_top + static_cast<int>(monitor_rows_.size()) * kMonitorRow + 6;
    col.advanced = col.together + 34;
    col.hint = col.advanced + 32;
    col.groups_top = col.hint + 28;
    col.bottom = panel_open() ? col.groups_top + static_cast<int>(group_rows_.size()) * kMonitorRow
                              : col.advanced + 26;
    return col;
}

SIZE SettingsWindow::wanted_size() const {
    if (!has_monitors()) {
        return {kWidth, kHeight};  // one monitor: exactly the window of before
    }
    return {kWidth + kColumnWidth, std::max(kHeight, column().bottom + 20 + kBottomRows)};
}

void SettingsWindow::resize_to_fit() {
    const SIZE size = wanted_size();
    // Compared with the real client size, not only the size set last time: Windows may have
    // changed it since (see kRefitMessage).
    RECT client{};
    ::GetClientRect(hwnd_, &client);
    if (size.cx == width_ && size.cy == height_ && client.right == scale(size.cx) &&
        client.bottom == scale(size.cy)) {
        return;
    }
    width_ = size.cx;
    height_ = size.cy;
    const auto style = static_cast<DWORD>(::GetWindowLongPtrW(hwnd_, GWL_STYLE));
    const auto ex_style = static_cast<DWORD>(::GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
    RECT frame{0, 0, scale(width_), scale(height_)};
    ::AdjustWindowRectExForDpi(&frame, style, FALSE, ex_style, dpi_);
    ::SetWindowPos(hwnd_, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top,
                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    layout();  // the bottom rows follow the new size
}

void SettingsWindow::rebuild_monitor_rows() {
    for (const MonitorRow& r : monitor_rows_) {
        for (HWND control : {r.name, r.where, r.video_label, r.letter}) {
            ::DestroyWindow(control);
        }
    }
    monitor_rows_.clear();
    if (!has_monitors()) {
        return;
    }
    constexpr DWORD label = SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX;
    const std::vector<std::wstring> letters = letter_choices(monitors_.size());
    for (std::size_t i = 0; i < monitors_.size(); ++i) {
        MonitorRow r;
        r.name = add(WC_STATICW, (L"Monitor " + std::to_wstring(i + 1)).c_str(), SS_OWNERDRAW);
        r.where = add(WC_STATICW, describe(monitors_[i], monitors_).c_str(), label);
        r.video_label = add(WC_STATICW, L"Video", label);
        r.letter = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                       kMonitorLetter + static_cast<int>(i));
        for (const std::wstring& letter : letters) {
            ::SendMessageW(r.letter, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(letter.c_str()));
        }
        monitor_rows_.push_back(r);
    }
    theme_monitor_controls();
}

void SettingsWindow::destroy_group_rows() {
    for (const GroupRow& r : group_rows_) {
        TOOLINFOW info{};
        info.cbSize = sizeof info;
        info.hwnd = hwnd_;
        info.uId = reinterpret_cast<UINT_PTR>(r.seconds);
        ::SendMessageW(tooltip_, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&info));
        for (HWND control : {r.name, r.monitors, r.timer, r.seconds, r.unit}) {
            ::DestroyWindow(control);
        }
    }
    group_rows_.clear();
}

void SettingsWindow::refresh_monitors() {
    if (hwnd_ == nullptr) {
        return;
    }
    const bool show = has_monitors();
    for (HWND control : {monitors_heading_, identify_, layout_, together_, advanced_, only_label_, only_choice_}) {
        ::ShowWindow(control, show ? SW_SHOWNA : SW_HIDE);
    }
    ::ShowWindow(only_, show ? SW_HIDE : SW_SHOWNA);  // one monitor: the switch, as before
    fill_only_choice();
    if (!show) {
        destroy_group_rows();
        ::ShowWindow(advanced_hint_, SW_HIDE);
        resize_to_fit();
        layout();
        return;
    }
    const std::vector<MonitorGroup> groups = plan_groups(monitors_, settings_);

    // Each monitor's letter. A letter from settings.json beyond the offered ones is added.
    for (const MonitorGroup& group : groups) {
        for (const std::size_t i : group.monitors) {
            if (i >= monitor_rows_.size()) {
                continue;
            }
            HWND combo = monitor_rows_[i].letter;
            auto at = ::SendMessageW(combo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                     reinterpret_cast<LPARAM>(group.letter.c_str()));
            if (at == CB_ERR) {
                at = ::SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(group.letter.c_str()));
            }
            ::SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(at), 0);
        }
    }

    // One row per group under Advanced timing: rebuilt when the groups changed.
    bool same = group_rows_.size() == groups.size();
    for (std::size_t k = 0; same && k < groups.size(); ++k) {
        same = group_rows_[k].letter == groups[k].letter;
    }
    if (!same) {
        destroy_group_rows();
        constexpr DWORD label = SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX;
        for (std::size_t k = 0; k < groups.size(); ++k) {
            GroupRow r;
            r.letter = groups[k].letter;
            r.name = add(WC_STATICW, (L"Video " + r.letter).c_str(), SS_OWNERDRAW);
            r.monitors = add(WC_STATICW, L"", label);
            r.timer = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                          kGroupTimer + static_cast<int>(k));
            r.seconds = add(WC_EDITW, L"", ES_AUTOHSCROLL | WS_TABSTOP, kGroupSeconds + static_cast<int>(k),
                            WS_EX_CLIENTEDGE);
            // Whole seconds or minutes:seconds, like the Duration field.
            ::SetWindowSubclass(r.seconds, &SettingsWindow::time_field_proc, 1, FALSE);
            r.unit = add(WC_STATICW, L"s", label);
            TOOLINFOW info{};
            info.cbSize = sizeof info;
            info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            info.hwnd = hwnd_;
            info.uId = reinterpret_cast<UINT_PTR>(r.seconds);
            info.lpszText = const_cast<wchar_t*>(kTimerSecondsTooltip);
            ::SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
            group_rows_.push_back(r);
        }
        theme_monitor_controls();
    }
    // Timers 1..(number of groups): enough for every group to have its own.
    // The empty seconds fields show the Duration in grey (a "cue banner").
    const std::wstring duration = seconds_text(settings_.interval);
    for (std::size_t k = 0; k < groups.size(); ++k) {
        GroupRow& r = group_rows_[k];
        r.timer_number = groups[k].timer;
        ::SetWindowTextW(r.monitors, group_monitors_text(groups[k]).c_str());
        const std::wstring seconds = timer_seconds_text(r.timer_number);
        if (text_of(r.seconds) != seconds) {
            ::SetWindowTextW(r.seconds, seconds.c_str());
        }
        ::SendMessageW(r.seconds, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(duration.c_str()));
        ::SendMessageW(r.timer, CB_RESETCONTENT, 0, 0);
        const int count = std::max(static_cast<int>(groups.size()), groups[k].timer);
        for (int t = 1; t <= count; ++t) {
            const std::wstring text = L"Timer " + std::to_wstring(t);
            ::SendMessageW(r.timer, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        }
        ::SendMessageW(r.timer, CB_SETCURSEL, static_cast<WPARAM>(groups[k].timer - 1), 0);
    }

    const bool several = groups.size() > 1;
    ::SetWindowTextW(together_, together_mixed() ? L"Switch all groups at the same time (custom)"
                                                 : L"Switch all groups at the same time");
    ::EnableWindow(together_, several);
    ::EnableWindow(advanced_, several);
    const bool open = panel_open();
    ::ShowWindow(advanced_hint_, open ? SW_SHOWNA : SW_HIDE);
    for (const GroupRow& r : group_rows_) {
        for (HWND control : {r.name, r.monitors, r.timer, r.seconds, r.unit}) {
            ::ShowWindow(control, open ? SW_SHOWNA : SW_HIDE);
        }
    }
    fix_tab_order();
    resize_to_fit();
    layout();
}

void SettingsWindow::theme_monitor_controls() {
    if (hwnd_ == nullptr) {
        return;
    }
    ::SetWindowTheme(identify_, dark_ ? L"DarkMode_Explorer" : nullptr, nullptr);
    auto combo_theme = [this](HWND combo) { ::SetWindowTheme(combo, dark_ ? L"DarkMode_CFD" : nullptr, nullptr); };
    for (const MonitorRow& r : monitor_rows_) {
        combo_theme(r.letter);
    }
    combo_theme(only_choice_);
    for (const GroupRow& r : group_rows_) {
        combo_theme(r.timer);
        combo_theme(r.seconds);  // an edit: DarkMode_CFD is the dark text field too
    }
}

void SettingsWindow::fix_tab_order() {
    // Tab moves through the controls in z-order. Ours were created after Apply and Close, so
    // chain them in after the last per-video control instead.
    HWND after = only_choice_;
    auto next = [&after](HWND control) {
        ::SetWindowPos(control, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        after = control;
    };
    next(monitors_heading_);
    next(identify_);
    next(layout_);
    for (const MonitorRow& r : monitor_rows_) {
        for (HWND control : {r.name, r.where, r.video_label, r.letter}) {
            next(control);
        }
    }
    next(together_);
    next(advanced_);
    next(advanced_hint_);
    for (const GroupRow& r : group_rows_) {
        for (HWND control : {r.name, r.monitors, r.timer, r.seconds, r.unit}) {
            next(control);
        }
    }
}

bool SettingsWindow::together_mixed() const {
    return has_monitors() && timing_of(plan_groups(monitors_, settings_)) == Timing::Custom;
}

void SettingsWindow::identify() {
    if (!identify_overlay_) {
        identify_overlay_ = std::make_unique<IdentifyOverlay>(instance_);
    }
    // The letters as the window shows them (maybe not applied yet).
    std::vector<IdentifyOverlay::Mark> marks;
    for (const MonitorGroup& group : plan_groups(monitors_, settings_)) {
        for (const std::size_t i : group.monitors) {
            marks.push_back({monitors_[i].rect, monitors_[i].dpi, std::to_wstring(i + 1),
                             L"Video " + group.letter, group_color(group.letter, true)});
        }
    }
    identify_overlay_->show(marks);
}

void SettingsWindow::pick_letter(std::size_t monitor) {
    const std::wstring letter = text_of(monitor_rows_[monitor].letter);
    set_monitor_letter(settings_, monitors_, monitor, letter);
    changed(L"Monitor " + std::to_wstring(monitor + 1) + L" shows Video " + letter + L".");
    ::PostMessageW(hwnd_, kRefreshMonitorsMessage, 0, 0);
}

void SettingsWindow::pick_timer(std::size_t group) {
    const GroupRow& r = group_rows_[group];
    const auto timer = static_cast<int>(::SendMessageW(r.timer, CB_GETCURSEL, 0, 0)) + 1;
    set_group_timer(settings_, monitors_, r.letter, timer);
    changed(L"Video " + r.letter + L" switches on Timer " + std::to_wstring(timer) + L".");
    ::PostMessageW(hwnd_, kRefreshMonitorsMessage, 0, 0);
}

void SettingsWindow::draw_static(const DRAWITEMSTRUCT& item) {
    HDC dc = item.hDC;
    const RECT& area = item.rcItem;
    ::FillRect(dc, &area, background_brush_.get());
    if (item.hwndItem == layout_) {
        draw_layout(dc, area);
        return;
    }
    // A name with a dot in its group's colour: "Monitor 2" or "Video B".
    std::wstring letter;
    const std::vector<MonitorGroup> groups = plan_groups(monitors_, settings_);
    for (std::size_t i = 0; i < monitor_rows_.size(); ++i) {
        if (monitor_rows_[i].name == item.hwndItem) {
            for (const MonitorGroup& group : groups) {
                if (std::find(group.monitors.begin(), group.monitors.end(), i) != group.monitors.end()) {
                    letter = group.letter;
                }
            }
        }
    }
    for (const GroupRow& r : group_rows_) {
        if (r.name == item.hwndItem) {
            letter = r.letter;
        }
    }
    const int dot = scale(10);
    const int top = (area.top + area.bottom - dot) / 2;
    {
        Gdiplus::Graphics g(dc);
        smooth(g);
        Gdiplus::SolidBrush fill(to_gdiplus(group_color(letter, dark_)));
        g.FillEllipse(&fill, static_cast<float>(area.left + scale(1)), static_cast<float>(top),
                      static_cast<float>(dot), static_cast<float>(dot));
    }
    const std::wstring text = text_of(item.hwndItem);
    RECT text_area{area.left + scale(1) + dot + scale(8), area.top, area.right, area.bottom};
    HGDIOBJ old_font = ::SelectObject(dc, font_.get());
    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, palette_.text);
    ::DrawTextW(dc, text.c_str(), -1, &text_area, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    ::SelectObject(dc, old_font);
}

void SettingsWindow::draw_layout(HDC dc, const RECT& area) {
    // The monitors as Windows arranges them, each filled with a tint of its group's colour and
    // framed in it, with its number in the middle.
    const std::vector<MonitorGroup> groups = plan_groups(monitors_, settings_);
    const std::vector<Rect> rects =
        fit_layout(monitors_, area.right - area.left, area.bottom - area.top, scale(6));
    HGDIOBJ old_font = ::SelectObject(dc, heading_font_.get());
    ::SetBkMode(dc, TRANSPARENT);
    for (const MonitorGroup& group : groups) {
        const COLORREF color = group_color(group.letter, dark_);
        for (const std::size_t i : group.monitors) {
            if (i >= rects.size()) {
                continue;
            }
            RECT r{area.left + rects[i].left, area.top + rects[i].top, area.left + rects[i].right,
                   area.top + rects[i].bottom};
            UniqueGdi<HBRUSH> frame(::CreateSolidBrush(color));
            ::FillRect(dc, &r, frame.get());
            RECT inner = r;
            ::InflateRect(&inner, -std::max(1, scale(2)), -std::max(1, scale(2)));
            UniqueGdi<HBRUSH> tint(::CreateSolidBrush(blend(palette_.background, color, 0.25)));
            ::FillRect(dc, &inner, tint.get());
            ::SetTextColor(dc, palette_.text);
            const std::wstring text = std::to_wstring(i + 1) + L" · " + group.letter;
            ::DrawTextW(dc, text.c_str(), -1, &inner, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        }
    }
    ::SelectObject(dc, old_font);
}

void SettingsWindow::draw_expander(const DRAWITEMSTRUCT& item) {
    HDC dc = item.hDC;
    const RECT& area = item.rcItem;
    ::FillRect(dc, &area, background_brush_.get());
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    // A triangle pointing right (closed) or down (open), then the text, in the accent colour
    // like a link: it opens something, it does not change a setting.
    const std::wstring text = std::wstring(advanced_open_ ? L"▾  " : L"▸  ") + text_of(item.hwndItem);
    HGDIOBJ old_font = ::SelectObject(dc, font_.get());
    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, disabled ? palette_.secondary : palette_.accent);
    RECT text_area = area;
    ::DrawTextW(dc, text.c_str(), -1, &text_area, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    if ((item.itemState & ODS_FOCUS) != 0 && (item.itemState & ODS_NOFOCUSRECT) == 0) {
        RECT focus = text_area;
        ::DrawTextW(dc, text.c_str(), -1, &focus, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
        focus.top = area.top + scale(2);
        focus.bottom = area.bottom - scale(2);
        ::InflateRect(&focus, scale(kFocusPad / 2), 0);
        ::DrawFocusRect(dc, &focus);
    }
    ::SelectObject(dc, old_font);
}

// ---- Messages ---------------------------------------------------------------------------

LRESULT SettingsWindow::on_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_NCCREATE:
            hwnd_ = hwnd;
            break;

        case WM_ERASEBKGND: {
            RECT client{};
            ::GetClientRect(hwnd, &client);
            ::FillRect(reinterpret_cast<HDC>(wparam), &client, background_brush_.get());
            return 1;
        }

        // Before a control paints, it asks its parent for colours and a background brush.
        case WM_CTLCOLORSTATIC: {  // labels, the slider, and read-only text fields
            HDC dc = reinterpret_cast<HDC>(wparam);
            const auto control = reinterpret_cast<HWND>(lparam);
            if (control == folder_) {
                ::SetTextColor(dc, palette_.text);
                ::SetBkColor(dc, palette_.field);
                return reinterpret_cast<LRESULT>(field_brush_.get());
            }
            COLORREF color = palette_.text;
            if (control == status_) {
                color = status_error_ ? palette_.error : palette_.secondary;
            } else if (control == interval_hint_ || control == version_ || control == advanced_hint_) {
                color = palette_.secondary;
            } else {
                for (const MonitorRow& r : monitor_rows_) {
                    if (control == r.where) {
                        color = palette_.secondary;
                    }
                }
                for (const GroupRow& r : group_rows_) {
                    if (control == r.monitors) {
                        color = palette_.secondary;
                    }
                }
            }
            ::SetTextColor(dc, color);
            ::SetBkColor(dc, palette_.background);
            return reinterpret_cast<LRESULT>(background_brush_.get());
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wparam);
            ::SetTextColor(dc, palette_.text);
            ::SetBkColor(dc, palette_.field);
            return reinterpret_cast<LRESULT>(field_brush_.get());
        }
        case WM_CTLCOLORLISTBOX: {  // the drop-down list of a combo box
            HDC dc = reinterpret_cast<HDC>(wparam);
            ::SetTextColor(dc, palette_.text);
            ::SetBkColor(dc, palette_.field);
            return reinterpret_cast<LRESULT>(field_brush_.get());
        }
        case WM_CTLCOLORBTN:  // the corners around rounded buttons
            return reinterpret_cast<LRESULT>(background_brush_.get());

        case WM_DRAWITEM: {
            const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
            if (item.CtlType == ODT_STATIC) {
                draw_static(item);
            } else if (item.hwndItem == advanced_) {
                draw_expander(item);
            } else {
                draw_toggle(item);
            }
            return TRUE;
        }

        case kRefreshMonitorsMessage:
            refresh_monitors();
            update_rotation_controls();  // a new Video letter can pin (or free) the last rotating group
            return 0;

        case WM_SIZE:
            // width_ is 0 until create() has sized the window; minimized has no size to fix.
            if (width_ != 0 && wparam != SIZE_MINIMIZED) {
                const SIZE size = wanted_size();
                if (LOWORD(lparam) != scale(size.cx) || HIWORD(lparam) != scale(size.cy)) {
                    ::PostMessageW(hwnd, kRefitMessage, 0, 0);  // after Windows has finished
                }
            }
            break;

        case kRefitMessage:
            if (!::IsIconic(hwnd)) {
                resize_to_fit();
            }
            return 0;

        case WM_COMMAND:
            on_command(LOWORD(wparam), HIWORD(wparam));
            return 0;

        case kLoopFocusMessage: {
            const HWND focus = ::GetFocus();
            if (focus != loop_start_ && focus != loop_end_) {
                commit_loop();
            }
            return 0;
        }

        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<const NMHDR*>(lparam);
            if (header->hwndFrom == volume_ && header->code == NM_CUSTOMDRAW) {
                return draw_slider(*reinterpret_cast<const NMCUSTOMDRAW*>(lparam));
            }
            if (header->hwndFrom == list_ && header->code == LVN_ITEMCHANGED) {
                const auto* change = reinterpret_cast<const NMLISTVIEW*>(lparam);
                if ((change->uChanged & LVIF_STATE) != 0 &&
                    ((change->uNewState ^ change->uOldState) & LVIS_SELECTED) != 0) {
                    show_selected_loop();
                }
            }
            break;
        }

        case WM_HSCROLL:
            if (reinterpret_cast<HWND>(lparam) == volume_) {
                volume_moved();
            }
            return 0;

        case WM_SETTINGCHANGE:
            if (is_theme_change(lparam)) {
                apply_theme();  // the user switched light/dark: follow at once
            }
            break;

        case WM_DPICHANGED: {
            // Dragged to a monitor with other scaling: Windows suggests the new window rectangle.
            dpi_ = HIWORD(wparam);
            create_fonts();
            for (HWND child = ::GetWindow(hwnd, GW_CHILD); child != nullptr; child = ::GetWindow(child, GW_HWNDNEXT)) {
                const bool heading = child == folder_heading_ || child == videos_heading_ ||
                                     child == monitors_heading_;
                ::SendMessageW(child, WM_SETFONT,
                               reinterpret_cast<WPARAM>(heading ? heading_font_.get() : font_.get()), FALSE);
            }
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            ::SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                           suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            layout();
            resize_to_fit();  // the combo boxes' new font may change nothing, but be exact
            return 0;
        }

        case WM_CLOSE:  // the title bar's X
            close_asking();
            return 0;

        case WM_DESTROY:
            if (on_closed_) {
                on_closed_();  // e.g. end a preview
            }
            break;

        case WM_NCDESTROY:
            hwnd_ = nullptr;  // the object stays; show() creates a new window next time
            // The rows' controls were children: they are gone with the window.
            monitor_rows_.clear();
            group_rows_.clear();
            width_ = 0;
            height_ = 0;
            break;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace wallflow::win
