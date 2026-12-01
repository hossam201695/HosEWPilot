#include "d2d_renderer.h"
#include <dwmapi.h>

namespace hp {

static inline D2D1_COLOR_F rgba(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

ThemeColors get_theme_colors(ThemeKind kind) {
    ThemeColors t{};
    if (kind == ThemeKind::CleanLight) {
        t.bgWindow           = rgba(245, 247, 250);
        t.bgSidebar          = rgba(236, 240, 245);
        t.bgToolbar          = rgba(250, 251, 253);
        t.bgPane             = rgba(255, 255, 255);
        t.bgPaneInactive     = rgba(248, 249, 252);
        t.bgRowAlt           = rgba(246, 248, 251);
        t.bgHover            = rgba(226, 236, 249);
        t.bgSelected         = rgba(206, 227, 255);
        t.bgSelectedInactive = rgba(224, 232, 242);
        t.bgInput            = rgba(255, 255, 255);
        t.bgCard             = rgba(243, 245, 249);
        t.bgOverlay          = rgba(255, 255, 255, 0.98f);
        t.border             = rgba(214, 220, 229);
        t.borderFocus        = rgba(38, 122, 235);
        t.accent             = rgba(30, 114, 230);
        t.accentSoft         = rgba(30, 114, 230, 0.14f);
        t.textPrimary        = rgba(24, 28, 36);
        t.textSecondary      = rgba(84, 94, 108);
        t.textMuted          = rgba(132, 142, 156);
        t.textFolder         = rgba(18, 24, 34);
        t.textMatch          = rgba(210, 95, 0);
        t.success            = rgba(24, 154, 86);
        t.warning            = rgba(216, 134, 12);
        t.danger             = rgba(214, 56, 62);
        t.cloudColor         = rgba(36, 134, 230);
    } else if (kind == ThemeKind::MidnightBlue) {
        t.bgWindow           = rgba(13, 18, 28);
        t.bgSidebar          = rgba(16, 22, 34);
        t.bgToolbar          = rgba(19, 26, 40);
        t.bgPane             = rgba(15, 21, 32);
        t.bgPaneInactive     = rgba(12, 17, 26);
        t.bgRowAlt           = rgba(19, 26, 39);
        t.bgHover            = rgba(30, 44, 68);
        t.bgSelected         = rgba(34, 72, 126);
        t.bgSelectedInactive = rgba(28, 42, 66);
        t.bgInput            = rgba(11, 16, 24);
        t.bgCard             = rgba(21, 30, 46);
        t.bgOverlay          = rgba(18, 26, 40, 0.98f);
        t.border             = rgba(38, 52, 76);
        t.borderFocus        = rgba(78, 164, 255);
        t.accent             = rgba(68, 154, 255);
        t.accentSoft         = rgba(68, 154, 255, 0.20f);
        t.textPrimary        = rgba(232, 238, 248);
        t.textSecondary      = rgba(154, 169, 192);
        t.textMuted          = rgba(102, 118, 142);
        t.textFolder         = rgba(242, 246, 255);
        t.textMatch          = rgba(255, 200, 74);
        t.success            = rgba(62, 210, 130);
        t.warning            = rgba(246, 184, 60);
        t.danger             = rgba(242, 86, 92);
        t.cloudColor         = rgba(92, 182, 255);
    } else {
        // ObsidianDark (Voidstar-inspired ultra-clean dark)
        t.bgWindow           = rgba(18, 19, 22);
        t.bgSidebar          = rgba(22, 23, 27);
        t.bgToolbar          = rgba(25, 27, 32);
        t.bgPane             = rgba(20, 21, 25);
        t.bgPaneInactive     = rgba(17, 18, 21);
        t.bgRowAlt           = rgba(24, 25, 30);
        t.bgHover            = rgba(38, 41, 49);
        t.bgSelected         = rgba(36, 78, 134);
        t.bgSelectedInactive = rgba(36, 44, 56);
        t.bgInput            = rgba(15, 16, 19);
        t.bgCard             = rgba(28, 30, 36);
        t.bgOverlay          = rgba(24, 26, 31, 0.98f);
        t.border             = rgba(46, 49, 58);
        t.borderFocus        = rgba(72, 158, 255);
        t.accent             = rgba(64, 152, 255);
        t.accentSoft         = rgba(64, 152, 255, 0.18f);
        t.textPrimary        = rgba(235, 237, 242);
        t.textSecondary      = rgba(158, 164, 178);
        t.textMuted          = rgba(108, 114, 128);
        t.textFolder         = rgba(245, 247, 252);
        t.textMatch          = rgba(255, 196, 68);
        t.success            = rgba(64, 208, 128);
        t.warning            = rgba(245, 180, 56);
        t.danger             = rgba(240, 84, 90);
        t.cloudColor         = rgba(90, 180, 255);
    }
    return t;
}

bool D2DRenderer::init(HWND hwnd, const AppConfig& cfg) {
    hwnd_ = hwnd;
    lastCfg_ = cfg;
    theme_ = get_theme_colors(cfg.theme);
    dpi_ = (float)GetDpiForWindow(hwnd);
    if (dpi_ < 72.0f) dpi_ = 96.0f;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    widthPx_ = std::max<uint32_t>(1, (uint32_t)(rc.right - rc.left));
    heightPx_ = std::max<uint32_t>(1, (uint32_t)(rc.bottom - rc.top));
    widthDip_ = widthPx_ * 96.0f / dpi_;
    heightDip_ = heightPx_ * 96.0f / dpi_;

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts, (void**)d2dFactory_.GetAddressOf()))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dwrite_.GetAddressOf()))) {
        return false;
    }
    recreate_text_formats(cfg);
    return create_device_resources();
}

void D2DRenderer::shutdown() {
    clear_layout_cache();
    targetBitmap_.Reset();
    solidBrush_.Reset();
    highlightBrush_.Reset();
    d2dCtx_.Reset();
    d2dDevice_.Reset();
    swapChain_.Reset();
    d3dCtx_.Reset();
    d3dDevice_.Reset();
    fmtUi_.Reset();
    fmtUiBold_.Reset();
    fmtSmall_.Reset();
    fmtTitle_.Reset();
    fmtMono_.Reset();
    ellipsisSignUi_.Reset();
    ellipsisSignSmall_.Reset();
    ellipsisSignBold_.Reset();
    dwrite_.Reset();
    d2dFactory_.Reset();
}

