#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace ww::installer {

bool is_valid_pe_payload(const uint8_t* data, size_t size);
bool write_bytes_atomic(const std::wstring& target_path, const uint8_t* data, size_t size);

std::wstring default_install_dir();
std::wstring read_registered_install_dir();
bool is_safe_uninstall_dir(const std::wstring& dir);
std::wstring start_menu_shortcut_path();
std::wstring desktop_shortcut_path();

bool stop_running_app(DWORD timeout_ms = 2500);
bool create_shortcut_lnk(const std::wstring& lnk_path, const std::wstring& target_exe, const std::wstring& description);
bool set_startup_entry(bool allow_startup, const std::wstring& installed_exe_path);
bool register_uninstaller(
    const std::wstring& install_dir,
    const std::wstring& installed_exe,
    const std::wstring& uninstaller_exe,
    uint32_t size_kb
);
void unregister_uninstaller();
bool extract_embedded_app(HINSTANCE instance, const std::wstring& dest_exe_path, uint32_t* out_size_bytes = nullptr);

}  // namespace ww::installer
