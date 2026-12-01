#pragma once
#include "../core/types.h"
#include "../core/config.h"
#include "../fs/shell_interop.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dwrite_1.h>
#include <wincodec.h>
#include <unordered_map>
#include <list>

namespace hp {

struct ThemeColors {
    D2D1_COLOR_F bgWindow;
    D2D1_COLOR_F bgSidebar;
    D2D1_COLOR_F bgToolbar;
    D2D1_COLOR_F bgPane;
    D2D1_COLOR_F bgPaneInactive;
    D2D1_COLOR_F bgRowAlt;
    D2D1_COLOR_F bgHover;
    D2D1_COLOR_F bgSelected;
    D2D1_COLOR_F bgSelectedInactive;
    D2D1_COLOR_F bgInput;
    D2D1_COLOR_F bgCard;
    D2D1_COLOR_F bgOverlay;
    D2D1_COLOR_F border;
    D2D1_COLOR_F borderFocus;
    D2D1_COLOR_F accent;
    D2D1_COLOR_F accentSoft;
    D2D1_COLOR_F textPrimary;
    D2D1_COLOR_F textSecondary;
    D2D1_COLOR_F textMuted;
    D2D1_COLOR_F textFolder;
    D2D1_COLOR_F textMatch;
    D2D1_COLOR_F success;
    D2D1_COLOR_F warning;
    D2D1_COLOR_F danger;
    D2D1_COLOR_F cloudColor;
};

ThemeColors get_theme_colors(ThemeKind kind);

class D2DRenderer {
public:
    D2DRenderer() = default;
    ~D2DRenderer() { shutdown(); }

    bool init(HWND hwnd, const AppConfig& cfg);
    void shutdown();
    void resize(uint32_t width, uint32_t height, float dpi);
    void apply_config(const AppConfig& cfg);

    bool begin_frame();
    void end_frame();

    // Primitives
    void fill_rect(const RectF& r, const D2D1_COLOR_F& c);
    void fill_rounded_rect(const RectF& r, float rad, const D2D1_COLOR_F& c);
    void stroke_rect(const RectF& r, const D2D1_COLOR_F& c, float w = 1.0f);
    void stroke_rounded_rect(const RectF& r, float rad, const D2D1_COLOR_F& c, float w = 1.0f);
    void draw_line(float x0, float y0, float x1, float y1, const D2D1_COLOR_F& c, float w = 1.0f);
    void fill_circle(float cx, float cy, float rad, const D2D1_COLOR_F& c);
    void stroke_circle(float cx, float cy, float rad, const D2D1_COLOR_F& c, float w = 1.2f);

    // Smooth Chrome/FilePilot-style curved tab shape with rounded top + smooth concave bottom flares!
    void fill_curved_tab(const RectF& r, float topRad, float flareRad, const D2D1_COLOR_F& fill, const D2D1_COLOR_F& stroke, bool drawStroke = true);
    // Floating docked corner pill (top-left/top-right rounded or all-rounded)
    void fill_top_rounded_rect(const RectF& r, float rad, const D2D1_COLOR_F& fill, const D2D1_COLOR_F& stroke);

    void push_clip(const RectF& r);
    void pop_clip();

    // DirectWrite Native Text (Full Arabic shaping, BiDi, ligatures, font fallback!)
    IDWriteTextFormat* fmt_ui() const { return fmtUi_.Get(); }
    IDWriteTextFormat* fmt_ui_bold() const { return fmtUiBold_.Get(); }
    IDWriteTextFormat* fmt_small() const { return fmtSmall_.Get(); }
    IDWriteTextFormat* fmt_title() const { return fmtTitle_.Get(); }
    IDWriteTextFormat* fmt_mono() const { return fmtMono_.Get(); }
    IDWriteFactory* dwrite() const { return dwrite_.Get(); }
    ID2D1DeviceContext* dc() const { return d2dCtx_.Get(); }
    ID2D1SolidColorBrush* brush(const D2D1_COLOR_F& c);