bool D2DRenderer::create_device_resources() {
    targetBitmap_.Reset();
    solidBrush_.Reset();
    highlightBrush_.Reset();
    d2dCtx_.Reset();
    d2dDevice_.Reset();
    swapChain_.Reset();
    d3dCtx_.Reset();
    d3dDevice_.Reset();

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL chosen{};
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
        &d3dDevice_, &chosen, &d3dCtx_
    );
    if (FAILED(hr)) {
        // Fallback to WARP software GPU so app NEVER fails to start on headless/RDP GPUs
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            &d3dDevice_, &chosen, &d3dCtx_
        );
        if (FAILED(hr)) return false;
    }

    ComPtr<IDXGIDevice> dxgiDev;
    if (FAILED(d3dDevice_.As(&dxgiDev))) return false;
    if (FAILED(d2dFactory_->CreateDevice(dxgiDev.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dCtx_))) return false;

    d2dCtx_->SetDpi(dpi_, dpi_);
    d2dCtx_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    d2dCtx_->CreateSolidColorBrush(theme_.textPrimary, &solidBrush_);
    d2dCtx_->CreateSolidColorBrush(theme_.textMatch, &highlightBrush_);

    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(dxgiDev->GetAdapter(&adapter))) return false;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) return false;

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = widthPx_;
    scd.Height = heightPx_;
    scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.Scaling = DXGI_SCALING_NONE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    hr = dxgiFactory->CreateSwapChainForHwnd(d3dDevice_.Get(), hwnd_, &scd, nullptr, nullptr, &swapChain_);
    if (FAILED(hr)) {
        scd.Scaling = DXGI_SCALING_STRETCH;
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        hr = dxgiFactory->CreateSwapChainForHwnd(d3dDevice_.Get(), hwnd_, &scd, nullptr, nullptr, &swapChain_);
        if (FAILED(hr)) return false;
    }

    return create_swapchain_bitmap();
}

bool D2DRenderer::create_swapchain_bitmap() {
    targetBitmap_.Reset();
    d2dCtx_->SetTarget(nullptr);

    ComPtr<IDXGISurface> surface;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        dpi_, dpi_
    );
    if (FAILED(d2dCtx_->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &targetBitmap_))) return false;
    d2dCtx_->SetTarget(targetBitmap_.Get());
    d2dCtx_->SetDpi(dpi_, dpi_);
    return true;
}

void D2DRenderer::clear_layout_cache() {
    layoutMap_.clear();
    layoutLru_.clear();
}

void D2DRenderer::recreate_text_formats(const AppConfig& cfg) {
    if (!dwrite_) return;
    clear_layout_cache();
    float sz = std::clamp(cfg.fontSize, 10.0f, 24.0f);
    const wchar_t* uiFont = cfg.uiFont.empty() ? L"Segoe UI" : cfg.uiFont.c_str();
    const wchar_t* monoFont = cfg.monoFont.empty() ? L"Cascadia Mono" : cfg.monoFont.c_str();

    dwrite_->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sz, L"", &fmtUi_);
    dwrite_->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sz, L"", &fmtUiBold_);
    dwrite_->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sz - 1.5f, L"", &fmtSmall_);
    dwrite_->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sz + 2.5f, L"", &fmtTitle_);
    dwrite_->CreateTextFormat(monoFont, nullptr, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sz - 0.5f, L"", &fmtMono_);

    auto setupSingleLine = [&](ComPtr<IDWriteTextFormat>& f, ComPtr<IDWriteInlineObject>& ell) {
        if (!f) return;
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        dwrite_->CreateEllipsisTrimmingSign(f.Get(), &ell);
    };
    setupSingleLine(fmtUi_, ellipsisSignUi_);
    setupSingleLine(fmtUiBold_, ellipsisSignBold_);
    setupSingleLine(fmtSmall_, ellipsisSignSmall_);
    if (fmtTitle_) {
        fmtTitle_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fmtTitle_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (fmtMono_) {
        fmtMono_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fmtMono_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
}

void D2DRenderer::apply_config(const AppConfig& cfg) {
    lastCfg_ = cfg;
    theme_ = get_theme_colors(cfg.theme);
    recreate_text_formats(cfg);
    if (hwnd_) {
        BOOL dark = (cfg.theme != ThemeKind::CleanLight) ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    }
}

void D2DRenderer::resize(uint32_t width, uint32_t height, float dpi) {
    if (width == 0 || height == 0) return;
    widthPx_ = width;
    heightPx_ = height;
    if (dpi >= 72.0f) dpi_ = dpi;
    widthDip_ = widthPx_ * 96.0f / dpi_;
    heightDip_ = heightPx_ * 96.0f / dpi_;

    if (!swapChain_ || !d2dCtx_) return;
    targetBitmap_.Reset();
    d2dCtx_->SetTarget(nullptr);
    HRESULT hr = swapChain_->ResizeBuffers(0, widthPx_, heightPx_, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) {
        create_device_resources();
        return;
    }
    create_swapchain_bitmap();
}

bool D2DRenderer::begin_frame() {
    if (!d2dCtx_ || !targetBitmap_) {
        if (!create_device_resources()) return false;
    }
    d2dCtx_->BeginDraw();
    d2dCtx_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dCtx_->Clear(theme_.bgWindow);
    return true;
}

void D2DRenderer::end_frame() {
    if (!d2dCtx_ || !swapChain_) return;
    HRESULT hr = d2dCtx_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        create_device_resources();
        return;
    }
    // SyncInterval=0 on DWM-composited FLIP_DISCARD swapchain: zero tearing + zero 16.6ms VSync stall!
    hr = swapChain_->Present(0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        create_device_resources();
    }
}

ID2D1SolidColorBrush* D2DRenderer::brush(const D2D1_COLOR_F& c) {
    solidBrush_->SetColor(c);
    return solidBrush_.Get();
}

void D2DRenderer::fill_rect(const RectF& r, const D2D1_COLOR_F& c) {
    d2dCtx_->FillRectangle(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), brush(c));
}

void D2DRenderer::fill_rounded_rect(const RectF& r, float rad, const D2D1_COLOR_F& c) {
    d2dCtx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), rad, rad), brush(c));
}

void D2DRenderer::stroke_rect(const RectF& r, const D2D1_COLOR_F& c, float w) {
    d2dCtx_->DrawRectangle(D2D1::RectF(r.x + 0.5f, r.y + 0.5f, r.right() - 0.5f, r.bottom() - 0.5f), brush(c), w);
}

void D2DRenderer::stroke_rounded_rect(const RectF& r, float rad, const D2D1_COLOR_F& c, float w) {
    d2dCtx_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.x + 0.5f, r.y + 0.5f, r.right() - 0.5f, r.bottom() - 0.5f), rad, rad), brush(c), w);
}

void D2DRenderer::draw_line(float x0, float y0, float x1, float y1, const D2D1_COLOR_F& c, float w) {
    d2dCtx_->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush(c), w);
}

void D2DRenderer::fill_circle(float cx, float cy, float rad, const D2D1_COLOR_F& c) {
    d2dCtx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), brush(c));
}

void D2DRenderer::stroke_circle(float cx, float cy, float rad, const D2D1_COLOR_F& c, float w) {
    d2dCtx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), brush(c), w);
}

