#pragma once
// The GUI base's list (see gui/README.md): a scrolling column of rows, as a browser's folders and its items. A row has
// an icon, a name, a dim detail after it, a value at the right (a count, a tempo), an indent (a sub-row: a folder's
// genres), and is selected or not. The app keeps the rows and a ListState; draw with list(), hit-test with list_hit(),
// scroll with list_scroll(). Rows are drawn clipped to the list's rect.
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

struct ListRow {
    std::string icon;     // a glyph before the name ("▶", "♪"), or empty
    std::string name;
    std::string detail;   // dim, after the name (a genre, a folder)
    std::string value;    // at the right, dim (a count, a tempo)
    int indent = 0;       // 1: a sub-row, set in and smaller
    bool selected = false;
    const float* icon_colour = nullptr;   // the icon's colour (default: dim; the accent when selected)
};

struct ListState {
    float scroll = 0.f;   // points scrolled from the top
    int hot = -1;         // the row under the pointer, or -1
};

// A row's height: a sub-row is shorter.
inline float list_row_h(const ListRow& row) { return row.indent > 0 ? 24.f : 28.f; }

inline float list_content_h(const std::vector<ListRow>& rows) {
    float h = 0.f;
    for (const auto& r : rows) h += list_row_h(r);
    return h;
}

// The row at (mx, my), or -1.
inline int list_hit(Rect b, const std::vector<ListRow>& rows, const ListState& st, double mx, double my) {
    if (!hit(b, mx, my)) return -1;
    float y = b.y - st.scroll;
    for (size_t i = 0; i < rows.size(); ++i) {
        const float h = list_row_h(rows[i]);
        if (my >= y && my < y + h) return static_cast<int>(i);
        y += h;
    }
    return -1;
}

// Scroll by `dy` points (positive: the content moves down, toward the top), kept within the content. True if it moved.
inline bool list_scroll(Rect b, const std::vector<ListRow>& rows, ListState& st, float dy) {
    const float most = std::max(0.f, list_content_h(rows) - b.h);
    const float s = std::clamp(st.scroll - dy, 0.f, most);
    if (s == st.scroll) return false;
    st.scroll = s;
    return true;
}

// Scroll so row `i` is in view.
inline void list_reveal(Rect b, const std::vector<ListRow>& rows, ListState& st, int i) {
    if (i < 0 || i >= static_cast<int>(rows.size())) return;
    float top = 0.f;
    for (int k = 0; k < i; ++k) top += list_row_h(rows[k]);
    const float h = list_row_h(rows[i]);
    if (top < st.scroll) st.scroll = top;
    else if (top + h > st.scroll + b.h) st.scroll = top + h - b.h;
}

inline void list(Renderer2D& r, Rect b, const std::vector<ListRow>& rows, const ListState& st) {
    const Theme& s = theme();
    r.push_clip_rect(b.x, b.y, b.w, b.h);
    float y = b.y - st.scroll;
    for (size_t i = 0; i < rows.size(); ++i) {
        const ListRow& row = rows[i];
        const float h = list_row_h(row);
        if (y + h > b.y && y < b.y + b.h) {
            if (row.selected) r.draw_rect(b.x, y, b.w, h, s.card_hi[0], s.card_hi[1], s.card_hi[2], 1.f);
            else if (static_cast<int>(i) == st.hot) r.draw_rect(b.x, y, b.w, h, s.card[0], s.card[1], s.card[2], 1.f);
            if (row.selected) r.draw_rect(b.x, y, 2.f, h, s.focus[0], s.focus[1], s.focus[2], 1.f);
            const float scale = row.indent > 0 ? s.fs_label : s.fs_body;
            const float ty = y + (h - 15.f * scale) * 0.5f;
            float x = b.x + s.s5 + row.indent * s.s5;
            if (!row.icon.empty()) {
                const float* ic = row.icon_colour ? row.icon_colour : (row.selected ? s.accent : s.dim);
                r.draw_text(x, ty, row.icon.c_str(), ic[0], ic[1], ic[2], 1.f, scale);
                x += 15.f * scale + s.s2;
            }
            float right = b.x + b.w - s.s5;
            if (!row.value.empty()) {
                draw_text_r(r, right, y + (h - 15.f * s.fs_value) * 0.5f, row.value.c_str(), s.dim, 1.f, s.fs_value);
                right -= r.text_width(row.value.c_str(), s.fs_value) + s.s4;
            }
            const float* nc = row.indent > 0 && !row.selected ? s.body : s.text;
            const std::string name = fit_text(r, row.name, std::max(0.f, right - x), scale);
            r.draw_text(x, ty, name.c_str(), nc[0], nc[1], nc[2], 1.f, scale);
            const float nw = r.text_width(name.c_str(), scale);
            if (!row.detail.empty() && name == row.name && x + nw + s.s4 < right) {
                const std::string d = fit_text(r, row.detail, right - (x + nw + s.s4), s.fs_kicker);
                r.draw_text(x + nw + s.s4, y + (h - 15.f * s.fs_kicker) * 0.5f, d.c_str(), s.dim[0], s.dim[1], s.dim[2],
                            1.f, s.fs_kicker);
            }
        }
        y += h;
    }
    // A thin scroll bar when the rows don't fit.
    const float total = list_content_h(rows);
    if (total > b.h + 0.5f) {
        const float th = std::max(16.f, b.h * b.h / total), ty = b.y + (b.h - th) * (st.scroll / (total - b.h));
        r.draw_rect(b.x + b.w - 3.f, ty, 2.f, th, s.line[0], s.line[1], s.line[2], 1.f);
    }
    r.pop_clip_rect();
}

// A list's header strip: an UPPERCASE kicker at the left and one at the right (NAME … BPM), over a soft line.
inline void list_header(Renderer2D& r, Rect b, const char* left, const char* right) {
    const Theme& s = theme();
    const float ty = b.y + (b.h - 15.f * s.fs_kicker) * 0.5f;
    if (left) r.draw_text(b.x + s.s5, ty, left, s.dim[0], s.dim[1], s.dim[2], 1.f, s.fs_kicker);
    if (right) draw_text_r(r, b.x + b.w - s.s5, ty, right, s.dim, 1.f, s.fs_kicker);
    r.draw_rect(b.x, b.y + b.h - 1.f, b.w, 1.f, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.f);
}

}  // namespace hotload::ui
