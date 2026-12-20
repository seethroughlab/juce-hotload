#pragma once
// One play session: the build playing now, the switch to each new build, the effects after it, and the windows.
//
// A new build is copied, loaded in a fresh helper, given the plugin's state from the build playing now (or, if
// that one crashed, the last state saved from it), attached to its own shared memory and swapped in by the live
// host. If anything fails, the build playing now carries on and the error is reported. The new build's window
// opens where the old one was.
//
// Effects (`--then`) are loaded once, each in its own helper, from where they are installed (never copied), and
// are not reloaded: their settings survive every build. While it plays the chain can be changed (add_effect,
// remove_effect, set_bypass, move_effect): a new effect is loaded and attached here, then handed to the audio
// thread with the new order; a removed one is stopped once the audio thread has let go of it. The plugin is never
// touched by a chain change. The chain (order, bypass), each effect's state and its window are remembered between
// runs (memory.h); a run with no `--then` starts with the remembered chain. An effect that fails to load is
// skipped; one that crashes or hangs is bypassed.
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "copies.h"
#include "helper_process.h"
#include "ipc.h"
#include "live.h"

namespace hotload {

struct Running {
    std::unique_ptr<HelperProcess> helper;
    std::unique_ptr<SharedAudio> audio;
    fs::path source;   // the build it came from
    fs::path copy;     // where it was loaded from
    nlohmann::json info;
    bool crashed = false;
};

// What happened when a build was loaded.
struct LoadReport {
    bool ok = false;
    std::string error;
    nlohmann::json info;
    std::string state;   // "carried", "fresh" (nothing to carry), or why it was not carried
    std::size_t state_bytes = 0;
    double seconds = 0;  // from the build being ready to the swap starting
};

// Something to tell the user: a JSON event (for --json) and the same in words.
struct Notice {
    nlohmann::json event;
    std::string text;
};

struct SessionOptions {
    bool windows = true;              // open the plugins' windows
    std::vector<fs::path> effects;    // played after the plugin, in order
    fs::path instrument;              // played into the plugin (an effect); empty: the remembered one, if any
    bool restore_chain = false;       // with no effects given: start with the remembered chain
    fs::path memory;                  // the file of remembered things (memory.h); empty: remember nothing
    bool fresh = false;               // leave what is remembered of the plugin, the chain and the instrument aside
    std::string played;               // what `play` was given, recorded in that file
};

// One effect of the chain.
struct Effect {
    fs::path path;
    std::unique_ptr<Running> run;   // empty when it did not load
    std::string id, name;
    std::string state;              // base64, the last saved
    nlohmann::json frame;           // its window's last frame, or null
    bool window_open = false;
    bool bypassed = false;          // by the user
    bool failed = false;            // bypassed because it crashed or hung
    int slot = -1;                  // its slot in the live host
    std::uint64_t answered = 0;     // blocks answered, at the last check
    std::chrono::steady_clock::time_point last_answer{};
    double loads[8] = {};           // its slowest block, as a share of the block, in each of the last checks
    int load_at = 0;

    double load() const;            // the most of those
    std::string format() const;     // "VST3" or "CLAP"
};

class Session {
public:
    Session(LiveOptions options, BuildCopies* copies, SessionOptions so = {});
    ~Session();

    // Loads the first build and the effects, and starts the sound card.
    LoadReport start(const fs::path& bundle);
    // Loads another build and swaps it in. On failure the build playing now carries on.
    LoadReport reload(const fs::path& bundle);
    // Housekeeping, from the main loop: stops retired helpers, saves the state now and then, notices a crash, an
    // effect that crashed or hangs, a window the user closed. What to report goes to take_notices().
    void tick();
    // Opens every window that is closed (the plugin's and the effects').
    void open_windows();
    // Remembers the effects and windows, then stops everything.
    void stop();