void D2DRenderer::fill_curved_tab(const RectF& r, float topRad, float flareRad, const D2D1_COLOR_F& fill, const D2D1_COLOR_F& stroke, bool drawStroke) {
    if (!d2dFactory_ || !d2dCtx_ || r.w < 8.0f || r.h < 6.0f) return;
    float tr = std::min(topRad, std::min(r.w * 0.4f, r.h * 0.45f));
    float fr = std::min(flareRad, std::min(r.w * 0.25f, r.h * 0.45f));
    float x0 = r.x, x1 = r.right();
    float y0 = r.y, y1 = r.bottom();

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(d2dFactory_->CreatePathGeometry(&geo)) || !geo) {
        fill_rounded_rect(r, tr, fill);
        return;
    }
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return;

    // Smooth FilePilot/Chrome-style tab with concave bottom flares sweeping smoothly into the toolbar
    sink->BeginFigure(D2D1::Point2F(x0 - fr, y1), D2D1_FIGURE_BEGIN_FILLED);
    // Left concave bottom fillet -> left vertical edge
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(x0, y1), D2D1::Point2F(x0, y1 - fr)));
    sink->AddLine(D2D1::Point2F(x0, y0 + tr));
    // Top-left smooth convex corner
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(x0, y0), D2D1::Point2F(x0 + tr, y0)));
    // Top horizontal edge
    sink->AddLine(D2D1::Point2F(x1 - tr, y0));
    // Top-right smooth convex corner
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(x1, y0), D2D1::Point2F(x1, y0 + tr)));
    // Right vertical edge -> right concave bottom fillet
    sink->AddLine(D2D1::Point2F(x1, y1 - fr));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(x1, y1), D2D1::Point2F(x1 + fr, y1)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();

    d2dCtx_->FillGeometry(geo.Get(), brush(fill));
    if (drawStroke) {
        // Stroke only the open top & sides path so the bottom fuses seamlessly with the toolbar!
        ComPtr<ID2D1PathGeometry> edgeGeo;
        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&edgeGeo)) && edgeGeo) {
            ComPtr<ID2D1GeometrySink> es;
            if (SUCCEEDED(edgeGeo->Open(&es)) && es) {
                es->BeginFigure(D2D1::Point2F(x0 - fr, y1 - 0.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                es->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(x0 + 0.5f, y1 - 0.5f), D2D1::Point2F(x0 + 0.5f, y1 - fr)));
                es->AddLine(D2D1::Point2F(x0 + 0.5f, y0 + tr));
                es->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(x0 + 0.5f, y0 + 0.5f), D2D1::Point2F(x0 + tr, y0 + 0.5f)));
                es->AddLine(D2D1::Point2F(x1 - tr, y0 + 0.5f));
                es->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(x1 - 0.5f, y0 + 0.5f), D2D1::Point2F(x1 - 0.5f, y0 + tr)));
                es->AddLine(D2D1::Point2F(x1 - 0.5f, y1 - fr));
                es->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(x1 - 0.5f, y1 - 0.5f), D2D1::Point2F(x1 + fr, y1 - 0.5f)));
                es->EndFigure(D2D1_FIGURE_END_OPEN);
                es->Close();
                d2dCtx_->DrawGeometry(edgeGeo.Get(), brush(stroke), 1.0f);
            }
        }
    }
}

void D2DRenderer::fill_top_rounded_rect(const RectF& r, float rad, const D2D1_COLOR_F& fill, const D2D1_COLOR_F& stroke) {
    fill_rounded_rect(r, rad, fill);
    stroke_rounded_rect(r, rad, stroke, 1.0f);
}

void D2DRenderer::push_clip(const RectF& r) {
    d2dCtx_->PushAxisAlignedClip(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
}

void D2DRenderer::pop_clip() {
    d2dCtx_->PopAxisAlignedClip();
}

void D2DRenderer::draw_text(
    std::wstring_view text,
    const RectF& rect,
    const D2D1_COLOR_F& color,
    IDWriteTextFormat* fmt,
    DWRITE_TEXT_ALIGNMENT hAlign,
    DWRITE_PARAGRAPH_ALIGNMENT vAlign,
    bool ellipsis
) {
    if (text.empty() || rect.w <= 1.0f || rect.h <= 1.0f) return;
    if (!fmt) fmt = fmtUi_.Get();
    if (!fmt) return;

    // Quantize width to 2px buckets for ultra-high LRU cache hit rate during scrolling/resizing
    int wb = std::max(2, ((int)rect.w + 1) & ~1);
    int hb = std::max(2, ((int)rect.h + 1) & ~1);
    uint8_t flags = (uint8_t)(((uint8_t)hAlign & 0x3) | (((uint8_t)vAlign & 0x3) << 2) | (ellipsis ? 0x10 : 0));

    IDWriteTextLayout* rawLayout = nullptr;
    if (text.size() <= 240) {
        LayoutKey key{ std::wstring(text), (uintptr_t)fmt, wb, hb, flags };
        auto it = layoutMap_.find(key);
        if (it != layoutMap_.end()) {
            layoutLru_.splice(layoutLru_.begin(), layoutLru_, it->second);
            rawLayout = it->second->second.Get();
        } else {
            ComPtr<IDWriteTextLayout> layout;
            if (FAILED(dwrite_->CreateTextLayout(text.data(), (UINT32)text.size(), fmt, (float)wb, (float)hb, &layout)) || !layout) return;
            layout->SetTextAlignment(hAlign);
            layout->SetParagraphAlignment(vAlign);
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            layout->SetReadingDirection(DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);
            if (ellipsis) {
                DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
                IDWriteInlineObject* sign = ellipsisSignUi_.Get();
                if (fmt == fmtSmall_.Get()) sign = ellipsisSignSmall_.Get();
                else if (fmt == fmtUiBold_.Get()) sign = ellipsisSignBold_.Get();
                layout->SetTrimming(&trim, sign);
            }
            rawLayout = layout.Get();
            layoutLru_.emplace_front(std::move(key), std::move(layout));
            layoutMap_[layoutLru_.front().first] = layoutLru_.begin();
            while (layoutMap_.size() > kMaxCachedLayouts) {
                layoutMap_.erase(layoutLru_.back().first);
                layoutLru_.pop_back();
            }
        }
        d2dCtx_->DrawTextLayout(D2D1::Point2F(rect.x, rect.y), rawLayout, brush(color), D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        return;
    }

    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.data(), (UINT32)text.size(), fmt, rect.w, rect.h, &layout)) || !layout) return;
    layout->SetTextAlignment(hAlign);
    layout->SetParagraphAlignment(vAlign);
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    layout->SetReadingDirection(DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);
    if (ellipsis) {
        DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        IDWriteInlineObject* sign = ellipsisSignUi_.Get();
        if (fmt == fmtSmall_.Get()) sign = ellipsisSignSmall_.Get();
        else if (fmt == fmtUiBold_.Get()) sign = ellipsisSignBold_.Get();
        layout->SetTrimming(&trim, sign);
    }
    d2dCtx_->DrawTextLayout(D2D1::Point2F(rect.x, rect.y), layout.Get(), brush(color), D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void D2DRenderer::draw_text_highlighted(
    std::wstring_view text,
    const RectF& rect,
    const D2D1_COLOR_F& baseColor,
    const D2D1_COLOR_F& matchColor,
    const std::vector<uint32_t>& matchIndices,
    IDWriteTextFormat* fmt
) {
    if (text.empty() || rect.w <= 1.0f || rect.h <= 1.0f) return;
    if (matchIndices.empty()) {
        draw_text(text, rect, baseColor, fmt, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        return;
    }
    if (!fmt) fmt = fmtUi_.Get();
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.data(), (UINT32)text.size(), fmt, rect.w, rect.h, &layout)) || !layout) return;

    layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    layout->SetReadingDirection(DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);

    DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
    layout->SetTrimming(&trim, ellipsisSignUi_.Get());

    highlightBrush_->SetColor(matchColor);
    // Group adjacent indices into runs for speed and apply DirectWrite drawing effect without breaking Arabic shaping!
    size_t i = 0;
    while (i < matchIndices.size()) {
        uint32_t start = matchIndices[i];
        uint32_t len = 1;
        while (i + 1 < matchIndices.size() && matchIndices[i + 1] == start + len) {
            ++len;
            ++i;
        }
        DWRITE_TEXT_RANGE range{ start, len };
        layout->SetDrawingEffect(highlightBrush_.Get(), range);
        layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
        ++i;
    }

    d2dCtx_->DrawTextLayout(D2D1::Point2F(rect.x, rect.y), layout.Get(), brush(baseColor), D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

float D2DRenderer::measure_text_width(std::wstring_view text, IDWriteTextFormat* fmt) {
    if (text.empty() || !dwrite_) return 0.0f;
    if (!fmt) fmt = fmtUi_.Get();
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.data(), (UINT32)text.size(), fmt, 10000.0f, 100.0f, &layout)) || !layout) return 0.0f;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

