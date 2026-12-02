#pragma once

#include <string>
#include <vector>

namespace ww {

struct PinnedApp {
    std::wstring name;
    std::wstring exe_path;
    std::wstring aumid;
};

std::string utf16_to_utf8(const std::wstring& input);
std::wstring utf8_to_utf16(const std::string& input);

std::string serialize_pinned_json(const std::vector<PinnedApp>& apps);
std::vector<PinnedApp> parse_pinned_json(const std::string& json);

bool is_pinned(const std::vector<PinnedApp>& apps, const std::wstring& exe_path, const std::wstring& aumid = L"");
bool toggle_pin(std::vector<PinnedApp>& apps, const PinnedApp& candidate);

std::wstring default_pinned_store_path();
std::vector<PinnedApp> load_pinned_apps(const std::wstring& path);
bool save_pinned_apps(const std::wstring& path, const std::vector<PinnedApp>& apps);

}  // namespace ww
