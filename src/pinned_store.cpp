#include "pinned_store.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace ww {

namespace {

bool matches_pinned_entry(const PinnedApp& app, const std::wstring& exe_path, const std::wstring& aumid) {
    if (!aumid.empty() && !app.aumid.empty() && _wcsicmp(app.aumid.c_str(), aumid.c_str()) == 0) {
        return true;
    }
    if (!exe_path.empty() && !app.exe_path.empty() && _wcsicmp(app.exe_path.c_str(), exe_path.c_str()) == 0) {
        return true;
    }
    return false;
}

std::string escape_json_string(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (c < 0x20) {
                    char buf[7];
                    snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

void skip_ws(const std::string& s, size_t& pos) {
    while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) {
        ++pos;
    }
}

void append_utf8_codepoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool parse_hex4(const std::string& s, size_t& pos, uint32_t& out) {
    if (pos + 4 > s.size()) {
        return false;
    }
    uint32_t val = 0;
    for (int i = 0; i < 4; ++i) {
        char c = s[pos++];
        val <<= 4;
        if (c >= '0' && c <= '9') {
            val |= static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            val |= static_cast<uint32_t>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            val |= static_cast<uint32_t>(c - 'A' + 10);
        } else {
            return false;
        }
    }
    out = val;
    return true;
}

bool parse_json_string(const std::string& s, size_t& pos, std::string& out) {
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != '"') {
        return false;
    }
    ++pos;
    out.clear();
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') {
            return true;
        }
        if (c == '\\') {
            if (pos >= s.size()) {
                return false;
            }
            char esc = s[pos++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!parse_hex4(s, pos, cp)) {
                        return false;
                    }
                    if (cp >= 0xD800 && cp <= 0xDBFF && pos + 2 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
                        pos += 2;
                        uint32_t low = 0;
                        if (!parse_hex4(s, pos, low) || low < 0xDC00 || low > 0xDFFF) {
                            return false;
                        }
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                    }
                    append_utf8_codepoint(out, cp);
                    break;
                }
                default:
                    return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool skip_json_value(const std::string& s, size_t& pos);

bool skip_json_array_or_object(const std::string& s, size_t& pos, char open_ch, char close_ch) {
    ++pos;
    skip_ws(s, pos);
    if (pos < s.size() && s[pos] == close_ch) {
        ++pos;
        return true;
    }
    while (pos < s.size()) {
        if (open_ch == '{') {
            std::string key;
            if (!parse_json_string(s, pos, key)) {
                return false;
            }
            skip_ws(s, pos);
            if (pos >= s.size() || s[pos] != ':') {
                return false;
            }
            ++pos;
        }
        if (!skip_json_value(s, pos)) {
            return false;
        }
        skip_ws(s, pos);
        if (pos >= s.size()) {
            return false;
        }
        if (s[pos] == ',') {
            ++pos;
            continue;
        }
        if (s[pos] == close_ch) {
            ++pos;
            return true;
        }
        return false;
    }
    return false;
}

bool skip_json_value(const std::string& s, size_t& pos) {
    skip_ws(s, pos);
    if (pos >= s.size()) {
        return false;
    }
    char c = s[pos];
    if (c == '"') {
        std::string tmp;
        return parse_json_string(s, pos, tmp);
    }
    if (c == '{') {
        return skip_json_array_or_object(s, pos, '{', '}');
    }
    if (c == '[') {
        return skip_json_array_or_object(s, pos, '[', ']');
    }
    while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' && !std::isspace(static_cast<unsigned char>(s[pos]))) {
        ++pos;
    }
    return true;
}

std::wstring expand_env_path(const wchar_t* raw) {
    wchar_t buf[MAX_PATH] = {};
    DWORD len = ExpandEnvironmentStringsW(raw, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return L"";
    }
    return std::wstring(buf);
}

std::vector<PinnedApp> build_default_pinned_apps() {
    struct Candidate {
        const wchar_t* name;
        const wchar_t* path;
    };
    const Candidate candidates[] = {
        {L"Terminal", L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\wt.exe"},
        {L"PowerShell", L"%WINDIR%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"},
        {L"Explorer", L"%WINDIR%\\explorer.exe"},
        {L"Notepad", L"%WINDIR%\\System32\\notepad.exe"},
        {L"Microsoft Edge", L"%ProgramFiles(x86)%\\Microsoft\\Edge\\Application\\msedge.exe"},
        {L"Microsoft Edge", L"%ProgramFiles%\\Microsoft\\Edge\\Application\\msedge.exe"},
    };

    std::vector<PinnedApp> out;
    bool has_terminal = false;
    bool has_edge = false;
    for (const auto& c : candidates) {
        if (std::wstring(c.name) == L"PowerShell" && has_terminal) {
            continue;
        }
        if (std::wstring(c.name) == L"Microsoft Edge" && has_edge) {
            continue;
        }
        std::wstring resolved = expand_env_path(c.path);
        if (resolved.empty()) {
            continue;
        }
        DWORD attrs = GetFileAttributesW(resolved.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            out.push_back({c.name, resolved, L""});
            if (std::wstring(c.name) == L"Terminal") {
                has_terminal = true;
            }
            if (std::wstring(c.name) == L"Microsoft Edge") {
                has_edge = true;
            }
        }
    }
    return out;
}

}  // namespace

std::string utf16_to_utf8(const std::wstring& input) {
    if (input.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr
    );
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), needed, nullptr, nullptr
    );
    return out;
}

std::wstring utf8_to_utf16(const std::string& input) {
    if (input.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0
    );
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), needed
    );
    return out;
}

