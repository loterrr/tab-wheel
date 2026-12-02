#include "window_enum.hpp"

#include "com_ptr.hpp"

#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <filesystem>

namespace ww {

namespace {

std::wstring to_lower_copy(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return out;
}

std::wstring query_process_exe_path(DWORD pid) {
    if (pid == 0) {
        return {};
    }
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (proc == nullptr) {
        return {};
    }
    wchar_t buf[32768] = {};
    DWORD size = static_cast<DWORD>(std::size(buf));
    std::wstring result;
    if (QueryFullProcessImageNameW(proc, 0, buf, &size)) {
        result.assign(buf, size);
    }
    CloseHandle(proc);
    return result;
}

struct UwpChildFind {
    DWORD host_pid = 0;
    DWORD real_pid = 0;
};

BOOL CALLBACK find_uwp_child_proc(HWND child, LPARAM lparam) {
    auto* state = reinterpret_cast<UwpChildFind*>(lparam);
    wchar_t cls[128] = {};
    if (GetClassNameW(child, cls, static_cast<int>(std::size(cls))) > 0) {
        if (std::wstring(cls) == L"Windows.UI.Core.CoreWindow") {
            DWORD pid = 0;
            GetWindowThreadProcessId(child, &pid);
            if (pid != 0 && pid != state->host_pid) {
                state->real_pid = pid;
                return FALSE;
            }
        }
    }
    return TRUE;
}

struct ResolvedProcess {
    DWORD pid = 0;
    std::wstring exe_path;
};

ResolvedProcess resolve_window_process(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::wstring path = query_process_exe_path(pid);
    if (path.empty()) {
        return {pid, {}};
    }

    const std::wstring filename = std::filesystem::path(path).filename().wstring();
    if (_wcsicmp(filename.c_str(), L"ApplicationFrameHost.exe") == 0) {
        UwpChildFind find{pid, 0};
        EnumChildWindows(hwnd, find_uwp_child_proc, reinterpret_cast<LPARAM>(&find));
        if (find.real_pid != 0) {
            std::wstring real_path = query_process_exe_path(find.real_pid);
            if (!real_path.empty()) {
                return {find.real_pid, std::move(real_path)};
            }
        }
    }
    return {pid, std::move(path)};
}

std::wstring query_process_aumid(DWORD pid) {
    if (pid == 0) {
        return {};
    }
    using GetAumidFn = LONG(WINAPI*)(HANDLE, UINT32*, PWSTR);
    static const auto fn = reinterpret_cast<GetAumidFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetApplicationUserModelId")
    ));
    if (fn == nullptr) {
        return {};
    }

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (proc == nullptr) {
        return {};
    }

    UINT32 len = 256;
    std::wstring aumid(len, L'\0');
    const LONG rc = fn(proc, &len, aumid.data());
    CloseHandle(proc);
    if (rc == ERROR_SUCCESS && len > 1) {
        aumid.resize(len - 1);
        return aumid;
    }
    return {};
}

std::wstring friendly_app_name_from_aumid(const std::wstring& aumid) {
    if (aumid.empty()) {
        return {};
    }
    const std::wstring parsing_name = L"shell:AppsFolder\\" + aumid;
    ComPtr<IShellItem> shell_item;
    if (SUCCEEDED(SHCreateItemFromParsingName(
            parsing_name.c_str(), nullptr, IID_PPV_ARGS(shell_item.put()))) &&
        shell_item) {
        PWSTR raw_name = nullptr;
        if (SUCCEEDED(shell_item->GetDisplayName(SIGDN_NORMALDISPLAY, &raw_name)) && raw_name != nullptr) {
            std::wstring name(raw_name);
            CoTaskMemFree(raw_name);
            return name;
        }
    }
    return {};
}

std::wstring read_window_title(HWND hwnd) {
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) {
        return {};
    }
    std::wstring title(static_cast<size_t>(len + 1), L'\0');
    int copied = GetWindowTextW(hwnd, title.data(), len + 1);
    if (copied <= 0) {
        return {};
    }
    title.resize(static_cast<size_t>(copied));
    return title;
}

bool is_cloaked_window(HWND hwnd) {
    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return cloaked != FALSE;
    }
    return false;
}

