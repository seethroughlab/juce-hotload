#pragma once
// Finding a Projucer project's plugin builds from its .jucer file, for projects that don't use CMake. The Projucer
// writes an Xcode or Visual Studio project (an "exporter") into a folder of the project, and the IDE builds into a
// folder that follows from the exporter's settings. This reads those settings and says where each configuration's
// VST3, AU and Standalone will be, with the same rules the Projucer uses (JUCE's extras/Projucer, 9.0.7):
//   Xcode:  <exporter folder>/build/<config>/<target name>.vst3, or <binary path>/<target name>.vst3
//   Visual Studio: <exporter folder>/<platform>/<config>/VST3/<target name>.vst3, or <binary path>/VST3/...
// The Projucer can't build CLAP plugins, so there are none.
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "discovery.h"

namespace hotload {

struct JucerConfig {
    std::string name;          // "Debug", "Release", ...
    std::string target_name;   // the plugin's file name, without extension
    std::string binary_path;   // as written: relative to the project folder, or absolute; "" for the default
    std::string architectures; // Visual Studio only: "x64", "ARM64,x64", ... ("" for the default, x64)
};

struct JucerExporter {
    std::string kind;          // "XCODE_MAC", "VS2022", "VS2026", "VS2019", "LINUX_MAKE", ...
    fs::path folder;           // where the IDE project is: the project folder / targetFolder
    std::vector<JucerConfig> configs;
};

struct JucerProject {
    fs::path file;             // the .jucer file
    std::string name;
    std::string type;          // "audioplug" for a plugin
    std::vector<std::string> formats;   // "buildVST3", "buildAU", "buildStandalone", ...
    std::vector<JucerExporter> exporters;
};

// The .jucer files for `dir`: `dir` itself when it is one, else those directly inside it (not hidden ones), sorted.
std::vector<fs::path> find_jucer_files(const fs::path& dir);

// Reads a .jucer file. Returns nothing, with `error` set, when it can't be read or isn't a Projucer project.
std::optional<JucerProject> read_jucer(const fs::path& file, std::string* error);
std::optional<JucerProject> parse_jucer(const std::string& xml, const fs::path& file, std::string* error);

// The exporter kinds that build on this computer: XCODE_MAC on macOS, VS20xx on Windows.
bool exporter_builds_here(const std::string& kind);

// The plugin builds of one exporter, one per format and configuration, in a stable order (format, config).
std::vector<Artifact> jucer_artifacts(const JucerProject& p, const JucerExporter& e);

// A legal file name, as the Projucer makes one from the project's name (its default target name).
std::string legal_file_name(const std::string& s);

}   // namespace hotload
