#include "install_ops.hpp"
#include "resource.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string>

namespace {

constexpr wchar_t kInstallerClassName[] = L"AltTabWheelSetupWindow";

struct SetupState {
    HINSTANCE instance = nullptr;
    HFONT title_font = nullptr;
    HFONT body_font = nullptr;
    HFONT bold_font = nullptr;
    HWND chk_startmenu = nullptr;
    HWND chk_desktop = nullptr;
    HWND chk_launch = nullptr;
    HWND btn_install = nullptr;
    HWND btn_cancel = nullptr;
    int dpi = 96;
};

int scale_dip(int dip, int dpi) {
    return MulDiv(dip, dpi, 96);
}

bool has_arg(int argc, wchar_t** argv, const wchar_t* flag) {
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], flag) == 0) {
            return true;
        }
    }
    return false;
}

void write_stdout(const std::string& text) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out != nullptr && out != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(out, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    }
}

int run_installer_smoke_test(HINSTANCE instance) {
    wchar_t temp_root[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, temp_root) == 0) {
        write_stdout("INSTALLER_SMOKE_TEST_FAIL: GetTempPathW failed\n");
        return 1;
    }

    const std::filesystem::path temp_dir =
        std::filesystem::path(temp_root) / (L"alt_tab_wheel_setup_smoke_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(temp_dir, ec);
    std::filesystem::create_directories(temp_dir, ec);

    const std::wstring extracted_exe = (temp_dir / L"alt-tab-wheel.exe").wstring();
    if (!ww::installer::extract_embedded_app(instance, extracted_exe)) {
        std::filesystem::remove_all(temp_dir, ec);
        write_stdout("INSTALLER_SMOKE_TEST_FAIL: extract_embedded_app failed\n");
        return 2;
    }

    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        std::filesystem::remove_all(temp_dir, ec);
        write_stdout("INSTALLER_SMOKE_TEST_FAIL: CreatePipe failed\n");
        return 3;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;

    std::wstring cmd = L"\"" + extracted_exe + L"\" --smoke-test";
    PROCESS_INFORMATION pi = {};
    const BOOL started = CreateProcessW(
        extracted_exe.c_str(),
        cmd.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        temp_dir.c_str(),
        &si,
        &pi
    );
    CloseHandle(write_pipe);

    if (!started) {
        CloseHandle(read_pipe);
        std::filesystem::remove_all(temp_dir, ec);
        write_stdout("INSTALLER_SMOKE_TEST_FAIL: CreateProcessW failed\n");
        return 4;
    }

    std::string child_output;
    char buf[256] = {};
    DWORD bytes_read = 0;
    while (ReadFile(read_pipe, buf, sizeof(buf) - 1, &bytes_read, nullptr) && bytes_read > 0) {
        child_output.append(buf, bytes_read);
    }
    CloseHandle(read_pipe);

    WaitForSingleObject(pi.hProcess, 10000);
    DWORD child_exit = 1;
    GetExitCodeProcess(pi.hProcess, &child_exit);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    std::filesystem::remove_all(temp_dir, ec);

    if (child_exit != 0 || child_output.find("SMOKE_TEST_OK") == std::string::npos) {
        write_stdout("INSTALLER_SMOKE_TEST_FAIL: extracted binary smoke test failed\n");
        return 5;
    }

    write_stdout("INSTALLER_SMOKE_TEST_OK\n");
    return 0;
}

int run_uninstall_flow() {
    const int confirm = MessageBoxW(
        nullptr,
        L"Remove Alt Tab Wheel from this PC?",
        L"Uninstall Alt Tab Wheel",
        MB_YESNO | MB_ICONQUESTION
    );
    if (confirm != IDYES) {
        return 0;
    }

    ww::installer::stop_running_app();
    ww::installer::set_startup_entry(false, L"");

    std::wstring install_dir_str = ww::installer::read_registered_install_dir();
    if (install_dir_str.empty()) {
        install_dir_str = ww::installer::default_install_dir();
    }
    ww::installer::unregister_uninstaller();

    std::error_code ec;
    const std::wstring sm = ww::installer::start_menu_shortcut_path();
    if (!sm.empty()) {
        std::filesystem::remove(std::filesystem::path(sm), ec);
    }
    const std::wstring dk = ww::installer::desktop_shortcut_path();
    if (!dk.empty()) {
        std::filesystem::remove(std::filesystem::path(dk), ec);
    }

    if (ww::installer::is_safe_uninstall_dir(install_dir_str)) {
        const std::filesystem::path install_dir(install_dir_str);
        std::filesystem::remove(install_dir / L"alt-tab-wheel.exe", ec);
        std::filesystem::remove(install_dir / L"alt-tab-wheel.exe.tmp", ec);

        std::wstring cmd = L"cmd.exe /c ping 127.0.0.1 -n 2 > nul & del /f /q \"" +
                           (install_dir / L"Uninstall.exe").wstring() +
                           L"\" & rmdir \"" + install_dir.wstring() + L"\"";
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = {};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }

    MessageBoxW(nullptr, L"Alt Tab Wheel has been uninstalled.", L"Uninstall Alt Tab Wheel", MB_OK | MB_ICONINFORMATION);
    return 0;
}

