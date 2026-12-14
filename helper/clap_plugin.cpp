// Hosting one CLAP plugin: the entry, its factory, the plugin, state and processing.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <clap/clap.h>

#include "module.h"
#include "plugin.h"

namespace hotload {

namespace {

// --- streams for the state extension ------------------------------------------------------------------------------

struct OutStream {
    clap_ostream s{};
    std::vector<std::uint8_t>* out = nullptr;
    OutStream(std::vector<std::uint8_t>* o) : out(o) {
        s.ctx = this;
        s.write = [](const clap_ostream* st, const void* buf, uint64_t n) -> int64_t {
            auto* self = static_cast<OutStream*>(st->ctx);
            const auto* b = static_cast<const std::uint8_t*>(buf);
            self->out->insert(self->out->end(), b, b + n);
            return static_cast<int64_t>(n);
        };
    }
};

struct InStream {
    clap_istream s{};
    const std::vector<std::uint8_t>* in = nullptr;
    size_t at = 0;
    InStream(const std::vector<std::uint8_t>* i) : in(i) {
        s.ctx = this;
        s.read = [](const clap_istream* st, void* buf, uint64_t n) -> int64_t {
            auto* self = static_cast<InStream*>(st->ctx);
            const size_t k = static_cast<size_t>(std::min<uint64_t>(n, self->in->size() - self->at));
            if (k) std::memcpy(buf, self->in->data() + self->at, k);
            self->at += k;
            return static_cast<int64_t>(k);
        };
    }
};

// --- event lists ---------------------------------------------------------------------------------------------------

struct InEvents {
    clap_input_events list{};
    std::vector<clap_event_note> notes;
    InEvents() {
        list.ctx = this;
        list.size = [](const clap_input_events* l) -> uint32_t {
            return static_cast<uint32_t>(static_cast<InEvents*>(l->ctx)->notes.size());
        };
        list.get = [](const clap_input_events* l, uint32_t i) -> const clap_event_header* {
            auto* self = static_cast<InEvents*>(l->ctx);
            return i < self->notes.size() ? &self->notes[i].header : nullptr;
        };
    }
};

struct OutEvents {
    clap_output_events list{};
    OutEvents() {
        list.ctx = this;
        list.try_push = [](const clap_output_events*, const clap_event_header*) -> bool { return true; };
    }
};

// --- the plugin ----------------------------------------------------------------------------------------------------

class ClapPlugin final : public Plugin {
public:
    ClapPlugin() {
        host_.clap_version = CLAP_VERSION;
        host_.host_data = this;
        host_.name = "juce-hotload";
        host_.vendor = "juce-hotload";
        host_.url = "https://github.com/seethroughlab/juce-hotload";
        host_.version = "0.0.1";
        host_.get_extension = [](const clap_host*, const char*) -> const void* { return nullptr; };
        host_.request_restart = [](const clap_host*) {};
        host_.request_process = [](const clap_host*) {};
        host_.request_callback = [](const clap_host*) {};
    }

    ~ClapPlugin() override {
        deactivate();
        if (plugin_) plugin_->destroy(plugin_);
        if (entry_) entry_->deinit();
        // The module stays loaded: the helper exits instead of unloading plugin code.
    }

