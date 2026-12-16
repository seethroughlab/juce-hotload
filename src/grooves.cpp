#include "grooves.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace hotload {
namespace {

enum Key { Kick = 36, Snare = 38, Clap = 39, Hat = 42, Tom = 45, Open = 46, Crash = 49, Ride = 51 };

// One drum's line: a character per step. X hard, x normal, o softer, g a ghost; anything else is a rest. Spaces and
// bars ('|') are for reading and are skipped.
struct Line {
    int key;
    const char* steps;
};

struct Def {
    const char* name;
    const char* feel;
    double tempo;
    double beats_per_bar;
    int steps_per_beat;
    double swing;   // 0.5 is straight; 0.66 puts every second step on the triplet
    std::vector<Line> lines;
};

const std::vector<Def>& defs() {
    static const std::vector<Def> d = {
        {"four-on-the-floor", "a kick on every beat, hats on the offbeats", 124, 4, 4, 0.5,
         {{Kick, "X...X...X...X..."}, {Clap, "....x.......x..."}, {Hat, "..x...x...x....."},
          {Open, "..............o."}, {Ride, "g.g.g.g.g.g.g.g."}}},
        {"backbeat", "straight eighths, snare on two and four", 100, 4, 4, 0.5,
         {{Kick, "X.....x.X.x....."}, {Snare, "....X.......X..."}, {Hat, "x.o.x.o.x.o.x.o."}}},
        {"half-time", "the snare on three: slow and heavy at a fast tempo", 140, 4, 4, 0.5,
         {{Kick, "X.........x.....|X.....x...x..x.."}, {Snare, "........X.......|........X......g"},
          {Hat, "x.x.x.x.x.x.x.x.|x.x.x.x.x.x.x.o."}}},
        {"broken", "a broken beat with ghost notes", 92, 4, 4, 0.5,
         {{Kick, "X......x..X.....|X.x.......x..x.."}, {Snare, "....X..g.g..X..g|.g..X..g....X.g."},
          {Hat, "xgxoxgxoxgxoxgxo|xgxoxgxoxgxo..x."}, {Open, "................|............o..."}}},
        {"chopped", "a chopped-up break, busy snare, open hat at the turn", 96, 4, 4, 0.53,
         {{Kick, "X.x.......x.....|..X.....x....x.."}, {Snare, "....X..g.g..X...|.g..X.g..g..X.g."},
          {Hat, "x.x.x.x.x.x.xox.|x.x.x.x.xox.x..."}, {Open, "................|..............o."}}},
        {"shuffle", "a triplet shuffle", 98, 4, 3, 0.5,
         {{Kick, "X.....X..x..|X..x..X....."}, {Snare, "...X.....X..|...X.....X.g"},
          {Hat, "x.xx.xx.xx.x|x.xx.xx.xx.x"}}},
        {"swung sixteenths", "sixteenths with a lazy swing", 90, 4, 4, 0.62,
         {{Kick, "X..x......X..x..|X.....x...X....."}, {Snare, "....X..g....X...|....X..g..g.X..."},
          {Hat, "xoxoxoxoxoxoxoxo|xoxoxoxoxoxoxoxo"}}},
        {"rolling hats", "half-time with fast hats that roll into the next beat", 140, 4, 8, 0.5,
         {{Kick, "X...............................|X.......................X......."},
          {Snare, "................X...............|................X..............."},
          {Hat, "x...x...x...x...x...x...x.x.xxxx|x...x...x...x...x...x.x.x.xoxoxo"},
          {Open, "................................|........o......................."}}},
        {"dotted", "hats in dotted eighths across the bar (3+3+3+3+4)", 110, 4, 4, 0.5,
         {{Kick, "X.......X.x.....|X.....x...x....."}, {Snare, "....X.......X...|....X.......X..."},
          {Hat, "X..x..x..x..x...|X..x..x..x..x..."}}},
        {"gallop", "an eighth and two sixteenths, galloping", 130, 4, 4, 0.5,
         {{Kick, "X.......X.......|X.......X.x....."}, {Snare, "....X.......X...|....X.......X..."},
          {Hat, "x.xxx.xxx.xxx.xx|x.xxx.xxx.xxx.xx"}}},
        {"dense", "every sixteenth, snare rolls", 128, 4, 4, 0.5,
         {{Kick, "X..x..X...x..x..|X..x..X...x.xx.."}, {Snare, "....X..g.g.gX...|....X..g.g.gX.xx"},
          {Hat, "xoxoxoxoxoxoxoxo|xoxoxoxoxoxoxo.."}, {Open, "................|..............x."}}},
        {"sparse", "a lot of space: few hits, long sounds", 72, 4, 4, 0.5,
         {{Kick, "X.........x.....|........X......."}, {Snare, "............X...|....X..........."},
          {Ride, "x...x...x...x...|x...x...x...x..."}, {Open, "................|..........o....."},
          {Crash, "X...............|................"}}},
        {"dropped one", "nothing on the one: kick and snare together on three", 75, 4, 4, 0.6,
         {{Kick, "........X.......|........X......."}, {Snare, "........X.......|........X......."},
          {Hat, "x.x.x.x.x.x.x.x.|x.x.x.x.x.x.x.x."}, {Clap, "................|..............g."}}},
        {"steady eighths", "a straight, driving pulse", 132, 4, 4, 0.5,
         {{Kick, "X.......X.x.....|X.......X.x....."}, {Snare, "....X.......X...|....X.......X..."},
          {Hat, "x.x.x.x.x.x.x.x.|x.x.x.x.x.x.x.x."}}},
        {"toms", "a tom pattern carrying the groove", 116, 4, 4, 0.5,
         {{Kick, "X.....X...X.....|X.....X...X..x.."}, {Clap, "....x.......x...|....x.......x..."},
          {Tom, "x..x..x.x..x.x..|x..x..x.x..xxxx."}}},
        {"march", "snare rolls over a plain kick", 110, 4, 4, 0.5,
         {{Kick, "X.......X.......|X.......X......."}, {Snare, "X.xxX.x.X.xxX.x.|X.xxX.x.X.xxxxxx"},
          {Crash, "................|X..............."}}},
        {"ride", "a swung ride with feathered kick and ghosted snare", 140, 4, 3, 0.5,
         {{Ride, "x..x.xx..x.x|x..x.xx..x.x"}, {Kick, "g..g..g..g..|g..g..g..g.x"},
          {Snare, ".g....g..g..|.....g....x."}, {Hat, "...x.....x..|...x.....x.."}}},
        {"waltz", "three in a bar", 100, 3, 4, 0.5,
         {{Kick, "X...........|X.......x..."}, {Snare, "....x...x...|....x...x..."}, {Hat, "x.x.x.x.x.x.|x.x.x.x.x.o."}}},
        {"six-eight", "six eighths in two groups of three", 120, 3, 2, 0.5,
         {{Kick, "X.....|X..x.."}, {Snare, "...X..|...X.g"}, {Hat, "xooxoo|xooxoo"}}},
        {"five", "five beats in a bar", 110, 5, 4, 0.5,
         {{Kick, "X.......x.....x.....|X.....x...x...x....."}, {Snare, "....X.......X.......|....X.......X......g"},
          {Hat, "x.x.x.x.x.x.x.x.x.x.|x.x.x.x.x.x.x.x.x.x."}}},
        {"seven", "seven eighths in a bar (2+2+3)", 120, 3.5, 4, 0.5,
         {{Kick, "X.......X.....|X.......X.x..."}, {Snare, "....X.......X.|....X.......X."},
          {Hat, "x.x.x.x.x.x.x.|x.x.x.x.x.x.x."}}},
        {"stutter", "glitchy thirty-second repeats", 120, 4, 8, 0.5,
         {{Kick, "X.......X..X....................|X.......X.......X.X............."},
          {Snare, "................X.X.X...........|................X.......XXXX...."},
          {Hat, "x.......x.......x.......x.x.x.x.|x.......x.......x.......x......."}}},
        {"slow and heavy", "very slow, every hit given room", 62, 4, 4, 0.5,
         {{Kick, "X.......x.......|X.........x....."}, {Snare, "........X.......|........X......."},
          {Open, "x.......x.......|x.......x......."}, {Crash, "X...............|................"}}},
        {"fills", "a plain groove with a tom fill at the end of every bar", 104, 4, 4, 0.5,
         {{Kick, "X.....x.X.......|X.....x.X......."}, {Snare, "....X.......X...|....X.......xxX."},
          {Hat, "x.x.x.x.x.x.....|x.x.x.x.x.x....."}, {Tom, "............xxxx|..............xx"}}},
    };
    return d;
}

float velocity_of(char c) {
    switch (c) {
        case 'X': return 1.0f;
        case 'x': return 0.8f;
        case 'o': return 0.6f;
        case 'g': return 0.38f;
        default: return 0.0f;
    }
}

// The steps of a line without its spaces and bars.
std::string clean(const char* s) {
    std::string out;
    for (; *s; ++s)
        if (*s != ' ' && *s != '|') out += *s;
    return out;
}

// Where step `i` falls, in beats, with swing on every second step.
double beat_of(const Def& d, int i) {
    const double step = 1.0 / d.steps_per_beat;
    double b = i * step;
    if (i % 2 == 1) b += (d.swing - 0.5) * 2.0 * step;
    return b;
}

void add_groove(const Def& d, Pattern* p, double offset, std::uint32_t* seed, bool vary, int repeat) {
    auto rnd = [seed]() {
        *seed = *seed * 1664525u + 1013904223u;
        return double(*seed >> 8) / 16777216.0;
    };
    const double hit_len = 0.1;
    int steps = 0;
    for (const auto& line : d.lines) steps = std::max(steps, int(clean(line.steps).size()));
    const int fill_from = steps - d.steps_per_beat;   // the last beat
    const bool fill = vary && (repeat % 4 == 3);
    for (const auto& line : d.lines) {
        const std::string s = clean(line.steps);
        for (int i = 0; i < int(s.size()); ++i) {
            float v = velocity_of(s[i]);
            if (v <= 0) continue;
            if (fill && i >= fill_from && line.key != Kick) continue;   // the fill replaces the last beat
            if (vary) {
                const bool downbeat = i % d.steps_per_beat == 0;
                // Drop an offbeat hat now and then, and let every hit breathe a little.
                if (!downbeat && (line.key == Hat || line.key == Ride) && rnd() < 0.08) continue;
                v = std::clamp(v * float(0.9 + 0.2 * rnd()), 0.1f, 1.0f);
            }
            p->notes.push_back({offset + beat_of(d, i), hit_len, line.key, v});
        }
    }
    if (!vary) return;
    auto taken = [&](int key, double beat) {
        for (const auto& n : p->notes)
            if (n.key == key && std::fabs(n.beat - beat) < 1e-6) return true;
        return false;
    };
    // A ghost snare or two in empty places, and once in a while an extra kick before a downbeat.
    for (int g = 0; g < 2; ++g)
        if (rnd() < 0.5) {
            const int i = int(rnd() * steps);
            if (i % d.steps_per_beat != 0 && i < fill_from && !taken(Snare, offset + beat_of(d, i)))
                p->notes.push_back({offset + beat_of(d, i), hit_len, Snare, 0.3f});
        }
    if (rnd() < 0.35) {
        const int bar_steps = int(std::lround(d.beats_per_bar * d.steps_per_beat));
        const int i = bar_steps - 1;
        if (i > 0 && i < (fill ? fill_from : steps) && !taken(Kick, offset + beat_of(d, i))) p->notes.push_back({offset + beat_of(d, i), hit_len, Kick, 0.7f});
    }
    if (fill) {
        // A fill over the last beat: snare and tom, getting louder.
        const int n = d.steps_per_beat;
        for (int k = 0; k < n; ++k) {
            const int key = (k + repeat / 4) % 2 == 0 ? Snare : Tom;
            p->notes.push_back({offset + beat_of(d, fill_from + k), hit_len, key, 0.6f + 0.4f * float(k) / float(n)});
        }
    }
    if ((repeat == 0 || repeat == 4) && !taken(Crash, offset)) p->notes.push_back({offset, hit_len, Crash, 0.8f});
}

double length_of(const Def& d) {
    int steps = 0;
    for (const auto& line : d.lines) steps = std::max(steps, int(clean(line.steps).size()));
    return double(steps) / d.steps_per_beat;
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}   // namespace

const std::vector<GrooveInfo>& grooves() {
    static const std::vector<GrooveInfo> g = [] {
        std::vector<GrooveInfo> out;
        for (const auto& d : defs()) out.push_back({d.name, d.feel, d.tempo, d.beats_per_bar});
        return out;
    }();
    return g;
}

int find_groove(const std::string& name) {
    const std::string n = lower(name);
    const auto& d = defs();
    for (int i = 0; i < int(d.size()); ++i)
        if (lower(d[size_t(i)].name) == n) return i;
    int found = -1;
    for (int i = 0; i < int(d.size()); ++i)
        if (lower(d[size_t(i)].name).rfind(n, 0) == 0) {
            if (found >= 0) return -1;   // more than one starts that way
            found = i;
        }
    return found;
}

std::string check_grooves() {
    for (const auto& d : defs()) {
        const double bars = length_of(d) / d.beats_per_bar;
        if (std::fabs(bars - std::round(bars)) > 1e-9) return std::string(d.name) + ": not a whole number of bars";
        for (const auto& line : d.lines)
            if (std::fabs(double(clean(line.steps).size()) / d.steps_per_beat - length_of(d)) > 1e-9)
                return std::string(d.name) + ": the line for key " + std::to_string(line.key) + " is too short";
    }
    return {};
}

bool make_groove(const std::string& name, bool vary, Pattern* out) {
    const int i = find_groove(name);
    if (i < 0) return false;
    const Def& d = defs()[size_t(i)];
    Pattern p;
    p.name = d.name;
    p.beats_per_bar = d.beats_per_bar;
    const double one = length_of(d);
    const int repeats = vary ? 8 : 1;
    std::uint32_t seed = 0x9e3779b9u ^ std::uint32_t(i * 2654435761u);
    for (int r = 0; r < repeats; ++r) add_groove(d, &p, r * one, &seed, vary, r);
    p.loop_beats = one * repeats;
    std::sort(p.notes.begin(), p.notes.end(), [](const PatternNote& a, const PatternNote& b) { return a.beat < b.beat; });
    *out = std::move(p);
    return true;
}

}   // namespace hotload
