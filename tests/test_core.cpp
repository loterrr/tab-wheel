#include "../installer/install_ops.hpp"
#include "../src/pinned_store.hpp"
#include "../src/sound_synth.hpp"
#include "../src/wheel_math.hpp"
#include "../src/window_enum.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

namespace {

void test_wheel_math() {
    // Deadzone keeps current selection or returns -1 when none.
    assert(ww::vector_to_sector(0.0f, 0.0f, 24.0f) == -1);
    assert(ww::vector_to_sector(10.0f, -15.0f, 24.0f) == -1);
    assert(ww::resolve_hover_selection_hysteresis(5.0f, 5.0f, 24.0f, 5, 2) == 2);
    assert(ww::resolve_hover_selection_hysteresis(5.0f, 5.0f, 24.0f, 0, 2) == -1);

    // 12 o'clock boundary wrap (-89, -90, -91 deg) all map cleanly to sector 0.
    assert(ww::vector_to_sector(0.0f, -100.0f, 24.0f) == 0);
    assert(ww::vector_to_sector(2.0f, -100.0f, 24.0f) == 0);
    assert(ww::vector_to_sector(-2.0f, -100.0f, 24.0f) == 0);

    // Clockwise progression across all 8 sectors.
    assert(ww::vector_to_sector(70.0f, -70.0f, 24.0f) == 1);
    assert(ww::vector_to_sector(100.0f, 0.0f, 24.0f) == 2);
    assert(ww::vector_to_sector(70.0f, 70.0f, 24.0f) == 3);
    assert(ww::vector_to_sector(0.0f, 100.0f, 24.0f) == 4);
    assert(ww::vector_to_sector(-70.0f, 70.0f, 24.0f) == 5);
    assert(ww::vector_to_sector(-100.0f, 0.0f, 24.0f) == 6);
    assert(ww::vector_to_sector(-70.0f, -70.0f, 24.0f) == 7);

    // Empty wedge ignores hover over unoccupied sector and keeps existing selection.
    assert(ww::resolve_hover_selection_hysteresis(0.0f, 100.0f, 24.0f, 3, 1) == 1);
    assert(ww::resolve_hover_selection_hysteresis(100.0f, 0.0f, 24.0f, 3, 1) == 2);

    // Sector angles match standard screen coordinates.
    assert(std::fabs(ww::sector_center_angle_rad(0) - (-ww::kPi * 0.5f)) < 1e-4f);
    assert(std::fabs(ww::sector_center_angle_rad(2) - 0.0f) < 1e-4f);

    // Pagination for 0, 1, 7, 8, 9, 17 windows.
    assert(ww::total_pages(0) == 1);
    assert(ww::total_pages(1) == 1);
    assert(ww::total_pages(8) == 1);
    assert(ww::total_pages(9) == 2);
    assert(ww::total_pages(17) == 3);

    const auto s0 = ww::page_slice(0, 0);
    assert(s0.start == 0 && s0.count == 0);
    const auto s1 = ww::page_slice(1, 5);
    assert(s1.start == 0 && s1.count == 1);
    const auto s2 = ww::page_slice(10, 1);
    assert(s2.start == 8 && s2.count == 2);

    // Global selection wrapping.
    assert(ww::step_global_selection(0, 1, 0) == -1);
    assert(ww::step_global_selection(0, 1, 1) == 0);
    assert(ww::step_global_selection(0, -1, 5) == 4);
    assert(ww::step_global_selection(4, 1, 5) == 0);

    // Smoothing & easing bounds.
    assert(ww::ease_out_cubic(-1.0f) == 0.0f);
    assert(ww::ease_out_cubic(2.0f) == 1.0f);
    const float sm = ww::exp_smooth(0.0f, 1.0f, 16.0f, 0.016f);
    assert(sm > 0.1f && sm < 0.4f);

    // Angular hysteresis near sector 0/1 border (+22.5 deg from 12 o'clock).
    const float rad235 = 23.5f * ww::kPi / 180.0f;
    const float rad270 = 27.0f * ww::kPi / 180.0f;
    assert(ww::resolve_hover_selection_hysteresis(
        100.0f * std::sin(rad235), -100.0f * std::cos(rad235), 24.0f, 8, 0) == 0);
    assert(ww::resolve_hover_selection_hysteresis(
        100.0f * std::sin(rad270), -100.0f * std::cos(rad270), 24.0f, 8, 0) == 1);
    // Negative side (-23.5 deg stays sector 0, -27 deg switches to sector 7).
    assert(ww::resolve_hover_selection_hysteresis(
        -100.0f * std::sin(rad235), -100.0f * std::cos(rad235), 24.0f, 8, 0) == 0);
    assert(ww::resolve_hover_selection_hysteresis(
        -100.0f * std::sin(rad270), -100.0f * std::cos(rad270), 24.0f, 8, 0) == 7);

    // Virtual radial stick accumulation & radius clamp.
    ww::RadialStick stick{};
    stick = ww::update_radial_stick(stick, 60.0f, 0.0f, ww::kRadialStickMaxDip);
    assert(std::fabs(stick.x - 60.0f) < 1e-3f && std::fabs(stick.y) < 1e-3f);
    stick = ww::update_radial_stick(stick, 80.0f, 0.0f, ww::kRadialStickMaxDip);
    assert(std::fabs(stick.x - ww::kRadialStickMaxDip) < 1e-3f);
    stick = ww::update_radial_stick(stick, -160.0f, 0.0f, ww::kRadialStickMaxDip);
    assert(stick.x < 0.0f);

    // Sub-window index wrapping.
    assert(ww::step_sub_index(0, 1, 0) == 0);
    assert(ww::step_sub_index(0, 1, 1) == 0);
    assert(ww::step_sub_index(0, -1, 3) == 2);
    assert(ww::step_sub_index(2, 1, 3) == 0);
}

void test_window_grouping() {
    ww::WheelItem a1;
    a1.hwnd = reinterpret_cast<HWND>(0x1);
    a1.app_name = L"VS Code";
    a1.window_title = L"main.cpp";
    a1.exe_path = L"C:\\Apps\\Code.exe";
    a1.group_key = L"c:\\apps\\code.exe";
    a1.is_active = true;

    ww::WheelItem b1;
    b1.hwnd = reinterpret_cast<HWND>(0x2);
    b1.app_name = L"Terminal";
    b1.window_title = L"PowerShell";
    b1.aumid = L"Microsoft.WindowsTerminal_8wekyb3d8bbwe!App";
    b1.group_key = L"aumid:microsoft.windowsterminal_8wekyb3d8bbwe!app";

    ww::WheelItem a2;
    a2.hwnd = reinterpret_cast<HWND>(0x3);
    a2.app_name = L"VS Code";
    a2.window_title = L"renderer.cpp";
    a2.exe_path = L"C:\\APPS\\CODE.EXE";
    a2.group_key = L"C:\\APPS\\CODE.EXE";

    const auto groups = ww::group_windows_by_app({a1, b1, a2});
    assert(groups.size() == 2);
    assert(groups[0].app_name == L"VS Code");
    assert(groups[0].windows.size() == 2);
    assert(groups[0].contains_active_window);
    assert(groups[0].windows[1].window_title == L"renderer.cpp");
    assert(groups[1].app_name == L"Terminal");
    assert(groups[1].windows.size() == 1);
    assert(!groups[1].contains_active_window);
}

void test_sound_synth() {
    const ww::SoundKind kinds[] = {
        ww::SoundKind::Tick,
        ww::SoundKind::Open,
        ww::SoundKind::Equip,
        ww::SoundKind::ModeSwitch,
        ww::SoundKind::Cancel,
    };

    for (ww::SoundKind kind : kinds) {
        const std::vector<int16_t> samples = ww::synthesize_sound(kind);
        assert(!samples.empty());
        assert(samples.back() == 0);

        int16_t peak = 0;
        for (int16_t s : samples) {
            const int16_t mag = s < 0 ? static_cast<int16_t>(-std::max<int>(s, -32767)) : s;
            if (mag > peak) {
                peak = mag;
            }
        }
        assert(peak > 3000);
        assert(peak <= 32767);
    }
}

void test_pinned_store() {
    std::vector<ww::PinnedApp> apps = {
        {L"Terminal", L"C:\\Windows\\System32\\cmd.exe", L""},
        {L"Code \"Insiders\"\\v2", L"C:\\Users\\test\\AppData\\Local\\Programs\\VS Code\\Code.exe", L""},
    };

    const std::string json = ww::serialize_pinned_json(apps);
    const std::vector<ww::PinnedApp> parsed = ww::parse_pinned_json(json);
    assert(parsed.size() == 2);
    assert(parsed[0].name == apps[0].name);
    assert(parsed[0].exe_path == apps[0].exe_path);
    assert(parsed[1].name == apps[1].name);
    assert(parsed[1].exe_path == apps[1].exe_path);

    // Case-insensitive pin checks & toggling.
    std::vector<ww::PinnedApp> mut = parsed;
    assert(ww::is_pinned(mut, L"c:\\windows\\system32\\CMD.EXE"));
    assert(!ww::toggle_pin(mut, {L"Terminal", L"c:\\windows\\system32\\CMD.EXE", L""}));
    assert(mut.size() == 1);
    assert(ww::toggle_pin(mut, {L"Notepad", L"C:\\Windows\\System32\\notepad.exe", L""}));
    assert(mut.size() == 2);
    assert(!ww::toggle_pin(mut, {L"Empty", L"", L""}));

    // Corrupt JSON fails safely.
    assert(ww::parse_pinned_json("{not valid").empty());
    assert(ww::parse_pinned_json("[]").empty());

    // Unicode \uXXXX + UTF-16 surrogate pairs + unknown nested fields + Store AUMID roundtrip.
    const std::string rich_json = R"([
        {"name": "Caf\u00e9 \uD83D\uDE80", "exe_path": "", "aumid": "Microsoft.WindowsTerminal_8wekyb3d8bbwe!App", "extra": {"nested": [1, true, "x"]}, "count": 42}
    ])";
    const auto rich = ww::parse_pinned_json(rich_json);
    assert(rich.size() == 1);
    assert(rich[0].name == L"Caf\u00e9 \U0001F680");
    assert(rich[0].exe_path.empty());
    assert(rich[0].aumid == L"Microsoft.WindowsTerminal_8wekyb3d8bbwe!App");
    assert(ww::is_pinned(rich, L"", L"microsoft.windowsterminal_8wekyb3d8bbwe!app"));

    const std::string rich_roundtrip = ww::serialize_pinned_json(rich);
    const auto rich_reloaded = ww::parse_pinned_json(rich_roundtrip);
    assert(rich_reloaded.size() == 1 && rich_reloaded[0].aumid == rich[0].aumid);

    std::vector<ww::PinnedApp> store_mut = rich_reloaded;
    assert(!ww::toggle_pin(store_mut, {L"Terminal", L"", L"MICROSOFT.WINDOWSTERMINAL_8WEKYB3D8BBWE!APP"}));
    assert(store_mut.empty());
    assert(!ww::toggle_pin(store_mut, {L"Empty", L"", L""}));

    // Roundtrip file write & read in temp folder.
    wchar_t temp_dir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp_dir);
    const std::wstring test_path = std::wstring(temp_dir) + L"weapon_wheel_test_pinned.json";
    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(test_path), ec);
    assert(ww::save_pinned_apps(test_path, mut));
    const std::vector<ww::PinnedApp> loaded = ww::load_pinned_apps(test_path);
    assert(loaded.size() == 2);
    assert(loaded[1].name == L"Notepad");
    std::filesystem::remove(std::filesystem::path(test_path), ec);
}

