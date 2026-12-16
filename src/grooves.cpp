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
    void (*build)(Pattern*) = nullptr;   // written out in code instead of lines; `bars` long, and never varied
    int bars = 0;
};

// Sixteen bars that never settle: ratchets, rolls that speed up and slow down, drop-outs, a half-time lurch, and a
// phrase five sixteenths long that walks across the bar lines.
void build_bonkers(Pattern* p) {
    auto hit = [p](double beat, int key, float v, double length = 0.1) {
        for (auto& n : p->notes)
            if (n.key == key && std::fabs(n.beat - beat) < 1e-4) {
                n.velocity = std::max(n.velocity, v);
                return;
            }
        p->notes.push_back({beat, length, key, v});
    };
    // `n` hits over `length` beats, from velocity a to b. curve < 1 speeds up, > 1 slows down.
    auto roll = [&](double beat, double length, int n, int key, float a, float b, double curve = 1.0) {
        for (int i = 0; i < n; ++i) {
            const double at = std::pow(double(i) / n, curve), next = std::pow(double(i + 1) / n, curve);
            hit(beat + at * length, key, a + (b - a) * float(i) / float(std::max(1, n - 1)),
                std::min(0.1, 0.8 * (next - at) * length));
        }
    };
    auto hats = [&](double bar, double from, double to) {
        for (double b = from; b < to - 1e-9; b += 0.5) {
            hit(bar + b, Hat, 0.75f);
            hit(bar + b + 0.25, Hat, 0.4f);
        }
    };
    auto brk = [&](double b) {
        for (double k : {0.0, 0.5, 2.5, 2.75}) hit(b + k, Kick, k == 0 ? 1.0f : 0.85f);
        hit(b + 1, Snare, 1.0f);
        hit(b + 3, Snare, 1.0f);
        for (double g : {1.75, 2.25, 3.75}) hit(b + g, Snare, 0.4f);
    };
    double b = 0;   // 1-2: the break, so there is something to lose
    hit(b, Crash, 1.0f);
    brk(b); hats(b, 0, 4);
    b = 4;
    brk(b); hats(b, 0, 3);
    roll(b + 3, 1, 12, Hat, 0.4f, 0.9f);
    hit(b + 3.5, Clap, 0.9f);
    b = 8;   // 3: kicks that ratchet
    hit(b, Kick, 1.0f); hit(b + 1, Snare, 1.0f); hit(b + 3, Snare, 1.0f); hit(b + 1.5, Open, 0.8f);
    roll(b + 2, 0.5, 4, Kick, 0.7f, 1.0f);
    roll(b + 3.5, 0.5, 6, Kick, 0.6f, 1.0f);
    hats(b, 0, 2);
    b = 12;   // 4: one snare roll, speeding up
    hit(b, Kick, 1.0f); hit(b + 0.75, Kick, 0.8f); hit(b, Clap, 0.8f);
    roll(b + 1, 3, 28, Snare, 0.3f, 1.0f, 0.55);
    b = 16;   // 5: threes against fours
    hit(b, Crash, 1.0f);
    for (int i = 0; i < 6; ++i) hit(b + i * 0.75, i % 2 ? int(Snare) : int(Kick), 1.0f);
    roll(b, 4, 24, Hat, 0.7f, 0.5f);
    b = 20;   // 6: snare and tom trade triplets
    hit(b, Kick, 1.0f); hit(b + 1, Snare, 1.0f); hit(b + 1.5, Kick, 0.9f);
    for (int i = 0; i < 12; ++i) hit(b + 2 + i / 6.0, (i / 3) % 2 ? int(Tom) : int(Snare), 0.6f + 0.4f * float(i % 3 == 0));
    b = 24;   // 7: machine gun
    roll(b, 1, 8, Kick, 1.0f, 0.7f);
    hit(b + 1, Snare, 1.0f); hit(b + 1, Clap, 1.0f);
    roll(b + 2, 0.5, 6, Kick, 0.8f, 1.0f);
    roll(b + 2.5, 0.5, 8, Hat, 0.9f, 0.4f);
    hit(b + 3, Snare, 1.0f); hit(b + 3.5, Open, 1.0f);
    b = 28;   // 8: the floor goes
    hit(b, Kick, 1.0f); hit(b, Crash, 0.9f); hit(b + 1.5, Clap, 1.0f);
    roll(b + 3, 1, 20, Hat, 0.2f, 1.0f, 0.6);
    for (b = 32; b < 40; b += 4) {   // 9-10: half-time, enormous
        hit(b, Kick, 1.0f); hit(b + 0.75, Kick, 0.8f); hit(b + 2, Snare, 1.0f); hit(b + 2, Clap, 1.0f);
        hit(b + 2.75, Kick, 0.9f); hit(b + 3.25, Kick, 0.9f);
        for (int i = 0; i < 4; ++i) hit(b + i, Ride, 0.8f);
        roll(b + (b < 34 ? 3 : 1), 1, 5, Hat, 0.9f, 0.5f);
        roll(b + (b < 34 ? 1 : 3), 0.5, 7, Tom, 0.5f, 1.0f);
    }
    hit(32, Crash, 1.0f);
    for (int i = 0; i < 6; ++i) {   // 11-12: a phrase of five sixteenths, over the bar lines
        b = 40 + i * 1.25;
        hit(b, Kick, 1.0f); hit(b + 0.25, Hat, 0.7f); hit(b + 0.5, Snare, 1.0f);
        hit(b + 0.75, Hat, 0.7f); hit(b + 1.0, i % 2 ? int(Tom) : int(Open), 0.8f);
    }
    roll(47.5, 0.5, 5, Snare, 0.6f, 1.0f);
    for (b = 48; b < 56; b += 4) {   // 13-14: everything at once
        const char* line = b < 50 ? "KKSKKSKTKSKKSTSK" : "KSKKSKTTKKSKSSKS";
        for (int i = 0; i < 16; ++i)
            hit(b + i * 0.25, line[i] == 'K' ? int(Kick) : line[i] == 'S' ? int(Snare) : int(Tom), i % 4 == 0 ? 1.0f : 0.8f);
        roll(b, 4, 32, Hat, 0.8f, 0.5f);
        hit(b + 1, Clap, 1.0f);
        hit(b + 3, Clap, 1.0f);
    }
    hit(48, Crash, 1.0f);
    b = 56;   // 15: the needle sticks, twice as fast each beat
    for (int i = 0; i < 4; ++i) {
        const int n = 2 << i;
        roll(b + i, 1, n, Kick, i < 2 ? 1.0f : 0.6f, i < 2 ? 0.9f : 0.5f);
        // The last two beats alternate kick and snare rather than stacking them.
        roll(b + i + (i >= 2 ? 0.5 / n : 0.0), 1, n, Snare, 0.5f, 0.65f);
    }
    b = 60;   // 16: a hole, then a roll running down, and a pickup
    hit(b, Crash, 1.0f);
    hit(b, Kick, 1.0f);
    roll(b + 1, 2, 18, Snare, 1.0f, 0.5f, 1.8);
    for (int i = 0; i < 3; ++i) hit(b + 3 + i / 3.0, Kick, 0.8f + 0.1f * float(i));
    hit(b + 3 + 2 / 3.0, Tom, 1.0f);
}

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
        {"bonkers", "sixteen bars that never settle: ratchets, rolls, drop-outs, a half-time lurch", 170, 4, 4, 0.5,
         {}, build_bonkers, 16},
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
    if (d.build) return d.bars * d.beats_per_bar;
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
    const int repeats = vary && !d.build ? 8 : 1;
    std::uint32_t seed = 0x9e3779b9u ^ std::uint32_t(i * 2654435761u);
    if (d.build) d.build(&p);
    else for (int r = 0; r < repeats; ++r) add_groove(d, &p, r * one, &seed, vary, r);
    p.loop_beats = one * repeats;
    std::sort(p.notes.begin(), p.notes.end(), [](const PatternNote& a, const PatternNote& b) { return a.beat < b.beat; });
    *out = std::move(p);
    return true;
}

}   // namespace hotload
