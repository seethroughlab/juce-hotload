#pragma once
// The MIDI library: what `play` can play, in groups. Each group is a subfolder of one folder you can see and fill
// (Drums, Bass, Chords, Arps, Leads, Pads, and any you add), with the built-in patterns that fit it among its files.
// A group's own subfolders are its genres (Drums/Rock/Backbeat.mid); a file directly in the group has none.
#include <filesystem>
#include <string>
#include <vector>

namespace hotload {

namespace fs = std::filesystem;

struct LibraryItem {
    std::string id;      // what to load: a file's path in the library ("Bass/Walking"), or a built-in's name
    std::string name;    // what to show
    std::string genre;   // the subfolder of its group it is in ("Rock"), or "" (built-ins, files in the group itself)
    std::string about;   // built-ins only
    double tempo = 0;    // its own, or 0
    bool builtin = false;
};

struct LibraryGroup {
    std::string name;
    bool pitched = true;   // false: drum notes, which transposing would only scramble
    std::vector<LibraryItem> items;
};

// ~/Music/juce-hotload/MIDI (with JUCE_HOTLOAD_STATE_DIR set, a folder in there instead).
fs::path library_folder();

// The first time only: makes the folder, its starter subfolders and a few short files in each, and copies in the
// library that comes with juce-hotload (bundled_library()). A folder that is there already is left as it is, so
// what you delete stays deleted.
void seed_library();

// The patterns that come with juce-hotload, by instrument and genre (tools/make_midi_library.py writes them at
// build time): in the app's Resources, or a MIDI folder beside the program or one up from it (a build folder).
// $JUCE_HOTLOAD_BUNDLED_MIDI names another; with $JUCE_HOTLOAD_STATE_DIR set (tests) there is none unless it does.
// Empty when there is none.
fs::path bundled_library();

// Every group, built-ins first in each; a file directly in the library is in "Unsorted", and the test patterns
// are in "Checks".
std::vector<LibraryGroup> library();

// The file with that id ("Bass/Walking"), or with that name if only one has it; empty when none.
fs::path library_file(const std::string& id_or_name);

// A file's id: its path inside the library, with / and without .mid. Empty for a file outside it.
std::string library_id(const fs::path& file);

// The group a file or built-in belongs to ("" when none).
std::string library_group(const std::string& id);
bool pitched_group(const std::string& group);
// Whether transposing what has that id makes sense: not for drums.
bool library_pitched(const std::string& id);

// A subfolder of the library to keep a dropped file in: `group` ("Drums", or "Drums/Rock" for a genre) if it is
// a folder there, made of plain names, else the library.
fs::path library_drop_folder(const std::string& group);

}   // namespace hotload
