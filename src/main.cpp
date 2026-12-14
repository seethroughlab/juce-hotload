// juce-hotload: target discovery, build watching, and playing a plugin live.
//
//   juce-hotload targets [project-or-build-dir] [--json] [--no-configure]
//   juce-hotload watch   [project-or-build-dir] [--json] [--no-configure] [--config NAME]
//                           [--interval MS] [--settle MS]
//   juce-hotload play    <plugin.vst3|plugin.clap> [--pattern NAME] [--input SOURCE] [--tempo BPM]
//                           [--block FRAMES] [--rate HZ] [--seconds N] [--null-device] [--json]
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "copies.h"
#include "discovery.h"
#include "helper_process.h"
#include "ipc.h"
#include "live.h"
#include "pattern.h"
#include "watch.h"

namespace {

using namespace hotload;
using json = nlohmann::json;

struct Options {
    std::string command;
    fs::path dir = ".";
    bool as_json = false;
    bool configure = true;
    std::string config;   // empty: every configuration
    int interval_ms = 250;
    int settle_ms = 750;
    // play
    std::string pattern;   // empty: "chord" for an instrument, "none" for an effect
    std::string input;     // empty: "pulse" for an effect, "silence" for an instrument
    double tempo = 120;
    int block = 256;
    int rate = 48000;
    double seconds = 0;    // 0: until Ctrl-C
    bool null_device = false;
};

void usage() {
    std::cerr << "usage:\n"
                 "  juce-hotload targets [project-or-build-dir] [--json] [--no-configure]\n"
                 "  juce-hotload watch   [project-or-build-dir] [--json] [--no-configure] [--config NAME]\n"
                 "                          [--interval MS] [--settle MS]\n"
                 "  juce-hotload play    <plugin.vst3|plugin.clap> [--pattern NAME] [--input SOURCE]\n"
                 "                          [--tempo BPM] [--block FRAMES] [--rate HZ] [--seconds N]\n"
                 "                          [--null-device] [--json]\n"
                 "    patterns: " << pattern_names() << "\n"
                 "    inputs (for effects): silence, sine, noise, pulse\n";
}

bool parse(int argc, char** argv, Options* o) {
    if (argc < 2) return false;
    o->command = argv[1];
    if (o->command != "targets" && o->command != "watch" && o->command != "play") return false;
    bool have_dir = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](std::string* v) {
            if (i + 1 >= argc) return false;
            *v = argv[++i];
            return true;
        };
        std::string v;
        if (a == "--json") o->as_json = true;
        else if (a == "--no-configure") o->configure = false;
        else if (a == "--config") { if (!next(&o->config)) return false; }
        else if (a == "--interval") { if (!next(&v)) return false; o->interval_ms = std::max(50, std::atoi(v.c_str())); }
        else if (a == "--settle") { if (!next(&v)) return false; o->settle_ms = std::max(100, std::atoi(v.c_str())); }
        else if (a == "--pattern") { if (!next(&o->pattern)) return false; }
        else if (a == "--input") { if (!next(&o->input)) return false; }
        else if (a == "--tempo") { if (!next(&v)) return false; o->tempo = std::clamp(std::atof(v.c_str()), 20.0, 400.0); }
        else if (a == "--block") { if (!next(&v)) return false; o->block = std::clamp(std::atoi(v.c_str()), 16, kMaxFrames); }
        else if (a == "--rate") { if (!next(&v)) return false; o->rate = std::clamp(std::atoi(v.c_str()), 8000, 384000); }
        else if (a == "--seconds") { if (!next(&v)) return false; o->seconds = std::max(0.0, std::atof(v.c_str())); }
        else if (a == "--null-device") o->null_device = true;
        else if (!a.empty() && a[0] == '-') return false;
        else if (!have_dir) { o->dir = from_utf8(a); have_dir = true; }
        else return false;
    }
    return true;
}

std::string quote(const std::string& s) { return "\"" + s + "\""; }

// Re-runs CMake's configure on an existing build folder, so it answers this tool's query.
bool configure(const BuildDir& b) {
    std::cerr << "Asking CMake for the targets: configuring " << utf8(b.build) << "\n";
    std::string cmd = quote(utf8(b.cmake)) + " " + quote(utf8(b.build));
#ifdef _WIN32
    cmd = "\"" + cmd + "\"";   // cmd.exe drops the outer pair of quotes
    cmd += " > NUL";
#else
    cmd += " > /dev/null";
#endif
    return std::system(cmd.c_str()) == 0;
}

