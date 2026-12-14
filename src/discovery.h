#pragma once
// Finding a project's plugin targets from CMake's own build description (the CMake File API), so the plugin is
// never re-found by hand: a build folder is asked once, and every configuration's output path comes back.
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace hotload {

namespace fs = std::filesystem;

// A plugin format, read from the bundle's extension.
enum class Format { VST3, CLAP, AU, Standalone, Other };
const char* format_name(Format f);

// One built output of one target in one configuration.
struct Artifact {
    std::string target;    // CMake target, e.g. "MyPlugin_VST3"
    std::string plugin;    // the target's plugin, its format suffix taken off: "MyPlugin"
    std::string config;    // "Debug", "Release", ... ("" for a single-config build with no CMAKE_BUILD_TYPE)
    Format format = Format::Other;
    fs::path binary;       // the file the linker writes
    fs::path bundle;       // what a host loads: the .vst3/.clap/.component/.app folder, or the file itself
};

// What the VST3 bundle says about itself (Contents/Resources/moduleinfo.json), read without loading any code.
struct ModuleInfo {
    std::string name, vendor, version;
    std::string audio_class_id;   // the "Audio Module Class" CID: the plugin's identity in every DAW
};

struct BuildDir {
    fs::path build;               // the build folder (holds CMakeCache.txt)
    fs::path source;              // the project it was configured from
    std::string generator;        // "Ninja", "Xcode", "Visual Studio 17 2022", ...
    fs::path cmake;               // the cmake that configured it
};

// The build folders configured from `dir`: `dir` itself when it is one, else those found up to two levels below
// it (build/, cmake-build-debug/, out/build/x64-Debug ...) whose source is `dir`.
std::vector<BuildDir> find_build_dirs(const fs::path& dir);

// Reads one value from a CMakeCache.txt ("CMAKE_HOME_DIRECTORY" ...).
std::optional<std::string> cache_value(const fs::path& build, const std::string& key);

// Asks CMake for the code model: writes this tool's query into the build folder. CMake answers at the next
// configure. Returns whether the query was new (so a configure is needed before a reply exists).
bool write_query(const fs::path& build);

// The newest reply's index file, or empty when CMake has not answered this tool's query yet.
fs::path reply_index(const fs::path& build);

// Every artifact of every configuration, from the newest reply. Empty with `error` set when there is none.
std::vector<Artifact> read_artifacts(const fs::path& build, std::string* error);

// Plugin artifacts only (VST3, CLAP, AU, Standalone), in a stable order: plugin, format, config.
std::vector<Artifact> plugin_artifacts(const std::vector<Artifact>& all);

// The bundle a host loads, for the file the linker writes: the nearest folder named *.vst3, *.clap,
// *.component or *.app above it, or the file itself (a Windows .clap, a .vst3 file in the old layout).
fs::path bundle_of(const fs::path& binary, Format* format);

// The VST3 bundle's moduleinfo.json, if it has one. JUCE writes it with trailing commas (JSON5), which are
// accepted.
std::optional<ModuleInfo> read_module_info(const fs::path& vst3_bundle);

// The target's name without JUCE's format suffix (_VST3, _CLAP, _AU, _Standalone, ...).
std::string plugin_of_target(const std::string& target);

std::string utf8(const fs::path& p);
fs::path from_utf8(const std::string& s);

}   // namespace hotload
