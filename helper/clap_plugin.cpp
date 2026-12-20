// Hosting one CLAP plugin: the entry, its factory, the plugin, state and processing.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <clap/clap.h>

#include "module.h"
#include "plugin.h"
#include "ui.h"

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
        host_.get_extension = [](const clap_host*, const char* id) -> const void* {
            if (std::strcmp(id, CLAP_EXT_GUI) == 0) return &kHostGui;
            if (std::strcmp(id, CLAP_EXT_THREAD_CHECK) == 0) return &kThreadCheck;
#if defined(__linux__)
            if (std::strcmp(id, CLAP_EXT_POSIX_FD_SUPPORT) == 0) return &kFdSupport;
            if (std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) == 0) return &kTimerSupport;
#endif
            return nullptr;
        };
        host_.request_restart = [](const clap_host*) {};
        host_.request_process = [](const clap_host*) {};
        // on_main_thread, from the helper's message loop; never after the plugin is gone.
        host_.request_callback = [](const clap_host* h) {
            auto* self = static_cast<ClapPlugin*>(h->host_data);
            ui::post([self, alive = self->alive_] {
                if (alive->load() && self->plugin_) self->plugin_->on_main_thread(self->plugin_);
            });
        };
    }

    ~ClapPlugin() override {
        editor_destroy();
#if defined(__linux__)
        for (auto& [fd, id] : fds_) ui::stop(id);
        for (auto& [t, id] : timers_) ui::stop(id);
        fds_.clear();
        timers_.clear();
#endif
        alive_->store(false);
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
            else if (std::strcmp(*f, CLAP_PLUGIN_FEATURE_DRUM_MACHINE) == 0 || std::strcmp(*f, CLAP_PLUGIN_FEATURE_DRUM) == 0)
                info_.drums = true;

        plugin_ = factory->create_plugin(factory, &host_, chosen->id);
        if (!plugin_) return fail("cannot create the plugin");
        if (!plugin_->init(plugin_)) {
            plugin_->destroy(plugin_);
            plugin_ = nullptr;
            return fail("the plugin failed to initialize");
        }
        state_ = static_cast<const clap_plugin_state*>(plugin_->get_extension(plugin_, CLAP_EXT_STATE));
        gui_ = static_cast<const clap_plugin_gui*>(plugin_->get_extension(plugin_, CLAP_EXT_GUI));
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

    // --- the editor (embedded in the host's window, never floating) ---

#if defined(__APPLE__)
    static constexpr const char* kApi = CLAP_WINDOW_API_COCOA;
#elif defined(_WIN32)
    static constexpr const char* kApi = CLAP_WINDOW_API_WIN32;
#else
    static constexpr const char* kApi = CLAP_WINDOW_API_X11;
#endif

    bool has_editor() override { return gui_ != nullptr; }

    bool editor_create(EditorListener* listener, double scale, int* w, int* h, bool* resizable,
                       std::string* error) override {
        auto fail = [&](const std::string& e) {
            editor_destroy();
            if (error) *error = e;
            return false;
        };
        editor_destroy();
        if (!gui_) return fail("the plugin has no editor");
        if (!gui_->is_api_supported(plugin_, kApi, false))
            return fail(std::string("the plugin's editor cannot be embedded in a ") + kApi + " window");
        if (!gui_->create(plugin_, kApi, false)) return fail("the plugin did not create its editor");
        gui_created_ = true;
        listener_ = listener;
#if defined(_WIN32)
        gui_->set_scale(plugin_, scale);   // macOS sizes are in points: the scale is not the host's to set
#else
        (void)scale;
#endif
        uint32_t uw = 0, uh = 0;
        if (gui_->get_size(plugin_, &uw, &uh) && uw > 0 && uh > 0) {
            *w = static_cast<int>(uw);
            *h = static_cast<int>(uh);
        } else {
            *w = 400;
            *h = 300;
        }
        *resizable = gui_->can_resize(plugin_);
        return true;
    }

    bool editor_attach(void* parent, std::string* error) override {
        if (!gui_created_) return false;
        clap_window win{};
        win.api = kApi;
        win.ptr = parent;
        if (!gui_->set_parent(plugin_, &win)) {
            if (error) *error = "the plugin's editor would not open in the window";
            return false;
        }
        gui_->show(plugin_);
        return true;
    }

    void editor_constrain(int* w, int* h) override {
        if (!gui_created_) return;
        uint32_t uw = static_cast<uint32_t>(std::max(*w, 1)), uh = static_cast<uint32_t>(std::max(*h, 1));
        if (gui_->adjust_size(plugin_, &uw, &uh)) {
            *w = static_cast<int>(uw);
            *h = static_cast<int>(uh);
        }
    }

    void editor_set_size(int w, int h) override {
        if (gui_created_)
            gui_->set_size(plugin_, static_cast<uint32_t>(std::max(w, 1)), static_cast<uint32_t>(std::max(h, 1)));
    }

    bool editor_set_scale(double scale, int* w, int* h) override {
        if (!gui_created_ || !gui_->set_scale(plugin_, scale)) return false;
        uint32_t uw = 0, uh = 0;
        if (!gui_->get_size(plugin_, &uw, &uh)) return false;
        *w = static_cast<int>(uw);
        *h = static_cast<int>(uh);
        return true;
    }

    void editor_destroy() override {
        if (gui_created_) {
            gui_->hide(plugin_);
            gui_->destroy(plugin_);
        }
        gui_created_ = false;
        listener_ = nullptr;
    }

private:
    static ClapPlugin* of(const clap_host* h) { return static_cast<ClapPlugin*>(h->host_data); }

    // The host's extensions, on the main thread (thread_check excepted).
    static void gui_hints_changed(const clap_host* h) {
        auto* self = of(h);
        if (self->listener_ && self->gui_created_)
            self->listener_->editor_resizable_changed(self->gui_->can_resize(self->plugin_));
    }
    static bool gui_request_resize(const clap_host* h, uint32_t w, uint32_t hh) {
        auto* self = of(h);
        return self->listener_ && self->listener_->editor_wants_size(static_cast<int>(w), static_cast<int>(hh));
    }
    static bool gui_request_show(const clap_host* h) { return of(h)->listener_ != nullptr; }   // shown already
    static bool gui_request_hide(const clap_host*) { return false; }
    static void gui_closed(const clap_host* h, bool) {
        auto* self = of(h);
        if (self->listener_) self->listener_->editor_closed();
    }
    static bool is_main_thread(const clap_host* h) { return std::this_thread::get_id() == of(h)->main_thread_; }
    static bool is_audio_thread(const clap_host* h) { return std::this_thread::get_id() != of(h)->main_thread_; }
    static const clap_host_gui kHostGui;
    static const clap_host_thread_check kThreadCheck;
#if defined(__linux__)
    // Linux has no system-wide event loop: a plugin's GUI registers its file descriptors and timers here, and the
    // helper's main loop (ui_linux.cpp) calls the plugin back.
    static bool register_fd(const clap_host* h, int fd, clap_posix_fd_flags_t) {
        ClapPlugin* self = of(h);
        if (self->fds_.count(fd)) return false;
        self->fds_[fd] = ui::watch_fd(fd, [self, fd] {
            auto* ext = self->plugin_ ? static_cast<const clap_plugin_posix_fd_support*>(
                                            self->plugin_->get_extension(self->plugin_, CLAP_EXT_POSIX_FD_SUPPORT))
                                      : nullptr;
            if (ext && ext->on_fd) ext->on_fd(self->plugin_, fd, CLAP_POSIX_FD_READ);
        });
        return true;
    }
    static bool modify_fd(const clap_host* h, int fd, clap_posix_fd_flags_t) { return of(h)->fds_.count(fd) > 0; }
    static bool unregister_fd(const clap_host* h, int fd) {
        ClapPlugin* self = of(h);
        auto it = self->fds_.find(fd);
        if (it == self->fds_.end()) return false;
        ui::stop(it->second);
        self->fds_.erase(it);
        return true;
    }
    static bool register_timer(const clap_host* h, uint32_t period_ms, clap_id* timer_id) {
        ClapPlugin* self = of(h);
        if (!timer_id) return false;
        const clap_id t = self->next_timer_++;
        self->timers_[t] = ui::start_timer(int(std::max<uint32_t>(1, std::min<uint32_t>(period_ms, 1u << 30))), [self, t] {
            auto* ext = self->plugin_ ? static_cast<const clap_plugin_timer_support*>(
                                            self->plugin_->get_extension(self->plugin_, CLAP_EXT_TIMER_SUPPORT))
                                      : nullptr;
            if (ext && ext->on_timer) ext->on_timer(self->plugin_, t);
        });
        *timer_id = t;
        return true;
    }
    static bool unregister_timer(const clap_host* h, clap_id timer_id) {
        ClapPlugin* self = of(h);
        auto it = self->timers_.find(timer_id);
        if (it == self->timers_.end()) return false;
        ui::stop(it->second);
        self->timers_.erase(it);
        return true;
    }
    static const clap_host_posix_fd_support kFdSupport;
    static const clap_host_timer_support kTimerSupport;
    std::map<int, int> fds_;          // fd -> the loop's id
    std::map<clap_id, int> timers_;   // the plugin's timer id -> the loop's id
    clap_id next_timer_ = 1;
#endif

    std::thread::id main_thread_ = std::this_thread::get_id();   // made on the helper's main thread
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    const clap_plugin_gui* gui_ = nullptr;
    bool gui_created_ = false;
    EditorListener* listener_ = nullptr;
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

const clap_host_gui ClapPlugin::kHostGui = {&ClapPlugin::gui_hints_changed, &ClapPlugin::gui_request_resize,
                                             &ClapPlugin::gui_request_show, &ClapPlugin::gui_request_hide,
                                             &ClapPlugin::gui_closed};
const clap_host_thread_check ClapPlugin::kThreadCheck = {&ClapPlugin::is_main_thread, &ClapPlugin::is_audio_thread};
#if defined(__linux__)
const clap_host_posix_fd_support ClapPlugin::kFdSupport = {&ClapPlugin::register_fd, &ClapPlugin::modify_fd,
                                                            &ClapPlugin::unregister_fd};
const clap_host_timer_support ClapPlugin::kTimerSupport = {&ClapPlugin::register_timer, &ClapPlugin::unregister_timer};
#endif

}   // namespace

