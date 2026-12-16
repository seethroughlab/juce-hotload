// juce-hotload-helper: one process, one plugin. The app starts a new helper for every build and talks to it over
// stdin/stdout, one JSON object per line. The plugin's own printing is moved to stderr so it can never corrupt the
// protocol.
//
// Requests (each may carry "id", echoed in the reply):
//   {"cmd":"load","path":"/x/My Plugin.vst3","format":"vst3"|"clap","plugin_id":""}
//   {"cmd":"render","sample_rate":48000,"block":512,"seconds":2,"tempo":120,"input":"silence"|"sine",
//    "notes":[{"at":0.0,"length":1.0,"key":60,"velocity":0.8}],"out":"/x/out.wav"}
//   {"cmd":"save_state"}                 -> {"ok":true,"state":"<base64>"}
//   {"cmd":"load_state","state":"<base64>"}
//   {"cmd":"attach","shm":"/jhl.123.1","sample_rate":48000,"block":256}
//       starts live processing: a real-time thread answers the app's blocks in shared memory (src/ipc.h)
//   {"cmd":"detach"}
//   {"cmd":"quit"}
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#include "ipc.h"
#include "plugin.h"

namespace {

using json = nlohmann::json;
using namespace hotload;

FILE* g_proto = stdout;   // the protocol's own copy of stdout

void reply(json j, const json& req) {
    if (req.contains("id")) j["id"] = req["id"];
    const std::string line = j.dump() + "\n";
    std::fwrite(line.data(), 1, line.size(), g_proto);
    std::fflush(g_proto);
}

void fail(const std::string& error, const json& req) { reply({{"ok", false}, {"error", error}}, req); }

// Keeps the protocol on a private copy of stdout, and sends anything the plugin prints to stderr.
void isolate_stdout() {
#ifdef _WIN32
    const int proto = _dup(_fileno(stdout));
    _dup2(_fileno(stderr), _fileno(stdout));
    g_proto = _fdopen(proto, "wb");
    _setmode(_fileno(stdin), _O_BINARY);
#else
    const int proto = dup(STDOUT_FILENO);
    dup2(STDERR_FILENO, STDOUT_FILENO);
    g_proto = fdopen(proto, "w");
#endif
    if (!g_proto) g_proto = stderr;
}

const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64(const std::vector<std::uint8_t>& in) {
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        const std::uint32_t n = (static_cast<std::uint32_t>(in[i]) << 16) |
                                (i + 1 < in.size() ? static_cast<std::uint32_t>(in[i + 1]) << 8 : 0) |
                                (i + 2 < in.size() ? static_cast<std::uint32_t>(in[i + 2]) : 0);
        out += kB64[(n >> 18) & 63];
        out += kB64[(n >> 12) & 63];
        out += i + 1 < in.size() ? kB64[(n >> 6) & 63] : '=';
        out += i + 2 < in.size() ? kB64[n & 63] : '=';
    }
    return out;
}

bool unbase64(const std::string& in, std::vector<std::uint8_t>* out) {
    out->clear();
    std::uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        if (c == '=') break;
        const char* p = std::strchr(kB64, c);
        if (!p || !*p) return false;
        acc = (acc << 6) | static_cast<std::uint32_t>(p - kB64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out->push_back(static_cast<std::uint8_t>((acc >> bits) & 0xFF));
        }
    }
    return true;
}

bool write_wav(const std::string& path, const std::vector<float>& interleaved, int channels, int sample_rate) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    auto u32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const std::uint32_t bytes = static_cast<std::uint32_t>(interleaved.size() * sizeof(float));
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVE", 4);
    f.write("fmt ", 4); u32(16); u16(3); u16(static_cast<std::uint16_t>(channels));
    u32(static_cast<std::uint32_t>(sample_rate));
    u32(static_cast<std::uint32_t>(sample_rate * channels * 4)); u16(static_cast<std::uint16_t>(channels * 4)); u16(32);
    f.write("data", 4); u32(bytes);
    f.write(reinterpret_cast<const char*>(interleaved.data()), bytes);   // little-endian hosts only (all targets)
    return static_cast<bool>(f);
}

