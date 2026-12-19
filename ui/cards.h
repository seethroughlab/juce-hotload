#pragma once
// The GUI base's chain of cards (see gui/README.md): a row of plugin cards, left to right as the sound flows. A card
// has a header (a status dot and a title; "mine", the plugin being worked on, filled in the accent), a kind and a
// detail line, an optional CPU bar, and rows of small buttons. plugin_card() draws one and returns its parts' Rects
// for hit-testing. An add slot (dashed) offers another; a level meter shows what comes out.
#include "gui/geometry.h"
#include "gui/renderer_2d.h"
#include "gui/theme.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace hotload::ui {
using namespace stl::gui;
using stl::gui::Rect;   // not the Mac's old QuickDraw Rect, which Cocoa brings in

enum class CardStatus { None, On, Off, Failed };   // no dot; on (ok); bypassed (dim); crashed or hung (error)

struct CardButton {
    std::string label;
    bool enabled = true;
};

struct PluginCard {
    std::string title;
    std::string kind;      // dim, small ("Effect 2 · VST3")
    std::string detail;    // small ("Bypassed", "Reloads on every build")
    CardStatus status = CardStatus::None;
    bool mine = false;     // the plugin being worked on: its header in the accent, the card wider
    bool off = false;      // bypassed or failed: the card dimmed
    float load = -1.f;     // CPU 0..1; below 0, no bar
    std::vector<std::vector<CardButton>> rows;   // rows of buttons, at the card's foot
};

struct CardParts {
    Rect card, header, dot;
    std::vector<std::vector<Rect>> buttons;   // as PluginCard::rows
};

constexpr float kCardHeaderH = 28.f, kCardButtonH = 24.f;
inline float card_w(const PluginCard& c) { return c.mine ? 196.f : 156.f; }

// Lay a chain out: each card's width, `gap` apart, from area.x shifted left by `scroll`; the height is the area's.
inline std::vector<Rect> chain_layout(Rect area, const std::vector<float>& widths, float gap = 6.f,
                                      float scroll = 0.f) {
    std::vector<Rect> out;
    float x = area.x - scroll;
    for (float w : widths) {
        out.push_back({ x, area.y, w, area.h });
        x += w + gap;
    }
    return out;
}

// Where a press lands on a card: {row, button}, or {-1, -1}.
struct CardHit {
    int row = -1, button = -1;
};
inline CardHit card_hit(const CardParts& p, double mx, double my) {
    for (size_t r = 0; r < p.buttons.size(); ++r)
        for (size_t b = 0; b < p.buttons[r].size(); ++b)
            if (hit(p.buttons[r][b], mx, my)) return { static_cast<int>(r), static_cast<int>(b) };
    return {};
}

