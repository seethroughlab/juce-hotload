#pragma once
// One play session: the build playing now, and the switch to each new build.
//
// A new build is copied, loaded in a fresh helper, given the plugin's state from the build playing now (or, if
// that one crashed, the last state saved from it), attached to its own shared memory and swapped in by the live
// host. If anything fails, the build playing now carries on and the error is reported.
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

class Session {
public:
    Session(LiveOptions options, BuildCopies* copies);
    ~Session();

    // Loads the first build and starts the sound card.
    LoadReport start(const fs::path& bundle);
    // Loads another build and swaps it in. On failure the build playing now carries on.
    LoadReport reload(const fs::path& bundle);
    // Housekeeping, from the main loop: stops retired helpers, saves the state now and then, notices a crash.
    // Returns a line to report, or empty.
    std::string tick();
    void stop();

    const LiveOptions& options() const { return options_; }
    LiveHost& host() { return host_; }
    const Running* current() const { return current_.get(); }

private:
    std::unique_ptr<Running> launch(const fs::path& bundle, std::string* error);
    bool attach(Running& r, std::string* error);
    void save_state();

    LiveOptions options_;
    BuildCopies* copies_;
    LiveHost host_;
    bool started_ = false;
    std::unique_ptr<Running> current_;
    std::vector<std::unique_ptr<Running>> retiring_;
    std::string last_state_;   // base64, from the build playing now
    std::string last_state_id_;
    std::chrono::steady_clock::time_point last_save_{};
};

}   // namespace hotload