    void draw_text(
        std::wstring_view text,
        const RectF& rect,
        const D2D1_COLOR_F& color,
        IDWriteTextFormat* fmt = nullptr,
        DWRITE_TEXT_ALIGNMENT hAlign = DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT vAlign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        bool ellipsis = true
    );

    // Draw text with DirectWrite per-character highlight (keeps Arabic letters connected!)
    void draw_text_highlighted(
        std::wstring_view text,
        const RectF& rect,
        const D2D1_COLOR_F& baseColor,
        const D2D1_COLOR_F& matchColor,
        const std::vector<uint32_t>& matchIndices,
        IDWriteTextFormat* fmt = nullptr
    );

    float measure_text_width(std::wstring_view text, IDWriteTextFormat* fmt = nullptr);

    // Wrapped multiline text (returns rendered height, supports RTL auto-direction)
    float draw_text_wrapped(
        std::wstring_view text,
        float x, float y, float maxW, float maxH,
        const D2D1_COLOR_F& color,
        IDWriteTextFormat* fmt = nullptr,
        bool rtlBase = false
    );

    // Bitmaps (icons, thumbnails, Quick Look images)
    ComPtr<ID2D1Bitmap1> create_bitmap(const BgraImage& img);
    void draw_bitmap(ID2D1Bitmap1* bmp, const RectF& dst, float opacity = 1.0f, bool keepAspect = true, bool highQuality = false);
    // Edge-to-edge Cover/Fill crop draw (used in Full-Bleed Inspector Fill mode!)
    void draw_bitmap_cover(ID2D1Bitmap1* bmp, const RectF& dst, float opacity = 1.0f);

    // Styled Drive & Folder Icons (supports WindowsOriginal fallback + Modern3D, MinimalistFlat, NeonGlass, RetroClassic!)
    void draw_styled_drive_icon(const RectF& r, IconStyle style, bool isSsd, bool isSystemDrive, float usedRatio);
    void draw_styled_folder_icon(const RectF& r, IconStyle style, bool active = false);
    D2D1_COLOR_F storage_bar_color(StorageBarStyle style, float usedRatio) const;
    float card_radius(CardShape shape, float baseRad = 8.0f) const;

