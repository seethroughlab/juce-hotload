#include "pattern.h"

#include <cmath>

namespace hotload {

const char* pattern_names() { return "chord, arp, bass, climb, hit, none"; }

bool make_pattern(const std::string& name, Pattern* out) {
    Pattern p;
    p.name = name;
    if (name == "chord") {
        // A held chord per bar: C, A minor, F, G.
        const int chords[4][3] = {{60, 64, 67}, {57, 60, 64}, {53, 57, 60}, {55, 59, 62}};
        p.loop_beats = 16;
        for (int bar = 0; bar < 4; ++bar)
            for (int k : chords[bar]) p.notes.push_back({bar * 4.0, 3.75, k, 0.7f});
    } else if (name == "arp") {
        // Sixteenth notes up and down a C major seventh, two octaves.
        const int up[] = {48, 52, 55, 59, 60, 64, 67, 71, 72, 71, 67, 64, 60, 59, 55, 52};
        p.loop_beats = 4;
        for (int i = 0; i < 16; ++i) p.notes.push_back({i * 0.25, 0.2, up[i], i % 4 == 0 ? 0.85f : 0.6f});
    } else if (name == "bass") {
        // Two bars of eighth notes, root and octave, moving C to F.
        const int line[] = {36, 36, 48, 36, 36, 43, 46, 48, 41, 41, 53, 41, 41, 48, 51, 43};
        p.loop_beats = 8;
        for (int i = 0; i < 16; ++i) p.notes.push_back({i * 0.5, 0.4, line[i], i % 2 == 0 ? 0.85f : 0.65f});
    } else if (name == "climb") {
        // One note per beat in minor thirds from C1 to C7: finds the register where something misbehaves.
        p.loop_beats = 0;
        for (int k = 24; k <= 96; k += 3) {
            p.notes.push_back({p.loop_beats, 0.9, k, 0.75f});
            p.loop_beats += 1;
        }
    } else if (name == "hit") {
        // A short, loud note on every beat: transients and envelopes.
        p.loop_beats = 4;
        for (int i = 0; i < 4; ++i) p.notes.push_back({double(i), 0.1, 60, 1.0f});
    } else if (name == "none") {
        p.loop_beats = 4;
    } else {
        return false;
    }
    *out = std::move(p);
    return true;
}

int schedule(const Pattern& p, std::int64_t sample_pos, int frames, double sample_rate, double tempo,
             ScheduledEvent* out, int max) {
    if (p.notes.empty() || p.loop_beats <= 0 || frames <= 0) return 0;
    const double fpb = sample_rate * 60.0 / tempo;   // frames per beat
    const double L = p.loop_beats;
    const std::int64_t end = sample_pos + frames;
    int count = 0;
    // The sample where the k-th repeat of a point `at` beats into the loop falls.
    auto frame_of = [&](double at, double k) { return static_cast<std::int64_t>(std::llround((at + k * L) * fpb)); };
    auto emit = [&](double at, bool on, const PatternNote& n) {
        double k = std::floor((double(sample_pos) / fpb - at) / L);
        while (frame_of(at, k) < sample_pos) k += 1;
        while (frame_of(at, k - 1) >= sample_pos) k -= 1;
        const std::int64_t f = frame_of(at, k);
        if (f >= end || count >= max) return;
        out[count++] = {static_cast<int>(f - sample_pos), on, n.key, n.velocity};
    };
    for (const auto& n : p.notes) {
        emit(n.beat, true, n);
        emit(std::fmod(n.beat + n.length, L), false, n);
    }
    // Insertion sort by frame; a note-off before a note-on at the same frame, so a repeated key retriggers.
    for (int i = 1; i < count; ++i) {
        const ScheduledEvent e = out[i];
        int j = i - 1;
        while (j >= 0 && (out[j].frame > e.frame || (out[j].frame == e.frame && out[j].on && !e.on))) {
            out[j + 1] = out[j];
            --j;
        }
        out[j + 1] = e;
    }
    return count;
}

}   // namespace hotload