    bool load(const std::string& bundle, const std::string& want_id, std::string* error) {
        auto fail = [&](const std::string& e) {
            if (error) *error = e;
            return false;
        };
        if (!open_module(bundle, &module_, error)) return false;
        entry_ = static_cast<const clap_plugin_entry*>(find_symbol(module_, "clap_entry"));
        if (!entry_) return fail("not a CLAP: no clap_entry in " + module_.binary);
        if (!entry_->init(bundle.c_str())) {
            entry_ = nullptr;
            return fail("the CLAP entry failed to initialize");
        }
        auto* factory = static_cast<const clap_plugin_factory*>(entry_->get_factory(CLAP_PLUGIN_FACTORY_ID));
        if (!factory) return fail("the CLAP has no plugin factory");
        const clap_plugin_descriptor* chosen = nullptr;
        for (uint32_t i = 0, n = factory->get_plugin_count(factory); i < n; ++i) {
            const auto* d = factory->get_plugin_descriptor(factory, i);
            if (!d || !d->id) continue;
            if (!want_id.empty() && want_id != d->id) continue;
            chosen = d;
            break;
        }
        if (!chosen) return fail(want_id.empty() ? "the CLAP has no plugins" : "no plugin with ID " + want_id);
        info_.format = "CLAP";
        info_.id = chosen->id;
        info_.name = chosen->name ? chosen->name : "";
        info_.vendor = chosen->vendor ? chosen->vendor : "";
        info_.version = chosen->version ? chosen->version : "";
        for (const char* const* f = chosen->features; f && *f; ++f)
            if (std::strcmp(*f, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0) info_.instrument = true;

        plugin_ = factory->create_plugin(factory, &host_, chosen->id);
        if (!plugin_) return fail("cannot create the plugin");
        if (!plugin_->init(plugin_)) {
            plugin_->destroy(plugin_);
            plugin_ = nullptr;
            return fail("the plugin failed to initialize");
        }
        state_ = static_cast<const clap_plugin_state*>(plugin_->get_extension(plugin_, CLAP_EXT_STATE));
        if (auto* params = static_cast<const clap_plugin_params*>(plugin_->get_extension(plugin_, CLAP_EXT_PARAMS)))
            info_.params = static_cast<int>(params->count(plugin_));
        if (auto* ports = static_cast<const clap_plugin_audio_ports*>(
                plugin_->get_extension(plugin_, CLAP_EXT_AUDIO_PORTS))) {
            clap_audio_port_info pi{};
            if (ports->count(plugin_, true) > 0 && ports->get(plugin_, 0, true, &pi)) info_.inputs = static_cast<int>(pi.channel_count);
            if (ports->count(plugin_, false) > 0 && ports->get(plugin_, 0, false, &pi)) info_.outputs = static_cast<int>(pi.channel_count);
        }
        return true;
    }

    const PluginInfo& info() const override { return info_; }

    bool activate(double sample_rate, int max_block, bool, std::string* error) override {
        deactivate();
        if (!plugin_->activate(plugin_, sample_rate, 1, static_cast<uint32_t>(max_block))) {
            if (error) *error = "the plugin would not activate";
            return false;
        }
        active_ = true;
        processing_ = false;
        sample_rate_ = sample_rate;
        return true;
    }

    void deactivate() override {
        if (!active_) return;
        if (processing_) plugin_->stop_processing(plugin_);
        plugin_->deactivate(plugin_);
        active_ = processing_ = false;
    }

    void process(const float* const* in, float* const* out, int frames, const std::vector<NoteEvent>& notes,
                 const Transport& t) override {
        if (!active_) return;
        if (!processing_) processing_ = plugin_->start_processing(plugin_);
        events_.notes.clear();
        for (const auto& n : notes) {
            clap_event_note e{};
            e.header.size = sizeof e;
            e.header.time = n.frame;
            e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            e.header.type = static_cast<uint16_t>(n.on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF);
            e.note_id = -1;
            e.port_index = 0;
            e.channel = static_cast<int16_t>(n.channel);
            e.key = static_cast<int16_t>(n.key);
            e.velocity = n.velocity;
            events_.notes.push_back(e);
        }
        clap_audio_buffer inbuf{}, outbuf{};
        inbuf.data32 = const_cast<float**>(in);
        inbuf.channel_count = static_cast<uint32_t>(info_.inputs);
        outbuf.data32 = const_cast<float**>(out);
        outbuf.channel_count = static_cast<uint32_t>(info_.outputs);

        clap_event_transport tr{};
        tr.header.size = sizeof tr;
        tr.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        tr.header.type = CLAP_EVENT_TRANSPORT;
        tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE |
                   (t.playing ? CLAP_TRANSPORT_IS_PLAYING : 0);
        tr.song_pos_beats = static_cast<clap_beattime>(t.beats * CLAP_BEATTIME_FACTOR);
        tr.tempo = t.tempo;
        tr.tsig_num = static_cast<uint16_t>(t.numerator);
        tr.tsig_denom = static_cast<uint16_t>(t.denominator);

        clap_process p{};
        p.steady_time = t.sample_pos;
        p.frames_count = static_cast<uint32_t>(frames);
        p.transport = &tr;
        p.audio_inputs = info_.inputs > 0 ? &inbuf : nullptr;
        p.audio_inputs_count = info_.inputs > 0 ? 1 : 0;
        p.audio_outputs = info_.outputs > 0 ? &outbuf : nullptr;
        p.audio_outputs_count = info_.outputs > 0 ? 1 : 0;
        p.in_events = &events_.list;
        p.out_events = &out_events_.list;
        plugin_->process(plugin_, &p);
    }

    bool save_state(std::vector<std::uint8_t>* out) override {
        out->clear();
        if (!state_) return false;
        OutStream s(out);
        return state_->save(plugin_, &s.s);
    }

    bool load_state(const std::vector<std::uint8_t>& in) override {
        if (!state_) return false;
        InStream s(&in);
        return state_->load(plugin_, &s.s);
    }

private:
    Module module_;
    clap_host host_{};
    const clap_plugin_entry* entry_ = nullptr;
    const clap_plugin* plugin_ = nullptr;
    const clap_plugin_state* state_ = nullptr;
    bool active_ = false, processing_ = false;
    double sample_rate_ = 48000;
    InEvents events_;
    OutEvents out_events_;
    PluginInfo info_;
};

}   // namespace

std::unique_ptr<Plugin> load_clap(const std::string& bundle, const std::string& id, std::string* error) {
    auto p = std::make_unique<ClapPlugin>();
    if (!p->load(bundle, id, error)) return nullptr;
    return p;
}

}   // namespace hotload
