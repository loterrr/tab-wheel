#include "renderer.hpp"

#include <d2d1effects.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>

namespace ww {

namespace {

D2D1_POINT_2F polar_point(float cx, float cy, float radius, float angle_rad) {
    return D2D1::Point2F(cx + std::cos(angle_rad) * radius, cy + std::sin(angle_rad) * radius);
}

ComPtr<ID2D1PathGeometry> build_annular_wedge(
    ID2D1Factory1* factory,
    float inner_r,
    float outer_r,
    float start_angle,
    float end_angle
) {
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(geo.put())) || !geo) {
        return geo;
    }

    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(sink.put())) || !sink) {
        geo.reset();
        return geo;
    }

    const D2D1_POINT_2F p_outer_start = polar_point(0.0f, 0.0f, outer_r, start_angle);
    const D2D1_POINT_2F p_outer_end = polar_point(0.0f, 0.0f, outer_r, end_angle);
    const D2D1_POINT_2F p_inner_end = polar_point(0.0f, 0.0f, inner_r, end_angle);
    const D2D1_POINT_2F p_inner_start = polar_point(0.0f, 0.0f, inner_r, start_angle);

    sink->BeginFigure(p_outer_start, D2D1_FIGURE_BEGIN_FILLED);
    sink->AddArc(D2D1::ArcSegment(
        p_outer_end,
        D2D1::SizeF(outer_r, outer_r),
        0.0f,
        D2D1_SWEEP_DIRECTION_CLOCKWISE,
        D2D1_ARC_SIZE_SMALL
    ));
    sink->AddLine(p_inner_end);
    sink->AddArc(D2D1::ArcSegment(
        p_inner_start,
        D2D1::SizeF(inner_r, inner_r),
        0.0f,
        D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
        D2D1_ARC_SIZE_SMALL
    ));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    return geo;
}

ComPtr<ID2D1PathGeometry> build_arc_stroke(
    ID2D1Factory1* factory,
    float radius,
    float start_angle,
    float end_angle
) {
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(geo.put())) || !geo) {
        return geo;
    }
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(sink.put())) || !sink) {
        geo.reset();
        return geo;
    }

    sink->BeginFigure(polar_point(0.0f, 0.0f, radius, start_angle), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(
        polar_point(0.0f, 0.0f, radius, end_angle),
        D2D1::SizeF(radius, radius),
        0.0f,
        D2D1_SWEEP_DIRECTION_CLOCKWISE,
        D2D1_ARC_SIZE_SMALL
    ));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    return geo;
}

void configure_ellipsized_format(IDWriteFactory* dw, IDWriteTextFormat* fmt) {
    if (!dw || !fmt) {
        return;
    }
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt, ellipsis.put())) && ellipsis) {
        DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt->SetTrimming(&trimming, ellipsis.get());
    }
}

}  // namespace

Renderer::~Renderer() {
    shutdown();
}

bool Renderer::init(HWND hwnd, int width_px, int height_px, float dpi) {
    shutdown();
    hwnd_ = hwnd;
    width_px_ = std::max(1, width_px);
    height_px_ = std::max(1, height_px);
    dpi_ = std::max(96.0f, dpi);
    device_lost_ = false;

    if (!create_device_resources()) {
        shutdown();
        return false;
    }
    if (!create_swapchain_and_dcomp(hwnd_, width_px_, height_px_)) {
        shutdown();
        return false;
    }
    if (!create_target_bitmap()) {
        shutdown();
        return false;
    }
    if (!create_geometries()) {
        shutdown();
        return false;
    }
    create_text_formats();
    return true;
}

bool Renderer::recover_device() {
    HWND hwnd = hwnd_;
    const int w = width_px_;
    const int h = height_px_;
    const float dpi = dpi_;
    device_lost_ = false;
    if (hwnd == nullptr) {
        return false;
    }
    return init(hwnd, w, h, dpi);
}

bool Renderer::create_device_resources() {
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
        d3d_device_.put(), nullptr, nullptr
    );
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
            d3d_device_.put(), nullptr, nullptr
        );
    }
    if (FAILED(hr) || !d3d_device_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "D3D11CreateDevice failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }

    if (FAILED(hr = d3d_device_->QueryInterface(IID_PPV_ARGS(dxgi_device_.put()))) || !dxgi_device_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "QI IDXGIDevice failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }

    D2D1_FACTORY_OPTIONS opts = {};
    if (FAILED(hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory1),
            &opts,
            d2d_factory_.put_void())) || !d2d_factory_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "D2D1CreateFactory failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }

    if (FAILED(hr = d2d_factory_->CreateDevice(dxgi_device_.get(), d2d_device_.put())) || !d2d_device_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "D2D CreateDevice failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }

    if (FAILED(hr = d2d_device_->CreateDeviceContext(
            D2D1_DEVICE_CONTEXT_OPTIONS_NONE, d2d_context_.put())) || !d2d_context_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "D2D CreateDeviceContext failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }

    if (FAILED(hr = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite_factory_.put()))) || !dwrite_factory_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "DWriteCreateFactory failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }

    d2d_context_->CreateEffect(CLSID_D2D1Saturation, saturation_effect_.put());
    d2d_context_->CreateEffect(CLSID_D2D1GaussianBlur, blur_effect_.put());
    if (FAILED(hr = d2d_context_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), solid_brush_.put())) ||
        !solid_brush_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "CreateSolidColorBrush failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }
    return true;
}

