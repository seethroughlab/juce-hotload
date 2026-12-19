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
    double beats_per_bar = 4;   // a change of pattern waits for the next bar
    std::vector<PatternNote> notes;

    // Every note's start and end by its place in the loop, from index_pattern: so that a song of thousands of notes
    // costs a block no more than a bar of drums. Empty: schedule() looks at every note.
    struct Edge {
        double at;
        bool on;
        int note;
    };
    std::vector<Edge> edges;
};

void index_pattern(Pattern* p);

// The pattern moved by `semitones`; a note that would fall off the keyboard (below 0 or above 127) is left out.
Pattern transposed(const Pattern& p, int semitones);

// "chord", "arp", "bass", "climb", "hit", "drums", "kit", "none", or a groove's name (grooves.h). Returns false when
// the name is unknown.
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

// Where the music is, and what plays: the audio thread's own. A change of pattern or tempo lands exactly on a bar
// line, in the middle of a block if need be.
struct Sequencer {
    Pattern pattern;
    double tempo = 120;
    double beats = 0;          // the transport, which runs on through every change
    std::int64_t frame = 0;    // samples since the pattern started
    float held[128] = {};      // > 0 while the pattern holds that key

    // The frame in the next `frames` where the current pattern's next bar starts (0 when nothing is playing), or -1.
    int next_bar(int frames, double sample_rate) const;

    // Ends every held note, at frame 0; returns how many events that took.
    int release_held(ScheduledEvent* out, int max);
    // Moves on, silently, to where the next bar starts.
    void skip_to_bar(double sample_rate);

    // Writes the next `frames` of events and moves on. With `at` >= 0 (from next_bar), the change happens at that
    // frame: held notes end, `next` (if any) is swapped in and starts from its beginning, and `next_tempo` (if > 0)
    // takes over. The old pattern is left in `next`, so nothing is freed here.
    int advance(int frames, double sample_rate, ScheduledEvent* out, int max, int at = -1, Pattern* next = nullptr,
                double next_tempo = 0);
};

}   // namespace hotload