float D2DRenderer::draw_text_wrapped(
    std::wstring_view text,
    float x, float y, float maxW, float maxH,
    const D2D1_COLOR_F& color,
    IDWriteTextFormat* fmt,
    bool rtlBase
) {
    if (maxW <= 4.0f || !dwrite_) return 18.0f;
    if (text.empty()) return 18.0f;
    if (!fmt) fmt = fmtUi_.Get();
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.data(), (UINT32)text.size(), fmt, maxW, std::max(18.0f, maxH), &layout)) || !layout) return 18.0f;
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    layout->SetReadingDirection(rtlBase ? DWRITE_READING_DIRECTION_RIGHT_TO_LEFT : DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);
    layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    d2dCtx_->DrawTextLayout(D2D1::Point2F(x, y), layout.Get(), brush(color), D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    return std::max(18.0f, std::ceil(m.height) + 2.0f);
}

ComPtr<ID2D1Bitmap1> D2DRenderer::create_bitmap(const BgraImage& img) {
    if (!img.valid() || !d2dCtx_) return nullptr;
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f
    );
    ComPtr<ID2D1Bitmap1> bmp;
    d2dCtx_->CreateBitmap(D2D1::SizeU(img.width, img.height), img.pixels.data(), img.width * 4, &bp, &bmp);
    return bmp;
}

void D2DRenderer::draw_bitmap(ID2D1Bitmap1* bmp, const RectF& dst, float opacity, bool keepAspect, bool highQuality) {
    if (!bmp || !d2dCtx_) return;
    D2D1_SIZE_F sz = bmp->GetSize();
    if (sz.width <= 0 || sz.height <= 0) return;

    D2D1_RECT_F target = D2D1::RectF(dst.x, dst.y, dst.right(), dst.bottom());
    if (keepAspect) {
        float scale = std::min(dst.w / sz.width, dst.h / sz.height);
        float dw = sz.width * scale;
        float dh = sz.height * scale;
        float dx = dst.x + (dst.w - dw) * 0.5f;
        float dy = dst.y + (dst.h - dh) * 0.5f;
        target = D2D1::RectF(dx, dy, dx + dw, dy + dh);
    }
    D2D1_INTERPOLATION_MODE mode = highQuality ? D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC : D2D1_INTERPOLATION_MODE_LINEAR;
    d2dCtx_->DrawBitmap(bmp, target, opacity, mode);
}