void render(Plugin& plugin, const json& req) {
    const int sr = req.value("sample_rate", 48000);
    const int block = std::clamp(req.value("block", 512), 16, 8192);
    const double seconds = std::clamp(req.value("seconds", 2.0), 0.01, 600.0);
    const double tempo = req.value("tempo", 120.0);
    const bool sine = req.value("input", std::string("silence")) == "sine";
    std::string error;
    if (!plugin.activate(sr, block, true, &error)) return fail(error, req);

    struct Ev { std::int64_t frame; NoteEvent n; };
    std::vector<Ev> evs;
    for (const auto& n : req.value("notes", json::array())) {
        const auto at = static_cast<std::int64_t>(n.value("at", 0.0) * sr);
        const auto len = static_cast<std::int64_t>(n.value("length", 0.5) * sr);
        NoteEvent on{0, true, n.value("key", 60), n.value("channel", 0), n.value("velocity", 0.8f)};
        NoteEvent off = on;
        off.on = false;
        evs.push_back({at, on});
        evs.push_back({at + std::max<std::int64_t>(1, len), off});
    }
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.frame < b.frame; });

    const auto& info = plugin.info();
    const int nin = info.inputs, nout = info.outputs;
    std::vector<std::vector<float>> inb(static_cast<size_t>(nin), std::vector<float>(static_cast<size_t>(block)));
    std::vector<std::vector<float>> outb(static_cast<size_t>(nout), std::vector<float>(static_cast<size_t>(block)));
    std::vector<const float*> inp;
    std::vector<float*> outp;
    for (auto& b : inb) inp.push_back(b.data());
    for (auto& b : outb) outp.push_back(b.data());

    const auto total = static_cast<std::int64_t>(seconds * sr);
    const bool keep = req.contains("out");
    std::vector<float> wav;
    if (keep) wav.reserve(static_cast<size_t>(total * std::max(1, nout)));
    double peak = 0, sum2 = 0;
    std::int64_t count = 0;
    size_t next = 0;
    std::vector<NoteEvent> block_notes;
    Transport t;
    t.tempo = tempo;
    for (std::int64_t pos = 0; pos < total; pos += block) {
        const int n = static_cast<int>(std::min<std::int64_t>(block, total - pos));
        block_notes.clear();
        while (next < evs.size() && evs[next].frame < pos + n) {
            NoteEvent e = evs[next].n;
            e.frame = static_cast<std::uint32_t>(std::max<std::int64_t>(0, evs[next].frame - pos));
            block_notes.push_back(e);
            ++next;
        }
        for (int c = 0; c < nin; ++c)
            for (int i = 0; i < n; ++i)
                inb[static_cast<size_t>(c)][static_cast<size_t>(i)] =
                    sine ? 0.25f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 440.0 * double(pos + i) / sr)) : 0.0f;
        for (auto& b : outb) std::fill(b.begin(), b.end(), 0.0f);
        t.sample_pos = pos;
        t.beats = double(pos) / sr * tempo / 60.0;
        plugin.process(inp.data(), outp.data(), n, block_notes, t);
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < nout; ++c) {
                const float v = outb[static_cast<size_t>(c)][static_cast<size_t>(i)];
                peak = std::max(peak, double(std::fabs(v)));
                sum2 += double(v) * v;
                ++count;
                if (keep) wav.push_back(v);
            }
    }
    plugin.deactivate();
    if (keep && !write_wav(req["out"].get<std::string>(), wav, nout, sr)) return fail("cannot write the WAV file", req);
    reply({{"ok", true}, {"frames", total}, {"channels", nout}, {"peak", peak},
           {"rms", count ? std::sqrt(sum2 / double(count)) : 0.0}}, req);
}

// Live processing: the app sends a block, this thread processes it and answers, until detach or quit.
struct Live {
    SharedAudio audio;
    std::thread thread;
    std::atomic<bool> stop{false};
    bool active = false;
};

bool parent_alive() {
#ifdef _WIN32
    return true;   // a dead app closes our stdin, and the main loop ends
#else
    return getppid() != 1;
#endif
}

void live_loop(Plugin* plugin, Live* live, int sample_rate, int block) {
    // Test hook: start the audio thread late, as a slow machine might, after the app has sent its first block.
    if (const char* ms = std::getenv("JHL_TEST_LIVE_START_MS"))
        std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(ms)));
    make_audio_thread(double(block) / sample_rate);
    ShmBlock* b = live->audio.block();
    const int nin = std::min<int>(plugin->info().inputs, kMaxChannels);
    const int nout = std::min<int>(plugin->info().outputs, kMaxChannels);
    const float* in[kMaxChannels];
    float* out[kMaxChannels];
    for (int c = 0; c < kMaxChannels; ++c) {
        in[c] = b->in[c];
        out[c] = b->out[c];
    }
    std::vector<NoteEvent> notes;
    notes.reserve(kMaxEvents);
    Transport t;
    // Start from the last block answered, not the last one asked for: the app may send its first block before this
    // thread runs (it does once attach has replied), and that block must still be answered.
    std::uint32_t seen = b->done.load(std::memory_order_acquire);
    while (!live->stop.load() && b->quit.load(std::memory_order_acquire) == 0) {
        if (!live->audio.wait_helper_side(seen, 100'000'000)) {
            if (!parent_alive()) break;
            continue;
        }
        seen = b->request.load(std::memory_order_acquire);
        if (b->quit.load(std::memory_order_acquire) != 0) break;
        const int frames = std::clamp<int>(static_cast<int>(b->frames), 0, block);
        notes.clear();
        const std::uint32_t ne = std::min<std::uint32_t>(b->num_events, kMaxEvents);
        for (std::uint32_t i = 0; i < ne; ++i) {
            const ShmEvent& e = b->events[i];
            notes.push_back({std::min<std::uint32_t>(e.frame, static_cast<std::uint32_t>(std::max(0, frames - 1))),
                             e.on != 0, e.key, e.channel, e.velocity});
        }
        t.playing = b->playing != 0;
        t.tempo = b->tempo;
        t.beats = b->beats;
        t.sample_pos = b->sample_pos;
        for (int c = 0; c < nout; ++c) std::fill(out[c], out[c] + frames, 0.0f);
        const auto t0 = std::chrono::steady_clock::now();
        if (frames > 0) plugin->process(nin ? in : nullptr, out, frames, notes, t);
        b->process_ns = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
        b->done.store(seen, std::memory_order_release);
        live->audio.ring_app();
    }
}

