#pragma once
// Standard MIDI files (.mid) as patterns, and the folder they are kept in. Files are other people's data: whatever is
// in one, reading it fails with an error or gives notes.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "pattern.h"

namespace hotload {

namespace fs = std::filesystem;

struct MidiSong {
    std::string name;
    double tempo = 0;             // the file's first; 0 when it names none
    bool tempo_changes = false;   // it has others, which are not followed
    double beats_per_bar = 4;     // of its first time signature
    struct Note {
        double beat, length;
        int key, channel;         // channel from 1
        float velocity;
    };
    std::vector<Note> notes;      // by beat
    std::vector<int> channels;    // those with notes

    // It as a loop of whole bars, without the empty bars before the first note. `channel` 0 is all of them.
    Pattern pattern(int channel = 0) const;
};

bool parse_midi(const std::string& bytes, MidiSong* out, std::string* error);
bool read_midi(const fs::path& file, MidiSong* out, std::string* error);

// The folder of kept files, and the .mid files in it by name.
fs::path midi_folder();
std::vector<fs::path> midi_files();
// Keeps a file there under (a safe form of) `name`; the same bytes are not kept twice. Returns where, or an empty path.
fs::path keep_midi(const std::string& name, const std::string& bytes, std::string* error);

}   // namespace hotload