bool Renderer::create_swapchain_and_dcomp(HWND hwnd, int width_px, int height_px) {
    HRESULT hr = S_OK;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(hr = dxgi_device_->GetAdapter(adapter.put())) || !adapter) {
        char buf[64];
        snprintf(buf, sizeof(buf), "GetAdapter failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }
    ComPtr<IDXGIFactory2> dxgi_factory;
    if (FAILED(hr = adapter->GetParent(IID_PPV_ARGS(dxgi_factory.put()))) || !dxgi_factory) {
        char buf[64];
        snprintf(buf, sizeof(buf), "GetParent IDXGIFactory2 failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 scd = {};
    scd.Width = static_cast<UINT>(width_px);
    scd.Height = static_cast<UINT>(height_px);
    scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.Scaling = DXGI_SCALING_STRETCH;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    if (FAILED(hr = dxgi_factory->CreateSwapChainForComposition(
            d3d_device_.get(), &scd, nullptr, swap_chain_.put())) || !swap_chain_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "CreateSwapChainForComposition failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }

    if (FAILED(hr = DCompositionCreateDevice(
            dxgi_device_.get(),
            __uuidof(IDCompositionDevice),
            dcomp_device_.put_void())) || !dcomp_device_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "DCompositionCreateDevice failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }

    if (FAILED(hr = dcomp_device_->CreateTargetForHwnd(hwnd, TRUE, dcomp_target_.put())) || !dcomp_target_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "CreateTargetForHwnd failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }
    if (FAILED(hr = dcomp_device_->CreateVisual(dcomp_visual_.put())) || !dcomp_visual_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "CreateVisual failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }
    if (FAILED(hr = dcomp_visual_->SetContent(swap_chain_.get()))) {
        char buf[64];
        snprintf(buf, sizeof(buf), "SetContent failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }
    if (FAILED(hr = dcomp_target_->SetRoot(dcomp_visual_.get()))) {
        char buf[64];
        snprintf(buf, sizeof(buf), "SetRoot failed hr=0x%08lX", static_cast<unsigned long>(hr));
        last_error_ = buf;
        return false;
    }
    dcomp_device_->Commit();
    return true;
}

bool Renderer::create_target_bitmap() {
    if (!swap_chain_ || !d2d_context_) {
        return false;
    }
    ComPtr<IDXGISurface> backbuffer;
    if (FAILED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(backbuffer.put()))) || !backbuffer) {
        return false;
    }

    D2D1_BITMAP_PROPERTIES1 props = {};
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.dpiX = dpi_;
    props.dpiY = dpi_;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;

    if (FAILED(d2d_context_->CreateBitmapFromDxgiSurface(
            backbuffer.get(), &props, target_bitmap_.put())) || !target_bitmap_) {
        last_error_ = "CreateBitmapFromDxgiSurface failed";
        return false;
    }
    d2d_context_->SetDpi(dpi_, dpi_);
    d2d_context_->SetTarget(target_bitmap_.get());
    return true;
}

bool Renderer::create_geometries() {
    const float sector_step = kTwoPi / static_cast<float>(kSectorCount);
    for (int i = 0; i < kSectorCount; ++i) {
        const float center = sector_center_angle_rad(i);
        const float start = center - sector_step * 0.5f;
        const float end = center + sector_step * 0.5f;
        wedge_geometries_[static_cast<size_t>(i)] =
            build_annular_wedge(d2d_factory_.get(), kInnerRadiusDip, kOuterRadiusDip, start, end);
        sector_rim_arcs_[static_cast<size_t>(i)] =
            build_arc_stroke(d2d_factory_.get(), kOuterRadiusDip - 0.8f, start, end);
        active_rim_arcs_[static_cast<size_t>(i)] = build_arc_stroke(
            d2d_factory_.get(),
            kOuterRadiusDip + 1.5f,
            center - sector_step * 0.36f,
            center + sector_step * 0.36f
        );
        if (!wedge_geometries_[static_cast<size_t>(i)] ||
            !sector_rim_arcs_[static_cast<size_t>(i)] ||
            !active_rim_arcs_[static_cast<size_t>(i)]) {
            last_error_ = "build_annular_wedge failed";
            return false;
        }
    }
    return true;
}

void Renderer::create_text_formats() {
    if (!dwrite_factory_) {
        return;
    }
    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 16.5f, L"", title_format_.put());
    configure_ellipsized_format(dwrite_factory_.get(), title_format_.get());

    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 11.2f, L"", subtitle_format_.put());
    configure_ellipsized_format(dwrite_factory_.get(), subtitle_format_.get());

    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"", badge_format_.put());
    configure_ellipsized_format(dwrite_factory_.get(), badge_format_.get());

    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 9.5f, L"", mode_format_.put());
    configure_ellipsized_format(dwrite_factory_.get(), mode_format_.get());

    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 9.0f, L"", hint_format_.put());
    configure_ellipsized_format(dwrite_factory_.get(), hint_format_.get());

    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"", monogram_format_.put());
    configure_ellipsized_format(dwrite_factory_.get(), monogram_format_.get());
}

bool Renderer::resize(int width_px, int height_px, float dpi) {
    const int w = std::max(1, width_px);
    const int h = std::max(1, height_px);
    const float next_dpi = std::max(96.0f, dpi);
    if (w == width_px_ && h == height_px_ && std::fabs(next_dpi - dpi_) < 0.01f) {
        return true;
    }

    dpi_ = next_dpi;
    if (!swap_chain_ || !d2d_context_) {
        return false;
    }

    if (w != width_px_ || h != height_px_) {
        d2d_context_->SetTarget(nullptr);
        target_bitmap_.reset();
        if (FAILED(swap_chain_->ResizeBuffers(
                2, static_cast<UINT>(w), static_cast<UINT>(h), DXGI_FORMAT_B8G8R8A8_UNORM, 0))) {
            return false;
        }
        width_px_ = w;
        height_px_ = h;
        if (!create_target_bitmap()) {
            return false;
        }
    } else {
        d2d_context_->SetTarget(nullptr);
        target_bitmap_.reset();
        if (!create_target_bitmap()) {
            return false;
        }
    }
    if (dcomp_device_) {
        dcomp_device_->Commit();
    }

    return true;
}

void Renderer::shutdown() {
    clear_icon_cache();
    clear_backdrop();
    title_format_.reset();
    subtitle_format_.reset();
    badge_format_.reset();
    mode_format_.reset();
    hint_format_.reset();
    monogram_format_.reset();
    for (auto& g : wedge_geometries_) {
        g.reset();
    }
    for (auto& g : sector_rim_arcs_) {
        g.reset();
    }
    for (auto& g : active_rim_arcs_) {
        g.reset();
    }
    solid_brush_.reset();
    saturation_effect_.reset();
    blur_effect_.reset();
    target_bitmap_.reset();
    if (d2d_context_) {
        d2d_context_->SetTarget(nullptr);
    }
    dcomp_visual_.reset();
    dcomp_target_.reset();
    dcomp_device_.reset();
    swap_chain_.reset();
    dwrite_factory_.reset();
    d2d_context_.reset();
    d2d_device_.reset();
    d2d_factory_.reset();
    dxgi_device_.reset();
    d3d_device_.reset();
    hwnd_ = nullptr;
}

void Renderer::clear_backdrop() {
    backdrop_bitmap_.reset();
    backdrop_w_ = 0;
    backdrop_h_ = 0;
    transient_icons_.clear();
    if (icon_cache_.size() > 128) {
        icon_cache_.clear();
    }
}

void Renderer::clear_icon_cache() {
    icon_cache_.clear();
    transient_icons_.clear();
}

void Renderer::capture_monitor_backdrop(RECT monitor_rect) {
    clear_backdrop();
    if (!d2d_context_) {
        return;
    }

    const int full_w = std::max(1, static_cast<int>(monitor_rect.right - monitor_rect.left));
    const int full_h = std::max(1, static_cast<int>(monitor_rect.bottom - monitor_rect.top));
    const int w = std::max(1, full_w / 2);
    const int h = std::max(1, full_h / 2);

    HDC screen_dc = GetDC(nullptr);
    if (screen_dc == nullptr) {
        return;
    }
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    if (mem_dc == nullptr) {
        ReleaseDC(nullptr, screen_dc);
        return;
    }

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (dib == nullptr || bits == nullptr) {
        DeleteDC(mem_dc);
        ReleaseDC(nullptr, screen_dc);
        return;
    }

    HGDIOBJ old = SelectObject(mem_dc, dib);
    SetStretchBltMode(mem_dc, COLORONCOLOR);
    const BOOL blt_ok = StretchBlt(
        mem_dc, 0, 0, w, h,
        screen_dc, monitor_rect.left, monitor_rect.top, full_w, full_h,
        SRCCOPY
    );
    SelectObject(mem_dc, old);

    if (blt_ok) {
        auto* bytes = static_cast<uint8_t*>(bits);
        const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
        for (size_t i = 3; i < total; i += 4) {
            bytes[i] = 255;
        }

        D2D1_BITMAP_PROPERTIES1 src_props = {};
        src_props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        src_props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        src_props.dpiX = 96.0f;
        src_props.dpiY = 96.0f;

        ComPtr<ID2D1Bitmap1> raw_bitmap;
        if (SUCCEEDED(d2d_context_->CreateBitmap(
                D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)),
                bits,
                static_cast<UINT32>(w * 4),
                &src_props,
                raw_bitmap.put())) && raw_bitmap) {
            D2D1_BITMAP_PROPERTIES1 dst_props = src_props;
            dst_props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;

            if (SUCCEEDED(d2d_context_->CreateBitmap(
                    D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)),
                    nullptr,
                    0,
                    &dst_props,
                    backdrop_bitmap_.put())) && backdrop_bitmap_) {
                if (saturation_effect_ && blur_effect_) {
                    // Render desaturated + half-res blurred desktop at 1:1 pixels with identity transform.
                    saturation_effect_->SetInput(0, raw_bitmap.get());
                    saturation_effect_->SetValue(static_cast<UINT32>(0), 0.08f);
                    blur_effect_->SetInputEffect(0, saturation_effect_.get());
                    blur_effect_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 4.0f);
                    blur_effect_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);

                    d2d_context_->SetTarget(backdrop_bitmap_.get());
                    d2d_context_->SetDpi(96.0f, 96.0f);
                    d2d_context_->SetTransform(D2D1::Matrix3x2F::Identity());
                    d2d_context_->BeginDraw();
                    d2d_context_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
                    d2d_context_->DrawImage(blur_effect_.get());
                    d2d_context_->EndDraw();
                    d2d_context_->SetTarget(target_bitmap_.get());
                    d2d_context_->SetDpi(dpi_, dpi_);
                } else {
                    backdrop_bitmap_ = std::move(raw_bitmap);
                }
                backdrop_w_ = w;
                backdrop_h_ = h;
            }
        }
    }

    DeleteObject(dib);
    DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
}