void test_installer_ops() {
    uint8_t valid_pe[64] = {};
    valid_pe[0] = 'M';
    valid_pe[1] = 'Z';
    assert(ww::installer::is_valid_pe_payload(valid_pe, sizeof(valid_pe)));

    assert(!ww::installer::is_valid_pe_payload(nullptr, 64));
    assert(!ww::installer::is_valid_pe_payload(valid_pe, 63));
    uint8_t bad_magic[64] = {'P', 'E'};
    assert(!ww::installer::is_valid_pe_payload(bad_magic, sizeof(bad_magic)));

    wchar_t temp_dir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp_dir);
    const std::wstring file_path = std::wstring(temp_dir) + L"alt_tab_wheel_test_payload.bin";
    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(file_path), ec);

    assert(ww::installer::write_bytes_atomic(file_path, valid_pe, sizeof(valid_pe)));
    valid_pe[4] = 0x42;
    assert(ww::installer::write_bytes_atomic(file_path, valid_pe, sizeof(valid_pe)));

    FILE* f = _wfopen(file_path.c_str(), L"rb");
    assert(f != nullptr);
    uint8_t read_back[64] = {};
    const size_t n = fread(read_back, 1, sizeof(read_back), f);
    fclose(f);
    assert(n == sizeof(read_back));
    assert(read_back[0] == 'M' && read_back[1] == 'Z' && read_back[4] == 0x42);
    std::filesystem::remove(std::filesystem::path(file_path), ec);

    // Uninstall safety rejects arbitrary directories and accepts default install dir.
    assert(ww::installer::is_safe_uninstall_dir(ww::installer::default_install_dir()));
    assert(!ww::installer::is_safe_uninstall_dir(L""));
    assert(!ww::installer::is_safe_uninstall_dir(L"C:\\"));
    assert(!ww::installer::is_safe_uninstall_dir(L"C:\\Users\\test\\Downloads"));
    assert(!ww::installer::is_safe_uninstall_dir(L"C:\\Users\\test\\Desktop"));
    assert(!ww::installer::is_safe_uninstall_dir(L"C:\\repo\\alt-tab-wheel\\build"));
}

}  // namespace

int main() {
    test_wheel_math();
    test_window_grouping();
    test_sound_synth();
    test_pinned_store();
    test_installer_ops();
    std::puts("ALL_CORE_TESTS_PASSED");
    return 0;
}
