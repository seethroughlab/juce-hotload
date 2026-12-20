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
    std::string format;        // "VST3" | "CLAP" | "AU"
    std::string name, vendor, version;
    std::string id;            // VST3 class ID (32 hex digits) or CLAP id
    bool instrument = false;
    bool drums = false;            // it says it is a drum instrument
    int inputs = 0, outputs = 0;   // channels on the main buses
    int params = 0;
};

// What the plugin's editor asks of the window it is in (main thread).
class EditorListener {
public:
    virtual ~EditorListener() = default;
    // The editor wants a content area of w x h. Returns true when the window took that size.
    virtual bool editor_wants_size(int w, int h) = 0;
    virtual void editor_resizable_changed(bool resizable) = 0;
    // The editor went away on its own (a CLAP plugin's floating window, closed).
    virtual void editor_closed() = 0;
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

    // The plugin's own editor, all on the main thread. The host makes it (editor_create), makes a window of the
    // size it gives, puts it in the window's view (editor_attach), and later takes it down (editor_destroy).
    virtual bool has_editor() { return false; }
    virtual bool editor_create(EditorListener* listener, double scale, int* w, int* h, bool* resizable,
                               std::string* error) {
        (void)listener; (void)scale; (void)w; (void)h; (void)resizable;
        if (error) *error = "the plugin has no editor";
        return false;
    }
    // `parent` is an NSView* on macOS, an HWND on Windows.
    virtual bool editor_attach(void* parent, std::string* error) { (void)parent; (void)error; return false; }
    // The nearest size the editor can take to w x h (the user is resizing the window).
    virtual void editor_constrain(int* w, int* h) { (void)w; (void)h; }
    // The window's content area is now w x h.
    virtual void editor_set_size(int w, int h) { (void)w; (void)h; }
    // Windows: the display scale changed. Returns the editor's size at the new scale.
    virtual bool editor_set_scale(double scale, int* w, int* h) { (void)scale; (void)w; (void)h; return false; }
    virtual void editor_destroy() {}
};

// Loads the plugin in `bundle` (a .vst3 or .clap folder, or a single .vst3/.clap file). `id` picks one plugin when
// the bundle holds several; empty takes the first.
// One plugin a bundle offers, as its factory describes it: nothing is created. `categories` is the VST3
// sub-categories ("Fx|Reverb") or the CLAP features joined the same way ("audio-effect|reverb|stereo").
struct PluginClass {
    std::string name, vendor, version, id, categories;
    bool instrument = false;
    bool drums = false;
};
// The plugins in a bundle. The module stays loaded: call these in a helper that then exits.
bool describe_vst3(const std::string& bundle, std::vector<PluginClass>* out, std::string* error);
bool describe_clap(const std::string& bundle, std::vector<PluginClass>* out, std::string* error);

std::unique_ptr<Plugin> load_vst3(const std::string& bundle, const std::string& id, std::string* error);
std::unique_ptr<Plugin> load_clap(const std::string& bundle, const std::string& id, std::string* error);
#ifdef __APPLE__
// Audio Units (version 2): a .component bundle, loaded without being installed. `id` is "type subtype manufacturer".
bool describe_au(const std::string& bundle, std::vector<PluginClass>* out, std::string* error);
std::unique_ptr<Plugin> load_au(const std::string& bundle, const std::string& id, std::string* error);
#endif

}   // namespace hotload