ID2D1SolidColorBrush* Renderer::solid(const D2D1_COLOR_F& color) {
    if (solid_brush_) {
        solid_brush_->SetColor(color);
    }
    return solid_brush_.get();
}

ID2D1Bitmap1* Renderer::get_or_load_icon(const WheelGroup& group) {
    if (group.icon_key.empty() || !d2d_context_) {
        return nullptr;
    }

    const bool is_transient = (group.icon_key.rfind(L"hwnd:", 0) == 0);
    auto& cache = is_transient ? transient_icons_ : icon_cache_;
    auto it = cache.find(group.icon_key);
    if (it != cache.end()) {
        return it->second.get();
    }

    HWND target_hwnd = nullptr;
    if (!group.windows.empty()) {
        const int idx = std::clamp(group.active_sub_index, 0, static_cast<int>(group.windows.size()) - 1);
        target_hwnd = group.windows[static_cast<size_t>(idx)].hwnd;
    }

    const IconPixels px = extract_item_icon(target_hwnd, group.exe_path, group.aumid, 96);
    if (px.width <= 0 || px.height <= 0 || px.bgra.empty()) {
        return nullptr;
    }

    ComPtr<ID2D1Bitmap1> bmp;
    D2D1_BITMAP_PROPERTIES1 props = {};
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.dpiX = dpi_;
    props.dpiY = dpi_;
    if (FAILED(d2d_context_->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(px.width), static_cast<UINT32>(px.height)),
            px.bgra.data(),
            static_cast<UINT32>(px.width * 4),
            &props,
            bmp.put())) || !bmp) {
        return nullptr;
    }

    auto it_inserted = cache.emplace(group.icon_key, std::move(bmp));
    return it_inserted.first->second.get();
}

