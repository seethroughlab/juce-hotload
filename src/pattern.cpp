#include "pattern.h"

#include "grooves.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <cstdint>
#include <utility>

namespace hotload {

const char* pattern_names() { return "chord, arp, bass, climb, hit, drums, kit, none, or a groove (juce-hotload grooves)"; }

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
    } else if (name == "drums") {
        // Two bars of a General MIDI groove: kick, snare and clap, closed and open hats (the closed hat after an
        // open one is where a choke group shows), a crash at the top and a tom fill at the end.
        enum { Kick = 36, Rim = 37, Snare = 38, Clap = 39, Hat = 42, LowTom = 45, OpenHat = 46, Crash = 49 };
        p.loop_beats = 8;
        auto hit = [&](double beat, int key, float vel) { p.notes.push_back({beat, 0.1, key, vel}); };
        hit(0, Crash, 0.8f);
        for (double b : {0.0, 1.5, 2.5, 4.0, 5.5, 6.75}) hit(b, Kick, b == 0.0 || b == 4.0 ? 1.0f : 0.85f);
        for (double b : {1.0, 3.0, 5.0}) hit(b, Snare, 0.9f);
        hit(7.0, Clap, 0.85f);
        hit(7.0, Snare, 0.7f);
        for (int i = 0; i < 16; ++i) {
            const double b = i * 0.5;
            if (b == 3.5 || b == 7.5) continue;
            hit(b, Hat, i % 2 == 0 ? 0.75f : 0.5f);
        }
        hit(3.5, OpenHat, 0.75f);
        hit(6.5, Rim, 0.7f);
        hit(7.5, LowTom, 0.9f);
        hit(7.75, LowTom, 0.75f);
    } else if (name == "kit") {
        // Each General MIDI drum note from 35 (acoustic bass drum) to 59 (ride 2), one per beat: hears every pad
        // a drum plugin maps, and finds notes it doesn't.
        p.loop_beats = 0;
        for (int k = 35; k <= 59; ++k) {
            p.notes.push_back({p.loop_beats, 0.1, k, 0.9f});
            p.loop_beats += 1;
        }
    } else if (name == "none") {
        p.loop_beats = 4;
    } else {
        return make_groove(name, false, out);
    }
    *out = std::move(p);
    return true;
}

void index_pattern(Pattern* p) {
    p->edges.clear();
    if (p->loop_beats <= 0) return;
    for (int i = 0; i < int(p->notes.size()); ++i) {
        const PatternNote& n = p->notes[size_t(i)];
        p->edges.push_back({n.beat, true, i});
        p->edges.push_back({std::fmod(n.beat + n.length, p->loop_beats), false, i});
    }
    std::sort(p->edges.begin(), p->edges.end(), [](const Pattern::Edge& a, const Pattern::Edge& b) { return a.at < b.at; });
}

Pattern transposed(const Pattern& p, int semitones) {
    if (semitones == 0) return p;
    Pattern out = p;
    out.notes.clear();
    for (PatternNote n : p.notes) {
        n.key += semitones;
        if (n.key >= 0 && n.key <= 127) out.notes.push_back(n);
    }
    if (!p.edges.empty()) index_pattern(&out);
    return out;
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
    if (!p.edges.empty()) {
        // Only the edges near this block, in each repeat it touches; a sample to spare on both sides.
        const double b0 = (double(sample_pos) - 1) / fpb, b1 = (double(end) + 1) / fpb;
        for (double k = std::floor(b0 / L); k * L <= b1; k += 1) {
            auto e = std::lower_bound(p.edges.begin(), p.edges.end(), b0 - k * L,
                                      [](const Pattern::Edge& x, double at) { return x.at < at; });
            for (; e != p.edges.end() && e->at + k * L <= b1; ++e) {
                const std::int64_t f = frame_of(e->at, k);
                const PatternNote& n = p.notes[size_t(e->note)];
                if (f >= sample_pos && f < end && count < max)
                    out[count++] = {static_cast<int>(f - sample_pos), e->on, n.key, n.velocity};
            }
        }
    } else for (const auto& n : p.notes) {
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

int Sequencer::next_bar(int frames, double sample_rate) const {
    if (pattern.notes.empty()) return 0;
    const double fpb = sample_rate * 60.0 / tempo;
    const double bar = pattern.beats_per_bar > 0 ? pattern.beats_per_bar : 4.0;
    double k = std::floor(double(frame) / fpb / bar);
    while (std::llround(k * bar * fpb) < frame) k += 1;
    const std::int64_t f = std::llround(k * bar * fpb) - frame;
    return f < frames ? static_cast<int>(f) : -1;
}

int Sequencer::release_held(ScheduledEvent* out, int max) {
    int count = 0;
    for (int k = 0; k < 128 && count < max; ++k)
        if (held[k] > 0) {
            out[count++] = {0, false, k, 0.0f};
            held[k] = 0;
        }
    return count;
}

void Sequencer::skip_to_bar(double sample_rate) {
    const int n = next_bar(std::numeric_limits<int>::max(), sample_rate);
    if (n <= 0) return;
    frame += n;
    beats += double(n) * tempo / (sample_rate * 60.0);
}

int Sequencer::advance(int frames, double sample_rate, ScheduledEvent* out, int max, int at, Pattern* next,
                       double next_tempo) {
    auto play = [&](int count, int from, int n) {
        const int m = schedule(pattern, frame, n, sample_rate, tempo, out + count, max - count);
        for (int i = count; i < count + m; ++i) {
            out[i].frame += from;
            held[out[i].key & 127] = out[i].on ? out[i].velocity : 0.0f;
        }
        frame += n;
        beats += double(n) * tempo / (sample_rate * 60.0);
        return count + m;
    };
    if (at < 0) return play(0, 0, frames);
    int count = play(0, 0, at);
    const double bar = pattern.beats_per_bar > 0 ? pattern.beats_per_bar : 4.0;
    const double bar_beat = std::round(double(frame) * tempo / (sample_rate * 60.0) / bar) * bar;
    if (next) {
        for (int k = 0; k < 128 && count < max; ++k)
            if (held[k] > 0) {
                out[count++] = {at, false, k, 0.0f};
                held[k] = 0;
            }
        std::swap(pattern, *next);
        frame = 0;
    }
    if (next_tempo > 0) tempo = next_tempo;
    if (!next) frame = std::llround(bar_beat * sample_rate * 60.0 / tempo);
    return play(count, at, frames - at);
}

}   // namespace hotload
