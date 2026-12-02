#include "app.hpp"

#include <dbt.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>

#ifndef DBT_DEVNODES_CHANGED
#define DBT_DEVNODES_CHANGED 0x0007
#endif

#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif

namespace ww {

namespace {

constexpr wchar_t kWindowClassName[] = L"AltTabWheelOverlayClass";
constexpr wchar_t kRunRegKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"AltTabWheel";

constexpr UINT kTrayUid = 1001;
constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_OPEN_OR_STEP = WM_APP + 2;
constexpr UINT WM_APP_SWITCH_MODE = WM_APP + 3;
constexpr UINT WM_APP_TOGGLE_PIN = WM_APP + 4;
constexpr UINT WM_APP_SELECT_SLOT = WM_APP + 5;
constexpr UINT WM_APP_EQUIP = WM_APP + 6;
constexpr UINT WM_APP_CANCEL = WM_APP + 7;
constexpr UINT WM_APP_CYCLE_SUB = WM_APP + 8;
constexpr UINT WM_APP_CLOSE_SELECTED = WM_APP + 9;
constexpr UINT WM_APP_MINIMIZE_SELECTED = WM_APP + 10;

constexpr UINT ID_TRAY_PREVIEW = 2001;
constexpr UINT ID_TRAY_SOUND = 2002;
constexpr UINT ID_TRAY_AUTOSTART = 2003;
constexpr UINT ID_TRAY_QUIT = 2004;
constexpr UINT ID_TRAY_RELATIVE_FLICK = 2005;

App* g_app = nullptr;

bool point_in_rect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

HICON create_procedural_tray_icon() {
    constexpr int kSize = 32;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = kSize;
    bmi.bmiHeader.biHeight = -kSize;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* color_bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hbm_color = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &color_bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (hbm_color == nullptr || color_bits == nullptr) {
        return nullptr;
    }

    auto* px = static_cast<uint8_t*>(color_bits);
    const float c = (kSize - 1) * 0.5f;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float dx = static_cast<float>(x) - c;
            const float dy = static_cast<float>(y) - c;
            const float r = std::sqrt(dx * dx + dy * dy);
            const size_t idx = static_cast<size_t>((y * kSize + x) * 4);

            uint8_t b = 0, g = 0, red = 0, a = 0;
            if (r <= 14.5f) {
                const float angle = std::atan2(dy, dx);
                const bool blue_wedge = (r >= 6.8f && r <= 14.0f && angle >= -1.2f && angle <= -0.15f);
                if (blue_wedge) {
                    b = 248;
                    g = 178;
                    red = 98;
                    a = 255;
                } else if (r >= 6.2f) {
                    b = 34;
                    g = 24;
                    red = 20;
                    a = 245;
                } else {
                    b = 22;
                    g = 16;
                    red = 13;
                    a = 255;
                }
            }
            px[idx + 0] = b;
            px[idx + 1] = g;
            px[idx + 2] = red;
            px[idx + 3] = a;
        }
    }

    HBITMAP hbm_mask = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmColor = hbm_color;
    ii.hbmMask = hbm_mask;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(hbm_color);
    if (hbm_mask != nullptr) {
        DeleteObject(hbm_mask);
    }
    return icon;
}

}  // namespace

App::~App() {
    shutdown();
}

bool App::init(HINSTANCE instance, bool install_hook) {
    instance_ = instance;
    g_app = this;
    QueryPerformanceFrequency(&qpc_freq_);
    QueryPerformanceCounter(&last_tick_);

    pinned_path_ = default_pinned_store_path();
    pinned_apps_ = load_pinned_apps(pinned_path_);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &App::wnd_proc;
    wc.hInstance = instance_;
    wc.lpszClassName = kWindowClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        last_error_ = "RegisterClassExW failed";
        return false;
    }

    const int init_w = std::max(640, GetSystemMetrics(SM_CXSCREEN));
    const int init_h = std::max(480, GetSystemMetrics(SM_CYSCREEN));
    monitor_rect_ = {0, 0, init_w, init_h};

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
        kWindowClassName,
        L"Alt Tab Wheel",
        WS_POPUP,
        0, 0, init_w, init_h,
        nullptr, nullptr, instance_, this
    );
    if (hwnd_ == nullptr) {
        last_error_ = "CreateWindowExW failed";
        return false;
    }

    dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
    if (dpi_ < 96.0f) {
        dpi_ = 96.0f;
    }

    if (!renderer_.init(hwnd_, init_w, init_h, dpi_)) {
        last_error_ = renderer_.last_error();
        return false;
    }
    audio_.init(hwnd_);

    if (install_hook) {
        install_tray_icon();
        kbd_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, &App::low_level_kbd_proc, instance_, 0);
        if (kbd_hook_ == nullptr) {
            last_error_ = "SetWindowsHookExW failed";
            return false;
        }
    }

    return true;
}