// `hot`: the button under the pointer.
inline CardParts plugin_card(Renderer2D& r, Rect b, const PluginCard& c, CardHit hot = {}) {
    const Theme& s = theme();
    const float a = c.off ? 0.6f : 1.f;
    CardParts p;
    p.card = b;
    r.draw_rect(b.x, b.y, b.w, b.h, s.card[0], s.card[1], s.card[2], 1.f);
    p.header = { b.x, b.y, b.w, kCardHeaderH };
    const float* hb = c.mine ? s.accent : s.region_hd;
    r.draw_rect(b.x, b.y, b.w, kCardHeaderH, hb[0], hb[1], hb[2], 1.f);
    float tx = b.x + s.s4;
    if (c.status != CardStatus::None) {
        const float* dc = c.status == CardStatus::Failed ? s.error : c.status == CardStatus::Off ? s.dim : s.ok;
        p.dot = { b.x + s.s4, b.y + (kCardHeaderH - 12.f) * 0.5f, 12.f, 12.f };
        r.draw_rect(p.dot.x, p.dot.y, p.dot.w, p.dot.h, dc[0], dc[1], dc[2], 1.f);
        r.draw_rect_outline(p.dot.x, p.dot.y, p.dot.w, p.dot.h, 1.f, s.ground[0], s.ground[1], s.ground[2], 1.f);
        tx += 12.f + s.s4;
    }
    const float* tc = c.mine ? s.on_fill : s.text;
    const std::string title = fit_text(r, c.title, b.x + b.w - s.s4 - tx, s.fs_body);
    r.draw_text(tx, b.y + (kCardHeaderH - 15.f * s.fs_body) * 0.5f, title.c_str(), tc[0], tc[1], tc[2], 1.f, s.fs_body);
    float y = b.y + kCardHeaderH + s.s4;
    if (!c.kind.empty()) {
        r.draw_text(b.x + s.s5, y, fit_text(r, c.kind, b.w - 2.f * s.s5, s.fs_kicker).c_str(), s.dim[0], s.dim[1],
                    s.dim[2], a, s.fs_kicker);
        y += 15.f * s.fs_kicker + s.s3;
    }
    if (!c.detail.empty()) {
        r.draw_text(b.x + s.s5, y, fit_text(r, c.detail, b.w - 2.f * s.s5, s.fs_label).c_str(), s.body[0], s.body[1],
                    s.body[2], a, s.fs_label);
    }
    // From the foot up: the button rows, then the CPU bar.
    float foot = b.y + b.h - s.s4;
    p.buttons.resize(c.rows.size());
    for (size_t ri = c.rows.size(); ri-- > 0;) {
        const auto& row = c.rows[ri];
        foot -= kCardButtonH;
        const float n = static_cast<float>(std::max<size_t>(1, row.size()));
        const float bw = (b.w - 2.f * s.s4 - (n - 1.f) * s.s2) / n;
        for (size_t bi = 0; bi < row.size(); ++bi) {
            const Rect br{ b.x + s.s4 + bi * (bw + s.s2), foot, bw, kCardButtonH };
            p.buttons[ri].push_back(br);
            const bool on_hot = hot.row == static_cast<int>(ri) && hot.button == static_cast<int>(bi);
            const float ba = row[bi].enabled ? a : 0.35f;
            const float* bg = on_hot && row[bi].enabled ? s.card_hi : s.raised;
            r.draw_rect(br.x, br.y, br.w, br.h, bg[0], bg[1], bg[2], ba);
            r.draw_rect_outline(br.x, br.y, br.w, br.h, 1.f, s.line[0], s.line[1], s.line[2], ba);
            const std::string t = fit_text(r, row[bi].label, br.w - 4.f, s.fs_label);
            const float tw = r.text_width(t.c_str(), s.fs_label);
            r.draw_text(br.x + (br.w - tw) * 0.5f, br.y + (br.h - 15.f * s.fs_label) * 0.5f, t.c_str(), s.text[0],
                        s.text[1], s.text[2], ba, s.fs_label);
        }
        foot -= s.s2;
    }
    if (c.load >= 0.f) {
        const float by = foot - 4.f - s.s2, l = std::clamp(c.load, 0.f, 1.f);
        const char* cap = "CPU";
        r.draw_text(b.x + s.s4, by - 5.f, cap, s.dim[0], s.dim[1], s.dim[2], a, s.fs_kicker);
        const std::string pct = std::to_string(static_cast<int>(std::lround(c.load * 100.f))) + "%";
        const float cw = r.text_width(cap, s.fs_kicker) + s.s3, pw = r.text_width(pct.c_str(), s.fs_kicker) + s.s3;
        const float bx = b.x + s.s4 + cw, bwid = b.w - 2.f * s.s4 - cw - pw;
        r.draw_rect(bx, by, bwid, 4.f, s.recess[0], s.recess[1], s.recess[2], a);
        const float* fc = l > 0.9f ? s.error : l > 0.6f ? s.warn : s.focus;
        r.draw_rect(bx, by, bwid * l, 4.f, fc[0], fc[1], fc[2], a);
        draw_text_r(r, b.x + b.w - s.s4, by - 5.f, pct.c_str(), s.dim, a, s.fs_kicker);
    }
    const float* fr = c.mine ? s.accent : s.line;
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, fr[0], fr[1], fr[2], 1.f);
    return p;
}

// A dashed slot offering another card ("+ Add effect").
inline void add_slot(Renderer2D& r, Rect b, const char* label, bool hot = false) {
    const Theme& s = theme();
    const float* c = hot ? s.focus : s.line;
    r.draw_dashed_line(b.x, b.y, b.x + b.w, b.y, 1.f, 4.f, 3.f, c[0], c[1], c[2], 1.f);
    r.draw_dashed_line(b.x, b.y + b.h, b.x + b.w, b.y + b.h, 1.f, 4.f, 3.f, c[0], c[1], c[2], 1.f);
    r.draw_dashed_line(b.x, b.y, b.x, b.y + b.h, 1.f, 4.f, 3.f, c[0], c[1], c[2], 1.f);
    r.draw_dashed_line(b.x + b.w, b.y, b.x + b.w, b.y + b.h, 1.f, 4.f, 3.f, c[0], c[1], c[2], 1.f);
    const float* tc = hot ? s.text : s.dim;
    const std::string t = fit_text(r, label, b.w - 2.f * s.s3, s.fs_label);
    const float tw = r.text_width(t.c_str(), s.fs_label);
    r.draw_text(b.x + (b.w - tw) * 0.5f, b.y + (b.h - 15.f * s.fs_label) * 0.5f, t.c_str(), tc[0], tc[1], tc[2], 1.f,
                s.fs_label);
}

// A level in dBFS as a meter's fill, 0..1 over -60..0 dB.
inline float meter_fraction(float db) { return std::clamp((db + 60.f) / 60.f, 0.f, 1.f); }

// A vertical level meter: the fill from the bottom, ok below -6 dB, warn to -0.5, error above.
inline void level_meter(Renderer2D& r, Rect b, float db) {
    const Theme& s = theme();
    r.draw_rect(b.x, b.y, b.w, b.h, s.recess[0], s.recess[1], s.recess[2], 1.f);
    const float f = meter_fraction(db), h = b.h * f;
    const float* c = db > -0.5f ? s.error : db > -6.f ? s.warn : s.ok;
    if (h > 0.f) r.draw_rect(b.x, b.y + b.h - h, b.w, h, c[0], c[1], c[2], 1.f);
}

}  // namespace hotload::ui
