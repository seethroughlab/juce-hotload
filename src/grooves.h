#pragma once
// A library of drum grooves to hear a drum plugin play something more than one loop: straight and swung, half-time,
// broken beats with ghost notes, odd meters, polyrhythms, sparse and dense. Named by feel, not by genre.
//
// Every groove uses the eight core General MIDI drum notes (36 kick, 38 snare, 39 clap, 42 closed hat, 46 open hat,
// 45 tom, 49 crash, 51 ride), so a plugin with eight pads on those notes plays all of it.
#include <string>
#include <vector>

#include "pattern.h"

namespace hotload {

struct GrooveInfo {
    std::string name;
    std::string feel;      // a few words on what it is
    double tempo = 120;    // the tempo it was written for
    double beats_per_bar = 4;
};

// The grooves, in the order `next` steps through them.
const std::vector<GrooveInfo>& grooves();

// Builds a groove as a pattern. With `vary`, the pattern is eight repeats of the groove, each a little different
// (ghost notes, a dropped or added hit, a fill at the end of every fourth), so it never loops exactly; the same
// groove always varies the same way. Returns false when there is no groove called `name`.
bool make_groove(const std::string& name, bool vary, Pattern* out);

// The first mistake in the library's own tables (a line of the wrong length), or "". For the tests.
std::string check_grooves();

// The index of a groove by name (case-insensitive; a unique prefix will do), or -1.
int find_groove(const std::string& name);

}   // namespace hotload
