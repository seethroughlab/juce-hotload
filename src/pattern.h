#pragma once
// Built-in looping patterns: something to play while you change code, with no keyboard needed.
#include <cstdint>
#include <string>
#include <vector>

namespace hotload {

struct PatternNote {
    double beat = 0;     // start, in quarter notes from the loop's start
    double length = 1;   // in quarter notes
    int key = 60;
    float velocity = 0.8f;
};

struct Pattern {
    std::string name;
    double loop_beats = 4;
    std::vector<PatternNote> notes;
};

// "chord", "arp", "bass", "climb", "hit", "drums", "kit" or "none". Returns false when the name is unknown.
// "drums" and "kit" play General MIDI drum notes (36 kick, 38 snare, 42 closed hat...), for drum plugins.
bool make_pattern(const std::string& name, Pattern* out);
const char* pattern_names();

// One note-on or note-off inside a block. Used on the audio thread: no allocation.
struct ScheduledEvent {
    int frame;
    bool on;
    int key;
    float velocity;
};

// Writes the pattern's events that fall in the block [sample_pos, sample_pos + frames) into `out` (at most `max`),
// in frame order, and returns how many. Every event lands on a whole sample, so consecutive blocks never repeat
// or drop one at their boundary.
int schedule(const Pattern& p, std::int64_t sample_pos, int frames, double sample_rate, double tempo,
             ScheduledEvent* out, int max);

}   // namespace hotload
