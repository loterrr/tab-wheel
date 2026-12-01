#include "app.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <cstring>
#include <string>

namespace {

bool has_arg(int argc, wchar_t** argv, const wchar_t* flag) {
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], flag) == 0) {
            return true;
        }
    }
    return false;
}

void write_stdout_line(const char* text) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out != nullptr && out != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(out, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool smoke_test = argv != nullptr && has_arg(argc, argv, L"--smoke-test");
    const bool start_preview = argv != nullptr && has_arg(argc, argv, L"--preview");
    if (argv != nullptr) {
        LocalFree(argv);
    }

    HANDLE single_mutex = nullptr;
    if (!smoke_test) {
        single_mutex = CreateMutexW(nullptr, FALSE, L"Local\\AltTabWheelSingleInstance");
        if (single_mutex != nullptr && GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(single_mutex);
            return 0;
        }
    }

    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    int exit_code = 0;
    {
        ww::App app;
        if (!app.init(instance, !smoke_test)) {
            if (smoke_test) {
                std::string msg = "SMOKE_TEST_FAIL: " + app.last_error() + "\n";
                write_stdout_line(msg.c_str());
            }
            exit_code = 1;
        } else if (smoke_test) {
            if (app.run_smoke_test()) {
                write_stdout_line("SMOKE_TEST_OK\n");
                exit_code = 0;
            } else {
                exit_code = 2;
            }
        } else {
            exit_code = app.run_message_loop(start_preview);
        }
        app.shutdown();
    }

    if (SUCCEEDED(com_hr)) {
        CoUninitialize();
    }
    if (single_mutex != nullptr) {
        CloseHandle(single_mutex);
    }
    return exit_code;
}