void Renderer::draw_monogram_badge(float cx, float cy, float size, const std::wstring& label, float alpha) {
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(cx - size * 0.5f, cy - size * 0.5f, cx + size * 0.5f, cy + size * 0.5f),
        9.0f, 9.0f
    );
    d2d_context_->FillRoundedRectangle(rr, solid(D2D1::ColorF(0.18f, 0.24f, 0.34f, 0.92f * alpha)));

    wchar_t letter[2] = {L'?', L'\0'};
    if (!label.empty()) {
        letter[0] = static_cast<wchar_t>(std::towupper(label[0]));
    }
    if (monogram_format_) {
        d2d_context_->DrawTextW(
            letter, 1, monogram_format_.get(), rr.rect,
            solid(D2D1::ColorF(0.95f, 0.97f, 1.0f, 0.95f * alpha))
        );
    }
}

HubHitRects Renderer::render(const RenderFrameState& state) {
    HubHitRects hits;
    if (!d2d_context_ || !target_bitmap_) {
        return hits;
    }

    const D2D1_SIZE_F rt_size = d2d_context_->GetSize();
    const float w_dip = rt_size.width;
    const float h_dip = rt_size.height;
    const float cx = w_dip * 0.5f;
    const float cy = h_dip * 0.5f;

    const float eased = ease_out_cubic(state.open_progress);
    const float wheel_scale = 0.91f + 0.09f * eased;
    const float alpha = std::clamp(state.open_progress, 0.0f, 1.0f);

    d2d_context_->BeginDraw();
    d2d_context_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2d_context_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // Draw grayed blurred screen backdrop plus dark radial vignette.
    if (backdrop_bitmap_) {
        const D2D1_RECT_F full_rect = D2D1::RectF(0.0f, 0.0f, w_dip, h_dip);
        const D2D1_RECT_F src_rect = D2D1::RectF(
            0.0f, 0.0f, static_cast<float>(backdrop_w_), static_cast<float>(backdrop_h_));
        d2d_context_->DrawBitmap(
            backdrop_bitmap_.get(),
            full_rect,
            alpha,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
            (backdrop_w_ > 0 && backdrop_h_ > 0) ? &src_rect : nullptr
        );
    } else {
        d2d_context_->FillRectangle(
            D2D1::RectF(0.0f, 0.0f, w_dip, h_dip),
            solid(D2D1::ColorF(0.03f, 0.04f, 0.06f, 0.72f * alpha))
        );
    }

    {
        D2D1_GRADIENT_STOP stops[2] = {
            {0.0f, D2D1::ColorF(0.024f, 0.031f, 0.047f, 0.44f * alpha)},
            {1.0f, D2D1::ColorF(0.012f, 0.016f, 0.027f, 0.78f * alpha)}
        };
        ComPtr<ID2D1GradientStopCollection> stop_col;
        d2d_context_->CreateGradientStopCollection(stops, 2, stop_col.put());
        if (stop_col) {
            ComPtr<ID2D1RadialGradientBrush> vig;
            const float vig_r = std::max(w_dip, h_dip) * 0.65f;
            d2d_context_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), vig_r, vig_r),
                stop_col.get(),
                vig.put()
            );
            if (vig) {
                d2d_context_->FillRectangle(D2D1::RectF(0.0f, 0.0f, w_dip, h_dip), vig.get());
            }
        }
    }

    // Transform coordinate system to wheel center with animated open scale.
    const D2D1::Matrix3x2F wheel_xform =
        D2D1::Matrix3x2F::Scale(wheel_scale, wheel_scale, D2D1::Point2F(0.0f, 0.0f)) *
        D2D1::Matrix3x2F::Translation(cx, cy);
    d2d_context_->SetTransform(wheel_xform);

    // Subtle soft ambient shadow behind outer ring.
    {
        D2D1_GRADIENT_STOP stops[2] = {
            {0.82f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.42f * alpha)},
            {1.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)}
        };
        ComPtr<ID2D1GradientStopCollection> col;
        d2d_context_->CreateGradientStopCollection(stops, 2, col.put());
        if (col) {
            ComPtr<ID2D1RadialGradientBrush> halo;
            d2d_context_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(
                    D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), kOuterRadiusDip + 34.0f, kOuterRadiusDip + 34.0f),
                col.get(),
                halo.put()
            );
            if (halo) {
                d2d_context_->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(0, 0), kOuterRadiusDip + 34.0f, kOuterRadiusDip + 34.0f),
                    halo.get()
                );
            }
        }
    }

    const auto slice = page_slice(state.total_groups, state.page_index);
    const std::vector<WheelGroup>* groups = state.groups;
    const float sector_step = kTwoPi / static_cast<float>(kSectorCount);

    const D2D1_COLOR_F base_wedge_col = D2D1::ColorF(0.055f, 0.063f, 0.088f, 0.88f * alpha);
    const D2D1_COLOR_F divider_col = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.11f * alpha);
    const D2D1_COLOR_F outer_rim_col = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f * alpha);
    const D2D1_COLOR_F active_glow_col = D2D1::ColorF(0.25f, 0.61f, 1.0f, 0.34f * alpha);
    const D2D1_COLOR_F active_arc_col = D2D1::ColorF(0.28f, 0.64f, 1.0f, 0.96f * alpha);
    const D2D1_COLOR_F white_text_col = D2D1::ColorF(0.96f, 0.97f, 1.0f, 0.96f * alpha);
    const D2D1_COLOR_F muted_text_col = D2D1::ColorF(0.76f, 0.81f, 0.88f, 0.68f * alpha);
    const D2D1_COLOR_F subtle_text_col = D2D1::ColorF(0.76f, 0.81f, 0.88f, 0.44f * alpha);
    const D2D1_COLOR_F sub_badge_bg_col = D2D1::ColorF(0.08f, 0.11f, 0.16f, 0.82f * alpha);
    const D2D1_COLOR_F sub_badge_fg_col = D2D1::ColorF(0.60f, 0.83f, 1.0f, 0.96f * alpha);

    // Render all 8 sector wedges.
    for (int i = 0; i < kSectorCount; ++i) {
        ID2D1PathGeometry* geo = wedge_geometries_[static_cast<size_t>(i)].get();
        if (!geo) {
            continue;
        }
        d2d_context_->FillGeometry(geo, solid(base_wedge_col));

        const float hw = std::clamp(state.hover_weights[static_cast<size_t>(i)], 0.0f, 1.0f);
        if (hw > 0.005f && i < slice.count) {
            D2D1_GRADIENT_STOP stops[2] = {
                {kInnerRadiusDip / kOuterRadiusDip, D2D1::ColorF(0.27f, 0.52f, 0.80f, 0.35f * hw * alpha)},
                {1.0f, D2D1::ColorF(0.53f, 0.76f, 0.97f, 0.82f * hw * alpha)}
            };
            ComPtr<ID2D1GradientStopCollection> col;
            d2d_context_->CreateGradientStopCollection(stops, 2, col.put());
            if (col) {
                ComPtr<ID2D1RadialGradientBrush> sel_brush;
                d2d_context_->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(
                        D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), kOuterRadiusDip, kOuterRadiusDip),
                    col.get(),
                    sel_brush.put()
                );
                if (sel_brush) {
                    d2d_context_->FillGeometry(geo, sel_brush.get());
                }
            }

            ID2D1PathGeometry* sel_arc = sector_rim_arcs_[static_cast<size_t>(i)].get();
            if (sel_arc != nullptr) {
                d2d_context_->DrawGeometry(
                    sel_arc, solid(D2D1::ColorF(0.76f, 0.89f, 1.0f, 0.92f * hw * alpha)), 2.2f);
            }
        }
    }

    // Draw crisp radial sector dividers and outer/inner ring borders.
    ID2D1SolidColorBrush* div_brush = solid(divider_col);
    for (int i = 0; i < kSectorCount; ++i) {
        const float edge_ang = sector_center_angle_rad(i) - sector_step * 0.5f;
        d2d_context_->DrawLine(
            polar_point(0, 0, kInnerRadiusDip, edge_ang),
            polar_point(0, 0, kOuterRadiusDip, edge_ang),
            div_brush,
            1.0f
        );
    }
    d2d_context_->DrawEllipse(
        D2D1::Ellipse(D2D1::Point2F(0, 0), kOuterRadiusDip, kOuterRadiusDip),
        solid(outer_rim_col),
        1.2f
    );

    // Draw currently active window blue indicator arc + sector icons & slot/stack labels.
    for (int i = 0; i < slice.count; ++i) {
        const int global_idx = slice.start + i;
        if (groups == nullptr || global_idx < 0 || global_idx >= static_cast<int>(groups->size())) {
            continue;
        }
        const WheelGroup& grp = (*groups)[static_cast<size_t>(global_idx)];
        const float center_ang = sector_center_angle_rad(i);

        if (grp.contains_active_window) {
            ID2D1PathGeometry* arc = active_rim_arcs_[static_cast<size_t>(i)].get();
            if (arc != nullptr) {
                d2d_context_->DrawGeometry(arc, solid(active_glow_col), 6.5f);
                d2d_context_->DrawGeometry(arc, solid(active_arc_col), 2.6f);
            }
        }

        const float hw = std::clamp(state.hover_weights[static_cast<size_t>(i)], 0.0f, 1.0f);
        const float icon_size = 38.0f + 5.5f * hw;
        const D2D1_POINT_2F icon_pt = polar_point(0.0f, 0.0f, 151.0f, center_ang);
        const D2D1_RECT_F icon_rect = D2D1::RectF(
            icon_pt.x - icon_size * 0.5f,
            icon_pt.y - icon_size * 0.5f,
            icon_pt.x + icon_size * 0.5f,
            icon_pt.y + icon_size * 0.5f
        );

        ID2D1Bitmap1* bmp = get_or_load_icon(grp);
        if (bmp != nullptr) {
            d2d_context_->DrawBitmap(bmp, icon_rect, (0.86f + 0.14f * hw) * alpha);
        } else {
            draw_monogram_badge(icon_pt.x, icon_pt.y, icon_size, grp.app_name, alpha);
        }

        // Show sub-window stack count when an app has multiple open windows, else show slot N/M.
        const int win_count = static_cast<int>(grp.windows.size());
        wchar_t count_buf[32] = {};
        if (win_count > 1) {
            const int sub = std::clamp(grp.active_sub_index, 0, win_count - 1);
            swprintf(count_buf, std::size(count_buf), L"%d/%d", sub + 1, win_count);
        } else {
            swprintf(count_buf, std::size(count_buf), L"%d/%d", global_idx + 1, std::max(1, state.total_groups));
        }

        const D2D1_POINT_2F label_pt = polar_point(0.0f, 0.0f, 187.0f, center_ang);
        const D2D1_RECT_F label_rect = D2D1::RectF(
            label_pt.x - 24.0f, label_pt.y - 9.0f, label_pt.x + 24.0f, label_pt.y + 9.0f
        );
        if (win_count > 1) {
            const D2D1_ROUNDED_RECT badge_pill = D2D1::RoundedRect(
                D2D1::RectF(label_pt.x - 16.0f, label_pt.y - 7.5f, label_pt.x + 16.0f, label_pt.y + 7.5f),
                6.0f, 6.0f
            );
            d2d_context_->FillRoundedRectangle(badge_pill, solid(sub_badge_bg_col));
        }
        if (badge_format_) {
            const D2D1_COLOR_F label_col = (win_count > 1)
                ? sub_badge_fg_col
                : ((i == state.local_selected) ? white_text_col : muted_text_col);
            d2d_context_->DrawTextW(
                count_buf, static_cast<UINT32>(wcslen(count_buf)),
                badge_format_.get(), label_rect, solid(label_col)
            );
        }
    }

    // Center hub circle & metadata.
    {
        const D2D1_ELLIPSE hub_ellipse = D2D1::Ellipse(D2D1::Point2F(0, 0), kInnerRadiusDip, kInnerRadiusDip);
        d2d_context_->FillEllipse(hub_ellipse, solid(D2D1::ColorF(0.042f, 0.049f, 0.068f, 0.94f * alpha)));
        d2d_context_->DrawEllipse(hub_ellipse, solid(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f * alpha)), 1.2f);

        if (state.stick_active) {
            const float half_arc = 8.0f * kPi / 180.0f;
            auto stick_arc = build_arc_stroke(
                d2d_factory_.get(),
                kInnerRadiusDip + 1.5f,
                state.stick_angle_rad - half_arc,
                state.stick_angle_rad + half_arc
            );
            if (stick_arc) {
                d2d_context_->DrawGeometry(stick_arc.get(), solid(sub_badge_fg_col), 2.5f);
            }
        }
    }

    std::wstring center_title = state.mode == WheelMode::Apps ? L"No Open Windows" : L"No Pinned Apps";
    std::wstring center_sub = state.mode == WheelMode::Apps
        ? L"Switch to PINNED or open an app"
        : L"Press P on any app to pin";

    const int global_sel = (state.local_selected >= 0 && state.local_selected < slice.count)
        ? (slice.start + state.local_selected)
        : -1;
    int selected_sub_count = 0;
    int selected_sub_idx = 0;
    bool selected_running = false;
    if (groups != nullptr && global_sel >= 0 && global_sel < static_cast<int>(groups->size())) {
        const WheelGroup& sel_grp = (*groups)[static_cast<size_t>(global_sel)];
        center_title = sel_grp.app_name;
        selected_sub_count = static_cast<int>(sel_grp.windows.size());
        if (selected_sub_count > 0) {
            selected_sub_idx = std::clamp(sel_grp.active_sub_index, 0, selected_sub_count - 1);
            const WheelItem& active_win = sel_grp.windows[static_cast<size_t>(selected_sub_idx)];
            center_sub = !active_win.window_title.empty() ? active_win.window_title : L"Running";
            selected_running = active_win.is_running;
        } else {
            center_sub = L"Launch pinned app";
        }
    }

    if (title_format_) {
        const D2D1_RECT_F title_rect = D2D1::RectF(-86.0f, -34.0f, 86.0f, -8.0f);
        d2d_context_->DrawTextW(
            center_title.c_str(), static_cast<UINT32>(center_title.size()),
            title_format_.get(), title_rect, solid(white_text_col)
        );
    }
    if (subtitle_format_) {
        const D2D1_RECT_F sub_rect = D2D1::RectF(-86.0f, -6.0f, 86.0f, 16.0f);
        d2d_context_->DrawTextW(
            center_sub.c_str(), static_cast<UINT32>(center_sub.size()),
            subtitle_format_.get(), sub_rect, solid(muted_text_col)
        );
    }

    // Mode toggle pills: "<  APPS  |  PINNED  >"
    {
        const float pill_top = 34.0f;
        const float pill_bottom = 52.0f;
        const D2D1_RECT_F apps_local = D2D1::RectF(-46.0f, pill_top, -2.0f, pill_bottom);
        const D2D1_RECT_F pinned_local = D2D1::RectF(2.0f, pill_top, 52.0f, pill_bottom);
        const D2D1_RECT_F prev_local = D2D1::RectF(-66.0f, pill_top, -48.0f, pill_bottom);
        const D2D1_RECT_F next_local = D2D1::RectF(54.0f, pill_top, 72.0f, pill_bottom);

        d2d_context_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(-48.0f, pill_top - 1.0f, 54.0f, pill_bottom + 1.0f), 9.0f, 9.0f),
            solid(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.06f * alpha))
        );
        d2d_context_->FillRoundedRectangle(
            D2D1::RoundedRect(state.mode == WheelMode::Apps ? apps_local : pinned_local, 8.0f, 8.0f),
            solid(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f * alpha))
        );

        if (mode_format_) {
            d2d_context_->DrawTextW(L"\u25C2", 1, mode_format_.get(), prev_local, solid(subtle_text_col));
            d2d_context_->DrawTextW(
                L"APPS", 4, mode_format_.get(), apps_local,
                solid(state.mode == WheelMode::Apps ? white_text_col : muted_text_col)
            );
            d2d_context_->DrawTextW(
                L"PINNED", 6, mode_format_.get(), pinned_local,
                solid(state.mode == WheelMode::Pinned ? white_text_col : muted_text_col)
            );
            d2d_context_->DrawTextW(L"\u25B8", 1, mode_format_.get(), next_local, solid(subtle_text_col));
        }

        // Return screen-space DIP hit rects matching the fully-opened wheel center.
        auto to_screen_dip = [cx, cy](D2D1_RECT_F r) {
            return D2D1::RectF(cx + r.left, cy + r.top, cx + r.right, cy + r.bottom);
        };
        hits.apps_pill = to_screen_dip(apps_local);
        hits.pinned_pill = to_screen_dip(pinned_local);
        hits.prev_arrow = to_screen_dip(prev_local);
        hits.next_arrow = to_screen_dip(next_local);
    }

    // Subtle footer hint for sub-window cycling, pin/unpin, or quick close/minimize.
    if (hint_format_) {
        std::wstring hint;
        const wchar_t* pin_lbl = state.selected_is_pinned ? L"P: Unpin" : L"P: Pin";
        if (global_sel < 0) {
            hint = state.is_preview ? L"Esc: Close" : L"Q/E: Mode";
        } else if (selected_sub_count > 1) {
            wchar_t buf[64] = {};
            swprintf(buf, std::size(buf), L"A/D: %d/%d  \u2022  %s  \u2022  X: Close",
                     selected_sub_idx + 1, selected_sub_count, pin_lbl);
            hint = buf;
        } else if (selected_running) {
            wchar_t buf[64] = {};
            swprintf(buf, std::size(buf), L"%s  \u2022  X: Close  \u2022  M: Min", pin_lbl);
            hint = buf;
        } else if (state.total_pages > 1) {
            wchar_t pg[64] = {};
            swprintf(pg, std::size(pg), L"Pg %d/%d  \u2022  %s", state.page_index + 1, state.total_pages, pin_lbl);
            hint = pg;
        } else {
            hint = pin_lbl;
        }
        const D2D1_RECT_F hint_rect = D2D1::RectF(-82.0f, 60.0f, 82.0f, 76.0f);
        d2d_context_->DrawTextW(
            hint.c_str(), static_cast<UINT32>(hint.size()),
            hint_format_.get(), hint_rect, solid(subtle_text_col)
        );
    }

    d2d_context_->SetTransform(D2D1::Matrix3x2F::Identity());
    const HRESULT hr = d2d_context_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        device_lost_ = true;
    }
    return hits;
}

void Renderer::present() {
    if (swap_chain_) {
        const HRESULT hr = swap_chain_->Present(1, 0);
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            device_lost_ = true;
        }
    }
}

}  // namespace ww
