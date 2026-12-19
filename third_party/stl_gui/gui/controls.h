#pragma once
#include "gui/geometry.h"
#include "gui/renderer_2d.h"
#include "gui/theme.h"
#include "gui/widgets.h"

#include <initializer_list>
#include <string>

// The GUI base's controls (see gui/README.md): Small, reusable low-level controls with ONE
// bounded Rect shared by draw and hit-test — replacing the editor's old bare-text-at-magic-offset
// controls whose hit rectangles were authored separately (and mismatched). Every control reads as a
// control: a 1px frame, hard 90° corners, the theme's colours, and hover / pressed / active states.
//
// Layout: the caller lays out a control's Rect (packing left-to-right in the inspector strip), DRAWS it
// with that Rect, and HIT-TESTS the same Rect — so the two can never drift. Controls whose interior has
// parts (segmented cells, stepper ±) expose a pure `*_hit(rect, ...)` that maps a point to a part.

namespace stl::gui {

// Center `text` (both axes) within `b`, ellipsizing to fit. Shared by the controls below.
inline void control_text(Renderer2D& r, Rect b, const char* text, float scale, const float* c, float alpha = 1.0f) {
    if (!text || !*text) return;
    const std::string s = fit_text(r, text, b.w - 8.f, scale);
    const float tw = r.text_width(s.c_str(), scale);
    const float th = 15.f * scale;   // 15px base font (matches ui_style type ramp)
    r.draw_text(b.x + (b.w - tw) * 0.5f, b.y + (b.h - th) * 0.5f, s.c_str(), c[0], c[1], c[2], alpha, scale);
}

// ---- icon button: a bounded square/rect with a centered glyph; hover + pressed states. -------------
// Hit-test is just hit(rect, ...): the drawn Rect IS the click target.
inline void icon_button(Renderer2D& r, Rect b, const char* glyph, bool hot = false, bool pressed = false,
                        const float* accent = nullptr) {
    const Theme& s = theme();
    const float* bg = (pressed || hot) ? s.card_hi : s.card;
    r.draw_rect(b.x, b.y, b.w, b.h, bg[0], bg[1], bg[2], (pressed || hot) ? 1.0f : 0.9f);
    const float* fr = pressed ? s.focus : (hot ? s.line : s.line_soft);
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, fr[0], fr[1], fr[2], 1.0f);
    const float* tc = accent ? accent : ((hot || pressed) ? s.text : s.body);
    control_text(r, b, glyph, s.fs_label, tc);
}

// ---- segmented control: N cells across `b`, one selected (accent). `hot` = hovered cell (-1 none). ---
inline void segmented(Renderer2D& r, Rect b, std::initializer_list<const char*> items, int selected, int hot = -1,
                      const float* accent = nullptr) {
    const Theme& s = theme();
    const int n = static_cast<int>(items.size());
    if (n <= 0) return;
    const float cw = b.w / static_cast<float>(n);
    r.draw_rect(b.x, b.y, b.w, b.h, s.recess[0], s.recess[1], s.recess[2], 1.0f);
    int i = 0;
    for (const char* t : items) {
        const Rect cell{ b.x + i * cw, b.y, cw, b.h };
        const bool sel = (i == selected);
        if (sel) r.draw_rect(cell.x, cell.y, cell.w, cell.h, s.card_hi[0], s.card_hi[1], s.card_hi[2], 1.0f);
        else if (i == hot) r.draw_rect(cell.x, cell.y, cell.w, cell.h, s.card[0], s.card[1], s.card[2], 1.0f);
        if (i > 0) r.draw_rect(cell.x, b.y, 1.f, b.h, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.0f);
        const float* tc = sel ? (accent ? accent : s.text) : (i == hot ? s.body : s.dim);
        control_text(r, cell, t, s.fs_label, tc);
        ++i;
    }
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, s.line[0], s.line[1], s.line[2], 1.0f);
}
// segmented_hit(rect, n, mx, my) → cell index (or -1) lives in gui/geometry.h (pure).

