#include "text_input.h"
#include "../fs/shell_interop.h"

namespace hp {

void TextInput::set_text(const std::wstring& s, bool selectAll) {
    text = s;
    caret = (uint32_t)text.size();
    anchor = selectAll ? 0 : caret;
    scrollX = 0.0f;
}

void TextInput::clear() {
    text.clear();
    caret = anchor = 0;
    scrollX = 0.0f;
}

void TextInput::delete_selection() {
    if (!has_selection()) return;
    auto [lo, hi] = sel_range();
    text.erase(lo, hi - lo);
    caret = anchor = lo;
}

uint32_t TextInput::prev_word(uint32_t pos) const {
    if (pos == 0) return 0;
    --pos;
    while (pos > 0 && iswspace(text[pos])) --pos;
    while (pos > 0 && !iswspace(text[pos - 1]) && text[pos - 1] != L'\\' && text[pos - 1] != L'/' && text[pos - 1] != L'.') --pos;
    return pos;
}

uint32_t TextInput::next_word(uint32_t pos) const {
    uint32_t n = (uint32_t)text.size();
    while (pos < n && !iswspace(text[pos]) && text[pos] != L'\\' && text[pos] != L'/' && text[pos] != L'.') ++pos;
    while (pos < n && (iswspace(text[pos]) || text[pos] == L'\\' || text[pos] == L'/' || text[pos] == L'.')) ++pos;
    return pos;
}

bool TextInput::on_char(wchar_t ch) {
    if (ch < 0x20 || ch == 0x7F) return false; // ignore control chars (handled in on_keydown)
    delete_selection();
    text.insert(text.begin() + caret, ch);
    caret++;
    anchor = caret;
    return true;
}

bool TextInput::on_keydown(HWND hwnd, WPARAM vk, bool ctrl, bool shift, bool& outChanged, bool& outSubmitted, bool& outCancelled) {
    outChanged = outSubmitted = outCancelled = false;
    if (vk == VK_RETURN) { outSubmitted = true; return true; }
    if (vk == VK_ESCAPE) { outCancelled = true; return true; }

    if (ctrl && vk == 'A') { select_all(); return true; }
    if (ctrl && (vk == 'C' || vk == 'X')) {
        if (has_selection()) {
            auto [lo, hi] = sel_range();
            clipboard_set_text(hwnd, text.substr(lo, hi - lo));
            if (vk == 'X') { delete_selection(); outChanged = true; }
        }
        return true;
    }
    if (ctrl && vk == 'V') {
        std::wstring clip = clipboard_get_text(hwnd);
        // Strip newlines for single-line inputs
        clip.erase(std::remove_if(clip.begin(), clip.end(), [](wchar_t c) { return c == L'\r' || c == L'\n'; }), clip.end());
        if (!clip.empty()) {
            delete_selection();
            text.insert(caret, clip);
            caret += (uint32_t)clip.size();
            anchor = caret;
            outChanged = true;
        }
        return true;
    }

    if (vk == VK_BACK) {
        if (has_selection()) {
            delete_selection();
            outChanged = true;
        } else if (caret > 0) {
            uint32_t target = ctrl ? prev_word(caret) : (caret - 1);
            text.erase(target, caret - target);
            caret = anchor = target;
            outChanged = true;
        }
        return true;
    }
    if (vk == VK_DELETE) {
        if (has_selection()) {
            delete_selection();
            outChanged = true;
        } else if (caret < text.size()) {
            uint32_t target = ctrl ? next_word(caret) : (caret + 1);
            text.erase(caret, target - caret);
            outChanged = true;
        }
        return true;
    }
    if (vk == VK_LEFT) {
        if (!shift && has_selection()) { caret = anchor = sel_range().first; }
        else {
            caret = ctrl ? prev_word(caret) : (caret > 0 ? caret - 1 : 0);
            if (!shift) anchor = caret;
        }
        return true;
    }
    if (vk == VK_RIGHT) {
        if (!shift && has_selection()) { caret = anchor = sel_range().second; }
        else {
            caret = ctrl ? next_word(caret) : std::min<uint32_t>((uint32_t)text.size(), caret + 1);
            if (!shift) anchor = caret;
        }
        return true;
    }
    if (vk == VK_HOME) { caret = 0; if (!shift) anchor = caret; return true; }
    if (vk == VK_END)  { caret = (uint32_t)text.size(); if (!shift) anchor = caret; return true; }
    return false;
}

uint32_t TextInput::hit_test_x(D2DRenderer& r, const RectF& bounds, float mx, IDWriteTextFormat* fmt) {
    if (text.empty() || !r.dwrite()) return 0;
    if (!fmt) fmt = r.fmt_ui();
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(r.dwrite()->CreateTextLayout(text.data(), (UINT32)text.size(), fmt, 10000.0f, bounds.h, &layout)) || !layout) return 0;
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    layout->SetReadingDirection(DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);

