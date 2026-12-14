#pragma once
// The live audio path: the app opens the sound card and, each block, hands the work to a helper through shared
// memory (ipc.h), waiting only until the block's deadline. A late or missing helper costs silence, never a glitch
// in the app or a hang.
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "ipc.h"
#include "pattern.h"

namespace hotload {

enum class Source { Silence, Sine, Noise, Pulse };
bool parse_source(const std::string& s, Source* out);

struct LiveOptions {
    bool null_device = false;   // no sound card: a timer drives the callback (tests, CI)
    int sample_rate = 48000;
    int block = 256;            // frames per helper call
    double tempo = 120.0;
    double deadline = 0.8;      // share of each callback's duration the helper may take
    Pattern pattern;
    Source source = Source::Silence;
    int inputs = 0, outputs = 2;   // the plugin's main-bus channels
};

struct LiveStats {
    std::uint64_t blocks = 0;       // helper calls answered in time
    std::uint64_t late = 0;         // helper calls that missed the deadline (silence)
    double worst_load = 0;          // the slowest process() since the last read, as a share of its block
    double peak = 0;                // output peak since the last read
};

class LiveHost {
public:
    LiveHost();
    ~LiveHost();
    // Opens the device. `audio` must already be attached by a helper.
    bool start(const LiveOptions& o, SharedAudio* audio, std::string* error);
    void stop();
    int sample_rate() const;
    std::string device_name() const;
    // Totals, and the worst load and peak since the last call.
    LiveStats take_stats();

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}   // namespace hotload