bool is_alt_tab_eligible(HWND hwnd, HWND exclude_hwnd) {
    if (hwnd == nullptr || hwnd == exclude_hwnd) {
        return false;
    }
    if (!IsWindowVisible(hwnd)) {
        return false;
    }
    if (hwnd == GetShellWindow() || hwnd == GetDesktopWindow()) {
        return false;
    }

    const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex_style & WS_EX_NOACTIVATE) {
        return false;
    }
    if ((ex_style & WS_EX_TOOLWINDOW) && !(ex_style & WS_EX_APPWINDOW)) {
        return false;
    }

    // Match Windows Alt+Tab root-owner popup chain.
    HWND root_owner = GetAncestor(hwnd, GA_ROOTOWNER);
    if (root_owner == nullptr) {
        root_owner = hwnd;
    }
    HWND last_popup = GetLastActivePopup(root_owner);
    while (last_popup != nullptr && !IsWindowVisible(last_popup)) {
        HWND prev = GetWindow(last_popup, GW_OWNER);
        if (prev == nullptr || prev == last_popup) {
            break;
        }
        last_popup = prev;
    }
    if (last_popup != hwnd && root_owner != hwnd) {
        return false;
    }
    if (GetWindow(hwnd, GW_OWNER) != nullptr && !(ex_style & WS_EX_APPWINDOW)) {
        return false;
    }

    if (is_cloaked_window(hwnd)) {
        return false;
    }

    if (!IsIconic(hwnd)) {
        RECT rc = {};
        if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) <= 0 || (rc.bottom - rc.top) <= 0) {
            return false;
        }
    }

    if (read_window_title(hwnd).empty()) {
        return false;
    }

    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls))) > 0) {
        const std::wstring cls_name(cls);
        if (cls_name == L"Windows.UI.Core.CoreWindow" ||
            cls_name == L"Progman" ||
            cls_name == L"WorkerW" ||
            cls_name == L"Shell_TrayWnd" ||
            cls_name == L"Shell_SecondaryTrayWnd") {
            return false;
        }
    }

    return true;
}

struct EnumContext {
    HWND exclude_hwnd = nullptr;
    HWND foreground_hwnd = nullptr;
    std::vector<WheelItem> items;
};

BOOL CALLBACK enum_windows_proc(HWND hwnd, LPARAM lparam) {
    auto* ctx = reinterpret_cast<EnumContext*>(lparam);
    if (!is_alt_tab_eligible(hwnd, ctx->exclude_hwnd)) {
        return TRUE;
    }

    WheelItem item;
    item.hwnd = hwnd;
    item.window_title = read_window_title(hwnd);
    const ResolvedProcess proc = resolve_window_process(hwnd);
    item.exe_path = proc.exe_path;
    item.aumid = query_process_aumid(proc.pid);

    if (!item.aumid.empty()) {
        item.app_name = friendly_app_name_from_aumid(item.aumid);
        item.icon_key = L"aumid:" + item.aumid;
        item.group_key = L"aumid:" + to_lower_copy(item.aumid);
    }
    if (item.app_name.empty()) {
        item.app_name = friendly_app_name_from_exe(item.exe_path);
    }
    if (item.app_name.empty()) {
        item.app_name = item.window_title;
    }
    item.is_active = (hwnd == ctx->foreground_hwnd);
    item.is_running = true;
    if (item.icon_key.empty()) {
        item.icon_key = !item.exe_path.empty()
            ? item.exe_path
            : (L"hwnd:" + std::to_wstring(reinterpret_cast<uintptr_t>(hwnd)));
    }
    if (item.group_key.empty()) {
        item.group_key = !item.exe_path.empty() ? to_lower_copy(item.exe_path) : item.icon_key;
    }

    ctx->items.push_back(std::move(item));
    return TRUE;
}

void premultiply_bgra(std::vector<uint8_t>& bgra) {
    for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
        const uint32_t a = bgra[i + 3];
        if (a == 0) {
            bgra[i + 0] = 0;
            bgra[i + 1] = 0;
            bgra[i + 2] = 0;
        } else if (a < 255) {
            bgra[i + 0] = static_cast<uint8_t>((static_cast<uint32_t>(bgra[i + 0]) * a + 127) / 255);
            bgra[i + 1] = static_cast<uint8_t>((static_cast<uint32_t>(bgra[i + 1]) * a + 127) / 255);
            bgra[i + 2] = static_cast<uint8_t>((static_cast<uint32_t>(bgra[i + 2]) * a + 127) / 255);
        }
    }
}

