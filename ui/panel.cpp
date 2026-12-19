// juce-hotload's controls, drawn natively (ui/panel.h). Each part follows the web page's code for it
// (src/panel_page.cpp), so the two show the same things from the same state.
#include "ui/panel.h"

#include "gui/controls.h"
#include "gui/widgets.h"
#include "ui/cards.h"
#include "ui/transport.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace hotload::ui {

using nlohmann::json;
using stl::gui::Renderer2D;

namespace {

// ---- the state as the page reads it: a missing field is null, and null, false, 0 and "" are false ----
const json& at(const json& j, const char* k) {
    static const json none;
    if (!j.is_object()) return none;
    const auto it = j.find(k);
    return it == j.end() ? none : *it;
}
bool truthy(const json& j) {
    if (j.is_null()) return false;
    if (j.is_boolean()) return j.get<bool>();
    if (j.is_number()) return j.get<double>() != 0.0;
    if (j.is_string()) return !j.get_ref<const std::string&>().empty();
    return true;
}
double num(const json& j, double otherwise = 0.0) { return j.is_number() ? j.get<double>() : otherwise; }
std::string fmt_num(double v) {
    char b[32];
    if (std::fabs(v - std::round(v)) < 1e-9) std::snprintf(b, sizeof b, "%.0f", v);
    else std::snprintf(b, sizeof b, "%g", v);
    return b;
}
std::string str(const json& j) {
    if (j.is_string()) return j.get<std::string>();
    if (j.is_number()) return fmt_num(j.get<double>());
    return {};
}
std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool contains(const std::string& hay, const std::string& needle) { return lower(hay).find(needle) != std::string::npos; }

const char* const kPlayMark = "\xE2\x96\xB6";   // ▶
const char* const kBuiltin = "\xE2\x97\x86";    // ◆
const char* const kFile = "\xE2\x99\xAA";       // ♪
const char* const kOther = "\xC2\xB7";          // · (a genre key: files outside any genre)
const char* const kDot = " \xC2\xB7 ";          // " · "
const char* const kMinus = "\xE2\x88\x92";      // −

// The drum names the page uses, by key.
const std::map<int, std::string>& drum_names() {
    static const std::map<int, std::string> m = { { 36, "kick" }, { 38, "snare" },    { 39, "clap" },  { 42, "hat" },
                                                  { 45, "tom" },  { 46, "open hat" }, { 49, "crash" }, { 51, "ride" } };
    return m;
}
const int kKeys[] = { 48, 55, 60, 62, 64, 65, 67, 69, 71, 72 };   // the note pads

std::string genre_of(const json& x) {
    const std::string g = str(at(x, "genre"));
    return !g.empty() ? g : truthy(at(x, "builtin")) ? kBuiltin : kOther;
}
std::string genre_name(const std::string& k) { return k == kBuiltin ? "Built in" : k == kOther ? "Other" : k; }
// A folder's genres, built-ins first and "Other" last; none when none of its files is in one.
std::vector<std::string> genres(const json& g) {
    std::vector<std::string> out;
    bool any = false;
    for (const json& x : at(g, "items")) {
        any |= truthy(at(x, "genre"));
        const std::string k = genre_of(x);
        if (std::find(out.begin(), out.end(), k) == out.end()) out.push_back(k);
    }
    if (!any) return {};
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        auto rank = [](const std::string& k) { return k == kBuiltin ? 0 : k == kOther ? 2 : 1; };
        return rank(a) != rank(b) ? rank(a) < rank(b) : a < b;
    });
    return out;
}
bool has_item(const json& g, const std::string& id) {
    for (const json& x : at(g, "items"))
        if (str(at(x, "id")) == id) return true;
    return false;
}

void text(Renderer2D& r, float x, float y, const std::string& t, const float* c, float scale) {
    r.draw_text(x, y, t.c_str(), c[0], c[1], c[2], 1.f, scale);
}

}  // namespace

// ---- the state ------------------------------------------------------------------------------------------------------

double Panel::now() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool Panel::set_state(const std::string& json_text) {
    const bool was_lost = lost_;
    lost_ = false;
    if (json_text == last_text_ && !was_lost) return false;
    json j = json::parse(json_text, nullptr, false);
    if (!j.is_object()) return false;
    last_text_ = json_text;
    S_ = std::move(j);
    if (was_lost) last_seq_ = -1;
    // The notes that are new since last time, timed by when they arrived (as the page does).
    const json& ns = at(S_, "notes");
    const double t = now();
    if (last_seq_ < 0) last_seq_ = ns.is_array() && !ns.empty() && ns.back().is_array() ? num(ns.back()[0]) : 0.0;
    if (ns.is_array())
        for (const json& n : ns) {
            if (!n.is_array() || n.size() < 4 || num(n[0]) <= last_seq_) continue;
            last_seq_ = num(n[0]);
            notes_.push_back({ t, static_cast<int>(num(n[1])), static_cast<float>(num(n[2], 1.0)), truthy(n[3]) });
        }
    return true;
}

