#pragma once
// The GUI base's note display (see gui/README.md): the notes of the last few seconds scrolling right to left, one row
// per key, labelled at the left (C4, or a drum's name), black keys shaded. A note is a short bar at the time it sounded,
// taller the harder it was played; notes played live (a MIDI device, a pad) in a second colour. While notes are
// showing the app's view should animate (ViewDelegate::animating).
#include "gui/geometry.h"
#include "gui/renderer_2d.h"
#include "gui/theme.h"
#include "gui/widgets.h"

#include <algorithm>
#include <string>
#include <vector>

namespace hotload::ui {
using namespace stl::gui;
using stl::gui::Rect;   // not the Mac's old QuickDraw Rect, which Cocoa brings in

struct NoteRow {
    int key = 60;
    std::string label;      // at the left; empty: none
    bool shaded = false;    // a black key's row
};

struct NoteHit {
    double t = 0.0;         // when it sounded (seconds, the app's clock)
    int key = 60;
    float velocity = 1.f;   // 0..1
    bool live = false;      // played live rather than by the pattern
};

// A key's name: C4 is 60; sharps as ♯ (C♯4), flats for E♭, A♭, B♭ as most players write them.
inline std::string note_name(int key) {
    static const char* const names[] = { "C",  "C\xE2\x99\xAF", "D",  "E\xE2\x99\xAD", "E",  "F",
                                         "F\xE2\x99\xAF", "G",  "A\xE2\x99\xAD", "A",  "B\xE2\x99\xAD", "B" };
    const int k = ((key % 12) + 12) % 12;
    const int octave = (key - k) / 12 - 1;
    return std::string(names[k]) + std::to_string(octave);
}

inline bool black_key(int key) {
    const int k = ((key % 12) + 12) % 12;
    return k == 1 || k == 3 || k == 6 || k == 8 || k == 10;
}

// Every key from lo to hi, bottom to top, labelled by name and shaded on black keys.
inline std::vector<NoteRow> chromatic_rows(int lo, int hi) {
    std::vector<NoteRow> rows;
    for (int k = lo; k <= hi; ++k) rows.push_back({ k, note_name(k), black_key(k) });
    return rows;
}

// Where a note sounded `now - t` seconds ago lands across the display (the newest at the right edge).
inline float note_x(Rect b, float label_w, double t, double now, double span) {
    const float x0 = b.x + label_w, x1 = b.x + b.w - 8.f;
    return x1 - static_cast<float>((now - t) / span) * (x1 - x0);
}

// `rows` bottom to top; notes older than `span` seconds aren't drawn. `label_w`: the labels' column.
inline void note_display(Renderer2D& r, Rect b, const std::vector<NoteRow>& rows, const std::vector<NoteHit>& notes,
                         double now, double span = 8.0, float label_w = 52.f, const float* colour = nullptr,
                         const float* live_colour = nullptr) {
    const Theme& s = theme();
    const float* nc = colour ? colour : s.accent;
    const float* lc = live_colour ? live_colour : s.warn;
    r.draw_rect(b.x, b.y, b.w, b.h, s.recess[0], s.recess[1], s.recess[2], 1.f);
    r.push_clip_rect(b.x, b.y, b.w, b.h);
    const float rh = b.h / static_cast<float>(std::max<size_t>(1, rows.size()));
    for (size_t i = 0; i < rows.size(); ++i) {
        const float y = b.y + b.h - (i + 1) * rh;
        if (rows[i].shaded) r.draw_rect(b.x + label_w, y, b.w - label_w, rh, s.panel[0], s.panel[1], s.panel[2], 1.f);
        r.draw_rect(b.x + label_w, y + rh - 1.f, b.w - label_w, 1.f, s.line_soft[0], s.line_soft[1], s.line_soft[2],
                    1.f);
        if (rh >= 11.f && !rows[i].label.empty()) {
            const std::string t = fit_text(r, rows[i].label, label_w - 12.f, s.fs_kicker);
            r.draw_text(b.x + 8.f, y + (rh - 15.f * s.fs_kicker) * 0.5f, t.c_str(), s.dim[0], s.dim[1], s.dim[2], 1.f,
                        s.fs_kicker);
        }
    }
    r.draw_rect(b.x + label_w - 1.f, b.y, 1.f, b.h, s.line[0], s.line[1], s.line[2], 1.f);
    for (const NoteHit& n : notes) {
        if (now - n.t > span || n.t > now) continue;
        int row = -1;
        for (size_t i = 0; i < rows.size(); ++i)
            if (rows[i].key == n.key) row = static_cast<int>(i);
        if (row < 0) continue;
        const float x = note_x(b, label_w, n.t, now, span);
        const float y = b.y + b.h - (row + 0.5f) * rh;
        const float h = std::max(3.f, std::min(rh * 0.8f, 18.f) * (0.45f + 0.55f * std::clamp(n.velocity, 0.f, 1.f)));
        const float* c = n.live ? lc : nc;
        r.draw_rect(x - 3.f, y - h * 0.5f, 6.f, h, c[0], c[1], c[2], 1.f);
    }
    r.pop_clip_rect();
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.f);
}

}  // namespace hotload::ui