    // Crisp vector UI icons
    void draw_chevron(float cx, float cy, float size, int dir /*0=R,1=D,2=L,3=U*/, const D2D1_COLOR_F& c);
    void draw_cloud_badge(const RectF& r, CloudStatus status);
    void draw_git_badge(const RectF& r, GitStatus status);
    void draw_size_bar(const RectF& r, float ratio, bool isFolder);
    void draw_folder_glyph(const RectF& r, const D2D1_COLOR_F& c);
    void draw_file_glyph(const RectF& r, const D2D1_COLOR_F& c);
    void draw_drive_glyph(const RectF& r, bool isSsd, const D2D1_COLOR_F& c);
    // FilePilot-grade crisp outline vector icons
    void draw_icon_sidebar_toggle(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_menu_bars(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_dots_vertical(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_search(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_sliders(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_folder_outline(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_file_outline(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_sort_order(const RectF& r, FolderSortOrder order, const D2D1_COLOR_F& c);
    void draw_icon_view_mode(const RectF& r, int kind /*0=Icons,1=List,2=Tree,3=Details,4=Cols*/, const D2D1_COLOR_F& c);
    void draw_icon_bookmark(const RectF& r, bool filled, const D2D1_COLOR_F& c);
    void draw_icon_checkbox(const RectF& r, bool checked, const D2D1_COLOR_F& accent, const D2D1_COLOR_F& border);
    void draw_icon_subfolders(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_inspector(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_split(const RectF& r, bool vertical, const D2D1_COLOR_F& c);
    void draw_icon_tab_action(const RectF& r, bool isAdd, const D2D1_COLOR_F& c);
    void draw_icon_gear(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_console(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_clock(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_eye_folder(const RectF& r, const D2D1_COLOR_F& c);
    void draw_icon_size_bars(const RectF& r, const D2D1_COLOR_F& c);
    void clear_layout_cache();

    // WIC image decoder (for Quick Look full-resolution image preview)
    static BgraImage decode_image_file_wic(const std::wstring& path, uint32_t maxDim = 1600);

    const ThemeColors& theme() const { return theme_; }
    float dpi() const { return dpi_; }
    float width_dip() const { return widthDip_; }
    float height_dip() const { return heightDip_; }

private:
    bool create_device_resources();
    bool create_swapchain_bitmap();
    void recreate_text_formats(const AppConfig& cfg);

    HWND hwnd_ = nullptr;
    uint32_t widthPx_ = 0;
    uint32_t heightPx_ = 0;
    float widthDip_ = 0.0f;
    float heightDip_ = 0.0f;
    float dpi_ = 96.0f;
    AppConfig lastCfg_;
    ThemeColors theme_{};

    ComPtr<ID3D11Device> d3dDevice_;
    ComPtr<ID3D11DeviceContext> d3dCtx_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> d2dCtx_;
    ComPtr<ID2D1Bitmap1> targetBitmap_;
    ComPtr<ID2D1SolidColorBrush> solidBrush_;
    ComPtr<ID2D1SolidColorBrush> highlightBrush_;

    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IDWriteInlineObject> ellipsisSignUi_;
    ComPtr<IDWriteInlineObject> ellipsisSignSmall_;
    ComPtr<IDWriteInlineObject> ellipsisSignBold_;
    ComPtr<IDWriteTextFormat> fmtUi_;
    ComPtr<IDWriteTextFormat> fmtUiBold_;
    ComPtr<IDWriteTextFormat> fmtSmall_;
    ComPtr<IDWriteTextFormat> fmtTitle_;
    ComPtr<IDWriteTextFormat> fmtMono_;

    // High-speed LRU IDWriteTextLayout cache (10x faster frame draw time!)
    struct LayoutKey {
        std::wstring text;
        uintptr_t fmtPtr = 0;
        int wBucket = 0;
        int hBucket = 0;
        uint8_t flags = 0; // hAlign | vAlign | ellipsis
        bool operator==(const LayoutKey& o) const noexcept {
            return fmtPtr == o.fmtPtr && wBucket == o.wBucket && hBucket == o.hBucket && flags == o.flags && text == o.text;
        }
    };
    struct LayoutKeyHash {
        size_t operator()(const LayoutKey& k) const noexcept {
            size_t h = std::hash<std::wstring>{}(k.text);
            h ^= (k.fmtPtr * 2654435761ULL) + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= ((size_t)k.wBucket << 16) ^ ((size_t)k.hBucket << 4) ^ k.flags;
            return h;
        }
    };
    using LayoutLruList = std::list<std::pair<LayoutKey, ComPtr<IDWriteTextLayout>>>;
    LayoutLruList layoutLru_;
    std::unordered_map<LayoutKey, LayoutLruList::iterator, LayoutKeyHash> layoutMap_;
    static constexpr size_t kMaxCachedLayouts = 1536;
};

// Bounded LRU GPU Bitmap Cache (for Shell Icons & Thumbnails)
class BitmapCache {
public:
    explicit BitmapCache(size_t maxEntries = 600) : maxEntries_(maxEntries) {}

    ID2D1Bitmap1* get(const std::wstring& key) {
        auto it = map_.find(key);
        if (it == map_.end()) return nullptr;
        lru_.splice(lru_.begin(), lru_, it->second);
        return it->second->second.Get();
    }

    void put(const std::wstring& key, ComPtr<ID2D1Bitmap1> bmp) {
        auto it = map_.find(key);
        if (it != map_.end()) {
            it->second->second = std::move(bmp);
            lru_.splice(lru_.begin(), lru_, it->second);
            return;
        }
        lru_.emplace_front(key, std::move(bmp));
        map_[key] = lru_.begin();
        while (map_.size() > maxEntries_) {
            map_.erase(lru_.back().first);
            lru_.pop_back();
        }
    }

    void clear() { map_.clear(); lru_.clear(); }

private:
    size_t maxEntries_;
    std::list<std::pair<std::wstring, ComPtr<ID2D1Bitmap1>>> lru_;
    std::unordered_map<std::wstring, decltype(lru_)::iterator> map_;
};

} // namespace hp
