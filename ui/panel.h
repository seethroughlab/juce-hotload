#pragma once
// juce-hotload's controls, drawn natively: the transport bar, the browser of what to play, the notes going in, the
// chain, and a status line. The same controls as the web page (src/panel_page.cpp), from the same /state JSON, and
// everything it does is one of the same typed commands. Plain C++: the window (window/main.mm) polls /state, feeds it
// in with set_state(), and does what needs the platform (sending, menus, text fields, the file picker) through the
// callbacks below.
#include "gui/geometry.h"
#include "gui/view.h"
#include "ui/list.h"
#include "ui/notes.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <vector>

namespace hotload::ui {

class Panel : public stl::gui::ViewDelegate {
public:
    using Rect = stl::gui::Rect;

    // ---- what the window does for the panel ----
    std::function<void(const std::string&)> command;                // POST it to /command
    std::function<void(int key)> play_note;                         // POST it to /note
    std::function<void()> add_files;                                // a file picker for MIDI files
    std::function<void()> focus_search;                             // put the typing in the search field
    std::function<void(const nlohmann::json&)> save_prefs;          // keep prefs() for next time
    std::function<void(Rect at)> midi_menu;                         // a menu of MIDI devices (midi_choices())
    std::function<void(Rect at, const std::string& now)> edit_tempo;   // a text field over `at`
    std::function<void()> clear_search;                             // empty the search field

    // ---- what the window tells it ----
    // /state's JSON. False when it is the same as last time (nothing to draw again).
    bool set_state(const std::string& json_text);
    // The engine stopped answering. False when it was already known.
    bool set_lost();
    bool lost() const { return lost_; }
    // The search field's text.
    void set_search(const std::string& q);
    // /plugins' JSON: {"scanning", "left", "plugins": [{path, format, name, vendor, kind, category, error}]}.
    void set_plugins(const std::string& json_text);
    // While true, the window asks /plugins again now and then (the engine is still reading new ones).
    bool plugins_scanning() const { return scanning_ || !have_plugins_; }
    // The starred and recent plugins, as save_prefs() was given them last time.
    void set_prefs(const nlohmann::json& prefs);
    nlohmann::json prefs() const;
    // A line of the window's own for the status line, shown for 8 seconds (a file that was not loaded).
    void say(const std::string& note);

    // ---- what the window asks of it ----
    // The folder (and genre) a dropped MIDI file goes in, as /midi's group; empty: the MIDI folder itself.
    std::string drop_into() const;
    // The window's title.
    std::string title() const;
    // The MIDI device menu: its items' labels, the command each sends, and which is chosen.
    struct Choice {
        std::string label, command;
        bool chosen = false;
    };
    std::vector<Choice> midi_choices() const;
    // The installed plugins' menu: the command for one (`path`), as an instrument or a new last effect.
    std::string plugin_command(bool instrument, const std::string& path) const;
    // Where the search field goes: under the bar, which takes two rows in a narrow window (the window moves the
    // field when this changes after a draw).
    Rect search_rect() const { return { 10.f, bar_h_ + 46.f, kSide - 20.f, 28.f }; }
    // What the search field says when empty: it searches the side shown.
    std::string search_placeholder() const {
        return plugins_side_ ? (instruments_ ? "Search instruments" : "Search effects") : "Search patterns and MIDI files";
    }
    bool plugins_side() const { return plugins_side_; }
    const nlohmann::json& state() const { return S_; }

    static constexpr float kSide = 290.f, kBarMin = 52.f;

    // ---- stl::gui::ViewDelegate ----
    void draw(stl::gui::Renderer2D& r, float w, float h) override;
    bool pointer_down(const stl::gui::PointerEvent& e) override;
    bool pointer_move(const stl::gui::PointerEvent& e) override;
    bool pointer_drag(const stl::gui::PointerEvent& e) override;
    bool pointer_up(const stl::gui::PointerEvent& e) override;
    bool pointer_exit() override;
    bool scroll(const stl::gui::ScrollEvent& e) override;
    bool key_down(const stl::gui::KeyEvent& e) override;
    stl::gui::Cursor cursor() const override;
    bool animating() const override;

private:
    struct Hit {
        Rect r;
        std::string key;   // what it is, for hovering ("tr+", "item:3")
        std::function<void()> act;
    };
    // Something to click, as drawn: the last one added is on top.
    void add(Rect r, std::string key, std::function<void()> act);
    bool hot(const std::string& key) const { return hover_ == key; }
    std::string key_at(float x, float y) const;

    void draw_bar(stl::gui::Renderer2D& r, float w);
    void draw_browser(stl::gui::Renderer2D& r, float top, float bottom);
    void draw_plugins(stl::gui::Renderer2D& r, float top, float bottom);
    void draw_drag(stl::gui::Renderer2D& r);
    // The Plugins side, showing effects or instruments, from a chain slot.
    void open_plugins(bool instruments);
    // Adds the plugin at `path`: an effect at place `at` of the chain (-1: the end), or the instrument.
    void use_plugin(const std::string& path, int at = -1);
    // Where a plugin dropped at x would go in the chain.
    int drop_index(float x) const;
    bool hosts_effect() const;
    void draw_notes(stl::gui::Renderer2D& r, Rect area);
    void draw_chain(stl::gui::Renderer2D& r, Rect area);
    void draw_footer(stl::gui::Renderer2D& r, float w, float h, float foot);
    bool drums() const;
    double now() const;

    nlohmann::json S_ = nlohmann::json::object();
    std::string last_text_;
    bool lost_ = false;
    std::string q_;
    std::string tab_, genre_;
    ListState cats_, items_;
    Rect cats_r_{}, items_r_{}, chain_r_{};
    std::vector<ListRow> cat_rows_, item_rows_;
    float chain_scroll_ = 0.f, chain_content_ = 0.f;
    std::vector<NoteHit> notes_;
    double last_seq_ = -1;
    std::string note_;
    double note_t_ = -1e9;
    std::vector<Hit> hits_;
    std::string hover_;
    float mx_ = -1.f, my_ = -1.f;
    float bar_h_ = kBarMin;

    // The Plugins side.
    struct PluginItem {
        std::string path;   // the bundle's, with " --id ID" after it for one plugin of several
        std::string format, name, vendor, kind, category, error;
    };
    std::vector<PluginItem> plugins_;
    bool have_plugins_ = false, scanning_ = false;
    int left_ = 0;
    std::vector<std::string> starred_, recent_;   // paths; recent: newest first
    bool plugins_side_ = false, instruments_ = false;
    std::string pcat_;                            // the category chosen ("Recent", "Starred", "Everything", ...)
    std::string psel_;                            // the plugin chosen, by path
    ListState pcats_, pitems_;
    Rect pcats_r_{}, pitems_r_{};
    std::vector<ListRow> pcat_rows_, pitem_rows_;
    std::vector<std::string> pitem_paths_;        // the rows' paths, as listed
    stl::gui::PointerEvent ev_{};                 // the press being handled, for the hit's action
    // Dragging a plugin to the chain.
    std::string drag_path_;
    bool dragging_ = false;
    float drag_x0_ = 0.f, drag_y0_ = 0.f;
    std::vector<Rect> fx_rects_;                  // the effects' cards, as drawn
    Rect plugin_rect_{}, chain_area_{};
};

}  // namespace hotload::ui
