#pragma once

#include <windows.h>
#include <commctrl.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include "wallflow/monitors.hpp"
#include "wallflow/settings.hpp"
#include "wallflow/settings_form.hpp"
#include "wallflow/win/identify_window.hpp"
#include "wallflow/win/window_proc.hpp"

struct IFileDialog;  // <shobjidl.h>, only used through a pointer here

namespace wallflow::win {

// Frees a GDI object (brush, font, pen) when the unique_ptr goes away.
struct GdiDeleter {
    void operator()(void* object) const { ::DeleteObject(static_cast<HGDIOBJ>(object)); }
};
// HBRUSH is a pointer type (HBRUSH__*); unique_ptr wants the type it points to.
template <typename Handle>
using UniqueGdi = std::unique_ptr<std::remove_pointer_t<Handle>, GdiDeleter>;

// The settings window, opened from the tray. Plain Win32 controls, laid out in code, scaled
// for the monitor's DPI, and coloured for the Windows light or dark app theme (switching live).
//
// Changes wait for the Apply button (or Enter). The window keeps two copies of the settings:
// `applied_` (what WallFlow uses now) and `settings_` (what the window shows, with the user's
// pending edits). Apply checks the text fields, then hands `settings_` to `on_change` (the app
// saves settings.json and applies it). A mistake is shown in red and nothing is applied.
class SettingsWindow {
public:
    using ChangeHandler = std::function<void(const Settings&)>;
    using Action = std::function<void()>;
    using PreviewHandler =
        std::function<void(const std::filesystem::path& file, const LoopSetting& loop, bool compatible)>;
    using AudioHandler = std::function<void(bool muted, int volume)>;
    // "Play now": the video named `name` (in the applied folder) on every group of monitors,
    // or only on the group with Video `letter`.
    using PlayNowHandler =
        std::function<void(const std::wstring& name, const std::optional<std::wstring>& letter)>;

