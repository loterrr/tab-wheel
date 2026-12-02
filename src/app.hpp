#pragma once

#include "audio_engine.hpp"
#include "pinned_store.hpp"
#include "renderer.hpp"
#include "wheel_math.hpp"
#include "window_enum.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <string>
#include <vector>

namespace ww {

class App {
public:
    App() = default;
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    bool init(HINSTANCE instance, bool install_hook);
    int run_message_loop(bool start_in_preview);
    bool run_smoke_test();
    void shutdown();
    const std::string& last_error() const { return last_error_; }

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK low_level_kbd_proc(int code, WPARAM wparam, LPARAM lparam);

    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    void install_tray_icon();
    void remove_tray_icon();
    void show_tray_menu();
    void set_raw_mouse_capture(bool enable);
    void set_cursor_hidden(bool hide);

    void open_wheel(int step_delta, bool preview);
    void close_wheel(bool restore_cursor);
    void equip_and_close();
    void cancel_and_close();

    void refresh_items(HWND foreground_hwnd);
    void rebuild_pinned_view();
    const std::vector<WheelGroup>& active_groups() const;
    std::vector<WheelGroup>& active_groups_mut();
    int active_count() const;

    void step_selection(int delta);
    void cycle_sub_window(int delta);
    void switch_mode(WheelMode mode, bool play_sound);
    void toggle_pin_selected();
    void close_selected_window();
    void minimize_selected_window();
    void select_local_slot(int local_slot);
    void handle_mouse_move(int x_px, int y_px);
    void handle_raw_input(HRAWINPUT raw_handle);
    void handle_left_click(int x_px, int y_px);
    void handle_mouse_wheel(int wheel_delta);

    void update_and_draw(float dt_sec);
    void suppress_alt_menu_bar();

    bool is_autostart_enabled() const;
    void set_autostart_enabled(bool enable);

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    HHOOK kbd_hook_ = nullptr;
    HICON tray_icon_ = nullptr;
    bool tray_added_ = false;

    Renderer renderer_;
    AudioEngine audio_;

    std::wstring pinned_path_;
    std::vector<PinnedApp> pinned_apps_;
    std::vector<WheelGroup> apps_groups_;
    std::vector<WheelGroup> pinned_groups_;

    bool is_open_ = false;
    bool is_preview_ = false;
    bool relative_flick_enabled_ = false;
    bool raw_mouse_registered_ = false;
    bool cursor_hidden_ = false;
    bool swallowed_tab_down_ = false;
    bool audio_reinit_needed_ = false;
    WheelMode mode_ = WheelMode::Apps;
    int global_selected_ = -1;
    int page_index_ = 0;

    RECT monitor_rect_{};
    float dpi_ = 96.0f;
    POINT saved_cursor_pos_{};
    bool has_saved_cursor_ = false;
    bool mouse_moved_since_open_ = false;
    POINT open_center_px_{};

    RadialStick radial_stick_{};
    bool stick_active_ = false;
    float stick_angle_rad_ = 0.0f;

    float open_progress_ = 0.0f;
    std::array<float, kSectorCount> hover_weights_{};
    HubHitRects last_hits_{};
    LARGE_INTEGER qpc_freq_{};
    LARGE_INTEGER last_tick_{};
    std::string last_error_;
};

}  // namespace ww