IconPixels hbitmap_to_pixels(HBITMAP hbmp) {
    IconPixels out;
    if (hbmp == nullptr) {
        return out;
    }

    BITMAP bm = {};
    if (GetObjectW(hbmp, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return out;
    }

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = bm.bmWidth;
    bmi.bmiHeader.biHeight = -bm.bmHeight;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    out.width = bm.bmWidth;
    out.height = bm.bmHeight;
    out.bgra.resize(static_cast<size_t>(bm.bmWidth) * static_cast<size_t>(bm.bmHeight) * 4);

    HDC hdc = GetDC(nullptr);
    const int lines = GetDIBits(hdc, hbmp, 0, static_cast<UINT>(bm.bmHeight), out.bgra.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (lines == 0) {
        return {};
    }

    // Some legacy shell bitmaps set alpha=0 across all pixels; promote opaque pixels if needed.
    bool any_alpha = false;
    for (size_t i = 3; i < out.bgra.size(); i += 4) {
        if (out.bgra[i] != 0) {
            any_alpha = true;
            break;
        }
    }
    if (!any_alpha) {
        for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) {
            if (out.bgra[i] != 0 || out.bgra[i + 1] != 0 || out.bgra[i + 2] != 0) {
                out.bgra[i + 3] = 255;
            }
        }
    }

    premultiply_bgra(out.bgra);
    return out;
}

IconPixels hicon_to_pixels(HICON hicon) {
    IconPixels out;
    if (hicon == nullptr) {
        return out;
    }

    ICONINFO info = {};
    if (!GetIconInfo(hicon, &info)) {
        return out;
    }

    if (info.hbmColor != nullptr) {
        BITMAP bm = {};
        if (GetObjectW(info.hbmColor, sizeof(bm), &bm) > 0 && bm.bmWidth > 0 && bm.bmHeight > 0) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = bm.bmWidth;
            bmi.bmiHeader.biHeight = -bm.bmHeight;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            out.width = bm.bmWidth;
            out.height = bm.bmHeight;
            out.bgra.resize(static_cast<size_t>(bm.bmWidth) * static_cast<size_t>(bm.bmHeight) * 4);

            HDC hdc = GetDC(nullptr);
            const int got = GetDIBits(hdc, info.hbmColor, 0, static_cast<UINT>(bm.bmHeight), out.bgra.data(), &bmi, DIB_RGB_COLORS);
            if (got > 0) {
                bool has_alpha = false;
                for (size_t i = 3; i < out.bgra.size(); i += 4) {
                    if (out.bgra[i] != 0) {
                        has_alpha = true;
                        break;
                    }
                }
                if (!has_alpha && info.hbmMask != nullptr) {
                    std::vector<uint8_t> mask(out.bgra.size(), 0);
                    GetDIBits(hdc, info.hbmMask, 0, static_cast<UINT>(bm.bmHeight), mask.data(), &bmi, DIB_RGB_COLORS);
                    for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) {
                        out.bgra[i + 3] = (mask[i] == 0) ? 255 : 0;
                    }
                }
                premultiply_bgra(out.bgra);
            } else {
                out = {};
            }
            ReleaseDC(nullptr, hdc);
        }
    } else if (info.hbmMask != nullptr) {
        // Monochrome icon stores AND mask in top half and XOR mask in bottom half.
        BITMAP bm = {};
        if (GetObjectW(info.hbmMask, sizeof(bm), &bm) > 0 && bm.bmWidth > 0 && bm.bmHeight >= 2) {
            const int w = bm.bmWidth;
            const int h = bm.bmHeight / 2;
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = w;
            bmi.bmiHeader.biHeight = -bm.bmHeight;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            std::vector<uint8_t> full(static_cast<size_t>(w) * static_cast<size_t>(bm.bmHeight) * 4);
            HDC hdc = GetDC(nullptr);
            if (GetDIBits(hdc, info.hbmMask, 0, static_cast<UINT>(bm.bmHeight), full.data(), &bmi, DIB_RGB_COLORS) > 0) {
                out.width = w;
                out.height = h;
                out.bgra.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
                const size_t half_bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
                for (size_t i = 0; i + 3 < half_bytes; i += 4) {
                    const uint8_t and_bit = full[i];
                    const uint8_t xor_bit = full[half_bytes + i];
                    if (and_bit == 0) {
                        out.bgra[i + 0] = xor_bit;
                        out.bgra[i + 1] = xor_bit;
                        out.bgra[i + 2] = xor_bit;
                        out.bgra[i + 3] = 255;
                    }
                }
            }
            ReleaseDC(nullptr, hdc);
        }
    }

    if (info.hbmColor != nullptr) {
        DeleteObject(info.hbmColor);
    }
    if (info.hbmMask != nullptr) {
        DeleteObject(info.hbmMask);
    }
    return out;
}