    float lx = (mx - (bounds.x + 8.0f)) + scrollX;
    BOOL isTrailing = FALSE, isInside = FALSE;
    DWRITE_HIT_TEST_METRICS htm{};
    layout->HitTestPoint(lx, bounds.h * 0.5f, &isTrailing, &isInside, &htm);
    uint32_t pos = htm.textPosition + (isTrailing ? htm.length : 0);
    return std::min<uint32_t>(pos, (uint32_t)text.size());
}

bool TextInput::on_mouse_down(D2DRenderer& r, const RectF& bounds, float mx, float my, bool shift, IDWriteTextFormat* fmt) {
    if (!bounds.contains(mx, my)) return false;
    focused = true;
    caret = hit_test_x(r, bounds, mx, fmt);
    if (!shift) anchor = caret;
    return true;
}

bool TextInput::on_mouse_drag(D2DRenderer& r, const RectF& bounds, float mx, float, IDWriteTextFormat* fmt) {
    if (!focused) return false;
    caret = hit_test_x(r, bounds, mx, fmt);
    return true;
}

void TextInput::render(D2DRenderer& r, const RectF& bounds, IDWriteTextFormat* fmt, bool drawChrome) {
    if (!fmt) fmt = r.fmt_ui();
    const auto& th = r.theme();
    if (drawChrome) {
        r.fill_rounded_rect(bounds, 5.0f, th.bgInput);
        r.stroke_rounded_rect(bounds, 5.0f, focused ? th.borderFocus : th.border, focused ? 1.5f : 1.0f);
    }

    RectF inner = bounds.inset(drawChrome ? 8.0f : 4.0f, 2.0f);
    if (inner.w <= 4.0f) return;

    r.push_clip(inner);
    if (text.empty()) {
        if (!placeholder.empty()) {
            r.draw_text(placeholder, inner, th.textMuted, fmt, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        }
        if (focused && ((GetTickCount64() / 530) % 2 == 0)) {
            r.draw_line(inner.x + 1.0f, inner.y + 4.0f, inner.x + 1.0f, inner.bottom() - 4.0f, th.accent, 1.5f);
        }
        r.pop_clip();
        return;
    }

    ComPtr<IDWriteTextLayout> layout;
    if (SUCCEEDED(r.dwrite()->CreateTextLayout(text.data(), (UINT32)text.size(), fmt, 10000.0f, inner.h, &layout)) && layout) {
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        layout->SetReadingDirection(DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);

        // Compute visual caret X via DirectWrite (100% accurate for Arabic RTL & mixed BiDi!)
        float caretX = 0.0f, caretY = 0.0f;
        DWRITE_HIT_TEST_METRICS caretM{};
        if (caret > 0) {
            layout->HitTestTextPosition(caret - 1, TRUE, &caretX, &caretY, &caretM);
        } else {
            layout->HitTestTextPosition(0, FALSE, &caretX, &caretY, &caretM);
        }

        // Keep caret visible inside inner.w
        if (caretX - scrollX > inner.w - 6.0f) scrollX = caretX - inner.w + 16.0f;
        if (caretX - scrollX < 4.0f) scrollX = std::max(0.0f, caretX - 16.0f);

        // Draw selection ranges (handles split BiDi selections cleanly!)
        if (focused && has_selection()) {
            auto [lo, hi] = sel_range();
            UINT32 actual = 0;
            layout->HitTestTextRange(lo, hi - lo, inner.x - scrollX, inner.y, nullptr, 0, &actual);
            if (actual > 0) {
                std::vector<DWRITE_HIT_TEST_METRICS> hms(actual);
                if (SUCCEEDED(layout->HitTestTextRange(lo, hi - lo, inner.x - scrollX, inner.y, hms.data(), actual, &actual))) {
                    for (UINT32 i = 0; i < actual; ++i) {
                        RectF sr{ hms[i].left, inner.y + 2.0f, std::max(2.0f, hms[i].width), inner.h - 4.0f };
                        r.fill_rounded_rect(sr, 3.0f, D2D1::ColorF(th.accent.r, th.accent.g, th.accent.b, 0.42f));
                    }
                }
            }
        }

        r.dc()->DrawTextLayout(D2D1::Point2F(inner.x - scrollX, inner.y), layout.Get(), r.brush(th.textPrimary), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);

        if (focused && ((GetTickCount64() / 530) % 2 == 0)) {
            float drawCx = inner.x + caretX - scrollX;
            r.draw_line(drawCx, inner.y + 3.0f, drawCx, inner.bottom() - 3.0f, th.accent, 1.6f);
        }
    }
    r.pop_clip();
}

} // namespace hp
