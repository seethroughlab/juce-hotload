// A tiny CLAP effect for the chain tests: stereo in, stereo out, multiplied by a saved "gain", so a test can hear
// that a block went through it and that its state was restored. Not a real plugin.
//
// Misbehaviour on request: JHL_TEST_GAIN_START sets the gain it starts with (else 0.5), JHL_TEST_GAIN_SLOW_MS
// makes every block that slow, JHL_TEST_GAIN_CRASH_AFTER crashes the process after that many blocks.
#include <clap/clap.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "test_gui.h"

namespace {

struct Gain {
    clap_plugin plugin{};
    float gain = 0.5f;
};

Gain* self(const clap_plugin* p) { return static_cast<Gain*>(p->plugin_data); }

int env_int(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::atoi(v) : 0;
}

const char* features[] = { CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_UTILITY, nullptr };
const clap_plugin_descriptor descriptor = {
    CLAP_VERSION, "org.juce-hotload.test.gain", "Test Gain", "juce-hotload tests", "", "", "", "1.0.0",
    "Multiplies by a saved gain", features,
};

uint32_t ports_count(const clap_plugin*, bool) { return 1; }
bool ports_get(const clap_plugin*, uint32_t index, bool is_input, clap_audio_port_info* info) {
    if (index != 0) return false;
    std::memset(info, 0, sizeof *info);
    info->id = is_input ? 0 : 1;
    std::strcpy(info->name, is_input ? "In" : "Out");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports audio_ports = { ports_count, ports_get };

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

bool p_init(const clap_plugin* p) {
    if (const char* v = std::getenv("JHL_TEST_GAIN_START")) self(p)->gain = static_cast<float>(std::atof(v));
    return true;
}
void p_destroy(const clap_plugin* p) { delete self(p); }
bool p_activate(const clap_plugin*, double, uint32_t, uint32_t) { return true; }
void p_deactivate(const clap_plugin*) {}
bool p_start(const clap_plugin*) { return true; }
void p_stop(const clap_plugin*) {}
void p_reset(const clap_plugin*) {}

clap_process_status p_process(const clap_plugin* p, const clap_process* pr) {
    static const int slow_ms = env_int("JHL_TEST_GAIN_SLOW_MS");
    static const int crash_after = env_int("JHL_TEST_GAIN_CRASH_AFTER");
    static int blocks = 0;
    if (slow_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));
    if (crash_after > 0 && ++blocks > crash_after) std::abort();
    const float g = self(p)->gain;
    for (uint32_t c = 0; c < 2; ++c) {
        const float* in = pr->audio_inputs[0].data32[c];
        float* out = pr->audio_outputs[0].data32[c];
        for (uint32_t i = 0; i < pr->frames_count; ++i) out[i] = in[i] * g;
    }
    return CLAP_PROCESS_CONTINUE;
}

const void* p_get_extension(const clap_plugin*, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &audio_ports;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &state;
    if (!std::strcmp(id, CLAP_EXT_GUI)) return test_gui::extension();
    return nullptr;
}
void p_on_main_thread(const clap_plugin*) {}

uint32_t f_count(const clap_plugin_factory*) { return 1; }
const clap_plugin_descriptor* f_descriptor(const clap_plugin_factory*, uint32_t i) { return i == 0 ? &descriptor : nullptr; }
const clap_plugin* f_create(const clap_plugin_factory*, const clap_host*, const char* id) {
    if (std::strcmp(id, descriptor.id) != 0) return nullptr;
    auto* s = new Gain;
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
