#pragma once
// The live audio path: the app opens the sound card and, each block, hands the work to a helper through shared
// memory (ipc.h), waiting only until the block's deadline. A late or missing helper costs silence, never a glitch
// in the app or a hang.
//
// A new build is swapped in without a gap: the new helper starts receiving blocks alongside the old one, the notes
// being held are played again on it, and the output crossfades from old to new over a few milliseconds. The old
// helper is then handed back (take_retired) to be stopped.
//
// Effects can follow the plugin: each in its own helper, each block passed from one to the next within the same
// deadline. The chain is fixed when the host starts (effects are not reloaded); an effect that crashes or hangs is
// bypassed.
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ipc.h"
#include "pattern.h"

namespace hotload {

enum class Source { Silence, Sine, Noise, Pulse };
bool parse_source(const std::string& s, Source* out);
const char* source_name(Source s);

struct LiveOptions {
    bool null_device = false;   // no sound card: a timer drives the callback (tests, CI)
    int sample_rate = 48000;
    int block = 256;            // frames per helper call
    double tempo = 120.0;
    double deadline = 0.8;      // share of each callback's duration the helper may take
    double crossfade = 0.03;    // seconds, when a new build is swapped in
    Pattern pattern;
    Source source = Source::Silence;
    // When not set, the first build picks: a chord pattern for an instrument, a pulse into an effect.
    bool pattern_set = false, source_set = false;
};

struct LiveStats {
    std::uint64_t blocks = 0;       // helper calls answered in time, since start
    std::uint64_t late = 0;         // helper calls that missed the deadline (silence), since start
    std::uint64_t swaps = 0;        // builds swapped in, since start
    double worst_load = 0;          // the slowest process() since the last read, as a share of its block
    double peak = 0;                // output peak since the last read
    std::uint64_t current_blocks = 0;   // answered in time by the helper playing now
};

// One helper's audio: its shared memory and its plugin's channel counts. Owned by the caller.
struct LiveTarget {
    SharedAudio* audio = nullptr;
    int inputs = 0, outputs = 2;
};

constexpr int kMaxEffects = 8;

class LiveHost {
public:
    LiveHost();
    ~LiveHost();
    // Opens the device and plays `first` (already attached by its helper), through the effects in `chain` (each
    // attached too; at most kMaxEffects).
    bool start(const LiveOptions& o, LiveTarget first, const std::vector<LiveTarget>& chain, std::string* error);
    // Stops sending blocks to effect `i` of the chain, for good: the plugin's sound goes past it.
    void bypass_effect(int i);
    // Blocks effect `i` has answered in time, since start.
    std::uint64_t effect_answered(int i) const;
    void stop();
    // Swaps in another helper. Returns false if a swap is still under way.
    bool swap_to(LiveTarget next);
    // The helper the last swap retired, once the audio thread no longer touches it; empty audio otherwise.
    LiveTarget take_retired();
    bool swapping() const;
    int sample_rate() const;
    std::string device_name() const;
    LiveStats take_stats();

    // From the next bar, plays `pattern` (null: keep the current one) at `tempo` (<= 0: keep it). A change asked for
    // before the last one has happened replaces it. Call from one thread.
    void change_at_next_bar(const Pattern* pattern, double tempo);
    std::uint64_t changes() const;   // how many have happened

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}   // namespace hotload