void perform_install(HWND hwnd, SetupState* state) {
    EnableWindow(state->btn_install, FALSE);
    EnableWindow(state->btn_cancel, FALSE);

    const std::wstring install_dir = ww::installer::default_install_dir();
    const std::wstring installed_exe = install_dir + L"\\alt-tab-wheel.exe";
    const std::wstring uninstaller_exe = install_dir + L"\\Uninstall.exe";

    ww::installer::stop_running_app();

    uint32_t payload_bytes = 0;
    if (!ww::installer::extract_embedded_app(state->instance, installed_exe, &payload_bytes)) {
        MessageBoxW(
            hwnd,
            L"Could not write alt-tab-wheel.exe to the install folder.\nMake sure no process is locking it and try again.",
            L"Alt Tab Wheel Setup",
            MB_OK | MB_ICONERROR
        );
        EnableWindow(state->btn_install, TRUE);
        EnableWindow(state->btn_cancel, TRUE);
        return;
    }

    std::wstring warnings;
    wchar_t self_path[MAX_PATH] = {};
    const DWORD self_len = GetModuleFileNameW(nullptr, self_path, MAX_PATH);
    const bool uninstaller_copied =
        self_len > 0 && self_len < MAX_PATH && CopyFileW(self_path, uninstaller_exe.c_str(), FALSE) != FALSE;
    if (!uninstaller_copied) {
        warnings += L"- Could not copy Uninstall.exe to the install folder.\n";
    }

    const bool want_startmenu = SendMessageW(state->chk_startmenu, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool want_desktop = SendMessageW(state->chk_desktop, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool want_launch = SendMessageW(state->chk_launch, BM_GETCHECK, 0, 0) == BST_CHECKED;

    if (want_startmenu) {
        if (!ww::installer::create_shortcut_lnk(
                ww::installer::start_menu_shortcut_path(),
                installed_exe,
                L"Alt Tab Wheel (GTA-style Alt+Tab Switcher)")) {
            warnings += L"- Could not create Start Menu shortcut.\n";
        }
    }
    if (want_desktop) {
        if (!ww::installer::create_shortcut_lnk(
                ww::installer::desktop_shortcut_path(),
                installed_exe,
                L"Alt Tab Wheel (GTA-style Alt+Tab Switcher)")) {
            warnings += L"- Could not create Desktop shortcut.\n";
        }
    }

    const uint32_t size_kb = std::max<uint32_t>(1, payload_bytes / 1024);
    if (uninstaller_copied) {
        if (!ww::installer::register_uninstaller(install_dir, installed_exe, uninstaller_exe, size_kb)) {
            warnings += L"- Could not register Windows Installed Apps uninstaller.\n";
        }
    }

    // Ask user explicitly before adding Alt Tab Wheel to Windows startup.
    const int startup_ans = MessageBoxW(
        hwnd,
        L"Allow Alt Tab Wheel to start automatically when you sign in to Windows?\n\n"
        L"You can change this anytime from the system tray icon.",
        L"Startup App Permission \u2014 Alt Tab Wheel",
        MB_YESNO | MB_ICONQUESTION
    );
    if (!ww::installer::set_startup_entry(startup_ans == IDYES, installed_exe)) {
        warnings += L"- Could not update Windows startup setting.\n";
    }

    if (want_launch) {
        ShellExecuteW(nullptr, L"open", installed_exe.c_str(), nullptr, install_dir.c_str(), SW_SHOWNORMAL);
    }

    if (warnings.empty()) {
        MessageBoxW(
            hwnd,
            L"Alt Tab Wheel installed successfully.\nPress Alt+Tab anytime to open the wheel.",
            L"Alt Tab Wheel Setup",
            MB_OK | MB_ICONINFORMATION
        );
    } else {
        const std::wstring msg =
            L"Alt Tab Wheel was installed, with warnings:\n\n" + warnings;
        MessageBoxW(hwnd, msg.c_str(), L"Alt Tab Wheel Setup", MB_OK | MB_ICONWARNING);
    }
    DestroyWindow(hwnd);
}

LRESULT CALLBACK setup_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<SetupState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_NCCREATE: {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
            state = static_cast<SetupState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        }
        case WM_CREATE: {
            if (state == nullptr) {
                return -1;
            }
            state->dpi = static_cast<int>(GetDpiForWindow(hwnd));
            if (state->dpi < 96) {
                state->dpi = 96;
            }
            const int d = state->dpi;

            state->title_font = CreateFontW(
                -scale_dip(20, d), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
            );
            state->body_font = CreateFontW(
                -scale_dip(13, d), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
            );
            state->bold_font = CreateFontW(
                -scale_dip(13, d), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
            );

            auto make_ctrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h,
                                 UINT id, HFONT font) -> HWND {
                HWND ctrl = CreateWindowExW(
                    0, cls, text, WS_CHILD | WS_VISIBLE | style,
                    scale_dip(x, d), scale_dip(y, d), scale_dip(w, d), scale_dip(h, d),
                    hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(id)), state->instance, nullptr
                );
                SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
                return ctrl;
            };

            make_ctrl(L"STATIC", L"Install Alt Tab Wheel", 0, 24, 20, 400, 28, 0, state->title_font);
            make_ctrl(
                L"STATIC",
                L"GTA-style radial Alt+Tab app switcher for Windows.",
                0, 24, 52, 410, 20, 0, state->body_font
            );
            make_ctrl(L"STATIC", L"Install location:", 0, 24, 84, 200, 18, 0, state->bold_font);

            const std::wstring install_dir = ww::installer::default_install_dir();
            HWND edit_hwnd = CreateWindowExW(
                WS_EX_CLIENTEDGE, L"EDIT", install_dir.c_str(),
                WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL,
                scale_dip(24, d), scale_dip(106, d), scale_dip(408, d), scale_dip(24, d),
                hwnd, nullptr, state->instance, nullptr
            );
            if (edit_hwnd != nullptr) {
                SendMessageW(edit_hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(state->body_font), TRUE);
            }

            state->chk_startmenu = make_ctrl(
                L"BUTTON", L"Create Start Menu shortcut", BS_AUTOCHECKBOX | WS_TABSTOP,
                24, 146, 300, 22, IDC_CHK_STARTMENU, state->body_font
            );
            SendMessageW(state->chk_startmenu, BM_SETCHECK, BST_CHECKED, 0);

            state->chk_desktop = make_ctrl(
                L"BUTTON", L"Create Desktop shortcut", BS_AUTOCHECKBOX | WS_TABSTOP,
                24, 174, 300, 22, IDC_CHK_DESKTOP, state->body_font
            );

            state->chk_launch = make_ctrl(
                L"BUTTON", L"Launch Alt Tab Wheel after installation", BS_AUTOCHECKBOX | WS_TABSTOP,
                24, 202, 340, 22, IDC_CHK_LAUNCH, state->body_font
            );
            SendMessageW(state->chk_launch, BM_SETCHECK, BST_CHECKED, 0);

            state->btn_install = make_ctrl(
                L"BUTTON", L"Install", BS_DEFPUSHBUTTON | WS_TABSTOP,
                246, 246, 90, 30, IDC_BTN_INSTALL, state->bold_font
            );
            state->btn_cancel = make_ctrl(
                L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP,
                344, 246, 88, 30, IDC_BTN_CANCEL, state->body_font
            );
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wparam);
            SetBkMode(hdc, TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        case WM_COMMAND:
            if (LOWORD(wparam) == IDC_BTN_INSTALL && state != nullptr) {
                perform_install(hwnd, state);
                return 0;
            }
            if (LOWORD(wparam) == IDC_BTN_CANCEL) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_DESTROY:
            if (state != nullptr) {
                if (state->title_font) DeleteObject(state->title_font);
                if (state->body_font) DeleteObject(state->body_font);
                if (state->bold_font) DeleteObject(state->bold_font);
            }
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool smoke_test = argv != nullptr && has_arg(argc, argv, L"--smoke-test");
    const bool uninstall = argv != nullptr && has_arg(argc, argv, L"--uninstall");
    if (argv != nullptr) {
        LocalFree(argv);
    }

    int exit_code = 0;
    if (smoke_test) {
        exit_code = run_installer_smoke_test(instance);
    } else if (uninstall) {
        exit_code = run_uninstall_flow();
    } else {
        SetupState state;
        state.instance = instance;

        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &setup_wnd_proc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        wc.lpszClassName = kInstallerClassName;
        RegisterClassExW(&wc);

        const int sys_dpi = static_cast<int>(GetDpiForSystem());
        const int win_w = scale_dip(472, sys_dpi);
        const int win_h = scale_dip(332, sys_dpi);
        const int x = (GetSystemMetrics(SM_CXSCREEN) - win_w) / 2;
        const int y = (GetSystemMetrics(SM_CYSCREEN) - win_h) / 2;

        HWND hwnd = CreateWindowExW(
            0,
            kInstallerClassName,
            L"Alt Tab Wheel Setup",
            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
            x, y, win_w, win_h,
            nullptr, nullptr, instance, &state
        );
        if (hwnd != nullptr) {
            ShowWindow(hwnd, SW_SHOW);
            UpdateWindow(hwnd);
            MSG msg = {};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                if (!IsDialogMessageW(hwnd, &msg)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            exit_code = static_cast<int>(msg.wParam);
        } else {
            exit_code = 1;
        }
    }

    if (SUCCEEDED(com_hr)) {
        CoUninitialize();
    }
    return exit_code;
}