HICON query_window_hicon_nonblocking(HWND hwnd) {
    if (hwnd == nullptr) {
        return nullptr;
    }
    DWORD_PTR result = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 40, &result) && result != 0) {
        return reinterpret_cast<HICON>(result);
    }
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 40, &result) && result != 0) {
        return reinterpret_cast<HICON>(result);
    }
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL, 0, SMTO_ABORTIFHUNG, 40, &result) && result != 0) {
        return reinterpret_cast<HICON>(result);
    }
    ULONG_PTR cls_icon = GetClassLongPtrW(hwnd, GCLP_HICON);
    if (cls_icon != 0) {
        return reinterpret_cast<HICON>(cls_icon);
    }
    cls_icon = GetClassLongPtrW(hwnd, GCLP_HICONSM);
    return reinterpret_cast<HICON>(cls_icon);
}

}  // namespace

std::vector<WheelItem> enumerate_alt_tab_windows(HWND exclude_hwnd, HWND current_foreground_hwnd) {
    EnumContext ctx;
    ctx.exclude_hwnd = exclude_hwnd;
    ctx.foreground_hwnd = current_foreground_hwnd;
    EnumWindows(enum_windows_proc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.items;
}

std::vector<WheelGroup> group_windows_by_app(const std::vector<WheelItem>& flat_windows) {
    std::vector<WheelGroup> groups;
    for (const auto& win : flat_windows) {
        std::wstring key = !win.group_key.empty()
            ? to_lower_copy(win.group_key)
            : (!win.aumid.empty()
                ? (L"aumid:" + to_lower_copy(win.aumid))
                : (!win.exe_path.empty() ? to_lower_copy(win.exe_path) : win.icon_key));

        int found_idx = -1;
        for (size_t i = 0; i < groups.size(); ++i) {
            if (groups[i].group_key == key) {
                found_idx = static_cast<int>(i);
                break;
            }
        }

        if (found_idx < 0) {
            WheelGroup grp;
            grp.group_key = std::move(key);
            grp.app_name = win.app_name;
            grp.exe_path = win.exe_path;
            grp.aumid = win.aumid;
            grp.icon_key = !win.icon_key.empty()
                ? win.icon_key
                : (!win.aumid.empty() ? (L"aumid:" + win.aumid) : win.exe_path);
            grp.contains_active_window = win.is_active;
            grp.windows.push_back(win);
            groups.push_back(std::move(grp));
        } else {
            WheelGroup& grp = groups[static_cast<size_t>(found_idx)];
            if (win.is_active) {
                grp.contains_active_window = true;
            }
            if (grp.app_name.empty()) {
                grp.app_name = win.app_name;
            }
            grp.windows.push_back(win);
        }
    }
    return groups;
}

std::wstring friendly_app_name_from_exe(const std::wstring& exe_path) {
    if (exe_path.empty()) {
        return {};
    }

    DWORD dummy = 0;
    const DWORD info_size = GetFileVersionInfoSizeW(exe_path.c_str(), &dummy);
    if (info_size > 0) {
        std::vector<uint8_t> data(info_size);
        if (GetFileVersionInfoW(exe_path.c_str(), 0, info_size, data.data())) {
            struct LangAndCodePage {
                WORD lang;
                WORD codepage;
            };
            LangAndCodePage* translate = nullptr;
            UINT translate_len = 0;
            if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                               reinterpret_cast<void**>(&translate), &translate_len) &&
                translate_len >= sizeof(LangAndCodePage)) {
                const wchar_t* keys[] = {L"FileDescription", L"ProductName"};
                for (const wchar_t* key : keys) {
                    wchar_t sub_block[128] = {};
                    swprintf(sub_block, std::size(sub_block), L"\\StringFileInfo\\%04x%04x\\%s",
                             translate[0].lang, translate[0].codepage, key);
                    wchar_t* val = nullptr;
                    UINT val_len = 0;
                    if (VerQueryValueW(data.data(), sub_block, reinterpret_cast<void**>(&val), &val_len) &&
                        val != nullptr && val_len > 1 && val[0] != L'\0') {
                        return std::wstring(val);
                    }
                }
            }
        }
    }

    std::wstring stem = std::filesystem::path(exe_path).stem().wstring();
    if (!stem.empty()) {
        stem[0] = static_cast<wchar_t>(std::towupper(stem[0]));
    }
    return stem;
}