bool Panel::set_lost() {
    if (lost_) return false;
    lost_ = true;
    return true;
}

void Panel::set_search(const std::string& q) {
    if (q == q_) return;
    q_ = q;
    items_.scroll = 0.f;
}

void Panel::say(const std::string& note) {
    note_ = note;
    note_t_ = now();
}

std::string Panel::drop_into() const {
    if (tab_.empty() || !q_.empty() || tab_ == "Checks" || tab_ == "Unsorted") return {};
    return tab_ + (!genre_.empty() && genre_ != kBuiltin && genre_ != kOther ? "/" + genre_ : "");
}

std::string Panel::title() const {
    const std::string name = str(at(at(S_, "plugin"), "name"));
    return name.empty() ? "juce-hotload" : name + " in juce-hotload";
}

std::vector<Panel::Choice> Panel::midi_choices() const {
    const json& d = at(S_, "midi");
    size_t n = d.is_array() ? d.size() : 0, on = 0, only = 0;
    for (size_t i = 0; i < n; ++i)
        if (truthy(at(d[i], "on"))) ++on, only = i;
    std::vector<Choice> out;
    out.push_back({ n ? "All devices" : "None found", "midi all", on == n });
    for (size_t i = 0; i < n; ++i)
        out.push_back({ str(at(d[i], "name")), "midi " + std::to_string(i + 1), on == 1 && only == i && on != n });
    out.push_back({ "None", "midi off", on == 0 && n > 0 });
    return out;
}

std::string Panel::plugin_command(bool instrument, const std::string& path) const {
    if (instrument) return "instrument " + path;
    const json& fx = at(S_, "effects");
    return "add " + std::to_string((fx.is_array() ? fx.size() : 0) + 1) + " " + path;
}

bool Panel::drums() const {
    const json& p = at(S_, "plugin");
    return truthy(at(p, "drums")) || (truthy(p) && !truthy(at(p, "instrument")) && !truthy(at(S_, "instrument")));
}

// ---- input ----------------------------------------------------------------------------------------------------------

void Panel::add(Rect r, std::string key, std::function<void()> act) {
    hits_.push_back({ r, std::move(key), std::move(act) });
}

std::string Panel::key_at(float x, float y) const {
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it)
        if (stl::gui::hit(it->r, x, y)) return it->key;
    return {};
}

bool Panel::pointer_down(const stl::gui::PointerEvent& e) {
    if (e.button != stl::gui::Button::Left) return false;
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it)
        if (stl::gui::hit(it->r, e.x, e.y)) {
            if (it->act) {
                const auto act = it->act;   // it may redraw (and so rebuild hits_)
                act();
            }
            return true;
        }
    return false;
}

bool Panel::pointer_move(const stl::gui::PointerEvent& e) {
    mx_ = e.x;
    my_ = e.y;
    std::string k = key_at(e.x, e.y);
    if (k == hover_) return false;
    hover_ = std::move(k);
    return true;
}

bool Panel::pointer_exit() {
    mx_ = my_ = -1.f;
    if (hover_.empty()) return false;
    hover_.clear();
    return true;
}

bool Panel::scroll(const stl::gui::ScrollEvent& e) {
    if (stl::gui::hit(cats_r_, e.x, e.y)) return list_scroll(cats_r_, cat_rows_, cats_, e.dy);
    if (stl::gui::hit(items_r_, e.x, e.y)) return list_scroll(items_r_, item_rows_, items_, e.dy);
    if (stl::gui::hit(chain_r_, e.x, e.y)) {
        const float d = std::fabs(e.dx) > std::fabs(e.dy) ? e.dx : e.dy;
        const float most = std::max(0.f, chain_content_ - chain_r_.w);
        const float s = std::clamp(chain_scroll_ - d, 0.f, most);
        if (s == chain_scroll_) return false;
        chain_scroll_ = s;
        return true;
    }
    return false;
}

bool Panel::key_down(const stl::gui::KeyEvent& e) {
    if (e.key == stl::gui::Key::Space && !e.repeat && !e.mods.cmd && command) {
        command(truthy(at(S_, "paused")) ? "play" : "pause");
        return true;
    }
    return false;
}

stl::gui::Cursor Panel::cursor() const {
    return hover_.empty() ? stl::gui::Cursor::Arrow : stl::gui::Cursor::Hand;
}

bool Panel::animating() const { return !notes_.empty() || now() - note_t_ < 8.0; }

// ---- drawing --------------------------------------------------------------------------------------------------------

