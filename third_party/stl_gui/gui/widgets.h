#pragma once
// The GUI base's widgets (see gui/README.md): panels, cards, item boxes, wells, a knob, a slider, a toggle, a dropdown
// field, and text fitting, drawn through Renderer2D in the current theme's colours and metrics.
#include "gui/geometry.h"
#include "gui/renderer_2d.h"
#include "gui/theme.h"

#include <cmath>
#include <string>

namespace stl::gui {

// A colour mixed toward another: `t` of `a` over `b` (a tinted fill: mix(s.accent, s.panel, 0.18f) is the accent's wash).
struct Rgb {
    float r, g, b;
};
inline Rgb mix(const float* a, const float* b, float t) {
    return { a[0] * t + b[0] * (1.f - t), a[1] * t + b[1] * (1.f - t), a[2] * t + b[2] * (1.f - t) };
}
inline void fill_rect(Renderer2D& r, float x, float y, float w, float h, Rgb c, float a = 1.f) {
    r.draw_rect(x, y, w, h, c.r, c.g, c.b, a);
}

// Remove the last whole UTF-8 character (its continuation bytes and its lead byte together).
inline void drop_last_char(std::string& s) {
    size_t n = s.size();
    while (n > 0 && (static_cast<unsigned char>(s[n - 1]) & 0xC0) == 0x80) --n;
    s.resize(n > 0 ? n - 1 : 0);
}
// Truncate `str` with a trailing ellipsis so it fits within `max_w` at `scale`.
inline std::string fit_text(Renderer2D& r, const std::string& str, float max_w, float scale) {
    if (str.empty() || r.text_width(str.c_str(), scale) <= max_w) return str;
    std::string out = str;
    const std::string ell = "\xE2\x80\xA6";
    // Whole characters only: half of a UTF-8 "·" makes the line invalid, and it draws as nothing (UI-35).
    while (!out.empty() && r.text_width((out + ell).c_str(), scale) > max_w) drop_last_char(out);
    return out + ell;
}

// Right-align text so its right edge lands at `rx`.
inline void draw_text_r(Renderer2D& r, float rx, float y, const char* t, const float* c, float a, float scale) {
    r.draw_text(rx - r.text_width(t, scale), y, t, c[0], c[1], c[2], a, scale);
}

// A bounded region: interior fill + a 1px hairline border + a header strip with an
// accent tick and an UPPERCASE title. Returns the inner content rect (inside the
// header + one unit of padding), so callers lay content out relative to it.
inline Rect panel(Renderer2D& r, Rect b, const char* title, const float* accent) {
    const Theme& s = theme();
    r.draw_rect(b.x, b.y, b.w, b.h, s.raised[0], s.raised[1], s.raised[2], 1.0f);   // flat interior
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, s.line[0], s.line[1], s.line[2], 1.0f);   // hard 1px frame
    const float hh = s.panel_hd_h;
    r.draw_rect(b.x + 1.f, b.y + hh, b.w - 2.f, 1.f, s.line_soft[0], s.line_soft[1], s.line_soft[2],
                1.0f);   // header rule
    if (title) {
        r.draw_rect(b.x + s.s4, b.y + 7.f, 3.f, hh - 13.f, accent[0], accent[1], accent[2], 1.0f);   // accent tick
        r.draw_text(b.x + s.s4 + 8.f, b.y + 6.f, title, s.dim[0], s.dim[1], s.dim[2], 1.0f, s.fs_kicker);
    }
    return { b.x + s.s4, b.y + hh + s.s3, b.w - 2.f * s.s4, b.h - hh - 2.f * s.s3 };
}