// The build folders under `dir`, each asked for its targets. Returns false (having said why) when there is none.
bool load(const Options& o, std::vector<BuildDir>* dirs, std::map<std::string, std::vector<Artifact>>* artifacts) {
    *dirs = find_build_dirs(o.dir);
    if (dirs->empty()) {
        std::cerr << "No CMake build folder found in " << utf8(o.dir)
                  << " (looked two levels down). Configure the project once, e.g.\n"
                     "  cmake -S . -B build\n";
        return false;
    }
    for (const auto& b : *dirs) {
        const bool fresh = write_query(b.build);
        if (reply_index(b.build).empty()) {
            if (!o.configure) {
                std::cerr << utf8(b.build) << ": CMake has not answered yet; configure it once"
                          << (fresh ? " (the query was just added)" : "") << ".\n";
                continue;
            }
            if (!configure(b)) {
                std::cerr << utf8(b.build) << ": configuring failed.\n";
                continue;
            }
        }
        std::string err;
        auto all = read_artifacts(b.build, &err);
        if (!err.empty()) std::cerr << utf8(b.build) << ": " << err << "\n";
        (*artifacts)[utf8(b.build)] = plugin_artifacts(all);
    }
    return true;
}

json artifact_json(const Artifact& a, const BuildDir& b) {
    json j = {
        {"plugin", a.plugin},   {"target", a.target},          {"format", format_name(a.format)},
        {"config", a.config},   {"bundle", utf8(a.bundle)},    {"binary", utf8(a.binary)},
        {"build_dir", utf8(b.build)}, {"generator", b.generator}, {"built", snapshot(a.bundle).exists},
    };
    if (a.format == Format::VST3)
        if (auto m = read_module_info(a.bundle))
            j["vst3"] = {{"name", m->name}, {"vendor", m->vendor}, {"version", m->version},
                         {"class_id", m->audio_class_id}};
    return j;
}

int cmd_targets(const Options& o) {
    std::vector<BuildDir> dirs;
    std::map<std::string, std::vector<Artifact>> arts;
    if (!load(o, &dirs, &arts)) return 1;
    json all = json::array();
    int count = 0;
    for (const auto& b : dirs) {
        const auto& list = arts[utf8(b.build)];
        if (!o.as_json) {
            std::cout << utf8(b.build) << "  (" << b.generator << ")\n";
            if (list.empty()) std::cout << "  no plugin targets\n";
        }
        std::string last_plugin;
        for (const auto& a : list) {
            if (!o.config.empty() && a.config != o.config) continue;
            ++count;
            json j = artifact_json(a, b);
            if (o.as_json) { all.push_back(j); continue; }
            if (a.plugin != last_plugin) {
                std::cout << "  " << a.plugin << "\n";
                last_plugin = a.plugin;
            }
            char line[64];
            std::snprintf(line, sizeof line, "    %-11s %-8s %-10s ", format_name(a.format),
                          a.config.empty() ? "-" : a.config.c_str(), j["built"].get<bool>() ? "built" : "not built");
            std::cout << line << utf8(a.bundle) << "\n";
            if (j.contains("vst3"))
                std::cout << "                                     VST3 class ID "
                          << j["vst3"]["class_id"].get<std::string>() << "\n";
        }
    }
    if (o.as_json) std::cout << all.dump(2) << "\n";
    return count > 0 ? 0 : 2;
}

