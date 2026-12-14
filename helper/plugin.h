#pragma once
// One loaded plugin, whatever its format. The helper process owns exactly one, and exits when it is done with it:
// a plugin's code is never unloaded in place (see the design doc: a new build gets a new helper).
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hotload {

struct NoteEvent {
    std::uint32_t frame = 0;   // offset into the block
    bool on = true;
    int key = 60;              // MIDI note number
    int channel = 0;
    float velocity = 0.8f;     // 0..1
};

struct Transport {
    bool playing = true;
    double tempo = 120.0;
    double beats = 0.0;        // position at the block's start, in quarter notes
    int numerator = 4, denominator = 4;
    std::int64_t sample_pos = 0;
};

struct PluginInfo {
    std::string format;        // "VST3" | "CLAP"
    std::string name, vendor, version;
    std::string id;            // VST3 class ID (32 hex digits) or CLAP id
    bool instrument = false;
    int inputs = 0, outputs = 0;   // channels on the main buses
    int params = 0;
};

class Plugin {
public:
    virtual ~Plugin() = default;
    virtual const PluginInfo& info() const = 0;
    // Prepares for processing; may be called again with other settings.
    virtual bool activate(double sample_rate, int max_block, bool offline, std::string* error) = 0;
    virtual void deactivate() = 0;
    // Planar buffers: `in` has info().inputs channels (may be null when 0), `out` has info().outputs.
    virtual void process(const float* const* in, float* const* out, int frames, const std::vector<NoteEvent>& notes,
                         const Transport& transport) = 0;
    // The whole state, as the plugin saves it (for VST3: component and controller, packed together).
    virtual bool save_state(std::vector<std::uint8_t>* out) = 0;
    virtual bool load_state(const std::vector<std::uint8_t>& in) = 0;
};

// Loads the plugin in `bundle` (a .vst3 or .clap folder, or a single .vst3/.clap file). `id` picks one plugin when
// the bundle holds several; empty takes the first.
std::unique_ptr<Plugin> load_vst3(const std::string& bundle, const std::string& id, std::string* error);
std::unique_ptr<Plugin> load_clap(const std::string& bundle, const std::string& id, std::string* error);

}   // namespace hotload