bool describe_clap(const std::string& bundle, std::vector<PluginClass>* out, std::string* error) {
    auto fail = [&](const std::string& e) {
        if (error) *error = e;
        return false;
    };
    Module module;
    if (!open_module(bundle, &module, error)) return false;
    const auto* entry = static_cast<const clap_plugin_entry*>(find_symbol(module, "clap_entry"));
    if (!entry) return fail("not a CLAP: no clap_entry in " + module.binary);
    if (!entry->init(bundle.c_str())) return fail("the CLAP entry failed to initialize");
    const auto* factory = static_cast<const clap_plugin_factory*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!factory) return fail("the CLAP has no plugin factory");
    for (uint32_t i = 0, n = factory->get_plugin_count(factory); i < n; ++i) {
        const auto* d = factory->get_plugin_descriptor(factory, i);
        if (!d || !d->id) continue;
        PluginClass c;
        c.id = d->id;
        c.name = d->name ? d->name : "";
        c.vendor = d->vendor ? d->vendor : "";
        c.version = d->version ? d->version : "";
        for (const char* const* f = d->features; f && *f; ++f) {
            if (!c.categories.empty()) c.categories += '|';
            c.categories += *f;
            if (std::strcmp(*f, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0) c.instrument = true;
            else if (std::strcmp(*f, CLAP_PLUGIN_FEATURE_DRUM_MACHINE) == 0 || std::strcmp(*f, CLAP_PLUGIN_FEATURE_DRUM) == 0)
                c.drums = true;
        }
        out->push_back(std::move(c));
    }
    entry->deinit();
    if (out->empty()) return fail("the CLAP has no plugins");
    return true;
}

std::unique_ptr<Plugin> load_clap(const std::string& bundle, const std::string& id, std::string* error) {
    auto p = std::make_unique<ClapPlugin>();
    if (!p->load(bundle, id, error)) return nullptr;
    return p;
}

}   // namespace hotload
