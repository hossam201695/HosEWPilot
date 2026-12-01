#include "app.h"
#include <cmath>

namespace hp {

static D2D1_COLOR_F treemap_color(const std::wstring& cat, bool lightTheme) {
    float lum = lightTheme ? 0.85f : 0.65f;
    if (cat == L"dir")     return D2D1::ColorF(0.20f * lum, 0.52f * lum, 0.92f * lum, 0.88f);
    if (cat == L"video")   return D2D1::ColorF(0.84f * lum, 0.34f * lum, 0.44f * lum, 0.88f);
    if (cat == L"image")   return D2D1::ColorF(0.24f * lum, 0.72f * lum, 0.54f * lum, 0.88f);
    if (cat == L"audio")   return D2D1::ColorF(0.74f * lum, 0.44f * lum, 0.90f * lum, 0.88f);
    if (cat == L"archive") return D2D1::ColorF(0.90f * lum, 0.62f * lum, 0.18f * lum, 0.88f);
    if (cat == L"code")    return D2D1::ColorF(0.22f * lum, 0.74f * lum, 0.82f * lum, 0.88f);
    if (cat == L"doc")     return D2D1::ColorF(0.42f * lum, 0.58f * lum, 0.88f * lum, 0.88f);
    return D2D1::ColorF(0.46f * lum, 0.50f * lum, 0.58f * lum, 0.88f);
}

// =========================================================================
// Disk Space Treemap Visualizer Modal (Ctrl+Shift+D)
// =========================================================================
void App::render_treemap_modal() {
    const auto& th = r_.theme();
    bool isLight = (cfg_.theme == ThemeKind::CleanLight);
    float w = std::min(1060.0f, r_.width_dip() - 56.0f);
    float h = std::min(680.0f, r_.height_dip() - 72.0f);
    RectF box{ (r_.width_dip() - w) * 0.5f, (r_.height_dip() - h) * 0.5f, w, h };

    r_.fill_rounded_rect(box, 10.0f, th.bgOverlay);
    r_.stroke_rounded_rect(box, 10.0f, th.borderFocus, 1.5f);
    clickTargets_.push_back({ box, []() {} });

    uint64_t totalSz = 0;
    for (const auto& it : treemapItems_) totalSz += it.size;

    r_.draw_text(L"Disk Space Treemap — " + treemapPath_ + L"  (" + format_bytes(totalSz) + L")",
                 { box.x + 16, box.y + 12, box.w - 250, 26 }, th.textPrimary, r_.fmt_ui_bold());

    // Header buttons: Up, Recalc, Close
    auto hdrBtn = [&](float x, float bw, const wchar_t* lbl, std::function<void()> cb) {
        RectF br{ x, box.y + 11, bw, 26 };
        r_.fill_rounded_rect(br, 5.0f, br.contains(mouseX_, mouseY_) ? th.bgHover : th.bgCard);
        r_.stroke_rounded_rect(br, 5.0f, th.border);
        r_.draw_text(lbl, br, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ br, std::move(cb) });
    };
    hdrBtn(box.right() - 224, 62, L"↑ Up", [this]() {
        go_up(activePane_);
        treemapPath_ = active_pane().tab().path;
        rebuild_treemap_items();
    });
    hdrBtn(box.right() - 154, 106, L"Scan Sizes", [this]() {
        trigger_folder_sizes(activePane_, active_pane().activeTab);
        show_toast(L"Scanning folder sizes for Treemap...");
    });
    hdrBtn(box.right() - 40, 26, L"×", [this]() { close_overlay(); });

    // Legend strip
    float lx = box.x + 16;
    float ly = box.y + 44;
    const std::pair<const wchar_t*, const wchar_t*> legend[] = {
        { L"dir", L"Folders" }, { L"video", L"Video" }, { L"image", L"Images" },
        { L"audio", L"Audio" }, { L"archive", L"Archives" }, { L"code", L"Code" }, { L"other", L"Other" }
    };
    for (const auto& [cat, lbl] : legend) {
        r_.fill_rounded_rect({ lx, ly + 4, 10, 10 }, 2.0f, treemap_color(cat, isLight));
        float tw = r_.measure_text_width(lbl, r_.fmt_small()) + 18.0f;
        r_.draw_text(lbl, { lx + 14, ly, tw, 18 }, th.textSecondary, r_.fmt_small());
        lx += tw + 10.0f;
    }

    RectF area{ box.x + 16, box.y + 68, box.w - 32, box.h - 110 };
    if (std::abs(area.w - treemapArea_.w) > 2.0f || std::abs(area.h - treemapArea_.h) > 2.0f ||
        std::abs(area.x - treemapArea_.x) > 2.0f || std::abs(area.y - treemapArea_.y) > 2.0f) {
        treemapArea_ = area;
        compute_treemap_layout(treemapItems_, treemapArea_);
    }

    r_.fill_rounded_rect(area, 6.0f, th.bgInput);
    r_.push_clip(area);
    treemapHoverIdx_ = -1;