std::string serialize_pinned_json(const std::vector<PinnedApp>& apps) {
    std::string out = "[\n";
    for (size_t i = 0; i < apps.size(); ++i) {
        out += "  {\"name\": \"" + escape_json_string(utf16_to_utf8(apps[i].name)) +
               "\", \"exe_path\": \"" + escape_json_string(utf16_to_utf8(apps[i].exe_path)) + "\"";
        if (!apps[i].aumid.empty()) {
            out += ", \"aumid\": \"" + escape_json_string(utf16_to_utf8(apps[i].aumid)) + "\"";
        }
        out += "}";
        if (i + 1 < apps.size()) {
            out += ",";
        }
        out += "\n";
    }
    out += "]\n";
    return out;
}

std::vector<PinnedApp> parse_pinned_json(const std::string& json) {
    std::vector<PinnedApp> apps;
    size_t pos = 0;
    skip_ws(json, pos);
    if (pos >= json.size() || json[pos] != '[') {
        return {};
    }
    ++pos;
    skip_ws(json, pos);
    if (pos < json.size() && json[pos] == ']') {
        return apps;
    }

    while (pos < json.size()) {
        skip_ws(json, pos);
        if (pos >= json.size() || json[pos] != '{') {
            return {};
        }
        ++pos;
        skip_ws(json, pos);

        std::string name_utf8;
        std::string path_utf8;
        std::string aumid_utf8;
        if (pos < json.size() && json[pos] != '}') {
            while (pos < json.size()) {
                std::string key;
                if (!parse_json_string(json, pos, key)) {
                    return {};
                }
                skip_ws(json, pos);
                if (pos >= json.size() || json[pos] != ':') {
                    return {};
                }
                ++pos;
                skip_ws(json, pos);
                if (key == "name") {
                    if (!parse_json_string(json, pos, name_utf8)) {
                        return {};
                    }
                } else if (key == "exe_path") {
                    if (!parse_json_string(json, pos, path_utf8)) {
                        return {};
                    }
                } else if (key == "aumid") {
                    if (!parse_json_string(json, pos, aumid_utf8)) {
                        return {};
                    }
                } else {
                    if (!skip_json_value(json, pos)) {
                        return {};
                    }
                }
                skip_ws(json, pos);
                if (pos >= json.size()) {
                    return {};
                }
                if (json[pos] == ',') {
                    ++pos;
                    continue;
                }
                if (json[pos] == '}') {
                    ++pos;
                    break;
                }
                return {};
            }
        } else if (pos < json.size() && json[pos] == '}') {
            ++pos;
        } else {
            return {};
        }

        if (!path_utf8.empty() || !aumid_utf8.empty()) {
            std::wstring wname = utf8_to_utf16(name_utf8);
            std::wstring wpath = utf8_to_utf16(path_utf8);
            std::wstring waumid = utf8_to_utf16(aumid_utf8);
            if (!is_pinned(apps, wpath, waumid)) {
                apps.push_back({std::move(wname), std::move(wpath), std::move(waumid)});
            }
        }

        skip_ws(json, pos);
        if (pos >= json.size()) {
            return {};
        }
        if (json[pos] == ',') {
            ++pos;
            continue;
        }
        if (json[pos] == ']') {
            ++pos;
            skip_ws(json, pos);
            return pos == json.size() ? apps : std::vector<PinnedApp>{};
        }
        return {};
    }
    return {};
}

bool is_pinned(const std::vector<PinnedApp>& apps, const std::wstring& exe_path, const std::wstring& aumid) {
    if (exe_path.empty() && aumid.empty()) {
        return false;
    }
    for (const auto& app : apps) {
        if (matches_pinned_entry(app, exe_path, aumid)) {
            return true;
        }
    }
    return false;
}

bool toggle_pin(std::vector<PinnedApp>& apps, const PinnedApp& candidate) {
    if (candidate.exe_path.empty() && candidate.aumid.empty()) {
        return false;
    }
    for (auto it = apps.begin(); it != apps.end(); ++it) {
        if (matches_pinned_entry(*it, candidate.exe_path, candidate.aumid)) {
            apps.erase(it);
            return false;
        }
    }
    apps.push_back(candidate);
    return true;
}

std::wstring default_pinned_store_path() {
    std::wstring base = expand_env_path(L"%LOCALAPPDATA%");
    if (base.empty()) {
        return L"pinned.json";
    }
    return base + L"\\AltTabWheel\\pinned.json";
}

std::vector<PinnedApp> load_pinned_apps(const std::wstring& path) {
    std::error_code ec;
    std::wstring read_path = path;
    if (!std::filesystem::exists(std::filesystem::path(read_path), ec)) {
        if (path == default_pinned_store_path()) {
            const std::wstring base = expand_env_path(L"%LOCALAPPDATA%");
            const std::wstring legacy = base.empty() ? std::wstring() : (base + L"\\WeaponWheel\\pinned.json");
            if (!legacy.empty() && std::filesystem::exists(std::filesystem::path(legacy), ec)) {
                read_path = legacy;
            } else {
                return build_default_pinned_apps();
            }
        } else {
            return build_default_pinned_apps();
        }
    }

    std::ifstream in(std::filesystem::path(read_path), std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return parse_pinned_json(ss.str());
}

bool save_pinned_apps(const std::wstring& path, const std::vector<PinnedApp>& apps) {
    std::error_code ec;
    const std::filesystem::path target(path);
    const std::filesystem::path parent = target.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return false;
        }
    }

    const std::filesystem::path tmp_path(path + L".tmp");
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        const std::string json = serialize_pinned_json(apps);
        out.write(json.data(), static_cast<std::streamsize>(json.size()));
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

}  // namespace ww