// A card: a flat framed box — solid fill, a thin accent bar across the top, a hard 1px frame.
// Selected/hot swaps the fill up and the frame to the focus colour (not a nested ring).
inline void draw_card(Renderer2D& r, float x, float y, float w, float h, const float* accent, bool hot = false) {
    const Theme& s = theme();
    const float* bg = hot ? s.card_hi : s.card;
    r.draw_rect(x, y, w, h, bg[0], bg[1], bg[2], 1.0f);
    r.draw_rect(x, y, w, s.accent_bar, accent[0], accent[1], accent[2], 1.0f);
    const float* fr = hot ? s.focus : s.line_soft;
    r.draw_rect_outline(x, y, w, h, 1.f, fr[0], fr[1], fr[2], 1.0f);
}

enum class AccentEdge { None, Left, Top };

// One standard interactive item substrate: flat fill, optional accent edge, 1px frame.
// Use for clips, track headers, compact buttons, menu rows, graph palette rows, and chips.
inline void item_box(Renderer2D& r, Rect b, const float* accent, bool hot = false, bool selected = false,
                     AccentEdge edge = AccentEdge::Left) {
    const Theme& s = theme();
    const float* bg = hot ? s.card_hi : s.card;
    r.draw_rect(b.x, b.y, b.w, b.h, bg[0], bg[1], bg[2], 1.0f);
    if (accent && edge == AccentEdge::Left)
        r.draw_rect(b.x, b.y, s.accent_bar, b.h, accent[0], accent[1], accent[2], 1.0f);
    else if (accent && edge == AccentEdge::Top)
        r.draw_rect(b.x, b.y, b.w, s.accent_bar, accent[0], accent[1], accent[2], 1.0f);
    const float* fr = selected ? s.focus : s.line_soft;
    r.draw_rect_outline(b.x, b.y, b.w, b.h, selected ? 2.f : 1.f, fr[0], fr[1], fr[2], 1.0f);
}

inline void item_box(Renderer2D& r, float x, float y, float w, float h, const float* accent, bool hot = false,
                     bool selected = false, AccentEdge edge = AccentEdge::Left) {
    item_box(r, { x, y, w, h }, accent, hot, selected, edge);
}

// A dark inset well for content: previews, thumbnails, meters, piano-roll substrates, and pads.
inline void recess(Renderer2D& r, Rect b, bool framed = false) {
    const Theme& s = theme();
    r.draw_rect(b.x, b.y, b.w, b.h, s.recess[0], s.recess[1], s.recess[2], 1.0f);
    if (framed) r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.0f);
}

inline void recess(Renderer2D& r, float x, float y, float w, float h, bool framed = false) {
    recess(r, { x, y, w, h }, framed);
}

inline void separator(Renderer2D& r, float x, float y, float w) {
    const Theme& s = theme();
    r.draw_rect(x, y, w, 1.f, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.0f);
}

// Full-width focused detail region, used by the bottom dock/editor area.
inline Rect detail_dock(Renderer2D& r, Rect b, const float* accent, bool resize_hot = false) {
    const Theme& s = theme();
    r.draw_rect(b.x, b.y, b.w, b.h, s.panel[0], s.panel[1], s.panel[2], 1.0f);
    // The top edge doubles as the resize splitter: the focus colour while it's under the pointer (yours to drag),
    // a soft line otherwise, with a centred grip.
    const float* rc = resize_hot ? s.focus : s.line_soft;
    r.draw_rect(b.x, b.y - 1.f, b.w, 2.f, rc[0], rc[1], rc[2], 1.0f);
    const float hh = 20.f;
    r.draw_rect(b.x, b.y, b.w, hh, s.region_hd[0], s.region_hd[1], s.region_hd[2], 1.0f);
    r.draw_rect(b.x, b.y + hh, b.w, 1.f, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.0f);
    if (accent) r.draw_rect(b.x, b.y, 4.f, hh, accent[0], accent[1], accent[2], 1.0f);
    // Centered grip = the "you can drag me" mark (mirror of the vertical splitter's grip).
    {
        const float gw = 28.f, gx = b.x + b.w * 0.5f - gw * 0.5f;
        const float* gc = resize_hot ? s.focus : s.line;
        r.draw_rect(gx, b.y - 2.f, gw, 4.f, s.recess[0], s.recess[1], s.recess[2], 1.0f);   // recessed well
        for (int i = 0; i < 3; ++i)   // three hard rules = the grip
            r.draw_rect(gx + gw * 0.5f - 5.f + i * 5.f, b.y - 2.f, 1.f, 4.f, gc[0], gc[1], gc[2], 1.0f);
    }
    return { b.x + s.s4, b.y + hh + s.s3, b.w - 2.f * s.s4, b.h - hh - 2.f * s.s3 };
}