    if (treemapItems_.empty()) {
        r_.draw_text(L"No sized items yet. Click 'Scan Sizes' to calculate folder sizes, or open a folder with files.",
                     area, th.textMuted, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        for (int i = 0; i < (int)treemapItems_.size(); ++i) {
            const auto& it = treemapItems_[i];
            if (it.rect.w < 2.0f || it.rect.h < 2.0f) continue;
            RectF tile = it.rect.inset(1.2f);
            bool hov = area.contains(mouseX_, mouseY_) && it.rect.contains(mouseX_, mouseY_);
            if (hov) treemapHoverIdx_ = i;

            D2D1_COLOR_F col = treemap_color(it.category, isLight);
            if (hov) { col.r = std::min(1.0f, col.r * 1.25f); col.g = std::min(1.0f, col.g * 1.25f); col.b = std::min(1.0f, col.b * 1.25f); }
            r_.fill_rounded_rect(tile, 3.0f, col);
            r_.stroke_rounded_rect(tile, 3.0f, hov ? D2D1::ColorF(1, 1, 1, 0.95f) : D2D1::ColorF(0, 0, 0, 0.35f), hov ? 1.8f : 0.8f);

            if (tile.w > 46.0f && tile.h > 22.0f) {
                D2D1_COLOR_F txtC = D2D1::ColorF(1, 1, 1, 0.96f);
                r_.draw_text(it.name, { tile.x + 5, tile.y + 3, tile.w - 10, 18 }, txtC, r_.fmt_ui_bold());
                if (tile.h > 40.0f) {
                    double pct = totalSz > 0 ? (100.0 * (double)it.size / (double)totalSz) : 0.0;
                    wchar_t sub[64];
                    swprintf_s(sub, L"%s  (%.1f%%)", format_bytes(it.size).c_str(), pct);
                    r_.draw_text(sub, { tile.x + 5, tile.y + 21, tile.w - 10, 16 }, D2D1::ColorF(1, 1, 1, 0.82f), r_.fmt_small());
                }
            }

            std::wstring target = it.fullPath;
            bool isD = it.isDir;
            clickTargets_.push_back({ tile, [this, target, isD]() {
                if (isD) {
                    navigate_tab(activePane_, active_pane().activeTab, target, true);
                    treemapPath_ = target;
                    treemapItems_.clear();
                } else {
                    close_overlay();
                    shell_reveal_in_explorer(target);
                }
            } });
        }
    }
    r_.pop_clip();

    // Bottom hover readout bar
    RectF foot{ box.x + 16, box.bottom() - 34, box.w - 32, 24 };
    if (treemapHoverIdx_ >= 0 && treemapHoverIdx_ < (int)treemapItems_.size()) {
        const auto& hi = treemapItems_[treemapHoverIdx_];
        double pct = totalSz > 0 ? (100.0 * (double)hi.size / (double)totalSz) : 0.0;
        wchar_t buf[512];
        swprintf_s(buf, L"%s  •  %s (%.1f%%)  —  %s",
                   hi.name.c_str(), format_bytes(hi.size).c_str(), pct,
                   hi.isDir ? L"Click to drill down" : L"Click to reveal");
        r_.draw_text(buf, foot, th.textPrimary, r_.fmt_small());
    } else {
        r_.draw_text(L"Hover any block for details • Click a folder block to drill down • Press Esc to close",
                     foot, th.textMuted, r_.fmt_small());
    }
}

// =========================================================================
// 3-Stage Duplicate File Finder Modal (Ctrl+Shift+U)
// =========================================================================
void App::render_duplicates_modal() {
    const auto& th = r_.theme();
    float w = std::min(920.0f, r_.width_dip() - 56.0f);
    float h = std::min(640.0f, r_.height_dip() - 72.0f);
    RectF box{ (r_.width_dip() - w) * 0.5f, (r_.height_dip() - h) * 0.5f, w, h };

    r_.fill_rounded_rect(box, 10.0f, th.bgOverlay);
    r_.stroke_rounded_rect(box, 10.0f, th.borderFocus, 1.5f);
    clickTargets_.push_back({ box, []() {} });

    r_.draw_text(L"Duplicate File Finder (SHA-256 Verified)", { box.x + 16, box.y + 12, 380, 26 }, th.textPrimary, r_.fmt_ui_bold());

    wchar_t summary[256];
    if (dupScanning_) {
        swprintf_s(summary, L"Scanning %s ...", dupResult_.rootPath.c_str());
    } else {
        swprintf_s(summary, L"%zu duplicate groups  •  %s reclaimable  •  %llu files scanned in %.0f ms",
                   dupResult_.groups.size(), format_bytes(dupResult_.totalWastedBytes).c_str(),
                   (unsigned long long)dupResult_.totalFilesScanned, dupResult_.elapsedMs);
    }
    r_.draw_text(summary, { box.x + 16, box.y + 38, box.w - 32, 20 }, dupScanning_ ? th.accent : th.textSecondary, r_.fmt_small());

    RectF closeB{ box.right() - 40, box.y + 11, 26, 26 };
    r_.fill_rounded_rect(closeB, 5.0f, closeB.contains(mouseX_, mouseY_) ? th.bgHover : th.bgCard);
    r_.draw_text(L"×", closeB, th.textPrimary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ closeB, [this]() { dupGen_->fetch_add(1); dupScanning_ = false; close_overlay(); } });

