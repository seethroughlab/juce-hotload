#pragma once
// The typed commands that choose what `play` plays: the next groove, one by name, a tempo, variation. Knows nothing
// of audio: it turns a line into a change, which the live host makes at the next bar.
#include <string>

#include "pattern.h"

namespace hotload {

struct GrooveChange {
    bool handled = false;       // false: not one of these commands
    bool has_pattern = false;   // play `pattern` from the next bar
    Pattern pattern;
    double tempo = 0;           // > 0: from the next bar
    std::string text;           // what to tell the user
};

class GrooveControl {
public:
    // `fixed_tempo` > 0 keeps that tempo whatever the groove; otherwise each groove brings its own.
    GrooveControl(const std::string& playing, double fixed_tempo, bool vary);

    GrooveChange handle(const std::string& line);

    // Another pattern than a groove (a MIDI file), with its own tempo (0: none), taken as a change like any other.
    GrooveChange other(const Pattern& p, double tempo);

    bool varied() const { return vary_; }
    double fixed_tempo() const { return fixed_tempo_; }   // 0: each groove brings its own

    static std::string list(int current = -1);
    static const char* help();

private:
    GrooveChange select(int index);

    int current_ = -1;   // index in grooves(), or -1 while another pattern plays
    double fixed_tempo_ = 0;
    double own_tempo_ = 0;   // of what other() plays
    bool vary_ = false;
};

}   // namespace hotload