inline Rect editor_panel(Renderer2D& r, Rect b, const char* title, const float* accent, float header_h = 30.f) {
    const Theme& s = theme();
    r.draw_rect(b.x, b.y, b.w, b.h, s.raised[0], s.raised[1], s.raised[2], 1.0f);
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, s.line[0], s.line[1], s.line[2], 1.0f);
    if (accent) r.draw_rect(b.x, b.y, b.w, s.accent_bar, accent[0], accent[1], accent[2], 1.0f);
    r.draw_rect(b.x + 1.f, b.y + 1.f, b.w - 2.f, header_h - 1.f, s.region_hd[0], s.region_hd[1], s.region_hd[2], 1.0f);
    r.draw_rect(b.x + 1.f, b.y + header_h, b.w - 2.f, 1.f, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.0f);
    if (title) r.draw_text(b.x + s.s5, b.y + 9.f, title, s.text[0], s.text[1], s.text[2], 1.0f, s.fs_title);
    return { b.x + s.s4, b.y + header_h + s.s4, b.w - 2.f * s.s4, b.h - header_h - 2.f * s.s4 };
}

// A rotary knob: dim track arc + accent value arc + pointer; name above, value
// below (both centred on cx). `mapped` (an automation lane moves it): the arc in the primary text colour.
inline void knob(Renderer2D& r, float cx, float cy, float rad, float v01, const char* label, const char* valtext,
                 const float* accent, bool mapped = false) {
    v01 = v01 < 0.f ? 0.f : (v01 > 1.f ? 1.f : v01);
    const Theme& s = theme();
    const float a0 = 2.3562f;   // 135 deg (lower-left), sweeping CW (y-down)
    const float sweep = 4.7124f;   // 270 deg
    r.draw_arc(cx, cy, rad, a0, a0 + sweep, 2.6f, 0, s.recess[0] + 0.06f, s.recess[1] + 0.06f, s.recess[2] + 0.07f,
               1.0f);   // 0 = auto (dpi-aware)
    const float vr = mapped ? s.text[0] : accent[0];
    const float vg = mapped ? s.text[1] : accent[1];
    const float vb = mapped ? s.text[2] : accent[2];
    if (v01 > 0.001f) r.draw_arc(cx, cy, rad, a0, a0 + sweep * v01, 2.6f, 0, vr, vg, vb, 1.0f);
    const float pa = a0 + sweep * v01;   // pointer to the current value
    r.draw_line(cx, cy, cx + std::cos(pa) * (rad - 2.f), cy + std::sin(pa) * (rad - 2.f), 2.0f, s.text[0], s.text[1],
                s.text[2], 1.0f);
    if (label) {
        const float tw = r.text_width(label, 0.66f);
        r.draw_text(cx - tw * 0.5f, cy - rad - 12.f, label, s.dim[0], s.dim[1], s.dim[2], 1.0f, 0.66f);
    }
    if (valtext) {
        const float tw = r.text_width(valtext, 0.66f);
        r.draw_text(cx - tw * 0.5f, cy + rad + 3.f, valtext, s.text[0], s.text[1], s.text[2], 1.0f, 0.66f);
    }
}