void D2DRenderer::draw_bitmap_cover(ID2D1Bitmap1* bmp, const RectF& dst, float opacity) {
    if (!bmp || !d2dCtx_ || dst.w <= 1.0f || dst.h <= 1.0f) return;
    D2D1_SIZE_F sz = bmp->GetSize();
    if (sz.width <= 0 || sz.height <= 0) return;

    float scale = std::max(dst.w / sz.width, dst.h / sz.height);
    float dw = sz.width * scale;
    float dh = sz.height * scale;
    float dx = dst.x + (dst.w - dw) * 0.5f;
    float dy = dst.y + (dst.h - dh) * 0.5f;
    push_clip(dst);
    d2dCtx_->DrawBitmap(bmp, D2D1::RectF(dx, dy, dx + dw, dy + dh), opacity, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    pop_clip();
}

D2D1_COLOR_F D2DRenderer::storage_bar_color(StorageBarStyle style, float usedRatio) const {
    if (style == StorageBarStyle::DynamicHealth) {
        if (usedRatio > 0.90f) return theme_.danger;
        if (usedRatio > 0.75f) return theme_.warning;
        return theme_.accent;
    }
    if (style == StorageBarStyle::Emerald) {
        return (usedRatio > 0.92f) ? theme_.danger : theme_.success;
    }
    if (style == StorageBarStyle::Violet) {
        return (usedRatio > 0.92f) ? theme_.danger : D2D1::ColorF(0.56f, 0.36f, 0.96f, 1.0f);
    }
    // FilePilotCyan (matches Images 3, 4, 5!)
    return (usedRatio > 0.94f) ? theme_.danger : D2D1::ColorF(0.04f, 0.54f, 0.78f, 1.0f);
}

float D2DRenderer::card_radius(CardShape shape, float baseRad) const {
    if (shape == CardShape::Sharp) return 2.0f;
    if (shape == CardShape::Pill) return baseRad + 5.0f;
    return baseRad;
}

void D2DRenderer::draw_styled_drive_icon(const RectF& r, IconStyle style, bool isSsd, bool isSystemDrive, float usedRatio) {
    float s = std::min(r.w, r.h);
    RectF sq{ r.x + (r.w - s) * 0.5f, r.y + (r.h - s) * 0.5f, s, s };

    if (style == IconStyle::MinimalistFlat) {
        RectF body{ sq.x + s * 0.08f, sq.y + s * 0.28f, s * 0.84f, s * 0.44f };
        stroke_rounded_rect(body, std::max(2.0f, s * 0.08f), theme_.textSecondary, std::max(1.3f, s * 0.045f));
        fill_circle(body.x + body.w * 0.20f, body.y + body.h * 0.50f, std::max(1.5f, s * 0.055f), isSsd ? theme_.accent : theme_.warning);
        draw_line(body.x + body.w * 0.42f, body.y + body.h * 0.50f, body.right() - body.w * 0.14f, body.y + body.h * 0.50f, theme_.textMuted, std::max(1.2f, s * 0.035f));
        return;
    }

    if (style == IconStyle::NeonGlass) {
        RectF body{ sq.x + s * 0.06f, sq.y + s * 0.20f, s * 0.88f, s * 0.58f };
        D2D1_COLOR_F neon = isSystemDrive ? D2D1::ColorF(0.10f, 0.76f, 1.0f, 1.0f) : (isSsd ? D2D1::ColorF(0.18f, 0.90f, 0.62f, 1.0f) : D2D1::ColorF(0.70f, 0.44f, 1.0f, 1.0f));
        fill_rounded_rect(body, std::max(3.0f, s * 0.12f), D2D1::ColorF(neon.r * 0.16f, neon.g * 0.18f, neon.b * 0.24f, 0.85f));
        stroke_rounded_rect(body, std::max(3.0f, s * 0.12f), neon, std::max(1.3f, s * 0.032f));
        // Inner activity LED + usage strip
        fill_circle(body.x + body.w * 0.18f, body.y + body.h * 0.36f, std::max(1.8f, s * 0.05f), neon);
        if (s >= 32.0f) {
            RectF strip{ body.x + body.w * 0.12f, body.bottom() - body.h * 0.28f, body.w * 0.76f, std::max(3.0f, s * 0.065f) };
            fill_rounded_rect(strip, strip.h * 0.5f, D2D1::ColorF(1, 1, 1, 0.12f));
            fill_rounded_rect({ strip.x, strip.y, std::max(3.0f, strip.w * std::clamp(usedRatio, 0.05f, 1.0f)), strip.h }, strip.h * 0.5f, neon);
        }
        return;
    }

    if (style == IconStyle::RetroClassic) {
        RectF body{ sq.x + s * 0.08f, sq.y + s * 0.24f, s * 0.84f, s * 0.52f };
        fill_rect(body, D2D1::ColorF(0.76f, 0.78f, 0.80f, 1.0f));
        stroke_rect(body, D2D1::ColorF(0.28f, 0.30f, 0.34f, 1.0f), std::max(1.2f, s * 0.03f));
        RectF bezel{ body.x + body.w * 0.06f, body.bottom() - body.h * 0.36f, body.w * 0.88f, body.h * 0.28f };
        fill_rect(bezel, D2D1::ColorF(0.22f, 0.24f, 0.28f, 1.0f));
        fill_rect({ bezel.x + bezel.w * 0.08f, bezel.y + bezel.h * 0.30f, bezel.w * 0.14f, bezel.h * 0.40f }, D2D1::ColorF(0.20f, 0.92f, 0.32f, 1.0f));
        if (isSystemDrive && s >= 24.0f) {
            float ws = s * 0.16f;
            fill_rect({ body.x + s * 0.06f, body.y + s * 0.05f, ws, ws }, D2D1::ColorF(0.06f, 0.56f, 0.94f, 1.0f));
        }
        return;
    }

    // Modern3D (high-DPI metallic 3D silver drive with glowing green LED & optional Windows badge — infinite crisp zoom!)
    if (!d2dFactory_ || !d2dCtx_) { draw_drive_glyph(sq, isSsd, theme_.accent); return; }
    float x0 = sq.x + s * 0.05f, x1 = sq.right() - s * 0.05f;
    float yTop = sq.y + s * 0.26f, yMid = sq.y + s * 0.52f, yBot = sq.y + s * 0.78f;
    float slant = s * 0.11f;

    // Top brushed silver trapezoid deck
    ComPtr<ID2D1PathGeometry> topGeo;
    if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&topGeo)) && topGeo) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(topGeo->Open(&sink)) && sink) {
            sink->BeginFigure(D2D1::Point2F(x0 + slant, yTop), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(x1 - slant, yTop));
            sink->AddLine(D2D1::Point2F(x1, yMid));
            sink->AddLine(D2D1::Point2F(x0, yMid));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            d2dCtx_->FillGeometry(topGeo.Get(), brush(D2D1::ColorF(0.84f, 0.86f, 0.89f, 1.0f)));
        }
    }
    // Front dark metallic faceplate
    RectF face{ x0, yMid - 1.0f, x1 - x0, yBot - yMid + 1.0f };
    fill_rounded_rect(face, std::max(2.0f, s * 0.045f), D2D1::ColorF(0.24f, 0.26f, 0.29f, 1.0f));
    stroke_rounded_rect(face, std::max(2.0f, s * 0.045f), D2D1::ColorF(0.55f, 0.58f, 0.62f, 0.6f), 1.0f);
    // Glowing green LED indicator
    float ledR = std::max(1.8f, s * 0.042f);
    float ledX = face.x + face.w * 0.18f, ledY = face.y + face.h * 0.52f;
    fill_circle(ledX, ledY, ledR * 1.6f, D2D1::ColorF(0.18f, 0.92f, 0.36f, 0.32f));
    fill_circle(ledX, ledY, ledR, isSsd ? D2D1::ColorF(0.24f, 0.96f, 0.42f, 1.0f) : D2D1::ColorF(0.96f, 0.72f, 0.20f, 1.0f));
    // Optional Windows 4-pane system badge on C:
    if (isSystemDrive && s >= 20.0f) {
        float bs = s * 0.28f;
        float bx = sq.x + s * 0.04f, by = sq.y + s * 0.06f;
        float g = std::max(1.0f, bs * 0.10f);
        float p = (bs - g) * 0.5f;
        D2D1_COLOR_F wb = D2D1::ColorF(0.06f, 0.56f, 0.95f, 1.0f);
        fill_rect({ bx, by, p, p }, wb);
        fill_rect({ bx + p + g, by, p, p }, wb);
        fill_rect({ bx, by + p + g, p, p }, wb);
        fill_rect({ bx + p + g, by + p + g, p, p }, wb);
    }
}

void D2DRenderer::draw_styled_folder_icon(const RectF& r, IconStyle style, bool active) {
    if (style == IconStyle::MinimalistFlat) {
        draw_icon_folder_outline(r, active ? theme_.accent : theme_.textSecondary);
    } else if (style == IconStyle::NeonGlass) {
        D2D1_COLOR_F nc = active ? theme_.accent : D2D1::ColorF(0.22f, 0.78f, 1.0f, 1.0f);
        draw_folder_glyph(r, D2D1::ColorF(nc.r, nc.g, nc.b, 0.25f));
        draw_icon_folder_outline(r, nc);
    } else if (style == IconStyle::RetroClassic) {
        draw_folder_glyph(r, active ? theme_.accent : D2D1::ColorF(0.92f, 0.78f, 0.36f, 1.0f));
        draw_icon_folder_outline(r, D2D1::ColorF(0.45f, 0.34f, 0.10f, 0.85f));
    } else {
        draw_folder_glyph(r, active ? theme_.accent : D2D1::ColorF(0.95f, 0.76f, 0.28f, 1.0f));
    }
}

void D2DRenderer::draw_chevron(float cx, float cy, float sz, int dir, const D2D1_COLOR_F& c) {
    auto* b = brush(c);
    float s = sz * 0.5f;
    if (dir == 0) { // Right >
        d2dCtx_->DrawLine(D2D1::Point2F(cx - s * 0.5f, cy - s), D2D1::Point2F(cx + s * 0.5f, cy), b, 1.5f);
        d2dCtx_->DrawLine(D2D1::Point2F(cx + s * 0.5f, cy), D2D1::Point2F(cx - s * 0.5f, cy + s), b, 1.5f);
    } else if (dir == 1) { // Down v
        d2dCtx_->DrawLine(D2D1::Point2F(cx - s, cy - s * 0.4f), D2D1::Point2F(cx, cy + s * 0.6f), b, 1.5f);
        d2dCtx_->DrawLine(D2D1::Point2F(cx, cy + s * 0.6f), D2D1::Point2F(cx + s, cy - s * 0.4f), b, 1.5f);
    } else if (dir == 2) { // Left <
        d2dCtx_->DrawLine(D2D1::Point2F(cx + s * 0.5f, cy - s), D2D1::Point2F(cx - s * 0.5f, cy), b, 1.5f);
        d2dCtx_->DrawLine(D2D1::Point2F(cx - s * 0.5f, cy), D2D1::Point2F(cx + s * 0.5f, cy + s), b, 1.5f);
    } else { // Up ^
        d2dCtx_->DrawLine(D2D1::Point2F(cx - s, cy + s * 0.4f), D2D1::Point2F(cx, cy - s * 0.6f), b, 1.5f);
        d2dCtx_->DrawLine(D2D1::Point2F(cx, cy - s * 0.6f), D2D1::Point2F(cx + s, cy + s * 0.4f), b, 1.5f);
    }
}

