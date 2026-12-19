// A tiny CLAP instrument for the tests: one sine voice per key, stereo out, and a saved "gain" so state round
// trips can be checked. Not a real plugin; just enough for a host to load, play and restore.
// The reload tests build this twice: version 2 starts at another gain, so a test can hear whether the state of
// version 1 was carried over.
#ifndef TEST_SINE_VERSION
#define TEST_SINE_VERSION "1.0.0"
#endif
#ifndef TEST_SINE_GAIN
#define TEST_SINE_GAIN 0.5f
#endif
#include <clap/clap.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "test_gui.h"

namespace {

struct Voice { int key = -1; double phase = 0; };

struct Sine {
    clap_plugin plugin{};
    const clap_host* host = nullptr;
    double sample_rate = 48000;
    float gain = TEST_SINE_GAIN;
    Voice voices[16];
};

Sine* self(const clap_plugin* p) { return static_cast<Sine*>(p->plugin_data); }

const char* features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER, nullptr };
const clap_plugin_descriptor descriptor = {
    CLAP_VERSION, "org.juce-hotload.test.sine", "Test Sine", "juce-hotload tests", "", "", "", TEST_SINE_VERSION,
    "A sine voice per key", features,
};

uint32_t ports_count(const clap_plugin*, bool is_input) { return is_input ? 0 : 1; }
bool ports_get(const clap_plugin*, uint32_t index, bool is_input, clap_audio_port_info* info) {
    if (is_input || index != 0) return false;
    std::memset(info, 0, sizeof *info);
    info->id = 0;
    std::strcpy(info->name, "Out");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports audio_ports = { ports_count, ports_get };

uint32_t notes_count(const clap_plugin*, bool is_input) { return is_input ? 1 : 0; }
bool notes_get(const clap_plugin*, uint32_t index, bool is_input, clap_note_port_info* info) {
    if (!is_input || index != 0) return false;
    std::memset(info, 0, sizeof *info);
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::strcpy(info->name, "Notes");
    return true;
}
const clap_plugin_note_ports note_ports = { notes_count, notes_get };

bool state_save(const clap_plugin* p, const clap_ostream* s) {
    const float g = self(p)->gain;
    return s->write(s, &g, sizeof g) == sizeof g;
}
bool state_load(const clap_plugin* p, const clap_istream* s) {
    float g = 0;
    if (s->read(s, &g, sizeof g) != sizeof g) return false;
    self(p)->gain = g;
    return true;
}
const clap_plugin_state state = { state_save, state_load };

bool p_init(const clap_plugin*) { return true; }
void p_destroy(const clap_plugin* p) { delete self(p); }
bool p_activate(const clap_plugin* p, double sr, uint32_t, uint32_t) {
    self(p)->sample_rate = sr;
    return true;
}
void p_deactivate(const clap_plugin*) {}
bool p_start(const clap_plugin*) { return true; }
void p_stop(const clap_plugin*) {}
void p_reset(const clap_plugin* p) {
    for (auto& v : self(p)->voices) v = Voice{};
}

void handle(Sine* s, const clap_event_header* h) {
    if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
    if (h->type == CLAP_EVENT_NOTE_ON || h->type == CLAP_EVENT_NOTE_OFF) {
        const auto* e = reinterpret_cast<const clap_event_note*>(h);
        if (h->type == CLAP_EVENT_NOTE_ON) {
            for (auto& v : s->voices)
                if (v.key < 0) { v.key = e->key; v.phase = 0; break; }
        } else {
            for (auto& v : s->voices)
                if (v.key == e->key) v.key = -1;
        }
    }
}

// Misbehaviour on request, for the live tests: JHL_TEST_SLOW_MS makes every block that slow, and
// JHL_TEST_CRASH_AFTER crashes the process after that many blocks.
int env_int(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::atoi(v) : 0;
}

clap_process_status p_process(const clap_plugin* p, const clap_process* pr) {
    static const int slow_ms = env_int("JHL_TEST_SLOW_MS");
    static const int crash_after = env_int("JHL_TEST_CRASH_AFTER");
    static int blocks = 0;
    if (slow_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));
    if (crash_after > 0 && ++blocks > crash_after) std::abort();
    Sine* s = self(p);
    const uint32_t n = pr->frames_count;
    const uint32_t nev = pr->in_events->size(pr->in_events);
    uint32_t ev = 0;
    float* l = pr->audio_outputs[0].data32[0];
    float* r = pr->audio_outputs[0].data32[1];
    for (uint32_t i = 0; i < n; ++i) {
        while (ev < nev) {
            const auto* h = pr->in_events->get(pr->in_events, ev);
            if (h->time > i) break;
            handle(s, h);
            ++ev;
        }
        double sum = 0;
        for (auto& v : s->voices) {
            if (v.key < 0) continue;
            const double f = 440.0 * std::pow(2.0, (v.key - 69) / 12.0);
            sum += std::sin(v.phase);
            v.phase += 2.0 * 3.14159265358979 * f / s->sample_rate;
        }
        l[i] = r[i] = static_cast<float>(sum) * s->gain;
    }
    for (; ev < nev; ++ev) handle(s, pr->in_events->get(pr->in_events, ev));
    return CLAP_PROCESS_CONTINUE;
}

const void* p_get_extension(const clap_plugin*, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &audio_ports;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &note_ports;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &state;
    if (!std::strcmp(id, CLAP_EXT_GUI)) return test_gui::extension();
    return nullptr;
}
void p_on_main_thread(const clap_plugin*) {}

uint32_t f_count(const clap_plugin_factory*) { return 1; }
const clap_plugin_descriptor* f_descriptor(const clap_plugin_factory*, uint32_t i) { return i == 0 ? &descriptor : nullptr; }
const clap_plugin* f_create(const clap_plugin_factory*, const clap_host* host, const char* id) {
    if (std::strcmp(id, descriptor.id) != 0) return nullptr;
    auto* s = new Sine;
    s->host = host;
    s->plugin = { &descriptor, s, p_init, p_destroy, p_activate, p_deactivate, p_start, p_stop, p_reset,
                  p_process, p_get_extension, p_on_main_thread };
    return &s->plugin;
}
const clap_plugin_factory factory = { f_count, f_descriptor, f_create };

bool e_init(const char*) { return true; }
void e_deinit() {}
const void* e_get_factory(const char* id) { return std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &factory : nullptr; }

}   // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry clap_entry = { CLAP_VERSION, e_init, e_deinit, e_get_factory };
