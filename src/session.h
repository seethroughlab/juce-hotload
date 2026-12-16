#pragma once
// One play session: the build playing now, the switch to each new build, the effects after it, and the windows.
//
// A new build is copied, loaded in a fresh helper, given the plugin's state from the build playing now (or, if
// that one crashed, the last state saved from it), attached to its own shared memory and swapped in by the live
// host. If anything fails, the build playing now carries on and the error is reported. The new build's window
// opens where the old one was.
//
// Effects (`--then`) are loaded once, each in its own helper, from where they are installed (never copied), and
// are not reloaded: their settings survive every build. Their state and windows are remembered between runs
// (memory.h). An effect that fails to load is skipped; one that crashes or hangs is bypassed.
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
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
    fs::path memory;                  // the file of remembered things (memory.h); empty: remember nothing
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
    bool bypassed = false;
    int slot = -1;                  // its place in the live host's chain
    std::uint64_t answered = 0;     // blocks answered, at the last check
    std::chrono::steady_clock::time_point last_answer{};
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

    std::vector<Notice> take_notices();
    const LiveOptions& options() const { return options_; }
    LiveHost& host() { return host_; }
    const Running* current() const { return current_.get(); }
    const std::vector<Effect>& effects() const { return effects_; }

private:
    std::unique_ptr<Running> launch(const fs::path& bundle, bool copy, std::string* error);
    bool attach(Running& r, std::string* error);
    void save_state();
    void load_effects();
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

    std::vector<Effect> effects_;
    nlohmann::json memory_;          // as read at the start
    std::vector<bool> memory_used_;  // the remembered effects matched by one loaded now
    nlohmann::json plugin_frame_;    // the plugin's window's last frame, or null
    bool plugin_window_open_ = false;
    std::string last_window_error_;
    bool memory_write_failed_ = false;
    std::vector<Notice> notices_;
};

}   // namespace hotload