// A horizontal slider: a framed recessed groove + inset accent fill + a real grabbable handle;
// name at the left, value at the right. v01 is the normalized 0..1 position. `mapped` (automated) fills in the
// primary text colour; `hot` brightens the handle on hover.
inline void slider(Renderer2D& r, float x, float y, float w, float h, float v01, const char* label, const char* valtext,
                   const float* accent, bool mapped = false, bool hot = false) {
    v01 = v01 < 0.f ? 0.f : (v01 > 1.f ? 1.f : v01);
    const Theme& s = theme();
    const float th = 6.f, ty = y + h - 9.f;   // a chunkier groove near the row bottom
    r.draw_rect(x, ty, w, th, s.recess[0], s.recess[1], s.recess[2], 1.0f);
    r.draw_rect_outline(x, ty, w, th, 1.f, s.line[0], s.line[1], s.line[2], 1.0f);   // 1px frame -> reads as a groove
    const float fr = mapped ? s.text[0] : accent[0], fg = mapped ? s.text[1] : accent[1],
                fb = mapped ? s.text[2] : accent[2];
    if (v01 > 0.001f)
        r.draw_rect(x + 1.f, ty + 1.f, (w - 2.f) * v01, th - 2.f, fr, fg, fb, 1.0f);   // fill inside the frame
    // a real grabbable handle: a bright bordered block, kept inside the track; brighter on hover
    const float hw = 8.f, hh = th + 6.f, hx = x + (w - hw) * v01, hy = ty - 3.f;
    const float hb = hot ? 1.0f : 0.86f;
    r.draw_rect(hx, hy, hw, hh, s.text[0] * hb, s.text[1] * hb, s.text[2] * hb, 1.0f);
    r.draw_rect_outline(hx, hy, hw, hh, 1.f, s.line[0], s.line[1], s.line[2], 1.0f);
    if (label) r.draw_text(x, y, label, s.dim[0], s.dim[1], s.dim[2], 1.0f, s.fs_label);
    if (valtext) {
        const float tw = r.text_width(valtext, s.fs_label);
        r.draw_text(x + w - tw, y, valtext, s.text[0], s.text[1], s.text[2], 1.0f, s.fs_label);
    }
}

// A toggle switch: a hard rectangular track + a sliding square knob; on = accent, off = recess,
// with a 1px frame so it reads as a control, not a pill.
inline void toggle(Renderer2D& r, float x, float y, float w, float h, bool on, const float* accent) {
    const Theme& s = theme();
    const float* bg = on ? accent : s.recess;
    r.draw_rect(x, y, w, h, bg[0], bg[1], bg[2], 1.0f);
    r.draw_rect_outline(x, y, w, h, 1.f, s.line[0], s.line[1], s.line[2], 1.0f);
    const float kr = h - 4.f, kx = on ? (x + w - kr - 2.f) : (x + 2.f);
    r.draw_rect(kx, y + 2.f, kr, kr, s.text[0], s.text[1], s.text[2], 1.0f);
}

// A dropdown field: a bordered box showing the current choice + a chevron. The popup
// list itself is drawn separately by the caller (menu state lives with the view).
inline void dropdown_field(Renderer2D& r, float x, float y, float w, float h, const char* current, const float* accent,
                           bool hot) {
    const Theme& s = theme();
    const float* bg = hot ? s.card_hi : s.card;
    r.draw_rect(x, y, w, h, bg[0], bg[1], bg[2], 1.0f);
    r.draw_rect(x, y, s.accent_bar, h, accent[0], accent[1], accent[2], 1.0f);   // left edge identity
    r.draw_rect_outline(x, y, w, h, 1.f, s.line[0], s.line[1], s.line[2], 1.0f);
    if (current)
        r.draw_text(x + s.s3 + 2.f, y + (h - 10.f) * 0.5f, fit_text(r, current, w - 22.f, s.fs_label).c_str(),
                    s.text[0], s.text[1], s.text[2], 1.0f, s.fs_label);
    // chevron
    const float cx = x + w - 10.f, cy = y + h * 0.5f;
    r.draw_tri(cx - 3.f, cy - 2.f, cx + 3.f, cy - 2.f, cx, cy + 2.f, s.dim[0], s.dim[1], s.dim[2], 1.0f);
}

}   // namespace stl::gui