// ---- stepper: [ − | KICKER value | + ]. `hot` = hovered part (-1 dec, 0 body, +1 inc). --------------
// `value_c`: the value's colour (default the primary text; dim for a value that is inherited, not the thing's own). A
// value too long for the room left beside the kicker ends in "…" rather than running under it.
inline void stepper(Renderer2D& r, Rect b, const char* kicker, const char* value, int hot = 0,
                    const float* value_c = nullptr) {
    const Theme& s = theme();
    const float bw = b.h;   // square ± buttons at each end
    const Rect dec{ b.x, b.y, bw, b.h };
    const Rect inc{ b.x + b.w - bw, b.y, bw, b.h };
    const Rect body{ b.x + bw, b.y, b.w - 2.f * bw, b.h };
    r.draw_rect(body.x, body.y, body.w, body.h, s.recess[0], s.recess[1], s.recess[2], 1.0f);
    const float* dbg = (hot < 0) ? s.card_hi : s.card;
    const float* ibg = (hot > 0) ? s.card_hi : s.card;
    r.draw_rect(dec.x, dec.y, dec.w, dec.h, dbg[0], dbg[1], dbg[2], 1.0f);
    r.draw_rect(inc.x, inc.y, inc.w, inc.h, ibg[0], ibg[1], ibg[2], 1.0f);
    control_text(r, dec, "\xE2\x88\x92", s.fs_body, hot < 0 ? s.text : s.body);   // −
    control_text(r, inc, "+", s.fs_body, hot > 0 ? s.text : s.body);
    // body: KICKER (dim, uppercase) + value (primary), left-aligned with a small gap
    float kw = 0.f;
    if (kicker && *kicker) {
        const std::string k(kicker);
        r.draw_text(body.x + 7.f, body.y + (b.h - 15.f * s.fs_kicker) * 0.5f, k.c_str(), s.dim[0], s.dim[1], s.dim[2],
                    1.0f, s.fs_kicker);
        kw = r.text_width(k.c_str(), s.fs_kicker) + 8.f;
    }
    if (value && *value)
        draw_text_r(r, body.x + body.w - 7.f, body.y + (b.h - 15.f * s.fs_value) * 0.5f,
                    fit_text(r, value, body.w - 14.f - kw, s.fs_value).c_str(), value_c ? value_c : s.text, 1.0f,
                    s.fs_value);
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, s.line[0], s.line[1], s.line[2], 1.0f);
}
// stepper_hit(rect, mx, my) → -1 dec / +1 inc / 0 body lives in gui/geometry.h (pure).

