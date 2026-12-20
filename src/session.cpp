#include "session.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include "discovery.h"
#include "memory.h"

namespace hotload {

using json = nlohmann::json;

namespace {

std::string error_of(const std::optional<json>& r, const char* fallback) {
    if (!r) return "the helper stopped";
    return r->value("error", std::string(fallback));
}

bool is_frame(const json& f) { return f.is_object() && f.value("w", 0) > 0 && f.value("h", 0) > 0; }

// An effect's path as it is remembered: absolute, with forward slashes.
std::string path_key(const fs::path& p) {
    std::error_code ec;
    fs::path abs = fs::weakly_canonical(fs::absolute(p, ec), ec);
    if (abs.empty()) abs = p;
    std::string s = utf8(abs.generic_u8string());
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

std::string name_of(const json& info, const char* fallback) {
    const std::string n = info.value("name", std::string());
    return n.empty() ? std::string(fallback) : n;
}

}   // namespace

Session::Session(LiveOptions options, BuildCopies* copies, SessionOptions so)
    : options_(std::move(options)), copies_(copies), so_(std::move(so)) {
    memory_ = so_.memory.empty() ? json::object() : read_memory(so_.memory);
    if (memory_.contains("window") && is_frame(memory_["window"])) plugin_frame_ = memory_["window"];
}

Session::~Session() { stop(); }

void Session::notice(json event, std::string text) { notices_.push_back({std::move(event), std::move(text)}); }

std::vector<Notice> Session::take_notices() {
    std::vector<Notice> out;
    out.swap(notices_);
    return out;
}

std::unique_ptr<Running> Session::launch(const fs::path& bundle, bool copy, std::string* error, const std::string& id) {
    auto r = std::make_unique<Running>();
    r->source = bundle;
    r->copy = copy ? copies_->copy(bundle, error) : bundle;
    if (r->copy.empty()) return nullptr;
    r->helper = std::make_unique<HelperProcess>();
    if (!r->helper->start(helper_path(), error)) return nullptr;
    auto loaded = r->helper->call({{"cmd", "load"}, {"path", utf8(r->copy)}, {"plugin_id", id}}, 60000);
    if (!id.empty() && loaded && !loaded->value("ok", false) &&
        error_of(loaded, "").find("no plugin with ID") != std::string::npos) {
        // The bundle no longer has that plugin (a remembered ID from another version): its first, as before IDs.
        r->helper->stop();
        r->helper = std::make_unique<HelperProcess>();
        if (!r->helper->start(helper_path(), error)) return nullptr;
        loaded = r->helper->call({{"cmd", "load"}, {"path", utf8(r->copy)}}, 60000);
    }
    if (!loaded || !loaded->value("ok", false)) {
        *error = "the plugin did not load: " + error_of(loaded, "unknown error");
        r->helper->stop();
        return nullptr;
    }
    r->info = (*loaded)["info"];
    return r;
}

bool Session::attach(Running& r, std::string* error) {
    r.audio = std::make_unique<SharedAudio>();
    if (!r.audio->create(error)) return false;
    auto attached = r.helper->call({{"cmd", "attach"}, {"shm", r.audio->name()}, {"sample_rate", options_.sample_rate},
                                    {"block", options_.block}}, 30000);
    if (!attached || !attached->value("ok", false)) {
        *error = "the plugin could not start: " + error_of(attached, "unknown error");
        return false;
    }
    r.audio->forget_name();
    return true;
}

double Effect::load() const { return *std::max_element(std::begin(loads), std::end(loads)); }

std::string Effect::format() const {
    std::string ext = utf8(path.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    return ext.size() > 1 ? ext.substr(1) : ext;
}

// One effect in its own helper, given its state from last time (the first remembered entry not in the chain
// with its path and ID), attached.
bool Session::load_effect(const fs::path& path, Effect* e, std::string* state, json* remembered,
                          std::string* error, bool instrument, const std::string& id) {
    e->path = path;
    *state = "fresh";
    *remembered = nullptr;
    e->run = launch(path, false, error, id);
    if (!e->run) return false;
    e->id = e->run->info.value("id", std::string());
    e->name = name_of(e->run->info, "the effect");
    const bool wrong = instrument ? !e->run->info.value("instrument", false) : e->run->info.value("inputs", 0) == 0;
    if (wrong) {
        *error = e->name + (instrument ? " is not an instrument" : " has no audio input, so it is not an effect");
        e->run->helper->stop();
        e->run.reset();
        return false;
    }
    const std::string key = path_key(path);
    for (std::size_t m = 0; m < stash_.size(); ++m) {
        const json& r = stash_[m];
        if (!r.is_object() || r.value("path", std::string()) != key || r.value("id", std::string()) != e->id)
            continue;
        *remembered = r;
        stash_.erase(m);
        const json& got = *remembered;
        if (got.contains("window") && is_frame(got["window"])) e->frame = got["window"];
        const std::string saved = got.value("state", std::string());
        if (!saved.empty()) {
            auto loaded = e->run->helper->call({{"cmd", "load_state"}, {"state", saved}}, 30000);
            if (loaded && loaded->value("ok", false)) *state = "restored";
            else *state = "not restored: " + error_of(loaded, "the plugin refused it");
            e->state = saved;   // kept, so a refusal this time does not lose it
        }
        break;
    }
    if (!attach(*e->run, error)) {
        e->run->helper->stop();
        e->run.reset();
        if (remembered->is_object()) stash_.insert(stash_.begin(), *remembered);   // its settings are not lost
        return false;
    }
    return true;
}

// The effects given (or, with none given, the chain remembered), each loaded. One that fails is reported and
// left out of the chain.
void Session::load_effects() {
    std::vector<fs::path> paths = so_.effects;
    std::vector<std::string> ids(paths.size());   // which plugin of each bundle; empty: the first
    const bool restoring = paths.empty() && so_.restore_chain;
    if (restoring)
        for (const auto& r : stash_)
            if (r.is_object() && r.value("in_chain", false) && !r.value("path", std::string()).empty()) {
                paths.push_back(from_utf8(r.value("path", std::string())));
                ids.push_back(r.value("id", std::string()));
            }
    for (std::size_t i = 0; i < paths.size(); ++i) {
        Effect e;
        const std::string label = "Effect " + std::to_string(i + 1) + " (" + utf8(paths[i].filename()) + ")";
        std::string error, state;
        json remembered;
        bool ok = false;
        if (effects_.size() >= static_cast<std::size_t>(kMaxEffects))
            error = "at most " + std::to_string(kMaxEffects) + " effects";
        else
            ok = load_effect(paths[i], &e, &state, &remembered, &error, false, ids[i]);
        if (!ok) {
            notice({{"event", "effect_failed"}, {"index", i + 1}, {"path", utf8(paths[i])}, {"error", error}},
                   label + " did not load (" + error + "); playing without it.");
            continue;
        }
        if (restoring && remembered.is_object()) e.bypassed = remembered.value("bypassed", false);
        std::string text = "Then effect " + std::to_string(effects_.size() + 1) + ": " + e.name;
        if (!e.run->info.value("version", std::string()).empty())
            text += " " + e.run->info.value("version", std::string());
        if (restoring) text += ", as in the chain last time";
        if (state == "restored") text += ", its settings from last time restored";
        else if (state != "fresh") text += ", its settings from last time " + state;
        if (e.bypassed) text += " (bypassed)";
        json ev = {{"event", "effect"}, {"index", effects_.size() + 1}, {"path", utf8(e.path)},
                   {"info", e.run->info}, {"state", state}, {"bypassed", e.bypassed}};
        if (restoring) ev["from"] = "memory";
        notice(ev, text + ".");
        effects_.push_back(std::move(e));
    }
}

// The instrument given (or the one remembered), when the plugin is an effect.
void Session::load_instrument() {
    const json was = memory_.contains("instrument") ? memory_["instrument"] : json();
    const bool known = was.is_object() && !was.value("path", std::string()).empty();
    if (known) stash_.insert(stash_.begin(), was);
    const fs::path path = !so_.instrument.empty() ? so_.instrument
                          : known && !so_.fresh ? from_utf8(was.value("path", std::string())) : fs::path();
    if (path.empty()) return;
    auto e = std::make_unique<Effect>();
    std::string error, state;
    json remembered;
    const std::string id = so_.instrument.empty() && known ? was.value("id", std::string()) : std::string();
    if (!load_effect(path, e.get(), &state, &remembered, &error, true, id)) {
        notice({{"event", "instrument_failed"}, {"path", utf8(path)}, {"error", error}},
               "The instrument " + utf8(path.filename()) + " did not load (" + error + "); playing without it.");
        return;
    }
    notice({{"event", "instrument"}, {"path", utf8(path)}, {"info", e->run->info}, {"state", state}},
           e->name + " plays into it" + (state == "restored" ? ", its settings from last time restored." : "."));
    instrument_ = std::move(e);
}

int Session::free_slot() const {
    for (int k = 0; k < kSlots; ++k)
        if (!slot_used_[k]) return k;
    return -1;
}

std::vector<std::pair<Effect*, std::size_t>> Session::all() {
    std::vector<std::pair<Effect*, std::size_t>> out;
    if (instrument_) out.push_back({instrument_.get(), kInstrument});
    for (std::size_t i = 0; i < effects_.size(); ++i) out.push_back({&effects_[i], i});
    return out;
}

LoadReport Session::start(const fs::path& bundle) {
    LoadReport rep;
    const auto t0 = std::chrono::steady_clock::now();
    auto r = launch(bundle, true, &rep.error);
    if (!r) return rep;
    // The plugin's settings as they were left, if it is still the same plugin.
    const json was = !so_.fresh && memory_.contains("plugin") ? memory_["plugin"] : json();
    const std::string saved = was.is_object() ? was.value("state", std::string()) : std::string();
    std::string restored = "fresh";
    if (!saved.empty() && was.value("id", std::string()) == r->info.value("id", std::string())) {
        auto loaded = r->helper->call({{"cmd", "load_state"}, {"state", saved}}, 30000);
        if (loaded && loaded->value("ok", false)) {
            restored = "restored";
            notice({{"event", "settings_restored"}}, "Its settings are as you left them last time (--fresh starts without them).");
        } else {
            restored = "not restored: " + error_of(loaded, "the plugin refused it");
            notice({{"event", "settings_failed"}, {"error", restored}},
                   "Its settings from last time were " + restored + ". Starting without them.");
            if (!r->helper->running()) {   // they crash this build: never mind them
                r->helper->stop();
                r = launch(bundle, true, &rep.error);
                if (!r) return rep;
            }
        }
    }
    if (!attach(*r, &rep.error)) return rep;
    const bool instrument = r->info.value("instrument", false);
    stash_ = memory_.contains("effects") && memory_["effects"].is_array() ? memory_["effects"] : json::array();
    if (r->info.value("inputs", 0) > 0 && !instrument) load_instrument();
    const bool drums = instrument && r->info.value("drums", false);
    if (!options_.pattern_set) make_pattern(drums ? "backbeat" : instrument || instrument_ ? "chord" : "none", &options_.pattern);
    if (!options_.source_set) options_.source = instrument ? Source::Silence : Source::Pulse;
    load_effects();
    std::vector<LiveTarget> slots;
    std::vector<int> order;
    for (auto& e : effects_) {
        e.slot = static_cast<int>(slots.size());
        slot_used_[e.slot] = true;
        if (!e.bypassed) order.push_back(e.slot);
        slots.push_back({e.run->audio.get(), e.run->info.value("inputs", 2), e.run->info.value("outputs", 2)});
    }
    if (instrument_) {
        const Running& in = *instrument_->run;
        instrument_->slot = static_cast<int>(slots.size());
        slot_used_[instrument_->slot] = true;
        slots.push_back({in.audio.get(), in.info.value("inputs", 0), in.info.value("outputs", 2)});
    }
    LiveTarget t{r->audio.get(), r->info.value("inputs", 0), r->info.value("outputs", 2)};
    current_ = std::move(r);
    if (!host_.start(options_, t, slots, order, &rep.error, instrument_ ? instrument_->slot : -1)) return rep;
    started_ = true;
    rep.ok = true;
    rep.info = current_->info;
    rep.state = restored;
    rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    save_state();
    const auto now = std::chrono::steady_clock::now();
    for (auto& [e, i] : all()) e->last_answer = now;
    last_remember_ = now;
    if (so_.windows) {
        // The effects' windows first, then the plugin's on top.
        for (auto& [e, i] : all()) open_effect_window(*e, i);
        open_plugin_window(*current_, true);
    }
    return rep;
}

void Session::open_plugin_window(Running& r, bool activate) {
    json req = {{"cmd", "open_window"},
                {"title", name_of(r.info, "Plugin") + " - juce-hotload"},
                {"activate", activate}};
    if (is_frame(plugin_frame_)) req["frame"] = plugin_frame_;
    auto rep = r.helper->call(req, 15000);
    if (rep && rep->value("ok", false)) {
        plugin_frame_ = (*rep)["frame"];
        plugin_window_open_ = true;
        last_window_error_.clear();
        notice({{"event", "window"}, {"of", "plugin"}, {"frame", plugin_frame_},
                {"resizable", rep->value("resizable", false)}},
               "");
        return;
    }
    plugin_window_open_ = false;
    const std::string error = error_of(rep, "unknown error");
    if (error == last_window_error_) return;   // said once is enough, not at every build
    last_window_error_ = error;
    notice({{"event", "no_window"}, {"of", "plugin"}, {"error", error}}, "No window for the plugin: " + error + ".");
}

void Session::open_effect_window(Effect& e, std::size_t index) {
    if (!e.run || e.failed || e.window_open || !e.run->helper->running()) return;
    const bool front = index == kInstrument;
    const std::string of = front ? "instrument" : "effect";
    json req = {{"cmd", "open_window"},
                {"title", front ? e.name + " (instrument) - juce-hotload" : e.name + " (effect " + std::to_string(index + 1) + ") - juce-hotload"},
                {"activate", false},
                {"cascade", front ? std::size_t(kSlots) : index + 1}};
    if (is_frame(e.frame)) req["frame"] = e.frame;
    auto rep = e.run->helper->call(req, 15000);
    if (rep && rep->value("ok", false)) {
        e.frame = (*rep)["frame"];
        e.window_open = true;
        notice({{"event", "window"}, {"of", of}, {"index", index + 1}, {"frame", e.frame},
                {"resizable", rep->value("resizable", false)}},
               "");
    } else {
        const std::string error = error_of(rep, "unknown error");
        notice({{"event", "no_window"}, {"of", of}, {"index", index + 1}, {"error", error}},
               "No window for " + (front ? e.name : "effect " + std::to_string(index + 1) + " (" + e.name + ")") + ": " + error + ".");
    }
}

void Session::open_windows() {
    if (!started_) return;
    for (auto& [e, i] : all()) open_effect_window(*e, i);
    if (current_ && !current_->crashed && current_->helper->running() && !plugin_window_open_) {
        last_window_error_.clear();
        open_plugin_window(*current_, true);
    }
}

LoadReport Session::reload(const fs::path& bundle) {
    LoadReport rep;
    if (!started_) return start(bundle);
    // Let a swap still under way finish first.
    for (int i = 0; i < 200 && host_.swapping(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        tick();
    }
    if (host_.swapping()) {
        rep.error = "the last build is still being swapped in";
        return rep;
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto r = launch(bundle, true, &rep.error);
    if (!r) return rep;
    rep.info = r->info;

    // The state: from the build playing now if it is alive, else the last one saved from it.
    const bool old_alive = current_ && !current_->crashed && current_->helper->running();
    if (old_alive) save_state();
    const std::string id = r->info.value("id", std::string());
    if (last_state_.empty()) {
        rep.state = "fresh";
    } else {
        auto loaded = r->helper->call({{"cmd", "load_state"}, {"state", last_state_}}, 30000);
        if (loaded && loaded->value("ok", false)) {
            rep.state = "carried";
            rep.state_bytes = last_state_.size() * 3 / 4;
        } else {
            rep.state = "not carried: " + error_of(loaded, "the plugin refused it");
        }
        if (!last_state_id_.empty() && id != last_state_id_)
            rep.state += " (the plugin's ID changed from " + last_state_id_ + " to " + id +
                         "; a DAW would treat this build as another plugin)";
    }
    if (!attach(*r, &rep.error)) return rep;
    LiveTarget t{r->audio.get(), r->info.value("inputs", 0), r->info.value("outputs", 2)};
    if (!host_.swap_to(t)) {
        rep.error = "the last build is still being swapped in";
        return rep;
    }
    rep.ok = true;
    rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    // The new build's window where the old one is (or was), then the old one closed.
    if (so_.windows) {
        handle_events();
        bool activate = false;
        if (old_alive) {
            auto f = current_->helper->call({{"cmd", "window_frame"}}, 2000);
            if (f && f->value("ok", false) && f->value("open", false) && is_frame((*f)["frame"])) {
                plugin_frame_ = (*f)["frame"];
                activate = f->value("focused", false);
            }
        }
        open_plugin_window(*r, activate);
        if (old_alive) current_->helper->call({{"cmd", "close_window"}}, 2000);
    }
    if (current_) retiring_.push_back(std::move(current_));
    current_ = std::move(r);
    return rep;
}

void Session::save_state() {
    if (!current_ || current_->crashed) return;
    auto r = current_->helper->call({{"cmd", "save_state"}}, 5000);
    if (r && r->value("ok", false)) {
        last_state_ = r->value("state", std::string());
        last_state_id_ = current_->info.value("id", std::string());
    }
    last_save_ = std::chrono::steady_clock::now();
}

bool Session::set_source(Source src, std::string* error) {
    if (!host_.set_source(src, error)) return false;
    options_.source = src;
    options_.source_set = true;
    return true;
}

// Windows the user closed, and space pressed in a plugin's window (play/pause, as on the page).
void Session::handle_events() {
    auto space = [this](const nlohmann::json& ev) {
        if (ev.value("event", std::string()) != "space") return false;
        host_.set_paused(!host_.paused());
        return true;
    };
    if (current_ && current_->helper) {
        for (const auto& ev : current_->helper->take_events()) {
            if (space(ev)) continue;
            if (ev.value("event", std::string()) != "window_closed") continue;
            if (is_frame(ev["frame"])) plugin_frame_ = ev["frame"];
            plugin_window_open_ = false;
            notice({{"event", "window_closed"}, {"of", "plugin"}, {"frame", plugin_frame_}},
                   "The plugin's window was closed; it plays on. Type w and Enter to open the windows again.");
        }
    }
    for (auto& [effect, i] : all()) {
        Effect& e = *effect;
        if (!e.run) continue;
        for (const auto& ev : e.run->helper->take_events()) {
            if (space(ev)) continue;
            if (ev.value("event", std::string()) != "window_closed") continue;
            if (is_frame(ev["frame"])) e.frame = ev["frame"];
            e.window_open = false;
            notice({{"event", "window_closed"}, {"of", i == kInstrument ? "instrument" : "effect"}, {"index", i + 1}, {"frame", e.frame}},
                   (i == kInstrument ? e.name : "Effect " + std::to_string(i + 1)) + "'s window was closed; it plays on.");
        }
    }
}

void Session::save_effect_states() {
    for (auto& [effect, i] : all()) {
        Effect& e = *effect;
        if (!e.run || e.failed || !e.run->helper->running()) continue;
        auto r = e.run->helper->call({{"cmd", "save_state"}}, 5000);
        if (r && r->value("ok", false)) e.state = r->value("state", std::string());
    }
}

// Writes what is to be remembered: the plugin's window, and the chain, each effect with its state and window.
// Remembered effects not in the chain now (one that failed to load, or was removed) are kept after it, up to a
// limit, so an effect added again gets its settings back.
void Session::remember() {
    if (so_.memory.empty() || !started_) return;
    json m = json::object();
    m["version"] = 2;
    m["played"] = so_.played;
    m["window"] = plugin_frame_;
    if (!last_state_.empty()) m["plugin"] = {{"id", last_state_id_}, {"state", last_state_}};
    else if (memory_.contains("plugin")) m["plugin"] = memory_["plugin"];
    if (memory_.contains("beat")) m["beat"] = memory_["beat"];
    if (instrument_)
        m["instrument"] = {{"path", path_key(instrument_->path)}, {"id", instrument_->id}, {"name", instrument_->name},
                           {"state", instrument_->state}, {"window", instrument_->frame}};
    json list = json::array();
    for (const auto& e : effects_) {
        if (e.id.empty()) continue;
        list.push_back({{"path", path_key(e.path)}, {"id", e.id}, {"name", e.name}, {"state", e.state},
                        {"window", e.frame}, {"in_chain", true}, {"bypassed", e.bypassed}});
    }
    for (std::size_t i = 0; i < stash_.size() && list.size() < 32; ++i) {
        json old = stash_[i];
        if (!old.is_object()) continue;
        old["in_chain"] = false;
        old.erase("bypassed");
        list.push_back(old);
    }
    m["effects"] = list;
    if (!write_memory(so_.memory, m) && !memory_write_failed_) {
        memory_write_failed_ = true;
        notice({{"event", "memory_failed"}, {"file", utf8(so_.memory)}},
               "Could not write " + utf8(so_.memory) + "; the effects' settings will not be remembered.");
    }
}

void Session::tick() {
    handle_events();
    reap();
    // A helper the audio thread has let go of: stop it.
    const LiveTarget gone = host_.take_retired();
    if (gone.audio) {
        for (auto it = retiring_.begin(); it != retiring_.end(); ++it) {
            if ((*it)->audio.get() != gone.audio) continue;
            Running& old = **it;
            old.audio->block()->quit.store(1);
            old.audio->ring_helper();
            if (old.helper->running()) old.helper->call({{"cmd", "detach"}}, 2000);
            old.helper->stop();
            retiring_.erase(it);
            break;
        }
        std::vector<fs::path> keep;
        if (current_) keep.push_back(current_->copy);
        for (const auto& r : retiring_) keep.push_back(r->copy);
        copies_->prune(keep);
    }
    if (current_ && !current_->crashed && !current_->helper->running()) {
        current_->crashed = true;
        plugin_window_open_ = false;
        notice({{"event", "crashed"}},
               "The plugin's process stopped (a crash?). Playing silence until the next build; its state from "
               "before the crash will be carried over.");
    }
    // Every few seconds, so a crash costs at most that much of the plugin's settings.
    const auto now = std::chrono::steady_clock::now();
    if (current_ && !current_->crashed && !host_.swapping() && now - last_save_ > std::chrono::seconds(3))
        save_state();

    // Effects: one that crashed, or has answered nothing for 3 s, is bypassed. (One that hangs holds up those
    // after it, so only the first is blamed at a time.)
    if (started_) {
        // Each effect's slowest block since the last check, kept for chain_json().
        const auto chain = all();
        for (auto& [effect, i] : chain) {
            Effect& e = *effect;
            e.loads[e.load_at] = host_.take_effect_load(e.slot);
            e.load_at = (e.load_at + 1) % 8;
        }
        for (std::size_t at = 0; at < chain.size(); ++at) {
            Effect& e = *chain[at].first;
            const std::size_t i = chain[at].second;
            if (!e.run || e.bypassed || e.failed) continue;
            const std::string label =
                i == kInstrument ? "The instrument (" + e.name + ")" : "Effect " + std::to_string(i + 1) + " (" + e.name + ")";
            if (!e.run->helper->running()) {
                host_.bypass_effect(e.slot);
                e.failed = true;
                e.window_open = false;
                notice({{"event", "effect_crashed"}, {"index", i + 1}},
                       label + " stopped (a crash?); it is bypassed. Its settings from before are kept.");
                continue;
            }
            const std::uint64_t a = host_.effect_answered(e.slot);
            if (a != e.answered) {
                e.answered = a;
                e.last_answer = now;
            } else if (now - e.last_answer > std::chrono::seconds(3)) {
                host_.bypass_effect(e.slot);
                e.failed = true;
                notice({{"event", "effect_hung"}, {"index", i + 1}},
                       label + " has not answered in time for 3 s; it is bypassed.");
                for (std::size_t k = at + 1; k < chain.size(); ++k) chain[k].first->last_answer = now;
                break;
            }
        }
        if (now - last_remember_ > std::chrono::seconds(10)) {
            last_remember_ = now;
            save_effect_states();
            remember();
        }
    }
}

void Session::stop() {
    if (started_) {
        // Remember where the windows are and the effects' settings, before anything goes.
        handle_events();
        if (current_ && !current_->crashed && current_->helper->running()) {
            auto f = current_->helper->call({{"cmd", "window_frame"}}, 2000);
            if (f && f->value("open", false) && is_frame((*f)["frame"])) plugin_frame_ = (*f)["frame"];
        }
        for (auto& [effect, i] : all()) {
            Effect& e = *effect;
            if (!e.run || e.failed || !e.run->helper->running()) continue;
            auto f = e.run->helper->call({{"cmd", "window_frame"}}, 2000);
            if (f && f->value("open", false) && is_frame((*f)["frame"])) e.frame = (*f)["frame"];
        }
        if (current_ && current_->helper->running()) save_state();
        save_effect_states();
        remember();
        host_.stop();
    }
    started_ = false;
    for (auto& r : retiring_) finish(*r);
    retiring_.clear();
    if (current_) finish(*current_);
    current_.reset();
    for (auto& e : effects_)
        if (e.run) finish(*e.run);
    effects_.clear();
    if (instrument_ && instrument_->run) finish(*instrument_->run);
    instrument_.reset();
    for (auto& r : removing_) finish(*r.run);
    removing_.clear();
}

void Session::finish(Running& r) {
    if (r.audio) {
        r.audio->block()->quit.store(1);
        r.audio->ring_helper();
    }
    if (r.helper) {
        if (!r.crashed && r.helper->running()) r.helper->call({{"cmd", "detach"}}, 2000);
        r.helper->stop();
    }
}

// The chain to the audio thread: the slots of the effects that play, in order. Waits (briefly) for an earlier
// change to be taken first, and for this one, so a command's result is what is heard.
bool Session::publish(const LiveTarget (&added)[kSlots], std::uint32_t freed, std::string* error) {
    std::vector<int> order;
    for (const auto& e : effects_)
        if (!e.bypassed && !e.failed) order.push_back(e.slot);
    const auto wait = [&] {
        for (int i = 0; i < 400 && !host_.chain_applied(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return host_.chain_applied();
    };
    if (!wait() || !host_.set_chain(order, added, freed, instrument_ ? instrument_->slot : -1)) {
        *error = "the audio is not running, so the chain cannot change now";
        return false;
    }
    wait();
    return true;
}

void Session::reap() {
    const std::uint32_t freed = host_.take_freed();
    if (!freed) return;
    for (auto it = removing_.begin(); it != removing_.end();) {
        if (!(freed & (1u << it->slot))) {
            ++it;
            continue;
        }
        finish(*it->run);
        slot_used_[it->slot] = false;
        it = removing_.erase(it);
    }
}

// After a change: the effects' settings and the chain written down now, not at the next 10 s.
void Session::changed() {
    save_effect_states();
    remember();
    last_remember_ = std::chrono::steady_clock::now();
}

bool Session::add_effect(const fs::path& bundle, std::size_t at, std::string* error, const std::string& id) {
    if (!started_) {
        *error = "nothing is playing yet";
        return false;
    }
    if (effects_.size() >= static_cast<std::size_t>(kMaxEffects)) {
        *error = "the chain is full (at most " + std::to_string(kMaxEffects) + " effects)";
        return false;
    }
    const int slot = free_slot();
    if (slot < 0) {
        *error = "an effect just removed is still being stopped; try again";
        return false;
    }
    Effect e;
    std::string state;
    json remembered;
    if (!load_effect(bundle, &e, &state, &remembered, error, false, id)) return false;
    e.slot = slot;
    e.last_answer = std::chrono::steady_clock::now();
    at = std::min(at, effects_.size());
    LiveTarget added[kSlots] = {};
    added[slot] = {e.run->audio.get(), e.run->info.value("inputs", 2), e.run->info.value("outputs", 2)};
    effects_.insert(effects_.begin() + static_cast<std::ptrdiff_t>(at), std::move(e));
    if (!publish(added, 0, error)) {
        finish(*effects_[at].run);
        if (remembered.is_object()) stash_.insert(stash_.begin(), remembered);
        effects_.erase(effects_.begin() + static_cast<std::ptrdiff_t>(at));
        return false;
    }
    slot_used_[slot] = true;
    Effect& in = effects_[at];
    std::string text = "Added " + in.name + " as effect " + std::to_string(at + 1);
    if (state == "restored") text += ", its settings from last time restored";
    else if (state != "fresh") text += ", its settings from last time " + state;
    notice({{"event", "effect_added"}, {"index", at + 1}, {"path", utf8(in.path)}, {"info", in.run->info},
            {"state", state}},
           text + ".");
    if (so_.windows) open_effect_window(in, at);
    changed();
    return true;
}

void Session::save_effect(Effect& e) {
    if (!e.run || e.failed || !e.run->helper->running()) return;
    if (auto r = e.run->helper->call({{"cmd", "save_state"}}, 5000); r && r->value("ok", false))
        e.state = r->value("state", std::string());
    if (auto f = e.run->helper->call({{"cmd", "window_frame"}}, 2000);
        f && f->value("open", false) && is_frame((*f)["frame"]))
        e.frame = (*f)["frame"];
}

void Session::stash(const Effect& e) {
    if (e.id.empty()) return;
    stash_.insert(stash_.begin(), json{{"path", path_key(e.path)}, {"id", e.id}, {"name", e.name},
                                       {"state", e.state}, {"window", e.frame}});
}

bool Session::set_instrument(const fs::path& bundle, std::string* error, const std::string& id) {
    if (!started_ || !current_) {
        *error = "nothing is playing yet";
        return false;
    }
    if (current_->info.value("inputs", 0) == 0 || current_->info.value("instrument", false)) {
        *error = "the plugin makes its own sound; an instrument goes before an effect";
        return false;
    }
    const int slot = free_slot();
    if (slot < 0) {
        *error = "the chain is full; remove an effect first";
        return false;
    }
    auto e = std::make_unique<Effect>();
    std::string state;
    json remembered;
    if (instrument_) save_effect(*instrument_);
    if (!load_effect(bundle, e.get(), &state, &remembered, error, true, id)) return false;
    e->slot = slot;
    e->last_answer = std::chrono::steady_clock::now();
    LiveTarget added[kSlots] = {};
    added[slot] = {e->run->audio.get(), e->run->info.value("inputs", 0), e->run->info.value("outputs", 2)};
    std::swap(instrument_, e);   // `e` is the one before, if any
    if (!publish(added, e ? 1u << e->slot : 0u, error)) {
        std::swap(instrument_, e);
        finish(*e->run);
        if (remembered.is_object()) stash_.insert(stash_.begin(), remembered);
        return false;
    }
    slot_used_[slot] = true;
    if (e) {
        stash(*e);
        if (e->window_open && e->run->helper->running()) e->run->helper->call({{"cmd", "close_window"}}, 2000);
        removing_.push_back({e->slot, std::move(e->run)});
        reap();
    }
    notice({{"event", "instrument"}, {"path", utf8(bundle)}, {"info", instrument_->run->info}, {"state", state}},
           instrument_->name + " now plays into your plugin" +
               (state == "restored" ? ", its settings from last time restored." : "."));
    if (so_.windows) open_effect_window(*instrument_, kInstrument);
    changed();
    return true;
}

bool Session::remove_instrument(std::string* error) {
    if (!instrument_) {
        *error = "there is no instrument before the plugin";
        return false;
    }
    save_effect(*instrument_);
    std::unique_ptr<Effect> gone = std::move(instrument_);
    const LiveTarget none[kSlots] = {};
    if (!publish(none, 1u << gone->slot, error)) {
        instrument_ = std::move(gone);
        return false;
    }
    if (gone->window_open && gone->run->helper->running()) gone->run->helper->call({{"cmd", "close_window"}}, 2000);
    stash(*gone);
    notice({{"event", "instrument_removed"}, {"name", gone->name}}, "Took out " + gone->name + ".");
    removing_.push_back({gone->slot, std::move(gone->run)});
    reap();
    changed();
    return true;
}

bool Session::open_instrument(std::string* error) {
    if (!instrument_ || instrument_->failed) {
        *error = instrument_ ? "the instrument is not running" : "there is no instrument before the plugin";
        return false;
    }
    Effect& e = *instrument_;
    if (e.window_open) {
        // Already open: brought to the front.
        auto rep = e.run->helper->call({{"cmd", "open_window"}, {"activate", true}}, 15000);
        if (rep && rep->value("ok", false)) return true;
        e.window_open = false;
    }
    open_effect_window(e, kInstrument);
    return true;
}

bool Session::remove_effect(std::size_t index, std::string* error) {
    if (index >= effects_.size()) {
        *error = "no effect " + std::to_string(index + 1);
        return false;
    }
    Effect& e = effects_[index];
    const bool alive = e.run && !e.failed && e.run->helper->running();
    // Its settings and window kept, so adding it again restores them.
    save_effect(e);
    Effect gone = std::move(e);
    effects_.erase(effects_.begin() + static_cast<std::ptrdiff_t>(index));
    const LiveTarget none[kSlots] = {};
    if (!publish(none, 1u << gone.slot, error)) {
        effects_.insert(effects_.begin() + static_cast<std::ptrdiff_t>(index), std::move(gone));
        return false;
    }
    if (alive && gone.window_open) gone.run->helper->call({{"cmd", "close_window"}}, 2000);
    stash(gone);
    notice({{"event", "effect_removed"}, {"index", index + 1}, {"name", gone.name}, {"path", utf8(gone.path)}},
           "Removed effect " + std::to_string(index + 1) + " (" + gone.name + ").");
    removing_.push_back({gone.slot, std::move(gone.run)});
    reap();
    changed();
    return true;
}

bool Session::toggle_bypass(std::size_t index, std::string* error) {
    if (index >= effects_.size()) {
        *error = "no effect " + std::to_string(index + 1);
        return false;
    }
    Effect& e = effects_[index];
    const LiveTarget none[kSlots] = {};
    const bool was_bypassed = e.bypassed, was_failed = e.failed;
    if (e.failed) {
        // One bypassed because it hung can be tried again; one that crashed cannot.
        if (!e.run->helper->running()) {
            *error = e.name + " crashed; remove it, then add it again";
            return false;
        }
        e.failed = false;
        e.bypassed = false;
        host_.set_effect_bypass(e.slot, false);
    } else {
        e.bypassed = !e.bypassed;
    }
    if (!publish(none, 0, error)) {
        e.bypassed = was_bypassed;
        e.failed = was_failed;
        if (was_failed) host_.bypass_effect(e.slot);
        return false;
    }
    // It answered nothing while bypassed: that is not a hang.
    e.last_answer = std::chrono::steady_clock::now();
    notice({{"event", "effect_bypass"}, {"index", index + 1}, {"name", e.name}, {"bypassed", e.bypassed}},
           "Effect " + std::to_string(index + 1) + " (" + e.name + ") " + (e.bypassed ? "bypassed." : "on."));
    changed();
    return true;
}

bool Session::move_effect(std::size_t from, std::size_t to, std::string* error) {
    if (from >= effects_.size() || to >= effects_.size()) {
        *error = "no effect " + std::to_string((from >= effects_.size() ? from : to) + 1);
        return false;
    }
    const auto rotate = [&](std::size_t a, std::size_t b) {
        const auto at = [&](std::size_t k) { return effects_.begin() + static_cast<std::ptrdiff_t>(k); };
        if (a < b) std::rotate(at(a), at(a + 1), at(b + 1));
        else if (a > b) std::rotate(at(b), at(a), at(a + 1));
    };
    rotate(from, to);
    const LiveTarget none[kSlots] = {};
    if (!publish(none, 0, error)) {
        rotate(to, from);
        return false;
    }
    notice({{"event", "effect_moved"}, {"from", from + 1}, {"to", to + 1}, {"name", effects_[to].name}},
           "Moved " + effects_[to].name + " from effect " + std::to_string(from + 1) + " to " +
               std::to_string(to + 1) + ".");
    changed();
    return true;
}

bool Session::open_effect(std::size_t index, std::string* error) {
    if (index >= effects_.size()) {
        *error = "no effect " + std::to_string(index + 1);
        return false;
    }
    Effect& e = effects_[index];
    if (!e.run || !e.run->helper->running()) {
        *error = e.name + " is not running";
        return false;
    }
    if (e.window_open) {
        // Already open: brought to the front.
        auto rep = e.run->helper->call({{"cmd", "open_window"}, {"activate", true}}, 15000);
        if (rep && rep->value("ok", false)) {
            notice({{"event", "window"}, {"of", "effect"}, {"index", index + 1}, {"frame", (*rep)["frame"]},
                    {"resizable", rep->value("resizable", false)}},
                   "");
            return true;
        }
        e.window_open = false;
    }
    open_effect_window(e, index);
    return true;
}

json Session::chain_json() const {
    json list = json::array();
    for (std::size_t i = 0; i < effects_.size(); ++i) {
        const Effect& e = effects_[i];
        list.push_back({{"index", i + 1}, {"name", e.name}, {"path", utf8(e.path)}, {"format", e.format()},
                        {"bypassed", e.bypassed}, {"failed", e.failed}, {"window_open", e.window_open},
                        {"load", e.load()}});
    }
    json front;
    if (instrument_)
        front = {{"name", instrument_->name}, {"path", utf8(instrument_->path)}, {"format", instrument_->format()},
                 {"failed", instrument_->failed}, {"window_open", instrument_->window_open},
                 {"load", instrument_->load()}};
    return {{"event", "chain"}, {"instrument", front}, {"effects", list}};
}

}   // namespace hotload
