#pragma once

#include "com_ptr.hpp"
#include "wheel_math.hpp"
#include "window_enum.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

namespace ww {

struct HubHitRects {
    D2D1_RECT_F apps_pill{};
    D2D1_RECT_F pinned_pill{};
    D2D1_RECT_F prev_arrow{};
    D2D1_RECT_F next_arrow{};
};

struct RenderFrameState {
    WheelMode mode = WheelMode::Apps;
    const std::vector<WheelGroup>* groups = nullptr;
    int page_index = 0;
    int total_pages = 1;
    int local_selected = -1;
    int total_groups = 0;
    bool selected_is_pinned = false;
    bool is_preview = false;
    bool stick_active = false;
    float stick_angle_rad = 0.0f;
    float open_progress = 1.0f;
    std::array<float, kSectorCount> hover_weights{};
};

class Renderer {
public:
    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool init(HWND hwnd, int width_px, int height_px, float dpi);
    bool resize(int width_px, int height_px, float dpi);
    bool recover_device();
    bool is_device_lost() const { return device_lost_; }
    void shutdown();

    void capture_monitor_backdrop(RECT monitor_rect);
    void clear_backdrop();
    void clear_icon_cache();

    HubHitRects render(const RenderFrameState& state);
    void present();
    const std::string& last_error() const { return last_error_; }

private:
    bool create_device_resources();
    bool create_swapchain_and_dcomp(HWND hwnd, int width_px, int height_px);
    bool create_target_bitmap();
    bool create_geometries();
    void create_text_formats();
    ID2D1SolidColorBrush* solid(const D2D1_COLOR_F& color);
    ID2D1Bitmap1* get_or_load_icon(const WheelGroup& group);
    void draw_monogram_badge(float cx, float cy, float size, const std::wstring& label, float alpha);

    HWND hwnd_ = nullptr;
    int width_px_ = 0;
    int height_px_ = 0;
    int backdrop_w_ = 0;
    int backdrop_h_ = 0;
    float dpi_ = 96.0f;
    bool device_lost_ = false;

    ComPtr<ID3D11Device> d3d_device_;
    ComPtr<IDXGIDevice> dxgi_device_;
    ComPtr<ID2D1Factory1> d2d_factory_;
    ComPtr<ID2D1Device> d2d_device_;
    ComPtr<ID2D1DeviceContext> d2d_context_;
    ComPtr<IDWriteFactory> dwrite_factory_;
    ComPtr<IDCompositionDevice> dcomp_device_;
    ComPtr<IDCompositionTarget> dcomp_target_;
    ComPtr<IDCompositionVisual> dcomp_visual_;
    ComPtr<IDXGISwapChain1> swap_chain_;
    ComPtr<ID2D1Bitmap1> target_bitmap_;
    ComPtr<ID2D1Bitmap1> backdrop_bitmap_;
    ComPtr<ID2D1Effect> saturation_effect_;
    ComPtr<ID2D1Effect> blur_effect_;
    ComPtr<ID2D1SolidColorBrush> solid_brush_;

    std::array<ComPtr<ID2D1PathGeometry>, kSectorCount> wedge_geometries_;
    std::array<ComPtr<ID2D1PathGeometry>, kSectorCount> sector_rim_arcs_;
    std::array<ComPtr<ID2D1PathGeometry>, kSectorCount> active_rim_arcs_;
    ComPtr<IDWriteTextFormat> title_format_;
    ComPtr<IDWriteTextFormat> subtitle_format_;
    ComPtr<IDWriteTextFormat> badge_format_;
    ComPtr<IDWriteTextFormat> mode_format_;
    ComPtr<IDWriteTextFormat> hint_format_;
    ComPtr<IDWriteTextFormat> monogram_format_;

    std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap1>> icon_cache_;
    std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap1>> transient_icons_;
    std::string last_error_;
};

}  // namespace ww