void Panel::draw(Renderer2D& r, float w, float h) {
    const stl::gui::Theme& s = stl::gui::theme();
    hits_.clear();
    r.set_face(Renderer2D::Face::Sans);
    r.draw_rect(0, 0, w, h, s.ground[0], s.ground[1], s.ground[2], 1.f);
    // The status line's height first: a long message (a build that failed) takes several lines.
    const std::string said = lost_ ? "juce-hotload has stopped. Start it again to continue."
                             : now() - note_t_ < 8.0 ? note_
                                                     : str(at(S_, "message"));
    const auto lines = r.wrap_text(said.c_str(), std::max(200.f, w * 0.62f), s.fs_label);
    const float lh = 15.f * s.fs_label * 1.35f;
    const float foot = std::max(28.f, std::min<size_t>(lines.size(), 6) * lh + 12.f);
    draw_bar(r, w);
    draw_browser(r, bar_h_, h - foot);
    const float chain_h = 230.f;
    const float main_x = kSide + 1.f;
    draw_notes(r, { main_x, bar_h_, w - main_x, std::max(0.f, h - foot - chain_h - bar_h_) });
    draw_chain(r, { main_x, h - foot - chain_h, w - main_x, chain_h });
    draw_footer(r, w, h, foot);
    if (mx_ >= 0.f) hover_ = key_at(mx_, my_);
}

void Panel::draw_bar(Renderer2D& r, float w) {
    const stl::gui::Theme& s = stl::gui::theme();
    const json& p = at(S_, "plugin");
    const bool paused = truthy(at(S_, "paused"));
    // The two groups' widths, to know whether they fit in one row.
    const char* const own = "Own tempo";
    const char* const vary = "Vary";
    const char* const none = "No pattern";
    const char* const save = "Save last 5 min";
    const char* const recs = "Recordings";
    const float mid_w = 40 + 112 + text_button_w(r, own) + 92 + 62 + 84 + text_button_w(r, vary) + text_button_w(r, none) +
                        6 * 6;
    const float title_w = 160.f;
    // The "MIDI IN" label goes first when there isn't room, then the right-hand group takes a second row.
    float right_w = 52 + 140 + text_button_w(r, save) + text_button_w(r, recs) + 3 * 6;
    const bool label = 14 + title_w + 14 + mid_w + 16 + right_w + 14 <= w;
    if (!label) right_w -= 52 + 6;
    const bool two_rows = 14 + title_w + 14 + mid_w + 16 + right_w + 14 > w;
    bar_h_ = two_rows ? 92.f : kBarMin;
    transport_bar(r, { 0, 0, w, bar_h_ });

    // The plugin's name, and what it is.
    {
        const std::string name = str(at(p, "name"));
        text(r, 14, 9, fit_text(r, name.empty() ? "Waiting for the plugin" : name, title_w, s.fs_title), s.text,
             s.fs_title);
        if (truthy(p)) {
            const int reloads = static_cast<int>(num(at(S_, "reloads")));
            const std::string info = str(at(p, "format")) + " " + str(at(p, "version")) + kDot +
                                     std::to_string(reloads) + (reloads == 1 ? " reload" : " reloads");
            text(r, 14, 30, fit_text(r, info, title_w, s.fs_kicker * 1.1f), s.body, s.fs_kicker * 1.1f);
        }
    }

    // The transport: play or pause, tempo, own tempo, where in the bar, transpose, vary, no pattern.
    RowPacker row({ 14 + title_w + 14, 11, two_rows ? w - title_w - 42 : w - title_w - 42 - right_w - 16, 30 });
    const Rect pr = row.take(40);
    play_button(r, pr, !paused, hot("play"));
    add(pr, "play", [this, paused] { if (command) command(paused ? "play" : "pause"); });

    const double tempo = num(at(S_, "tempo"));
    char tb[32] = "";
    if (tempo > 0) std::snprintf(tb, sizeof tb, "%.2f", tempo);
    const Rect tr = row.take(112);
    readout(r, tr, "TEMPO", tb, hot("tempo"));
    add(tr, "tempo", [this, tr, t = std::string(tb)] { if (edit_tempo) edit_tempo(tr, t); });

    const Rect ar = row.take(text_button_w(r, own));
    text_button(r, ar, own, truthy(at(S_, "auto_tempo")), hot("auto"));
    add(ar, "auto", [this] { if (command) command("tempo auto"); });

    std::string pos = "\xE2\x80\x93";   // –
    if (tempo > 0) {
        const double per = num(at(S_, "beats_per_bar"), 4.0) > 0 ? num(at(S_, "beats_per_bar"), 4.0) : 4.0;
        const double bt = num(at(S_, "beats"));
        char b[48];
        std::snprintf(b, sizeof b, "%d . %d . %d", static_cast<int>(std::floor(bt / per)) + 1,
                      static_cast<int>(std::floor(std::fmod(bt, per))) + 1,
                      static_cast<int>(std::floor(std::fmod(bt, 1.0) * 4)) + 1);
        pos = b;
    }
    readout(r, row.take(92), nullptr, pos.c_str());

    const bool transposes = truthy(at(S_, "transposes"));
    const int t = static_cast<int>(num(at(S_, "transpose")));
    const std::string tv = t > 0 ? "+" + std::to_string(t) : t < 0 ? std::string(kMinus) + std::to_string(-t) : "0";
    const Rect tl = row.take(56);
    text(r, tl.x + 2, tl.y + (tl.h - 15.f * s.fs_kicker) * 0.5f, "TRANSPOSE", s.dim, s.fs_kicker);
    const Rect sr = row.take(84);
    {
        MonoText mono(r);
        stl::gui::stepper(r, sr, nullptr, tv.c_str(), hot("tr-") ? -1 : hot("tr+") ? 1 : 0,
                          transposes ? nullptr : s.dim);
    }
    if (transposes) {
        add({ sr.x, sr.y, sr.h, sr.h }, "tr-", [this, t] { if (command) command("transpose " + std::to_string(std::max(-24, t - 1))); });
        add({ sr.x + sr.w - sr.h, sr.y, sr.h, sr.h }, "tr+",
            [this, t] { if (command) command("transpose " + std::to_string(std::min(24, t + 1))); });
    }

    const Rect vr = row.take(text_button_w(r, vary));
    text_button(r, vr, vary, truthy(at(S_, "vary")), hot("vary"));
    add(vr, "vary", [this] { if (command) command("vary"); });
    const Rect nr = row.take(text_button_w(r, none));
    text_button(r, nr, none, str(at(S_, "pattern")) == "none", hot("none"));
    add(nr, "none", [this] { if (command) command("groove none"); });

    // MIDI in, saving what was heard, and the recordings.
    RowPacker right(two_rows ? Rect{ 14, 51, w - 28, 30 } : Rect{ w - 14 - right_w, 11, right_w, 30 });
    const Rect rr = right.take_right(text_button_w(r, recs));
    text_button(r, rr, recs, false, hot("recs"));
    add(rr, "recs", [this] { if (command) command("recordings"); });
    const Rect vr2 = right.take_right(text_button_w(r, save));
    text_button(r, vr2, save, false, hot("save"));
    add(vr2, "save", [this] { if (command) command("save"); });
    const Rect mr = right.take_right(140);
    std::string chosen = "None";
    for (const auto& c : midi_choices())
        if (c.chosen) chosen = c.label;
    stl::gui::dropdown_field(r, mr.x, mr.y, mr.w, mr.h, chosen.c_str(), s.line, hot("midi"));
    add(mr, "midi", [this, mr] { if (midi_menu) midi_menu(mr); });
    if (label || two_rows) {
        const Rect ml = right.take_right(52);
        text(r, ml.x, ml.y + (ml.h - 15.f * s.fs_kicker) * 0.5f, "MIDI IN", s.dim, s.fs_kicker);
    }
}