int cmd_watch(const Options& o) {
    using Clock = BuildWatch::Clock;
    struct Watched { Artifact art; BuildDir dir; BuildWatch watch; };
    std::vector<Watched> watched;
    std::map<std::string, fs::path> indexes;   // build dir -> the reply index the targets came from

    auto reload = [&]() -> bool {
        std::vector<BuildDir> dirs;
        std::map<std::string, std::vector<Artifact>> arts;
        if (!load(o, &dirs, &arts)) return false;
        std::map<std::string, BuildWatch> old;   // keep each bundle's state across a reconfigure
        for (auto& w : watched) old.emplace(utf8(w.art.bundle) + "|" + w.art.config, w.watch);
        watched.clear();
        for (const auto& b : dirs) {
            indexes[utf8(b.build)] = reply_index(b.build);
            for (const auto& a : arts[utf8(b.build)]) {
                if (!o.config.empty() && a.config != o.config) continue;
                Watched w{a, b, BuildWatch(std::chrono::milliseconds(o.settle_ms))};
                auto it = old.find(utf8(a.bundle) + "|" + a.config);
                if (it != old.end()) w.watch = it->second;
                else w.watch.baseline(snapshot(a.bundle));
                watched.push_back(std::move(w));
            }
        }
        return true;
    };
    if (!reload()) return 1;
    if (watched.empty()) {
        std::cerr << "No plugin targets to watch.\n";
        return 2;
    }
    if (!o.as_json) {
        std::cout << "Watching " << watched.size() << " plugin output" << (watched.size() == 1 ? "" : "s")
                  << ". Build as usual; Ctrl-C to stop.\n";
        for (const auto& w : watched)
            std::cout << "  " << w.art.plugin << " " << format_name(w.art.format)
                      << (w.art.config.empty() ? "" : " " + w.art.config) << "\n";
    }

    auto last_index_check = Clock::now();
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(o.interval_ms));
        const auto now = Clock::now();
        // A reconfigure writes a new reply: targets may have been added, renamed or moved.
        if (now - last_index_check > std::chrono::seconds(2)) {
            last_index_check = now;
            bool changed = false;
            for (const auto& [build, index] : indexes)
                if (reply_index(from_utf8(build)) != index) changed = true;
            if (changed) {
                if (!o.as_json) std::cout << "The project was reconfigured: reading its targets again.\n";
                reload();
            }
        }
        for (auto& w : watched) {
            const auto ev = w.watch.step(snapshot(w.art.bundle), now);
            if (ev == BuildWatch::Event::None) continue;
            if (o.as_json) {
                json j = artifact_json(w.art, w.dir);
                j["event"] = event_name(ev);
                std::cout << j.dump() << std::endl;
            } else {
                std::cout << event_name(ev) << ": " << w.art.plugin << " " << format_name(w.art.format)
                          << (w.art.config.empty() ? "" : " " + w.art.config);
                if (ev == BuildWatch::Event::Ready) std::cout << "  " << utf8(w.art.bundle);
                std::cout << std::endl;
            }
        }
    }
}

std::atomic<bool> g_interrupted{false};

void on_interrupt(int) { g_interrupted = true; }

double db(double v) { return v > 1e-9 ? 20.0 * std::log10(v) : -180.0; }