void detach(Plugin& plugin, Live& live) {
    if (!live.active) return;
    live.stop = true;
    if (live.thread.joinable()) live.thread.join();
    plugin.deactivate();
    live.active = false;
    live.stop = false;
}

void attach(Plugin& plugin, Live& live, const json& req) {
    if (live.active) return fail("already attached", req);
    std::string error;
    if (!live.audio.open(req.value("shm", ""), &error)) return fail(error, req);
    const int sr = req.value("sample_rate", 48000);
    const int block = std::clamp(req.value("block", 256), 16, kMaxFrames);
    const auto& info = plugin.info();
    if (info.inputs > kMaxChannels || info.outputs > kMaxChannels)
        return fail("the plugin has more than " + std::to_string(kMaxChannels) + " channels on a bus", req);
    if (!plugin.activate(sr, block, false, &error)) return fail(error, req);
    live.active = true;
    live.thread = std::thread(live_loop, &plugin, &live, sr, block);
    reply({{"ok", true}}, req);
}

json info_json(const PluginInfo& i) {
    return {{"format", i.format}, {"name", i.name},     {"vendor", i.vendor},   {"version", i.version},
            {"id", i.id},         {"instrument", i.instrument}, {"inputs", i.inputs}, {"outputs", i.outputs},
            {"params", i.params}};
}

bool ends_with(const std::string& s, const std::string& suf) {
    if (s.size() < suf.size()) return false;
    return std::equal(suf.rbegin(), suf.rend(), s.rbegin(),
                      [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; });
}

}   // namespace

int main() {
#ifdef _WIN32
    // A crashing plugin must end this process at once: no abort message box, no Windows Error Reporting dialog
    // holding the dead helper open.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    isolate_stdout();
    std::unique_ptr<Plugin> plugin;
    Live live;
    std::string line;
    reply({{"ok", true}, {"ready", true}}, json::object());
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        json req = json::parse(line, nullptr, false);
        if (req.is_discarded() || !req.is_object()) {
            fail("not a JSON object", json::object());
            continue;
        }
        const std::string cmd = req.value("cmd", "");
        if (cmd == "quit") {
            if (plugin) detach(*plugin, live);
            reply({{"ok", true}}, req);
            break;
        }
        if (cmd == "load") {
            if (plugin) { fail("a plugin is already loaded; start a new helper", req); continue; }
            const std::string path = req.value("path", "");
            std::string format = req.value("format", "");
            if (format.empty()) {
                std::string p = path;
                while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
                format = ends_with(p, ".clap") ? "clap" : "vst3";
            }
            std::string error;
            plugin = format == "clap" ? load_clap(path, req.value("plugin_id", ""), &error)
                                      : load_vst3(path, req.value("plugin_id", ""), &error);
            if (!plugin) { fail(error.empty() ? "cannot load the plugin" : error, req); continue; }
            reply({{"ok", true}, {"info", info_json(plugin->info())}}, req);
            continue;
        }
        if (!plugin) { fail("no plugin loaded", req); continue; }
        if (cmd == "attach") {
            attach(*plugin, live, req);
        } else if (cmd == "detach") {
            detach(*plugin, live);
            reply({{"ok", true}}, req);
        } else if (cmd == "render") {
            if (live.active) { fail("detach before rendering", req); continue; }
            render(*plugin, req);
        } else if (cmd == "save_state") {
            std::vector<std::uint8_t> state;
            if (!plugin->save_state(&state)) { fail("the plugin did not save its state", req); continue; }
            reply({{"ok", true}, {"state", base64(state)}, {"bytes", state.size()}}, req);
        } else if (cmd == "load_state") {
            std::vector<std::uint8_t> state;
            if (!unbase64(req.value("state", ""), &state)) { fail("the state is not base64", req); continue; }
            if (!plugin->load_state(state)) { fail("the plugin did not accept the state", req); continue; }
            reply({{"ok", true}}, req);
        } else {
            fail("unknown command: " + cmd, req);
        }
    }
    // Exit without unloading the plugin's code: destructors run for the plugin object, then the process ends.
    if (plugin) detach(*plugin, live);
    plugin.reset();
    std::fflush(g_proto);
    return 0;
}
