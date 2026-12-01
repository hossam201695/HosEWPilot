#include "app.h"
#include <cmath>

namespace hp {

void App::compute_layout() {
    float W = r_.width_dip();
    float H = r_.height_dip();
    constexpr float kStatusH = 26.0f;
    float mainH = std::max(100.0f, H - kStatusH);

    statusBarRect_ = { 0, mainH, W, kStatusH };

    float leftX = 0.0f;
    float sw = std::clamp(displaySidebarW_, 0.0f, std::max(180.0f, W * 0.4f));
    if (sw > 1.0f) {
        sidebarRect_ = { 0, 0, sw, mainH };
        leftX = sw;
    } else {
        sidebarRect_ = { 0, 0, 0, 0 };
    }

    float rightEdge = W;
    if (showInspector_) {
        float baseIw = inspectorExpanded_ ? std::max(540.0f, W * 0.56f) : cfg_.inspectorWidth;
        float maxIw = inspectorExpanded_ ? std::max(360.0f, W * 0.68f) : std::max(260.0f, W * 0.52f);
        float iw = std::clamp(baseIw, 260.0f, maxIw);
        inspectorRect_ = { W - iw, 0, iw, mainH };
        rightEdge -= iw;
    } else {
        inspectorRect_ = { 0, 0, 0, 0 };
    }

    float bottomEdge = mainH;
    if (showTransfers_) {
        float th = 175.0f;
        transferRect_ = { leftX, bottomEdge - th, std::max(100.0f, rightEdge - leftX), th };
        bottomEdge -= th;
    } else {
        transferRect_ = { 0, 0, 0, 0 };
    }

    if (showShelf_) {
        float sh = 92.0f;
        shelfRect_ = { leftX, bottomEdge - sh, std::max(100.0f, rightEdge - leftX), sh };
        bottomEdge -= sh;
    } else {
        shelfRect_ = { 0, 0, 0, 0 };
    }

    workspaceRect_ = { leftX, 0, std::max(100.0f, rightEdge - leftX), std::max(100.0f, bottomEdge) };

    for (int i = 0; i < 4; ++i) panes_[i]->rect = { 0, 0, 0, 0 };
    if (splitMode_ == SplitMode::Single) {
        panes_[0]->rect = workspaceRect_;
    } else if (splitMode_ == SplitMode::Vertical) {
        float w0 = std::floor(workspaceRect_.w * splitRatioX_);
        panes_[0]->rect = { workspaceRect_.x, workspaceRect_.y, w0, workspaceRect_.h };
        panes_[1]->rect = { workspaceRect_.x + w0, workspaceRect_.y, workspaceRect_.w - w0, workspaceRect_.h };
    } else if (splitMode_ == SplitMode::Horizontal) {
        float h0 = std::floor(workspaceRect_.h * splitRatioY_);
        panes_[0]->rect = { workspaceRect_.x, workspaceRect_.y, workspaceRect_.w, h0 };
        panes_[1]->rect = { workspaceRect_.x, workspaceRect_.y + h0, workspaceRect_.w, workspaceRect_.h - h0 };
    } else if (splitMode_ == SplitMode::ThreeCol) {
        float w0 = std::floor(workspaceRect_.w * std::clamp(splitRatioX_, 0.18f, 0.55f));
        float w1 = std::floor(workspaceRect_.w * std::clamp(splitRatio3_ - splitRatioX_, 0.18f, 0.55f));
        float w2 = std::max(100.0f, workspaceRect_.w - w0 - w1);
        panes_[0]->rect = { workspaceRect_.x, workspaceRect_.y, w0, workspaceRect_.h };
        panes_[1]->rect = { workspaceRect_.x + w0, workspaceRect_.y, w1, workspaceRect_.h };
        panes_[2]->rect = { workspaceRect_.x + w0 + w1, workspaceRect_.y, w2, workspaceRect_.h };
    } else {
        // 2x2 Quad Grid!
        float w0 = std::floor(workspaceRect_.w * splitRatioX_);
        float w1 = workspaceRect_.w - w0;
        float h0 = std::floor(workspaceRect_.h * splitRatioY_);
        float h1 = workspaceRect_.h - h0;
        panes_[0]->rect = { workspaceRect_.x,      workspaceRect_.y,      w0, h0 };
        panes_[1]->rect = { workspaceRect_.x + w0, workspaceRect_.y,      w1, h0 };
        panes_[2]->rect = { workspaceRect_.x,      workspaceRect_.y + h0, w0, h1 };
        panes_[3]->rect = { workspaceRect_.x + w0, workspaceRect_.y + h0, w1, h1 };
    }
}

void App::render() {
    if (!r_.begin_frame()) return;
    clickTargets_.clear();
    tooltipZones_.clear();
    compute_layout();

    if (sidebarRect_.w > 1.0f) render_sidebar();
    int pcnt = visible_pane_count();
    for (int i = 0; i < pcnt; ++i) render_pane(i);
    if (showShelf_) render_shelf_drawer();
    if (showTransfers_) render_transfer_drawer();
    if (showInspector_) render_inspector();
    render_statusbar();

    // Drag-in highlight indicator
    if (externalDragging_) {
        RectF target = (showShelf_ && shelfRect_.contains(mouseX_, mouseY_)) ? shelfRect_ : active_pane().contentRect;
        r_.stroke_rounded_rect(target.inset(3.0f), 6.0f, r_.theme().accent, 2.5f);
    }

    // Toast notification banner (floats cleanly above workspace bottom, never overlapping pills/Shelf/Transfers)
    if (!toastMsg_.empty() && GetTickCount64() < toastUntil_) {
        const auto& th = r_.theme();
        float tw = std::min(520.0f, r_.measure_text_width(toastMsg_, r_.fmt_ui_bold()) + 36.0f);
        float tx = workspaceRect_.x + (workspaceRect_.w - tw) * 0.5f;
        float ty = std::max(80.0f, workspaceRect_.bottom() - 82.0f);
        RectF tr{ tx, ty, tw, 32.0f };
        r_.fill_rounded_rect(tr, 8.0f, toastError_ ? th.danger : th.bgCard);
        r_.stroke_rounded_rect(tr, 8.0f, toastError_ ? th.danger : th.accent, 1.2f);
        r_.draw_text(toastMsg_, tr.inset(12, 0), toastError_ ? D2D1::ColorF(1, 1, 1) : th.textPrimary,
                     r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    if (popover_ != ActivePopover::None) render_popover();
    if (tooltipVisible_ && overlay_ == ActiveOverlay::None && popover_ == ActivePopover::None) render_tooltip();
    if (overlay_ != ActiveOverlay::None) render_overlay();
    if (transfers_ && transfers_->get_active_conflict().has_value()) render_conflict_modal();

    r_.end_frame();
}

// =========================================================================
// Left Sidebar (Top [≡] + [◫] Quick Access Toggle, Filter, Collapsible Sections + Real Shell Icons)
// =========================================================================
void App::render_sidebar() {
    const auto& th = r_.theme();
    r_.push_clip(sidebarRect_);
    r_.fill_rect(sidebarRect_, th.bgSidebar);
    r_.draw_line(sidebarRect_.right() - 0.5f, sidebarRect_.y, sidebarRect_.right() - 0.5f, sidebarRect_.bottom(), th.border);

    // Top Header row (34 dip — aligns seamlessly with the Curved Tab Bar!)
    RectF topBar{ sidebarRect_.x, 0, sidebarRect_.w - 1.0f, 34.0f };
    r_.fill_rect(topBar, th.bgWindow);
    r_.draw_line(topBar.x, topBar.bottom() - 0.5f, topBar.right(), topBar.bottom() - 0.5f, th.border);

    // Far-left [≡] App Menu / Settings icon
    RectF menuBtn{ sidebarRect_.x + 8, 4, 28, 26 };
    bool menuHov = menuBtn.contains(mouseX_, mouseY_);
    if (menuHov) r_.fill_rounded_rect(menuBtn, 6.0f, th.bgHover);
    r_.draw_icon_menu_bars(menuBtn.inset(6, 5), menuHov ? th.textPrimary : th.textSecondary);
    clickTargets_.push_back({ menuBtn, [this]() { open_settings(); } });
    tooltipZones_.push_back({ menuBtn, L"Open application settings and options.", L"", L"Options", L"Ctrl+," });

    r_.draw_text(L"HosEW Pilot", { menuBtn.right() + 6, 4, std::max(10.0f, sidebarRect_.w - 82.0f), 26 }, th.textPrimary, r_.fmt_ui_bold());

    // Top-right [◫] Toggle Quick Access Sidebar button (Image 6 exact style!)
    RectF sideBtn{ sidebarRect_.right() - 36, 4, 28, 26 };
    bool sideHov = sideBtn.contains(mouseX_, mouseY_);
    if (sideHov) {
        r_.fill_rounded_rect(sideBtn, 6.0f, D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.24f));
        r_.stroke_rounded_rect(sideBtn, 6.0f, D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.55f), 1.0f);
    }
    r_.draw_icon_sidebar_toggle(sideBtn.inset(6, 5), sideHov ? th.textPrimary : th.textSecondary);
    clickTargets_.push_back({ sideBtn, [this]() { toggle_sidebar(); } });
    tooltipZones_.push_back({ sideBtn, L"", L"", L"Toggle Quick Access", L"Ctrl+B" });

    // Sidebar Quick Filter input (with sleek search icon)
    RectF filtRect{ sidebarRect_.x + 8, 40, std::max(40.0f, sidebarRect_.w - 17), 28 };
    r_.fill_rounded_rect(filtRect, 6.0f, th.bgInput);
    r_.stroke_rounded_rect(filtRect, 6.0f, sidebarFilter_.focused ? th.borderFocus : th.border, 1.0f);
    r_.draw_icon_search({ filtRect.x + 8, filtRect.y + 7, 14, 14 }, th.textMuted);
    RectF filtInner{ filtRect.x + 24, filtRect.y + 1, std::max(20.0f, filtRect.w - 26), filtRect.h - 2 };
    // Draw text/caret inside clean borderless inner rect
    sidebarFilter_.render(r_, filtInner, r_.fmt_small(), false);
    clickTargets_.push_back({ filtRect, [this, filtInner]() {
        close_popover();
        sidebarFilter_.on_mouse_down(r_, filtInner, mouseX_, mouseY_, false, r_.fmt_small());
    } });

    RectF listArea{ sidebarRect_.x, 74, sidebarRect_.w - 1, std::max(20.0f, sidebarRect_.h - 74) };
    r_.push_clip(listArea);

    std::wstring q = normalize_for_search(sidebarFilter_.text);
    float y = listArea.y - sidebarScrollY_;
    const float itemH = 26.0f;

    auto drawCollapsibleHeader = [&](const wchar_t* title, int iconKind, bool& isOpen) -> bool {
        y += 6.0f;
        RectF hr{ sidebarRect_.x + 6, y, sidebarRect_.w - 14, 24.0f };
        bool hov = listArea.contains(mouseX_, mouseY_) && hr.contains(mouseX_, mouseY_);
        if (hov) r_.fill_rounded_rect(hr, 5.0f, th.bgHover);
        RectF ic{ hr.x + 6, hr.y + 5, 14, 14 };
        if (iconKind == 0) r_.draw_icon_clock(ic, th.textSecondary);
        else if (iconKind == 1) r_.draw_icon_bookmark(ic, false, th.textSecondary);
        else if (iconKind == 2) r_.draw_drive_glyph(ic, true, th.textSecondary);
        else r_.draw_icon_folder_outline(ic, th.textSecondary);

        r_.draw_text(title, { hr.x + 26, hr.y, hr.w - 46, hr.h }, hov ? th.textPrimary : th.textSecondary, r_.fmt_small());
        r_.draw_chevron(hr.right() - 12, hr.y + hr.h * 0.5f, 6.0f, isOpen ? 1 : 0, th.textMuted);

        if (hr.bottom() >= listArea.y && hr.y <= listArea.bottom()) {
            bool* flagPtr = &isOpen;
            clickTargets_.push_back({ hr, [this, flagPtr]() {
                *flagPtr = !(*flagPtr);
                save_config(cfg_);
            } });
        }
        y += 26.0f;
        return isOpen || !q.empty();
    };

    auto drawRow = [&](const std::wstring& label, const std::wstring& targetPath, bool isDrive, bool isSsd, uint64_t totalB, uint64_t freeB, ID2D1Bitmap1* placeBmp = nullptr) {
        if (!q.empty() && normalize_for_search(label).find(q) == std::wstring::npos &&
            normalize_for_search(targetPath).find(q) == std::wstring::npos) {
            return;
        }
        float h = (isDrive && totalB > 0) ? 36.0f : itemH;
        RectF row{ sidebarRect_.x + 8, y, sidebarRect_.w - 16, h };
        bool active = _wcsicmp(active_pane().tab().path.c_str(), targetPath.c_str()) == 0;
        bool hover = listArea.contains(mouseX_, mouseY_) && row.contains(mouseX_, mouseY_);

        if (active) r_.fill_rounded_rect(row, 5.0f, th.accentSoft);
        else if (hover) r_.fill_rounded_rect(row, 5.0f, th.bgHover);

        RectF ico{ row.x + 8, row.y + (isDrive ? 5.0f : 5.0f), 16, 16 };
        if (placeBmp) {
            r_.draw_bitmap(placeBmp, ico, 1.0f, true);
        } else if (isDrive) {
            float usedR = (totalB > 0) ? std::clamp(1.0f - (float)freeB / (float)totalB, 0.0f, 1.0f) : 0.0f;
            bool isSys = (!targetPath.empty() && towupper(targetPath[0]) == L'C');
            if (cfg_.iconStyle == IconStyle::WindowsOriginal) {
                if (auto* dbmp = get_or_request_drive_icon(targetPath, false)) {
                    r_.draw_bitmap(dbmp, { row.x + 6.0f, row.y + 4.0f, 20.0f, 20.0f }, 1.0f, true);
                } else {
                    r_.draw_styled_drive_icon({ row.x + 6.0f, row.y + 4.0f, 20.0f, 20.0f }, IconStyle::Modern3D, isSsd, isSys, usedR);
                }
            } else {
                r_.draw_styled_drive_icon({ row.x + 6.0f, row.y + 4.0f, 20.0f, 20.0f }, cfg_.iconStyle, isSsd, isSys, usedR);
            }
        } else {
            r_.draw_styled_folder_icon(ico, cfg_.iconStyle, active);
        }

        r_.draw_text(label, { row.x + 30, row.y + (isDrive ? 2.0f : 0.0f), row.w - 36, isDrive ? 20.0f : row.h },
                     active ? th.textPrimary : th.textSecondary, active ? r_.fmt_ui_bold() : r_.fmt_ui());

        if (isDrive && totalB > 0) {
            float usedRatio = std::clamp(1.0f - (float)freeB / (float)totalB, 0.0f, 1.0f);
            RectF barBg{ row.x + 30, row.y + 25.0f, row.w - 42, 5.0f };
            float br = (cfg_.cardShape == CardShape::Sharp) ? 1.0f : 2.5f;
            r_.fill_rounded_rect(barBg, br, th.border);
            D2D1_COLOR_F barCol = r_.storage_bar_color(cfg_.storageBarStyle, usedRatio);
            r_.fill_rounded_rect({ barBg.x, barBg.y, std::max(3.0f, barBg.w * usedRatio), barBg.h }, br, barCol);
        }

        if (row.bottom() >= listArea.y && row.y <= listArea.bottom()) {
            clickTargets_.push_back({ row, [this, targetPath]() {
                close_popover();
                navigate_tab(activePane_, active_pane().activeTab, targetPath, true);
            } });
        }
        y += h + 2.0f;
    };

    // FilePilot section order: Recents -> Bookmarks -> Storage -> Places!
    if (!cfg_.recents.empty()) {
        if (drawCollapsibleHeader(L"Recents", 0, cfg_.sideRecentsOpen)) {
            int maxRec = std::min((int)cfg_.recents.size(), 10);
            for (int ri = 0; ri < maxRec; ++ri) {
                const auto& rec = cfg_.recents[ri];
                drawRow(filename_of(rec), rec, false, true, 0, 0);
            }
        }
    }

    if (drawCollapsibleHeader(L"Bookmarks", 1, cfg_.sideBookmarksOpen)) {
        if (cfg_.bookmarks.empty() && q.empty()) {
            r_.draw_text(L"Press Ctrl+D or click bookmark icon", { sidebarRect_.x + 28, y, sidebarRect_.w - 36, 20 }, th.textMuted, r_.fmt_small());
            y += 22.0f;
        } else {
            for (const auto& b : cfg_.bookmarks) drawRow(filename_of(b), b, false, true, 0, 0);
        }
    }

    if (drawCollapsibleHeader(L"Storage", 2, cfg_.sideStorageOpen)) {
        for (const auto& d : drives_) {
            drawRow(d.label, d.root, true, d.isSsd, d.totalBytes, d.freeBytes);
        }
    }

    if (drawCollapsibleHeader(L"Places", 3, cfg_.sidePlacesOpen)) {
        for (const auto& pl : places_) {
            ID2D1Bitmap1* pbmp = get_or_request_place_icon(pl);
            drawRow(pl.name, pl.path, false, true, 0, 0, pbmp);
        }
    }

    r_.pop_clip();
    r_.pop_clip();
}

// =========================================================================
// Pane Rendering (Curved Animated Tabs + Nav/Breadcrumbs/⋮ + Content + Floating Corner Pills)
// =========================================================================
static float ease_out_cubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

void App::render_pane(int paneIdx) {
    auto& pane = *panes_[paneIdx];
    if (pane.rect.w <= 1.0f || pane.rect.h <= 1.0f) return;
    auto& t = pane.tab();
    const auto& th = r_.theme();
    bool isActivePane = (paneIdx == activePane_);

    r_.fill_rect(pane.rect, isActivePane ? th.bgPane : th.bgPaneInactive);
    if (splitMode_ != SplitMode::Single) {
        r_.stroke_rect(pane.rect, isActivePane ? th.borderFocus : th.border, isActivePane ? 1.2f : 1.0f);
    }

    // 1. Smooth Curved Tab Bar (34 dip — FilePilot/Chrome style with 125Hz open-tab grow animation!)
    pane.tabBarRect = { pane.rect.x, pane.rect.y, pane.rect.w, 34.0f };
    r_.fill_rect(pane.tabBarRect, th.bgWindow);
    // Subtle bottom seam line across tab bar (active curved tab draws right over it cleanly!)
    r_.draw_line(pane.tabBarRect.x, pane.tabBarRect.bottom() - 0.5f, pane.tabBarRect.right(), pane.tabBarRect.bottom() - 0.5f, th.border);

    float tx = pane.tabBarRect.x + 10.0f;
    // When sidebar is collapsed, show [◫] Toggle Quick Access button right in Pane 0's top-left tab strip!
    if (!showSidebar_ && paneIdx == 0) {
        RectF sideBtn{ tx - 2.0f, pane.tabBarRect.y + 4.0f, 28.0f, 26.0f };
        bool sh = sideBtn.contains(mouseX_, mouseY_);
        if (sh) {
            r_.fill_rounded_rect(sideBtn, 6.0f, D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.24f));
            r_.stroke_rounded_rect(sideBtn, 6.0f, D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.55f), 1.0f);
        }
        r_.draw_icon_sidebar_toggle(sideBtn.inset(6, 5), sh ? th.textPrimary : th.textSecondary);
        clickTargets_.push_back({ sideBtn, [this]() { toggle_sidebar(); } });
        tooltipZones_.push_back({ sideBtn, L"", L"", L"Toggle Quick Access", L"Ctrl+B" });
        tx += 34.0f;
    }

    pane.tabBarContentStartX = tx;
    pane.tabRects.clear();
    pane.tabRects.reserve(pane.tabs.size());

    float ghostSum = 0.0f;
    for (const auto& g : pane.closingTabs) ghostSum += g.width;
    float availTabsW = std::max(60.0f, pane.tabBarRect.right() - tx - 42.0f - ghostSum);
    float baseTabW = std::min(210.0f, std::max(84.0f, availTabsW / std::max(1, (int)pane.tabs.size())));
    r_.push_clip(pane.tabBarRect);

    // Pre-compute animated tab rects (including closing-tab ghost widths so neighbors glide smoothly!)
    float curX = tx;
    for (int i = 0; i < (int)pane.tabs.size(); ++i) {
        for (const auto& g : pane.closingTabs) {
            if (g.beforeIdx == i) curX += g.width;
        }
        float p = std::clamp(pane.tabs[i]->tabAnimProgress, 0.0f, 1.0f);
        // Subtle FilePilot spring-out curve (snappy launch + silky settle!)
        float anim = ease_out_cubic(p);
        float drawW = std::max(14.0f, (baseTabW - 6.0f) * anim);
        pane.tabRects.push_back({ curX, pane.tabBarRect.y + 4.0f, drawW, 30.0f });
        curX += drawW + 6.0f;
    }
    for (const auto& g : pane.closingTabs) {
        if (g.beforeIdx >= (int)pane.tabs.size()) curX += g.width;
    }

    // Draw the smooth gliding curved active tab silhouette FIRST
    // - On newly opening tab: locks tightly to the growing tab width so borders, title & '×' slide out in unison!
    // - On switching existing tabs: glides smoothly horizontally between tabs!
    if (pane.activeTab >= 0 && pane.activeTab < (int)pane.tabRects.size()) {
        const RectF& targetTr = pane.tabRects[pane.activeTab];
        bool openingActive = (pane.tabs[pane.activeTab]->tabAnimProgress < 0.99f);
        if (openingActive || pane.activeTabVisualX < 0.0f || pane.activeTabVisualW <= 1.0f) {
            pane.activeTabVisualX = targetTr.x;
            pane.activeTabVisualW = targetTr.w;
        }
        RectF glideTr{ pane.activeTabVisualX, targetTr.y, std::max(24.0f, pane.activeTabVisualW), targetTr.h };
        r_.fill_curved_tab(glideTr, 8.0f, 6.0f, th.bgToolbar,
                           isActivePane ? th.border : D2D1::ColorF(th.border.r, th.border.g, th.border.b, 0.5f), true);
        if (isActivePane) {
            r_.fill_rounded_rect({ glideTr.x + 12.0f, glideTr.y + 1.0f, std::max(4.0f, glideTr.w - 24.0f), 2.0f }, 1.0f,
                                 D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.88f));
        }
    }

    for (int i = 0; i < (int)pane.tabs.size(); ++i) {
        const RectF& tr = pane.tabRects[i];
        float anim = ease_out_cubic(pane.tabs[i]->tabAnimProgress);
        bool sel = (i == pane.activeTab);
        bool hov = tr.contains(mouseX_, mouseY_);
        if (!sel && hov) {
            r_.fill_rounded_rect({ tr.x, tr.y + 2.0f, tr.w, tr.h - 5.0f }, 7.0f, th.bgHover);
        } else if (!sel && i > 0 && i - 1 != pane.activeTab) {
            r_.draw_line(tr.x - 3.0f, tr.y + 7.0f, tr.x - 3.0f, tr.bottom() - 8.0f, D2D1::ColorF(th.border.r, th.border.g, th.border.b, 0.55f));
        }

        // Slide content gently upward from +6px -> 0px as new tab pops in!
        float slideY = (1.0f - anim) * 5.0f;
        r_.push_clip(tr);
        if (tr.w > 48.0f) {
            RectF tIco{ tr.x + 10.0f, tr.y + 7.0f + slideY, 15.0f, 15.0f };
            if (pane.tabs[i]->path == L"This PC") {
                KnownPlace pcPl{ L"This PC", L"This PC", L"pc" };
                if (auto* pcb = get_or_request_place_icon(pcPl)) r_.draw_bitmap(pcb, tIco, anim, true);
                else r_.draw_styled_drive_icon(tIco, cfg_.iconStyle, true, true, 0.5f);
            } else {
                r_.draw_styled_folder_icon(tIco, cfg_.iconStyle, false);
            }
        }

        float titleLeft = (tr.w > 48.0f) ? (tr.x + 30.0f) : (tr.x + 8.0f);
        float closeReserve = (pane.tabs.size() > 1 && tr.w > 56.0f) ? 24.0f : 8.0f;
        D2D1_COLOR_F tcol = sel ? th.textPrimary : th.textSecondary;
        tcol.a *= anim;
        r_.draw_text(pane.tabs[i]->tab_title(), { titleLeft, tr.y + slideY, std::max(10.0f, tr.right() - titleLeft - closeReserve), tr.h - 2.0f },
                     tcol, sel ? r_.fmt_ui_bold() : r_.fmt_ui());

        // Close button ×
        if (pane.tabs.size() > 1 && tr.w > 56.0f && (sel || hov)) {
            RectF cx{ tr.right() - 22.0f, tr.y + 6.0f + slideY, 18.0f, 18.0f };
            bool chov = cx.contains(mouseX_, mouseY_);
            if (chov) r_.fill_rounded_rect(cx, 4.0f, th.bgHover);
            r_.draw_text(L"×", cx, chov ? th.textPrimary : th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({ cx, [this, paneIdx, i]() { activePane_ = paneIdx; close_tab(paneIdx, i); } });
        }
        r_.pop_clip();

        clickTargets_.push_back({ { tr.x, tr.y, std::max(8.0f, tr.w - ((pane.tabs.size() > 1 && (sel || hov)) ? 24.0f : 0.0f)), tr.h }, [this, paneIdx, i]() {
            close_popover();
            activePane_ = paneIdx;
            if (panes_[paneIdx]->activeTab != i) {
                panes_[paneIdx]->activeTab = i;
                start_anim_timer();
            }
            request_quick_look_for_cursor();
        } });
    }

    // "+" New Tab button (glides smoothly right as new tabs open and left as tabs close!)
    RectF plusBtn{ curX + 2.0f, pane.tabBarRect.y + 5.0f, 26.0f, 24.0f };
    bool pHov = plusBtn.contains(mouseX_, mouseY_);
    if (pHov) r_.fill_rounded_rect(plusBtn, 6.0f, th.bgHover);
    r_.draw_text(L"+", plusBtn, pHov ? th.textPrimary : th.textSecondary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ plusBtn, [this, paneIdx]() { close_popover(); activePane_ = paneIdx; open_new_tab(paneIdx, panes_[paneIdx]->tab().path); } });
    tooltipZones_.push_back({ plusBtn, L"", L"", L"Open New Tab", L"Ctrl+T" });

    r_.pop_clip();

    // 2. Navigation & Breadcrumb & Top-Right ⋮ Options Toolbar (36 dip)
    pane.toolbarRect = { pane.rect.x, pane.tabBarRect.bottom(), pane.rect.w, 36.0f };
    r_.fill_rect(pane.toolbarRect, th.bgToolbar);
    r_.draw_line(pane.toolbarRect.x, pane.toolbarRect.bottom() - 0.5f, pane.toolbarRect.right(), pane.toolbarRect.bottom() - 0.5f, th.border);

    auto drawToolBtn = [&](float x, float w, const wchar_t* lbl, bool active, std::function<void()> cb,
                           const wchar_t* tipCmd = nullptr, const wchar_t* tipKey = nullptr) {
        RectF br{ x, pane.toolbarRect.y + 5, w, 26 };
        bool hov = br.contains(mouseX_, mouseY_);
        if (active) r_.fill_rounded_rect(br, 6.0f, th.accentSoft);
        else if (hov) r_.fill_rounded_rect(br, 6.0f, th.bgHover);
        r_.draw_text(lbl, br, active ? th.accent : (hov ? th.textPrimary : th.textSecondary), r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ br, std::move(cb) });
        if (tipCmd) tooltipZones_.push_back({ br, L"", L"", tipCmd, tipKey ? tipKey : L"" });
    };

    float bx = pane.toolbarRect.x + 8.0f;
    drawToolBtn(bx, 26, L"←", false, [this, paneIdx]() { close_popover(); activePane_ = paneIdx; go_back(paneIdx); }, L"Go Back", L"Alt+Left"); bx += 28;
    drawToolBtn(bx, 26, L"→", false, [this, paneIdx]() { close_popover(); activePane_ = paneIdx; go_forward(paneIdx); }, L"Go Forward", L"Alt+Right"); bx += 28;
    drawToolBtn(bx, 26, L"↑", false, [this, paneIdx]() { close_popover(); activePane_ = paneIdx; go_up(paneIdx); }, L"Go Up", L"Alt+Up"); bx += 28;
    drawToolBtn(bx, 26, L"↻", false, [this, paneIdx]() { close_popover(); activePane_ = paneIdx; refresh_tab(paneIdx, panes_[paneIdx]->activeTab); }, L"Refresh", L"F5"); bx += 28;

    // Bookmark toggle icon [🔖] (matches Image 6!)
    bool isBookmarked = std::any_of(cfg_.bookmarks.begin(), cfg_.bookmarks.end(), [&](const std::wstring& b) {
        return _wcsicmp(b.c_str(), t.path.c_str()) == 0;
    });
    RectF bmBtn{ bx, pane.toolbarRect.y + 5, 26, 26 };
    bool bmHov = bmBtn.contains(mouseX_, mouseY_);
    if (isBookmarked) r_.fill_rounded_rect(bmBtn, 6.0f, th.accentSoft);
    else if (bmHov) r_.fill_rounded_rect(bmBtn, 6.0f, th.bgHover);
    r_.draw_icon_bookmark(bmBtn.inset(6, 5), isBookmarked, isBookmarked ? th.accent : (bmHov ? th.textPrimary : th.textSecondary));
    clickTargets_.push_back({ bmBtn, [this, paneIdx]() { close_popover(); activePane_ = paneIdx; toggle_bookmark(panes_[paneIdx]->tab().path); } });
    tooltipZones_.push_back({ bmBtn, isBookmarked ? L"Folder is bookmarked." : L"Bookmark this folder.", L"", L"Toggle Bookmark", L"Ctrl+D" });
    bx += 32;

    // Right-side action controls: [ ⋮ ] Top-Right Options Dropdown Menu (Image 8!) + subtle Shelf/Inspector/Git
    float rx = pane.toolbarRect.right() - 8.0f;

    // Far-right Three-Dots [ ⋮ ] Menu Button (exact Image 8 solid accent blue highlight when open!)
    rx -= 28.0f;
    pane.menuBtnRect = { rx, pane.toolbarRect.y + 5.0f, 28.0f, 26.0f };
    bool menuOpen = (popover_ == ActivePopover::PaneMenu && popoverPaneIdx_ == paneIdx);
    bool menuHov = pane.menuBtnRect.contains(mouseX_, mouseY_);
    if (menuOpen) {
        r_.fill_rounded_rect(pane.menuBtnRect, 6.0f, th.accent);
    } else if (menuHov) {
        r_.fill_rounded_rect(pane.menuBtnRect, 6.0f, th.bgHover);
    }
    r_.draw_icon_dots_vertical(pane.menuBtnRect.inset(6, 4), menuOpen ? D2D1::ColorF(1, 1, 1) : (menuHov ? th.textPrimary : th.textSecondary));
    clickTargets_.push_back({ pane.menuBtnRect, [this, paneIdx]() { open_pane_menu_popover(paneIdx); } });
    tooltipZones_.push_back({ pane.menuBtnRect, L"Pane actions, view toggles, and options.", L"", L"Pane Menu", L"" });
    rx -= 6.0f;

    if (paneIdx == 0 || splitMode_ == SplitMode::Single) {
        rx -= 26; drawToolBtn(rx, 26, L"⌘", false, [this]() { close_popover(); open_command_palette(); }, L"Command Palette", L"Ctrl+Shift+P"); rx -= 4;
        rx -= 52; drawToolBtn(rx, 52, L"Inspect", showInspector_, [this]() { close_popover(); toggle_inspector(); }, L"Toggle Inspector", L"Space"); rx -= 4;
        std::wstring shelfLbl = shelfPaths_.empty() ? L"Shelf" : (L"Shelf (" + std::to_wstring(shelfPaths_.size()) + L")");
        float sw = shelfPaths_.empty() ? 42.0f : 62.0f;
        rx -= sw; drawToolBtn(rx, sw, shelfLbl.c_str(), showShelf_, [this]() { close_popover(); showShelf_ = !showShelf_; }, L"Toggle File Shelf", L"Alt+S"); rx -= 6;
    }

    // Active Flattened Subfolders indicator pill when Ctrl+E is ON!
    if (t.flattenSubfolders && rx - bx > 200.0f) {
        float fw = 94.0f;
        rx -= fw;
        RectF fb{ rx, pane.toolbarRect.y + 6, fw, 24 };
        r_.fill_rounded_rect(fb, 5.0f, th.accentSoft);
        r_.stroke_rounded_rect(fb, 5.0f, D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.55f), 1.0f);
        r_.draw_text(L"Subfolders ON", fb, th.accent, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ fb, [this, paneIdx]() { toggle_flatten_subfolders(paneIdx); } });
        tooltipZones_.push_back({ fb, L"Showing files across all subfolders.", L"Click to collapse back to normal folder view.", L"Toggle Subfolders", L"Ctrl+E" });
        rx -= 6.0f;
    }

    // Optional Git Branch Pill inside toolbar when viewing a Git repository!
    if (cfg_.showGitStatus && !t.gitBranch.empty() && rx - bx > 200.0f) {
        std::wstring bTxt = L"⎇ " + t.gitBranch;
        float bw = std::clamp(r_.measure_text_width(bTxt, r_.fmt_small()) + 16.0f, 52.0f, 130.0f);
        rx -= bw;
        RectF br{ rx, pane.toolbarRect.y + 6, bw, 24 };
        r_.fill_rounded_rect(br, 5.0f, th.accentSoft);
        r_.draw_text(bTxt, br.inset(5, 0), th.accent, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        rx -= 6.0f;
    }

    // Interactive Breadcrumb / Path Bar in middle [bx .. rx] — smooth hover glow + click opens Zoom-In Path Navigator!
    RectF pathBar{ bx, pane.toolbarRect.y + 4, std::max(72.0f, rx - bx), 28 };
    pane.pathBarRect = pathBar;
    bool pathNavOpen = (popover_ == ActivePopover::PathNavigator && popoverPaneIdx_ == paneIdx);
    bool pathHov = pathBar.contains(mouseX_, mouseY_);
    float ph = (pathNavOpen) ? 1.0f : (pathHov ? std::max(0.25f, pathBarHoverAnim_) : 0.0f);

    // Subtle smooth hover scale-up/glow border on Path Bar
    RectF drawPathBar = pathBar;
    if (ph > 0.01f && !pathNavOpen) {
        drawPathBar = { pathBar.x - ph * 1.0f, pathBar.y - ph * 0.6f, pathBar.w + ph * 2.0f, pathBar.h + ph * 1.2f };
    }
    D2D1_COLOR_F pbBorder{
        th.border.r + (th.accent.r - th.border.r) * ph * 0.75f,
        th.border.g + (th.accent.g - th.border.g) * ph * 0.75f,
        th.border.b + (th.accent.b - th.border.b) * ph * 0.75f,
        1.0f
    };
    D2D1_COLOR_F pbBg{
        th.bgInput.r + (th.bgHover.r - th.bgInput.r) * ph * 0.28f,
        th.bgInput.g + (th.bgHover.g - th.bgInput.g) * ph * 0.28f,
        th.bgInput.b + (th.bgHover.b - th.bgInput.b) * ph * 0.28f,
        1.0f
    };
    r_.fill_rounded_rect(drawPathBar, 6.0f, pbBg);
    r_.stroke_rounded_rect(drawPathBar, 6.0f, pbBorder, pathNavOpen ? 1.4f : (1.0f + ph * 0.35f));

    // Build breadcrumb segments
    std::vector<std::pair<std::wstring, std::wstring>> crumbs;
    crumbs.emplace_back(L"This PC", L"This PC");
    if (t.path != L"This PC") {
        std::wstring cur = t.path;
        std::vector<std::pair<std::wstring, std::wstring>> rev;
        while (!cur.empty() && cur != L"This PC") {
            rev.emplace_back(filename_of(cur), cur);
            std::wstring p = parent_path(cur);
            if (p == cur) break;
            cur = p;
        }
        for (auto it = rev.rbegin(); it != rev.rend(); ++it) crumbs.push_back(*it);
    }

    // Reserve subtle right-side edit trigger zone so clicking right side ALWAYS opens Zoom-In Path Navigator even on long paths!
    float editZoneW = 28.0f;
    RectF crumbClip{ drawPathBar.x + 4.0f, drawPathBar.y, std::max(30.0f, drawPathBar.w - editZoneW - 6.0f), drawPathBar.h };
    r_.push_clip(crumbClip);

    std::vector<float> crumbW(crumbs.size(), 0.0f);
    float totalCrumbW = 0.0f;
    for (size_t i = 0; i < crumbs.size(); ++i) {
        bool isLast = (i + 1 == crumbs.size());
        IDWriteTextFormat* cfmt = isLast ? r_.fmt_ui_bold() : r_.fmt_small();
        crumbW[i] = std::min(isLast ? 280.0f : 160.0f, r_.measure_text_width(crumbs[i].first, cfmt) + 18.0f);
        totalCrumbW += crumbW[i] + (i > 0 ? 12.0f : 0.0f);
    }
    size_t startCrumb = 0;
    float availCrumbW = std::max(40.0f, crumbClip.w - 8.0f);
    while (startCrumb + 1 < crumbs.size() && totalCrumbW > availCrumbW) {
        totalCrumbW -= (crumbW[startCrumb] + 12.0f);
        ++startCrumb;
    }

    float cx = crumbClip.x + 2.0f;
    if (startCrumb > 0) {
        RectF ellR{ cx, drawPathBar.y + 3, 22, drawPathBar.h - 6 };
        if (ellR.contains(mouseX_, mouseY_)) r_.fill_rounded_rect(ellR, 4.0f, th.bgHover);
        r_.draw_text(L"…", ellR, th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        std::wstring upNav = crumbs[startCrumb - 1].second;
        clickTargets_.push_back({ ellR, [this, paneIdx, upNav]() {
            close_popover();
            activePane_ = paneIdx;
            navigate_tab(paneIdx, panes_[paneIdx]->activeTab, upNav, true);
        } });
        cx += 22.0f;
        r_.draw_chevron(cx + 4, drawPathBar.y + drawPathBar.h * 0.5f, 6.0f, 0, th.textMuted);
        cx += 12.0f;
    }
    for (size_t i = startCrumb; i < crumbs.size(); ++i) {
        if (i > startCrumb) {
            r_.draw_chevron(cx + 4, drawPathBar.y + drawPathBar.h * 0.5f, 6.0f, 0, th.textMuted);
            cx += 12.0f;
        }
        bool isLast = (i + 1 == crumbs.size());
        IDWriteTextFormat* cfmt = isLast ? r_.fmt_ui_bold() : r_.fmt_small();
        float cw = isLast ? std::min(crumbW[i], std::max(48.0f, crumbClip.right() - cx - 2.0f)) : crumbW[i];
        RectF cr{ cx, drawPathBar.y + 3, cw, drawPathBar.h - 6 };
        bool chov = cr.contains(mouseX_, mouseY_);
        if (chov) r_.fill_rounded_rect(cr, 4.0f, th.bgHover);
        r_.draw_text(crumbs[i].first, cr.inset(6, 0), isLast ? th.textPrimary : th.textSecondary, cfmt);
        std::wstring navTarget = crumbs[i].second;
        if (isLast) {
            // Clicking the active last segment OR empty space opens the Zoom-In Path Navigator Popup!
            clickTargets_.push_back({ cr, [this, paneIdx]() { open_path_navigator(paneIdx); } });
        } else {
            clickTargets_.push_back({ cr, [this, paneIdx, navTarget]() {
                close_popover();
                activePane_ = paneIdx;
                navigate_tab(paneIdx, panes_[paneIdx]->activeTab, navTarget, true);
            } });
        }
        cx += cw;
    }
    r_.pop_clip();

    // Open area + right edit chevron inside path bar launches Zoom-In Path Navigator Popup!
    RectF emptyPath{ std::min(cx, drawPathBar.right() - editZoneW), drawPathBar.y,
                     std::max(editZoneW, drawPathBar.right() - std::min(cx, drawPathBar.right() - editZoneW)), drawPathBar.h };
    r_.draw_chevron(drawPathBar.right() - 13.0f, drawPathBar.y + drawPathBar.h * 0.5f, 6.0f, 1, ph > 0.2f ? th.accent : th.textMuted);
    clickTargets_.push_back({ emptyPath, [this, paneIdx]() { open_path_navigator(paneIdx); } });
    tooltipZones_.push_back({ emptyPath, L"Edit path or browse folders quickly.", L"", L"Path Navigator", L"Ctrl+L" });

    // 3. Optional Virtual ZIP Banner + Dynamic Resizable Column Header (Details & Tree views)
    float contentTop = pane.toolbarRect.bottom();
    if (is_virtual_zip_path(t.path)) {
        RectF zb{ pane.rect.x, contentTop, pane.rect.w, 28.0f };
        r_.fill_rect(zb, th.accentSoft);
        r_.draw_line(zb.x, zb.bottom() - 0.5f, zb.right(), zb.bottom() - 0.5f, th.border);
        r_.draw_text(L"Browsing inside ZIP Archive (read-only virtual view)", { zb.x + 12, zb.y, zb.w - 160, zb.h }, th.accent, r_.fmt_small());
        RectF exBtn{ zb.right() - 134, zb.y + 3, 124, 22 };
        r_.fill_rounded_rect(exBtn, 4.0f, exBtn.contains(mouseX_, mouseY_) ? th.accent : th.bgCard);
        r_.draw_text(L"Extract Archive", exBtn, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        std::wstring zpath = t.path;
        clickTargets_.push_back({ exBtn, [this, zpath]() {
            std::wstring arch, inner;
            if (split_virtual_zip_path(zpath, arch, inner)) {
                std::wstring stem = filename_of(arch);
                size_t dot = stem.find_last_of(L'.');
                if (dot != std::wstring::npos && dot > 0) stem = stem.substr(0, dot);
                std::wstring dest = join_path(parent_path(arch), stem);
                show_toast(L"Extracting " + filename_of(arch) + L"...");
                pool_->submit(ThreadPool::Priority::Normal, [this, arch, dest]() {
                    auto res = extract_archive_to_dir(arch, dest);
                    { std::lock_guard<std::mutex> lk(pendingMu_); pendingArchiveOp_ = std::move(res); }
                    if (hwnd_) PostMessageW(hwnd_, WM_APP_ARCHIVE_OP_DONE, 0, 0);
                });
            }
        } });
        contentTop = zb.bottom();
    }

    pane.colDividers.clear();
    bool isThisPc = (t.path == L"This PC");
    if (t.viewMode == ViewMode::Details || t.viewMode == ViewMode::Tree) {
        pane.headerRect = { pane.rect.x, contentTop, pane.rect.w, 26.0f };
        r_.fill_rect(pane.headerRect, th.bgToolbar);
        r_.draw_line(pane.headerRect.x, pane.headerRect.bottom() - 0.5f, pane.headerRect.right(), pane.headerRect.bottom() - 0.5f, th.border);
        contentTop = pane.headerRect.bottom();

        if (isThisPc && t.viewMode == ViewMode::Details) {
            // Dedicated FilePilot "This PC" Drive Columns (Image 4: Name | Type | File System | Free Space | Size | Percent Full!)
            float w = pane.headerRect.w - 14.0f;
            float colNameW = std::clamp(w * 0.24f, 150.0f, 260.0f);
            float colTypeW = std::clamp(w * 0.11f, 84.0f, 130.0f);
            float colFsW   = std::clamp(w * 0.09f, 70.0f, 110.0f);
            float colFreeW = std::clamp(w * 0.10f, 78.0f, 115.0f);
            float colSizeW = std::clamp(w * 0.10f, 78.0f, 115.0f);
            float colPctW  = std::max(120.0f, w - (colNameW + colTypeW + colFsW + colFreeW + colSizeW));
            struct PcCol { const wchar_t* lbl; float cw; };
            PcCol pcols[] = {
                { L"Name", colNameW }, { L"Type", colTypeW }, { L"File System", colFsW },
                { L"Free Space", colFreeW }, { L"Size", colSizeW }, { L"Percent Full", colPctW }
            };
            float hx = pane.headerRect.x;
            for (int ci = 0; ci < 6; ++ci) {
                if (ci > 0) r_.draw_line(hx, pane.headerRect.y + 5, hx, pane.headerRect.bottom() - 5, th.border);
                r_.draw_text(pcols[ci].lbl, { hx + 10.0f, pane.headerRect.y, std::max(10.0f, pcols[ci].cw - 14.0f), 26.0f },
                             ci == 0 ? th.textPrimary : th.textSecondary, r_.fmt_small());
                hx += pcols[ci].cw;
            }
        } else {
            auto cols = compute_pane_columns(pane);
            for (size_t ci = 0; ci < cols.size(); ++ci) {
                const auto& c = cols[ci];
                RectF cr{ c.x, pane.headerRect.y, c.w, 26.0f };
                bool active = (t.sortCol == c.col);
                bool hov = cr.contains(mouseX_, mouseY_) && (ci == 0 || std::abs(mouseX_ - c.x) > 4.0f);
                if (hov) r_.fill_rect(cr, th.bgHover);
                if (ci > 0) {
                    r_.draw_line(c.x, cr.y + 5, c.x, cr.bottom() - 5, th.border);
                    pane.colDividers.emplace_back(c.x, c.col);
                }
                std::wstring lbl = c.title;
                if (active) lbl += (t.sortAsc ? L" ▲" : L" ▼");
                r_.draw_text(lbl, cr.inset(8, 0), active ? th.textPrimary : th.textSecondary, r_.fmt_small(),
                             c.rightAlign ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
                SortColumn sc = c.col;
                RectF clickR = (ci > 0) ? RectF{ cr.x + 5.0f, cr.y, std::max(8.0f, cr.w - 5.0f), cr.h } : cr;
                clickTargets_.push_back({ clickR, [this, paneIdx, sc]() {
                    close_popover();
                    activePane_ = paneIdx;
                    sort_pane_by(paneIdx, sc);
                } });
            }
        }
    } else {
        pane.headerRect = { 0, 0, 0, 0 };
    }

    // Content canvas extends FULL height to pane bottom (sleek floating pills overlay only bottom corners!)
    pane.filterBarRect = { 0, 0, 0, 0 };
    pane.contentRect = { pane.rect.x, contentTop, pane.rect.w, std::max(20.0f, pane.rect.bottom() - contentTop) };

    if (t.loading && !t.snapshot) {
        // Defer showing "Loading..." by 90ms so fast local folders & new tabs NEVER flash/flicker!
        if (GetTickCount64() - t.loadingStartTick > 90) {
            r_.draw_text(L"Loading folder...", pane.contentRect, th.textMuted, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    } else if (t.snapshot && !t.snapshot->errorMsg.empty()) {
        r_.draw_text(t.snapshot->errorMsg, pane.contentRect, th.warning, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        if (isThisPc && t.viewMode == ViewMode::Details) render_pane_this_pc_details(paneIdx, pane, t);
        else if (isThisPc && t.viewMode == ViewMode::Grid) render_pane_this_pc_grid(paneIdx, pane, t);
        else if (t.viewMode == ViewMode::Details) render_pane_details(paneIdx, pane, t);
        else if (t.viewMode == ViewMode::Grid) render_pane_grid(paneIdx, pane, t);
        else if (t.viewMode == ViewMode::Columns) render_pane_columns(paneIdx, pane, t);
        else render_pane_tree(paneIdx, pane, t);
    }

    // 4. Floating Corner Pills (Bottom-Left Filter Pill & Bottom-Right Controls Pill — exact match to Images 1-5!)
    render_pane_floating_pills(paneIdx, pane, t);
}

void App::render_scrollbar(int paneIdx, PaneState& pane, TabState& t, float totalH) {
    const auto& th = r_.theme();
    pane.scrollTotalH = totalH;
    if (totalH <= pane.contentRect.h + 1.0f) {
        pane.scrollbarRect = { 0, 0, 0, 0 };
        pane.scrollThumbRect = { 0, 0, 0, 0 };
        return;
    }
    pane.scrollbarRect = { pane.contentRect.right() - 12.0f, pane.contentRect.y, 12.0f, pane.contentRect.h };
    bool activeDrag = (draggingScrollPane_ == paneIdx);
    bool hoverTrack = pane.scrollbarRect.contains(mouseX_, mouseY_);
    float ratio = pane.contentRect.h / totalH;
    float sbH = std::max(28.0f, pane.contentRect.h * ratio);
    float maxScroll = std::max(1.0f, totalH - pane.contentRect.h);
    float sbY = pane.contentRect.y + std::clamp(t.scrollY / maxScroll, 0.0f, 1.0f) * (pane.contentRect.h - sbH);
    float thumbW = (activeDrag || hoverTrack) ? 8.0f : 4.5f;
    pane.scrollThumbRect = { pane.contentRect.right() - thumbW - 2.0f, sbY, thumbW, sbH };
    if (activeDrag || hoverTrack) {
        r_.fill_rect(pane.scrollbarRect, D2D1::ColorF(th.border.r, th.border.g, th.border.b, 0.25f));
    }
    r_.fill_rounded_rect(pane.scrollThumbRect, thumbW * 0.5f, activeDrag ? th.accent : (hoverTrack ? th.textSecondary : th.border));
}

void App::render_pane_details(int paneIdx, PaneState& pane, TabState& t) {
    const auto& th = r_.theme();
    const auto& entries = t.active_entries();
    const float rh = row_height();
    bool isActivePane = (paneIdx == activePane_);

    r_.push_clip(pane.contentRect);
    if (t.rows.empty()) {
        pane.scrollbarRect = pane.scrollThumbRect = { 0, 0, 0, 0 };
        r_.draw_text(t.filterInput.text.empty() ? L"This folder is empty" : L"No matching files",
                     pane.contentRect, th.textMuted, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
        r_.pop_clip();
        return;
    }

    auto cols = compute_pane_columns(pane);
    float nameColW = cols.empty() ? pane.contentRect.w : cols[0].w;
    uint64_t maxSz = t.snapshot ? t.snapshot->maxEntrySize : 0;
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    uint64_t now100ns = ((uint64_t)nowFt.dwHighDateTime << 32) | nowFt.dwLowDateTime;
    bool allowHover = !marqueeActive_ && popover_ == ActivePopover::None && overlay_ == ActiveOverlay::None &&
                      !pane.filterPillRect.contains(mouseX_, mouseY_) && !pane.bottomRightPillRect.contains(mouseX_, mouseY_);

    int firstVis = std::max(0, (int)(t.scrollY / rh));
    int lastVis  = std::min((int)t.rows.size() - 1, (int)((t.scrollY + pane.contentRect.h) / rh) + 1);

    for (int i = firstVis; i <= lastVis; ++i) {
        const auto& fr = t.rows[i];
        const auto& e = entries[fr.entryIdx];
        float ry = pane.contentRect.y + i * rh - t.scrollY;
        RectF rr{ pane.contentRect.x + 4, ry + 1, pane.contentRect.w - 16, rh - 2 };

        bool isSel = (t.selectedPaths.count(e.fullPath) > 0);
        bool isCur = (i == t.cursorRow);
        bool isHov = allowHover && pane.contentRect.contains(mouseX_, mouseY_) && rr.contains(mouseX_, mouseY_);
        bool isRec = cfg_.highlightRecents && !e.isDrive && is_recent_filetime(e.modified, now100ns);

        if (isSel) r_.fill_rounded_rect(rr, 4.0f, isActivePane ? th.bgSelected : th.bgSelectedInactive);
        else if (isHov) r_.fill_rounded_rect(rr, 4.0f, th.bgHover);
        else if (isRec) r_.fill_rounded_rect(rr, 4.0f, D2D1::ColorF(th.success.r, th.success.g, th.success.b, 0.11f));
        else if (cfg_.alternatingRows && (i & 1)) r_.fill_rect({ pane.contentRect.x, ry, pane.contentRect.w, rh }, th.bgRowAlt);

        if (isCur && isActivePane) {
            r_.stroke_rounded_rect(rr, 4.0f, th.borderFocus, 1.0f);
        } else if (isRec && !isSel) {
            r_.fill_rect({ rr.x, rr.y + 3.0f, 2.5f, rr.h - 6.0f }, th.success);
        }

        // System icon or live 34x34 media thumbnail in Comfortable List density!
        bool useListThumb = (cfg_.listDensity == 2) && !e.isDir && !e.isDrive;
        float icoSz = (cfg_.listDensity == 2) ? 34.0f : ((cfg_.listDensity == 0) ? 15.0f : 18.0f);
        RectF icoRect{ pane.contentRect.x + 12, ry + (rh - icoSz) * 0.5f, icoSz, icoSz };
        ID2D1Bitmap1* icoBmp = useListThumb
            ? get_or_request_thumb(e, t.thumbGen, t.thumbGen->load(std::memory_order_relaxed), ThreadPool::Priority::Urgent)
            : get_or_request_icon(e, false);
        if (icoBmp) {
            r_.draw_bitmap(icoBmp, icoRect, e.isHidden ? 0.55f : 1.0f, true);
        } else if (e.isDrive) {
            r_.draw_drive_glyph(icoRect, e.driveIsSsd, th.accent);
        } else if (e.isDir) {
            r_.draw_folder_glyph(icoRect, D2D1::ColorF(0.95f, 0.76f, 0.28f));
        } else {
            r_.draw_file_glyph(icoRect, th.textSecondary);
        }

        float textStartX = icoRect.right() + 8.0f;
        if (e.cloud != CloudStatus::None) {
            r_.draw_cloud_badge({ textStartX, ry + (rh - 14.0f) * 0.5f, 14.0f, 14.0f }, e.cloud);
            textStartX += 18.0f;
        }
        float gitW = (cfg_.showGitStatus && e.gitStatus != GitStatus::None) ? 20.0f : 0.0f;

        RectF nameRect{ textStartX, ry, std::max(40.0f, (pane.contentRect.x + nameColW) - textStartX - 6.0f - gitW), rh };
        if (t.renaming && _wcsicmp(t.renameTargetPath.c_str(), e.fullPath.c_str()) == 0) {
            t.renameInput.render(r_, nameRect.inset(0, 2.0f), r_.fmt_ui());
        } else {
            D2D1_COLOR_F nc = e.isDir ? th.textFolder : (isRec ? th.success : th.textPrimary);
            if (e.isHidden) nc.a = 0.6f;
            std::wstring dispName = display_name_of(e, cfg_.showExtensions);
            if (fr.matchPositions.empty()) {
                r_.draw_text(dispName, nameRect, nc, r_.fmt_ui());
            } else if (cfg_.showExtensions) {
                r_.draw_text_highlighted(dispName, nameRect, nc, th.textMatch, fr.matchPositions, r_.fmt_ui());
            } else {
                std::vector<uint32_t> clamped;
                for (uint32_t mp : fr.matchPositions) if (mp < dispName.size()) clamped.push_back(mp);
                r_.draw_text_highlighted(dispName, nameRect, nc, th.textMatch, clamped, r_.fmt_ui());
            }
        }
        if (gitW > 0.0f) {
            r_.draw_git_badge({ pane.contentRect.x + nameColW - 22.0f, ry + (rh - 16.0f) * 0.5f, 16.0f, 16.0f }, e.gitStatus);
        }

        // Dynamic optional columns (with FilePilot-style proportional inline Size Bars!)
        for (size_t ci = 1; ci < cols.size(); ++ci) {
            const auto& c = cols[ci];
            RectF cell{ c.x + 8, ry, std::max(10.0f, c.w - 16), rh };
            if (c.col == SortColumn::Type) {
                r_.draw_text(e.typeLabel, cell, th.textSecondary, r_.fmt_small());
            } else if (c.col == SortColumn::Modified) {
                r_.draw_text(e.modText, cell, th.textSecondary, r_.fmt_small());
            } else if (c.col == SortColumn::Created) {
                r_.draw_text(e.createdText, cell, th.textSecondary, r_.fmt_small());
            } else if (c.col == SortColumn::Extension) {
                r_.draw_text(e.ext.empty() ? L"--" : e.ext, cell, th.textMuted, r_.fmt_small());
            } else if (c.col == SortColumn::Attributes) {
                r_.draw_text(e.attrText, cell, th.textMuted, r_.fmt_mono());
            } else if (c.col == SortColumn::Size) {
                if (cfg_.showSizeBars && !e.isDrive && maxSz > 0 && e.size > 0 && (!e.isDir || e.folderSizeComputed)) {
                    r_.draw_size_bar({ c.x + 6, ry, std::max(12.0f, c.w - 14), rh }, (float)e.size / (float)maxSz, e.isDir);
                }
                r_.draw_text(e.sizeText, cell, e.folderSizeComputed ? th.accent : th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
        }
    }

    // Marquee rubber-band selection overlay
    if (marqueeActive_ && marqueePaneIdx_ == paneIdx) {
        float x0 = std::min(marqueeStartX_, marqueeCurX_), y0 = std::min(marqueeStartY_, marqueeCurY_);
        float x1 = std::max(marqueeStartX_, marqueeCurX_), y1 = std::max(marqueeStartY_, marqueeCurY_);
        RectF mr{ x0, y0, std::max(1.0f, x1 - x0), std::max(1.0f, y1 - y0) };
        r_.fill_rect(mr, D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.18f));
        r_.stroke_rect(mr, th.accent, 1.2f);
    }

    render_scrollbar(paneIdx, pane, t, t.rows.size() * rh + 40.0f);
    r_.pop_clip();
}

// =========================================================================
// Dedicated High-Quality "This PC" Views (Details w/ Percent Full Bars & High-DPI Zoomable Grid!)
// =========================================================================
void App::render_pane_this_pc_details(int paneIdx, PaneState& pane, TabState& t) {
    const auto& th = r_.theme();
    const auto& entries = t.active_entries();
    const float rh = std::max(30.0f, row_height());
    bool isActivePane = (paneIdx == activePane_);

    r_.push_clip(pane.contentRect);
    if (t.rows.empty()) {
        r_.draw_text(L"No drives detected", pane.contentRect, th.textMuted, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
        r_.pop_clip();
        return;
    }

    float w = pane.contentRect.w - 14.0f;
    float colNameW = std::clamp(w * 0.24f, 150.0f, 260.0f);
    float colTypeW = std::clamp(w * 0.11f, 84.0f, 130.0f);
    float colFsW   = std::clamp(w * 0.09f, 70.0f, 110.0f);
    float colFreeW = std::clamp(w * 0.10f, 78.0f, 115.0f);
    float colSizeW = std::clamp(w * 0.10f, 78.0f, 115.0f);
    float colPctW  = std::max(120.0f, w - (colNameW + colTypeW + colFsW + colFreeW + colSizeW));

    bool allowHover = !marqueeActive_ && popover_ == ActivePopover::None && overlay_ == ActiveOverlay::None &&
                      !pane.filterPillRect.contains(mouseX_, mouseY_) && !pane.bottomRightPillRect.contains(mouseX_, mouseY_);
    float rowRad = r_.card_radius(cfg_.cardShape, 5.0f);

    for (int i = 0; i < (int)t.rows.size(); ++i) {
        const auto& e = entries[t.rows[i].entryIdx];
        float ry = pane.contentRect.y + i * rh - t.scrollY;
        if (ry + rh < pane.contentRect.y || ry > pane.contentRect.bottom()) continue;
        RectF rr{ pane.contentRect.x + 4.0f, ry + 1.0f, pane.contentRect.w - 16.0f, rh - 2.0f };

        bool isSel = (t.selectedPaths.count(e.fullPath) > 0);
        bool isCur = (i == t.cursorRow);
        bool isHov = allowHover && pane.contentRect.contains(mouseX_, mouseY_) && rr.contains(mouseX_, mouseY_);

        if (isSel) r_.fill_rounded_rect(rr, rowRad, isActivePane ? th.bgSelected : th.bgSelectedInactive);
        else if (isHov) r_.fill_rounded_rect(rr, rowRad, th.bgHover);
        else if (cfg_.alternatingRows && (i & 1)) r_.fill_rect({ pane.contentRect.x, ry, pane.contentRect.w, rh }, th.bgRowAlt);
        if (isCur && isActivePane) r_.stroke_rounded_rect(rr, rowRad, th.borderFocus, 1.1f);

        float usedRatio = (e.driveTotal > 0) ? std::clamp(1.0f - (float)e.driveFree / (float)e.driveTotal, 0.0f, 1.0f) : 0.0f;
        bool isSys = (!e.fullPath.empty() && towupper(e.fullPath[0]) == L'C');

        float x = pane.contentRect.x;
        // 1. Name + Original Windows (or Styled) Drive Icon
        RectF icoR{ x + 12.0f, ry + (rh - 20.0f) * 0.5f, 20.0f, 20.0f };
        if (cfg_.iconStyle == IconStyle::WindowsOriginal) {
            if (auto* dbmp = get_or_request_drive_icon(e.fullPath, false)) {
                r_.draw_bitmap(dbmp, icoR, 1.0f, true);
            } else {
                r_.draw_styled_drive_icon(icoR, IconStyle::Modern3D, e.driveIsSsd, isSys, usedRatio);
            }
        } else {
            r_.draw_styled_drive_icon(icoR, cfg_.iconStyle, e.driveIsSsd, isSys, usedRatio);
        }
        r_.draw_text(e.name, { icoR.right() + 8.0f, ry, std::max(40.0f, colNameW - 44.0f), rh }, th.textPrimary, r_.fmt_ui());
        x += colNameW;

        // 2. Type
        r_.draw_text(e.driveTypeName.empty() ? L"Local Disk" : e.driveTypeName, { x + 10.0f, ry, colTypeW - 14.0f, rh }, th.textSecondary, r_.fmt_small());
        x += colTypeW;

        // 3. File System
        r_.draw_text(e.driveFs.empty() ? L"--" : e.driveFs, { x + 10.0f, ry, colFsW - 14.0f, rh }, th.textSecondary, r_.fmt_small());
        x += colFsW;

        // 4. Free Space
        std::wstring freeStr = (e.driveTotal > 0) ? format_bytes(e.driveFree) : L"--";
        r_.draw_text(freeStr, { x + 10.0f, ry, colFreeW - 14.0f, rh }, th.textSecondary, r_.fmt_small());
        x += colFreeW;

        // 5. Total Size
        std::wstring totStr = (e.driveTotal > 0) ? format_bytes(e.driveTotal) : L"--";
        r_.draw_text(totStr, { x + 10.0f, ry, colSizeW - 14.0f, rh }, th.textSecondary, r_.fmt_small());
        x += colSizeW;

        // 6. Full-Width Accurate "Percent Full" Storage Bar (Image 4 exact style!)
        if (e.driveTotal > 0) {
            RectF barR{ x + 8.0f, ry + 5.0f, std::max(60.0f, colPctW - 20.0f), rh - 10.0f };
            float bRad = (cfg_.cardShape == CardShape::Sharp) ? 2.0f : 4.0f;
            r_.fill_rounded_rect(barR, bRad, th.bgInput);
            r_.stroke_rounded_rect(barR, bRad, th.border, 1.0f);
            D2D1_COLOR_F fillCol = r_.storage_bar_color(cfg_.storageBarStyle, usedRatio);
            r_.push_clip(barR);
            r_.fill_rounded_rect({ barR.x, barR.y, std::max(4.0f, barR.w * usedRatio), barR.h }, bRad, fillCol);
            r_.pop_clip();
            wchar_t pbuf[32];
            swprintf_s(pbuf, L"%.1f%%", usedRatio * 100.0f);
            r_.draw_text(pbuf, barR, D2D1::ColorF(1, 1, 1, 0.96f), r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
    render_scrollbar(paneIdx, pane, t, t.rows.size() * rh + 40.0f);
    r_.pop_clip();
}

void App::render_pane_this_pc_grid(int paneIdx, PaneState& pane, TabState& t) {
    const auto& th = r_.theme();
    const auto& entries = t.active_entries();
    bool isActivePane = (paneIdx == activePane_);

    int cols = 1;
    float cellW = 200.0f, cellH = 200.0f;
    this_pc_grid_metrics(pane.contentRect.w, cols, cellW, cellH);
    float iconSz = std::clamp(displayGridThumbSize_, 64.0f, 300.0f);
    float cardRad = r_.card_radius(cfg_.cardShape, 9.0f);
    bool allowHover = !marqueeActive_ && popover_ == ActivePopover::None && overlay_ == ActiveOverlay::None &&
                      !pane.filterPillRect.contains(mouseX_, mouseY_) && !pane.bottomRightPillRect.contains(mouseX_, mouseY_);

    r_.push_clip(pane.contentRect);
    int totalRows = ((int)t.rows.size() + cols - 1) / cols;
    float startX = pane.contentRect.x + 12.0f;

    for (int i = 0; i < (int)t.rows.size(); ++i) {
        int row = i / cols, col = i % cols;
        const auto& e = entries[t.rows[i].entryIdx];
        RectF card{ startX + col * cellW + 6.0f, pane.contentRect.y + row * cellH - t.scrollY + 8.0f, cellW - 12.0f, cellH - 12.0f };
        if (card.bottom() < pane.contentRect.y || card.y > pane.contentRect.bottom()) continue;

        bool isSel = (t.selectedPaths.count(e.fullPath) > 0);
        bool isCur = (i == t.cursorRow);
        bool isHov = allowHover && pane.contentRect.contains(mouseX_, mouseY_) && card.contains(mouseX_, mouseY_);

        if (isSel) r_.fill_rounded_rect(card, cardRad, isActivePane ? th.bgSelected : th.bgSelectedInactive);
        else if (isHov) {
            r_.fill_rounded_rect(card, cardRad, th.bgHover);
            r_.stroke_rounded_rect(card, cardRad, th.border, 1.0f);
        }
        if (isCur && isActivePane) r_.stroke_rounded_rect(card, cardRad, th.borderFocus, 1.4f);

        float usedRatio = (e.driveTotal > 0) ? std::clamp(1.0f - (float)e.driveFree / (float)e.driveTotal, 0.0f, 1.0f) : 0.0f;
        bool isSys = (!e.fullPath.empty() && towupper(e.fullPath[0]) == L'C');

        // Ultra-Sharp 256x256 SHIL_JUMBO Windows Original Drive Icon (or High-DPI Vector Icon Style) at ALL zooms!
        float pop = isHov ? 3.0f : 0.0f;
        RectF icoR{ card.x + (card.w - iconSz) * 0.5f - pop, card.y + 8.0f - pop * 0.5f, iconSz + pop * 2.0f, iconSz - 6.0f + pop * 1.4f };
        if (cfg_.iconStyle == IconStyle::WindowsOriginal) {
            if (auto* jbmp = get_or_request_drive_icon(e.fullPath, true)) {
                r_.draw_bitmap(jbmp, icoR, 1.0f, true, true /*HIGH_QUALITY_CUBIC crisp at every zoom!*/);
            } else {
                r_.draw_styled_drive_icon(icoR, IconStyle::Modern3D, e.driveIsSsd, isSys, usedRatio);
            }
        } else {
            r_.draw_styled_drive_icon(icoR, cfg_.iconStyle, e.driveIsSsd, isSys, usedRatio);
        }

        // Drive Label
        float textY = card.y + iconSz + 6.0f;
        r_.draw_text(e.name, { card.x + 8.0f, textY, card.w - 16.0f, 20.0f }, th.textPrimary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);

        // Accurate Storage Capacity Bar (exact match to Image 5!)
        if (e.driveTotal > 0) {
            RectF barR{ card.x + 12.0f, textY + 23.0f, std::max(40.0f, card.w - 24.0f), 11.0f };
            float bRad = (cfg_.cardShape == CardShape::Sharp) ? 2.0f : 4.0f;
            r_.fill_rounded_rect(barR, bRad, D2D1::ColorF(th.border.r, th.border.g, th.border.b, 0.65f));
            D2D1_COLOR_F barCol = r_.storage_bar_color(cfg_.storageBarStyle, usedRatio);
            r_.push_clip(barR);
            r_.fill_rounded_rect({ barR.x, barR.y, std::max(4.0f, barR.w * usedRatio), barR.h }, bRad, barCol);
            r_.pop_clip();

            std::wstring sub = format_bytes(e.driveFree) + L" free of " + format_bytes(e.driveTotal) + L" (" + (e.driveFs.empty() ? L"NTFS" : e.driveFs) + L")";
            r_.draw_text(sub, { card.x + 6.0f, barR.bottom() + 4.0f, card.w - 12.0f, 16.0f }, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    render_scrollbar(paneIdx, pane, t, totalRows * cellH + 40.0f);
    r_.pop_clip();
}

void App::render_pane_tree(int paneIdx, PaneState& pane, TabState& t) {
    const auto& th = r_.theme();
    const auto& entries = t.active_entries();
    const float rh = row_height();
    bool isActivePane = (paneIdx == activePane_);

    r_.push_clip(pane.contentRect);
    auto cols = compute_pane_columns(pane);
    float nameColW = cols.empty() ? pane.contentRect.w : cols[0].w;
    uint64_t maxSz = t.snapshot ? t.snapshot->maxEntrySize : 0;
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    uint64_t now100ns = ((uint64_t)nowFt.dwHighDateTime << 32) | nowFt.dwLowDateTime;
    bool allowHover = !marqueeActive_ && popover_ == ActivePopover::None && overlay_ == ActiveOverlay::None &&
                      !pane.filterPillRect.contains(mouseX_, mouseY_) && !pane.bottomRightPillRect.contains(mouseX_, mouseY_);

    int firstVis = std::max(0, (int)(t.scrollY / rh));
    int lastVis  = std::min((int)t.rows.size() - 1, (int)((t.scrollY + pane.contentRect.h) / rh) + 1);

    for (int i = firstVis; i <= lastVis; ++i) {
        const auto& fr = t.rows[i];
        const auto& e = entries[fr.entryIdx];
        float ry = pane.contentRect.y + i * rh - t.scrollY;
        RectF rr{ pane.contentRect.x + 4, ry + 1, pane.contentRect.w - 16, rh - 2 };

        bool isSel = (t.selectedPaths.count(e.fullPath) > 0);
        bool isCur = (i == t.cursorRow);
        bool isHov = allowHover && pane.contentRect.contains(mouseX_, mouseY_) && rr.contains(mouseX_, mouseY_);
        bool isRec = cfg_.highlightRecents && !e.isDrive && is_recent_filetime(e.modified, now100ns);

        if (isSel) r_.fill_rounded_rect(rr, 4.0f, isActivePane ? th.bgSelected : th.bgSelectedInactive);
        else if (isHov) r_.fill_rounded_rect(rr, 4.0f, th.bgHover);
        else if (isRec) r_.fill_rounded_rect(rr, 4.0f, D2D1::ColorF(th.success.r, th.success.g, th.success.b, 0.11f));
        if (isCur && isActivePane) r_.stroke_rounded_rect(rr, 4.0f, th.borderFocus, 1.0f);

        float indent = 12.0f + e.treeDepth * 18.0f;
        if (e.isDir) {
            r_.draw_chevron(pane.contentRect.x + indent, ry + rh * 0.5f, 7.0f, e.treeExpanded ? 1 : 0, th.textSecondary);
        }
        RectF icoRect{ pane.contentRect.x + indent + 12.0f, ry + (rh - 18.0f) * 0.5f, 18.0f, 18.0f };
        if (auto* bmp = get_or_request_icon(e, false)) r_.draw_bitmap(bmp, icoRect);
        else if (e.isDir) r_.draw_folder_glyph(icoRect, D2D1::ColorF(0.95f, 0.76f, 0.28f));
        else r_.draw_file_glyph(icoRect, th.textSecondary);

        RectF nameRect{ icoRect.right() + 7.0f, ry, std::max(40.0f, (pane.contentRect.x + nameColW) - (icoRect.right() + 12.0f)), rh };
        std::wstring dispName = display_name_of(e, cfg_.showExtensions);
        D2D1_COLOR_F nc = e.isDir ? th.textFolder : (isRec ? th.success : th.textPrimary);
        if (fr.matchPositions.empty() || !cfg_.showExtensions) r_.draw_text(dispName, nameRect, nc, r_.fmt_ui());
        else r_.draw_text_highlighted(dispName, nameRect, nc, th.textMatch, fr.matchPositions, r_.fmt_ui());

        for (size_t ci = 1; ci < cols.size(); ++ci) {
            const auto& c = cols[ci];
            RectF cell{ c.x + 6, ry, std::max(10.0f, c.w - 14), rh };
            if (c.col == SortColumn::Type) r_.draw_text(e.typeLabel, cell, th.textSecondary, r_.fmt_small());
            else if (c.col == SortColumn::Modified) r_.draw_text(e.modText, cell, th.textSecondary, r_.fmt_small());
            else if (c.col == SortColumn::Created) r_.draw_text(e.createdText, cell, th.textSecondary, r_.fmt_small());
            else if (c.col == SortColumn::Extension) r_.draw_text(e.ext.empty() ? L"--" : e.ext, cell, th.textMuted, r_.fmt_small());
            else if (c.col == SortColumn::Attributes) r_.draw_text(e.attrText, cell, th.textMuted, r_.fmt_mono());
            else if (c.col == SortColumn::Size) {
                if (cfg_.showSizeBars && !e.isDrive && maxSz > 0 && e.size > 0 && (!e.isDir || e.folderSizeComputed)) {
                    r_.draw_size_bar({ c.x + 4, ry, std::max(12.0f, c.w - 12), rh }, (float)e.size / (float)maxSz, e.isDir);
                }
                r_.draw_text(e.sizeText, cell, e.folderSizeComputed ? th.accent : th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
        }
    }
    render_scrollbar(paneIdx, pane, t, t.rows.size() * rh + 40.0f);
    r_.pop_clip();
}

void App::render_pane_grid(int paneIdx, PaneState& pane, TabState& t) {
    const auto& th = r_.theme();
    const auto& entries = t.active_entries();
    bool isActivePane = (paneIdx == activePane_);

    int cols = grid_cols_for_width(pane.contentRect.w);
    float cellW = (pane.contentRect.w - 12.0f) / (float)cols;
    float thumbSz = displayGridThumbSize_;
    float cellH = thumbSz + 48.0f;
    uint64_t curThumbGen = t.thumbGen->load(std::memory_order_relaxed);
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    uint64_t now100ns = ((uint64_t)nowFt.dwHighDateTime << 32) | nowFt.dwLowDateTime;
    bool allowHover = !marqueeActive_ && popover_ == ActivePopover::None && overlay_ == ActiveOverlay::None &&
                      !pane.filterPillRect.contains(mouseX_, mouseY_) && !pane.bottomRightPillRect.contains(mouseX_, mouseY_);

    r_.push_clip(pane.contentRect);
    int totalRows = ((int)t.rows.size() + cols - 1) / cols;
    int firstR = std::max(0, (int)(t.scrollY / cellH));
    int lastR  = std::min(totalRows - 1, (int)((t.scrollY + pane.contentRect.h) / cellH) + 1);

    for (int row = firstR; row <= lastR; ++row) {
        for (int col = 0; col < cols; ++col) {
            int i = row * cols + col;
            if (i >= (int)t.rows.size()) break;
            const auto& e = entries[t.rows[i].entryIdx];
            RectF card{ pane.contentRect.x + col * cellW + 5, pane.contentRect.y + row * cellH - t.scrollY + 5, cellW - 10, cellH - 10 };

            bool isSel = (t.selectedPaths.count(e.fullPath) > 0);
            bool isCur = (i == t.cursorRow);
            bool isHov = allowHover && pane.contentRect.contains(mouseX_, mouseY_) && card.contains(mouseX_, mouseY_);
            bool isRec = cfg_.highlightRecents && !e.isDrive && is_recent_filetime(e.modified, now100ns);
            float hAnim = (isHov && hoveredCardPath_ == e.fullPath) ? ease_out_cubic(hoveredCardAnim_) : (isHov ? 1.0f : 0.0f);

            float cardRad = r_.card_radius(cfg_.cardShape, 8.0f);
            if (isSel) {
                r_.fill_rounded_rect(card, cardRad, isActivePane ? th.bgSelected : th.bgSelectedInactive);
            } else if (isHov) {
                D2D1_COLOR_F hc = th.bgHover;
                hc.a *= (0.45f + 0.55f * hAnim);
                r_.fill_rounded_rect(card, cardRad, hc);
                r_.stroke_rounded_rect(card, cardRad, D2D1::ColorF(th.border.r, th.border.g, th.border.b, 0.7f * hAnim), 1.0f);
            } else if (isRec) {
                r_.fill_rounded_rect(card, cardRad, D2D1::ColorF(th.success.r, th.success.g, th.success.b, 0.10f));
                r_.stroke_rounded_rect(card, cardRad, D2D1::ColorF(th.success.r, th.success.g, th.success.b, 0.45f), 1.0f);
            }
            if (isCur && isActivePane) r_.stroke_rounded_rect(card, cardRad, th.borderFocus, 1.35f);

            // Subtle smooth 125Hz hover micro-zoom on thumbnail (1.0 -> 1.032x)!
            float pop = hAnim * 2.4f;
            RectF imgRect{ card.x + 6 - pop, card.y + 5 - pop * 0.7f, card.w - 12 + pop * 2.0f, thumbSz - 6 + pop * 1.4f };
            bool useCustomVecFolder = (e.isDir && cfg_.iconStyle != IconStyle::WindowsOriginal);
            ID2D1Bitmap1* thumbBmp = useCustomVecFolder ? nullptr : get_or_request_thumb(e, t.thumbGen, curThumbGen, ThreadPool::Priority::Urgent);
            RectF drawnThumbR = imgRect;
            if (thumbBmp) {
                D2D1_SIZE_F bsz = thumbBmp->GetSize();
                if (bsz.width > 0.0f && bsz.height > 0.0f) {
                    float sc = std::min(imgRect.w / bsz.width, imgRect.h / bsz.height);
                    float dw = bsz.width * sc;
                    float dh = bsz.height * sc;
                    drawnThumbR = { imgRect.x + (imgRect.w - dw) * 0.5f, imgRect.y + (imgRect.h - dh) * 0.5f, dw, dh };
                }
                r_.draw_bitmap(thumbBmp, imgRect, e.isHidden ? 0.55f : 1.0f, true);
            } else if (e.isDir) {
                r_.draw_styled_folder_icon(imgRect.inset(imgRect.w * 0.22f, imgRect.h * 0.2f), cfg_.iconStyle, isSel);
            } else {
                r_.draw_file_glyph(imgRect.inset(imgRect.w * 0.26f, imgRect.h * 0.2f), th.textSecondary);
            }

            // Subtle video play indicator badge snugly anchored inside the actual thumbnail's bottom-right corner!
            if (!e.isDir && is_video_extension(e.ext) && thumbSz >= 72.0f) {
                RectF vb{ drawnThumbR.right() - 21.0f, drawnThumbR.bottom() - 17.0f, 18.0f, 14.0f };
                r_.fill_rounded_rect(vb, 3.0f, D2D1::ColorF(0, 0, 0, 0.68f));
                r_.draw_text(L"▶", vb, D2D1::ColorF(1, 1, 1, 0.94f), r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            if (e.cloud != CloudStatus::None) {
                r_.draw_cloud_badge({ card.right() - 20, card.y + 6, 14, 14 }, e.cloud);
            }
            if (cfg_.showGitStatus && e.gitStatus != GitStatus::None) {
                r_.draw_git_badge({ card.x + 6, card.y + 6, 16, 16 }, e.gitStatus);
            }
            // FilePilot-style crisp 2-line footer: Name (respects Show Extensions!) + muted File Size!
            std::wstring dispName = display_name_of(e, cfg_.showExtensions);
            RectF lblRect{ card.x + 4, card.y + thumbSz + 2, card.w - 8, 18 };
            r_.draw_text(dispName, lblRect, e.isDir ? th.textFolder : (isRec ? th.success : th.textPrimary), r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            if (!e.sizeText.empty() && e.sizeText != L"--") {
                RectF szRect{ card.x + 4, lblRect.bottom(), card.w - 8, 15 };
                r_.draw_text(e.sizeText, szRect, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    // Proactive 2-row Lookahead Prefetch below viewport so scrolling down is 100% instant!
    int prefEnd = std::min((int)t.rows.size(), (lastR + 3) * cols);
    for (int i = (lastR + 1) * cols; i < prefEnd; ++i) {
        const auto& e = entries[t.rows[i].entryIdx];
        if (!e.isDir) get_or_request_thumb(e, t.thumbGen, curThumbGen, ThreadPool::Priority::Normal);
    }

    if (marqueeActive_ && marqueePaneIdx_ == paneIdx) {
        float x0 = std::min(marqueeStartX_, marqueeCurX_), y0 = std::min(marqueeStartY_, marqueeCurY_);
        float x1 = std::max(marqueeStartX_, marqueeCurX_), y1 = std::max(marqueeStartY_, marqueeCurY_);
        RectF mr{ x0, y0, std::max(1.0f, x1 - x0), std::max(1.0f, y1 - y0) };
        r_.fill_rect(mr, D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.18f));
        r_.stroke_rect(mr, th.accent, 1.2f);
    }
    render_scrollbar(paneIdx, pane, t, totalRows * cellH + 40.0f);
    r_.pop_clip();
}

void App::render_pane_columns(int paneIdx, PaneState& pane, TabState& t) {
    const auto& th = r_.theme();
    if (t.millerCols.empty()) {
        sync_miller_columns(paneIdx, t);
        return;
    }
    int ncols = (int)t.millerCols.size();
    float colW = pane.contentRect.w / (float)ncols;
    float rh = row_height();

    for (int c = 0; c < ncols; ++c) {
        auto& mc = t.millerCols[c];
        RectF colR{ pane.contentRect.x + c * colW, pane.contentRect.y, colW, pane.contentRect.h };
        if (c > 0) r_.draw_line(colR.x, colR.y, colR.x, colR.bottom(), th.border);

        r_.push_clip(colR);
        if (!mc.snap) {
            r_.draw_text(L"Loading...", colR, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            r_.pop_clip();
            continue;
        }
        int firstV = std::max(0, (int)(mc.scrollY / rh));
        int lastV  = std::min((int)mc.snap->entries.size() - 1, (int)((mc.scrollY + colR.h) / rh) + 1);
        for (int i = firstV; i <= lastV; ++i) {
            const auto& e = mc.snap->entries[i];
            float ry = colR.y + i * rh - mc.scrollY;
            RectF rr{ colR.x + 4, ry + 1, colR.w - 8, rh - 2 };
            bool sel = (i == mc.selectedIdx);
            bool hov = colR.contains(mouseX_, mouseY_) && rr.contains(mouseX_, mouseY_);
            if (sel) r_.fill_rounded_rect(rr, 4.0f, th.bgSelected);
            else if (hov) r_.fill_rounded_rect(rr, 4.0f, th.bgHover);

            RectF ico{ rr.x + 6, ry + (rh - 16) * 0.5f, 16, 16 };
            if (auto* bmp = get_or_request_icon(e, false)) r_.draw_bitmap(bmp, ico);
            else if (e.isDir) r_.draw_folder_glyph(ico, D2D1::ColorF(0.95f, 0.76f, 0.28f));
            else r_.draw_file_glyph(ico, th.textSecondary);

            r_.draw_text(display_name_of(e, cfg_.showExtensions), { ico.right() + 6, ry, rr.w - 40, rh }, e.isDir ? th.textFolder : th.textPrimary, r_.fmt_ui());
            if (e.isDir) r_.draw_chevron(rr.right() - 10, ry + rh * 0.5f, 6.0f, 0, th.textMuted);
        }
        r_.pop_clip();
    }
}

// =========================================================================
// Floating Bottom-Left Filter Pill & Bottom-Right Controls Pill (Images 1-5)
// =========================================================================
void App::render_pane_floating_pills(int paneIdx, PaneState& pane, TabState& t) {
    const auto& th = r_.theme();
    bool isLight = (cfg_.theme == ThemeKind::CleanLight);
    D2D1_COLOR_F pillBg = isLight ? D2D1::ColorF(0.96f, 0.97f, 0.99f, 0.95f) : D2D1::ColorF(0.11f, 0.12f, 0.14f, 0.95f);
    D2D1_COLOR_F pillBorder = isLight ? th.border : D2D1::ColorF(0.24f, 0.26f, 0.30f, 0.95f);
    D2D1_COLOR_F tealHov = D2D1::ColorF(th.accent.r * 0.45f, th.accent.g * 0.55f, th.accent.b * 0.65f, 0.48f);

    uint32_t dirCount = t.snapshot ? t.snapshot->dirCount : 0;
    uint32_t fileCount = t.snapshot ? t.snapshot->fileCount : 0;
    uint32_t totalCount = dirCount + fileCount;
    const float pillH = 30.0f;
    const float pillY = pane.rect.bottom() - pillH - 4.0f;

    // 1. BOTTOM-LEFT FLOATING COMPACT FILTER PILL (Image 5!)
    bool filterExpanded = t.filterInput.focused || !t.filterInput.text.empty() || t.recursiveSearchMode;
    float maxLeftW = std::max(120.0f, pane.rect.w - 320.0f);
    float filterW = std::min(maxLeftW, filterExpanded ? 276.0f : 210.0f);
    if (pane.rect.w < 460.0f) filterW = std::min(150.0f, pane.rect.w * 0.38f);

    pane.filterPillRect = { pane.rect.x + 6.0f, pillY, filterW, pillH };
    r_.fill_rounded_rect(pane.filterPillRect, 8.0f, pillBg);
    r_.stroke_rounded_rect(pane.filterPillRect, 8.0f, t.filterInput.focused ? th.borderFocus : pillBorder, t.filterInput.focused ? 1.3f : 1.0f);

    // Search magnifying glass icon on left
    r_.draw_icon_search({ pane.filterPillRect.x + 9.0f, pillY + 8.0f, 14.0f, 14.0f },
                        t.filterInput.focused ? th.accent : th.textMuted);

    // Dynamic placeholder: "Filter 46 files..." (exact Image 5 look!)
    if (t.recursiveSearchMode) {
        t.filterInput.placeholder = t.searchRunning ? L"Searching subfolders..." : L"Search subfolders...";
    } else if (totalCount > 0) {
        t.filterInput.placeholder = L"Filter " + std::to_wstring(totalCount) + (totalCount == 1 ? L" file..." : L" files...");
    } else {
        t.filterInput.placeholder = L"Filter files...";
    }

    RectF optBtn{ pane.filterPillRect.right() - 28.0f, pillY + 3.0f, 24.0f, 24.0f };
    RectF fInputR{ pane.filterPillRect.x + 25.0f, pillY + 2.0f, std::max(40.0f, optBtn.x - (pane.filterPillRect.x + 27.0f)), pillH - 4.0f };
    t.filterInput.render(r_, fInputR, r_.fmt_small(), false);
    clickTargets_.push_back({ { pane.filterPillRect.x, pane.filterPillRect.y, optBtn.x - pane.filterPillRect.x, pillH }, [this, paneIdx, fInputR]() {
        close_popover();
        activePane_ = paneIdx;
        panes_[paneIdx]->tab().filterInput.on_mouse_down(r_, fInputR, mouseX_, mouseY_, false, r_.fmt_small());
    } });

    // Right-side [🎚] filter options / recursive search toggle button inside filter pill
    bool optHov = optBtn.contains(mouseX_, mouseY_);
    if (t.recursiveSearchMode) r_.fill_rounded_rect(optBtn, 5.0f, th.accentSoft);
    else if (optHov) r_.fill_rounded_rect(optBtn, 5.0f, th.bgHover);
    r_.draw_icon_sliders(optBtn.inset(5.0f, 5.0f), t.recursiveSearchMode ? th.accent : (optHov ? th.textPrimary : th.textSecondary));
    clickTargets_.push_back({ optBtn, [this, paneIdx]() {
        close_popover();
        activePane_ = paneIdx;
        auto& tab = panes_[paneIdx]->tab();
        if (!tab.recursiveSearchMode) {
            tab.recursiveSearchMode = true;
            if (tab.filterInput.text.empty()) tab.filterInput.focused = true;
            else start_recursive_search(paneIdx);
        } else {
            tab.recursiveSearchMode = false;
            tab.searchSnapshot.reset();
            panes_[paneIdx]->rebuild_filter(tab);
        }
    } });
    tooltipZones_.push_back({ optBtn,
        t.recursiveSearchMode ? L"Filtering recursively across subfolders." : L"Filter current folder only.",
        L"Click to toggle recursive subfolder filter.",
        L"Toggle Recursive Filter", L"Ctrl+Shift+F" });

    // 2. BOTTOM-RIGHT FLOATING CONTROLS PILL (Images 1-5 exact FilePilot design!)
    // Segments: [📁 N] [📄 N] [🗂] | [🖼 M Icons] [52%]
    std::wstring dirStr = std::to_wstring(dirCount);
    std::wstring fileStr = std::to_wstring(fileCount);
    std::wstring viewLbl = current_view_tier_label(t);
    int zoomPct = current_zoom_percent(t);
    std::wstring zoomStr = std::to_wstring(zoomPct) + L"%";

    float dirSegW  = std::max(44.0f, 26.0f + r_.measure_text_width(dirStr, r_.fmt_small()) + 8.0f);
    float fileSegW = std::max(46.0f, 26.0f + r_.measure_text_width(fileStr, r_.fmt_small()) + 8.0f);
    float sortSegW = 30.0f;
    float divW     = 9.0f;
    float viewSegW = std::max(74.0f, 26.0f + r_.measure_text_width(viewLbl, r_.fmt_small()) + 10.0f);
    float zoomSegW = 46.0f;
    float totalRightW = dirSegW + fileSegW + sortSegW + divW + viewSegW + zoomSegW + 10.0f;

    // Keep clean gap if pane is super narrow
    bool compactRight = (pane.filterPillRect.right() + 10.0f + totalRightW > pane.rect.right() - 6.0f);
    if (compactRight) {
        totalRightW = viewSegW + zoomSegW + 8.0f;
    }

    pane.bottomRightPillRect = { pane.rect.right() - totalRightW - 6.0f, pillY, totalRightW, pillH };
    r_.fill_rounded_rect(pane.bottomRightPillRect, 8.0f, pillBg);
    r_.stroke_rounded_rect(pane.bottomRightPillRect, 8.0f, pillBorder, 1.0f);
    // Eat clicks inside pill background so they never fall through to grid/list selection!
    clickTargets_.push_back({ pane.bottomRightPillRect, []() {} });

    float cx = pane.bottomRightPillRect.x + 4.0f;
    if (!compactRight) {
        // [📁 N] Toggle Folders
        RectF dirR{ cx, pillY + 3.0f, dirSegW, 24.0f };
        bool dHov = dirR.contains(mouseX_, mouseY_);
        if (dHov) r_.fill_rounded_rect(dirR, 6.0f, tealHov);
        D2D1_COLOR_F dc = t.showFolders ? (dHov ? th.textPrimary : th.textSecondary) : th.textMuted;
        if (!t.showFolders) dc.a = 0.45f;
        r_.draw_icon_folder_outline({ dirR.x + 6.0f, dirR.y + 5.0f, 14.0f, 14.0f }, dc);
        r_.draw_text(dirStr, { dirR.x + 23.0f, dirR.y, dirR.w - 25.0f, dirR.h }, dc, r_.fmt_small());
        clickTargets_.push_back({ dirR, [this, paneIdx]() {
            close_popover();
            activePane_ = paneIdx;
            auto& tab = panes_[paneIdx]->tab();
            tab.showFolders = !tab.showFolders;
            panes_[paneIdx]->rebuild_filter(tab);
        } });
        tooltipZones_.push_back({ dirR,
            t.showFolders ? L"Folders are listed." : L"Folders are hidden.",
            cfg_.showHidden ? L"Including hidden folders." : L"Excluding hidden folders.",
            L"Toggle Folders", L"Blank" });
        cx += dirSegW;

        // [📄 N] Toggle Files
        RectF fileR{ cx, pillY + 3.0f, fileSegW, 24.0f };
        bool fHov = fileR.contains(mouseX_, mouseY_);
        if (fHov) r_.fill_rounded_rect(fileR, 6.0f, tealHov);
        D2D1_COLOR_F fc = t.showFiles ? (fHov ? th.textPrimary : th.textSecondary) : th.textMuted;
        if (!t.showFiles) fc.a = 0.45f;
        r_.draw_icon_file_outline({ fileR.x + 6.0f, fileR.y + 5.0f, 14.0f, 14.0f }, fc);
        r_.draw_text(fileStr, { fileR.x + 23.0f, fileR.y, fileR.w - 25.0f, fileR.h }, fc, r_.fmt_small());
        clickTargets_.push_back({ fileR, [this, paneIdx]() {
            close_popover();
            activePane_ = paneIdx;
            auto& tab = panes_[paneIdx]->tab();
            tab.showFiles = !tab.showFiles;
            panes_[paneIdx]->rebuild_filter(tab);
        } });
        tooltipZones_.push_back({ fileR,
            t.showFiles ? L"Files are listed." : L"Files are hidden.",
            cfg_.showSystem ? L"Including system files." : L"Excluding system files.",
            L"Toggle Files", L"Blank" });
        cx += fileSegW;

        // [🗂] Cycle Folders Sort Order
        RectF sortR{ cx, pillY + 3.0f, sortSegW, 24.0f };
        bool sHov = sortR.contains(mouseX_, mouseY_);
        if (sHov) r_.fill_rounded_rect(sortR, 6.0f, tealHov);
        r_.draw_icon_sort_order(sortR.inset(7.0f, 5.0f), cfg_.folderSortOrder, sHov ? th.textPrimary : th.textSecondary);
        clickTargets_.push_back({ sortR, [this, paneIdx]() {
            close_popover();
            cycle_folder_sort_order(paneIdx);
        } });
        const wchar_t* sortLine = (cfg_.folderSortOrder == FolderSortOrder::FoldersFirst) ? L"Folders first, then files."
                                : (cfg_.folderSortOrder == FolderSortOrder::Mixed ? L"Files and folders mixed."
                                                                                  : L"Folders last, files first.");
        tooltipZones_.push_back({ sortR, sortLine, L"", L"Cycle Folders Sort Order", L"Blank" });
        cx += sortSegW;

        // Vertical Divider |
        r_.draw_line(cx + 4.0f, pillY + 6.0f, cx + 4.0f, pillY + pillH - 6.0f, pillBorder, 1.0f);
        cx += divW;
    }

    // [🖼 M Icons] View Mode & Slider Popover Button
    bool vzOpen = (popover_ == ActivePopover::ViewZoom && popoverPaneIdx_ == paneIdx);
    RectF viewR{ cx, pillY + 3.0f, viewSegW, 24.0f };
    bool vHov = viewR.contains(mouseX_, mouseY_);
    if (vzOpen || vHov) r_.fill_rounded_rect(viewR, 6.0f, vzOpen ? th.accentSoft : th.bgHover);
    int vIconKind = (t.viewMode == ViewMode::Grid) ? 0
                  : (t.viewMode == ViewMode::Tree ? 2
                  : (t.viewMode == ViewMode::Columns ? 4
                  : (cfg_.listDensity == 2 ? 1 : 3)));
    r_.draw_icon_view_mode({ viewR.x + 6.0f, viewR.y + 5.0f, 14.0f, 14.0f }, vIconKind,
                           vzOpen ? th.accent : (vHov ? th.textPrimary : th.textSecondary));
    r_.draw_text(viewLbl, { viewR.x + 24.0f, viewR.y, viewR.w - 26.0f, viewR.h },
                 vzOpen ? th.textPrimary : (vHov ? th.textPrimary : th.textSecondary), r_.fmt_small());
    clickTargets_.push_back({ viewR, [this, paneIdx]() { open_view_zoom_popover(paneIdx); } });
    tooltipZones_.push_back({ viewR, L"Switch layout or drag vertical zoom slider.", L"", L"View & Zoom", L"Ctrl+Wheel" });
    cx += viewSegW + 2.0f;

    // [52%] Continuous Zoom Progress Bar Button (exact Image 1-5 blue filled bar inside button!)
    pane.zoomBtnRect = { cx, pillY + 3.0f, zoomSegW, 24.0f };
    r_.fill_rounded_rect(pane.zoomBtnRect, 5.0f, isLight ? th.bgCard : D2D1::ColorF(0.18f, 0.20f, 0.24f, 1.0f));
    float fillW = std::clamp((float)zoomPct / 100.0f, 0.04f, 1.0f) * pane.zoomBtnRect.w;
    r_.push_clip(pane.zoomBtnRect);
    D2D1_COLOR_F zFill = isLight ? th.accent : D2D1::ColorF(0.02f, 0.50f, 0.72f, 1.0f);
    r_.fill_rounded_rect({ pane.zoomBtnRect.x, pane.zoomBtnRect.y, fillW, pane.zoomBtnRect.h }, 4.0f, zFill);
    r_.pop_clip();
    r_.stroke_rounded_rect(pane.zoomBtnRect, 5.0f, vzOpen ? th.accent : pillBorder, 1.0f);
    r_.draw_text(zoomStr, pane.zoomBtnRect, D2D1::ColorF(1, 1, 1, 0.96f), r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ pane.zoomBtnRect, [this, paneIdx]() { open_view_zoom_popover(paneIdx); } });
    tooltipZones_.push_back({ pane.zoomBtnRect, L"Click for zoom slider or scroll wheel here.", L"", L"Zoom Level", L"Ctrl+Wheel" });
}

// =========================================================================
// Floating Popovers (View & Vertical Zoom Slider, Top-Right ⋮ Menu, Zoom-In Path Navigator)
// =========================================================================
void App::render_popover() {
    if (popover_ == ActivePopover::ViewZoom) render_view_zoom_popover();
    else if (popover_ == ActivePopover::PaneMenu) render_pane_menu_popover();
    else if (popover_ == ActivePopover::PathNavigator) render_path_navigator_popover();
}

void App::render_view_zoom_popover() {
    if (popoverPaneIdx_ < 0 || popoverPaneIdx_ >= 4) return;
    auto& pane = *panes_[popoverPaneIdx_];
    auto& t = pane.tab();
    const auto& th = r_.theme();
    bool isLight = (cfg_.theme == ThemeKind::CleanLight);
    float anim = ease_out_cubic(popoverAnim_);

    const float popW = 216.0f;
    const float popH = 266.0f;
    float baseX = std::clamp(pane.bottomRightPillRect.right() - popW, 8.0f, r_.width_dip() - popW - 8.0f);
    float baseY = std::max(8.0f, pane.bottomRightPillRect.y - popH - 6.0f);
    // Smooth subtle pop-up slide + scale animation!
    float slideY = (1.0f - anim) * 10.0f;
    RectF box{ baseX, baseY + slideY, popW, popH };

    D2D1_COLOR_F bg = isLight ? D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.96f * anim) : D2D1::ColorF(0.11f, 0.12f, 0.14f, 0.96f * anim);
    D2D1_COLOR_F brd = isLight ? th.border : D2D1::ColorF(0.25f, 0.28f, 0.33f, anim);
    r_.fill_rounded_rect(box, 10.0f, bg);
    r_.stroke_rounded_rect(box, 10.0f, brd, 1.1f);
    clickTargets_.push_back({ box, []() {} }); // eat clicks inside popover

    struct PresetRow {
        const wchar_t* label;
        int iconKind;
        bool active;
        std::function<void()> onPick;
    };

    std::wstring curTier = current_view_tier_label(t);
    std::vector<PresetRow> rows = {
        { L"XL Icons", 0, (t.viewMode == ViewMode::Grid && curTier == L"XL Icons"), [this]() { apply_zoom_percent(popoverPaneIdx_, 88, true); save_config(cfg_); } },
        { L"L Icons",  0, (t.viewMode == ViewMode::Grid && curTier == L"L Icons"),  [this]() { apply_zoom_percent(popoverPaneIdx_, 68, true); save_config(cfg_); } },
        { L"M Icons",  0, (t.viewMode == ViewMode::Grid && curTier == L"M Icons"),  [this]() { apply_zoom_percent(popoverPaneIdx_, 52, true); save_config(cfg_); } },
        { L"S Icons",  0, (t.viewMode == ViewMode::Grid && curTier == L"S Icons"),  [this]() { apply_zoom_percent(popoverPaneIdx_, 36, true); save_config(cfg_); } },
        { L"List",     1, (t.viewMode == ViewMode::Details && cfg_.listDensity == 2), [this]() { apply_zoom_percent(popoverPaneIdx_, 26, true); save_config(cfg_); } },
        { L"Tree",     2, (t.viewMode == ViewMode::Tree), [this]() {
            auto& p = *panes_[popoverPaneIdx_]; p.tab().viewMode = ViewMode::Tree; p.rebuild_filter(p.tab());
        } },
        { L"Columns",  4, (t.viewMode == ViewMode::Columns), [this]() {
            auto& p = *panes_[popoverPaneIdx_]; p.tab().viewMode = ViewMode::Columns; sync_miller_columns(popoverPaneIdx_, p.tab());
        } },
        { L"Details",  3, (t.viewMode == ViewMode::Details && cfg_.listDensity != 2), [this]() { apply_zoom_percent(popoverPaneIdx_, 14, true); save_config(cfg_); } },
    };

    float leftColW = box.w - 50.0f;
    float rowH = 30.0f;
    float ry = box.y + 12.0f;
    D2D1_COLOR_F activePill = isLight ? th.accent : D2D1::ColorF(0.02f, 0.50f, 0.72f, anim);

    for (size_t i = 0; i < rows.size(); ++i) {
        RectF rr{ box.x + 10.0f, ry, leftColW - 8.0f, rowH - 2.0f };
        bool hov = rr.contains(mouseX_, mouseY_);
        if (rows[i].active) {
            r_.fill_rounded_rect(rr, 6.0f, activePill);
        } else if (hov) {
            r_.fill_rounded_rect(rr, 6.0f, th.bgHover);
        } else if (i > 0) {
            r_.draw_line(rr.x + 4.0f, ry - 1.0f, rr.right() - 4.0f, ry - 1.0f,
                         D2D1::ColorF(th.border.r, th.border.g, th.border.b, 0.35f * anim));
        }

        D2D1_COLOR_F fg = rows[i].active ? D2D1::ColorF(1, 1, 1, anim) : D2D1::ColorF(th.textPrimary.r, th.textPrimary.g, th.textPrimary.b, anim);
        D2D1_COLOR_F ic = rows[i].active ? D2D1::ColorF(1, 1, 1, anim) : D2D1::ColorF(th.textSecondary.r, th.textSecondary.g, th.textSecondary.b, anim);
        r_.draw_icon_view_mode({ rr.x + 8.0f, rr.y + 6.0f, 15.0f, 15.0f }, rows[i].iconKind, ic);
        r_.draw_text(rows[i].label, { rr.x + 30.0f, rr.y, rr.w - 34.0f, rr.h }, fg, rows[i].active ? r_.fmt_ui_bold() : r_.fmt_ui());

        auto cb = rows[i].onPick;
        clickTargets_.push_back({ rr, std::move(cb) });
        ry += rowH;
    }

    // Continuous Draggable Vertical Zoom Slider on the right side (Image 1 exact design!)
    float trackX = box.right() - 26.0f;
    float trackTop = box.y + 24.0f;
    float trackH = box.h - 48.0f;
    zoomSliderTrackRect_ = { trackX, trackTop, 10.0f, trackH };

    r_.fill_rounded_rect(zoomSliderTrackRect_, 5.0f, isLight ? th.border : D2D1::ColorF(0.24f, 0.26f, 0.30f, anim));
    float frac = std::clamp((float)current_zoom_percent(t) / 100.0f, 0.0f, 1.0f);
    float fillH = std::max(8.0f, trackH * frac);
    RectF filledTrack{ trackX, trackTop + trackH - fillH, 10.0f, fillH };
    r_.fill_rounded_rect(filledTrack, 5.0f, activePill);

    float thumbCy = trackTop + trackH * (1.0f - frac);
    float thumbCx = trackX + 5.0f;
    r_.fill_circle(thumbCx, thumbCy, 9.0f, D2D1::ColorF(0.92f, 0.94f, 0.97f, anim));
    r_.stroke_circle(thumbCx, thumbCy, 9.0f, activePill, 1.5f);
}

void App::render_pane_menu_popover() {
    if (popoverPaneIdx_ < 0 || popoverPaneIdx_ >= 4) return;
    auto& pane = *panes_[popoverPaneIdx_];
    auto& t = pane.tab();
    const auto& th = r_.theme();
    bool isLight = (cfg_.theme == ThemeKind::CleanLight);
    float anim = ease_out_cubic(popoverAnim_);

    const float menuW = 296.0f;
    const float rowH = 29.0f;
    const float sepH = 9.0f;
    // 16 rows + 4 separators + padding
    const float menuH = 16 * rowH + 4 * sepH + 18.0f;

    float baseX = std::clamp(pane.menuBtnRect.right() - menuW, 8.0f, r_.width_dip() - menuW - 8.0f);
    float baseY = std::min(r_.height_dip() - menuH - 8.0f, pane.menuBtnRect.bottom() + 6.0f);
    float slideY = (1.0f - anim) * -8.0f;
    RectF box{ baseX, baseY + slideY, menuW, menuH };

    D2D1_COLOR_F bg = isLight ? D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.97f * anim) : D2D1::ColorF(0.11f, 0.12f, 0.14f, 0.97f * anim);
    D2D1_COLOR_F brd = isLight ? th.border : D2D1::ColorF(0.25f, 0.28f, 0.33f, anim);
    r_.fill_rounded_rect(box, 10.0f, bg);
    r_.stroke_rounded_rect(box, 10.0f, brd, 1.1f);
    clickTargets_.push_back({ box, []() {} }); // eat clicks inside menu

    float y = box.y + 8.0f;
    D2D1_COLOR_F hovBlue = isLight ? th.accent : D2D1::ColorF(0.02f, 0.50f, 0.72f, anim);
    int pIdx = popoverPaneIdx_;

    auto drawSep = [&]() {
        r_.draw_line(box.x + 10.0f, y + sepH * 0.5f, box.right() - 10.0f, y + sepH * 0.5f,
                     D2D1::ColorF(th.border.r, th.border.g, th.border.b, 0.55f * anim));
        y += sepH;
    };

    auto drawMenuItem = [&](int iconId, const wchar_t* label, const wchar_t* hotkey, int checkState /*-1=none,0=off,1=on*/, std::function<void()> cb) {
        RectF rr{ box.x + 6.0f, y, box.w - 12.0f, rowH - 1.0f };
        bool hov = rr.contains(mouseX_, mouseY_);
        if (hov) r_.fill_rounded_rect(rr, 6.0f, hovBlue);

        D2D1_COLOR_F fg = hov ? D2D1::ColorF(1, 1, 1, anim) : D2D1::ColorF(th.textPrimary.r, th.textPrimary.g, th.textPrimary.b, anim);
        D2D1_COLOR_F ic = hov ? D2D1::ColorF(1, 1, 1, anim) : D2D1::ColorF(th.textSecondary.r, th.textSecondary.g, th.textSecondary.b, anim);
        D2D1_COLOR_F hkCol = hov ? D2D1::ColorF(0.92f, 0.96f, 1.0f, anim) : D2D1::ColorF(th.textMuted.r, th.textMuted.g, th.textMuted.b, anim);

        RectF ir{ rr.x + 8.0f, rr.y + 6.0f, 15.0f, 15.0f };
        switch (iconId) {
        case 0: r_.draw_icon_subfolders(ir, ic); break;
        case 1: r_.draw_icon_inspector(ir, ic); break;
        case 2: r_.draw_icon_split(ir, true, ic); break;
        case 3: r_.draw_icon_split(ir, false, ic); break;
        case 4: r_.draw_icon_view_mode(ir, 4, ic); break;
        case 5: r_.draw_icon_tab_action(ir, true, ic); break;
        case 6: r_.draw_icon_tab_action(ir, false, ic); break;
        case 7: r_.draw_icon_gear(ir, ic); break;
        case 8: r_.draw_icon_folder_outline(ir, ic); break;
        case 9: r_.draw_icon_console(ir, ic); break;
        case 10: r_.draw_text(L".*", { ir.x - 1, ir.y - 2, 18, 18 }, ic, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER); break;
        case 11: r_.draw_icon_eye_folder(ir, ic); break;
        case 12: r_.draw_icon_gear(ir, ic); break;
        case 13: r_.draw_icon_clock(ir, ic); break;
        case 14: r_.draw_icon_size_bars(ir, ic); break;
        default: break;
        }

        float rightPad = (checkState >= 0) ? 32.0f : 10.0f;
        float hkW = (hotkey && hotkey[0]) ? (r_.measure_text_width(hotkey, r_.fmt_small()) + 8.0f) : 0.0f;
        r_.draw_text(label, { rr.x + 30.0f, rr.y, std::max(40.0f, rr.w - 34.0f - rightPad - hkW), rr.h }, fg, r_.fmt_ui());
        if (hkW > 0.0f) {
            r_.draw_text(hotkey, { rr.right() - rightPad - hkW, rr.y, hkW, rr.h }, hkCol, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        if (checkState >= 0) {
            RectF cbR{ rr.right() - 24.0f, rr.y + 6.0f, 16.0f, 16.0f };
            r_.draw_icon_checkbox(cbR, checkState == 1, hov ? D2D1::ColorF(0.16f, 0.68f, 0.94f, anim) : th.accent,
                                  hov ? D2D1::ColorF(0.85f, 0.92f, 1.0f, 0.85f) : brd);
        }

        clickTargets_.push_back({ rr, std::move(cb) });
        y += rowH;
    };

    // Exact Image 8 FilePilot Top-Right Menu + Size Bars Toggle!
    drawMenuItem(0, L"Toggle Subfolders", L"Ctrl+E", t.flattenSubfolders ? 1 : 0, [this, pIdx]() {
        toggle_flatten_subfolders(pIdx);
    });
    drawMenuItem(1, L"Toggle Inspector", L"Space", showInspector_ ? 1 : 0, [this]() {
        toggle_inspector();
    });
    drawSep();
    drawMenuItem(2, L"Split Right", L"Ctrl+Shift+S", -1, [this]() {
        close_popover();
        set_split_mode(splitMode_ == SplitMode::Vertical ? SplitMode::Single : SplitMode::Vertical);
    });
    drawMenuItem(3, L"Split Bottom", L"Ctrl+S", -1, [this]() {
        close_popover();
        set_split_mode(splitMode_ == SplitMode::Horizontal ? SplitMode::Single : SplitMode::Horizontal);
    });
    drawMenuItem(4, L"Multi-Pane (3Col / 2×2)", L"Ctrl+Alt+4", -1, [this]() {
        close_popover();
        set_split_mode(splitMode_ == SplitMode::ThreeCol ? SplitMode::Quad : (splitMode_ == SplitMode::Quad ? SplitMode::Single : SplitMode::ThreeCol));
    });
    drawSep();
    drawMenuItem(5, L"Open New Tab", L"Ctrl+T", -1, [this, pIdx]() {
        close_popover();
        open_new_tab(pIdx, panes_[pIdx]->tab().path);
    });
    drawMenuItem(6, L"Close Tab", L"Ctrl+W", -1, [this, pIdx]() {
        close_popover();
        close_tab(pIdx, panes_[pIdx]->activeTab);
    });
    drawSep();
    drawMenuItem(7, L"Options", L"Ctrl+,", -1, [this]() {
        close_popover();
        open_settings();
    });
    drawMenuItem(8, L"Open File Explorer", L"", -1, [this, pIdx]() {
        close_popover();
        auto* e = panes_[pIdx]->get_cursor_entry(panes_[pIdx]->tab());
        shell_reveal_in_explorer(e ? e->fullPath : panes_[pIdx]->tab().path);
    });
    drawMenuItem(9, L"Open Console", L"Ctrl+~", -1, [this, pIdx]() {
        close_popover();
        open_terminal_here(panes_[pIdx]->tab().path);
    });
    drawSep();
    drawMenuItem(10, L"Toggle File Extension", L"", cfg_.showExtensions ? 1 : 0, [this]() {
        cfg_.showExtensions = !cfg_.showExtensions;
        save_config(cfg_);
    });
    drawMenuItem(11, L"Toggle Hidden Files", L"Ctrl+H", cfg_.showHidden ? 1 : 0, [this]() {
        cfg_.showHidden = !cfg_.showHidden;
        save_config(cfg_);
        refresh_all_visible_panes();
    });
    drawMenuItem(12, L"Toggle System Files", L"", cfg_.showSystem ? 1 : 0, [this]() {
        cfg_.showSystem = !cfg_.showSystem;
        save_config(cfg_);
        refresh_all_visible_panes();
    });
    drawMenuItem(13, L"Toggle Highlight Recents", L"", cfg_.highlightRecents ? 1 : 0, [this]() {
        cfg_.highlightRecents = !cfg_.highlightRecents;
        save_config(cfg_);
    });
    drawMenuItem(14, L"Toggle Size Bars", L"", cfg_.showSizeBars ? 1 : 0, [this]() {
        cfg_.showSizeBars = !cfg_.showSizeBars;
        save_config(cfg_);
    });
    const wchar_t* styleNames[5] = { L"Windows Original", L"Modern 3D", L"Minimalist Flat", L"Neon Glass", L"Retro Classic" };
    std::wstring iconLbl = std::wstring(L"Icon Style: ") + styleNames[std::clamp((int)cfg_.iconStyle, 0, 4)];
    drawMenuItem(7, iconLbl.c_str(), L"Cycle", -1, [this]() {
        cfg_.iconStyle = (IconStyle)(((int)cfg_.iconStyle + 1) % 5);
        save_config(cfg_);
        const wchar_t* names[5] = { L"Windows Original", L"Modern 3D", L"Minimalist Flat", L"Neon Glass", L"Retro Classic" };
        show_toast(std::wstring(L"Icon Style: ") + names[(int)cfg_.iconStyle]);
    });
}

void App::render_path_navigator_popover() {
    if (popoverPaneIdx_ < 0 || popoverPaneIdx_ >= 4) return;
    auto& pane = *panes_[popoverPaneIdx_];
    const auto& th = r_.theme();
    bool isLight = (cfg_.theme == ThemeKind::CleanLight);
    float anim = ease_out_cubic(popoverAnim_);

    // Subtle dim backdrop so the popped-out zoomed path navigator pops cleanly over the pane (Image 7!)
    RectF fullWin{ 0, 0, r_.width_dip(), r_.height_dip() };
    r_.fill_rect(fullWin, D2D1::ColorF(0, 0, 0, 0.24f * anim));
    clickTargets_.push_back({ fullWin, [this]() { close_popover(); } }); // click outside dismisses cleanly!

    float targetW = std::min(680.0f, std::max(380.0f, pane.rect.w - 48.0f));
    float targetH = std::min(560.0f, std::max(280.0f, pane.rect.h - 68.0f));
    float cx = std::clamp(pane.rect.x + pane.rect.w * 0.5f, targetW * 0.5f + 16.0f, r_.width_dip() - targetW * 0.5f - 16.0f);
    float topY = std::max(46.0f, pane.toolbarRect.bottom() + 6.0f);

    // Smooth Zoom-In scale animation (0.93 -> 1.00) around top-center anchor!
    float scale = 0.93f + 0.07f * anim;
    float w = targetW * scale;
    float h = targetH * scale;
    RectF box{ cx - w * 0.5f, topY - (1.0f - anim) * 6.0f, w, h };

    D2D1_COLOR_F bg = isLight ? D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.98f * anim) : D2D1::ColorF(0.11f, 0.12f, 0.13f, 0.98f * anim);
    D2D1_COLOR_F brd = isLight ? th.border : D2D1::ColorF(0.26f, 0.29f, 0.34f, anim);
    r_.fill_rounded_rect(box, 10.0f, bg);
    r_.stroke_rounded_rect(box, 10.0f, brd, 1.2f);
    clickTargets_.push_back({ box, []() {} }); // eat clicks inside popup

    // Top Editable Path Bar + Inline Navigation Buttons (←, →, ↑, ×) — exact Image 7 header!
    RectF hdrR{ box.x, box.y, box.w, 38.0f };
    r_.draw_line(hdrR.x, hdrR.bottom(), hdrR.right(), hdrR.bottom(), brd, 1.0f);

    float btnX = hdrR.right() - 10.0f;
    auto navBtn = [&](const wchar_t* glyph, std::function<void()> cb) {
        btnX -= 26.0f;
        RectF br{ btnX, hdrR.y + 6.0f, 26.0f, 26.0f };
        bool hov = br.contains(mouseX_, mouseY_);
        if (hov) r_.fill_rounded_rect(br, 5.0f, th.bgHover);
        r_.draw_text(glyph, br, hov ? th.textPrimary : th.textSecondary, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ br, std::move(cb) });
        btnX -= 3.0f;
    };
    navBtn(L"×", [this]() { close_popover(); });
    navBtn(L"↑", [this]() {
        std::wstring up = parent_path(pathNavDir_.empty() ? pathNavInput_.text : pathNavDir_);
        pathNavInput_.set_text(up, false);
        pathNavInput_.caret = pathNavInput_.anchor = (uint32_t)pathNavInput_.text.size();
        update_path_nav_from_input(true);
    });
    navBtn(L"→", [this]() {
        auto& t = panes_[popoverPaneIdx_]->tab();
        if (t.historyIdx + 1 < (int)t.history.size()) {
            t.historyIdx++;
            pathNavInput_.set_text(t.history[t.historyIdx], true);
            update_path_nav_from_input(true);
        }
    });
    navBtn(L"←", [this]() {
        auto& t = panes_[popoverPaneIdx_]->tab();
        if (t.historyIdx > 0) {
            t.historyIdx--;
            pathNavInput_.set_text(t.history[t.historyIdx], true);
            update_path_nav_from_input(true);
        }
    });

    RectF inpR{ hdrR.x + 12.0f, hdrR.y + 5.0f, std::max(80.0f, btnX - hdrR.x - 16.0f), 28.0f };
    pathNavInput_.render(r_, inpR, r_.fmt_ui(), false);
    clickTargets_.push_back({ inpR, [this, inpR]() {
        pathNavInput_.on_mouse_down(r_, inpR, mouseX_, mouseY_, false, r_.fmt_ui());
    } });

    // Scrollable Live Directory & File List Body (Image 7!)
    constexpr float kFooterH = 34.0f;
    constexpr float kNavRowH = 26.0f;
    RectF listR{ box.x + 6.0f, hdrR.bottom() + 4.0f, box.w - 12.0f, std::max(40.0f, box.h - hdrR.h - kFooterH - 8.0f) };
    r_.push_clip(listR);

    if (pathNavFiltered_.empty()) {
        r_.draw_text(L"No matching folders or files", listR, th.textMuted, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        int total = (int)pathNavFiltered_.size();
        int firstV = std::max(0, (int)(pathNavScrollY_ / kNavRowH));
        int lastV  = std::min(total - 1, (int)((pathNavScrollY_ + listR.h) / kNavRowH) + 1);
        for (int i = firstV; i <= lastV; ++i) {
            const auto& e = pathNavAll_[pathNavFiltered_[i]];
            float ry = listR.y + i * kNavRowH - pathNavScrollY_;
            RectF rr{ listR.x + 4.0f, ry + 1.0f, listR.w - 16.0f, kNavRowH - 2.0f };
            bool sel = (i == pathNavCursor_);
            bool hov = listR.contains(mouseX_, mouseY_) && rr.contains(mouseX_, mouseY_);
            if (sel) r_.fill_rounded_rect(rr, 5.0f, th.bgSelected);
            else if (hov) r_.fill_rounded_rect(rr, 5.0f, th.bgHover);

            RectF ico{ rr.x + 6.0f, ry + 5.0f, 16.0f, 16.0f };
            if (auto* bmp = get_or_request_icon(e, false)) r_.draw_bitmap(bmp, ico, 1.0f, true);
            else if (e.isDrive) r_.draw_drive_glyph(ico, e.driveIsSsd, th.accent);
            else if (e.isDir) r_.draw_folder_glyph(ico, D2D1::ColorF(0.95f, 0.76f, 0.28f));
            else r_.draw_file_glyph(ico, th.textSecondary);

            r_.draw_text(e.name, { ico.right() + 8.0f, ry, rr.w - 34.0f, kNavRowH },
                         e.isDir ? th.textFolder : th.textPrimary, sel ? r_.fmt_ui_bold() : r_.fmt_ui());

            if (rr.bottom() >= listR.y && rr.y <= listR.bottom()) {
                clickTargets_.push_back({ rr, [this, i]() {
                    pathNavCursor_ = i;
                    commit_path_nav((GetKeyState(VK_CONTROL) & 0x8000) != 0);
                } });
            }
        }

        // Slim scrollbar indicator inside Path Navigator list
        float totalH = total * kNavRowH;
        if (totalH > listR.h + 1.0f) {
            float sbH = std::max(24.0f, listR.h * (listR.h / totalH));
            float sbY = listR.y + std::clamp(pathNavScrollY_ / std::max(1.0f, totalH - listR.h), 0.0f, 1.0f) * (listR.h - sbH);
            r_.fill_rounded_rect({ listR.right() - 6.0f, sbY, 4.5f, sbH }, 2.25f, th.border);
        }
    }
    r_.pop_clip();

    // Bottom Keyboard Legend Footer (exact Image 7 styled keycap pills!)
    RectF footR{ box.x, box.bottom() - kFooterH, box.w, kFooterH };
    r_.draw_line(footR.x, footR.y, footR.right(), footR.y, brd, 1.0f);
    struct HintPair { const wchar_t* key; const wchar_t* desc; };
    const HintPair hints[] = {
        { L"Up/Down", L"navigate" },
        { L"Enter", L"use" },
        { L"Tab", L"expand" },
        { L"Ctrl+Enter", L"open in split" },
        { L"Escape", L"dismiss" }
    };
    float totalHintW = 0.0f;
    float keyWs[5]{}, descWs[5]{};
    for (int k = 0; k < 5; ++k) {
        keyWs[k] = r_.measure_text_width(hints[k].key, r_.fmt_small()) + 12.0f;
        descWs[k] = r_.measure_text_width(hints[k].desc, r_.fmt_small()) + 10.0f;
        totalHintW += keyWs[k] + descWs[k] + 8.0f;
    }
    float hx = footR.x + std::max(10.0f, (footR.w - totalHintW) * 0.5f);
    r_.push_clip(footR.inset(6, 0));
    for (int k = 0; k < 5; ++k) {
        RectF kr{ hx, footR.y + 7.0f, keyWs[k], 20.0f };
        r_.fill_rounded_rect(kr, 4.0f, isLight ? th.bgCard : D2D1::ColorF(0.18f, 0.20f, 0.24f, anim));
        r_.stroke_rounded_rect(kr, 4.0f, brd, 0.9f);
        r_.draw_text(hints[k].key, kr, th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        hx += keyWs[k] + 4.0f;
        r_.draw_text(hints[k].desc, { hx, footR.y, descWs[k], kFooterH }, th.textMuted, r_.fmt_small());
        hx += descWs[k] + 4.0f;
    }
    r_.pop_clip();
}

// =========================================================================
// Rich Floating FilePilot Command Tooltip (Images 2, 3, 4, 6)
// =========================================================================
void App::render_tooltip() {
    const auto& tip = activeTooltip_;
    if (tip.line1.empty() && tip.cmd.empty()) return;
    const auto& th = r_.theme();
    bool isLight = (cfg_.theme == ThemeKind::CleanLight);

    bool hasLine1 = !tip.line1.empty();
    bool hasLine2 = !tip.line2.empty();
    bool hasCmd   = !tip.cmd.empty();

    float w1 = hasLine1 ? r_.measure_text_width(tip.line1, r_.fmt_ui()) : 0.0f;
    float w2 = hasLine2 ? r_.measure_text_width(tip.line2, r_.fmt_ui()) : 0.0f;
    float cmdLblW = hasCmd ? r_.measure_text_width(L"Cmd: ", r_.fmt_small()) : 0.0f;
    float cmdValW = hasCmd ? r_.measure_text_width(tip.cmd, r_.fmt_small()) : 0.0f;
    float hkPillW = (hasCmd && !tip.hotkey.empty()) ? (r_.measure_text_width(tip.hotkey, r_.fmt_small()) + 16.0f) : 0.0f;
    float cmdRowW = hasCmd ? (cmdLblW + cmdValW + (hkPillW > 0 ? (8.0f + hkPillW) : 0.0f)) : 0.0f;

    float boxW = std::max({ w1, w2, cmdRowW }) + 28.0f;
    float boxH = 14.0f + (hasLine1 ? 20.0f : 0.0f) + (hasLine2 ? 20.0f : 0.0f) + (hasCmd ? ((hasLine1 || hasLine2) ? 30.0f : 22.0f) : 0.0f);

    float anchorCx = tip.rect.x + tip.rect.w * 0.5f;
    float tx = std::clamp(anchorCx - boxW * 0.5f, 8.0f, std::max(8.0f, r_.width_dip() - boxW - 8.0f));
    float ty = tip.rect.y - boxH - 8.0f;
    if (ty < 8.0f) ty = tip.rect.bottom() + 8.0f; // flip below when near top header (like [◫] Toggle Quick Access!)

    RectF box{ tx, ty, boxW, boxH };
    D2D1_COLOR_F bg = isLight ? D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.98f) : D2D1::ColorF(0.11f, 0.12f, 0.14f, 0.98f);
    D2D1_COLOR_F brd = isLight ? th.border : D2D1::ColorF(0.28f, 0.30f, 0.35f, 1.0f);
    r_.fill_rounded_rect(box, 9.0f, bg);
    r_.stroke_rounded_rect(box, 9.0f, brd, 1.0f);

    float y = box.y + 7.0f;
    if (hasLine1) {
        r_.draw_text(tip.line1, { box.x + 12.0f, y, box.w - 24.0f, 20.0f }, th.textPrimary, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 20.0f;
    }
    if (hasLine2) {
        r_.draw_text(tip.line2, { box.x + 12.0f, y, box.w - 24.0f, 20.0f }, th.textPrimary, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 20.0f;
    }
    if (hasCmd) {
        if (hasLine1 || hasLine2) y += 6.0f;
        float rowX = box.x + (box.w - cmdRowW) * 0.5f;
        r_.draw_text(L"Cmd: ", { rowX, y, cmdLblW + 4.0f, 22.0f }, th.textPrimary, r_.fmt_small());
        rowX += cmdLblW;
        r_.draw_text(tip.cmd, { rowX, y, cmdValW + 4.0f, 22.0f }, th.textMuted, r_.fmt_small());
        if (hkPillW > 0.0f) {
            rowX += cmdValW + 8.0f;
            RectF hkr{ rowX, y + 1.0f, hkPillW, 20.0f };
            r_.fill_rounded_rect(hkr, 6.0f, isLight ? th.bgCard : D2D1::ColorF(0.19f, 0.21f, 0.25f, 1.0f));
            r_.stroke_rounded_rect(hkr, 6.0f, brd, 0.9f);
            r_.draw_text(tip.hotkey, hkr, th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
}

// =========================================================================
// Right Full-Bleed Multi-Mode Inspector & Live Media Foundation Video Player (Image 1!)
// =========================================================================
void App::render_inspector() {
    const auto& th = r_.theme();
    r_.fill_rect(inspectorRect_, th.bgPane);
    r_.draw_line(inspectorRect_.x, inspectorRect_.y, inspectorRect_.x, inspectorRect_.bottom(), th.border);
    videoScrubRect_ = { 0, 0, 0, 0 };

    // 1. Top Header Bar (34 dip — Filename + Fit/Fill + Expand + Close, matching Image 1 right side!)
    RectF topBar{ inspectorRect_.x + 1.0f, 0.0f, inspectorRect_.w - 1.0f, 34.0f };
    r_.fill_rect(topBar, th.bgWindow);
    r_.draw_line(topBar.x, topBar.bottom() - 0.5f, topBar.right(), topBar.bottom() - 0.5f, th.border);

    float rx = topBar.right() - 6.0f;
    // Close ×
    rx -= 24.0f;
    RectF closeB{ rx, 5.0f, 24.0f, 24.0f };
    if (closeB.contains(mouseX_, mouseY_)) r_.fill_rounded_rect(closeB, 5.0f, th.bgHover);
    r_.draw_text(L"×", closeB, th.textSecondary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ closeB, [this]() { toggle_inspector(); } });
    tooltipZones_.push_back({ closeB, L"Close Inspector", L"", L"Toggle Inspector", L"Space" });
    rx -= 4.0f;

    // Expand / Cinema Width toggle [⤢]
    rx -= 26.0f;
    RectF expB{ rx, 5.0f, 26.0f, 24.0f };
    if (inspectorExpanded_) r_.fill_rounded_rect(expB, 5.0f, th.accentSoft);
    else if (expB.contains(mouseX_, mouseY_)) r_.fill_rounded_rect(expB, 5.0f, th.bgHover);
    r_.draw_text(inspectorExpanded_ ? L"⤡" : L"⤢", expB, inspectorExpanded_ ? th.accent : th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ expB, [this]() { inspectorExpanded_ = !inspectorExpanded_; } });
    tooltipZones_.push_back({ expB, inspectorExpanded_ ? L"Restore normal Inspector width." : L"Expand Inspector for full cinema preview.", L"", L"Expand Preview", L"" });
    rx -= 4.0f;

    // Fit / Fill toggle for media previews
    if (quickLook_ && (quickLook_->kind == PreviewKind::Image || quickLook_->kind == PreviewKind::MediaOrDoc || quickLook_->isVideo)) {
        rx -= 36.0f;
        RectF fitB{ rx, 5.0f, 36.0f, 24.0f };
        if (inspectorFillMode_) r_.fill_rounded_rect(fitB, 5.0f, th.accentSoft);
        else if (fitB.contains(mouseX_, mouseY_)) r_.fill_rounded_rect(fitB, 5.0f, th.bgHover);
        r_.draw_text(inspectorFillMode_ ? L"Fill" : L"Fit", fitB, inspectorFillMode_ ? th.accent : th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ fitB, [this]() { inspectorFillMode_ = !inspectorFillMode_; } });
        tooltipZones_.push_back({ fitB, inspectorFillMode_ ? L"Edge-to-edge Fill crop." : L"Fit full frame without cropping.", L"", L"Toggle Fit / Fill", L"" });
        rx -= 4.0f;
    }

    std::wstring hdrTitle = quickLook_ ? quickLook_->name : L"Inspector";
    r_.draw_text(hdrTitle, { topBar.x + 12.0f, 0.0f, std::max(40.0f, rx - topBar.x - 16.0f), 34.0f }, th.textPrimary, r_.fmt_ui_bold());

    // 2. Compact Multi-Preview Mode Switcher Strip (32 dip: Preview | Info | Hex | Hash!)
    RectF modeBar{ inspectorRect_.x + 1.0f, topBar.bottom(), inspectorRect_.w - 1.0f, 32.0f };
    r_.fill_rect(modeBar, th.bgToolbar);
    r_.draw_line(modeBar.x, modeBar.bottom() - 0.5f, modeBar.right(), modeBar.bottom() - 0.5f, th.border);

    const std::pair<InspectorTab, const wchar_t*> modeTabs[4] = {
        { InspectorTab::Preview, L"Preview" },
        { InspectorTab::Info,    L"Info" },
        { InspectorTab::Hex,     L"Hex" },
        { InspectorTab::Hash,    L"Hash" }
    };
    float tabW = std::min(78.0f, (modeBar.w - 16.0f) * 0.25f);
    float mxTab = modeBar.x + 8.0f;
    for (int i = 0; i < 4; ++i) {
        RectF tb{ mxTab, modeBar.y + 4.0f, tabW - 4.0f, 24.0f };
        bool act = (inspectorTab_ == modeTabs[i].first);
        bool hov = tb.contains(mouseX_, mouseY_);
        if (act) {
            r_.fill_rounded_rect(tb, 5.0f, th.accentSoft);
            r_.stroke_rounded_rect(tb, 5.0f, D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.55f), 1.0f);
        } else if (hov) {
            r_.fill_rounded_rect(tb, 5.0f, th.bgHover);
        }
        r_.draw_text(modeTabs[i].second, tb, act ? th.accent : (hov ? th.textPrimary : th.textSecondary), act ? r_.fmt_ui_bold() : r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        InspectorTab chosen = modeTabs[i].first;
        clickTargets_.push_back({ tb, [this, chosen]() {
            inspectorTab_ = chosen;
            quickLookScrollY_ = 0.0f;
            if (chosen == InspectorTab::Hash && quickLook_ && quickLook_->sha256.empty() && !quickLook_->hashLoading) {
                request_quick_look_hashes();
            }
            if (chosen == InspectorTab::Hex && quickLook_ && quickLook_->hexLines.empty() && !quickLook_->localPreviewPath.empty()) {
                quickLook_->hexLines = load_hex_dump_lines(quickLook_->localPreviewPath, 4096);
            }
            if (chosen != InspectorTab::Preview) stop_video_playback();
        } });
        mxTab += tabW;
    }

    if (!quickLook_) {
        r_.draw_text(L"Select a file and press Space", { inspectorRect_.x + 16, modeBar.bottom() + 40, inspectorRect_.w - 32, 40 }, th.textMuted, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    RectF fullBody{ inspectorRect_.x + 1.0f, modeBar.bottom(), inspectorRect_.w - 1.0f, std::max(40.0f, inspectorRect_.bottom() - modeBar.bottom()) };
    r_.push_clip(fullBody);

    // =========================================================================
    // TAB 1: INFO (Complete File Metadata + Path Copy + Folder Peek)
    // =========================================================================
    if (inspectorTab_ == InspectorTab::Info) {
        RectF pad = fullBody.inset(12.0f, 10.0f);
        float y = pad.y - quickLookScrollY_;
        r_.draw_text(quickLook_->name, { pad.x, y, pad.w, 24.0f }, th.textPrimary, r_.fmt_ui_bold());
        y += 24.0f;
        r_.draw_text(quickLook_->typeLabel + L"  •  " + quickLook_->sizeText, { pad.x, y, pad.w, 18.0f }, th.accent, r_.fmt_small());
        y += 26.0f;

        auto drawKV = [&](const std::wstring& k, const std::wstring& v) {
            RectF row{ pad.x, y, pad.w, 24.0f };
            r_.draw_line(row.x, row.bottom(), row.right(), row.bottom(), D2D1::ColorF(th.border.r, th.border.g, th.border.b, 0.35f));
            r_.draw_text(k, { row.x, row.y, 92.0f, row.h }, th.textMuted, r_.fmt_small());
            r_.draw_text(v, { row.x + 96.0f, row.y, std::max(40.0f, row.w - 96.0f), row.h }, th.textPrimary, r_.fmt_small());
            y += 26.0f;
        };
        bool hasDimMeta = false;
        for (const auto& [k, _] : quickLook_->metadata) {
            if (k == L"Dimensions" || k == L"Resolution") { hasDimMeta = true; break; }
        }
        if (quickLook_->origImgW > 0 && !hasDimMeta) {
            drawKV(L"Dimensions", std::to_wstring(quickLook_->origImgW) + L" × " + std::to_wstring(quickLook_->origImgH) + L" px");
        }
        for (const auto& [k, v] : quickLook_->metadata) drawKV(k, v);

        y += 10.0f;
        RectF cpPath{ pad.x, y, 130.0f, 26.0f };
        r_.fill_rounded_rect(cpPath, 5.0f, cpPath.contains(mouseX_, mouseY_) ? th.accent : th.bgCard);
        r_.stroke_rounded_rect(cpPath, 5.0f, th.border);
        r_.draw_text(L"Copy Full Path", cpPath, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        std::wstring pCopy = quickLook_->path;
        clickTargets_.push_back({ cpPath, [this, pCopy]() { clipboard_set_text(hwnd_, pCopy); show_toast(L"Copied path"); } });

        RectF openExt{ cpPath.right() + 8.0f, y, 120.0f, 26.0f };
        r_.fill_rounded_rect(openExt, 5.0f, openExt.contains(mouseX_, mouseY_) ? th.accent : th.bgCard);
        r_.stroke_rounded_rect(openExt, 5.0f, th.border);
        r_.draw_text(L"Open Default App", openExt, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ openExt, [this, pCopy]() { shell_open_item(hwnd_, pCopy); } });

        r_.pop_clip();
        return;
    }

    // =========================================================================
    // TAB 2: HEX (Instant 4KB Binary Hex + ASCII Inspector for ANY File!)
    // =========================================================================
    if (inspectorTab_ == InspectorTab::Hex) {
        if (quickLook_->hexLines.empty() && !quickLook_->localPreviewPath.empty()) {
            quickLook_->hexLines = load_hex_dump_lines(quickLook_->localPreviewPath, 4096);
        }
        RectF codeBox = fullBody.inset(8.0f);
        r_.fill_rounded_rect(codeBox, 6.0f, th.bgInput);
        r_.stroke_rounded_rect(codeBox, 6.0f, th.border);
        r_.push_clip(codeBox.inset(6.0f));
        if (quickLook_->hexLines.empty()) {
            r_.draw_text(L"No binary bytes available for this item.", codeBox, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            float ly = codeBox.y + 6.0f - quickLookScrollY_;
            for (const auto& line : quickLook_->hexLines) {
                if (ly > codeBox.bottom()) break;
                if (ly + 18.0f >= codeBox.y) {
                    r_.draw_text(line, { codeBox.x + 8, ly, codeBox.w - 16, 18.0f }, th.textPrimary, r_.fmt_mono(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
                }
                ly += 18.0f;
            }
        }
        r_.pop_clip();
        r_.pop_clip();
        return;
    }

    // =========================================================================
    // TAB 3: HASH (On-Demand Hardware-Accelerated CNG SHA-256 & MD5 Checksums)
    // =========================================================================
    if (inspectorTab_ == InspectorTab::Hash) {
        RectF pad = fullBody.inset(12.0f);
        float y = pad.y;
        r_.draw_text(L"Cryptographic Checksums (Windows CNG)", { pad.x, y, pad.w, 22.0f }, th.textPrimary, r_.fmt_ui_bold());
        y += 28.0f;
        if (quickLook_->kind == PreviewKind::Folder || quickLook_->localPreviewPath.empty()) {
            r_.draw_text(L"Select a local file to compute SHA-256 & MD5 checksums.", { pad.x, y, pad.w, 36.0f }, th.textMuted, r_.fmt_small());
        } else if (!quickLook_->sha256.empty()) {
            auto drawHashCard = [&](const wchar_t* title, const std::wstring& val) {
                RectF hc{ pad.x, y, pad.w, 64.0f };
                r_.fill_rounded_rect(hc, 6.0f, th.bgCard);
                r_.stroke_rounded_rect(hc, 6.0f, th.border);
                r_.draw_text(title, { hc.x + 10, hc.y + 6, 120, 18 }, th.accent, r_.fmt_ui_bold());
                RectF cpB{ hc.right() - 62, hc.y + 5, 54, 20 };
                r_.fill_rounded_rect(cpB, 4.0f, cpB.contains(mouseX_, mouseY_) ? th.accent : th.bgInput);
                r_.draw_text(L"Copy", cpB, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({ cpB, [this, val, title]() { clipboard_set_text(hwnd_, val); show_toast(std::wstring(L"Copied ") + title); } });
                r_.draw_text_wrapped(val, hc.x + 10, hc.y + 28, hc.w - 20, 32.0f, th.textPrimary, r_.fmt_mono(), false);
                y += 72.0f;
            };
            drawHashCard(L"SHA-256", quickLook_->sha256);
            drawHashCard(L"MD5", quickLook_->md5);
            wchar_t hb[64]; swprintf_s(hb, L"Computed in %.1f ms via Windows CNG bcrypt.dll", quickLook_->hashElapsedMs);
            r_.draw_text(hb, { pad.x, y, pad.w, 20 }, th.success, r_.fmt_small());
        } else {
            RectF hBtn{ pad.x, y, pad.w, 32.0f };
            r_.fill_rounded_rect(hBtn, 6.0f, hBtn.contains(mouseX_, mouseY_) ? th.accent : th.accentSoft);
            r_.draw_text(quickLook_->hashLoading ? L"Computing SHA-256 & MD5..." : L"Compute SHA-256 & MD5 Checksums",
                         hBtn, th.textPrimary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
            if (!quickLook_->hashLoading) clickTargets_.push_back({ hBtn, [this]() { request_quick_look_hashes(); } });
        }
        r_.pop_clip();
        return;
    }

    // =========================================================================
    // TAB 0: FULL-BLEED PREVIEW (Edge-to-Edge High-Res Image / Live Video Player / Audio / Text / ZIP!)
    // =========================================================================
    if (quickLook_->isAudio && !quickLook_->localPreviewPath.empty()) {
        RectF pad = fullBody.inset(14.0f);
        float y = pad.y + 12.0f;
        r_.draw_text(quickLook_->name, { pad.x, y, pad.w, 26 }, th.textPrimary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 26.0f;
        r_.draw_text(quickLook_->typeLabel + L"  •  " + quickLook_->sizeText, { pad.x, y, pad.w, 18 }, th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 30.0f;

        RectF aBox{ pad.x, y, pad.w, 66.0f };
        r_.fill_rounded_rect(aBox, 8.0f, th.bgCard);
        r_.stroke_rounded_rect(aBox, 8.0f, th.border);
        bool thisTrack = (audioPlayer_.is_active() && _wcsicmp(audioPlayer_.current_path().c_str(), quickLook_->localPreviewPath.c_str()) == 0);
        RectF playB{ aBox.x + 10, aBox.y + 10, 78, 26 };
        r_.fill_rounded_rect(playB, 5.0f, playB.contains(mouseX_, mouseY_) ? th.accent : th.accentSoft);
        r_.draw_text(thisTrack ? (audioPlayer_.is_paused() ? L"▶ Resume" : L"⏸ Pause") : L"▶ Play", playB, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        std::wstring playPath = quickLook_->localPreviewPath;
        clickTargets_.push_back({ playB, [this, playPath, thisTrack]() {
            if (thisTrack) audioPlayer_.toggle_pause();
            else { if (audioPlayer_.play(playPath)) start_anim_timer(); else show_toast(L"Audio format unsupported by WinMM", true); }
        } });
        RectF stopB{ playB.right() + 6, aBox.y + 10, 60, 26 };
        r_.fill_rounded_rect(stopB, 5.0f, stopB.contains(mouseX_, mouseY_) ? th.danger : th.bgInput);
        r_.draw_text(L"⏹ Stop", stopB, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ stopB, [this]() { audioPlayer_.stop(); } });

        auto [posMs, durMs] = thisTrack ? audioPlayer_.get_progress() : std::pair<uint64_t, uint64_t>{ 0, 0 };
        wchar_t tbuf[48];
        swprintf_s(tbuf, L"%llu:%02llu / %llu:%02llu",
                   (unsigned long long)(posMs / 60000), (unsigned long long)((posMs / 1000) % 60),
                   (unsigned long long)(durMs / 60000), (unsigned long long)((durMs / 1000) % 60));
        r_.draw_text(tbuf, { stopB.right() + 6, aBox.y + 10, aBox.right() - stopB.right() - 16, 26 }, th.textSecondary, r_.fmt_mono(), DWRITE_TEXT_ALIGNMENT_TRAILING);

        RectF ptrack{ aBox.x + 10, aBox.y + 46, aBox.w - 20, 7 };
        r_.fill_rounded_rect(ptrack, 3.5f, th.border);
        if (durMs > 0) {
            float frac = std::clamp((float)posMs / (float)durMs, 0.0f, 1.0f);
            r_.fill_rounded_rect({ ptrack.x, ptrack.y, std::max(4.0f, ptrack.w * frac), ptrack.h }, 3.5f, th.accent);
        }
        r_.pop_clip();
        return;
    }

    if (quickLook_->kind == PreviewKind::Loading && !quickLookBmp_) {
        r_.draw_text(L"Loading preview...", fullBody, th.textMuted, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (quickLook_->kind == PreviewKind::Image || quickLook_->kind == PreviewKind::MediaOrDoc || quickLook_->kind == PreviewKind::CloudPlaceholder || (quickLook_->kind == PreviewKind::Loading && quickLookBmp_)) {
        // FULL-BLEED EDGE-TO-EDGE MEDIA PREVIEW (100% of Inspector Height — exact Image 1 FilePilot feel!)
        RectF mediaArea = fullBody.inset(4.0f, 4.0f);
        r_.fill_rect(fullBody, D2D1::ColorF(0.06f, 0.065f, 0.075f, 1.0f));
        if (quickLookBmp_) {
            if (inspectorFillMode_) {
                r_.draw_bitmap_cover(quickLookBmp_.Get(), mediaArea, 1.0f);
            } else {
                r_.draw_bitmap(quickLookBmp_.Get(), mediaArea, 1.0f, true, true /*HIGH_QUALITY_CUBIC razor-sharp!*/);
            }
            // Clicking directly on a video frame starts/pauses live playback!
            if (quickLook_->isVideo) {
                clickTargets_.push_back({ { mediaArea.x, mediaArea.y, mediaArea.w, std::max(20.0f, mediaArea.h - 68.0f) }, [this]() {
                    start_or_toggle_video_playback();
                } });
            }
        }

        // Floating Glass Bottom Overlay Controls (Video Play/Pause + Live Scrub Timeline OR Image Resolution Pill!)
        if (quickLook_->isVideo) {
            bool vidPlaying = videoPlayer_.is_playing() &&
                              _wcsicmp(videoPlayer_.current_path().c_str(), quickLook_->localPreviewPath.c_str()) == 0;
            RectF ctrlBar{ fullBody.x + 10.0f, fullBody.bottom() - 62.0f, std::max(120.0f, fullBody.w - 20.0f), 52.0f };
            r_.fill_rounded_rect(ctrlBar, 10.0f, D2D1::ColorF(0.08f, 0.09f, 0.11f, 0.86f));
            r_.stroke_rounded_rect(ctrlBar, 10.0f, D2D1::ColorF(1, 1, 1, 0.14f), 1.0f);
            clickTargets_.push_back({ ctrlBar, []() {} });

            // Live Play/Pause button (generous hit area + clicking timecode toggles playback too!)
            RectF pBtn{ ctrlBar.x + 8.0f, ctrlBar.y + 7.0f, 38.0f, 24.0f };
            r_.fill_rounded_rect(pBtn, 6.0f, pBtn.contains(mouseX_, mouseY_) ? th.accent : D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.82f));
            r_.draw_text(vidPlaying ? L"⏸" : L"▶", pBtn, D2D1::ColorF(1, 1, 1), r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({ { ctrlBar.x + 6.0f, ctrlBar.y + 4.0f, 136.0f, 30.0f }, [this]() { start_or_toggle_video_playback(); } });

            // Timecode + Resolution badge
            double dur = quickLook_->videoDurationSec;
            double cur = dur * quickLook_->videoSeekFrac;
            wchar_t tbuf[64];
            swprintf_s(tbuf, L"%d:%02d / %d:%02d", (int)cur / 60, (int)cur % 60, (int)dur / 60, (int)dur % 60);
            r_.draw_text(tbuf, { pBtn.right() + 8.0f, ctrlBar.y + 7.0f, 92.0f, 24.0f }, D2D1::ColorF(0.95f, 0.96f, 0.98f), r_.fmt_mono());

            if (quickLook_->origImgW > 0 && ctrlBar.w > 240.0f) {
                std::wstring resTxt = std::to_wstring(quickLook_->origImgW) + L"×" + std::to_wstring(quickLook_->origImgH) + L" • " + quickLook_->sizeText;
                r_.draw_text(resTxt, { pBtn.right() + 100.0f, ctrlBar.y + 7.0f, ctrlBar.right() - (pBtn.right() + 108.0f), 24.0f },
                             D2D1::ColorF(0.76f, 0.80f, 0.86f), r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_TRAILING);
            }

            // Interactive Draggable Video Scrub Timeline Bar!
            videoScrubRect_ = { ctrlBar.x + 10.0f, ctrlBar.y + 37.0f, ctrlBar.w - 20.0f, 6.0f };
            r_.fill_rounded_rect(videoScrubRect_, 3.0f, D2D1::ColorF(1, 1, 1, 0.20f));
            float sf = std::clamp((float)quickLook_->videoSeekFrac, 0.0f, 1.0f);
            float fillW = std::max(4.0f, videoScrubRect_.w * sf);
            r_.fill_rounded_rect({ videoScrubRect_.x, videoScrubRect_.y, fillW, videoScrubRect_.h }, 3.0f, th.accent);
            r_.fill_circle(videoScrubRect_.x + fillW, videoScrubRect_.y + 3.0f, 5.5f, D2D1::ColorF(1, 1, 1));
        } else if (quickLook_->origImgW > 0) {
            std::wstring info = std::to_wstring(quickLook_->origImgW) + L" × " + std::to_wstring(quickLook_->origImgH) + L" px  •  " + quickLook_->sizeText;
            float pw = std::min(fullBody.w - 24.0f, r_.measure_text_width(info, r_.fmt_small()) + 24.0f);
            RectF pill{ fullBody.x + (fullBody.w - pw) * 0.5f, fullBody.bottom() - 34.0f, pw, 24.0f };
            r_.fill_rounded_rect(pill, 12.0f, D2D1::ColorF(0.08f, 0.09f, 0.11f, 0.82f));
            r_.stroke_rounded_rect(pill, 12.0f, D2D1::ColorF(1, 1, 1, 0.14f), 1.0f);
            r_.draw_text(info, pill, D2D1::ColorF(0.92f, 0.94f, 0.98f), r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (!quickLook_->message.empty()) {
            RectF mPill{ fullBody.x + 14.0f, fullBody.y + 14.0f, fullBody.w - 28.0f, 44.0f };
            r_.fill_rounded_rect(mPill, 8.0f, D2D1::ColorF(0.08f, 0.09f, 0.11f, 0.88f));
            r_.draw_text(quickLook_->message, mPill.inset(8, 2), th.cloudColor, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    } else if (quickLook_->kind == PreviewKind::Text || quickLook_->kind == PreviewKind::Hex) {
        RectF codeBox = fullBody.inset(8.0f);
        r_.fill_rounded_rect(codeBox, 6.0f, th.bgInput);
        r_.stroke_rounded_rect(codeBox, 6.0f, th.border);
        r_.push_clip(codeBox.inset(6.0f));
        float ly = codeBox.y + 6.0f - quickLookScrollY_;
        for (size_t i = 0; i < quickLook_->textLines.size(); ++i) {
            const auto& line = quickLook_->textLines[i];
            bool isRtl = (quickLook_->kind == PreviewKind::Text) && has_rtl_chars(line);
            IDWriteTextFormat* lineFmt = isRtl ? r_.fmt_ui() : r_.fmt_mono();
            if (ly > codeBox.bottom()) break;
            float usedH = 18.0f;
            if (quickLook_->kind == PreviewKind::Hex) {
                if (ly + 18.0f >= codeBox.y) {
                    r_.draw_text(line, { codeBox.x + 8, ly, codeBox.w - 16, 18.0f }, th.textPrimary, r_.fmt_mono(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
                }
            } else {
                wchar_t ln[16];
                swprintf_s(ln, L"%3zu", i + 1);
                usedH = r_.draw_text_wrapped(line, codeBox.x + 42, ly, codeBox.w - 52, 200.0f, th.textPrimary, lineFmt, isRtl);
                if (ly + usedH >= codeBox.y) {
                    r_.draw_text(ln, { codeBox.x + 6, ly, 28, 18.0f }, th.textMuted, r_.fmt_mono(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
                }
            }
            ly += usedH;
        }
        r_.pop_clip();
    } else if (quickLook_->kind == PreviewKind::Archive) {
        RectF pad = fullBody.inset(10.0f);
        r_.draw_text(L"ZIP Contents (" + std::to_wstring(quickLook_->zipEntries.size()) + L" items)", { pad.x, pad.y, pad.w, 20 }, th.accent, r_.fmt_small());
        RectF zbox{ pad.x, pad.y + 24.0f, pad.w, pad.h - 24.0f };
        r_.fill_rounded_rect(zbox, 6.0f, th.bgInput);
        r_.push_clip(zbox.inset(6.0f));
        float ly = zbox.y + 6.0f - quickLookScrollY_;
        for (const auto& ze : quickLook_->zipEntries) {
            if (ly + 20 >= zbox.y && ly <= zbox.bottom()) {
                r_.draw_text(ze.name, { zbox.x + 8, ly, zbox.w - 84, 20 }, ze.isDir ? th.accent : th.textPrimary, r_.fmt_small());
                if (!ze.isDir) r_.draw_text(format_bytes(ze.uncompSize), { zbox.right() - 74, ly, 66, 20 }, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            ly += 20.0f;
        }
        r_.pop_clip();
    } else if (quickLook_->kind == PreviewKind::Folder) {
        RectF pad = fullBody.inset(12.0f);
        float y = pad.y - quickLookScrollY_;
        for (const auto& [k, v] : quickLook_->metadata) {
            r_.draw_text(k, { pad.x, y, 95, 20 }, th.textMuted, r_.fmt_small());
            r_.draw_text(v, { pad.x + 98, y, pad.w - 98, 20 }, th.textPrimary, r_.fmt_small());
            y += 22.0f;
        }
        y += 8.0f;
        for (const auto& line : quickLook_->textLines) {
            if (y + 20 > pad.bottom()) break;
            r_.draw_text(line, { pad.x + 4, y, pad.w - 8, 20 }, th.textSecondary, r_.fmt_small());
            y += 20.0f;
        }
    }

    r_.pop_clip();
}

// =========================================================================
// File Shelf Drawer (Arke-style cross-folder staging!)
// =========================================================================
void App::render_shelf_drawer() {
    const auto& th = r_.theme();
    r_.fill_rect(shelfRect_, th.bgCard);
    r_.draw_line(shelfRect_.x, shelfRect_.y, shelfRect_.right(), shelfRect_.y, th.border, 1.2f);

    r_.draw_text(L"FILE SHELF (" + std::to_wstring(shelfPaths_.size()) + L" staged) — press B or drag files here",
                 { shelfRect_.x + 12, shelfRect_.y + 6, 380, 22 }, th.accent, r_.fmt_small());

    auto drawBtn = [&](float x, float w, const wchar_t* lbl, D2D1_COLOR_F bg, std::function<void()> cb) {
        RectF br{ x, shelfRect_.y + 5, w, 24 };
        r_.fill_rounded_rect(br, 4.0f, br.contains(mouseX_, mouseY_) ? th.accent : bg);
        r_.draw_text(lbl, br, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ br, std::move(cb) });
    };
    float rx = shelfRect_.right() - 10;
    rx -= 52; drawBtn(rx, 52, L"Clear", th.bgHover, [this]() { shelfPaths_.clear(); }); rx -= 6;
    rx -= 96; drawBtn(rx, 96, L"Move All Here", th.accentSoft, [this]() { shelf_copy_or_move(true); }); rx -= 6;
    rx -= 96; drawBtn(rx, 96, L"Copy All Here", th.accentSoft, [this]() { shelf_copy_or_move(false); });

    RectF itemsArea{ shelfRect_.x + 10, shelfRect_.y + 34, shelfRect_.w - 20, shelfRect_.h - 42 };
    r_.push_clip(itemsArea);
    if (shelfPaths_.empty()) {
        r_.draw_text(L"Shelf is empty. Select files and press [B] (or drag here) to collect files across folders.",
                     itemsArea, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        float cx = itemsArea.x;
        for (size_t i = 0; i < shelfPaths_.size() && cx < itemsArea.right() - 20; ++i) {
            std::wstring nm = filename_of(shelfPaths_[i]);
            float pw = std::clamp(r_.measure_text_width(nm, r_.fmt_small()) + 34.0f, 70.0f, 190.0f);
            RectF pill{ cx, itemsArea.y + 8, pw, 28 };
            r_.fill_rounded_rect(pill, 6.0f, th.bgInput);
            r_.stroke_rounded_rect(pill, 6.0f, th.border);
            r_.draw_text(nm, { pill.x + 8, pill.y, pill.w - 26, pill.h }, th.textPrimary, r_.fmt_small());
            RectF rm{ pill.right() - 20, pill.y + 4, 18, 20 };
            r_.draw_text(L"×", rm, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({ rm, [this, i]() { if (i < shelfPaths_.size()) shelfPaths_.erase(shelfPaths_.begin() + i); } });
            cx += pw + 8.0f;
        }
    }
    r_.pop_clip();
}

// =========================================================================
// High-Speed Transfer Queue Drawer with Live MB/s Sparkline Graph
// =========================================================================
void App::render_transfer_drawer() {
    const auto& th = r_.theme();
    r_.fill_rect(transferRect_, th.bgCard);
    r_.draw_line(transferRect_.x, transferRect_.y, transferRect_.right(), transferRect_.y, th.accent, 1.5f);

    auto snaps = transfers_->get_snapshots();
    r_.draw_text(L"TRANSFER QUEUE (" + std::to_wstring(snaps.size()) + L")",
                 { transferRect_.x + 12, transferRect_.y + 6, 260, 22 }, th.textPrimary, r_.fmt_ui_bold());

    RectF clearB{ transferRect_.right() - 140, transferRect_.y + 5, 96, 22 };
    r_.fill_rounded_rect(clearB, 4.0f, clearB.contains(mouseX_, mouseY_) ? th.bgHover : th.bgInput);
    r_.draw_text(L"Clear Finished", clearB, th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ clearB, [this]() { transfers_->clear_finished(); } });

    RectF closeB{ transferRect_.right() - 34, transferRect_.y + 5, 24, 22 };
    r_.draw_text(L"×", closeB, th.textSecondary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ closeB, [this]() { showTransfers_ = false; } });

    RectF listR{ transferRect_.x + 10, transferRect_.y + 32, transferRect_.w - 20, transferRect_.h - 38 };
    r_.push_clip(listR);
    if (snaps.empty()) {
        r_.draw_text(L"No active or recent transfers.", listR, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        float y = listR.y;
        // Show most recent jobs first
        for (auto it = snaps.rbegin(); it != snaps.rend() && y < listR.bottom(); ++it) {
            const auto& j = *it;
            RectF card{ listR.x, y, listR.w, 64 };
            r_.fill_rounded_rect(card, 6.0f, th.bgInput);
            r_.stroke_rounded_rect(card, 6.0f, th.border);

            std::wstring modeTag = j.usingParallelSsd ? L" [SSD Parallel]" : L"";
            r_.draw_text(j.label + modeTag, { card.x + 10, card.y + 4, card.w - 300, 20 }, th.textPrimary, r_.fmt_ui_bold());
            std::wstring sub = j.currentFile.empty() ? j.errorMsg : j.currentFile;
            r_.draw_text(sub, { card.x + 10, card.y + 24, card.w - 300, 18 }, j.state == TransferState::Failed ? th.danger : th.textSecondary, r_.fmt_small());

            // Progress bar
            float pct = (j.totalBytes > 0) ? std::clamp((float)j.doneBytes / (float)j.totalBytes, 0.0f, 1.0f)
                      : ((j.totalItems > 0) ? std::clamp((float)j.doneItems / (float)j.totalItems, 0.0f, 1.0f) : 0.0f);
            if (j.state == TransferState::Done) pct = 1.0f;
            RectF pb{ card.x + 10, card.y + 48, card.w - 300, 7 };
            r_.fill_rounded_rect(pb, 3.0f, th.border);
            D2D1_COLOR_F pc = (j.state == TransferState::Done) ? th.success : (j.state == TransferState::Failed ? th.danger : (j.state == TransferState::Paused ? th.warning : th.accent));
            r_.fill_rounded_rect({ pb.x, pb.y, std::max(4.0f, pb.w * pct), pb.h }, 3.0f, pc);

            // Live 60-sample MB/s Sparkline Graph!
            RectF graphR{ card.right() - 275, card.y + 8, 120, 48 };
            r_.fill_rounded_rect(graphR, 4.0f, th.bgCard);
            if (j.historyCount > 1) {
                float maxV = 10.0f;
                for (uint32_t k = 0; k < j.historyCount; ++k) maxV = std::max(maxV, j.speedHistory[k]);
                float dx = graphR.w / 59.0f;
                for (uint32_t k = 1; k < j.historyCount; ++k) {
                    float x0 = graphR.x + (k - 1) * dx;
                    float x1 = graphR.x + k * dx;
                    float y0 = graphR.bottom() - 4.0f - (j.speedHistory[k - 1] / maxV) * (graphR.h - 8.0f);
                    float y1 = graphR.bottom() - 4.0f - (j.speedHistory[k] / maxV) * (graphR.h - 8.0f);
                    r_.draw_line(x0, y0, x1, y1, th.accent, 1.6f);
                }
            }
            std::wstring spd = (j.state == TransferState::Running) ? format_speed(j.speedBps)
                             : (j.state == TransferState::Done ? L"Done" : (j.state == TransferState::Paused ? L"Paused" : (j.state == TransferState::Cancelled ? L"Cancelled" : (j.state == TransferState::Failed ? L"Failed" : L"Queued"))));
            r_.draw_text(spd, { graphR.x + 4, graphR.y + 2, graphR.w - 8, 16 }, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            // Pause / Cancel controls
            if (j.state == TransferState::Running || j.state == TransferState::Paused || j.state == TransferState::Queued) {
                RectF pbtn{ card.right() - 144, card.y + 18, 64, 26 };
                r_.fill_rounded_rect(pbtn, 4.0f, pbtn.contains(mouseX_, mouseY_) ? th.bgHover : th.bgCard);
                r_.draw_text(j.state == TransferState::Paused ? L"Resume" : L"Pause", pbtn, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
                uint64_t jid = j.id;
                clickTargets_.push_back({ pbtn, [this, jid]() { transfers_->toggle_pause(jid); } });

                RectF cbtn{ card.right() - 74, card.y + 18, 64, 26 };
                r_.fill_rounded_rect(cbtn, 4.0f, cbtn.contains(mouseX_, mouseY_) ? th.danger : th.bgCard);
                r_.draw_text(L"Cancel", cbtn, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({ cbtn, [this, jid]() { transfers_->cancel_job(jid); } });
            }
            y += 70.0f;
        }
    }
    r_.pop_clip();
}

// =========================================================================
// Bottom Status Bar
// =========================================================================
void App::render_statusbar() {
    const auto& th = r_.theme();
    r_.fill_rect(statusBarRect_, th.bgToolbar);
    r_.draw_line(statusBarRect_.x, statusBarRect_.y + 0.5f, statusBarRect_.right(), statusBarRect_.y + 0.5f, th.border);

    const auto& pane = active_pane();
    const auto& t = pane.tab();
    std::wstring leftInfo;
    if (t.snapshot) {
        wchar_t buf[256];
        if (!t.filterInput.text.empty() && !t.recursiveSearchMode) {
            swprintf_s(buf, L"%zu / %zu items matching \"%s\"\x200E  •  %.1f ms",
                       t.rows.size(), t.snapshot->entries.size(),
                       t.filterInput.text.c_str(), t.snapshot->loadMs);
        } else {
            swprintf_s(buf, L"%zu items (%u folders, %u files)  •  %s  •  %.1f ms",
                       t.rows.size(), t.snapshot->dirCount, t.snapshot->fileCount,
                       format_bytes(t.snapshot->totalFileBytes).c_str(), t.snapshot->loadMs);
        }
        leftInfo = buf;
    }
    if (!t.selectedPaths.empty()) {
        leftInfo += L"   |   " + std::to_wstring(t.selectedPaths.size()) + L" selected";
    }
    r_.draw_text(leftInfo, { 12, statusBarRect_.y, statusBarRect_.w - 380, statusBarRect_.h }, th.textSecondary, r_.fmt_small());

    // Right side of status bar: [ADMIN] [Transfers] [Settings] [Theme]
    float sx = statusBarRect_.right() - 8.0f;
    RectF thBtn{ sx - 76, statusBarRect_.y + 3, 76, 22 };
    if (thBtn.contains(mouseX_, mouseY_)) r_.fill_rounded_rect(thBtn, 4.0f, th.bgHover);
    const wchar_t* thName = (cfg_.theme == ThemeKind::ObsidianDark) ? L"Obsidian" : (cfg_.theme == ThemeKind::MidnightBlue ? L"Midnight" : L"Light");
    r_.draw_text(thName, thBtn, th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ thBtn, [this]() {
        cfg_.theme = (ThemeKind)(((int)cfg_.theme + 1) % 3);
        r_.apply_config(cfg_);
        save_config(cfg_);
    } });
    sx -= 80.0f;

    RectF setBtn{ sx - 74, statusBarRect_.y + 3, 74, 22 };
    if (setBtn.contains(mouseX_, mouseY_)) r_.fill_rounded_rect(setBtn, 4.0f, th.bgHover);
    r_.draw_text(L"⚙ Settings", setBtn, th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ setBtn, [this]() { open_settings(); } });
    sx -= 78.0f;

    auto xSnaps = transfers_->get_snapshots();
    std::wstring xLbl = L"Transfers";
    bool xActive = transfers_->has_active_jobs();
    for (const auto& j : xSnaps) {
        if (j.state == TransferState::Running) {
            xLbl = L"Transferring • " + format_speed(j.speedBps);
            break;
        }
    }
    float xw = xActive ? 156.0f : 78.0f;
    RectF xBtn{ sx - xw, statusBarRect_.y + 3, xw, 22 };
    if (xActive || xBtn.contains(mouseX_, mouseY_)) r_.fill_rounded_rect(xBtn, 4.0f, xActive ? th.accentSoft : th.bgHover);
    r_.draw_text(xLbl, xBtn, xActive ? th.accent : th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ xBtn, [this]() { showTransfers_ = !showTransfers_; } });
    sx -= xw + 6.0f;

    if (isElevated_) {
        RectF adm{ sx - 58, statusBarRect_.y + 4, 58, 20 };
        r_.fill_rounded_rect(adm, 4.0f, D2D1::ColorF(th.warning.r, th.warning.g, th.warning.b, 0.22f));
        r_.draw_text(L"ADMIN", adm, th.warning, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

// =========================================================================
// Modal Overlays (Command Palette, Quick GoTo, Batch Rename, Treemap, Duplicates, Diff, Settings)
// =========================================================================
void App::render_overlay() {
    const auto& th = r_.theme();
    r_.fill_rect({ 0, 0, r_.width_dip(), r_.height_dip() }, D2D1::ColorF(0, 0, 0, 0.50f));

    if (overlay_ == ActiveOverlay::Treemap)    { render_treemap_modal();    return; }
    if (overlay_ == ActiveOverlay::Duplicates) { render_duplicates_modal(); return; }
    if (overlay_ == ActiveOverlay::FileDiff)   { render_diff_modal();       return; }
    if (overlay_ == ActiveOverlay::Settings)   { render_settings_modal();   return; }

    if (overlay_ == ActiveOverlay::CommandPalette || overlay_ == ActiveOverlay::QuickGoTo) {
        float w = std::min(620.0f, r_.width_dip() - 60.0f);
        float h = std::min(440.0f, r_.height_dip() - 100.0f);
        RectF box{ (r_.width_dip() - w) * 0.5f, 70.0f, w, h };
        r_.fill_rounded_rect(box, 10.0f, th.bgOverlay);
        r_.stroke_rounded_rect(box, 10.0f, th.borderFocus, 1.5f);

        RectF inp{ box.x + 14, box.y + 14, box.w - 28, 34 };
        overlayInput_.render(r_, inp, r_.fmt_ui());
        clickTargets_.push_back({ box, []() {} }); // eat backdrop click inside modal

        RectF listR{ box.x + 10, inp.bottom() + 10, box.w - 20, box.bottom() - inp.bottom() - 20 };
        r_.push_clip(listR);
        const float rh = 30.0f;
        int total = (overlay_ == ActiveOverlay::CommandPalette) ? (int)filteredCommands_.size() : (int)filteredGoTo_.size();
        int maxShow = std::min(total, (int)(listR.h / rh));
        int startIdx = std::max(0, overlayCursor_ - maxShow + 2);

        for (int i = 0; i < maxShow && startIdx + i < total; ++i) {
            int idx = startIdx + i;
            RectF rr{ listR.x, listR.y + i * rh, listR.w, rh - 2 };
            bool sel = (idx == overlayCursor_);
            bool hov = rr.contains(mouseX_, mouseY_);
            if (sel) r_.fill_rounded_rect(rr, 5.0f, th.bgSelected);
            else if (hov) r_.fill_rounded_rect(rr, 5.0f, th.bgHover);

            if (overlay_ == ActiveOverlay::CommandPalette) {
                const auto& cmd = allCommands_[filteredCommands_[idx]];
                r_.draw_text(cmd.title, { rr.x + 12, rr.y, rr.w - 130, rr.h }, th.textPrimary);
                r_.draw_text(cmd.hotkey, { rr.right() - 118, rr.y, 106, rr.h }, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_TRAILING);
                clickTargets_.push_back({ rr, [this, idx]() {
                    auto act = allCommands_[filteredCommands_[idx]].action;
                    close_overlay();
                    if (act) act();
                } });
            } else {
                const auto& gt = allGoTo_[filteredGoTo_[idx]];
                r_.draw_text(gt.label, { rr.x + 12, rr.y, 200, rr.h }, th.textPrimary, r_.fmt_ui_bold());
                r_.draw_text(gt.path,  { rr.x + 216, rr.y, rr.w - 296, rr.h }, th.textSecondary, r_.fmt_small());
                r_.draw_text(gt.kind,  { rr.right() - 74, rr.y, 64, rr.h }, th.accent, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_TRAILING);
                clickTargets_.push_back({ rr, [this, idx]() {
                    std::wstring dest = allGoTo_[filteredGoTo_[idx]].path;
                    close_overlay();
                    navigate_tab(activePane_, active_pane().activeTab, dest, true);
                } });
            }
        }
        r_.pop_clip();
        return;
    }

    if (overlay_ == ActiveOverlay::BatchRename) {
        float w = std::min(780.0f, r_.width_dip() - 60.0f);
        float h = std::min(560.0f, r_.height_dip() - 80.0f);
        RectF box{ (r_.width_dip() - w) * 0.5f, (r_.height_dip() - h) * 0.5f, w, h };
        r_.fill_rounded_rect(box, 10.0f, th.bgOverlay);
        r_.stroke_rounded_rect(box, 10.0f, th.borderFocus, 1.5f);
        clickTargets_.push_back({ box, []() {} });

        r_.draw_text(L"Batch Rename (" + std::to_wstring(brPreview_.size()) + L" items)  —  Tab switches fields, Enter applies",
                     { box.x + 16, box.y + 12, box.w - 60, 26 }, th.textPrimary, r_.fmt_ui_bold());

        float fy = box.y + 46.0f;
        float halfW = (box.w - 44.0f) * 0.5f;
        auto drawField = [&](RectF fr, const wchar_t* lbl, TextInput& inp, int fid) {
            r_.draw_text(lbl, { fr.x, fr.y, 70, 28 }, th.textSecondary, r_.fmt_small());
            RectF ir{ fr.x + 74, fr.y, fr.w - 74, 28 };
            inp.render(r_, ir, r_.fmt_small());
            clickTargets_.push_back({ ir, [this, fid, ir]() {
                TextInput* fields[5] = { &brFind_, &brReplace_, &brPrefix_, &brSuffix_, &brTemplate_ };
                for (int k = 0; k < 5; ++k) fields[k]->focused = (k == fid);
                brFocusField_ = fid;
                fields[fid]->on_mouse_down(r_, ir, mouseX_, mouseY_, false, r_.fmt_small());
            } });
        };

        drawField({ box.x + 16, fy, halfW, 28 }, L"Find", brFind_, 0);
        drawField({ box.x + 28 + halfW, fy, halfW, 28 }, L"Replace", brReplace_, 1);
        fy += 36;
        drawField({ box.x + 16, fy, halfW, 28 }, L"Prefix", brPrefix_, 2);
        drawField({ box.x + 28 + halfW, fy, halfW, 28 }, L"Suffix", brSuffix_, 3);
        fy += 36;
        drawField({ box.x + 16, fy, box.w - 32, 28 }, L"Template", brTemplate_, 4);
        fy += 36;

        // Option toggle chips: Regex, Case-Sensitive, Case Transform
        float ox = box.x + 16;
        auto chip = [&](float cw, const std::wstring& lbl, bool on, std::function<void()> cb) {
            RectF cr{ ox, fy, cw, 26 };
            r_.fill_rounded_rect(cr, 5.0f, on ? th.accentSoft : th.bgCard);
            r_.stroke_rounded_rect(cr, 5.0f, on ? th.accent : th.border);
            r_.draw_text(lbl, cr, on ? th.accent : th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({ cr, std::move(cb) });
            ox += cw + 8;
        };
        chip(90, brOpts_.useRegex ? L"Regex: ON" : L"Regex: OFF", brOpts_.useRegex, [this]() { brOpts_.useRegex = !brOpts_.useRegex; refresh_batch_rename_preview(); });
        chip(120, brOpts_.caseSensitive ? L"Match Case: ON" : L"Match Case: OFF", brOpts_.caseSensitive, [this]() { brOpts_.caseSensitive = !brOpts_.caseSensitive; refresh_batch_rename_preview(); });
        const wchar_t* caseLbls[] = { L"Case: Unchanged", L"Case: lowercase", L"Case: UPPERCASE", L"Case: Title Case" };
        chip(135, caseLbls[(int)brOpts_.caseMode], brOpts_.caseMode != CaseTransform::Unchanged, [this]() {
            brOpts_.caseMode = (CaseTransform)(((int)brOpts_.caseMode + 1) % 4);
            refresh_batch_rename_preview();
        });

        // Live Preview Table
        RectF tbl{ box.x + 16, fy + 36, box.w - 32, box.bottom() - (fy + 36) - 52 };
        r_.fill_rounded_rect(tbl, 6.0f, th.bgInput);
        r_.stroke_rounded_rect(tbl, 6.0f, th.border);
        r_.push_clip(tbl.inset(4.0f));
        float py = tbl.y + 6.0f - brScrollY_;
        for (const auto& it : brPreview_) {
            if (py + 24 >= tbl.y && py <= tbl.bottom()) {
                float colW = (tbl.w - 40) * 0.5f;
                r_.draw_text(it.originalName, { tbl.x + 10, py, colW, 22 }, th.textSecondary, r_.fmt_small());
                r_.draw_text(L"→", { tbl.x + 10 + colW, py, 20, 22 }, th.textMuted, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
                D2D1_COLOR_F nc = it.conflict ? th.danger : (it.changed ? th.success : th.textMuted);
                r_.draw_text(it.conflict ? (it.newName + L"  [" + it.error + L"]") : it.newName,
                             { tbl.x + 30 + colW, py, colW, 22 }, nc, r_.fmt_small());
            }
            py += 24.0f;
        }
        r_.pop_clip();

        // Cancel & Apply Buttons
        RectF cancelB{ box.right() - 210, box.bottom() - 40, 90, 28 };
        r_.fill_rounded_rect(cancelB, 5.0f, th.bgCard);
        r_.draw_text(L"Cancel", cancelB, th.textSecondary, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ cancelB, [this]() { close_overlay(); } });

        RectF applyB{ box.right() - 110, box.bottom() - 40, 94, 28 };
        r_.fill_rounded_rect(applyB, 5.0f, th.accent);
        r_.draw_text(L"Apply Rename", applyB, D2D1::ColorF(1, 1, 1), r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ applyB, [this]() {
            BatchRenameRecord rec;
            std::wstring err;
            if (execute_batch_rename(brPreview_, rec, err)) {
                if (!rec.pairs.empty()) {
                    UndoAction ua;
                    ua.kind = UndoKind::Rename;
                    ua.description = L"Batch rename (" + std::to_wstring(rec.pairs.size()) + L" items)";
                    ua.renameRec = std::move(rec);
                    push_undo(std::move(ua));
                }
                show_toast(L"Renamed " + std::to_wstring(brPreview_.size()) + L" item(s)");
                close_overlay();
                refresh_tab(activePane_, active_pane().activeTab);
            } else {
                show_toast(err, true);
            }
        } });
    }
}

void App::render_conflict_modal() {
    auto opt = transfers_->get_active_conflict();
    if (!opt) return;
    const auto& c = *opt;
    const auto& th = r_.theme();

    r_.fill_rect({ 0, 0, r_.width_dip(), r_.height_dip() }, D2D1::ColorF(0, 0, 0, 0.55f));
    RectF box{ (r_.width_dip() - 520.0f) * 0.5f, (r_.height_dip() - 230.0f) * 0.5f, 520.0f, 230.0f };
    r_.fill_rounded_rect(box, 10.0f, th.bgOverlay);
    r_.stroke_rounded_rect(box, 10.0f, th.warning, 1.5f);
    clickTargets_.push_back({ box, []() {} });

    r_.draw_text(L"File Already Exists", { box.x + 18, box.y + 14, box.w - 36, 26 }, th.warning, r_.fmt_title());
    r_.draw_text(filename_of(c.dstPath), { box.x + 18, box.y + 46, box.w - 36, 24 }, th.textPrimary, r_.fmt_ui_bold());
    r_.draw_text(L"Source:      " + format_bytes(c.srcSize) + L"  •  " + format_filetime(c.srcMod), { box.x + 18, box.y + 78, box.w - 36, 20 }, th.textSecondary, r_.fmt_small());
    r_.draw_text(L"Destination: " + format_bytes(c.dstSize) + L"  •  " + format_filetime(c.dstMod), { box.x + 18, box.y + 100, box.w - 36, 20 }, th.textSecondary, r_.fmt_small());

    // Apply to all toggle
    RectF allR{ box.x + 18, box.y + 132, 180, 24 };
    r_.draw_text(conflictApplyAll_ ? L"[✓] Apply to all conflicts" : L"[ ] Apply to all conflicts", allR, th.textPrimary, r_.fmt_small());
    clickTargets_.push_back({ allR, [this]() { conflictApplyAll_ = !conflictApplyAll_; } });

    auto actBtn = [&](float x, float w, const wchar_t* lbl, ConflictAction act, D2D1_COLOR_F bg) {
        RectF br{ x, box.bottom() - 44, w, 30 };
        r_.fill_rounded_rect(br, 5.0f, br.contains(mouseX_, mouseY_) ? th.accent : bg);
        r_.draw_text(lbl, br, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        uint64_t jid = c.jobId;
        clickTargets_.push_back({ br, [this, jid, act]() {
            transfers_->resolve_conflict(jid, act, conflictApplyAll_);
        } });
    };
    actBtn(box.x + 18,  108, L"Overwrite",    ConflictAction::Overwrite,        th.danger);
    actBtn(box.x + 134, 114, L"If Newer",     ConflictAction::OverwriteIfNewer, th.accentSoft);
    actBtn(box.x + 256, 114, L"Keep Both",    ConflictAction::AutoRename,       th.accentSoft);
    actBtn(box.x + 378, 120, L"Skip",         ConflictAction::Skip,             th.bgCard);
}

} // namespace hp
