#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace ww {

struct IconPixels {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;
};

struct WheelItem {
    HWND hwnd = nullptr;
    std::wstring app_name;
    std::wstring window_title;
    std::wstring exe_path;
    std::wstring aumid;
    std::wstring group_key;
    bool is_active = false;
    bool is_running = false;
    std::wstring icon_key;
};

struct WheelGroup {
    std::wstring group_key;
    std::wstring app_name;
    std::wstring exe_path;
    std::wstring aumid;
    std::wstring icon_key;
    std::vector<WheelItem> windows;
    int active_sub_index = 0;
    bool contains_active_window = false;
};

std::vector<WheelItem> enumerate_alt_tab_windows(HWND exclude_hwnd, HWND current_foreground_hwnd);
std::vector<WheelGroup> group_windows_by_app(const std::vector<WheelItem>& flat_windows);
std::wstring friendly_app_name_from_exe(const std::wstring& exe_path);
IconPixels extract_item_icon(HWND hwnd, const std::wstring& exe_path, const std::wstring& aumid, int target_px = 96);
bool activate_window(HWND hwnd);
bool close_window_async(HWND hwnd);
bool minimize_window_async(HWND hwnd);
bool launch_exe(const std::wstring& exe_path);
bool launch_aumid(const std::wstring& aumid);

}  // namespace ww
