#pragma once
// The GUI base's theme (see gui/README.md): every colour, the spacing scale, the type ramp, the radii and the faces a
// view draws with. A theme is a value: an app makes one and installs it with set_theme() at start-up, before any
// window is built (no live switching). Nothing in gui/ draws with a literal colour (test_gui_base); the colours here
// are the only ones.
#include <string>

namespace stl::gui {

// A face: a font's name (as the system knows it, e.g. "JetBrains Mono"), and optionally a file the app bundles
// (resolved by the app; the name is then the face inside it). Empty name and file: the system font.
struct Face {
    std::string name;
    std::string file;
};

struct Theme {
    // --- neutrals ---
    float ground[3] = { 0.110f, 0.110f, 0.110f };      // the window's ground
    float raised[3] = { 0.150f, 0.150f, 0.150f };      // a bounded zone's interior
    float panel[3] = { 0.130f, 0.130f, 0.130f };       // side panel, menus, docks
    float region_hd[3] = { 0.180f, 0.180f, 0.180f };   // a zone's header strip
    float card[3] = { 0.180f, 0.180f, 0.180f };        // a card's body
    float card_hi[3] = { 0.160f, 0.190f, 0.240f };     // selected / hover fill (the focus colour's tint)
    float recess[3] = { 0.120f, 0.120f, 0.120f };      // inset wells (inputs, sliders)
    float line[3] = { 0.260f, 0.260f, 0.260f };        // a 1px frame
    float line_soft[3] = { 0.200f, 0.200f, 0.200f };   // internal dividers
    float text[3] = { 0.920f, 0.920f, 0.920f };        // primary
    float body[3] = { 0.750f, 0.750f, 0.750f };        // secondary
    float dim[3] = { 0.550f, 0.550f, 0.550f };         // labels, hints
    // --- roles ---
    float accent[3] = { 0.900f, 0.600f, 0.200f };   // the app's one accent: what asks for attention
    float focus[3] = { 0.300f, 0.550f, 0.900f };    // selection, focus, the user's choice
    float ok[3] = { 0.450f, 0.750f, 0.500f };       // ready, saved, fine
    float warn[3] = { 0.950f, 0.780f, 0.300f };     // off, bypassed, waiting
    float error[3] = { 0.900f, 0.300f, 0.300f };    // failed, recording, clipping
    float on_fill[3] = { 0.050f, 0.050f, 0.050f };  // text on a filled accent / focus button
    // --- categorical colours (to tell things apart: lanes, tracks, kinds) ---
    float categorical[6][3] = {
        { 0.450f, 0.620f, 0.540f }, { 0.680f, 0.500f, 0.650f }, { 0.500f, 0.590f, 0.750f },
        { 0.600f, 0.640f, 0.420f }, { 0.700f, 0.600f, 0.450f }, { 0.560f, 0.540f, 0.620f },
    };
    // --- content: a note display and a waveform ---
    float note[3] = { 0.560f, 0.540f, 0.620f };         // a note body
    float note_sel[3] = { 0.300f, 0.550f, 0.900f };     // a selected note
    float note_ghost[3] = { 0.230f, 0.250f, 0.290f };   // reference notes from elsewhere
    float roll_scale[3] = { 0.920f, 0.920f, 0.920f };   // in-scale pitch rows
    float roll_head[3] = { 0.920f, 0.920f, 0.920f };    // the playhead
    float wave[3] = { 0.750f, 0.750f, 0.750f };         // a waveform's peaks inside its window
    float wave_out[3] = { 0.230f, 0.250f, 0.290f };     // and outside it
    // --- spacing scale (logical px) ---
    float s1 = 2.f, s2 = 4.f, s3 = 6.f, s4 = 8.f, s5 = 12.f, s6 = 16.f, s7 = 24.f;
    // --- type ramp (scale factor on the 15px base font) ---
    float fs_kicker = 0.66f;   // UPPERCASE region/section labels
    float fs_value = 0.70f;    // numeric read-outs
    float fs_label = 0.76f;    // control labels
    float fs_body = 0.88f;     // names / body
    float fs_title = 1.02f;    // panel titles
    float fs_brand = 1.18f;    // a wordmark
    // --- radii / bars ---
    float radius = 0.f, radius_lg = 0.f, accent_bar = 3.f;
    float panel_hd_h = 22.f;   // region header strip height
    // --- faces: mono for labels, values and headings; sans for running text; sans_semibold for what is bold ---
    Face mono, sans, sans_semibold;
};

// The current theme: the one set_theme() installed, else the base's plain default.
inline Theme& current_theme_() {
    static Theme t;
    return t;
}
inline const Theme& theme() { return current_theme_(); }
// Install a theme. At start-up only, before any window is built: views read the theme as they draw, and an app may
// keep values derived from it.
inline void set_theme(const Theme& t) { current_theme_() = t; }

}  // namespace stl::gui
