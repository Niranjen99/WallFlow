#pragma once

#include <windows.h>

#include <vector>

#include "wallflow/coverage.hpp"

namespace wallflow::win {

// Watches other programs' windows through WinEvent hooks and, whenever something happens that
// could change whether the screen is covered (focus moves, a window is shown, hidden,
// minimized, restored, cloaked, moved or resized), (re)starts a timer on `window`. A burst of
// events, such as dragging a window, therefore ends in a single WM_TIMER `delay_ms` after it
// calms down. No polling: when nothing happens, nothing runs.
//
// Separately, when Explorer shows a wallpaper layer inside Progman (is_wallpaper_layer), it
// (re)starts `layer_timer_id`: the video may now be covered and its order must be checked.
//
// Only one instance may exist at a time (the hook callback has no context pointer, see .cpp).
// Create and destroy it on the thread that runs the message loop.
class WindowEvents {
public:
    WindowEvents(HWND window, UINT_PTR timer_id, UINT delay_ms, UINT_PTR layer_timer_id,
                 UINT layer_delay_ms);
    ~WindowEvents();

    WindowEvents(const WindowEvents&) = delete;
    WindowEvents& operator=(const WindowEvents&) = delete;

    // While watching, every move or resize of `desktop` (the window our wallpaper windows are
    // children of) (re)starts `timer_id` on the app's window, `delay_ms` later. Our windows
    // move with their parent, so after such a move they may no longer cover their monitors.
    // Hooks location changes of the desktop's process only (Explorer); the caller stops the
    // watch after a short while, so mouse movements over the taskbar do not wake us all day.
    void watch_desktop(HWND desktop, UINT_PTR timer_id, UINT delay_ms);
    void stop_watching_desktop();

private:
    static void CALLBACK on_event(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG id_object,
                                  LONG id_child, DWORD thread, DWORD time);
    void watch_moves_of(HWND foreground);

    HWND window_;
    UINT_PTR timer_id_;
    UINT delay_ms_;
    UINT_PTR layer_timer_id_;
    UINT layer_delay_ms_;
    std::vector<HWINEVENTHOOK> hooks_;
    HWINEVENTHOOK move_hook_ = nullptr;  // location changes, only for the foreground process
    DWORD move_process_ = 0;
    HWINEVENTHOOK desktop_hook_ = nullptr;  // location changes of Explorer, while watching
    HWND desktop_ = nullptr;
    UINT_PTR desktop_timer_id_ = 0;
    UINT desktop_delay_ms_ = 0;
};

// The facts is_monitor_covered() needs, for every visible top-level window.
std::vector<WindowState> snapshot_windows();

}  // namespace wallflow::win
