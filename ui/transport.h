#pragma once
// The GUI base's transport bar (see gui/README.md): the bar, a packer that lays its items out left to right, a
// play/pause button, a text button that can be on (a toggle: "Vary", "Own tempo") or disabled, and a readout (a
// kicker and a value in a well: TEMPO 120.00, 3 . 2 . 1). The stepper (transpose) and the dropdown field (a device)
// are in controls.h and widgets.h. Each draws into a Rect the app hit-tests with hit().
#include "gui/geometry.h"
#include "gui/renderer_2d.h"
#include "gui/theme.h"
#include "gui/widgets.h"

#include <algorithm>
#include <string>

namespace hotload::ui {
using namespace stl::gui;
using stl::gui::Rect;   // not the Mac's old QuickDraw Rect, which Cocoa brings in

// Lays items out in a row: take(w) gives the next item's Rect, `gap` after each; take_right(w) from the right end.
struct RowPacker {
    Rect area;
    float gap = 6.f;
    float left = 0.f, right = 0.f;   // used so far from each end
    RowPacker(Rect a, float g = 6.f) : area(a), gap(g) {}
    Rect take(float w, float h = -1.f) {
        const float hh = h < 0.f ? area.h : h;
        const Rect out{ area.x + left, area.y + (area.h - hh) * 0.5f, w, hh };
        left += w + gap;
        return out;
    }
    Rect take_right(float w, float h = -1.f) {
        const float hh = h < 0.f ? area.h : h;
        right += w;
        const Rect out{ area.x + area.w - right, area.y + (area.h - hh) * 0.5f, w, hh };
        right += gap;
        return out;
    }
    float room() const { return std::max(0.f, area.w - left - right); }
};

// The bar itself: the raised fill, a header's strip colour, a line under it.
inline void transport_bar(Renderer2D& r, Rect b) {
    const Theme& s = theme();
    r.draw_rect(b.x, b.y, b.w, b.h, s.region_hd[0], s.region_hd[1], s.region_hd[2], 1.f);
    r.draw_rect(b.x, b.y + b.h - 1.f, b.w, 1.f, s.line[0], s.line[1], s.line[2], 1.f);
}

// Play (a triangle) or pause (two bars), in a square button; `playing` fills it in the accent.
inline void play_button(Renderer2D& r, Rect b, bool playing, bool hot = false) {
    const Theme& s = theme();
    const float* bg = playing ? s.accent : (hot ? s.card_hi : s.card);
    r.draw_rect(b.x, b.y, b.w, b.h, bg[0], bg[1], bg[2], 1.f);
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, playing ? s.accent[0] : s.line[0], playing ? s.accent[1] : s.line[1],
                        playing ? s.accent[2] : s.line[2], 1.f);
    const float* ic = playing ? s.on_fill : s.text;
    const float cx = b.x + b.w * 0.5f, cy = b.y + b.h * 0.5f, k = std::min(b.w, b.h) * 0.22f;
    if (playing) {   // shows pause: what a press does
        r.draw_rect(cx - k, cy - k * 1.1f, k * 0.7f, k * 2.2f, ic[0], ic[1], ic[2], 1.f);
        r.draw_rect(cx + k * 0.3f, cy - k * 1.1f, k * 0.7f, k * 2.2f, ic[0], ic[1], ic[2], 1.f);
    } else {
        r.draw_tri(cx - k * 0.8f, cy - k * 1.2f, cx - k * 0.8f, cy + k * 1.2f, cx + k * 1.2f, cy, ic[0], ic[1], ic[2],
                   1.f);
    }
}

// A text button's width for `label` (its padding included).
inline float text_button_w(Renderer2D& r, const char* label) {
    const Theme& s = theme();
    return r.text_width(label, s.fs_label) + 2.f * s.s5;
}

// A text button: outlined; `on` fills it in the accent (a toggle that is on); `disabled` dims it.
inline void text_button(Renderer2D& r, Rect b, const char* label, bool on = false, bool hot = false,
                        bool disabled = false) {
    const Theme& s = theme();
    const float a = disabled ? 0.4f : 1.f;
    const float* bg = on ? s.accent : (hot && !disabled ? s.card_hi : s.card);
    r.draw_rect(b.x, b.y, b.w, b.h, bg[0], bg[1], bg[2], a);
    const float* fr = on ? s.accent : (hot && !disabled ? s.focus : s.line);
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, fr[0], fr[1], fr[2], a);
    const float* tc = on ? s.on_fill : s.text;
    const std::string t = fit_text(r, label, b.w - 2.f * s.s3, s.fs_label);
    const float tw = r.text_width(t.c_str(), s.fs_label);
    r.draw_text(b.x + (b.w - tw) * 0.5f, b.y + (b.h - 15.f * s.fs_label) * 0.5f, t.c_str(), tc[0], tc[1], tc[2], a,
                s.fs_label);
}

// Text in the mono face for a scope (numbers that change: tempo, position), when the app draws in the sans.
struct MonoText {
    explicit MonoText(Renderer2D& r) : r_(r), was_(r.face()) { r_.set_face(Renderer2D::Face::Mono); }
    ~MonoText() { r_.set_face(was_); }
    MonoText(const MonoText&) = delete;
    MonoText& operator=(const MonoText&) = delete;

private:
    Renderer2D& r_;
    Renderer2D::Face was_;
};

// A readout: an optional UPPERCASE kicker and a value (in the mono face), in a recessed well. Returns the value's
// Rect (where an app may put a text field to type a new one).
inline Rect readout(Renderer2D& r, Rect b, const char* kicker, const char* value, bool hot = false) {
    const Theme& s = theme();
    r.draw_rect(b.x, b.y, b.w, b.h, s.recess[0], s.recess[1], s.recess[2], 1.f);
    const float* fr = hot ? s.focus : s.line;
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, fr[0], fr[1], fr[2], 1.f);
    float x = b.x + s.s4;
    if (kicker && *kicker) {
        r.draw_text(x, b.y + (b.h - 15.f * s.fs_kicker) * 0.5f, kicker, s.dim[0], s.dim[1], s.dim[2], 1.f,
                    s.fs_kicker);
        x += r.text_width(kicker, s.fs_kicker) + s.s4;
    }
    const Rect v{ x, b.y, b.x + b.w - s.s4 - x, b.h };
    if (value && *value) {
        MonoText mono(r);
        const std::string t = fit_text(r, value, v.w, s.fs_body);
        const float tw = r.text_width(t.c_str(), s.fs_body);
        const float tx = kicker && *kicker ? v.x + v.w - tw : v.x + (v.w - tw) * 0.5f;   // alone: centred
        r.draw_text(tx, b.y + (b.h - 15.f * s.fs_body) * 0.5f, t.c_str(), s.text[0], s.text[1], s.text[2], 1.f,
                    s.fs_body);
    }
    return v;
}

}  // namespace hotload::ui
