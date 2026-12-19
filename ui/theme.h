#pragma once
// juce-hotload's look in the GUI base's terms: the colours of the controls page (src/panel_page.cpp's CSS), the
// system's own fonts, 4px corners. Install it once at start-up, before any view is built: install_theme().
#include "gui/theme.h"

#include <cstdint>

namespace hotload::ui {

namespace detail {
inline void hex(float out[3], uint32_t rgb) {
    out[0] = ((rgb >> 16) & 0xff) / 255.f;
    out[1] = ((rgb >> 8) & 0xff) / 255.f;
    out[2] = (rgb & 0xff) / 255.f;
}
}  // namespace detail

inline stl::gui::Theme make_theme() {
    using detail::hex;
    stl::gui::Theme t;
    hex(t.ground, 0x1c1d20);      // --bg
    hex(t.raised, 0x202125);      // --panel
    hex(t.panel, 0x222327);       // --side
    hex(t.region_hd, 0x26282c);   // --bar
    hex(t.card, 0x2a2c31);        // --box
    hex(t.card_hi, 0x3a3d42);     // --sel
    hex(t.recess, 0x15161a);      // --well
    hex(t.line, 0x3a3d42);        // --line
    hex(t.line_soft, 0x2f3236);   // the dividers
    hex(t.text, 0xe6e7e9);        // --ink
    hex(t.body, 0xa3a7ad);        // --dim
    hex(t.dim, 0x8f949a);         // counts, tempos, genre names
    hex(t.accent, 0xffd43b);      // --mine: what is yours, what is playing
    hex(t.focus, 0x6aa8ff);       // the focus ring
    hex(t.ok, 0x6cc07a);          // --ok
    hex(t.warn, 0xff8a5c);        // --live: notes played live
    hex(t.error, 0xe5604d);       // --bad
    hex(t.on_fill, 0x141414);     // text on the accent
    hex(t.note, 0xffd43b);
    hex(t.note_sel, 0xff8a5c);
    hex(t.roll_head, 0xe6e7e9);
    t.radius = 4.f;
    t.radius_lg = 4.f;
    // The system's fonts, as the page uses (-apple-system, ui-monospace). An empty mono is the user's fixed-pitch
    // font; the sans needs a name, or sans text would draw in the mono.
    t.sans = { "Helvetica Neue", "" };
    t.sans_semibold = { "HelveticaNeue-Medium", "" };
    return t;
}

inline void install_theme() { stl::gui::set_theme(make_theme()); }

}  // namespace hotload::ui