// Plays one plugin build live: a helper loads a copy of it, and the sound card plays it through shared memory.
int cmd_play(const Options& o) {
    const fs::path bundle = o.dir;
    if (!fs::exists(bundle)) {
        std::cerr << "No plugin at " << utf8(bundle) << "\n";
        return 1;
    }
    BuildCopies copies;
    std::string err;
    const auto copy = copies.copy(bundle, &err);
    if (copy.empty()) {
        std::cerr << "Cannot copy the build: " << err << "\n";
        return 1;
    }

    HelperProcess helper;
    if (!helper.start(helper_path(), &err)) {
        std::cerr << err << " (" << utf8(helper_path()) << ")\n";
        return 1;
    }
    auto loaded = helper.call({{"cmd", "load"}, {"path", utf8(copy)}}, 60000);
    if (!loaded || !loaded->value("ok", false)) {
        std::cerr << "The plugin did not load: "
                  << (loaded ? loaded->value("error", std::string("unknown error")) : std::string("the helper stopped"))
                  << "\n";
        return 1;
    }
    const json info = (*loaded)["info"];
    const bool instrument = info.value("instrument", false);

    LiveOptions lo;
    lo.null_device = o.null_device;
    lo.sample_rate = o.rate;
    lo.block = o.block;
    lo.tempo = o.tempo;
    lo.inputs = info.value("inputs", 0);
    lo.outputs = info.value("outputs", 2);
    const std::string pattern = !o.pattern.empty() ? o.pattern : instrument ? "chord" : "none";
    if (!make_pattern(pattern, &lo.pattern)) {
        std::cerr << "No pattern called " << pattern << ". Patterns: " << pattern_names() << "\n";
        return 64;
    }
    const std::string input = !o.input.empty() ? o.input : instrument ? "silence" : "pulse";
    if (!parse_source(input, &lo.source)) {
        std::cerr << "No input called " << input << ". Inputs: silence, sine, noise, pulse\n";
        return 64;
    }

    SharedAudio audio;
    if (!audio.create(&err)) {
        std::cerr << err << "\n";
        return 1;
    }
    audio.block()->inputs = static_cast<std::uint32_t>(lo.inputs);
    audio.block()->outputs = static_cast<std::uint32_t>(lo.outputs);
    auto attached = helper.call({{"cmd", "attach"}, {"shm", audio.name()}, {"sample_rate", lo.sample_rate},
                                 {"block", lo.block}}, 30000);
    if (!attached || !attached->value("ok", false)) {
        std::cerr << "The plugin could not start: "
                  << (attached ? attached->value("error", std::string("unknown error")) : std::string("the helper stopped"))
                  << "\n";
        return 1;
    }
    audio.forget_name();

    LiveHost host;
    if (!host.start(lo, &audio, &err)) {
        std::cerr << err << "\n";
        return 1;
    }
    std::signal(SIGINT, on_interrupt);
    if (!o.as_json)
        std::cout << "Playing " << info.value("name", std::string("the plugin")) << " ("
                  << info.value("format", std::string()) << (instrument ? ", instrument" : ", effect") << ") on "
                  << (o.null_device ? std::string("no device") : host.device_name()) << " at " << host.sample_rate()
                  << " Hz, " << lo.block << "-frame blocks, " << o.tempo << " BPM, "
                  << (instrument ? "pattern " + pattern : "input " + input)
                  << (o.seconds > 0 ? "" : ". Ctrl-C to stop") << "." << std::endl;

    const auto start = std::chrono::steady_clock::now();
    double peak = 0, worst = 0, overall_peak = 0, overall_worst = 0;
    bool crashed = false, hung = false;
    auto last_answer = std::chrono::steady_clock::now();
    std::uint64_t last_blocks = 0;
    LiveStats s;
    while (!g_interrupted) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const LiveStats now = host.take_stats();
        peak = std::max(peak, now.peak);
        worst = std::max(worst, now.worst_load);
        overall_peak = std::max(overall_peak, now.peak);
        overall_worst = std::max(overall_worst, now.worst_load);
        s = now;
        if (!helper.running()) {
            crashed = true;
            std::cerr << "The plugin's process stopped (a crash?). Playing silence until it is rebuilt." << std::endl;
            break;
        }
        // A helper that is alive but has answered nothing in time for 3 s is stuck, or its plugin is far too slow.
        if (s.blocks != last_blocks) {
            last_blocks = s.blocks;
            last_answer = std::chrono::steady_clock::now();
            if (hung) std::cerr << "The plugin is answering again." << std::endl;
            hung = false;
        } else if (!hung && std::chrono::steady_clock::now() - last_answer > std::chrono::seconds(3)) {
            hung = true;
            std::cerr << "The plugin has not answered in time for 3 s: it is hung, or much too slow for "
                      << lo.block << "-frame blocks. Playing silence." << std::endl;
        }
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        static double last_line = 0;
        if (!o.as_json && t - last_line >= 1.0) {
            last_line = t;
            char line[160];
            std::snprintf(line, sizeof line, "  %5.1f s  blocks %llu  late %llu  slowest %3.0f%% of a block  peak %6.1f dB",
                          t, static_cast<unsigned long long>(s.blocks), static_cast<unsigned long long>(s.late),
                          worst * 100.0, db(peak));
            std::cout << line << std::endl;
            peak = worst = 0;
        }
        if (o.seconds > 0 && t >= o.seconds) break;
    }
    host.stop();
    audio.block()->quit.store(1);
    audio.ring_helper();
    if (!crashed) helper.call({{"cmd", "detach"}}, 5000);
    helper.stop();
    if (o.as_json)
        std::cout << json{{"blocks", s.blocks}, {"late", s.late}, {"crashed", crashed}, {"hung", hung}, {"peak", overall_peak},
                          {"slowest", overall_worst}}.dump() << std::endl;
    return crashed ? 3 : 0;
}

}   // namespace

int main(int argc, char** argv) {
    Options o;
    if (!parse(argc, argv, &o)) {
        usage();
        return 64;
    }
    if (o.command == "play") return cmd_play(o);
    return o.command == "targets" ? cmd_targets(o) : cmd_watch(o);
}