    // on_preview: show a video on the desktop now (not applied); on_play_now: play a video now
    // and rotate on from it (not a setting); on_audio: mute/volume moved (heard at once, not
    // applied); on_closed: the window closed (end a preview, undo audio that was not applied).
    SettingsWindow(HINSTANCE instance, ChangeHandler on_change, PreviewHandler on_preview,
                   PlayNowHandler on_play_now, AudioHandler on_audio, Action on_closed);
    ~SettingsWindow();

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    // Opens the window (or brings it to the front) showing `settings`. `monitors` in display
    // order: with 2 or more the window has a Monitors section (Video letters and timing).
    void show(const Settings& settings, const std::vector<MonitorInfo>& monitors);
    // Monitors were plugged in, removed or moved: show the new list.
    void monitors_changed(const std::vector<MonitorInfo>& monitors);
    // The settings changed elsewhere (settings.json edited by hand): show the new values.
    void update(const Settings& settings);
    // Videos were added to or deleted from the folder: refresh the list.
    void videos_changed();
    // Tab, Shift+Tab, Enter and Esc between the controls. The message loop calls this first;
    // true means the message was handled here.
    bool handle_dialog_message(MSG& msg);
    // Closes the folder picker if it is open (the app is quitting).
    void cancel_folder_picker();

private:
    template <typename T>
    friend LRESULT CALLBACK window_proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT on_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK list_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                      UINT_PTR id, DWORD_PTR self);
    static LRESULT CALLBACK slider_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR id, DWORD_PTR self);
    // The duration and loop fields: drops characters a time cannot contain (typed or pasted).
    static LRESULT CALLBACK time_field_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                            UINT_PTR id, DWORD_PTR decimals);
    // The slider moved (any way): show the number, repaint, play it at once.
    void volume_moved();

    struct Palette {
        COLORREF background, text, secondary, field, track, accent, knob, error;
    };
    // One line per monitor in the Monitors section, and one per group under Advanced timing.
    struct MonitorRow {
        HWND name = nullptr, where = nullptr, video_label = nullptr, letter = nullptr;
    };
    struct GroupRow {
        std::wstring letter;
        int timer_number = 1;  // the timer it is on (settings_): `seconds` edits that timer
        HWND name = nullptr, monitors = nullptr, timer = nullptr, seconds = nullptr, unit = nullptr;
    };
    // Where the Monitors section's parts go (y at 96 DPI); see column().
    struct Column {
        int rows_top, together, advanced, hint, groups_top, bottom;
    };

    void create_window();
    // A child control with our font. Created in tab order, or placed by fix_tab_order().
    HWND add(const wchar_t* type, const wchar_t* text, DWORD style, int id = 0, DWORD ex_style = 0);
    void create_controls();
    void create_fonts();
    void layout();
    // Sizes a switch to what it shows (pill + text), so only that area is clickable.
    void fit_toggle(HWND toggle);
    void apply_theme();
    void fill_from_settings();
    void fill_video_list();
    void show_selected_loop();
    void on_command(int id, int code);
    bool commit_interval();
    bool commit_loop();
    // The seconds fields of the timers (Advanced timing): stores what was typed. A field left
    // empty means the timer uses the Duration.
    bool commit_timer_seconds();
    // The seconds a group row's field should show: its timer's own duration, or empty.
    [[nodiscard]] std::wstring timer_seconds_text(int timer) const;
    bool apply();
    void close_asking();
    void update_apply_button();
    // A text field holds something other than what the settings say (typed, not left yet).
    [[nodiscard]] bool fields_edited() const;
    void clear_loop();
    void preview();
    // "Play now": with several groups a menu asks where (all monitors or one group).
    void play_now();
    // "Play only this video" with 2+ monitors is a drop-down (off, all monitors, one group):
    // fills it for the selected video, and handles a pick.
    void fill_only_choice();
    void pick_only_choice();
    // The list's "Only this" / "Only on B" marks from settings_ again (an "only" choice or the
    // number of monitors changed), and the rotation controls that depend on them.
    void show_only_marks();
    // Greys out the interval and shuffle while one video plays alone (they do nothing then).
    void update_rotation_controls();
    void browse_folder();
    void toggle(int id);
    void changed(const std::wstring& status);
    void set_status(const std::wstring& text, bool error);
    void draw_toggle(const DRAWITEMSTRUCT& item);
    LRESULT draw_slider(const NMCUSTOMDRAW& draw);
    [[nodiscard]] bool toggle_on(int id) const;
    [[nodiscard]] int selected_row() const;
    [[nodiscard]] int scale(int value) const;
    [[nodiscard]] std::wstring text_of(HWND control) const;

    // ---- Monitors section (only with 2+ monitors)
    [[nodiscard]] bool has_monitors() const { return monitors_.size() > 1; }
    [[nodiscard]] bool panel_open() const { return advanced_open_ && group_rows_.size() > 1; }
    [[nodiscard]] Column column() const;
    // The client size the window needs now (96 DPI units).
    [[nodiscard]] SIZE wanted_size() const;
    // Makes the window that size (after monitors or groups changed), keeping its position.
    void resize_to_fit();
    void rebuild_monitor_rows();
    void destroy_group_rows();
    // Shows what settings_ says in the section: letters, groups, timers, the switch. Rebuilds
    // the group rows if the groups changed, then lays out again.
    void refresh_monitors();
    void theme_monitor_controls();
    // Tab order = z-order: puts the section's controls after the per-video ones.
    void fix_tab_order();
    void identify();
    void pick_letter(std::size_t monitor);
    void pick_timer(std::size_t group);
    [[nodiscard]] bool together_mixed() const;
    void draw_static(const DRAWITEMSTRUCT& item);
    void draw_layout(HDC dc, const RECT& area);
    void draw_expander(const DRAWITEMSTRUCT& item);

    HINSTANCE instance_;
    ChangeHandler on_change_;
    PreviewHandler on_preview_;
    PlayNowHandler on_play_now_;
    AudioHandler on_audio_;
    Action on_closed_;
    Settings settings_;  // shown in the window, with edits not applied yet
    Settings applied_;   // what WallFlow uses now
    std::vector<VideoRow> rows_;

    HWND hwnd_ = nullptr;
    IFileDialog* picker_ = nullptr;  // while the folder picker is open; owned by browse_folder()
    UINT dpi_ = 96;
    bool dark_ = false;
    Palette palette_{};
    bool status_error_ = false;
    ULONG_PTR gdiplus_ = 0;  // GDI+ session (anti-aliased switches), see the constructor
    HICON big_icon_ = nullptr;
    HICON small_icon_ = nullptr;
    UniqueGdi<HFONT> font_;
    UniqueGdi<HFONT> heading_font_;
    UniqueGdi<HBRUSH> background_brush_;
    UniqueGdi<HBRUSH> field_brush_;

    // Child controls (owned by the window: destroyed with it).
    HWND folder_heading_ = nullptr, folder_ = nullptr, browse_ = nullptr;
    HWND interval_label_ = nullptr, interval_ = nullptr, interval_hint_ = nullptr;
    HWND shuffle_ = nullptr, mute_ = nullptr, volume_label_ = nullptr, volume_ = nullptr;
    HWND volume_value_ = nullptr, autostart_ = nullptr, memory_saving_ = nullptr;
    HWND videos_heading_ = nullptr, list_ = nullptr;
    HWND loop_start_label_ = nullptr, loop_start_ = nullptr, loop_end_label_ = nullptr;
    HWND loop_end_ = nullptr, reset_loop_ = nullptr;
    HWND compatible_ = nullptr, preview_ = nullptr, only_ = nullptr, wait_loop_ = nullptr;
    HWND play_now_ = nullptr, only_label_ = nullptr, only_choice_ = nullptr;
    // The Video letter of each group item in only_choice_ (items 2, 3, ...).
    std::vector<std::wstring> only_letters_;
    HWND status_ = nullptr, apply_ = nullptr;
    HWND version_ = nullptr;
    HWND tooltip_ = nullptr;

    // Monitors section.
    std::vector<MonitorInfo> monitors_;  // display order
    std::vector<MonitorRow> monitor_rows_;
    std::vector<GroupRow> group_rows_;
    HWND monitors_heading_ = nullptr, identify_ = nullptr, layout_ = nullptr;
    HWND together_ = nullptr, advanced_ = nullptr, advanced_hint_ = nullptr;
    bool advanced_open_ = false;
    int width_ = 0;   // client size at 96 DPI (see wanted_size)
    int height_ = 0;
    std::unique_ptr<IdentifyOverlay> identify_overlay_;
};

}  // namespace wallflow::win