void Panel::draw_browser(Renderer2D& r, float top, float bottom) {
    const stl::gui::Theme& s = stl::gui::theme();
    r.draw_rect(0, top, kSide, bottom - top, s.panel[0], s.panel[1], s.panel[2], 1.f);
    r.draw_rect(kSide, top, 1, bottom - top, s.line[0], s.line[1], s.line[2], 1.f);
    // The search field is the window's (search_rect()); its well is drawn here.
    const Rect q = search_rect();
    stl::gui::recess(r, q, true);

    const json& L = at(S_, "library");
    const std::string playing = str(at(S_, "playing"));
    // The folder shown: the one chosen, else the one playing, else drums or chords by what the plugin is.
    if (tab_.empty() && L.is_array()) {
        for (const json& g : L)
            if (has_item(g, playing)) {
                tab_ = str(at(g, "name"));
                for (const json& x : at(g, "items"))
                    if (str(at(x, "id")) == playing) genre_ = str(at(x, "genre"));
            }
        if (tab_.empty() && truthy(at(S_, "plugin"))) tab_ = drums() ? "Drums" : "Chords";
    }
    const json* G = nullptr;
    if (L.is_array()) {
        for (const json& g : L)
            if (str(at(g, "name")) == tab_) G = &g;
        if (!G && !L.empty()) G = &L[0];
    }
    const std::vector<std::string> gs = G ? genres(*G) : std::vector<std::string>{};
    if (!genre_.empty() && std::find(gs.begin(), gs.end(), genre_) == gs.end()) genre_.clear();
    const std::string ql = lower(q_);

    // The foot: where dropped files go, and two buttons.
    const float foot_h = 86.f;
    const float foot_y = bottom - foot_h;
    r.draw_rect(0, foot_y, kSide, 1, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.f);
    const std::string into = drop_into();
    const std::string hint = std::string(kBuiltin) + " built in" + kDot + kFile + " MIDI file. Files dropped here go in " +
                             (into.empty() ? "the MIDI folder" : into) + ".";
    r.draw_text_wrapped(10, foot_y + 9, hint.c_str(), kSide - 20, s.body[0], s.body[1], s.body[2], 1.f, s.fs_label);
    const float bw = (kSide - 26) / 2;
    const Rect ab{ 10, foot_y + foot_h - 40, bw, 30 }, lb{ 16 + bw, foot_y + foot_h - 40, bw, 30 };
    text_button(r, ab, "Add MIDI files\xE2\x80\xA6", false, hot("addfiles"));
    add(ab, "addfiles", [this] { if (add_files) add_files(); });
    text_button(r, lb, "Show in Finder", false, hot("lib"));
    add(lb, "lib", [this] { if (command) command("library"); });

    // The channels of a song with several, under the list.
    const json& song = at(S_, "song");
    const json& chans = at(song, "channels");
    float chan_h = 0.f;
    const float list_x = 129.f, list_w = kSide - list_x;
    if (chans.is_array() && chans.size() > 1) {
        std::vector<int> cs = { 0 };
        for (const json& c : chans) cs.push_back(static_cast<int>(num(c)));
        // Lay out in rows of what fits.
        std::vector<std::pair<std::string, int>> labels;
        for (int c : cs) labels.push_back({ c ? std::to_string(c) + (c == 10 ? " drums" : "") : "All", c });
        float x = list_x + 8, rows = 1;
        for (const auto& l : labels) {
            const float bw2 = text_button_w(r, l.first.c_str());
            if (x + bw2 > kSide - 8) x = list_x + 8, ++rows;
            x += bw2 + 4;
        }
        chan_h = 30.f + rows * 28.f;
        const float cy = foot_y - chan_h;
        r.draw_rect(list_x, cy, list_w, 1, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.f);
        text(r, list_x + 8, cy + 8, fit_text(r, "CHANNELS OF " + str(at(song, "name")), list_w - 16, s.fs_kicker),
             s.dim, s.fs_kicker);
        const int chosen = static_cast<int>(num(at(song, "channel")));
        x = list_x + 8;
        float y = cy + 26;
        for (const auto& l : labels) {
            const float bw2 = text_button_w(r, l.first.c_str());
            if (x + bw2 > kSide - 8) x = list_x + 8, y += 28;
            const Rect b{ x, y, bw2, 24 };
            const std::string k = "chan:" + std::to_string(l.second);
            text_button(r, b, l.first.c_str(), l.second == chosen, hot(k));
            add(b, k, [this, c = l.second] { if (command) command("channel " + (c ? std::to_string(c) : std::string("all"))); });
            x += bw2 + 4;
        }
    }

    // The folders, and the genres of the one chosen.
    const float list_top = top + 48;
    cats_r_ = { 0, list_top, 128, foot_y - list_top };
    r.draw_rect(128, list_top, 1, foot_y - list_top, s.line_soft[0], s.line_soft[1], s.line_soft[2], 1.f);
    cat_rows_.clear();
    std::vector<std::function<void()>> cat_act;
    if (L.is_array())
        for (const json& g : L) {
            const std::string name = str(at(g, "name"));
            const bool on = name == tab_ && q_.empty();
            ListRow row{ has_item(g, playing) ? kPlayMark : "", name, "",
                         std::to_string(at(g, "items").is_array() ? at(g, "items").size() : 0), 0, on && genre_.empty(),
                         s.accent };
            cat_rows_.push_back(row);
            cat_act.push_back([this, name] {
                tab_ = name;
                genre_.clear();
                items_.scroll = 0.f;
                if (!q_.empty() && clear_search) clear_search();
                q_.clear();
            });
            if (!on) continue;
            for (const std::string& n : gs) {
                int count = 0;
                bool here = false;
                for (const json& x : at(g, "items"))
                    if (genre_of(x) == n) ++count, here |= str(at(x, "id")) == playing;
                cat_rows_.push_back({ here ? kPlayMark : "", genre_name(n), "", std::to_string(count), 1, n == genre_,
                                      s.accent });
                cat_act.push_back([this, n] {
                    genre_ = n;
                    items_.scroll = 0.f;
                });
            }
        }
    list(r, cats_r_, cat_rows_, cats_);
    {
        float y = cats_r_.y - cats_.scroll;
        for (size_t i = 0; i < cat_rows_.size(); ++i) {
            const float rh = list_row_h(cat_rows_[i]);
            const Rect b{ 0, y, 128, rh };
            if (y + rh > cats_r_.y && y < cats_r_.y + cats_r_.h) {
                const Rect vis{ 0, std::max(y, cats_r_.y), 128, std::min(y + rh, cats_r_.y + cats_r_.h) - std::max(y, cats_r_.y) };
                add(vis, "cat:" + std::to_string(i), cat_act[i]);
            }
            (void)b;
            y += rh;
        }
    }

    // What is in the folder (or genre) chosen, or what matches the search in all of them.
    list_header(r, { list_x, list_top, list_w, 24 }, "NAME", "BPM");
    items_r_ = { list_x, list_top + 24, list_w, foot_y - chan_h - list_top - 24 };
    item_rows_.clear();
    std::vector<std::function<void()>> item_act;
    auto add_item = [&](const json& x, const std::string& where) {
        const std::string id = str(at(x, "id"));
        const bool on = id == playing;
        const bool builtin = truthy(at(x, "builtin"));
        item_rows_.push_back({ on ? kPlayMark : builtin ? kBuiltin : kFile, str(at(x, "name")), where,
                               str(at(x, "tempo")), 0, on, on ? s.accent : nullptr });
        item_act.push_back([this, id, builtin] { if (command) command((builtin ? "groove " : "load ") + id); });
    };
    if (!ql.empty() && L.is_array()) {
        for (const json& g : L)
            for (const json& x : at(g, "items"))
                if (contains(str(at(x, "name")), ql) || contains(str(at(x, "about")), ql) ||
                    contains(str(at(x, "genre")), ql)) {
                    const std::string gn = str(at(x, "genre"));
                    add_item(x, str(at(g, "name")) + (gn.empty() ? "" : kDot + gn));
                }
    } else if (G) {
        for (const json& x : at(*G, "items"))
            if (genre_.empty() || genre_of(x) == genre_) add_item(x, genre_.empty() ? str(at(x, "genre")) : "");
    }
    if (item_rows_.empty()) {
        const std::string msg = !ql.empty() ? "Nothing matches."
                                : G ? "No MIDI files in " + str(at(*G, "name")) + " yet: add some, or drop them here."
                                    : "";
        r.draw_text_wrapped(items_r_.x + 10, items_r_.y + 8, msg.c_str(), items_r_.w - 20, s.dim[0], s.dim[1],
                            s.dim[2], 1.f, s.fs_label);
    }
    ListState st = items_;
    for (size_t i = 0; i < item_rows_.size(); ++i)
        if (hot("item:" + std::to_string(i))) st.hot = static_cast<int>(i);
    list(r, items_r_, item_rows_, st);
    {
        float y = items_r_.y - items_.scroll;
        for (size_t i = 0; i < item_rows_.size(); ++i) {
            const float rh = list_row_h(item_rows_[i]);
            if (y + rh > items_r_.y && y < items_r_.y + items_r_.h) {
                const float y0 = std::max(y, items_r_.y), y1 = std::min(y + rh, items_r_.y + items_r_.h);
                add({ items_r_.x, y0, items_r_.w, y1 - y0 }, "item:" + std::to_string(i), item_act[i]);
            }
            y += rh;
        }
    }
}

