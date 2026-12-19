// juce-hotload's GUI controls (ui/: the transport bar, browser, note display and chain), drawn with the GUI base
// copied from Antiphon (third_party/stl_gui): their geometry (hit-testing, scrolling, layout) and what they draw,
// offscreen. With JUCE_HOTLOAD_GALLERY=<path.png> it also draws the whole window, at 2x, to look at.
#include "ui/cards.h"
#include "gui/controls.h"
#include "ui/list.h"
#include "ui/notes.h"
#include "ui/panel.h"
#include "ui/start.h"
#include "gui/renderer_2d.h"
#include "gui/theme.h"
#include "ui/theme.h"
#include "ui/transport.h"
#include "gui/widgets.h"
#include "test_helpers.h"

#import <Cocoa/Cocoa.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace gui {
using namespace stl::gui;
using namespace hotload::ui;
}  // namespace gui

namespace {

struct Canvas {
    int w, h;
    std::vector<uint8_t> px;
    CGContextRef ctx = nullptr;
    Canvas(int w_, int h_, int scale = 1) : w(w_ * scale), h(h_ * scale), px(static_cast<size_t>(w) * h * 4) {
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        ctx = CGBitmapContextCreate(px.data(), w, h, 8, w * 4, cs, kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(cs);
        CGContextTranslateCTM(ctx, 0, h);   // y down, as a view
        CGContextScaleCTM(ctx, scale, -scale);
    }
    ~Canvas() { CGContextRelease(ctx); }
    void at(int x, int y, float out[3]) const {
        const uint8_t* p = px.data() + (static_cast<size_t>(y) * w + x) * 4;
        for (int i = 0; i < 3; ++i) out[i] = p[i] / 255.f;
    }
    bool save(const char* path) const {
        CGImageRef img = CGBitmapContextCreateImage(ctx);
        NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
        CGImageRelease(img);
        NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        return [png writeToFile:[NSString stringWithUTF8String:path] atomically:YES];
    }
};

bool near(const float* a, const float* b) {
    for (int i = 0; i < 3; ++i)
        if (std::fabs(a[i] - b[i]) > 3.f / 255.f) return false;
    return true;
}

std::vector<gui::ListRow> folders() {
    std::vector<gui::ListRow> rows = {
        { "", "Chords", "", "48" },
        { "", "Drums", "", "132", 0, true },
        { "", "Built in", "", "12", 1 },
        { "", "House", "", "40", 1 },
        { "", "Hip hop", "", "36", 1 },
        { "", "Jazz", "", "44", 1 },
        { "", "Bass", "", "20" },
        { "", "Unsorted", "", "7" },
    };
    return rows;
}

// juce-hotload's window, from the base alone (its controls page, src/panel_page.cpp, as of 2026-12-18).
void gallery(gui::Renderer2D& r, float W, float H) {
    const gui::Theme& s = gui::theme();
    r.draw_rect(0, 0, W, H, s.ground[0], s.ground[1], s.ground[2], 1.f);
    // The transport bar.
    const gui::Rect bar{ 0, 0, W, 52 };
    gui::transport_bar(r, bar);
    r.draw_text(14, 10, "MyDelay", s.text[0], s.text[1], s.text[2], 1.f, s.fs_title);
    r.draw_text(14, 30, "VST3 1.2.0 · 14 reloads", s.dim[0], s.dim[1], s.dim[2], 1.f, s.fs_kicker);
    gui::RowPacker row({ 200, 11, W - 214, 30 });
    gui::play_button(r, row.take(40), true);
    gui::readout(r, row.take(120), "TEMPO", "120.00");
    gui::text_button(r, row.take(gui::text_button_w(r, "Own tempo")), "Own tempo", false);
    gui::readout(r, row.take(96), nullptr, "3 . 2 . 1");
    gui::stepper(r, row.take(150), "TRANSPOSE", "+2", 0);
    gui::text_button(r, row.take(gui::text_button_w(r, "Vary")), "Vary", true);
    gui::text_button(r, row.take(gui::text_button_w(r, "No pattern")), "No pattern", false, false, true);
    gui::text_button(r, row.take_right(gui::text_button_w(r, "Recordings")), "Recordings");
    gui::text_button(r, row.take_right(gui::text_button_w(r, "Save last 5 min")), "Save last 5 min");
    gui::dropdown_field(r, row.take_right(130).x, 11, 130, 30, "All devices", s.line, false);
    // The browser: folders and their genres, then what is in the one chosen.
    const float side = 300, top = 52, foot = 28;
    r.draw_rect(0, top, side, H - top - foot, s.panel[0], s.panel[1], s.panel[2], 1.f);
    gui::readout(r, { 10, top + 10, side - 20, 28 }, nullptr, "");
    r.draw_text(20, top + 17, "Search patterns and MIDI files", s.dim[0], s.dim[1], s.dim[2], 1.f, s.fs_label);
    const gui::Rect cats{ 0, top + 48, 120, H - top - foot - 48 };
    gui::list(r, cats, folders(), gui::ListState{});
    r.draw_rect(120, top + 48, 1, cats.h, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.f);
    gui::list_header(r, { 121, top + 48, side - 121, 24 }, "NAME", "BPM");
    std::vector<gui::ListRow> items = {
        { "\xE2\x97\x86", "Four on the floor", "", "124" },
        { "\xE2\x96\xB6", "Deep house shuffle", "", "122", 0, true },
        { "\xE2\x99\xAA", "garage-2step.mid", "", "132" },
        { "\xE2\x99\xAA", "chicago-jack.mid", "", "126" },
        { "\xE2\x97\x86", "Half time", "", "70" },
    };
    gui::ListState st;
    st.hot = 2;
    gui::list(r, { 121, top + 72, side - 121, H - top - foot - 72 }, items, st);
    r.draw_rect(side, top, 1, H - top - foot, s.line[0], s.line[1], s.line[2], 1.f);
    // The notes going in.
    const float mx = side + 14, mw = W - side - 28;
    r.draw_text(mx, top + 12, "Deep house shuffle", s.text[0], s.text[1], s.text[2], 1.f, s.fs_body);
    gui::draw_text_r(r, mx + mw, top + 14, "Notes going in · last 8 s", s.dim, 1.f, s.fs_kicker);
    std::vector<gui::NoteRow> drums = { { 36, "36 kick" }, { 38, "38 snare" }, { 39, "39 clap" },
                                        { 42, "42 hat" },  { 46, "46 open hat" }, { 49, "49 crash" } };
    std::vector<gui::NoteHit> hits;
    for (int i = 0; i < 16; ++i) {
        hits.push_back({ 10.0 - i * 0.5, i % 4 == 0 ? 36 : 42, i % 2 ? 0.5f : 1.f, false });
        if (i % 4 == 2) hits.push_back({ 10.0 - i * 0.5, 38, 0.9f, false });
    }
    hits.push_back({ 9.7, 39, 1.f, true });
    gui::note_display(r, { mx, top + 36, mw, 170 }, drums, hits, 10.0, 8.0, 92.f);
    gui::RowPacker pads({ mx, top + 214, mw, 26 }, 4);
    r.draw_text(pads.take(90).x, top + 220, "Play a drum", s.dim[0], s.dim[1], s.dim[2], 1.f, s.fs_label);
    for (const char* p : { "kick", "snare", "clap", "hat", "open hat", "tom", "crash", "ride" })
        gui::text_button(r, pads.take(gui::text_button_w(r, p)), p);
    // The chain.
    const float cy = top + 256;
    r.draw_rect(side + 1, cy, W - side - 1, H - cy - foot, s.raised[0], s.raised[1], s.raised[2], 1.f);
    r.draw_text(mx, cy + 10, "Chain", s.text[0], s.text[1], s.text[2], 1.f, s.fs_body);
    gui::draw_text_r(r, mx + mw, cy + 12, "Effects play left to right", s.dim, 1.f, s.fs_kicker);
    std::vector<gui::PluginCard> cards(4);
    cards[0] = { "Deep house shuffle", "Notes · Drums", "Loops; choose another on the left" };
    cards[1] = { "MyDelay", "Your plugin · VST3", "Reloads on every build", gui::CardStatus::None, true, false, 0.12f,
                 { { { "Open windows" } } } };
    cards[2] = { "Valhalla Room", "Effect 1 · VST3", "On", gui::CardStatus::On, false, false, 0.31f,
                 { { { "Open" }, { "Bypass" } }, { { "\xE2\x97\x80", false }, { "\xE2\x96\xB6" }, { "\xE2\x9C\x95" } } } };
    cards[3] = { "Pro-L 2", "Effect 2 · VST3", "Bypassed", gui::CardStatus::Off, false, true, 0.f,
                 { { { "Open" }, { "Turn on" } }, { { "\xE2\x97\x80" }, { "\xE2\x96\xB6", false }, { "\xE2\x9C\x95" } } } };
    std::vector<float> widths;
    for (const auto& c : cards) widths.push_back(gui::card_w(c));
    widths.push_back(118.f);
    const auto at = gui::chain_layout({ mx, cy + 34, mw, 180 }, widths);
    for (size_t i = 0; i < cards.size(); ++i) gui::plugin_card(r, at[i], cards[i], i == 2 ? gui::CardHit{ 0, 1 } : gui::CardHit{});
    gui::add_slot(r, at[4], "+ Add effect");
    const gui::Rect out{ mx + mw - 130, cy + 34, 130, 180 };
    gui::plugin_card(r, out, { "Out", "MacBook Pro Speakers", "" });
    gui::level_meter(r, { out.x + 59, out.y + 70, 12, 100 }, -9.f);
    // The status line.
    r.draw_rect(0, H - foot, W, foot, s.region_hd[0], s.region_hd[1], s.region_hd[2], 1.f);
    r.draw_text(14, H - foot + 8, "Reloaded MyDelay (build 14) in 0.4 s", s.body[0], s.body[1], s.body[2], 1.f,
                s.fs_label);
    gui::draw_text_r(r, W - 14, H - foot + 8, "0 late blocks · MacBook Pro Speakers", s.dim, 1.f, s.fs_label);
}


// A state as the engine's /state gives it: a drum plugin with a library, two effects (one bypassed), notes coming in.
std::string sample_state(int first_note) {
    nlohmann::json lib = nlohmann::json::array();
    nlohmann::json drums = { { "name", "Drums" }, { "items", nlohmann::json::array() } };
    drums["items"].push_back({ { "id", "four-on-the-floor" }, { "name", "Four on the floor" }, { "tempo", 124 }, { "builtin", true } });
    drums["items"].push_back({ { "id", "deep-house" }, { "name", "Deep house shuffle" }, { "tempo", 122 }, { "builtin", true } });
    for (const char* g : { "House", "Hip hop", "Jazz", "Rock" })
        for (int i = 1; i <= 5; ++i)
            drums["items"].push_back({ { "id", std::string("Drums/") + g + "/Groove " + std::to_string(i) },
                                       { "name", std::string(g) + " groove " + std::to_string(i) },
                                       { "genre", g }, { "tempo", 90 + i * 7 } });
    drums["items"].push_back({ { "id", "Drums/chicago-jack" }, { "name", "chicago-jack" }, { "tempo", 126 } });
    lib.push_back({ { "name", "Bass" }, { "items", { { { "id", "Bass/Jazz/Walk" }, { "name", "Walking in F" }, { "genre", "Jazz" } } } } });
    lib.push_back({ { "name", "Chords" }, { "items", nlohmann::json::array() } });
    lib.push_back(drums);
    nlohmann::json notes = nlohmann::json::array();
    for (int i = 0; i < 12; ++i) notes.push_back({ first_note + i, i % 4 == 0 ? 36 : i % 4 == 2 ? 38 : 42, i % 2 ? 0.5 : 1.0, i == 7 });
    nlohmann::json st = {
        { "message", "Reloaded MyDelay (build 14) in 0.4 s" }, { "pattern", "House groove 3" }, { "vary", true },
        { "reloads", 14 }, { "paused", false }, { "beats", 9.5 }, { "tempo", 104.0 }, { "device", "MacBook Pro Speakers" },
        { "late", 0 }, { "library", lib }, { "playing", "Drums/House/Groove 3" }, { "transpose", 0 }, { "transposes", false },
        { "auto_tempo", true }, { "beats_per_bar", 4 }, { "level", 0.3 }, { "load", 0.12 },
        { "song", { { "name", "" }, { "channels", nlohmann::json::array() }, { "channel", 0 } } },
        { "midi", { { { "name", "Keystep" }, { "on", true } }, { { "name", "IAC Bus 1" }, { "on", true } } } },
        { "notes", notes }, { "source", "House groove 3" },
        { "plugin", { { "name", "MyDelay" }, { "format", "VST3" }, { "version", "1.2.0" }, { "instrument", false }, { "drums", true }, { "inputs", 2 } } },
        { "instrument", { { "name", "Xenokit" }, { "format", "CLAP" }, { "failed", false }, { "load", 0.08 } } },
        { "effects", { { { "name", "Valhalla Room" }, { "format", "VST3" }, { "bypassed", false }, { "failed", false }, { "load", 0.31 } },
                       { { "name", "Pro-L 2" }, { "format", "VST3" }, { "bypassed", true }, { "failed", false }, { "load", 0.0 } } } },
    };
    return st.dump();
}

}  // namespace

int main() {
    @autoreleasepool {
        hotload::ui::install_theme();
        const gui::Theme& s = gui::theme();
        gui::Renderer2D r;
        CHECK(r.init(s, 15.f));

        // --- the list ---
        const auto rows = folders();
        const gui::Rect lb{ 0, 0, 120, 100 };   // 28 + 28 + 24*4 + 28 + 28 = 208 of content, 100 shown
        gui::ListState st;
        CHECK(std::fabs(gui::list_content_h(rows) - 208.f) < 0.01f);
        CHECK(gui::list_hit(lb, rows, st, 10, 5) == 0);
        CHECK(gui::list_hit(lb, rows, st, 10, 30) == 1);
        CHECK(gui::list_hit(lb, rows, st, 10, 60) == 2);   // 56..80: the first sub-row
        CHECK(gui::list_hit(lb, rows, st, 10, 81) == 3);
        CHECK(gui::list_hit(lb, rows, st, 130, 30) == -1);   // outside
        CHECK(gui::list_scroll(lb, rows, st, -50.f) && std::fabs(st.scroll - 50.f) < 0.01f);
        CHECK(gui::list_hit(lb, rows, st, 10, 5) == 1);   // 50 down: row 1 (28..56) at the top
        CHECK(gui::list_scroll(lb, rows, st, -1000.f) && std::fabs(st.scroll - 108.f) < 0.01f);   // to the end
        CHECK(!gui::list_scroll(lb, rows, st, -10.f));   // no further
        CHECK(gui::list_scroll(lb, rows, st, 1000.f) && st.scroll == 0.f);
        gui::list_reveal(lb, rows, st, 7);
        CHECK(std::fabs(st.scroll - 108.f) < 0.01f);   // the last row's bottom at the list's bottom
        gui::list_reveal(lb, rows, st, 0);
        CHECK(st.scroll == 0.f);
        {
            Canvas c(120, 100);
            r.begin(c.ctx, 120, 100);
            gui::list(r, lb, rows, gui::ListState{});
            r.end();
            float px[3];
            c.at(0, 40, px);   // the selected row (Drums, 28..56): the focus bar at its left edge
            CHECK(near(px, s.focus));
            c.at(60, 30, px);
            CHECK(near(px, s.card_hi) || px[0] > s.card_hi[0]);   // its fill (or the name's ink)
        }

        // --- the transport bar ---
        gui::RowPacker pk({ 10, 0, 300, 30 }, 6);
        const gui::Rect a = pk.take(40), b = pk.take(100), z = pk.take_right(50);
        CHECK(a.x == 10 && b.x == 56 && z.x == 260 && z.w == 50);
        CHECK(std::fabs(pk.room() - (300 - 46 - 106 - 56)) < 0.01f);
        CHECK(pk.take(20, 10).y == 10);   // centred in the row
        {
            Canvas c(100, 40);
            r.begin(c.ctx, 100, 40);
            gui::play_button(r, { 0, 0, 40, 40 }, true);
            gui::play_button(r, { 50, 0, 40, 40 }, false);
            r.end();
            float px[3];
            c.at(3, 3, px);
            CHECK(near(px, s.accent));   // playing: filled in the accent
            c.at(53, 3, px);
            CHECK(near(px, s.card));   // paused: not
        }

        // --- the note display ---
        CHECK(gui::note_name(60) == "C4" && gui::note_name(61) == "C\xE2\x99\xAF" "4" && gui::note_name(70) == "B\xE2\x99\xAD" "4");
        CHECK(gui::note_name(21) == "A0" && gui::note_name(0) == "C-1");
        CHECK(gui::black_key(61) && !gui::black_key(64));
        const auto chrom = gui::chromatic_rows(60, 72);
        CHECK(chrom.size() == 13 && chrom[1].shaded && chrom[12].label == "C5");
        const gui::Rect nb{ 0, 0, 260, 100 };
        CHECK(std::fabs(gui::note_x(nb, 52, 10.0, 10.0, 8.0) - 252.f) < 0.01f);   // now: the right edge
        CHECK(std::fabs(gui::note_x(nb, 52, 2.0, 10.0, 8.0) - 52.f) < 0.01f);     // span ago: the labels' edge
        {
            Canvas c(260, 100);
            r.begin(c.ctx, 260, 100);
            gui::note_display(r, nb, { { 60, "C4" }, { 62, "D4" } }, { { 10.0, 62, 1.f, false }, { 6.0, 60, 1.f, true } },
                              10.0, 8.0, 52.f);
            r.end();
            float px[3];
            c.at(250, 25, px);   // D4 (the top row, 0..50) now: the pattern's colour
            CHECK(near(px, s.accent));
            c.at(152, 75, px);   // C4 four seconds ago, played live
            CHECK(near(px, s.warn));
        }

        // --- the chain ---
        const auto lay = gui::chain_layout({ 0, 0, 500, 180 }, { 156, 196, 118 }, 6, 20);
        CHECK(lay.size() == 3 && lay[0].x == -20 && lay[1].x == 142 && lay[2].x == 344);
        gui::PluginCard pc{ "Valhalla Room", "Effect 1 · VST3", "On", gui::CardStatus::On, false, false, 0.3f,
                            { { { "Open" }, { "Bypass" } }, { { "<" }, { ">" }, { "x" } } } };
        CHECK(gui::card_w(pc) == 156 && gui::card_w({ "Mine", "", "", gui::CardStatus::None, true }) == 196);
        {
            Canvas c(156, 180);
            r.begin(c.ctx, 156, 180);
            const auto parts = gui::plugin_card(r, { 0, 0, 156, 180 }, pc);
            r.end();
            CHECK(parts.buttons.size() == 2 && parts.buttons[0].size() == 2 && parts.buttons[1].size() == 3);
            CHECK(parts.buttons[1][0].y > parts.buttons[0][0].y);   // the rows in order, the last at the foot
            CHECK(std::fabs(parts.buttons[1][0].y + gui::kCardButtonH - (180 - s.s4)) < 0.01f);
            const gui::Rect bypass = parts.buttons[0][1];
            const auto h = gui::card_hit(parts, bypass.x + 2, bypass.y + 2);
            CHECK(h.row == 0 && h.button == 1);
            CHECK(gui::card_hit(parts, 5, 5).row == -1);   // the header: no button
            float px[3];
            c.at(static_cast<int>(parts.dot.x + 6), static_cast<int>(parts.dot.y + 6), px);
            CHECK(near(px, s.ok));   // on: the ok dot
        }
        CHECK(gui::meter_fraction(0.f) == 1.f && gui::meter_fraction(-60.f) == 0.f &&
              std::fabs(gui::meter_fraction(-30.f) - 0.5f) < 1e-6f && gui::meter_fraction(-90.f) == 0.f);
        {
            Canvas c(12, 100);
            r.begin(c.ctx, 12, 100);
            gui::level_meter(r, { 0, 0, 12, 100 }, -3.f);   // warn: 95% full
            r.end();
            float px[3];
            c.at(6, 95, px);
            CHECK(near(px, s.warn));
            c.at(6, 2, px);
            CHECK(near(px, s.recess));
        }


        // --- the whole panel, from a state ---
        {
            hotload::ui::Panel panel;
            std::vector<std::string> sent;
            panel.command = [&](const std::string& c) { sent.push_back(c); };
            CHECK(panel.set_state(sample_state(1)));
            CHECK(!panel.set_state(sample_state(1)));   // the same: nothing to draw again
            CHECK(panel.set_state(sample_state(3)));    // two notes more
            CHECK(panel.title() == "MyDelay in juce-hotload");
            CHECK(panel.drop_into() == "");             // before the first draw nothing is chosen
            Canvas c(1240, 800, 2);
            r.begin(c.ctx, 1240, 800);
            panel.draw(r, 1240, 800);
            r.end();
            CHECK(panel.drop_into() == "Drums/House");   // the folder and genre of what is playing
            const auto mids = panel.midi_choices();
            CHECK(mids.size() == 4 && mids[0].chosen && mids[0].command == "midi all" && mids[3].command == "midi off");
            CHECK(panel.plugin_command(false, "/p/X.vst3") == "add 3 /p/X.vst3");
            // Pressing the pause button (the first in the bar after the name) sends pause.
            gui::PointerEvent e;
            e.x = 14 + 160 + 14 + 20;
            e.y = 26;
            CHECK(panel.pointer_down(e) && !sent.empty() && sent.back() == "pause");
            // Space does the same.
            gui::KeyEvent k;
            k.key = gui::Key::Space;
            CHECK(panel.key_down(k) && sent.back() == "pause");
            // Choosing another folder clears the genre: files then go in the folder itself.
            e.x = 20;
            e.y = panel.search_rect().y + 38 + 6;   // the first folder, Bass
            CHECK(panel.pointer_down(e) && panel.drop_into() == "Bass");

            // The Plugins side: effects by category, a double-click adds one, Return the next, a drag places one.
            const nlohmann::json plugs = {
                { "scanning", false }, { "left", 0 },
                { "plugins", {
                    { { "path", "/p/Alpha Verb.vst3" }, { "format", "VST3" }, { "name", "Alpha Verb" }, { "vendor", "A" }, { "kind", "effect" }, { "category", "Reverb" } },
                    { { "path", "/p/Beta Delay.clap" }, { "format", "CLAP" }, { "name", "Beta Delay" }, { "vendor", "B" }, { "kind", "effect" }, { "category", "Delay" } },
                    { { "path", "/p/Beta Delay.vst3" }, { "format", "VST3" }, { "name", "Beta Delay" }, { "vendor", "B" }, { "kind", "effect" }, { "category", "Other" } },
                    { { "path", "/p/Gamma.vst3" }, { "format", "VST3" }, { "name", "Gamma" }, { "vendor", "" }, { "kind", "unknown" }, { "category", "Other" } },
                    { { "path", "/p/Synth.vst3" }, { "format", "VST3" }, { "name", "Synth" }, { "vendor", "S" }, { "kind", "instrument" }, { "category", "Synth" } },
                    { { "path", "/p/Synth.vst3" }, { "id", "FX01" }, { "format", "VST3" }, { "name", "Synth FX" }, { "vendor", "S" }, { "kind", "effect" }, { "category", "Other" } } } } };
            panel.set_plugins(plugs.dump());
            CHECK(!panel.plugins_scanning());
            nlohmann::json saved;
            panel.save_prefs = [&](const nlohmann::json& j) { saved = j; };
            auto redraw = [&] {
                r.begin(c.ctx, 1240, 800);
                panel.draw(r, 1240, 800);
                r.end();
            };
            redraw();
            e.x = 213;
            e.y = 52 + 24;   // the Plugins switch, beside Library
            CHECK(panel.pointer_down(e) && panel.plugins_side());
            CHECK(panel.search_placeholder() == "Search effects");
            redraw();
            const float first = panel.search_rect().y + 28 + 8 + 32 + 14;   // under Effects | Instruments
            e.x = 129 + 20;
            e.y = first;
            e.clicks = 2;
            CHECK(panel.pointer_down(e) && sent.back() == "add 3 /p/Alpha Verb.vst3");
            redraw();
            gui::KeyEvent kd;
            kd.key = gui::Key::Down;
            CHECK(panel.key_down(kd));
            kd.key = gui::Key::Return;
            CHECK(panel.key_down(kd) && sent.back() == "add 3 /p/Beta Delay.vst3");   // the VST3 of the two
            CHECK(saved["recent"].size() == 2 && saved["recent"][0] == "/p/Beta Delay.vst3");
            redraw();
            // Dragged to the chain's left end: first in the chain.
            e.clicks = 1;
            e.y = first + 56;   // Gamma, not read yet: with the effects
            CHECK(panel.pointer_down(e));
            gui::PointerEvent m = e;
            m.x = 320;
            m.y = 650;
            CHECK(panel.pointer_drag(m));
            CHECK(panel.pointer_up(m) && sent.back() == "add 1 /p/Gamma.vst3");
            // One plugin of a bundle that holds several: added with its ID.
            e.y = first + 84;   // Synth FX, after Gamma
            e.clicks = 2;
            CHECK(panel.pointer_down(e) && sent.back() == "add 3 /p/Synth.vst3 --id FX01");
            e.clicks = 1;
            // Instruments, to play into the effect.
            e.x = 213;
            e.y = panel.search_rect().y + 28 + 8 + 12;
            CHECK(panel.pointer_down(e) && panel.search_placeholder() == "Search instruments");
            redraw();
            e.x = 129 + 20;
            e.y = first;
            e.clicks = 2;
            CHECK(panel.pointer_down(e) && sent.back() == "instrument /p/Synth.vst3");
            e.clicks = 1;
            if (const char* path = std::getenv("JUCE_HOTLOAD_PANEL_PLUGINS")) {
                e.x = 213;
                e.y = panel.search_rect().y + 28 + 8 + 12;
                hotload::ui::Panel shown;
                shown.set_state(sample_state(1));
                shown.set_plugins(plugs.dump());
                shown.set_prefs({ { "starred", { "/p/Beta Delay.vst3" } }, { "recent", { "/p/Alpha Verb.vst3" } } });
                Canvas c3(1240, 800, 2);
                r.begin(c3.ctx, 1240, 800);
                shown.draw(r, 1240, 800);
                r.end();
                gui::PointerEvent pe;
                pe.x = 213;
                pe.y = 52 + 24;
                shown.pointer_down(pe);
                r.begin(c3.ctx, 1240, 800);
                shown.draw(r, 1240, 800);
                r.end();
                pe.x = 20;
                pe.y = shown.search_rect().y + 28 + 8 + 32 + 14 + 28 * 5;   // Everything, the sixth category
                shown.pointer_down(pe);
                pe.x = 129 + 20;
                pe.y = shown.search_rect().y + 28 + 8 + 32 + 14 + 28;   // Beta Delay
                shown.pointer_down(pe);
                r.begin(c3.ctx, 1240, 800);
                shown.draw(r, 1240, 800);
                r.end();
                CHECK(c3.save(path));
            }
            if (const char* path = std::getenv("JUCE_HOTLOAD_PANEL")) {
                Canvas c2(1240, 800, 2);
                r.begin(c2.ctx, 1240, 800);
                hotload::ui::Panel shown;
                shown.set_state(sample_state(1));
                shown.set_state(sample_state(5));
                shown.draw(r, 1240, 800);
                r.end();
                CHECK(c2.save(path));
            }
        }

        // --- the start page ---
        {
            hotload::ui::StartPage start;
            int opened = 0;
            std::string played, plugin;
            start.open = [&] { ++opened; };
            start.play = [&](const std::string& path, const std::string& p) { played = path, plugin = p; };
            hotload::ui::StartPage::Page pg;
            pg.title = "What shall we play?";
            pg.about = "Open your plugin project's folder (built once with CMake), or a built .vst3 or .clap. It plays, "
                       "and every new build is swapped in while it does.";
            pg.message = "CMake Error at CMakeLists.txt:12 (add_subdirectory):\n  The source directory\n\n    /x/JUCE\n\n"
                         "  does not contain a CMakeLists.txt file.";
            pg.recent = { { "xenokit", "~/Developer", "/Users/x/Developer/xenokit" },
                          { "MyDelay", "~/Developer/plugins", "/Users/x/Developer/plugins/MyDelay" } };
            start.show(pg);
            Canvas c(900, 760, 2);
            auto redraw = [&] {
                r.begin(c.ctx, 900, 760);
                start.draw(r, 900, 760);
                r.end();
            };
            redraw();
            // The column is 640 wide, in the middle; Open… is the first button, under the message.
            gui::PointerEvent e;
            e.x = 450;
            e.y = 300;
            int y = 0;
            for (int at = 100; at < 760 && !opened; at += 4) {   // find Open… by clicking down the column
                e.y = at;
                if (start.pointer_down(e)) y = at;
            }
            CHECK(opened == 1 && played.empty());
            for (int at = y + 60; at < 760 && played.empty(); at += 4) {   // past Open…, 46 high
                e.y = at;
                start.pointer_down(e);
            }
            CHECK(played == "/Users/x/Developer/xenokit" && plugin.empty());
            // The keyboard: Down goes to Open…, then to the projects; Return chooses.
            played.clear();
            gui::KeyEvent k;
            k.key = gui::Key::Down;
            CHECK(start.key_down(k) && start.key_down(k) && start.key_down(k));
            k.key = gui::Key::Return;
            CHECK(start.key_down(k) && played == "/Users/x/Developer/plugins/MyDelay");
            // A project that makes several: its plugins first, each played with its name.
            hotload::ui::StartPage::Page several;
            several.title = "Which plugin?";
            several.choices = { "Synth", "Delay" };
            several.path = "/p/proj";
            start.show(several);
            redraw();
            k.key = gui::Key::Down;
            start.key_down(k);
            start.key_down(k);
            k.key = gui::Key::Return;
            CHECK(start.key_down(k) && played == "/p/proj" && plugin == "Delay");
            // Return with nothing chosen opens, as the yellow button.
            start.show(several);
            redraw();
            CHECK(start.key_down(k) && opened == 2);
            if (const char* path = std::getenv("JUCE_HOTLOAD_START")) {
                start.show(pg);
                redraw();
                CHECK(c.save(path));
            }
        }

        // --- the gallery ---
        Canvas g(1280, 760, 2);
        r.begin(g.ctx, 1280, 760);
        r.set_face(gui::Renderer2D::Face::Sans);   // juce-hotload's running text; numbers in the mono
        gallery(r, 1280, 760);
        r.end();
        if (const char* path = std::getenv("JUCE_HOTLOAD_GALLERY")) CHECK(g.save(path));
    }
    return cp::test::summary("test_gui_controls");
}
