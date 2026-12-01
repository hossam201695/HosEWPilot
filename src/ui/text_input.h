#pragma once
#include "../render/d2d_renderer.h"

namespace hp {

// Native DirectWrite-backed text editor with full Arabic/RTL shaping,
// BiDi cursor positioning (HitTestTextPosition), selection ranges, and mouse click hit-testing!
class TextInput {
public:
    std::wstring text;
    std::wstring placeholder;
    uint32_t caret = 0;
    uint32_t anchor = 0;
    float scrollX = 0.0f;
    bool focused = false;
    bool active = false;

    void set_text(const std::wstring& s, bool selectAll = false);
    void clear();
    bool has_selection() const { return caret != anchor; }
    std::pair<uint32_t, uint32_t> sel_range() const {
        return { std::min(caret, anchor), std::max(caret, anchor) };
    }
    void select_all() { anchor = 0; caret = (uint32_t)text.size(); }

    // Returns true if text changed
    bool on_char(wchar_t ch);
    // Returns true if handled (sets outChanged if text mutated, outSubmitted on Enter, outCancelled on Esc)
    bool on_keydown(HWND hwnd, WPARAM vk, bool ctrl, bool shift, bool& outChanged, bool& outSubmitted, bool& outCancelled);
    bool on_mouse_down(D2DRenderer& r, const RectF& bounds, float mx, float my, bool shift, IDWriteTextFormat* fmt = nullptr);
    bool on_mouse_drag(D2DRenderer& r, const RectF& bounds, float mx, float my, IDWriteTextFormat* fmt = nullptr);

    void render(D2DRenderer& r, const RectF& bounds, IDWriteTextFormat* fmt = nullptr, bool drawChrome = true);

private:
    void delete_selection();
    uint32_t hit_test_x(D2DRenderer& r, const RectF& bounds, float mx, IDWriteTextFormat* fmt);
    uint32_t prev_word(uint32_t pos) const;
    uint32_t next_word(uint32_t pos) const;
};

} // namespace hp
