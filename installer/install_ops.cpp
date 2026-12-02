#include "install_ops.hpp"

#include "resource.h"

#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cwchar>
#include <filesystem>
#include <fstream>

namespace ww::installer {

namespace {

constexpr wchar_t kRunRegKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"AltTabWheel";
constexpr wchar_t kUninstallRegKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AltTabWheel";
constexpr UINT kTrayQuitCommandId = 2004;

std::wstring expand_env_dir(const wchar_t* raw) {
    wchar_t buf[MAX_PATH] = {};
    const DWORD len = ExpandEnvironmentStringsW(raw, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return {};
    }
    return std::wstring(buf);
}

void set_reg_sz(HKEY key, const wchar_t* name, const std::wstring& value) {
    RegSetValueExW(
        key,
        name,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))
    );
}

void set_reg_dword(HKEY key, const wchar_t* name, DWORD value) {
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
}

bool quit_window_class(const wchar_t* class_name, DWORD timeout_ms) {
    HWND hwnd = FindWindowW(class_name, nullptr);
    if (hwnd == nullptr) {
        return true;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE proc = pid != 0 ? OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid) : nullptr;

    PostMessageW(hwnd, WM_COMMAND, static_cast<WPARAM>(kTrayQuitCommandId), 0);

    if (proc != nullptr) {
        const DWORD wait_rc = WaitForSingleObject(proc, timeout_ms);
        if (wait_rc == WAIT_TIMEOUT) {
            TerminateProcess(proc, 0);
            WaitForSingleObject(proc, 1000);
        }
        CloseHandle(proc);
    } else {
        const DWORD start = GetTickCount();
        while (IsWindow(hwnd) && (GetTickCount() - start) < timeout_ms) {
            Sleep(50);
        }
    }
    return FindWindowW(class_name, nullptr) == nullptr;
}

std::wstring normalize_dir_path(const std::wstring& dir) {
    if (dir.empty()) {
        return {};
    }
    std::wstring s = std::filesystem::path(dir).lexically_normal().wstring();
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) {
        s.pop_back();
    }
    return s;
}

}  // namespace

bool is_valid_pe_payload(const uint8_t* data, size_t size) {
    return data != nullptr && size >= 64 && data[0] == 'M' && data[1] == 'Z';
}

bool write_bytes_atomic(const std::wstring& target_path, const uint8_t* data, size_t size) {
    if (target_path.empty() || data == nullptr || size == 0) {
        return false;
    }

    std::error_code ec;
    const std::filesystem::path target(target_path);
    const std::filesystem::path parent = target.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return false;
        }
    }

    const std::filesystem::path tmp_path(target_path + L".tmp");
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        out.flush();
        if (!out) {
            return false;
        }
    }

    if (!MoveFileExW(tmp_path.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp_path, ec);
        return false;
    }
    return true;
}

std::wstring default_install_dir() {
    const std::wstring base = expand_env_dir(L"%LOCALAPPDATA%");
    if (base.empty()) {
        return L"AltTabWheel";
    }
    return base + L"\\Programs\\AltTabWheel";
}

std::wstring read_registered_install_dir() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kUninstallRegKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return {};
    }
    DWORD type = 0;
    DWORD bytes = 0;
    std::wstring out;
    if (RegQueryValueExW(key, L"InstallLocation", nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && bytes >= sizeof(wchar_t)) {
        std::wstring buf(bytes / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(key, L"InstallLocation", nullptr, &type,
                             reinterpret_cast<BYTE*>(buf.data()), &bytes) == ERROR_SUCCESS) {
            out = buf.c_str();
        }
    }
    RegCloseKey(key);
    return out;
}

bool is_safe_uninstall_dir(const std::wstring& dir) {
    const std::wstring norm = normalize_dir_path(dir);
    if (norm.empty()) {
        return false;
    }
    const std::filesystem::path p(norm);
    if (p == p.root_path() || p.filename().empty()) {
        return false;
    }

    const std::wstring def_norm = normalize_dir_path(default_install_dir());
    if (!def_norm.empty() && _wcsicmp(norm.c_str(), def_norm.c_str()) == 0) {
        return true;
    }

    const std::wstring reg_norm = normalize_dir_path(read_registered_install_dir());
    return !reg_norm.empty() &&
           _wcsicmp(p.filename().c_str(), L"AltTabWheel") == 0 &&
           _wcsicmp(norm.c_str(), reg_norm.c_str()) == 0;
}