void D2DRenderer::draw_cloud_badge(const RectF& r, CloudStatus status) {
    if (status == CloudStatus::None) return;
    float cx = r.x + r.w * 0.5f;
    float cy = r.y + r.h * 0.5f;
    if (status == CloudStatus::CloudOnly) {
        auto* b = brush(theme_.cloudColor);
        d2dCtx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 2.0f, cy + 1.0f), 3.5f, 2.8f), b, 1.2f);
        d2dCtx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.5f, cy + 1.2f), 2.8f, 2.4f), b, 1.2f);
    } else if (status == CloudStatus::AlwaysAvailable) {
        d2dCtx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 4.5f, 4.5f), brush(theme_.success));
    } else if (status == CloudStatus::LocallyAvailable) {
        d2dCtx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 4.5f, 4.5f), brush(theme_.success), 1.3f);
    }
}

void D2DRenderer::draw_git_badge(const RectF& r, GitStatus status) {
    if (status == GitStatus::None) return;
    const wchar_t* ch = L"";
    D2D1_COLOR_F col = theme_.warning;
    switch (status) {
    case GitStatus::Modified:  ch = L"M"; col = theme_.warning; break;
    case GitStatus::Added:     ch = L"A"; col = theme_.success; break;
    case GitStatus::Untracked: ch = L"?"; col = theme_.accent;  break;
    case GitStatus::Deleted:   ch = L"D"; col = theme_.danger;  break;
    case GitStatus::Renamed:   ch = L"R"; col = theme_.accent;  break;
    case GitStatus::Conflict:  ch = L"!"; col = theme_.danger;  break;
    default: return;
    }
    D2D1_COLOR_F bg = col;
    bg.a = 0.20f;
    fill_rounded_rect(r, 3.0f, bg);
    draw_text(ch, r, col, fmtSmall_.Get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
}

void D2DRenderer::draw_size_bar(const RectF& r, float ratio, bool isFolder) {
    if (ratio <= 0.005f || r.w < 12.0f) return;
    ratio = std::clamp(ratio, 0.03f, 1.0f);
    float bw = r.w * ratio;
    D2D1_COLOR_F col = isFolder ? theme_.accent : theme_.success;
    col.a = (lastCfg_.theme == ThemeKind::CleanLight) ? 0.16f : 0.18f;
    RectF bar{ r.right() - bw, r.y + 3.0f, bw, std::max(4.0f, r.h - 6.0f) };
    fill_rounded_rect(bar, 3.0f, col);
}

void D2DRenderer::draw_folder_glyph(const RectF& r, const D2D1_COLOR_F& c) {
    RectF tab{ r.x + 1, r.y + 2, r.w * 0.44f, r.h * 0.25f };
    RectF body{ r.x + 1, r.y + r.h * 0.28f, r.w - 2, r.h * 0.62f };
    fill_rounded_rect(tab, 2.0f, c);
    fill_rounded_rect(body, 2.5f, c);
}

void D2DRenderer::draw_file_glyph(const RectF& r, const D2D1_COLOR_F& c) {
    RectF page{ r.x + r.w * 0.16f, r.y + 1.0f, r.w * 0.68f, r.h - 2.0f };
    stroke_rounded_rect(page, 2.0f, c, 1.3f);
    draw_line(page.x + 3.0f, page.y + page.h * 0.40f, page.right() - 3.0f, page.y + page.h * 0.40f, c, 1.0f);
    draw_line(page.x + 3.0f, page.y + page.h * 0.62f, page.right() - 4.0f, page.y + page.h * 0.62f, c, 1.0f);
}

void D2DRenderer::draw_drive_glyph(const RectF& r, bool isSsd, const D2D1_COLOR_F& c) {
    RectF body{ r.x + 1, r.y + r.h * 0.28f, r.w - 2, r.h * 0.48f };
    stroke_rounded_rect(body, 2.5f, c, 1.4f);
    RectF led{ r.right() - 5.5f, body.y + body.h * 0.35f, 2.5f, 2.5f };
    fill_rect(led, isSsd ? theme_.success : theme_.warning);
}

void D2DRenderer::draw_icon_sidebar_toggle(const RectF& r, const D2D1_COLOR_F& c) {
    RectF box = r.inset(1.0f);
    stroke_rounded_rect(box, 2.5f, c, 1.35f);
    float splitX = box.x + box.w * 0.36f;
    draw_line(splitX, box.y + 1.0f, splitX, box.bottom() - 1.0f, c, 1.3f);
    // Subtle sidebar lines inside left panel
    draw_line(box.x + 2.5f, box.y + box.h * 0.32f, splitX - 2.0f, box.y + box.h * 0.32f, c, 1.1f);
    draw_line(box.x + 2.5f, box.y + box.h * 0.56f, splitX - 2.0f, box.y + box.h * 0.56f, c, 1.1f);
}

void D2DRenderer::draw_icon_menu_bars(const RectF& r, const D2D1_COLOR_F& c) {
    float x0 = r.x + 2.0f, x1 = r.right() - 2.0f;
    draw_line(x0, r.y + r.h * 0.24f, x1, r.y + r.h * 0.24f, c, 1.5f);
    draw_line(x0, r.y + r.h * 0.50f, x1, r.y + r.h * 0.50f, c, 1.5f);
    draw_line(x0, r.y + r.h * 0.76f, x1, r.y + r.h * 0.76f, c, 1.5f);
}

void D2DRenderer::draw_icon_dots_vertical(const RectF& r, const D2D1_COLOR_F& c) {
    float cx = r.x + r.w * 0.5f;
    fill_circle(cx, r.y + r.h * 0.24f, 1.55f, c);
    fill_circle(cx, r.y + r.h * 0.50f, 1.55f, c);
    fill_circle(cx, r.y + r.h * 0.76f, 1.55f, c);
}

void D2DRenderer::draw_icon_search(const RectF& r, const D2D1_COLOR_F& c) {
    float rad = std::min(r.w, r.h) * 0.29f;
    float cx = r.x + r.w * 0.42f;
    float cy = r.y + r.h * 0.42f;
    stroke_circle(cx, cy, rad, c, 1.4f);
    draw_line(cx + rad * 0.72f, cy + rad * 0.72f, r.right() - 2.0f, r.bottom() - 2.0f, c, 1.6f);
}

void D2DRenderer::draw_icon_sliders(const RectF& r, const D2D1_COLOR_F& c) {
    float y1 = r.y + r.h * 0.30f;
    float y2 = r.y + r.h * 0.70f;
    draw_line(r.x + 1.5f, y1, r.right() - 1.5f, y1, c, 1.25f);
    draw_line(r.x + 1.5f, y2, r.right() - 1.5f, y2, c, 1.25f);
    fill_circle(r.x + r.w * 0.66f, y1, 2.3f, c);
    fill_circle(r.x + r.w * 0.34f, y2, 2.3f, c);
}

void D2DRenderer::draw_icon_folder_outline(const RectF& r, const D2D1_COLOR_F& c) {
    if (!d2dFactory_ || !d2dCtx_) return;
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(d2dFactory_->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> s;
    if (FAILED(geo->Open(&s)) || !s) return;
    float x0 = r.x + 1.0f, x1 = r.right() - 1.0f;
    float y0 = r.y + 2.0f, y1 = r.bottom() - 1.5f;
    float tabX = x0 + (x1 - x0) * 0.42f;
    float tabY = y0 + (y1 - y0) * 0.22f;
    s->BeginFigure(D2D1::Point2F(x0, y0 + 1.5f), D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddLine(D2D1::Point2F(tabX, y0 + 1.5f));
    s->AddLine(D2D1::Point2F(tabX + 2.2f, tabY + 1.2f));
    s->AddLine(D2D1::Point2F(x1, tabY + 1.2f));
    s->AddLine(D2D1::Point2F(x1, y1));
    s->AddLine(D2D1::Point2F(x0, y1));
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    d2dCtx_->DrawGeometry(geo.Get(), brush(c), 1.3f);
}

void D2DRenderer::draw_icon_file_outline(const RectF& r, const D2D1_COLOR_F& c) {
    if (!d2dFactory_ || !d2dCtx_) return;
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(d2dFactory_->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> s;
    if (FAILED(geo->Open(&s)) || !s) return;
    float x0 = r.x + r.w * 0.18f, x1 = r.right() - r.w * 0.18f;
    float y0 = r.y + 1.0f, y1 = r.bottom() - 1.0f;
    float fold = 3.8f;
    s->BeginFigure(D2D1::Point2F(x0, y0), D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddLine(D2D1::Point2F(x1 - fold, y0));
    s->AddLine(D2D1::Point2F(x1, y0 + fold));
    s->AddLine(D2D1::Point2F(x1, y1));
    s->AddLine(D2D1::Point2F(x0, y1));
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    d2dCtx_->DrawGeometry(geo.Get(), brush(c), 1.3f);
    draw_line(x1 - fold, y0, x1 - fold, y0 + fold, c, 1.1f);
    draw_line(x1 - fold, y0 + fold, x1, y0 + fold, c, 1.1f);
}

void D2DRenderer::draw_icon_sort_order(const RectF& r, FolderSortOrder order, const D2D1_COLOR_F& c) {
    if (order == FolderSortOrder::FoldersFirst) {
        draw_icon_folder_outline({ r.x, r.y - 1.0f, r.w, r.h * 0.72f }, c);
        draw_line(r.x + 1.5f, r.bottom() - 2.0f, r.right() - 1.5f, r.bottom() - 2.0f, c, 1.5f);
    } else if (order == FolderSortOrder::Mixed) {
        draw_icon_folder_outline({ r.x, r.y + 2.0f, r.w * 0.78f, r.h * 0.78f }, c);
        draw_icon_file_outline({ r.x + r.w * 0.32f, r.y - 0.5f, r.w * 0.72f, r.h * 0.78f }, c);
    } else {
        draw_line(r.x + 1.5f, r.y + 2.0f, r.right() - 1.5f, r.y + 2.0f, c, 1.5f);
        draw_icon_folder_outline({ r.x, r.y + r.h * 0.28f, r.w, r.h * 0.72f }, c);
    }
}

void D2DRenderer::draw_icon_view_mode(const RectF& r, int kind, const D2D1_COLOR_F& c) {
    if (kind == 0) {
        // Picture / Icons frame with mountain & sun (exact match to FilePilot M/L/XL Icons!)
        RectF b = r.inset(1.0f);
        stroke_rounded_rect(b, 2.0f, c, 1.3f);
        fill_circle(b.x + b.w * 0.30f, b.y + b.h * 0.33f, 1.3f, c);
        draw_line(b.x + 1.5f, b.bottom() - 2.0f, b.x + b.w * 0.44f, b.y + b.h * 0.52f, c, 1.25f);
        draw_line(b.x + b.w * 0.44f, b.y + b.h * 0.52f, b.x + b.w * 0.64f, b.y + b.h * 0.72f, c, 1.25f);
        draw_line(b.x + b.w * 0.64f, b.y + b.h * 0.72f, b.x + b.w * 0.80f, b.y + b.h * 0.56f, c, 1.25f);
        draw_line(b.x + b.w * 0.80f, b.y + b.h * 0.56f, b.right() - 1.5f, b.bottom() - 2.0f, c, 1.25f);
    } else if (kind == 1) {
        // List (2x3 compact horizontal bars)
        for (int row = 0; row < 3; ++row) {
            float y = r.y + 3.0f + row * (r.h - 6.0f) * 0.5f;
            draw_line(r.x + 1.5f, y, r.x + r.w * 0.42f, y, c, 1.6f);
            draw_line(r.x + r.w * 0.56f, y, r.right() - 1.5f, y, c, 1.6f);
        }
    } else if (kind == 2) {
        // Tree hierarchy
        draw_line(r.x + 3.0f, r.y + 2.0f, r.x + 3.0f, r.bottom() - 3.0f, c, 1.3f);
        draw_line(r.x + 3.0f, r.y + 3.5f, r.right() - 2.0f, r.y + 3.5f, c, 1.4f);
        draw_line(r.x + 3.0f, r.y + r.h * 0.55f, r.x + r.w * 0.60f, r.y + r.h * 0.55f, c, 1.3f);
        draw_line(r.x + 3.0f, r.bottom() - 3.0f, r.right() - 2.0f, r.bottom() - 3.0f, c, 1.4f);
    } else if (kind == 3) {
        // Details (bullet + line x 3)
        for (int row = 0; row < 3; ++row) {
            float y = r.y + 3.0f + row * (r.h - 6.0f) * 0.5f;
            fill_circle(r.x + 2.8f, y, 1.2f, c);
            draw_line(r.x + 6.0f, y, r.right() - 1.5f, y, c, 1.4f);
        }
    } else {
        // Miller Columns (3 vertical panels)
        RectF b = r.inset(1.0f);
        stroke_rounded_rect(b, 2.0f, c, 1.25f);
        draw_line(b.x + b.w * 0.33f, b.y + 1, b.x + b.w * 0.33f, b.bottom() - 1, c, 1.2f);
        draw_line(b.x + b.w * 0.67f, b.y + 1, b.x + b.w * 0.67f, b.bottom() - 1, c, 1.2f);
    }
}

void D2DRenderer::draw_icon_bookmark(const RectF& r, bool filled, const D2D1_COLOR_F& c) {
    if (!d2dFactory_ || !d2dCtx_) return;
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(d2dFactory_->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> s;
    if (FAILED(geo->Open(&s)) || !s) return;
    float x0 = r.x + r.w * 0.22f, x1 = r.right() - r.w * 0.22f;
    float y0 = r.y + 1.5f, y1 = r.bottom() - 1.5f;
    float mx = (x0 + x1) * 0.5f;
    s->BeginFigure(D2D1::Point2F(x0, y0), filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddLine(D2D1::Point2F(x1, y0));
    s->AddLine(D2D1::Point2F(x1, y1));
    s->AddLine(D2D1::Point2F(mx, y1 - 3.8f));
    s->AddLine(D2D1::Point2F(x0, y1));
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    if (filled) d2dCtx_->FillGeometry(geo.Get(), brush(c));
    else d2dCtx_->DrawGeometry(geo.Get(), brush(c), 1.3f);
}

void D2DRenderer::draw_icon_checkbox(const RectF& r, bool checked, const D2D1_COLOR_F& accent, const D2D1_COLOR_F& border) {
    if (checked) {
        fill_rounded_rect(r, 3.5f, accent);
        D2D1_COLOR_F white = D2D1::ColorF(1, 1, 1, 1);
        draw_line(r.x + r.w * 0.22f, r.y + r.h * 0.52f, r.x + r.w * 0.44f, r.y + r.h * 0.74f, white, 1.8f);
        draw_line(r.x + r.w * 0.44f, r.y + r.h * 0.74f, r.x + r.w * 0.80f, r.y + r.h * 0.28f, white, 1.8f);
    } else {
        stroke_rounded_rect(r, 3.5f, border, 1.25f);
    }
}

void D2DRenderer::draw_icon_subfolders(const RectF& r, const D2D1_COLOR_F& c) {
    draw_line(r.x + 3.0f, r.y + 2.0f, r.x + 3.0f, r.bottom() - 4.0f, c, 1.25f);
    draw_line(r.x + 3.0f, r.y + 5.0f, r.x + 6.0f, r.y + 5.0f, c, 1.25f);
    draw_line(r.x + 3.0f, r.bottom() - 4.0f, r.x + 6.0f, r.bottom() - 4.0f, c, 1.25f);
    draw_icon_folder_outline({ r.x + 5.5f, r.y + 0.5f, r.w - 6.0f, r.h * 0.52f }, c);
    draw_icon_folder_outline({ r.x + 5.5f, r.y + r.h * 0.48f, r.w - 6.0f, r.h * 0.52f }, c);
}

void D2DRenderer::draw_icon_inspector(const RectF& r, const D2D1_COLOR_F& c) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    d2dCtx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r.w * 0.40f, r.h * 0.25f), brush(c), 1.3f);
    fill_circle(cx, cy, 2.0f, c);
}

void D2DRenderer::draw_icon_split(const RectF& r, bool vertical, const D2D1_COLOR_F& c) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    if (vertical) {
        draw_line(cx, r.y + 1.5f, cx, r.bottom() - 1.5f, c, 1.4f);
        draw_chevron(cx - 4.2f, cy, 4.5f, 2, c);
        draw_chevron(cx + 4.2f, cy, 4.5f, 0, c);
    } else {
        draw_line(r.x + 1.5f, cy, r.right() - 1.5f, cy, c, 1.4f);
        draw_chevron(cx, cy - 4.2f, 4.5f, 3, c);
        draw_chevron(cx, cy + 4.2f, 4.5f, 1, c);
    }
}

void D2DRenderer::draw_icon_tab_action(const RectF& r, bool isAdd, const D2D1_COLOR_F& c) {
    RectF b{ r.x + 1.0f, r.y + 3.0f, r.w - 4.0f, r.h - 4.5f };
    stroke_rounded_rect(b, 2.0f, c, 1.25f);
    float cx = r.right() - 3.5f, cy = r.y + 4.0f;
    if (isAdd) {
        draw_line(cx - 2.8f, cy, cx + 2.8f, cy, c, 1.4f);
        draw_line(cx, cy - 2.8f, cx, cy + 2.8f, c, 1.4f);
    } else {
        draw_line(cx - 2.4f, cy - 2.4f, cx + 2.4f, cy + 2.4f, c, 1.4f);
        draw_line(cx + 2.4f, cy - 2.4f, cx - 2.4f, cy + 2.4f, c, 1.4f);
    }
}

void D2DRenderer::draw_icon_gear(const RectF& r, const D2D1_COLOR_F& c) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    float rOut = std::min(r.w, r.h) * 0.36f;
    stroke_circle(cx, cy, rOut * 0.52f, c, 1.3f);
    stroke_circle(cx, cy, rOut, c, 1.25f);
    for (int k = 0; k < 6; ++k) {
        float ang = k * 1.0471975f;
        float x0 = cx + std::cos(ang) * rOut;
        float y0 = cy + std::sin(ang) * rOut;
        float x1 = cx + std::cos(ang) * (rOut + 2.2f);
        float y1 = cy + std::sin(ang) * (rOut + 2.2f);
        draw_line(x0, y0, x1, y1, c, 1.5f);
    }
}

void D2DRenderer::draw_icon_console(const RectF& r, const D2D1_COLOR_F& c) {
    draw_chevron(r.x + 4.5f, r.y + r.h * 0.48f, 5.5f, 0, c);
    draw_line(r.x + 8.5f, r.bottom() - 3.5f, r.right() - 1.5f, r.bottom() - 3.5f, c, 1.5f);
}

void D2DRenderer::draw_icon_clock(const RectF& r, const D2D1_COLOR_F& c) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    float rad = std::min(r.w, r.h) * 0.40f;
    stroke_circle(cx, cy, rad, c, 1.3f);
    draw_line(cx, cy, cx, cy - rad * 0.58f, c, 1.3f);
    draw_line(cx, cy, cx + rad * 0.48f, cy + rad * 0.25f, c, 1.3f);
}

void D2DRenderer::draw_icon_eye_folder(const RectF& r, const D2D1_COLOR_F& c) {
    draw_icon_folder_outline(r, c);
    float cx = r.x + r.w * 0.52f, cy = r.y + r.h * 0.60f;
    fill_circle(cx, cy, 1.6f, c);
}

void D2DRenderer::draw_icon_size_bars(const RectF& r, const D2D1_COLOR_F& c) {
    float y0 = r.y + 2.5f;
    fill_rounded_rect({ r.x + 1.5f, y0, r.w - 3.0f, 2.6f }, 1.0f, c);
    fill_rounded_rect({ r.x + 1.5f, y0 + 4.5f, (r.w - 3.0f) * 0.68f, 2.6f }, 1.0f, c);
    fill_rounded_rect({ r.x + 1.5f, y0 + 9.0f, (r.w - 3.0f) * 0.40f, 2.6f }, 1.0f, c);
}

BgraImage D2DRenderer::decode_image_file_wic(const std::wstring& path, uint32_t maxDim) {
    BgraImage out;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) return out;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(to_long_path(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))) return out;

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return out;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return out;

    ComPtr<IWICBitmapSource> src = frame;
    if (w > maxDim || h > maxDim) {
        double scale = std::min((double)maxDim / w, (double)maxDim / h);
        UINT nw = std::max<UINT>(1, (UINT)(w * scale));
        UINT nh = std::max<UINT>(1, (UINT)(h * scale));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(frame.Get(), nw, nh, WICBitmapInterpolationModeFant))) {
            src = scaler;
            w = nw; h = nh;
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv))) return out;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return out;

    out.width = w;
    out.height = h;
    out.pixels.resize((size_t)w * h * 4);
    if (FAILED(conv->CopyPixels(nullptr, w * 4, (UINT)out.pixels.size(), out.pixels.data()))) {
        out.width = out.height = 0;
        out.pixels.clear();
    }
    return out;
}

} // namespace hp