IconPixels extract_item_icon(HWND hwnd, const std::wstring& exe_path, const std::wstring& aumid, int target_px) {
    // Prefer AppsFolder AUMID icon for packaged Windows 11/Store apps.
    if (!aumid.empty()) {
        const std::wstring apps_path = L"shell:AppsFolder\\" + aumid;
        ComPtr<IShellItemImageFactory> factory;
        if (SUCCEEDED(SHCreateItemFromParsingName(
                apps_path.c_str(), nullptr, IID_PPV_ARGS(factory.put()))) &&
            factory) {
            HBITMAP hbmp = nullptr;
            const SIZE sz{target_px, target_px};
            if (SUCCEEDED(factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp)) && hbmp != nullptr) {
                IconPixels px = hbitmap_to_pixels(hbmp);
                DeleteObject(hbmp);
                if (!px.bgra.empty()) {
                    return px;
                }
            }
        }
    }

    // Fall back to Shell item image factory on the executable path.
    if (!exe_path.empty()) {
        ComPtr<IShellItemImageFactory> factory;
        if (SUCCEEDED(SHCreateItemFromParsingName(
                exe_path.c_str(), nullptr, IID_PPV_ARGS(factory.put()))) &&
            factory) {
            HBITMAP hbmp = nullptr;
            const SIZE sz{target_px, target_px};
            if (SUCCEEDED(factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp)) && hbmp != nullptr) {
                IconPixels px = hbitmap_to_pixels(hbmp);
                DeleteObject(hbmp);
                if (!px.bgra.empty()) {
                    return px;
                }
            }
        }
    }

    HICON hicon = query_window_hicon_nonblocking(hwnd);
    if (hicon != nullptr) {
        IconPixels px = hicon_to_pixels(hicon);
        if (!px.bgra.empty()) {
            return px;
        }
    }

    if (!exe_path.empty()) {
        HICON large_icon = nullptr;
        if (ExtractIconExW(exe_path.c_str(), 0, &large_icon, nullptr, 1) > 0 && large_icon != nullptr) {
            IconPixels px = hicon_to_pixels(large_icon);
            DestroyIcon(large_icon);
            if (!px.bgra.empty()) {
                return px;
            }
        }
    }

    return {};
}

bool activate_window(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }

    if (IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    AllowSetForegroundWindow(ASFW_ANY);
    if (SetForegroundWindow(hwnd)) {
        BringWindowToTop(hwnd);
        return true;
    }

    // Attach to foreground thread momentarily if focus stealing prevention blocked direct switch.
    HWND fg = GetForegroundWindow();
    const DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD cur_tid = GetCurrentThreadId();
    if (fg_tid != 0 && fg_tid != cur_tid) {
        AttachThreadInput(cur_tid, fg_tid, TRUE);
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        AttachThreadInput(cur_tid, fg_tid, FALSE);
        return GetForegroundWindow() == hwnd;
    }
    return false;
}

bool close_window_async(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }
    return PostMessageW(hwnd, WM_CLOSE, 0, 0) != FALSE;
}

bool minimize_window_async(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }
    return ShowWindowAsync(hwnd, SW_MINIMIZE) != FALSE;
}

bool launch_exe(const std::wstring& exe_path) {
    if (exe_path.empty()) {
        return false;
    }
    const HINSTANCE res = ShellExecuteW(nullptr, L"open", exe_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<intptr_t>(res) > 32;
}

bool launch_aumid(const std::wstring& aumid) {
    if (aumid.empty()) {
        return false;
    }
    const std::wstring target = L"shell:AppsFolder\\" + aumid;
    const HINSTANCE res = ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<intptr_t>(res) > 32;
}

}  // namespace ww
