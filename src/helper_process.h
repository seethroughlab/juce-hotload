#pragma once
// Starts a juce-hotload-helper and talks to it: one JSON request per line on its stdin, one reply per line on its
// stdout. The helper's stderr (and so everything the plugin prints) goes to ours.
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include <nlohmann/json.hpp>

namespace hotload {

class HelperProcess {
public:
    HelperProcess() = default;
    ~HelperProcess();
    HelperProcess(const HelperProcess&) = delete;
    HelperProcess& operator=(const HelperProcess&) = delete;

    // Starts the helper and waits for its ready line.
    bool start(const std::filesystem::path& exe, std::string* error);
    // Sends a request and waits for its reply (matched by id). Empty when the helper died or did not answer in time.
    std::optional<nlohmann::json> call(nlohmann::json request, int timeout_ms);
    bool running();
    // Lines the helper sent unasked ({"event":...}, no id), oldest first.
    std::vector<nlohmann::json> take_events();
    // Asks it to quit, waits a moment, then kills it.
    void stop();

private:
    bool send(const std::string& line);
    void read_loop();

    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<nlohmann::json> replies_;
    std::vector<nlohmann::json> events_;
    bool eof_ = false;
    std::thread reader_;
    int next_id_ = 1;
#ifdef _WIN32
    void* process_ = nullptr;
    void* in_ = nullptr;    // our end of its stdin
    void* out_ = nullptr;   // our end of its stdout
#else
    int pid_ = -1;
    int in_ = -1, out_ = -1;
#endif
};

// The folder this program is in.
std::filesystem::path program_folder();
// The helper next to this program (or $JUCE_HOTLOAD_HELPER).
std::filesystem::path helper_path();

}   // namespace hotload
