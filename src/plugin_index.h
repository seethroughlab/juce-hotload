#pragma once
// What each installed plugin is: an effect or an instrument, its maker, and a category to browse it by. Reading a
// bundle means loading its code, so each one is read in its own juce-hotload-helper (a plugin that crashes or
// hangs takes only that helper down), from its factory alone: nothing is created. What was read is kept in
// plugins.json beside the remembered sessions, by path and modification time, so only new or changed bundles
// are read again.
//
// A bundle that holds several plugins (Serum 2 and its FX) is an entry for each, with `id` set to say which.
#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace hotload {

namespace fs = std::filesystem;

struct IndexedPlugin {
    std::string path, format;      // format "VST3" | "CLAP"
    std::string id;                // which plugin of the bundle, when it holds several; else empty
    std::string name, vendor, version;
    std::string kind;              // "effect", "instrument", or "unknown" (it could not be read)
    std::string category;          // plugin_category()
    std::string error;             // why it could not be read
    std::string stamp;             // the bundle's modification time, as read
};

// The category to browse a plugin by, from its VST3 sub-categories or CLAP features ("Fx|Reverb",
// "audio-effect|delay") and, where those say little (many say only "Fx"), its name.
// Effects: Reverb, Delay, Dynamics, EQ & filter, Distortion, Modulation, Pitch, Stereo & utility, Multi-effect,
// Other. Instruments: Synth, Drums, Sampler, Keys, Other.
std::string plugin_category(const std::string& categories, const std::string& name, bool instrument);

class PluginIndex {
public:
    // `cache` is the file kept between runs; `helper` the juce-hotload-helper to read bundles with.
    PluginIndex(fs::path cache, fs::path helper);
    ~PluginIndex();
    PluginIndex(const PluginIndex&) = delete;
    PluginIndex& operator=(const PluginIndex&) = delete;

    // Lists the installed bundles and reads the new or changed ones in the background, a few at a time. Only the
    // first call starts it; any thread may call it.
    void start();
    // {"scanning": bool, "left": N, "plugins": [{path, id, format, name, vendor, kind, category, error}]}, by name.
    nlohmann::json to_json();

private:
    void run();

    fs::path cache_, helper_;
    std::mutex mu_;
    std::vector<IndexedPlugin> plugins_;
    std::size_t left_ = 0;
    bool scanning_ = false;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    std::once_flag started_;
};

// The plugins.json beside the remembered sessions.
fs::path plugin_index_file();

}   // namespace hotload