    // Action toolbar
    float ax = box.x + 16, ay = box.y + 66;
    auto actBtn = [&](float bw, const std::wstring& lbl, D2D1_COLOR_F bg, std::function<void()> cb) {
        RectF br{ ax, ay, bw, 26 };
        r_.fill_rounded_rect(br, 5.0f, br.contains(mouseX_, mouseY_) ? th.accent : bg);
        r_.draw_text(lbl, br, th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ br, std::move(cb) });
        ax += bw + 8.0f;
    };
    actBtn(142, L"Select All Extras", th.accentSoft, [this]() {
        dupChecked_.clear();
        for (const auto& g : dupResult_.groups) {
            for (size_t i = 1; i < g.paths.size(); ++i) dupChecked_.insert(g.paths[i]);
        }
    });
    actBtn(96, L"Clear Checks", th.bgCard, [this]() { dupChecked_.clear(); });
    actBtn(160, L"Add Checked to Shelf", th.bgCard, [this]() {
        if (dupChecked_.empty()) { show_toast(L"Check duplicate files first"); return; }
        for (const auto& p : dupChecked_) {
            if (std::find(shelfPaths_.begin(), shelfPaths_.end(), p) == shelfPaths_.end()) shelfPaths_.push_back(p);
        }
        showShelf_ = true;
        show_toast(L"Added " + std::to_wstring(dupChecked_.size()) + L" duplicate(s) to File Shelf");
        close_overlay();
    });
    actBtn(168, L"Recycle Checked (" + std::to_wstring(dupChecked_.size()) + L")", dupChecked_.empty() ? th.bgCard : th.danger, [this]() {
        if (dupChecked_.empty()) { show_toast(L"No duplicate files checked"); return; }
        std::vector<std::wstring> toTrash(dupChecked_.begin(), dupChecked_.end());
        transfers_->enqueue_trash(toTrash);
        dupChecked_.clear();
        show_toast(L"Moved " + std::to_wstring(toTrash.size()) + L" duplicate file(s) to Recycle Bin");
        close_overlay();
        refresh_all_visible_panes();
    });

    // Scrollable duplicate groups list
    RectF listR{ box.x + 16, ay + 34, box.w - 32, box.bottom() - (ay + 34) - 16 };
    r_.fill_rounded_rect(listR, 6.0f, th.bgInput);
    r_.stroke_rounded_rect(listR, 6.0f, th.border);
    r_.push_clip(listR.inset(4.0f));

    if (dupScanning_) {
        r_.draw_text(L"Scanning sizes, partial hashes, and full CNG SHA-256 digests...", listR, th.textMuted, r_.fmt_ui(), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (dupResult_.groups.empty()) {
        r_.draw_text(L"No duplicate files found in this folder!", listR, th.success, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        float y = listR.y + 8.0f - dupScrollY_;
        for (size_t gi = 0; gi < dupResult_.groups.size(); ++gi) {
            const auto& g = dupResult_.groups[gi];
            if (y + 24.0f >= listR.y && y <= listR.bottom()) {
                RectF gh{ listR.x + 8, y, listR.w - 16, 22 };
                r_.fill_rounded_rect(gh, 4.0f, th.bgCard);
                std::wstring hdr = L"Group #" + std::to_wstring(gi + 1) + L"  •  " + std::to_wstring(g.paths.size()) +
                                   L" copies × " + format_bytes(g.fileSize) + L"  (Wasted: " + format_bytes(g.wastedBytes()) +
                                   L")  •  SHA-256: " + g.sha256.substr(0, 14) + L"…";
                r_.draw_text(hdr, gh.inset(8, 0), th.warning, r_.fmt_small());
            }
            y += 26.0f;
            for (size_t pi = 0; pi < g.paths.size(); ++pi) {
                const auto& p = g.paths[pi];
                if (y + 22.0f >= listR.y && y <= listR.bottom()) {
                    RectF rr{ listR.x + 12, y, listR.w - 24, 22 };
                    bool chk = dupChecked_.count(p) > 0;
                    if (rr.contains(mouseX_, mouseY_)) r_.fill_rounded_rect(rr, 4.0f, th.bgHover);
                    r_.draw_text(chk ? L"[✓]" : L"[ ]", { rr.x + 4, rr.y, 26, rr.h }, chk ? th.danger : th.textMuted, r_.fmt_small());
                    r_.draw_text(pi == 0 ? L"KEEP" : L"DUP", { rr.x + 30, rr.y, 38, rr.h }, pi == 0 ? th.success : th.textMuted, r_.fmt_small());
                    r_.draw_text(p, { rr.x + 72, rr.y, rr.w - 78, rr.h }, chk ? th.danger : th.textPrimary, r_.fmt_small());
                    std::wstring pathCopy = p;
                    clickTargets_.push_back({ rr, [this, pathCopy]() {
                        if (dupChecked_.count(pathCopy)) dupChecked_.erase(pathCopy);
                        else dupChecked_.insert(pathCopy);
                    } });
                }
                y += 23.0f;
            }
            y += 6.0f;
        }
    }
    r_.pop_clip();
}

// =========================================================================
// Side-by-Side Text Diff Modal (Ctrl+Shift+C with 2 files / Command Palette)
// =========================================================================
void App::render_diff_modal() {
    const auto& th = r_.theme();
    float w = std::min(1120.0f, r_.width_dip() - 48.0f);
    float h = std::min(700.0f, r_.height_dip() - 64.0f);
    RectF box{ (r_.width_dip() - w) * 0.5f, (r_.height_dip() - h) * 0.5f, w, h };

    r_.fill_rounded_rect(box, 10.0f, th.bgOverlay);
    r_.stroke_rounded_rect(box, 10.0f, th.borderFocus, 1.5f);
    clickTargets_.push_back({ box, []() {} });

    wchar_t hdr[256];
    swprintf_s(hdr, L"File Diff  —  +%d added  /  -%d removed  /  ~%d modified  (%zu lines)",
               diffResult_.addedCount, diffResult_.removedCount, diffResult_.modifiedCount, diffResult_.rows.size());
    r_.draw_text(hdr, { box.x + 16, box.y + 12, box.w - 60, 26 }, th.textPrimary, r_.fmt_ui_bold());

    RectF closeB{ box.right() - 40, box.y + 11, 26, 26 };
    r_.fill_rounded_rect(closeB, 5.0f, closeB.contains(mouseX_, mouseY_) ? th.bgHover : th.bgCard);
    r_.draw_text(L"×", closeB, th.textPrimary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ closeB, [this]() { close_overlay(); } });

    float halfW = (box.w - 36.0f) * 0.5f;
    r_.fill_rounded_rect({ box.x + 16, box.y + 44, halfW, 24 }, 4.0f, th.bgCard);
    r_.fill_rounded_rect({ box.x + 20 + halfW, box.y + 44, halfW, 24 }, 4.0f, th.bgCard);
    r_.draw_text(L"LEFT:  " + diffResult_.leftName,  { box.x + 24, box.y + 44, halfW - 14, 24 }, th.textPrimary, r_.fmt_small());
    r_.draw_text(L"RIGHT: " + diffResult_.rightName, { box.x + 28 + halfW, box.y + 44, halfW - 14, 24 }, th.textPrimary, r_.fmt_small());

    RectF viewR{ box.x + 16, box.y + 72, box.w - 32, box.h - 88 };
    r_.fill_rounded_rect(viewR, 6.0f, th.bgInput);
    r_.stroke_rounded_rect(viewR, 6.0f, th.border);
    r_.push_clip(viewR.inset(2.0f));

    if (!diffResult_.error.empty()) {
        r_.draw_text(diffResult_.error, viewR, th.danger, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        float lh = 20.0f;
        int firstV = std::max(0, (int)(diffScrollY_ / lh));
        int lastV  = std::min((int)diffResult_.rows.size() - 1, (int)((diffScrollY_ + viewR.h) / lh) + 1);
        float midX = viewR.x + viewR.w * 0.5f;

        for (int i = firstV; i <= lastV; ++i) {
            const auto& row = diffResult_.rows[i];
            float y = viewR.y + i * lh - diffScrollY_;
            RectF lr{ viewR.x + 2, y, viewR.w * 0.5f - 3, lh };
            RectF rr{ midX + 1, y, viewR.w * 0.5f - 3, lh };

            if (row.kind == DiffRowKind::Removed)  r_.fill_rect(lr, D2D1::ColorF(0.92f, 0.25f, 0.28f, 0.22f));
            if (row.kind == DiffRowKind::Added)    r_.fill_rect(rr, D2D1::ColorF(0.20f, 0.78f, 0.42f, 0.22f));
            if (row.kind == DiffRowKind::Modified) {
                r_.fill_rect(lr, D2D1::ColorF(0.94f, 0.68f, 0.16f, 0.20f));
                r_.fill_rect(rr, D2D1::ColorF(0.94f, 0.68f, 0.16f, 0.20f));
            }

            if (row.leftLineNo > 0) {
                wchar_t lb[16]; swprintf_s(lb, L"%4d", row.leftLineNo);
                r_.draw_text(lb, { lr.x + 2, y, 32, lh }, th.textMuted, r_.fmt_mono(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                r_.draw_text(row.leftText, { lr.x + 40, y, lr.w - 44, lh }, th.textPrimary, has_rtl_chars(row.leftText) ? r_.fmt_ui() : r_.fmt_mono());
            }
            if (row.rightLineNo > 0) {
                wchar_t rb[16]; swprintf_s(rb, L"%4d", row.rightLineNo);
                r_.draw_text(rb, { rr.x + 2, y, 32, lh }, th.textMuted, r_.fmt_mono(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                r_.draw_text(row.rightText, { rr.x + 40, y, rr.w - 44, lh }, th.textPrimary, has_rtl_chars(row.rightText) ? r_.fmt_ui() : r_.fmt_mono());
            }
        }
        r_.draw_line(midX, viewR.y, midX, viewR.bottom(), th.border);
    }
    r_.pop_clip();
}

// =========================================================================
// In-App Settings & Shortcuts Modal (Ctrl+,)
// =========================================================================
void App::render_settings_modal() {
    const auto& th = r_.theme();
    float w = std::min(760.0f, r_.width_dip() - 56.0f);
    float h = std::min(580.0f, r_.height_dip() - 72.0f);
    RectF box{ (r_.width_dip() - w) * 0.5f, (r_.height_dip() - h) * 0.5f, w, h };

    r_.fill_rounded_rect(box, 10.0f, th.bgOverlay);
    r_.stroke_rounded_rect(box, 10.0f, th.borderFocus, 1.5f);
    clickTargets_.push_back({ box, []() {} });

    r_.draw_text(L"HosEW Pilot Settings", { box.x + 18, box.y + 12, 300, 26 }, th.textPrimary, r_.fmt_title());
    RectF closeB{ box.right() - 40, box.y + 11, 26, 26 };
    r_.fill_rounded_rect(closeB, 5.0f, closeB.contains(mouseX_, mouseY_) ? th.bgHover : th.bgCard);
    r_.draw_text(L"×", closeB, th.textPrimary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
    clickTargets_.push_back({ closeB, [this]() { close_overlay(); } });

    // Settings tabs
    const wchar_t* tabNames[3] = { L"Appearance", L"Behavior & Columns", L"Keyboard Shortcuts" };
    float tx = box.x + 18;
    for (int i = 0; i < 3; ++i) {
        float tw = 155.0f;
        RectF tr{ tx, box.y + 46, tw, 28 };
        bool active = (settingsTab_ == i);
        r_.fill_rounded_rect(tr, 6.0f, active ? th.accentSoft : (tr.contains(mouseX_, mouseY_) ? th.bgHover : th.bgCard));
        if (active) r_.stroke_rounded_rect(tr, 6.0f, th.accent, 1.2f);
        r_.draw_text(tabNames[i], tr, active ? th.accent : th.textSecondary, active ? r_.fmt_ui_bold() : r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ tr, [this, i]() { settingsTab_ = i; settingsScrollY_ = 0.0f; } });
        tx += tw + 8.0f;
    }

    RectF body{ box.x + 18, box.y + 84, box.w - 36, box.h - 102 };
    r_.fill_rounded_rect(body, 6.0f, th.bgInput);
    r_.stroke_rounded_rect(body, 6.0f, th.border);
    r_.push_clip(body.inset(8.0f));

    float y = body.y + 12.0f - settingsScrollY_;
    auto drawToggle = [&](const wchar_t* title, const wchar_t* desc, bool val, std::function<void()> onToggle) {
        if (y + 44 >= body.y && y <= body.bottom()) {
            RectF rr{ body.x + 12, y, body.w - 24, 40 };
            if (rr.contains(mouseX_, mouseY_)) r_.fill_rounded_rect(rr, 5.0f, th.bgHover);
            r_.draw_text(title, { rr.x + 8, rr.y + 2, rr.w - 90, 20 }, th.textPrimary, r_.fmt_ui_bold());
            r_.draw_text(desc,  { rr.x + 8, rr.y + 21, rr.w - 90, 16 }, th.textMuted, r_.fmt_small());
            RectF pill{ rr.right() - 56, rr.y + 9, 46, 22 };
            r_.fill_rounded_rect(pill, 11.0f, val ? th.accent : th.border);
            float knobX = val ? (pill.right() - 19.0f) : (pill.x + 3.0f);
            r_.fill_rounded_rect({ knobX, pill.y + 3.0f, 16.0f, 16.0f }, 8.0f, D2D1::ColorF(1, 1, 1));
            clickTargets_.push_back({ rr, std::move(onToggle) });
        }
        y += 44.0f;
    };

    if (settingsTab_ == 0) {
        // Theme cards
        r_.draw_text(L"Color Theme", { body.x + 16, y, 200, 22 }, th.textSecondary, r_.fmt_ui_bold());
        y += 28.0f;
        const std::pair<ThemeKind, const wchar_t*> themes[3] = {
            { ThemeKind::ObsidianDark, L"Obsidian Dark" },
            { ThemeKind::MidnightBlue, L"Midnight Blue" },
            { ThemeKind::CleanLight,   L"Clean Light" }
        };
        float cardW = (body.w - 48.0f) / 3.0f;
        for (int i = 0; i < 3; ++i) {
            RectF cr{ body.x + 16 + i * (cardW + 8), y, cardW, 46 };
            bool sel = (cfg_.theme == themes[i].first);
            r_.fill_rounded_rect(cr, 6.0f, sel ? th.accentSoft : th.bgCard);
            r_.stroke_rounded_rect(cr, 6.0f, sel ? th.accent : th.border, sel ? 1.6f : 1.0f);
            r_.draw_text(themes[i].second, cr, sel ? th.accent : th.textPrimary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
            ThemeKind tk = themes[i].first;
            clickTargets_.push_back({ cr, [this, tk]() { cfg_.theme = tk; r_.apply_config(cfg_); save_config(cfg_); } });
        }
        y += 58.0f;

        // Font size stepper
        r_.draw_text(L"UI Font Size: " + std::to_wstring((int)cfg_.fontSize) + L" pt", { body.x + 16, y + 4, 220, 24 }, th.textPrimary, r_.fmt_ui_bold());
        RectF mBtn{ body.right() - 108, y, 40, 28 };
        RectF pBtn{ body.right() - 60, y, 40, 28 };
        r_.fill_rounded_rect(mBtn, 5.0f, th.bgCard); r_.draw_text(L"A-", mBtn, th.textPrimary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
        r_.fill_rounded_rect(pBtn, 5.0f, th.bgCard); r_.draw_text(L"A+", pBtn, th.textPrimary, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({ mBtn, [this]() { cfg_.fontSize = std::max(10.0f, cfg_.fontSize - 1.0f); r_.apply_config(cfg_); save_config(cfg_); } });
        clickTargets_.push_back({ pBtn, [this]() { cfg_.fontSize = std::min(22.0f, cfg_.fontSize + 1.0f); r_.apply_config(cfg_); save_config(cfg_); } });
        y += 40.0f;

        // Drive & Folder Icon Style Picker (5 styles with live instant preview!)
        r_.draw_text(L"Drive & Folder Icon Style", { body.x + 16, y, 320, 22 }, th.textSecondary, r_.fmt_ui_bold());
        y += 26.0f;
        const std::pair<IconStyle, const wchar_t*> iconStyles[5] = {
            { IconStyle::WindowsOriginal, L"Windows Original" },
            { IconStyle::Modern3D,        L"Modern 3D" },
            { IconStyle::MinimalistFlat,  L"Minimalist Flat" },
            { IconStyle::NeonGlass,       L"Neon Glass" },
            { IconStyle::RetroClassic,    L"Retro Classic" }
        };
        float icW = (body.w - 64.0f) / 5.0f;
        for (int i = 0; i < 5; ++i) {
            RectF cr{ body.x + 16 + i * (icW + 8), y, icW, 64 };
            bool sel = (cfg_.iconStyle == iconStyles[i].first);
            r_.fill_rounded_rect(cr, 6.0f, sel ? th.accentSoft : th.bgCard);
            r_.stroke_rounded_rect(cr, 6.0f, sel ? th.accent : th.border, sel ? 1.5f : 1.0f);
            RectF prevR{ cr.x + (cr.w - 28.0f) * 0.5f, cr.y + 8.0f, 28.0f, 28.0f };
            if (iconStyles[i].first == IconStyle::WindowsOriginal) {
                if (auto* dbmp = get_or_request_drive_icon(L"C:\\", false)) r_.draw_bitmap(dbmp, prevR, 1.0f, true);
                else r_.draw_styled_drive_icon(prevR, IconStyle::Modern3D, true, true, 0.72f);
            } else {
                r_.draw_styled_drive_icon(prevR, iconStyles[i].first, true, true, 0.72f);
            }
            r_.draw_text(iconStyles[i].second, { cr.x + 3, cr.y + 40, cr.w - 6, 18 }, sel ? th.accent : th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            IconStyle st = iconStyles[i].first;
            clickTargets_.push_back({ cr, [this, st]() { cfg_.iconStyle = st; save_config(cfg_); } });
        }
        y += 74.0f;

        // Card Corner Shape & Storage Bar Color Pickers
        r_.draw_text(L"Card & Corner Shape", { body.x + 16, y, 240, 20 }, th.textSecondary, r_.fmt_ui_bold());
        r_.draw_text(L"Storage Bar Color", { body.x + body.w * 0.45f, y, 240, 20 }, th.textSecondary, r_.fmt_ui_bold());
        y += 24.0f;
        const std::pair<CardShape, const wchar_t*> shapes[3] = {
            { CardShape::Rounded, L"Rounded" }, { CardShape::Pill, L"Pill" }, { CardShape::Sharp, L"Sharp" }
        };
        float sx = body.x + 16.0f;
        for (int i = 0; i < 3; ++i) {
            RectF sr{ sx, y, 86.0f, 28.0f };
            bool sel = (cfg_.cardShape == shapes[i].first);
            float rad = r_.card_radius(shapes[i].first, 6.0f);
            r_.fill_rounded_rect(sr, rad, sel ? th.accentSoft : th.bgCard);
            r_.stroke_rounded_rect(sr, rad, sel ? th.accent : th.border, sel ? 1.4f : 1.0f);
            r_.draw_text(shapes[i].second, sr, sel ? th.accent : th.textPrimary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            CardShape cs = shapes[i].first;
            clickTargets_.push_back({ sr, [this, cs]() { cfg_.cardShape = cs; save_config(cfg_); } });
            sx += 94.0f;
        }
        const std::pair<StorageBarStyle, const wchar_t*> barCols[4] = {
            { StorageBarStyle::FilePilotCyan, L"Cyan" },
            { StorageBarStyle::DynamicHealth, L"Health" },
            { StorageBarStyle::Emerald,       L"Emerald" },
            { StorageBarStyle::Violet,        L"Violet" }
        };
        float bx = body.x + body.w * 0.45f;
        for (int i = 0; i < 4; ++i) {
            RectF br{ bx, y, 84.0f, 28.0f };
            bool sel = (cfg_.storageBarStyle == barCols[i].first);
            r_.fill_rounded_rect(br, 6.0f, sel ? th.accentSoft : th.bgCard);
            r_.stroke_rounded_rect(br, 6.0f, sel ? th.accent : th.border, sel ? 1.4f : 1.0f);
            r_.fill_rounded_rect({ br.x + 8, br.y + 10, 12, 8 }, 3.0f, r_.storage_bar_color(barCols[i].first, 0.60f));
            r_.draw_text(barCols[i].second, { br.x + 24, br.y, br.w - 28, br.h }, sel ? th.accent : th.textPrimary, r_.fmt_small());
            StorageBarStyle bs = barCols[i].first;
            clickTargets_.push_back({ br, [this, bs]() { cfg_.storageBarStyle = bs; save_config(cfg_); } });
            bx += 90.0f;
        }
        y += 40.0f;

        drawToggle(L"Inline Visual Size Bars", L"FilePilot-style proportional storage bar behind each item's size", cfg_.showSizeBars, [this]() {
            cfg_.showSizeBars = !cfg_.showSizeBars; save_config(cfg_);
        });
        drawToggle(L"120 Hz Smooth Scrolling", L"Exponential interpolated scroll animation (0% idle CPU)", cfg_.smoothScroll, [this]() {
            cfg_.smoothScroll = !cfg_.smoothScroll; save_config(cfg_);
        });
        drawToggle(L"Alternating Row Stripes", L"Subtle zebra striping in Details view", cfg_.alternatingRows, [this]() {
            cfg_.alternatingRows = !cfg_.alternatingRows; save_config(cfg_);
        });
        drawToggle(L"Git Status Badges & Branch", L"Show M / A / ? badges and current branch inside Git repos", cfg_.showGitStatus, [this]() {
            cfg_.showGitStatus = !cfg_.showGitStatus; save_config(cfg_); refresh_all_visible_panes();
        });
    } else if (settingsTab_ == 1) {
        drawToggle(L"Show File Extensions", L"Display .mp4, .png, .docx extensions in filenames", cfg_.showExtensions, [this]() {
            cfg_.showExtensions = !cfg_.showExtensions; save_config(cfg_);
        });
        drawToggle(L"Highlight Recently Modified Files (24h)", L"Subtle accent highlight on files modified in the last 24 hours", cfg_.highlightRecents, [this]() {
            cfg_.highlightRecents = !cfg_.highlightRecents; save_config(cfg_);
        });
        drawToggle(L"Show Hidden Files", L"Display files & folders with the Hidden attribute (Ctrl+H)", cfg_.showHidden, [this]() {
            cfg_.showHidden = !cfg_.showHidden; save_config(cfg_); refresh_all_visible_panes();
        });
        drawToggle(L"Show Protected System Files", L"Display OS System files (desktop.ini, pagefile, etc.)", cfg_.showSystem, [this]() {
            cfg_.showSystem = !cfg_.showSystem; save_config(cfg_); refresh_all_visible_panes();
        });
        drawToggle(L"Auto-Calculate Folder Sizes on SSD/NVMe", L"Uses in-memory cache so revisiting folders is 0.0 ms", cfg_.calcFolderSizesSsd, [this]() {
            cfg_.calcFolderSizesSsd = !cfg_.calcFolderSizesSsd; save_config(cfg_);
        });
        drawToggle(L"Auto-Calculate Folder Sizes on HDD", L"Disabled by default to avoid spinning disk seeks", cfg_.calcFolderSizesHdd, [this]() {
            cfg_.calcFolderSizesHdd = !cfg_.calcFolderSizesHdd; save_config(cfg_);
        });
        drawToggle(L"Vim Keyboard Navigation", L"j/k/h/l, gg/G, yy/dd/p, i (rename), b (shelf)", cfg_.vimNavigation, [this]() {
            cfg_.vimNavigation = !cfg_.vimNavigation; save_config(cfg_);
        });

        y += 8.0f;
        r_.draw_text(L"Visible Columns (drag column borders in Details view to resize)", { body.x + 16, y, body.w - 32, 22 }, th.accent, r_.fmt_ui_bold());
        y += 28.0f;

        auto colChip = [&](float cx, float cy, float cw, const wchar_t* lbl, bool& flag) {
            RectF cr{ cx, cy, cw, 28 };
            r_.fill_rounded_rect(cr, 5.0f, flag ? th.accentSoft : th.bgCard);
            r_.stroke_rounded_rect(cr, 5.0f, flag ? th.accent : th.border);
            r_.draw_text(flag ? (std::wstring(L"✓ ") + lbl) : lbl, cr, flag ? th.accent : th.textSecondary, r_.fmt_small(), DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({ cr, [this, &flag]() { flag = !flag; save_config(cfg_); } });
        };
        colChip(body.x + 16,  y, 108, L"Type",          cfg_.showColType);
        colChip(body.x + 132, y, 126, L"Date Modified", cfg_.showColModified);
        colChip(body.x + 266, y, 100, L"Size",          cfg_.showColSize);
        colChip(body.x + 374, y, 124, L"Date Created",  cfg_.showColCreated);
        colChip(body.x + 506, y, 96,  L"Extension",     cfg_.showColExt);
        colChip(body.x + 610, y, 98,  L"Attributes",    cfg_.showColAttrs);
        y += 44.0f;

        // Elevation status & Relaunch as Admin
        RectF admBtn{ body.x + 16, y, 260, 32 };
        r_.fill_rounded_rect(admBtn, 6.0f, isElevated_ ? th.success : th.bgCard);
        r_.stroke_rounded_rect(admBtn, 6.0f, isElevated_ ? th.success : th.warning);
        r_.draw_text(isElevated_ ? L"Running as Administrator ✓" : L"Relaunch as Administrator (UAC)",
                     admBtn, isElevated_ ? D2D1::ColorF(0, 0, 0) : th.warning, r_.fmt_ui_bold(), DWRITE_TEXT_ALIGNMENT_CENTER);
        if (!isElevated_) {
            clickTargets_.push_back({ admBtn, [this]() {
                if (relaunch_as_admin(active_pane().tab().path)) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            } });
        }
    } else {
        const std::pair<const wchar_t*, const wchar_t*> keys[] = {
            { L"Ctrl+L / Alt+D", L"Zoom-In Interactive Path Bar Navigator (Tab expands, Ctrl+Enter splits)" },
            { L"Ctrl+E",       L"Toggle Subfolders (flatten nested subfolder files into pane)" },
            { L"Ctrl+B",       L"Toggle Quick Access Sidebar" },
            { L"Ctrl+Wheel",   L"Smooth Continuous Zoom across Details <-> List <-> Grid S/M/L/XL" },
            { L"Ctrl+Shift+P", L"Command Palette (all actions)" },
            { L"Ctrl+P / F4",  L"Quick GoTo (drives, bookmarks, recents, folders)" },
            { L"Ctrl+,",       L"Open Settings & Column Configuration" },
            { L"/ or Ctrl+F",  L"Instant Arabic-Normalized Filter" },
            { L"Ctrl+Shift+F", L"Recursive Subfolder Search" },
            { L"Ctrl+1 / 2 / 3 / 4", L"Details / Grid / Miller Columns / Inline Tree" },
            { L"Ctrl+Shift+S / Ctrl+S", L"Vertical Split / Horizontal Split" },
            { L"Ctrl+Alt+3 / 4", L"3-Column Split / 2×2 Quad Grid Layout" },
            { L"Tab / Ctrl+Tab", L"Switch Active Pane / Switch Tab" },
            { L"Middle-Click Tab", L"Close Tab (drag tabs horizontally to reorder)" },
            { L"Space",        L"Toggle Quick Look Inspector (Images, Arabic Text, ZIP, Audio, SHA-256)" },
            { L"B / Alt+S",    L"Add Selection to File Shelf / Toggle File Shelf" },
            { L"Ctrl+M / F2",  L"Batch Rename / Inline Rename" },
            { L"Ctrl+Z / Ctrl+Y", L"Undo / Redo (Rename, Batch Rename, New Folder, Move)" },
            { L"Ctrl+Shift+Z", L"Compress Selected Files to ZIP" },
            { L"Ctrl+Shift+D", L"Disk Space Treemap Visualizer" },
            { L"Ctrl+Shift+U", L"Duplicate File Finder (SHA-256)" },
            { L"Ctrl+Shift+E", L"Side-by-Side Text Diff Compare (select 2 files)" },
            { L"Ctrl+~ / Alt+T", L"Open Windows Terminal / PowerShell Here" },
            { L"Ctrl+J / Ctrl+H / Ctrl+D", L"Transfer Queue / Hidden Files / Bookmark Folder" },
            { L"j k h l / gg G / yy dd p", L"Vim Navigation, Copy, Cut & Paste" },
        };
        for (const auto& [k, desc] : keys) {
            if (y + 24 >= body.y && y <= body.bottom()) {
                r_.draw_text(k,    { body.x + 14, y, 210, 22 }, th.accent, r_.fmt_mono());
                r_.draw_text(desc, { body.x + 230, y, body.w - 246, 22 }, th.textPrimary, r_.fmt_small());
            }
            y += 24.0f;
        }
    }
    r_.pop_clip();
}

} // namespace hp