void Panel::draw_notes(Renderer2D& r, Rect a) {
    const stl::gui::Theme& s = stl::gui::theme();
    if (a.h < 60.f) return;
    const bool d = drums();
    const float x = a.x + 14, w = a.w - 28;
    // What is playing, and how.
    const std::string id = str(at(S_, "playing"));
    const bool none = str(at(S_, "pattern")) == "none";
    std::string group;
    for (const json& g : at(S_, "library"))
        if (has_item(g, id)) group = str(at(g, "name"));
    const std::string name = none ? "No pattern: only what you play" : id.find('/') != std::string::npos ? id.substr(id.find('/') + 1) : id;
    const int t = static_cast<int>(num(at(S_, "transpose")));
    std::string more = (!group.empty() && !none ? kDot + group : "");
    if (truthy(at(S_, "transposes")) && t)
        more += std::string(kDot) + "transposed " + (t > 0 ? "+" : kMinus) + std::to_string(std::abs(t));
    text(r, x, a.y + 12, name, s.text, s.fs_body);
    text(r, x + r.text_width(name.c_str(), s.fs_body), a.y + 12, more, s.body, s.fs_body);
    draw_text_r(r, x + w, a.y + 14, "Notes going in \xC2\xB7 last 8 s", s.dim, 1.f, s.fs_kicker);

    // The notes of the last eight seconds: drums by name, else the keys from the lowest heard to the highest.
    const double t_now = now(), span = 8.0;
    notes_.erase(std::remove_if(notes_.begin(), notes_.end(), [&](const NoteHit& n) { return t_now - n.t >= span; }),
                 notes_.end());
    std::set<int> seen;
    for (const NoteHit& n : notes_) seen.insert(n.key);
    std::vector<NoteRow> rows;
    if (d) {
        std::set<int> keys = seen;
        for (const auto& [k, _] : drum_names()) keys.insert(k);
        for (int k : keys) {
            const auto it = drum_names().find(k);
            rows.push_back({ k, std::to_string(k) + (it != drum_names().end() ? " " + it->second : "") });
        }
    } else if (!seen.empty()) {
        rows = chromatic_rows(*seen.begin(), *seen.rbegin());
    }
    const float pads_h = 34.f;
    note_display(r, { x, a.y + 36, w, a.h - 36 - pads_h - 10 }, rows, notes_, t_now, span, d ? 92.f : 52.f);

    // Pads to play.
    RowPacker pads({ x, a.y + a.h - pads_h - 4, w, 26 }, 4);
    const char* pn = d ? "Play a drum" : "Play a note";
    const Rect pl = pads.take(r.text_width(pn, s.fs_label) + 10);
    text(r, pl.x, pl.y + (pl.h - 15.f * s.fs_label) * 0.5f, pn, s.dim, s.fs_label);
    std::vector<std::pair<int, std::string>> keys;
    if (d)
        for (const auto& [k, n] : drum_names()) keys.push_back({ k, n });
    else
        for (int k : kKeys) keys.push_back({ k, note_name(k) });
    for (const auto& [k, label] : keys) {
        const float bw = text_button_w(r, label.c_str());
        if (pads.room() < bw) break;
        const Rect b = pads.take(bw);
        const std::string hk = "pad:" + std::to_string(k);
        text_button(r, b, label.c_str(), false, hot(hk));
        add(b, hk, [this, k = k] { if (play_note) play_note(k); });
    }
    r.draw_rect(a.x, a.y + a.h - 1, a.w, 1, s.line[0], s.line[1], s.line[2], 1.f);
}