    // Changes to the chain while it plays. Indexes count from 0; `at` may be effects().size() (the end). Each
    // returns false with `error` set when nothing changed, and leaves what to report in take_notices().
    // `id` picks one plugin of a bundle that holds several (empty: the first).
    bool add_effect(const fs::path& bundle, std::size_t at, std::string* error, const std::string& id = {});
    bool remove_effect(std::size_t index, std::string* error);
    bool toggle_bypass(std::size_t index, std::string* error);
    bool move_effect(std::size_t from, std::size_t to, std::string* error);
    bool open_effect(std::size_t index, std::string* error);
    // The instrument whose sound goes into the plugin, when the plugin is an effect: put there (in place of the one
    // there now), or taken out.
    bool set_instrument(const fs::path& bundle, std::string* error, const std::string& id = {});
    bool remove_instrument(std::string* error);
    const Effect* instrument() const { return instrument_.get(); }
    bool open_instrument(std::string* error);
    // The chain as it is now: {"event":"chain","instrument":null or like an effect,"effects":[{index, name, path, format, bypassed, failed,
    // window_open, load}]}.
    nlohmann::json chain_json() const;

    // What is being played, to be remembered with the rest.
    void set_beat(nlohmann::json beat) { memory_["beat"] = std::move(beat); }
    std::vector<Notice> take_notices();
    const LiveOptions& options() const { return options_; }
    // What an effect hears when no instrument plays into it (see LiveHost::set_source).
    bool set_source(Source s, std::string* error);
    LiveHost& host() { return host_; }
    const Running* current() const { return current_.get(); }
    const std::vector<Effect>& effects() const { return effects_; }

private:
    // `id`: which plugin of the bundle (its VST3 class ID or CLAP ID); empty: the first.
    std::unique_ptr<Running> launch(const fs::path& bundle, bool copy, std::string* error, const std::string& id = {});
    bool attach(Running& r, std::string* error);
    void save_state();
    void load_effects();
    // Loads one effect (its remembered state given), attached and ready for a slot. `state` says what became of
    // the remembered state; `remembered` is the entry it was matched with, or null.
    bool load_effect(const fs::path& path, Effect* e, std::string* state, nlohmann::json* remembered,
                     std::string* error, bool instrument = false, const std::string& id = {});
    void load_instrument();
    int free_slot() const;
    // Its settings and its window's place, as they are now, kept in it.
    void save_effect(Effect& e);
    void stash(const Effect& e);
    // The instrument and the effects, in the order the sound goes, each with its index; kInstrument for the first.
    std::vector<std::pair<Effect*, std::size_t>> all();
    // Hands the chain as it is in effects_ to the audio thread, with the slots newly filled and those let go of.
    bool publish(const LiveTarget (&added)[kSlots], std::uint32_t freed, std::string* error);
    // Stops the removed effects the audio thread has let go of.
    void reap();
    void finish(Running& r);
    void changed();
    void open_plugin_window(Running& r, bool activate);
    void open_effect_window(Effect& e, std::size_t index);
    void handle_events();
    void save_effect_states();
    void remember();
    void notice(nlohmann::json event, std::string text);

    LiveOptions options_;
    BuildCopies* copies_;
    SessionOptions so_;
    LiveHost host_;
    bool started_ = false;
    std::unique_ptr<Running> current_;
    std::vector<std::unique_ptr<Running>> retiring_;
    std::string last_state_;   // base64, from the build playing now
    std::string last_state_id_;
    std::chrono::steady_clock::time_point last_save_{};
    std::chrono::steady_clock::time_point last_remember_{};

    static constexpr std::size_t kInstrument = static_cast<std::size_t>(-1);   // told as index 0
    std::vector<Effect> effects_;
    std::unique_ptr<Effect> instrument_;
    nlohmann::json memory_;          // as read at the start
    nlohmann::json stash_;           // remembered effects not in the chain now (to match one loaded later)
    bool slot_used_[kSlots] = {};
    struct Removed {
        int slot;
        std::unique_ptr<Running> run;
    };
    std::vector<Removed> removing_;  // waiting for the audio thread to let go of them
    nlohmann::json plugin_frame_;    // the plugin's window's last frame, or null
    bool plugin_window_open_ = false;
    std::string last_window_error_;
    bool memory_write_failed_ = false;
    std::vector<Notice> notices_;
};

}   // namespace hotload