// ---- value box: [KICKER        value] in one small recessed box, the dense control of a module ("ATTACK  2 ms"). At rest it is only the words; hovered (`over`), a small − and + show at its two ends
// (kValueBoxBtn wide; value_box_hit says which one a press lands on) and the words move in beside them. `hot` = the
// hovered part (-1 −, 0 between, +1 +). The value has the room first: when there isn't enough for both, the kicker ends
// in "…", never the number. `value_c`: the value's colour (dim for one that is inherited, not the thing's own).
constexpr float kValueBoxPad = 7.f, kValueBoxGap = 8.f;   // the words' inset at rest, and the least room between them
inline void value_box(Renderer2D& r, Rect b, const char* kicker, const char* value, bool over, int hot = 0,
                      const float* value_c = nullptr) {
    const Theme& s = theme();
    r.draw_rect(b.x, b.y, b.w, b.h, s.recess[0], s.recess[1], s.recess[2], 1.0f);
    const float in = over ? kValueBoxBtn + 4.f : kValueBoxPad;
    if (over) {
        const Rect dec{ b.x, b.y, kValueBoxBtn, b.h }, inc{ b.x + b.w - kValueBoxBtn, b.y, kValueBoxBtn, b.h };
        const float* dbg = hot < 0 ? s.card_hi : s.card;
        const float* ibg = hot > 0 ? s.card_hi : s.card;
        r.draw_rect(dec.x, dec.y, dec.w, dec.h, dbg[0], dbg[1], dbg[2], 1.0f);
        r.draw_rect(inc.x, inc.y, inc.w, inc.h, ibg[0], ibg[1], ibg[2], 1.0f);
        control_text(r, dec, "\xE2\x88\x92", s.fs_label, hot < 0 ? s.text : s.body);   // −
        control_text(r, inc, "+", s.fs_label, hot > 0 ? s.text : s.body);
    }
    const float room = b.w - 2.f * in;
    std::string v = value && *value ? fit_text(r, value, room, s.fs_value) : std::string();
    const float vw = v.empty() ? 0.f : r.text_width(v.c_str(), s.fs_value);
    if (!v.empty())
        draw_text_r(r, b.x + b.w - in, b.y + (b.h - 15.f * s.fs_value) * 0.5f, v.c_str(), value_c ? value_c : s.text,
                    1.0f, s.fs_value);
    if (kicker && *kicker) {
        const float kroom = room - vw - (v.empty() ? 0.f : kValueBoxGap);
        if (kroom > 8.f) {
            const std::string k = fit_text(r, kicker, kroom, s.fs_kicker);
            r.draw_text(b.x + in, b.y + (b.h - 15.f * s.fs_kicker) * 0.5f, k.c_str(), s.dim[0], s.dim[1], s.dim[2],
                        1.0f, s.fs_kicker);
        }
    }
    const float* fr = over ? s.line : s.line_soft;
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, fr[0], fr[1], fr[2], 1.0f);
}

// ---- compact menu button: a bounded label + chevron; opens a popup the caller owns. Hit = hit(rect). -
inline void menu_button(Renderer2D& r, Rect b, const char* label, bool hot = false, bool open = false) {
    const Theme& s = theme();
    const float* bg = (hot || open) ? s.card_hi : s.card;
    r.draw_rect(b.x, b.y, b.w, b.h, bg[0], bg[1], bg[2], 1.0f);
    const float* fr = open ? s.focus : (hot ? s.line : s.line_soft);
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, fr[0], fr[1], fr[2], 1.0f);
    const float* tc = (hot || open) ? s.text : s.body;
    if (label && *label)
        r.draw_text(b.x + 8.f, b.y + (b.h - 15.f * s.fs_label) * 0.5f,
                    fit_text(r, label, b.w - 22.f, s.fs_label).c_str(), tc[0], tc[1], tc[2], 1.0f, s.fs_label);
    draw_text_r(r, b.x + b.w - 7.f, b.y + (b.h - 15.f * s.fs_kicker) * 0.5f, "\xE2\x8C\x84", s.dim, 1.0f,
                s.fs_kicker);   // ⌄
}

// ---- hover-status pill: the contextual "what will happen" readout that replaces the footer crawl. ----
// Drawn at (x,y) as its top-left; sized to its text. Never a hit target.
inline void hover_status(Renderer2D& r, float x, float y, const char* text, const float* accent = nullptr) {
    if (!text || !*text) return;
    const Theme& s = theme();
    const float tw = r.text_width(text, s.fs_kicker), pad = 8.f, h = 18.f;
    r.draw_rect(x, y, tw + 2.f * pad, h, s.ground[0], s.ground[1], s.ground[2], 0.87f);   // a scrim
    r.draw_rect_outline(x, y, tw + 2.f * pad, h, 1.f, s.line[0], s.line[1], s.line[2], 1.0f);
    const float* tc = accent ? accent : s.body;
    r.draw_text(x + pad, y + (h - 15.f * s.fs_kicker) * 0.5f, text, tc[0], tc[1], tc[2], 1.0f, s.fs_kicker);
}

}   // namespace stl::gui