void Panel::draw_chain(Renderer2D& r, Rect a) {
    const stl::gui::Theme& s = stl::gui::theme();
    r.draw_rect(a.x, a.y, a.w, a.h, s.raised[0], s.raised[1], s.raised[2], 1.f);
    const float x = a.x + 14, w = a.w - 28;
    text(r, x, a.y + 10, "Chain", s.text, s.fs_body);
    draw_text_r(r, x + w, a.y + 12, "Effects play left to right", s.dim, 1.f, s.fs_kicker);

    const json& p = at(S_, "plugin");
    const json& I = at(S_, "instrument");
    const json& fx = at(S_, "effects");
    const size_t nfx = fx.is_array() ? fx.size() : 0;
    const bool effect = truthy(p) && !truthy(at(p, "instrument")) && num(at(p, "inputs")) > 0;
    const bool none = str(at(S_, "pattern")) == "none";
    std::string group;
    for (const json& g : at(S_, "library"))
        if (has_item(g, str(at(S_, "playing")))) group = str(at(g, "name"));
    const std::string source = str(at(S_, "source"));

    // Each thing in the chain: a card (or a slot to add one), and what its parts do.
    struct Item {
        PluginCard card;
        bool slot = false;
        std::string slot_label;
        std::function<void()> slot_act;
        std::vector<std::vector<std::function<void()>>> acts;   // as card.rows
        std::function<void()> dot;
    };
    std::vector<Item> items;
    auto cmd = [this](std::string c) { return [this, c] { if (command) command(c); }; };
    {
        Item it;
        it.card.title = effect && !truthy(I) ? "Test signal" : none ? "Your playing" : source;
        it.card.kind = effect && !truthy(I) ? "Into your effect" : !group.empty() && !none ? "Notes" + std::string(kDot) + group : "Notes";
        it.card.detail = effect && !truthy(I) ? source : none ? "MIDI devices and pads" : "Loops; choose another on the left";
        items.push_back(std::move(it));
    }
    if (truthy(I)) {
        Item it;
        const bool failed = truthy(at(I, "failed"));
        it.card = { str(at(I, "name")), "Instrument" + std::string(kDot) + str(at(I, "format")),
                    failed ? "Crashed or hung: silent" : "Plays into your effect",
                    failed ? CardStatus::Failed : CardStatus::On, false, failed,
                    static_cast<float>(num(at(I, "load"))), { { { "Open" }, { "Change" }, { "Remove" } } } };
        it.acts = { { cmd("instrument open"), [this, a] { if (pick_plugin) pick_plugin(true, a); }, cmd("instrument off") } };
        items.push_back(std::move(it));
    } else if (effect) {
        Item it;
        it.slot = true;
        it.slot_label = "+ Add instrument";
        it.slot_act = [this, a] { if (pick_plugin) pick_plugin(true, a); };
        items.push_back(std::move(it));
    }
    {
        Item it;
        const std::string name = str(at(p, "name"));
        it.card = { name.empty() ? "No build yet" : name, "Your plugin" + std::string(kDot) + str(at(p, "format")),
                    "Reloads on every build", CardStatus::None, true, false, static_cast<float>(num(at(S_, "load"))),
                    { { { "Open windows" } } } };
        it.acts = { { cmd("w") } };
        items.push_back(std::move(it));
    }
    for (size_t i = 0; i < nfx; ++i) {
        const json& e = fx[i];
        const std::string n = std::to_string(i + 1);
        const bool failed = truthy(at(e, "failed")), bypassed = truthy(at(e, "bypassed"));
        Item it;
        it.card = { str(at(e, "name")), "Effect " + n + kDot + str(at(e, "format")),
                    failed ? "Crashed or hung: skipped" : bypassed ? "Bypassed" : "On",
                    failed ? CardStatus::Failed : bypassed ? CardStatus::Off : CardStatus::On, false, failed || bypassed,
                    static_cast<float>(num(at(e, "load"))),
                    { { { "Open" }, { bypassed ? "Turn on" : "Bypass" } },
                      { { "\xE2\x97\x80", i > 0 }, { "\xE2\x96\xB6", i + 1 < nfx }, { "\xE2\x9C\x95" } } } };
        it.acts = { { cmd("open " + n), cmd("bypass " + n) },
                    { cmd("move " + n + " " + std::to_string(i)), cmd("move " + n + " " + std::to_string(i + 2)),
                      cmd("remove " + n) } };
        it.dot = cmd("bypass " + n);
        items.push_back(std::move(it));
    }
    {
        Item it;
        it.slot = true;
        it.slot_label = "+ Add effect";
        it.slot_act = [this, a] { if (pick_plugin) pick_plugin(false, a); };
        items.push_back(std::move(it));
    }

    // Laid out left to right, scrolling sideways when they don't fit; Out stays at the right.
    const float out_w = 130.f, card_h = 176.f;
    const Rect out{ x + w - out_w, a.y + 36, out_w, card_h };
    chain_r_ = { x, a.y + 36, std::max(0.f, w - out_w - 8), card_h };
    std::vector<float> widths;
    for (const Item& it : items) widths.push_back(it.slot ? 118.f : card_w(it.card));
    chain_content_ = 0.f;
    for (float cw : widths) chain_content_ += cw + 6.f;
    chain_scroll_ = std::clamp(chain_scroll_, 0.f, std::max(0.f, chain_content_ - chain_r_.w));
    const auto at_ = chain_layout(chain_r_, widths, 6.f, chain_scroll_);
    r.push_clip_rect(chain_r_.x, chain_r_.y - 1, chain_r_.w, chain_r_.h + 2);
    for (size_t i = 0; i < items.size(); ++i) {
        const Item& it = items[i];
        const Rect b = at_[i];
        const std::string k = "card:" + std::to_string(i);
        if (it.slot) {
            add_slot(r, b, it.slot_label.c_str(), hot(k));
            add(b, k, it.slot_act);
            continue;
        }
        CardHit h;
        for (size_t rr = 0; rr < it.card.rows.size(); ++rr)
            for (size_t bb = 0; bb < it.card.rows[rr].size(); ++bb)
                if (hot(k + ":" + std::to_string(rr) + ":" + std::to_string(bb))) h = { int(rr), int(bb) };
        const CardParts parts = plugin_card(r, b, it.card, h);
        if (it.dot) add(parts.dot, k + ":dot", it.dot);
        for (size_t rr = 0; rr < parts.buttons.size() && rr < it.acts.size(); ++rr)
            for (size_t bb = 0; bb < parts.buttons[rr].size() && bb < it.acts[rr].size(); ++bb)
                if (it.card.rows[rr][bb].enabled)
                    add(parts.buttons[rr][bb], k + ":" + std::to_string(rr) + ":" + std::to_string(bb), it.acts[rr][bb]);
    }
    r.pop_clip_rect();
    // Hits outside the chain's view are not clickable.
    hits_.erase(std::remove_if(hits_.begin(), hits_.end(),
                               [&](const Hit& h) {
                                   return h.key.rfind("card:", 0) == 0 &&
                                          (h.r.x + h.r.w <= chain_r_.x || h.r.x >= chain_r_.x + chain_r_.w);
                               }),
                hits_.end());

    const std::string device = str(at(S_, "device"));
    plugin_card(r, out, { "Out", device.empty() ? "Speakers" : device, "" });
    const double level = num(at(S_, "level"));
    level_meter(r, { out.x + (out.w - 12) * 0.5f, out.y + 56, 12, out.h - 66 },
                level > 0 ? static_cast<float>(20.0 * std::log10(level)) : -60.f);
}

