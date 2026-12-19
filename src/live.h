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
// deadline. Effects are not reloaded with the plugin. Each effect has a slot for as long as it is in the chain;
// the order of the slots that play is changed by a handoff (set_chain): the control thread publishes the new
// order, the audio thread takes it at a block boundary, fading out over a few milliseconds before and in after,
// and hands back the slots it let go of (take_freed). An effect that crashes or hangs is bypassed at once.
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ipc.h"
#include "pattern.h"

namespace hotload {

// What an effect hears when no instrument plays into it. Live is the sound card's input (a microphone or an
// instrument plugged in); the device listens only while it is chosen.
enum class Source { Silence, Sine, Noise, Pulse, Live };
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
constexpr int kSlots = kMaxEffects + 1;   // the effects, and an instrument in front of the plugin

class LiveHost {
public:
    LiveHost();
    ~LiveHost();
    // Opens the device and plays `first` (already attached by its helper). `slots` are the effects (each attached
    // too; at most kSlots), slot i being slots[i]; `order` the slots played, in turn;
    // `front` the slot of an instrument that plays the notes into the plugin, or -1 (the plugin plays them itself).
    bool start(const LiveOptions& o, LiveTarget first, const std::vector<LiveTarget>& slots,
               const std::vector<int>& order, std::string* error, int front = -1);
    // Stops sending blocks to the effect in `slot`, at once: the plugin's sound goes past it. For an effect that
    // crashed or hangs; set_effect_bypass(slot, false) undoes it.
    void bypass_effect(int slot);
    void set_effect_bypass(int slot, bool bypassed);
    // Blocks the effect in `slot` has answered in time, since it was put there.
    std::uint64_t effect_answered(int slot) const;
    // The slowest block of that effect since the last read, as a share of its block.
    double take_effect_load(int slot);

    // A new chain: the slots to play, in turn; `added` (by slot, empty audio for none) are the slots newly filled,
    // `freed` (a bit per slot) those let go of. Returns false while an earlier change has not been taken yet.
    bool set_chain(const std::vector<int>& order, const LiveTarget (&added)[kSlots], std::uint32_t freed,
                   int front = -1);
    // Whether the last set_chain has been taken by the audio thread.
    bool chain_applied() const;
    // The slots the audio thread has let go of since the last call (a bit per slot): their helpers can be stopped.
    std::uint32_t take_freed();
    void stop();
    // Swaps in another helper. Returns false if a swap is still under way.
    bool swap_to(LiveTarget next);
    // The helper the last swap retired, once the audio thread no longer touches it; empty audio otherwise.
    LiveTarget take_retired();
    bool swapping() const;
    // What an effect hears from the next block. Choosing Live opens the sound card's input (the device is opened
    // again, so the sound stops for a moment); choosing anything else after Live closes it again. Returns false,
    // with `error` set and the input as it was, when the input can't be opened. From the control thread.
    bool set_source(Source s, std::string* error);
    Source source() const;
    int sample_rate() const;
    std::string device_name() const;
    LiveStats take_stats();

    // From the next bar, plays `pattern` (null: keep the current one) at `tempo` (<= 0: keep it). A change asked for
    // before the last one has happened replaces it. Call from one thread.
    void change_at_next_bar(const Pattern* pattern, double tempo);
    // Stops the pattern (and the test signal) at once, or carries on from the same place. Held notes end; what is
    // ringing rings out, and notes played by hand are still heard. A change asked for meanwhile happens right away.
    void set_paused(bool paused);
    bool paused() const;
    std::uint64_t changes() const;   // how many have happened

    // A note played by hand, on top of the pattern, heard from the next block. From any thread.
    void play_note(bool on, int key, float velocity);

    // What went into the plugin lately: the last note-ons, oldest first, and where the beat is.
    struct PlayedNote {
        std::uint64_t number = 0;   // counts up from 1
        int key = 0;
        float velocity = 0;
        bool live = false;          // by hand, not from the pattern
    };
    std::vector<PlayedNote> played() const;
    double beats() const;

    // What has been heard: the last `seconds` (at most kKeptSeconds) as interleaved stereo. While it plays, or after.
    static constexpr int kKeptSeconds = 300;
    std::vector<float> heard(double seconds) const;
    double tempo() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}   // namespace hotload