std::wstring start_menu_shortcut_path() {
    const std::wstring appdata = expand_env_dir(L"%APPDATA%");
    if (appdata.empty()) {
        return {};
    }
    return appdata + L"\\Microsoft\\Windows\\Start Menu\\Programs\\Alt Tab Wheel.lnk";
}

std::wstring desktop_shortcut_path() {
    const std::wstring profile = expand_env_dir(L"%USERPROFILE%");
    if (profile.empty()) {
        return {};
    }
    return profile + L"\\Desktop\\Alt Tab Wheel.lnk";
}

bool stop_running_app(DWORD timeout_ms) {
    const bool ok1 = quit_window_class(L"AltTabWheelOverlayClass", timeout_ms);
    const bool ok2 = quit_window_class(L"WeaponWheelOverlayClass", timeout_ms);
    return ok1 && ok2;
}

bool create_shortcut_lnk(const std::wstring& lnk_path, const std::wstring& target_exe, const std::wstring& description) {
    if (lnk_path.empty() || target_exe.empty()) {
        return false;
    }

    std::error_code ec;
    const std::filesystem::path parent = std::filesystem::path(lnk_path).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                reinterpret_cast<void**>(&link))) || link == nullptr) {
        return false;
    }

    link->SetPath(target_exe.c_str());
    const std::wstring work_dir = std::filesystem::path(target_exe).parent_path().wstring();
    if (!work_dir.empty()) {
        link->SetWorkingDirectory(work_dir.c_str());
    }
    link->SetDescription(description.c_str());
    link->SetIconLocation(target_exe.c_str(), 0);

    IPersistFile* pf = nullptr;
    bool saved = false;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf))) && pf != nullptr) {
        saved = SUCCEEDED(pf->Save(lnk_path.c_str(), TRUE));
        pf->Release();
    }
    link->Release();
    return saved;
}

bool set_startup_entry(bool allow_startup, const std::wstring& installed_exe_path) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        return false;
    }

    bool ok = true;
    if (allow_startup && !installed_exe_path.empty()) {
        const std::wstring quoted = L"\"" + installed_exe_path + L"\"";
        ok = RegSetValueExW(
                 key,
                 kRunValueName,
                 0,
                 REG_SZ,
                 reinterpret_cast<const BYTE*>(quoted.c_str()),
                 static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t))
             ) == ERROR_SUCCESS;
    } else {
        const LSTATUS del = RegDeleteValueW(key, kRunValueName);
        ok = (del == ERROR_SUCCESS || del == ERROR_FILE_NOT_FOUND);
    }

    RegDeleteValueW(key, L"WeaponWheel");
    RegCloseKey(key);
    return ok;
}

bool register_uninstaller(
    const std::wstring& install_dir,
    const std::wstring& installed_exe,
    const std::wstring& uninstaller_exe,
    uint32_t size_kb
) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        return false;
    }

    set_reg_sz(key, L"DisplayName", L"Alt Tab Wheel");
    set_reg_sz(key, L"DisplayVersion", L"1.0.0");
    set_reg_sz(key, L"Publisher", L"Alt Tab Wheel");
    set_reg_sz(key, L"InstallLocation", install_dir);
    set_reg_sz(key, L"DisplayIcon", installed_exe);
    set_reg_sz(key, L"UninstallString", L"\"" + uninstaller_exe + L"\" --uninstall");
    set_reg_dword(key, L"NoModify", 1);
    set_reg_dword(key, L"NoRepair", 1);
    set_reg_dword(key, L"EstimatedSize", size_kb);

    RegCloseKey(key);
    return true;
}

void unregister_uninstaller() {
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallRegKey);
}

bool extract_embedded_app(HINSTANCE instance, const std::wstring& dest_exe_path, uint32_t* out_size_bytes) {
    HRSRC res = FindResourceW(instance, MAKEINTRESOURCEW(IDR_APP_EXE), RT_RCDATA);
    if (res == nullptr) {
        return false;
    }
    const DWORD size = SizeofResource(instance, res);
    HGLOBAL loaded = LoadResource(instance, res);
    if (loaded == nullptr || size == 0) {
        return false;
    }
    const void* ptr = LockResource(loaded);
    const auto* bytes = static_cast<const uint8_t*>(ptr);
    if (!is_valid_pe_payload(bytes, static_cast<size_t>(size))) {
        return false;
    }
    if (!write_bytes_atomic(dest_exe_path, bytes, static_cast<size_t>(size))) {
        return false;
    }
    if (out_size_bytes != nullptr) {
        *out_size_bytes = static_cast<uint32_t>(size);
    }
    return true;
}

}  // namespace ww::installer