void Panel::draw_footer(Renderer2D& r, float w, float h, float foot) {
    const stl::gui::Theme& s = stl::gui::theme();
    r.draw_rect(0, h - foot, w, foot, s.region_hd[0], s.region_hd[1], s.region_hd[2], 1.f);
    r.draw_rect(0, h - foot, w, 1, s.line[0], s.line[1], s.line[2], 1.f);
    const std::string said = lost_ ? "juce-hotload has stopped. Start it again to continue."
                             : now() - note_t_ < 8.0 ? note_
                                                     : str(at(S_, "message"));
    const auto lines = r.wrap_text(said.c_str(), std::max(200.f, w * 0.62f), s.fs_label);
    const float lh = 15.f * s.fs_label * 1.35f;
    float y = h - foot + 7;
    for (size_t i = 0; i < lines.size() && i < 6; ++i, y += lh) text(r, 14, y, lines[i], s.text, s.fs_label);
    if (truthy(at(S_, "plugin"))) {
        const std::string stats = str(at(S_, "late")).empty() ? "0" : str(at(S_, "late"));
        draw_text_r(r, w - 14, h - foot + 7, (stats + " late blocks" + kDot + str(at(S_, "device"))).c_str(), s.dim,
                    1.f, s.fs_label);
    }
}

}  // namespace hotload::ui
