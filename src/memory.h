#pragma once
// What juce-hotload remembers about a project between runs of `play`: where the plugin's window was, and the
// effects after it (`--then`), each with its state and window. One JSON file per project (or bundle) played, in
// the platform's app-support folder, never in the project:
//
//   macOS     ~/Library/Application Support/juce-hotload/sessions/<name>-<hash>.json
//   Windows   %APPDATA%\juce-hotload\sessions\<name>-<hash>.json
//   others    $XDG_STATE_HOME/juce-hotload/sessions (or ~/.local/state/...)
//
// $JUCE_HOTLOAD_STATE_DIR replaces the folder (tests use it). <hash> is of the played path made absolute, so two
// projects of the same name are kept apart.
//
//   {"version": 1, "played": "/path/to/project",
//    "window": {"x": 120, "y": 80, "w": 600, "h": 400},          // the plugin's window, or null
//    "effects": [{"path": "/Library/.../Reverb.vst3", "id": "<plugin id>", "name": "Reverb",
//                 "state": "<base64>", "window": {...} | null}]}
//
// Effects are matched by path and plugin ID, in order (the same effect twice in a chain keeps two entries).
#include <filesystem>
#include <string>

#include <nlohmann/json.hpp>

namespace hotload {

namespace fs = std::filesystem;

// The folder the files are in.
fs::path memory_dir();
// The file for what `play` was given (a project or build folder, or a bundle).
fs::path memory_file(const fs::path& played);

// Reads the file; an empty object when there is none or it cannot be read.
nlohmann::json read_memory(const fs::path& file);
// Writes it (through a temporary file, so a crash never leaves half of one). Returns false on failure.
bool write_memory(const fs::path& file, const nlohmann::json& memory);

}   // namespace hotload