void App::set_raw_mouse_capture(bool enable) {
    if (enable == raw_mouse_registered_) {
        return;
    }
    if (enable && hwnd_ == nullptr) {
        return;
    }

    RAWINPUTDEVICE rid = {};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x02;
    rid.dwFlags = enable ? RIDEV_INPUTSINK : RIDEV_REMOVE;
    rid.hwndTarget = enable ? hwnd_ : nullptr;
    if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        raw_mouse_registered_ = enable;
    }
}

void App::set_cursor_hidden(bool hide) {
    if (hide == cursor_hidden_) {
        return;
    }
    ShowCursor(hide ? FALSE : TRUE);
    cursor_hidden_ = hide;
}

void App::shutdown() {
    set_cursor_hidden(false);
    set_raw_mouse_capture(false);
    if (kbd_hook_ != nullptr) {
        UnhookWindowsHookEx(kbd_hook_);
        kbd_hook_ = nullptr;
    }
    remove_tray_icon();
    if (tray_icon_ != nullptr) {
        DestroyIcon(tray_icon_);
        tray_icon_ = nullptr;
    }
    audio_.shutdown();
    renderer_.shutdown();
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    g_app = nullptr;
}

int App::run_message_loop(bool start_in_preview) {
    if (start_in_preview) {
        open_wheel(0, true);
    }

    MSG msg = {};
    for (;;) {
        if (!is_open_) {
            const BOOL res = GetMessageW(&msg, nullptr, 0, 0);
            if (res <= 0) {
                return static_cast<int>(msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }

        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                return static_cast<int>(msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (!is_open_) {
            continue;
        }

        // Safety net if low-level Alt-up hook event was dropped during window transitions.
        if (!is_preview_ && (GetAsyncKeyState(VK_MENU) & 0x8000) == 0) {
            equip_and_close();
            continue;
        }

        LARGE_INTEGER now = {};
        QueryPerformanceCounter(&now);
        const float dt_sec = qpc_freq_.QuadPart > 0
            ? static_cast<float>(now.QuadPart - last_tick_.QuadPart) / static_cast<float>(qpc_freq_.QuadPart)
            : (1.0f / 120.0f);
        last_tick_ = now;

        update_and_draw(dt_sec);
    }
}

bool App::run_smoke_test() {
    refresh_items(GetForegroundWindow());
    RenderFrameState frame;
    frame.mode = WheelMode::Apps;
    frame.groups = &apps_groups_;
    frame.total_groups = static_cast<int>(apps_groups_.size());
    frame.total_pages = total_pages(frame.total_groups);
    frame.page_index = 0;
    frame.local_selected = frame.total_groups > 0 ? 0 : -1;
    frame.open_progress = 1.0f;
    if (frame.local_selected >= 0) {
        frame.hover_weights[static_cast<size_t>(frame.local_selected)] = 1.0f;
    }
    renderer_.render(frame);
    renderer_.capture_monitor_backdrop(monitor_rect_);
    renderer_.render(frame);
    return true;
}

LRESULT CALLBACK App::wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    App* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<App*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self != nullptr) {
        return self->handle_message(hwnd, msg, wparam, lparam);
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK App::low_level_kbd_proc(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && g_app != nullptr && g_app->hwnd_ != nullptr) {
        const auto* kbd = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lparam);
        if ((kbd->flags & LLKHF_INJECTED) == 0) {
            const bool is_down = (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN);
            const bool is_up = (wparam == WM_KEYUP || wparam == WM_SYSKEYUP);
            const bool ctrl_down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool win_down = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                                  ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

            if (is_up && kbd->vkCode == VK_TAB && g_app->swallowed_tab_down_) {
                g_app->swallowed_tab_down_ = false;
                return 1;
            }

            if (!g_app->is_open_) {
                if (is_down && kbd->vkCode == VK_TAB && (kbd->flags & LLKHF_ALTDOWN) && !ctrl_down && !win_down) {
                    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
                    if (SUCCEEDED(SHQueryUserNotificationState(&quns)) && quns == QUNS_RUNNING_D3D_FULL_SCREEN) {
                        return CallNextHookEx(nullptr, code, wparam, lparam);
                    }
                    g_app->swallowed_tab_down_ = true;
                    const int step = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0 ? -1 : 1;
                    PostMessageW(g_app->hwnd_, WM_APP_OPEN_OR_STEP, static_cast<WPARAM>(step), 0);
                    return 1;
                }
            } else {
                if (is_down) {
                    switch (kbd->vkCode) {
                        case VK_TAB: {
                            g_app->swallowed_tab_down_ = true;
                            const int step = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0 ? -1 : 1;
                            PostMessageW(g_app->hwnd_, WM_APP_OPEN_OR_STEP, static_cast<WPARAM>(step), 0);
                            return 1;
                        }
                        case 'Q':
                            PostMessageW(g_app->hwnd_, WM_APP_SWITCH_MODE, 0, 0);
                            return 1;
                        case 'E':
                            PostMessageW(g_app->hwnd_, WM_APP_SWITCH_MODE, 1, 0);
                            return 1;
                        case 'A':
                        case VK_LEFT:
                            PostMessageW(g_app->hwnd_, WM_APP_CYCLE_SUB, static_cast<WPARAM>(-1), 0);
                            return 1;
                        case 'D':
                        case VK_RIGHT:
                            PostMessageW(g_app->hwnd_, WM_APP_CYCLE_SUB, 1, 0);
                            return 1;
                        case 'P':
                            PostMessageW(g_app->hwnd_, WM_APP_TOGGLE_PIN, 0, 0);
                            return 1;
                        case 'X':
                            PostMessageW(g_app->hwnd_, WM_APP_CLOSE_SELECTED, 0, 0);
                            return 1;
                        case 'M':
                            PostMessageW(g_app->hwnd_, WM_APP_MINIMIZE_SELECTED, 0, 0);
                            return 1;
                        case VK_ESCAPE:
                            PostMessageW(g_app->hwnd_, WM_APP_CANCEL, 0, 0);
                            return 1;
                        case VK_RETURN:
                            PostMessageW(g_app->hwnd_, WM_APP_EQUIP, 0, 0);
                            return 1;
                        default:
                            if (kbd->vkCode >= '1' && kbd->vkCode <= '8') {
                                PostMessageW(g_app->hwnd_, WM_APP_SELECT_SLOT, kbd->vkCode - '1', 0);
                                return 1;
                            }
                            break;
                    }
                } else if (is_up && !g_app->is_preview_) {
                    if (kbd->vkCode == VK_LMENU || kbd->vkCode == VK_RMENU || kbd->vkCode == VK_MENU) {
                        PostMessageW(g_app->hwnd_, WM_APP_EQUIP, 0, 0);
                    }
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

LRESULT App::handle_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_APP_OPEN_OR_STEP: {
            const int step = static_cast<int>(static_cast<intptr_t>(wparam));
            if (!is_open_) {
                open_wheel(step, false);
            } else {
                step_selection(step);
            }
            return 0;
        }
        case WM_APP_SWITCH_MODE:
            if (is_open_) {
                switch_mode(wparam == 0 ? WheelMode::Apps : WheelMode::Pinned, true);
            }
            return 0;
        case WM_APP_CYCLE_SUB:
            if (is_open_) {
                cycle_sub_window(static_cast<int>(static_cast<intptr_t>(wparam)));
            }
            return 0;
        case WM_APP_TOGGLE_PIN:
            if (is_open_) {
                toggle_pin_selected();
            }
            return 0;
        case WM_APP_CLOSE_SELECTED:
            if (is_open_) {
                close_selected_window();
            }
            return 0;
        case WM_APP_MINIMIZE_SELECTED:
            if (is_open_) {
                minimize_selected_window();
            }
            return 0;
        case WM_APP_SELECT_SLOT:
            if (is_open_) {
                select_local_slot(static_cast<int>(wparam));
            }
            return 0;
        case WM_APP_EQUIP:
            if (is_open_) {
                equip_and_close();
            }
            return 0;
        case WM_APP_CANCEL:
            if (is_open_) {
                cancel_and_close();
            }
            return 0;
        case WM_INPUT:
            if (is_open_ && !is_preview_ && relative_flick_enabled_) {
                handle_raw_input(reinterpret_cast<HRAWINPUT>(lparam));
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        case WM_MOUSEMOVE:
            if (is_open_ && (is_preview_ || !relative_flick_enabled_)) {
                const int x = static_cast<int>(static_cast<short>(LOWORD(lparam)));
                const int y = static_cast<int>(static_cast<short>(HIWORD(lparam)));
                handle_mouse_move(x, y);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (is_open_) {
                const int x = static_cast<int>(static_cast<short>(LOWORD(lparam)));
                const int y = static_cast<int>(static_cast<short>(HIWORD(lparam)));
                handle_left_click(x, y);
            }
            return 0;
        case WM_MBUTTONDOWN:
            if (is_open_) {
                close_selected_window();
            }
            return 0;
        case WM_RBUTTONDOWN:
            if (is_open_) {
                cancel_and_close();
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (is_open_) {
                handle_mouse_wheel(GET_WHEEL_DELTA_WPARAM(wparam));
            }
            return 0;
        case WM_ACTIVATE:
            if (is_open_ && LOWORD(wparam) == WA_INACTIVE) {
                cancel_and_close();
            }
            return 0;
        case WM_DEVICECHANGE:
            if (wparam == DBT_DEVNODES_CHANGED) {
                audio_reinit_needed_ = true;
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        case WM_APP_TRAY:
            if (lparam == WM_RBUTTONUP || lparam == WM_CONTEXTMENU) {
                show_tray_menu();
            } else if (lparam == WM_LBUTTONDBLCLK) {
                open_wheel(0, true);
            }
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wparam)) {
                case ID_TRAY_PREVIEW:
                    open_wheel(0, true);
                    break;
                case ID_TRAY_RELATIVE_FLICK:
                    relative_flick_enabled_ = !relative_flick_enabled_;
                    break;
                case ID_TRAY_SOUND:
                    audio_.set_enabled(!audio_.is_enabled());
                    break;
                case ID_TRAY_AUTOSTART:
                    set_autostart_enabled(!is_autostart_enabled());
                    break;
                case ID_TRAY_QUIT:
                    PostQuitMessage(0);
                    break;
                default:
                    break;
            }
            return 0;
        case WM_CLOSE:
            if (is_open_) {
                cancel_and_close();
                return 0;
            }
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

void App::install_tray_icon() {
    if (tray_added_ || hwnd_ == nullptr) {
        return;
    }
    tray_icon_ = create_procedural_tray_icon();
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayUid;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = tray_icon_ != nullptr ? tray_icon_ : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid.szTip, L"Alt Tab Wheel");
    tray_added_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
}

void App::remove_tray_icon() {
    if (!tray_added_ || hwnd_ == nullptr) {
        return;
    }
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayUid;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    tray_added_ = false;
}

void App::show_tray_menu() {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    AppendMenuW(menu, MF_STRING, ID_TRAY_PREVIEW, L"Open Wheel Preview");
    AppendMenuW(menu, MF_STRING | (relative_flick_enabled_ ? MF_CHECKED : 0), ID_TRAY_RELATIVE_FLICK, L"Relative Mouse Flick");
    AppendMenuW(menu, MF_STRING | (audio_.is_enabled() ? MF_CHECKED : 0), ID_TRAY_SOUND, L"Sound Effects");
    AppendMenuW(menu, MF_STRING | (is_autostart_enabled() ? MF_CHECKED : 0), ID_TRAY_AUTOSTART, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_QUIT, L"Quit");

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void App::suppress_alt_menu_bar() {
    // Inject a harmless non-character key event so releasing Alt never activates the prior window's menu bar.
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = VK_NONAME;
    input.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &input, sizeof(input));
}

void App::open_wheel(int step_delta, bool preview) {
    HWND prev_fg = GetForegroundWindow();
    has_saved_cursor_ = GetCursorPos(&saved_cursor_pos_) != FALSE;

    const HMONITOR mon = has_saved_cursor_
        ? MonitorFromPoint(saved_cursor_pos_, MONITOR_DEFAULTTONEAREST)
        : MonitorFromWindow(prev_fg, MONITOR_DEFAULTTONEAREST);

    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        monitor_rect_ = mi.rcMonitor;
    } else {
        monitor_rect_ = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }

    const int w = std::max(1, static_cast<int>(monitor_rect_.right - monitor_rect_.left));
    const int h = std::max(1, static_cast<int>(monitor_rect_.bottom - monitor_rect_.top));

    SetWindowPos(
        hwnd_, HWND_TOPMOST,
        monitor_rect_.left, monitor_rect_.top, w, h,
        SWP_NOACTIVATE | SWP_HIDEWINDOW
    );

    dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
    if (dpi_ < 96.0f) {
        dpi_ = 96.0f;
    }
    if (audio_reinit_needed_) {
        const bool was_enabled = audio_.is_enabled();
        audio_.init(hwnd_);
        audio_.set_enabled(was_enabled);
        audio_reinit_needed_ = false;
    }
    if (renderer_.is_device_lost()) {
        renderer_.recover_device();
    }
    renderer_.resize(w, h, dpi_);

    // Capture desktop before displaying the overlay window.
    renderer_.capture_monitor_backdrop(monitor_rect_);

    refresh_items(prev_fg);
    mode_ = WheelMode::Apps;

    const int count = active_count();
    if (count <= 0) {
        global_selected_ = -1;
    } else if (preview) {
        global_selected_ = 0;
    } else if (count >= 2) {
        if (step_delta < 0) {
            global_selected_ = count - 1;
        } else {
            global_selected_ = apps_groups_[0].contains_active_window ? 1 : 0;
        }
    } else {
        global_selected_ = 0;
        if (apps_groups_[0].windows.size() >= 2) {
            apps_groups_[0].active_sub_index = 1;
        }
    }
    page_index_ = global_selected_ >= 0 ? (global_selected_ / kSectorCount) : 0;

    open_progress_ = 0.0f;
    hover_weights_.fill(0.0f);
    if (global_selected_ >= 0) {
        hover_weights_[static_cast<size_t>(global_selected_ % kSectorCount)] = 1.0f;
    }

    is_preview_ = preview;
    is_open_ = true;
    mouse_moved_since_open_ = false;
    open_center_px_ = {w / 2, h / 2};
    radial_stick_ = {0.0f, 0.0f};
    stick_active_ = false;
    stick_angle_rad_ = 0.0f;

    suppress_alt_menu_bar();

    if (!relative_flick_enabled_ && !preview) {
        SetCursorPos(monitor_rect_.left + open_center_px_.x, monitor_rect_.top + open_center_px_.y);
    }
    const bool use_raw = relative_flick_enabled_ && !preview;
    set_raw_mouse_capture(use_raw);
    set_cursor_hidden(use_raw);
    ShowWindow(hwnd_, SW_SHOW);
    AllowSetForegroundWindow(ASFW_ANY);
    SetForegroundWindow(hwnd_);
    BringWindowToTop(hwnd_);

    QueryPerformanceCounter(&last_tick_);
    audio_.play(SoundKind::Open);
    update_and_draw(1.0f / 120.0f);
}

void App::close_wheel(bool restore_cursor) {
    set_cursor_hidden(false);
    set_raw_mouse_capture(false);
    swallowed_tab_down_ = false;
    is_open_ = false;
    is_preview_ = false;
    stick_active_ = false;
    ShowWindow(hwnd_, SW_HIDE);
    renderer_.clear_backdrop();
    if (restore_cursor && has_saved_cursor_ && !relative_flick_enabled_) {
        SetCursorPos(saved_cursor_pos_.x, saved_cursor_pos_.y);
    }
    has_saved_cursor_ = false;
}

void App::equip_and_close() {
    WheelGroup chosen_grp;
    bool has_chosen = false;
    const auto& list = active_groups();
    if (global_selected_ >= 0 && global_selected_ < static_cast<int>(list.size())) {
        chosen_grp = list[static_cast<size_t>(global_selected_)];
        has_chosen = true;
    }

    const bool restore_cursor = !is_preview_;
    close_wheel(restore_cursor);

    if (!has_chosen) {
        audio_.play(SoundKind::Cancel);
        return;
    }

    audio_.play(SoundKind::Equip);
    if (!chosen_grp.windows.empty()) {
        const int idx = std::clamp(
            chosen_grp.active_sub_index, 0, static_cast<int>(chosen_grp.windows.size()) - 1);
        const WheelItem& target_win = chosen_grp.windows[static_cast<size_t>(idx)];
        if (target_win.hwnd != nullptr && IsWindow(target_win.hwnd)) {
            activate_window(target_win.hwnd);
            return;
        }
    }
    if (!chosen_grp.aumid.empty() && launch_aumid(chosen_grp.aumid)) {
        return;
    }
    if (!chosen_grp.exe_path.empty()) {
        launch_exe(chosen_grp.exe_path);
    }
}

void App::cancel_and_close() {
    close_wheel(true);
    audio_.play(SoundKind::Cancel);
}

void App::refresh_items(HWND foreground_hwnd) {
    const auto flat = enumerate_alt_tab_windows(hwnd_, foreground_hwnd);
    apps_groups_ = group_windows_by_app(flat);
    rebuild_pinned_view();
}

void App::rebuild_pinned_view() {
    pinned_groups_.clear();
    pinned_groups_.reserve(pinned_apps_.size());
    for (const auto& p : pinned_apps_) {
        WheelGroup grp;
        grp.app_name = p.name;
        grp.exe_path = p.exe_path;
        grp.aumid = p.aumid;
        grp.icon_key = !p.aumid.empty() ? (L"aumid:" + p.aumid) : p.exe_path;
        grp.group_key = !p.aumid.empty() ? (L"aumid:" + p.aumid) : p.exe_path;

        for (const auto& running : apps_groups_) {
            const bool aumid_match = !p.aumid.empty() && !running.aumid.empty() &&
                                     _wcsicmp(running.aumid.c_str(), p.aumid.c_str()) == 0;
            const bool exe_match = !p.exe_path.empty() && !running.exe_path.empty() &&
                                   _wcsicmp(running.exe_path.c_str(), p.exe_path.c_str()) == 0;
            if (aumid_match || exe_match) {
                if (grp.aumid.empty()) {
                    grp.aumid = running.aumid;
                }
                if (grp.exe_path.empty()) {
                    grp.exe_path = running.exe_path;
                }
                if (!running.icon_key.empty()) {
                    grp.icon_key = running.icon_key;
                }
                grp.windows = running.windows;
                grp.contains_active_window = running.contains_active_window;
                if (grp.app_name.empty()) {
                    grp.app_name = running.app_name;
                }
                break;
            }
        }
        pinned_groups_.push_back(std::move(grp));
    }
}

const std::vector<WheelGroup>& App::active_groups() const {
    return mode_ == WheelMode::Apps ? apps_groups_ : pinned_groups_;
}

std::vector<WheelGroup>& App::active_groups_mut() {
    return mode_ == WheelMode::Apps ? apps_groups_ : pinned_groups_;
}

int App::active_count() const {
    return static_cast<int>(active_groups().size());
}

void App::step_selection(int delta) {
    const int count = active_count();
    const int next = step_global_selection(global_selected_, delta, count);
    if (next != global_selected_) {
        global_selected_ = next;
        page_index_ = global_selected_ >= 0 ? (global_selected_ / kSectorCount) : 0;
        audio_.play(SoundKind::Tick);
    }
}

void App::cycle_sub_window(int delta) {
    auto& list = active_groups_mut();
    if (global_selected_ < 0 || global_selected_ >= static_cast<int>(list.size())) {
        return;
    }
    WheelGroup& grp = list[static_cast<size_t>(global_selected_)];
    const int sub_count = static_cast<int>(grp.windows.size());
    if (sub_count <= 1) {
        return;
    }
    grp.active_sub_index = step_sub_index(grp.active_sub_index, delta, sub_count);
    audio_.play(SoundKind::Tick);
}

void App::switch_mode(WheelMode mode, bool play_sound) {
    if (mode_ == mode) {
        return;
    }
    mode_ = mode;
    const int count = active_count();
    global_selected_ = count > 0 ? 0 : -1;
    page_index_ = 0;
    radial_stick_ = {0.0f, 0.0f};
    stick_active_ = false;
    hover_weights_.fill(0.0f);
    if (global_selected_ == 0) {
        hover_weights_[0] = 1.0f;
    }
    if (play_sound) {
        audio_.play(SoundKind::ModeSwitch);
    }
}

void App::toggle_pin_selected() {
    const auto& list = active_groups();
    if (global_selected_ < 0 || global_selected_ >= static_cast<int>(list.size())) {
        return;
    }
    const WheelGroup& cur = list[static_cast<size_t>(global_selected_)];
    if (cur.exe_path.empty() && cur.aumid.empty()) {
        return;
    }

    toggle_pin(pinned_apps_, {cur.app_name, cur.exe_path, cur.aumid});
    save_pinned_apps(pinned_path_, pinned_apps_);
    rebuild_pinned_view();

    if (mode_ == WheelMode::Pinned) {
        const int count = active_count();
        if (count <= 0) {
            global_selected_ = -1;
            page_index_ = 0;
        } else if (global_selected_ >= count) {
            global_selected_ = count - 1;
            page_index_ = global_selected_ / kSectorCount;
        }
    }
    audio_.play(SoundKind::ModeSwitch);
}

void App::close_selected_window() {
    auto& list = active_groups_mut();
    if (global_selected_ < 0 || global_selected_ >= static_cast<int>(list.size())) {
        return;
    }
    WheelGroup& grp = list[static_cast<size_t>(global_selected_)];
    if (grp.windows.empty()) {
        return;
    }

    const int sub_idx = std::clamp(grp.active_sub_index, 0, static_cast<int>(grp.windows.size()) - 1);
    const HWND target_hwnd = grp.windows[static_cast<size_t>(sub_idx)].hwnd;
    close_window_async(target_hwnd);

    for (auto git = apps_groups_.begin(); git != apps_groups_.end();) {
        for (auto wit = git->windows.begin(); wit != git->windows.end();) {
            if (wit->hwnd == target_hwnd) {
                wit = git->windows.erase(wit);
            } else {
                ++wit;
            }
        }
        if (git->windows.empty()) {
            git = apps_groups_.erase(git);
        } else {
            git->active_sub_index = std::clamp(
                git->active_sub_index, 0, static_cast<int>(git->windows.size()) - 1);
            ++git;
        }
    }
    rebuild_pinned_view();

    const int count = active_count();
    if (count <= 0) {
        global_selected_ = -1;
        page_index_ = 0;
    } else if (global_selected_ >= count) {
        global_selected_ = count - 1;
        page_index_ = global_selected_ / kSectorCount;
    }
    audio_.play(SoundKind::Cancel);
}

void App::minimize_selected_window() {
    const auto& list = active_groups();
    if (global_selected_ < 0 || global_selected_ >= static_cast<int>(list.size())) {
        return;
    }
    const WheelGroup& grp = list[static_cast<size_t>(global_selected_)];
    if (grp.windows.empty()) {
        return;
    }
    const int sub_idx = std::clamp(grp.active_sub_index, 0, static_cast<int>(grp.windows.size()) - 1);
    minimize_window_async(grp.windows[static_cast<size_t>(sub_idx)].hwnd);
    audio_.play(SoundKind::ModeSwitch);
}

void App::select_local_slot(int local_slot) {
    const int count = active_count();
    const auto slice = page_slice(count, page_index_);
    if (local_slot < 0 || local_slot >= slice.count) {
        return;
    }
    const int next_global = slice.start + local_slot;
    if (next_global != global_selected_) {
        global_selected_ = next_global;
        audio_.play(SoundKind::Tick);
    }
}

void App::handle_mouse_move(int x_px, int y_px) {
    if (!mouse_moved_since_open_) {
        if (std::abs(x_px - open_center_px_.x) < 3 && std::abs(y_px - open_center_px_.y) < 3) {
            return;
        }
        mouse_moved_since_open_ = true;
    }

    const float scale = dpi_ / 96.0f;
    const float dx_dip = static_cast<float>(x_px - open_center_px_.x) / scale;
    const float dy_dip = static_cast<float>(y_px - open_center_px_.y) / scale;

    const int count = active_count();
    const auto slice = page_slice(count, page_index_);
    const int cur_local = (global_selected_ >= slice.start && global_selected_ < slice.start + slice.count)
        ? (global_selected_ - slice.start)
        : -1;

    const int next_local = resolve_hover_selection_hysteresis(dx_dip, dy_dip, kDeadzoneDip, slice.count, cur_local);
    if (next_local >= 0 && next_local != cur_local) {
        global_selected_ = slice.start + next_local;
        audio_.play(SoundKind::Tick);
    }
}

void App::handle_raw_input(HRAWINPUT raw_handle) {
    UINT size = 0;
    if (GetRawInputData(raw_handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0) {
        return;
    }
    std::vector<uint8_t> buf(size);
    if (GetRawInputData(raw_handle, RID_INPUT, buf.data(), &size, sizeof(RAWINPUTHEADER)) != size) {
        return;
    }

    const auto* raw = reinterpret_cast<const RAWINPUT*>(buf.data());
    if (raw->header.dwType != RIM_TYPEMOUSE) {
        return;
    }
    const RAWMOUSE& mouse = raw->data.mouse;
    if ((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) != 0) {
        return;
    }
    if (mouse.lLastX == 0 && mouse.lLastY == 0) {
        return;
    }

    const float scale = dpi_ / 96.0f;
    const float dx_dip = static_cast<float>(mouse.lLastX) / scale;
    const float dy_dip = static_cast<float>(mouse.lLastY) / scale;
    radial_stick_ = update_radial_stick(radial_stick_, dx_dip, dy_dip, kRadialStickMaxDip);

    const float len_sq = radial_stick_.x * radial_stick_.x + radial_stick_.y * radial_stick_.y;
    stick_active_ = (len_sq >= kDeadzoneDip * kDeadzoneDip);
    if (stick_active_) {
        stick_angle_rad_ = std::atan2(radial_stick_.y, radial_stick_.x);
    }

    const int count = active_count();
    const auto slice = page_slice(count, page_index_);
    const int cur_local = (global_selected_ >= slice.start && global_selected_ < slice.start + slice.count)
        ? (global_selected_ - slice.start)
        : -1;

    const int next_local = resolve_hover_selection_hysteresis(
        radial_stick_.x, radial_stick_.y, kDeadzoneDip, slice.count, cur_local);
    if (next_local >= 0 && next_local != cur_local) {
        global_selected_ = slice.start + next_local;
        audio_.play(SoundKind::Tick);
    }
}

void App::handle_left_click(int x_px, int y_px) {
    const float scale = dpi_ / 96.0f;
    const float x_dip = static_cast<float>(x_px) / scale;
    const float y_dip = static_cast<float>(y_px) / scale;

    if (point_in_rect(last_hits_.apps_pill, x_dip, y_dip) ||
        point_in_rect(last_hits_.prev_arrow, x_dip, y_dip)) {
        switch_mode(WheelMode::Apps, true);
        return;
    }
    if (point_in_rect(last_hits_.pinned_pill, x_dip, y_dip) ||
        point_in_rect(last_hits_.next_arrow, x_dip, y_dip)) {
        switch_mode(WheelMode::Pinned, true);
        return;
    }

    const float dx_dip = static_cast<float>(x_px - open_center_px_.x) / scale;
    const float dy_dip = static_cast<float>(y_px - open_center_px_.y) / scale;
    const float dist = std::sqrt(dx_dip * dx_dip + dy_dip * dy_dip);
    if (dist > kInnerRadiusDip && dist <= kOuterRadiusDip + 36.0f) {
        const int count = active_count();
        const auto slice = page_slice(count, page_index_);
        const int raw = vector_to_sector(dx_dip, dy_dip, kDeadzoneDip);
        if (raw >= 0 && raw < slice.count) {
            global_selected_ = slice.start + raw;
            equip_and_close();
        }
    } else if (dist > kOuterRadiusDip + 36.0f) {
        cancel_and_close();
    }
}

void App::handle_mouse_wheel(int wheel_delta) {
    const auto& list = active_groups();
    if (global_selected_ >= 0 && global_selected_ < static_cast<int>(list.size()) &&
        list[static_cast<size_t>(global_selected_)].windows.size() > 1) {
        cycle_sub_window(wheel_delta < 0 ? 1 : -1);
        return;
    }

    const int count = active_count();
    const int pages = total_pages(count);
    if (pages > 1) {
        const int dir = wheel_delta < 0 ? 1 : -1;
        page_index_ = ((page_index_ + dir) % pages + pages) % pages;
        const auto slice = page_slice(count, page_index_);
        global_selected_ = slice.count > 0 ? slice.start : -1;
        audio_.play(SoundKind::Tick);
    } else {
        step_selection(wheel_delta < 0 ? 1 : -1);
    }
}

void App::update_and_draw(float dt_sec) {
    open_progress_ = exp_smooth(open_progress_, 1.0f, 22.0f, dt_sec);
    if (open_progress_ > 0.995f) {
        open_progress_ = 1.0f;
    }

    const int count = active_count();
    const auto slice = page_slice(count, page_index_);
    const int cur_local = (global_selected_ >= slice.start && global_selected_ < slice.start + slice.count)
        ? (global_selected_ - slice.start)
        : -1;

    for (int i = 0; i < kSectorCount; ++i) {
        const float target = (i == cur_local) ? 1.0f : 0.0f;
        hover_weights_[static_cast<size_t>(i)] =
            exp_smooth(hover_weights_[static_cast<size_t>(i)], target, 24.0f, dt_sec);
    }

    bool sel_pinned = false;
    const auto& list = active_groups();
    if (global_selected_ >= 0 && global_selected_ < static_cast<int>(list.size())) {
        const auto& sel = list[static_cast<size_t>(global_selected_)];
        sel_pinned = is_pinned(pinned_apps_, sel.exe_path, sel.aumid);
    }

    RenderFrameState state;
    state.mode = mode_;
    state.groups = &list;
    state.page_index = page_index_;
    state.total_pages = total_pages(count);
    state.local_selected = cur_local;
    state.total_groups = count;
    state.selected_is_pinned = sel_pinned;
    state.is_preview = is_preview_;
    state.stick_active = stick_active_;
    state.stick_angle_rad = stick_angle_rad_;
    state.open_progress = open_progress_;
    state.hover_weights = hover_weights_;

    last_hits_ = renderer_.render(state);
    renderer_.present();
    if (renderer_.is_device_lost() && renderer_.recover_device()) {
        renderer_.capture_monitor_backdrop(monitor_rect_);
    }
}

bool App::is_autostart_enabled() const {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    const LSTATUS status = RegQueryValueExW(key, kRunValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > 0;
}

void App::set_autostart_enabled(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        return;
    }

    if (enable) {
        wchar_t exe_path[MAX_PATH] = {};
        const DWORD len = GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            const std::wstring quoted = std::wstring(L"\"") + exe_path + L"\"";
            RegSetValueExW(
                key,
                kRunValueName,
                0,
                REG_SZ,
                reinterpret_cast<const BYTE*>(quoted.c_str()),
                static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t))
            );
        }
    } else {
        RegDeleteValueW(key, kRunValueName);
    }
    RegDeleteValueW(key, L"WeaponWheel");

    RegCloseKey(key);
}

}  // namespace ww
