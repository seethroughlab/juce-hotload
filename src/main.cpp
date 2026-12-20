// juce-hotload: target discovery, build watching, and playing a plugin live.
//
//   juce-hotload targets [project-or-build-dir] [--json] [--no-configure]
//   juce-hotload watch   [project-or-build-dir] [--json] [--no-configure] [--config NAME]
//                           [--interval MS] [--settle MS]
//   juce-hotload play    [project-or-build-dir | plugin.vst3 | plugin.clap | plugin.component] [--plugin NAME] [--format vst3|clap|au]
//                           [--config NAME] [--pattern NAME] [--input SOURCE] [--tempo BPM] [--block FRAMES]
//                           [--rate HZ] [--seconds N] [--settle MS] [--null-device] [--json]
//                           [--then EFFECT.vst3|EFFECT.clap]... [--no-window]
//       plays the plugin (through the effects, if any), and swaps in each new build as it lands; commands typed
//       while it plays (one per line: chain, add, remove, bypass, move, open, w, help, quit) change the effects
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "copies.h"
#include "discovery.h"
#include "jucer.h"
#include "helper_process.h"
#include "installed.h"
#include "ipc.h"
#include "live.h"
#include "memory.h"
#include "groove_control.h"
#include "grooves.h"
#include "keep.h"
#include "library.h"
#include "midi_file.h"
#include "midi_in.h"
#include "panel.h"
#include "pattern.h"
#include "plugin_index.h"
#include "session.h"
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
    std::string plugin;    // which plugin of a project with several
    std::string format;    // "vst3" or "clap"; empty: VST3 when there is one
    double tempo = 120;
    bool tempo_set = false;   // otherwise a groove brings its own
    bool vary = false;
    std::string instrument;   // --instrument: before the plugin, when it is an effect
    std::string midi_file;    // --midi
    bool fresh = false;       // nothing remembered
    bool panel = true;        // the controls
    bool attached = false;    // ends when stdin closes: whoever started it is gone
    bool browser = false;     // in the browser, not in a window of their own
    int panel_port = 0;       // any free one
    int block = 256;
    int rate = 48000;
    double seconds = 0;    // 0: until Ctrl-C
    bool null_device = false;
    bool windows = true;
    std::vector<std::string> effects;   // --then, in order
};

void usage() {
    std::cerr << "usage:\n"
                 "  juce-hotload targets [project-or-build-dir] [--json] [--no-configure]\n"
                 "  juce-hotload watch   [project-or-build-dir] [--json] [--no-configure] [--config NAME]\n"
                 "                          [--interval MS] [--settle MS]\n"
                 "  juce-hotload play    [project-or-build-dir | plugin.vst3 | plugin.clap] [--plugin NAME]\n"
                 "                          [--format vst3|clap|au] [--config NAME] [--pattern NAME] [--input SOURCE]\n"
                 "                          [--tempo BPM] [--block FRAMES] [--rate HZ] [--seconds N] [--settle MS]\n"
                 "                          [--null-device] [--json] [--then EFFECT.vst3|EFFECT.clap]... [--no-window]\n"
                 "    plays the plugin (through the effects), and swaps in each new build as it lands\n"
                 "    patterns: " << pattern_names() << "\n"
                 "    a window shows the chain, the notes and the beats (--browser: in your browser; --no-panel: none)\n"
                 "    --instrument NAME|PATH: an installed instrument played into your effect\n"
                 "    --fresh: the plugin as it starts, without its settings or the chain from last time\n"
                 "    --midi FILE: plays a MIDI file, over and over\n"
                 "    --vary: a groove changes a little on each repeat, with fills\n"
                 "    inputs (for effects): silence, sine, noise, pulse, live (the sound card's input)\n"
                 "    while it plays, type help and Enter for the commands: the groove, the tempo, the effects\n"
                 "  juce-hotload grooves\n"
                 "    lists the drum grooves\n"
                 "  juce-hotload plugins [--json]\n"
                 "    lists the installed plugins by kind and category (reading the new ones first)\n";
}

bool parse(int argc, char** argv, Options* o) {
    if (argc < 2) return false;
    o->command = argv[1];
    if (o->command != "targets" && o->command != "watch" && o->command != "play" && o->command != "grooves" &&
        o->command != "plugins")
        return false;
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
        else if (a == "--tempo") { if (!next(&v)) return false; o->tempo = std::clamp(std::atof(v.c_str()), 20.0, 400.0); o->tempo_set = true; }
        else if (a == "--vary") o->vary = true;
        else if (a == "--instrument") { if (!next(&v)) return false; o->instrument = v; }
        else if (a == "--midi") { if (!next(&v)) return false; o->midi_file = v; }
        else if (a == "--fresh") o->fresh = true;
        else if (a == "--attached") o->attached = true;
        else if (a == "--browser") o->browser = true;
        else if (a == "--no-panel") o->panel = false;
        else if (a == "--panel-port") { if (!next(&v)) return false; o->panel_port = std::atoi(v.c_str()); }
        else if (a == "--block") { if (!next(&v)) return false; o->block = std::clamp(std::atoi(v.c_str()), 16, kMaxFrames); }
        else if (a == "--rate") { if (!next(&v)) return false; o->rate = std::clamp(std::atoi(v.c_str()), 8000, 384000); }
        else if (a == "--seconds") { if (!next(&v)) return false; o->seconds = std::max(0.0, std::atof(v.c_str())); }
        else if (a == "--null-device") o->null_device = true;
        else if (a == "--no-window") o->windows = false;
        else if (a == "--then") { if (!next(&v)) return false; o->effects.push_back(v); }
        else if (a == "--plugin") { if (!next(&o->plugin)) return false; }
        else if (a == "--format") { if (!next(&o->format)) return false; }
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
    // CMake's output (warnings included) goes to a log in the build folder, shown only if configuring fails.
    const fs::path log = b.build / ".cmake" / "api" / "v1" / "juce-hotload-configure.log";
    cmd += " > " + quote(utf8(log)) + " 2>&1";
#ifdef _WIN32
    cmd = "\"" + cmd + "\"";   // cmd.exe drops the outer pair of quotes
#endif
    const bool ok = std::system(cmd.c_str()) == 0;
    if (!ok) {
        std::ifstream in(log);
        std::string line;
        while (std::getline(in, line)) std::cerr << "  " << line << "\n";
    }
    return ok;
}

const char* exporter_label(const std::string& kind) {
    if (kind == "XCODE_MAC") return "Projucer, Xcode";
    if (kind == "VS2019") return "Projucer, Visual Studio 2019";
    if (kind == "VS2022") return "Projucer, Visual Studio 2022";
    if (kind == "VS2026") return "Projucer, Visual Studio 2026";
    return "Projucer";
}

// A Projucer project's builds, for this computer's exporters. Returns false (having said why) when there is none.
bool load_jucer(const Options& o, std::vector<BuildDir>* dirs, std::map<std::string, std::vector<Artifact>>* artifacts) {
    const auto files = find_jucer_files(o.dir);
    if (files.empty()) return false;
    bool any = false;
    for (const auto& f : files) {
        std::string err;
        auto p = read_jucer(f, &err);
        if (!p) {
            std::cerr << utf8(f) << ": " << err << ".\n";
            continue;
        }
        if (p->type != "audioplug") {
            std::cerr << utf8(f) << ": not a plugin project.\n";
            continue;
        }
        bool here = false;
        for (const auto& e : p->exporters) {
            if (!exporter_builds_here(e.kind)) continue;
            here = any = true;
            BuildDir d;
            d.build = e.folder;
            d.source = f;
            d.generator = exporter_label(e.kind);
            dirs->push_back(d);
            (*artifacts)[utf8(d.build)] = jucer_artifacts(*p, e);
        }
        if (!here)
#if defined(__APPLE__)
            std::cerr << utf8(f) << ": no Xcode (macOS) exporter. Add one in the Projucer, save, and build it in Xcode.\n";
#else
            std::cerr << utf8(f) << ": no Visual Studio exporter. Add one in the Projucer, save, and build it in Visual Studio.\n";
#endif
    }
    return any;
}

// The build folders under `dir`, each asked for its targets, or else a Projucer project's. Returns false (having
// said why) when there is none.
bool load(const Options& o, std::vector<BuildDir>* dirs, std::map<std::string, std::vector<Artifact>>* artifacts) {
    *dirs = find_build_dirs(o.dir);
    if (dirs->empty()) {
        if (load_jucer(o, dirs, artifacts)) return true;
        if (!find_jucer_files(o.dir).empty()) return false;   // said why
        std::cerr << "No CMake build folder or Projucer project found in " << utf8(o.dir)
                  << " (looked two levels down). Configure a CMake project once, e.g.\n"
                     "  cmake -S . -B build\n"
                     "or open the folder with your .jucer file.\n";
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

bool is_bundle(const fs::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
#ifdef __APPLE__
    if (ext == ".component") return true;   // an Audio Unit
#endif
    return ext == ".vst3" || ext == ".clap";
}

// Whether this computer can play a plugin of this format.
bool playable(Format f) {
#ifdef __APPLE__
    if (f == Format::AU) return true;
#endif
    return f == Format::VST3 || f == Format::CLAP;
}

// The builds `play` follows: one plugin in one format, every configuration of it (or just --config).
struct Followed {
    fs::path bundle;
    std::string label;   // "My Synth VST3 Debug"
    BuildWatch watch;
};

// Picks the plugin to play from a project. Prints why when it cannot.
bool pick_from_project(const Options& o, std::vector<Followed>* out) {
    std::vector<BuildDir> dirs;
    std::map<std::string, std::vector<Artifact>> arts;
    if (!load(o, &dirs, &arts)) return false;
    std::vector<Artifact> all;
    for (const auto& [_, list] : arts)
        for (const auto& a : list)
            if (playable(a.format) && (o.config.empty() || a.config == o.config) &&
                (o.plugin.empty() || a.plugin == o.plugin))
                all.push_back(a);
    std::vector<std::string> plugins;
    for (const auto& a : all)
        if (std::find(plugins.begin(), plugins.end(), a.plugin) == plugins.end()) plugins.push_back(a.plugin);
    if (plugins.empty()) {
        std::cerr << "No VST3 or CLAP target" << (o.plugin.empty() ? "" : " for " + o.plugin)
                  << (o.config.empty() ? "" : " in " + o.config) << " in this project.\n";
        return false;
    }
    if (plugins.size() > 1) {
        if (o.as_json) std::cout << json{{"event", "choose"}, {"plugins", plugins}}.dump() << std::endl;
        std::cerr << "This project has several plugins; pick one with --plugin:\n";
        for (const auto& p : plugins) std::cerr << "  " << p << "\n";
        return false;
    }
    // VST3 unless asked otherwise, or unless there is none: then CLAP, then an Audio Unit.
    auto has = [&](Format f) { return std::any_of(all.begin(), all.end(), [f](const Artifact& a) { return a.format == f; }); };
    Format want = Format::VST3;
    if (o.format == "clap") want = Format::CLAP;
    else if (o.format == "au") want = Format::AU;
    else if (o.format.empty() && !has(Format::VST3)) want = has(Format::CLAP) ? Format::CLAP : Format::AU;
    for (const auto& a : all) {
        if (a.format != want) continue;
        Followed f{a.bundle, a.plugin + " " + format_name(a.format) + (a.config.empty() ? "" : " " + a.config),
                   BuildWatch(std::chrono::milliseconds(o.settle_ms))};
        out->push_back(std::move(f));
    }
    if (out->empty()) {
        std::cerr << "No " << format_name(want) << " target for " << plugins[0]
                  << (want == Format::AU && !playable(Format::AU) ? " (Audio Units play on macOS only)" : "") << ".\n";
        return false;
    }
    return true;
}

std::string g_said;   // the last thing said, for the page
SessionLog g_log;
double g_beat = -1;   // where the beat is, for the log

void say(const Options& o, const json& event, const std::string& text) {
    if (!text.empty()) g_said = text;
    g_log.line(text, g_beat);
    if (o.as_json) std::cout << event.dump() << std::endl;
    else std::cout << text << std::endl;
}

std::string describe(const LoadReport& r) {
    std::string s = r.info.value("name", std::string("the plugin"));
    if (!r.info.value("version", std::string()).empty()) s += " " + r.info.value("version", std::string());
    char t[32];
    std::snprintf(t, sizeof t, " in %.2f s", r.seconds);
    s += t;
    if (r.state == "carried") s += "; its state carried over (" + std::to_string(r.state_bytes) + " bytes)";
    else if (r.state != "fresh") s += "; state " + r.state;
    return s;
}

// Plays a plugin live, and swaps in each new build as it lands.
int cmd_play(Options o) {
    seed_library();
    int transpose = 0;   // semitones, for what is not drums
    // The beat as it was left, unless another is asked for.
    if (o.pattern.empty() && o.midi_file.empty() && o.input.empty() && !o.fresh) {
        const json memory = read_memory(memory_file(o.dir));
        const json was = memory.contains("beat") && memory["beat"].is_object() ? memory["beat"] : json::object();
        const auto text = [&was](const char* key) {
            return was.contains(key) && was[key].is_string() ? was[key].get<std::string>() : std::string();
        };
        const double tempo = was.contains("tempo") && was["tempo"].is_number() ? was["tempo"].get<double>() : 0;
        Pattern known;
        MidiSong readable;
        std::string error;
        if (!text("midi").empty()) {
            if (read_midi(from_utf8(text("midi")), &readable, &error)) o.midi_file = text("midi");
        } else if (make_pattern(text("pattern"), &known)) {
            o.pattern = text("pattern");
        }
        if (!o.pattern.empty() || !o.midi_file.empty()) {
            if (was.contains("vary") && was["vary"].is_boolean()) o.vary = o.vary || was["vary"].get<bool>();
            if (was.contains("transpose") && was["transpose"].is_number_integer())
                transpose = std::clamp(was["transpose"].get<int>(), -24, 24);
            if (!o.tempo_set && tempo >= 20 && tempo <= 400) {
                o.tempo = tempo;
                o.tempo_set = true;
            }
        }
    }
    std::vector<Followed> followed;
    if (is_bundle(o.dir)) {
        followed.push_back({o.dir, utf8(o.dir.filename()), BuildWatch(std::chrono::milliseconds(o.settle_ms))});
    } else if (!pick_from_project(o, &followed)) {
        return 1;
    }
    for (auto& f : followed) f.watch.baseline(snapshot(f.bundle));

    // The first build: the most recently built of those followed.
    const Followed* first = nullptr;
    for (const auto& f : followed) {
        const Snapshot snap = snapshot(f.bundle);
        if (snap.exists && (!first || snap.newest > snapshot(first->bundle).newest)) first = &f;
    }

    LiveOptions lo;
    lo.null_device = o.null_device;
    lo.sample_rate = o.rate;
    lo.block = o.block;
    lo.tempo = o.tempo;
    lo.pattern_set = !o.pattern.empty();
    lo.source_set = !o.input.empty();
    if (!o.pattern.empty() && !make_pattern(o.pattern, &lo.pattern)) {
        std::cerr << "No pattern called " << o.pattern << ". Patterns: " << pattern_names() << "\n";
        return 64;
    }
    if (const int g = o.pattern.empty() ? -1 : find_groove(o.pattern); g >= 0 && lo.pattern.name == grooves()[size_t(g)].name) {
        make_groove(o.pattern, o.vary, &lo.pattern);
        if (!o.tempo_set) lo.tempo = grooves()[size_t(g)].tempo;
    }
    if (!o.input.empty() && !parse_source(o.input, &lo.source)) {
        std::cerr << "No input called " << o.input << ". Inputs: silence, sine, noise, pulse\n";
        return 64;
    }

    MidiSong song;           // the MIDI file loaded last
    fs::path song_file;
    int song_channel = 0;    // 0: all of them
    if (!o.midi_file.empty()) {
        std::string error;
        song_file = from_utf8(o.midi_file);
        if (!read_midi(song_file, &song, &error)) {
            std::cerr << "Cannot play " << o.midi_file << ": " << error << "\n";
            return 66;
        }
        lo.pattern = song.pattern();
        lo.pattern_set = true;
        if (!o.tempo_set && song.tempo > 0) lo.tempo = song.tempo;
    }
    // What plays before any transposing, and what it is in the library.
    Pattern base = lo.pattern;
    const auto id_of = [&](const fs::path& file, const std::string& pattern) {
        if (file.empty()) return pattern;
        const std::string id = library_id(file);
        return id.empty() ? utf8(file.stem()) : id;
    };
    if (lo.pattern_set && library_pitched(id_of(song_file, lo.pattern.name))) lo.pattern = transposed(lo.pattern, transpose);
    else if (lo.pattern_set) transpose = 0;

    SessionOptions so;
    if (!o.instrument.empty()) {
        const auto found = find_installed(o.instrument);
        if (found.size() != 1) {
            std::cerr << (found.empty() ? "No installed plugin matches " : "Several plugins match ") << o.instrument << "\n";
            for (const auto& f : found) std::cerr << "  " << utf8(f) << "\n";
            return 64;
        }
        so.instrument = found[0];
    }
    so.windows = o.windows;
    for (const auto& e : o.effects) so.effects.push_back(from_utf8(e));
    so.fresh = o.fresh;
    so.restore_chain = o.effects.empty() && !o.fresh;
    so.memory = memory_file(o.dir);
    so.played = utf8(fs::absolute(o.dir));

    BuildCopies copies;
    std::unique_ptr<Session> session;
    std::signal(SIGINT, on_interrupt);
    g_log.open(utf8(fs::weakly_canonical(fs::absolute(o.dir)).stem()));
    g_log.line("juce-hotload plays " + so.played);

    auto tell = [&](const std::vector<Notice>& notices) {
        for (const auto& n : notices)
            if (o.as_json || !n.text.empty()) say(o, n.event, n.text);
    };

    // Commands typed while it plays, one per line, read on a thread of their own and run in the main loop.
    // (Never destroyed: the thread may still be reading when the program ends.)
    static auto& lines_mutex = *new std::mutex;
    static auto& lines = *new std::vector<std::string>;
    std::thread([attached = o.attached] {
        const auto push = [](std::string line) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            std::lock_guard<std::mutex> lock(lines_mutex);
            lines.push_back(std::move(line));
        };
#ifdef _WIN32
        // Not through the C runtime: a thread blocked in its read holds stdin's lock, and exit waits for it.
        const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
        char chunk[256];
        DWORD n = 0;
        std::string line;
        while (in && in != INVALID_HANDLE_VALUE && ReadFile(in, chunk, sizeof chunk, &n, nullptr) && n > 0)
            for (DWORD i = 0; i < n; ++i) {
                if (chunk[i] != '\n') {
                    line += chunk[i];
                    continue;
                }
                push(std::move(line));
                line.clear();
            }
#else
        // Straight from the file descriptor too: glibc's exit() flushes every stdio stream and waits for the lock a
        // thread blocked reading stdin holds.
        char chunk[256];
        std::string line;
        for (;;) {
            const ssize_t n = ::read(0, chunk, sizeof chunk);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            for (ssize_t i = 0; i < n; ++i) {
                if (chunk[i] != '\n') {
                    line += chunk[i];
                    continue;
                }
                push(std::move(line));
                line.clear();
            }
        }
        if (!line.empty()) push(std::move(line));
#endif
        if (attached) push("quit");
    }).detach();
    bool quit = false;
    // Notes played by hand, from MIDI devices and the page, go to whatever is playing now.
    struct Hands {
        std::mutex lock;
        LiveHost* host = nullptr;
        void set(LiveHost* h) {
            const std::lock_guard<std::mutex> g(lock);
            host = h;
        }
        void note(bool on, int key, float velocity) {
            const std::lock_guard<std::mutex> g(lock);
            if (host) host->play_note(on, key, velocity);
        }
    } hands;
    MidiIn midi([&hands](bool on, int key, float velocity) { hands.note(on, key, velocity); });
    std::string pattern_name = lo.pattern.name;
    json playing_info;
    int reloads = 0;
    double level = 0, plugin_load = 0;   // the output's peak and the plugin's slowest block, lately: for the page
    std::uint64_t late_seen = 0;
    GrooveControl groove(o.pattern, o.tempo_set ? o.tempo : 0, o.vary);

    if (!o.midi_file.empty()) groove.other(lo.pattern, song.tempo);
    // The library as last looked at, and as the page gets it.
    std::vector<LibraryGroup> lib;
    json lib_json;
    auto last_look = std::chrono::steady_clock::now();
    const auto look = [&] {
        lib = library();
        lib_json = json::array();
        for (const auto& g : lib) {
            json items = json::array();
            for (const auto& i : g.items) {
                json item = {{"id", i.id}, {"name", i.name}};
                if (!i.genre.empty()) item["genre"] = i.genre;
                if (!i.about.empty()) item["about"] = i.about;
                if (i.tempo > 0) item["tempo"] = i.tempo;
                if (i.builtin) item["builtin"] = true;
                items.push_back(item);
            }
            lib_json.push_back({{"name", g.name}, {"pitched", g.pitched}, {"items", items}});
        }
        last_look = std::chrono::steady_clock::now();
    };
    look();

    auto command_error = [&](const std::string& line, const std::string& error, const json& matches = nullptr) {
        json ev = {{"event", "command_error"}, {"command", line}, {"error", error}};
        std::string text = error + ".";
        if (matches.is_array()) {
            ev["matches"] = matches;
            for (const auto& m : matches) text += "\n  " + m.get<std::string>();
        }
        say(o, ev, text);
    };
    // Writes the last `seconds` heard, from its first sound, to "<plugin> <name>.wav". Returns its length; 0 (and why)
    // when there is nothing.
    const auto keep_audio = [&](double seconds, const std::string& name, fs::path* file, std::string* why) {
        std::vector<float> x = session->host().heard(seconds);
        const auto sounds = [](float v) { return std::fabs(v) > 1e-4f; };
        const auto first = std::find_if(x.begin(), x.end(), sounds);
        if (first == x.end()) {
            *why = "Nothing has been heard yet";
            return 0.0;
        }
        x.erase(x.begin(), first - (first - x.begin()) % 2);
        std::string plugin = playing_info.value("name", std::string("Plugin"));
        for (char& c : plugin)
            if (static_cast<unsigned char>(c) < 32 || std::string("/\\<>:\"|?*").find(c) != std::string::npos) c = '_';
        *file = recordings_folder() / from_utf8(plugin + " " + name + ".wav");
        const int sr = session->host().sample_rate();
        return write_wav24(*file, x, sr, why) ? double(x.size() / 2) / sr : 0.0;
    };
    // The installed plugin meant by `name`; false (and told) when there is none, or several.
    // "NAME --id ID": which plugin of a bundle that holds several. Takes it off the name.
    auto take_id = [](std::string* name) {
        const auto at = name->rfind(" --id ");
        if (at == std::string::npos) return std::string();
        std::string id = name->substr(at + 6);
        id.erase(0, id.find_first_not_of(" \t"));
        id.erase(id.find_last_not_of(" \t") + 1);
        name->erase(at);
        name->erase(name->find_last_not_of(" \t") + 1);
        return id;
    };
    auto installed = [&](const std::string& line, std::string name, const std::string& what, fs::path* out) {
        if (name.size() > 1 && (name.front() == '"' || name.front() == '\'') && name.back() == name.front())
            name = name.substr(1, name.size() - 2);
        if (name.empty()) {
            command_error(line, "Which " + what + "? Type part of its name after the command");
            return false;
        }
        const auto found = find_installed(name);
        if (found.empty()) {
            std::string where;
            for (const auto& f : plugin_folders()) where += (where.empty() ? "" : ", ") + utf8(f);
            command_error(line, "No installed " + what + " matches \"" + name + "\" (looked in " + where + ")");
            return false;
        }
        if (found.size() > 1) {
            json matches = json::array();
            for (const auto& f : found) matches.push_back(utf8(f));
            command_error(line, "Several " + what + "s match \"" + name + "\"; use a longer name or its path", matches);
            return false;
        }
        *out = found[0];
        return true;
    };
    Panel panel;
    // What to play the next time: only once somebody has chosen it.
    bool beat_chosen = !o.pattern.empty() || !o.midi_file.empty();
    const auto note_beat = [&] {
        // "none" is for now: starting in silence the next time would only puzzle.
        if (!beat_chosen || !session || pattern_name == "none") return;
        json beat = {{"pattern", pattern_name}, {"tempo", groove.fixed_tempo()}, {"vary", groove.varied()},
                     {"transpose", transpose}};
        if (!song_file.empty()) beat["midi"] = utf8(fs::absolute(song_file));
        session->set_beat(beat);
    };
    const auto play_change = [&](const GrooveChange& c, const std::string& text) {
        Pattern next;
        if (c.has_pattern) {
            pattern_name = c.pattern.name;
            base = c.pattern;
            next = library_pitched(id_of(song_file, pattern_name)) ? transposed(base, transpose) : base;
        }
        if (c.has_pattern || c.tempo > 0)
            session->host().change_at_next_bar(c.has_pattern ? &next : nullptr, c.tempo);
        if (c.has_pattern) session->host().set_paused(false);   // asking for a beat is asking to hear it
        beat_chosen = beat_chosen || c.has_pattern || c.tempo > 0;
        note_beat();
        say(o, {{"event", "groove"}, {"pattern", c.has_pattern ? json(c.pattern.name) : json()},
                {"tempo", c.tempo > 0 ? json(c.tempo) : json()}, {"text", text}}, text);
    };
    // One command: chain, add [POS] NAME, remove N, bypass N, move N M, open N, w, help, quit.
    auto run_command = [&](const std::string& line) {
        std::istringstream words(line);
        std::string cmd;
        if (!(words >> cmd)) return;
        std::transform(cmd.begin(), cmd.end(), cmd.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        std::vector<std::string> args;
        for (std::string w; words >> w;) args.push_back(w);
        // A number from 1, as typed; 0 when it is not one.
        const auto number = [](const std::string& a) {
            char* end = nullptr;
            const long v = std::strtol(a.c_str(), &end, 10);
            return end && *end == 0 && v > 0 && v < 1000 ? static_cast<std::size_t>(v) : std::size_t(0);
        };
        if (cmd == "quit" || cmd == "q" || cmd == "exit") {
            quit = true;
            return;
        }
        if (cmd == "help" || cmd == "?") {
            const std::vector<std::string> help = {
                "pause             the beat stops at once; pause again (or play) carries on from there",
                "] or [            the next or previous drum groove, from the next bar",
                "groove NAME       that groove (or its number); grooves lists them",
                "tempo BPM         that tempo for every groove; tempo auto: each brings its own",
                "midi              the MIDI devices; midi N hears only that one, midi all, midi off",
                "load NAME         a MIDI file in the library (Bass/Walking, or any file's path); files lists them",
                "transpose N       what is not drums, N semitones up (or down, -N); transpose 0 to undo",
                "library           the folder of MIDI files, in Finder",
                "channel N         only that channel of the MIDI file; channel all",
                "instrument NAME   an installed instrument played into your effect; instrument off",
                "input NAME        what your effect hears: pulse, sine, noise, silence, or live (the sound card's input)",
                "vary              each repeat a little different, on or off",
                "chain             the effects, in order",
                "add NAME          an installed effect (part of its name, or its full path) at the end",
                "add POS NAME      the same, as effect POS",
                "  ... --id ID       one plugin of a bundle that holds several (juce-hotload plugins shows them)",
                "remove N          effect N out of the chain",
                "bypass N          effect N off, or on again",
                "move N M          effect N to place M",
                "open N            effect N's window",
                "w                 every window that is closed",
                "controls          the window with the controls, if you closed it",
                "save [MINUTES]    the last minutes of what you heard (5 unless you say fewer) as a WAV file",
                "recordings        the folder they are in",
                "quit (or q)       stop playing",
            };
            std::string text = "Commands (type one and Enter):";
            for (const auto& h : help) text += "\n  " + h;
            say(o, {{"event", "help"}, {"commands", help}}, text);
            return;
        }
        if (cmd == "controls") {
            if (!o.panel) return command_error(line, "The controls are off (--no-panel)");
            if (!o.as_json) panel.open(!o.browser);
            return;
        }
        if (!session) return command_error(line, "nothing is playing yet");
        if (cmd == "pause" || cmd == "play") {
            const bool paused = cmd == "pause" && !session->host().paused();
            session->host().set_paused(paused);
            return say(o, {{"event", paused ? "paused" : "resumed"}}, paused ? "Paused." : "Playing.");
        }
        if (cmd == "recordings") {
            std::error_code ec;
            fs::create_directories(recordings_folder(), ec);
            say(o, {{"event", "recordings"}, {"folder", utf8(recordings_folder())}}, "Recordings are in " + utf8(recordings_folder()));
            if (o.windows && !o.as_json) open_outside(utf8(recordings_folder()));
            return;
        }
        if (cmd == "save") {
            const double minutes = args.empty() ? LiveHost::kKeptSeconds / 60.0 : std::strtod(args[0].c_str(), nullptr);
            if (!(minutes > 0)) return command_error(line, "Type save, or save and a number of minutes (at most 5)");
            fs::path file;
            std::string why;
            const double seconds = keep_audio(minutes * 60, time_stamp(), &file, &why);
            if (seconds <= 0) return command_error(line, why);
            char length[32];
            std::snprintf(length, sizeof length, "%d:%02d", int(seconds) / 60, int(seconds) % 60);
            return say(o, {{"event", "saved"}, {"file", utf8(file)}, {"seconds", seconds}},
                       "Saved the last " + std::string(length) + " as " + utf8(file));
        }
        if (cmd == "midi") {
            if (args.size() == 1 && args[0] == "off") midi.none();
            else if (args.size() == 1 && args[0] == "all") midi.all();
            else if (args.size() == 1 && !midi.only(int(number(args[0])) - 1))
                return command_error(line, "No MIDI device " + args[0] + "; type midi for the list");
            json list = json::array();
            std::string text;
            for (const auto& d : midi.devices()) {
                list.push_back({{"name", d.name}, {"on", d.on}});
                text += (text.empty() ? "" : "\n") + std::string("  ") + std::to_string(list.size()) + "  " + d.name +
                        (d.on ? "  (on)" : "  (off)");
            }
            say(o, {{"event", "midi"}, {"devices", list}}, text.empty() ? "No MIDI devices found." : "MIDI devices:\n" + text);
            return;
        }
        if (const GrooveChange c = groove.handle(line); c.handled) {
            if (c.has_pattern) {
                song = {};
                song_file.clear();
            }
            play_change(c, c.text);
            return;
        }
        std::string error;
        // What follows the command, spaces and all.
        std::string tail = line.substr(std::min(line.size(), line.find_first_not_of(" \t") + cmd.size()));
        tail.erase(0, std::min(tail.size(), tail.find_first_not_of(" \t")));
        while (!tail.empty() && (tail.back() == ' ' || tail.back() == '\t')) tail.pop_back();
        if (cmd == "files") {
            look();
            json list = json::array();
            std::string text = "In " + utf8(library_folder()) + ":";
            for (const auto& g : lib) {
                std::string names;
                for (const auto& i : g.items)
                    if (!i.builtin) {
                        list.push_back(i.id);
                        names += (names.empty() ? "" : ", ") + i.name;
                    }
                text += "\n  " + g.name + ": " + (names.empty() ? "(none)" : names);
            }
            say(o, {{"event", "files"}, {"files", list}}, text);
            return;
        }
        if (cmd == "library") {
            std::error_code ec;
            fs::create_directories(library_folder(), ec);
            say(o, {{"event", "library"}, {"folder", utf8(library_folder())}}, "The MIDI files are in " + utf8(library_folder()));
            if (o.windows && !o.as_json) open_outside(utf8(library_folder()));
            return;
        }
        if (cmd == "input") {
            Source src;
            if (!parse_source(tail, &src))
                return command_error(line, "input takes pulse, sine, noise, silence or live");
            std::string err;
            if (!session->set_source(src, &err)) return command_error(line, "Can't change the input: " + err);
            const bool plays_in = session->instrument() != nullptr;
            return say(o, {{"event", "input"}, {"source", source_name(src)}},
                       std::string(src == Source::Live ? "Your effect hears the sound card's input."
                                                       : "Your effect hears " + std::string(source_name(src)) + ".") +
                           (plays_in ? " (An instrument plays into it now; remove it to hear the input.)" : ""));
        }
        if (cmd == "transpose") {
            char* end = nullptr;
            const long n = std::strtol(tail.c_str(), &end, 10);
            if (tail.empty() || (end && *end) || n < -24 || n > 24)
                return command_error(line, "transpose takes a number of semitones from -24 to 24");
            transpose = int(n);
            const std::string id = id_of(song_file, pattern_name);
            if (!library_pitched(id)) {
                note_beat();
                return say(o, {{"event", "transpose"}, {"transpose", transpose}},
                           "Transpose " + std::to_string(transpose) + ", for what is not drums.");
            }
            const Pattern next = transposed(base, transpose);
            session->host().change_at_next_bar(&next, 0);
            note_beat();
            return say(o, {{"event", "transpose"}, {"transpose", transpose}},
                       "Next bar: " + id + (transpose ? ", " + std::string(transpose > 0 ? "up " : "down ") +
                                                    std::to_string(std::abs(transpose)) + " semitone" +
                                                    (std::abs(transpose) == 1 ? "" : "s")
                                              : std::string(", as written")) + ".");
        }
        if (cmd == "load") {
            if (tail.size() > 1 && (tail.front() == '"' || tail.front() == '\'') && tail.back() == tail.front())
                tail = tail.substr(1, tail.size() - 2);
            if (tail.empty()) return command_error(line, "Load what? Type a MIDI file's path, or the name of one kept");
            look();
            fs::path file = library_file(tail);
            std::error_code ec;
            if (file.empty() && fs::is_regular_file(from_utf8(tail), ec)) file = from_utf8(tail);
            if (file.empty()) return command_error(line, "No MIDI file " + tail);
            MidiSong next;
            if (!read_midi(file, &next, &error)) return command_error(line, "Cannot play " + utf8(file.filename()) + ": " + error);
            song = std::move(next);
            song_file = file;
            song_channel = 0;
            std::string text = "Next bar: " + song.name + ", " + std::to_string(song.notes.size()) + " notes";
            if (song.channels.size() > 1) text += " on " + std::to_string(song.channels.size()) + " channels";
            if (song.tempo_changes) text += "; it changes tempo, which is not followed";
            return play_change(groove.other(song.pattern(), song.tempo), text + ".");
        }
        if (cmd == "channel") {
            if (song.notes.empty()) return command_error(line, "No MIDI file is playing");
            const int c = tail == "all" ? 0 : static_cast<int>(number(tail));
            if (tail != "all" && std::find(song.channels.begin(), song.channels.end(), c) == song.channels.end())
                return command_error(line, "The file has no notes on channel " + tail);
            song_channel = c;
            return play_change(groove.other(song.pattern(c), song.tempo),
                               "Next bar: " + song.name + (c ? ", channel " + std::to_string(c) : ", every channel") + ".");
        }
        if (cmd == "instrument") {
            if (tail == "off") {
                if (!session->remove_instrument(&error)) return command_error(line, error);
            } else if (tail == "open") {
                if (!o.windows) return command_error(line, "the windows are off (--no-window)");
                if (!session->open_instrument(&error)) return command_error(line, error);
            } else {
                fs::path found;
                std::string name = tail;
                const std::string id = take_id(&name);
                if (!installed(line, name, "instrument", &found)) return;
                if (!session->set_instrument(found, &error, id))
                    return command_error(line, "Could not use " + utf8(found.filename()) + ": " + error);
                if (pattern_name == "none" && !lo.pattern_set) {
                    Pattern chord;   // something to hear it by
                    make_pattern("chord", &chord);
                    play_change(groove.other(chord, 0), "");
                }
            }
            return tell(session->take_notices());
        }
        if (cmd[0] == 'w' && args.empty()) {
            if (!o.windows) return command_error(line, "the windows are off (--no-window)");
            session->open_windows();
        } else if (cmd == "chain") {
            const json ev = session->chain_json();
            std::string text = ev["effects"].empty() ? "No effects; add one with: add NAME" : "Effects:";
            for (const auto& e : ev["effects"]) {
                char row[64];
                std::snprintf(row, sizeof row, "  %zu  ", e["index"].get<std::size_t>());
                char load[32];
                std::snprintf(load, sizeof load, "%.0f%%", e["load"].get<double>() * 100.0);
                text += "\n" + std::string(row) + e["name"].get<std::string>() + " (" +
                        e["format"].get<std::string>() + ")  " +
                        (e["failed"].get<bool>() ? "bypassed (it crashed or hung)"
                                                 : e["bypassed"].get<bool>() ? "bypassed" : "on") +
                        ", window " + (e["window_open"].get<bool>() ? "open" : "closed") + ", " + load +
                        " of a block at most";
            }
            say(o, ev, text);
        } else if (cmd == "add") {
            // The name is the rest of the line, spaces and all; a number first is the place.
            std::string rest = line.substr(line.find_first_not_of(" \t"));
            rest = rest.substr(std::min(rest.size(), rest.find_first_of(" \t")));
            std::size_t at = session->effects().size();
            if (args.size() > 1 && number(args[0])) {
                at = std::min(number(args[0]) - 1, at);
                rest = rest.substr(rest.find(args[0]) + args[0].size());
            }
            const auto first = rest.find_first_not_of(" \t"), last = rest.find_last_not_of(" \t");
            std::string name = first == std::string::npos ? std::string() : rest.substr(first, last - first + 1);
            fs::path found;
            const std::string id = take_id(&name);
            if (!installed(line, name, "effect", &found)) return;
            if (!session->add_effect(found, at, &error, id))
                return command_error(line, "Could not add " + utf8(found.filename()) + ": " + error);
        } else if (cmd == "remove" || cmd == "bypass" || cmd == "open") {
            const std::size_t n = args.size() == 1 ? number(args[0]) : 0;
            if (!n) return command_error(line, "Which effect? Type " + cmd + " and its number (chain lists them)");
            if (cmd == "open" && !o.windows) return command_error(line, "the windows are off (--no-window)");
            const bool ok = cmd == "remove"   ? session->remove_effect(n - 1, &error)
                            : cmd == "bypass" ? session->toggle_bypass(n - 1, &error)
                                              : session->open_effect(n - 1, &error);
            if (!ok) return command_error(line, error);
        } else if (cmd == "move") {
            const std::size_t from = args.size() == 2 ? number(args[0]) : 0;
            const std::size_t to = args.size() == 2 ? number(args[1]) : 0;
            if (!from || !to) return command_error(line, "Type move, the effect's number and its new place");
            if (!session->move_effect(from - 1, to - 1, &error)) return command_error(line, error);
        } else {
            return command_error(line, "No command " + cmd + "; type help for the commands");
        }
        tell(session->take_notices());
    };

    // Starts the session on its first build; the pattern and input default by what the plugin is.
    auto begin = [&](const Followed& f) -> bool {
        session = std::make_unique<Session>(lo, &copies, so);
        const LoadReport rep = session->start(f.bundle);
        const auto notices = session->take_notices();
        if (!rep.ok) {
            tell(notices);
            say(o, {{"event", "failed"}, {"build", utf8(f.bundle)}, {"error", rep.error}},
                "Could not play " + f.label + ": " + rep.error);
            session.reset();
            return false;
        }
        const bool instrument = rep.info.value("instrument", false);
        hands.set(&session->host());
        playing_info = rep.info;
        pattern_name = session->options().pattern.name;
        if (!lo.pattern_set) base = session->options().pattern;   // chosen by what the plugin is
        if (const int g = lo.pattern_set || o.tempo_set ? -1 : find_groove(pattern_name);
            g >= 0 && grooves()[size_t(g)].name == pattern_name)
            session->host().change_at_next_bar(nullptr, grooves()[size_t(g)].tempo);   // a groove brings its tempo
        note_beat();
        say(o, {{"event", "playing"}, {"build", utf8(f.bundle)}, {"info", rep.info}, {"seconds", rep.seconds}},
            "Playing " + f.label + ": " + describe(rep) + (instrument ? ", pattern " : ", input ") +
                (instrument ? session->options().pattern.name : source_name(session->options().source)) + ".");
        tell(notices);
        return true;
    };

    const auto publish = [&] {
        json st = {{"message", g_said}, {"pattern", pattern_name}, {"vary", groove.varied()}, {"reloads", 0}};
        json grooves_list = json::array(), devices = json::array(), notes = json::array();
        for (const auto& g : grooves()) grooves_list.push_back({{"name", g.name}, {"feel", g.feel}, {"tempo", g.tempo}});
        for (const auto& d : midi.devices()) devices.push_back({{"name", d.name}, {"on", d.on}});
        if (session) {
            const bool instrument = playing_info.value("instrument", false);
            for (const auto& n : session->host().played())
                notes.push_back({n.number, n.key, std::round(double(n.velocity) * 100) / 100, n.live});
            st["plugin"] = playing_info;
            const json chain = session->chain_json();
            st["instrument"] = chain["instrument"];
            st["source"] = !instrument && !session->instrument() ? std::string(source_name(session->options().source))
                           : pattern_name == "none" ? std::string("MIDI only") : pattern_name;
            st["effects"] = chain["effects"];
            st["paused"] = session->host().paused();
            st["beats"] = session->host().beats();
            st["tempo"] = session->host().tempo();
            st["device"] = o.null_device ? std::string("No sound card") : session->host().device_name();
            st["reloads"] = reloads;
            st["late"] = late_seen;
        }
        if (std::chrono::steady_clock::now() - last_look > std::chrono::seconds(2)) look();   // changed in Finder
        const std::string playing = id_of(song_file, pattern_name);
        st["library"] = lib_json;
        st["playing"] = playing;
        st["transpose"] = transpose;
        st["transposes"] = library_pitched(playing);
        st["auto_tempo"] = groove.fixed_tempo() <= 0;
        st["beats_per_bar"] = base.beats_per_bar > 0 ? base.beats_per_bar : 4.0;
        st["level"] = level;
        st["load"] = plugin_load;
        st["song"] = {{"name", song.name}, {"channels", song.channels}, {"channel", song_channel}};
        st["grooves"] = grooves_list;
        st["midi"] = devices;
        st["notes"] = notes;
        panel.publish(st.dump(-1, ' ', false, json::error_handler_t::replace));
    };
    // Read when the controls first ask for the plugins, not at every start (tests start many sessions).
    PluginIndex plugin_index(plugin_index_file(), helper_path());
    if (o.panel) {
        const bool up = panel.start(
            o.panel_port,
            [](std::string line) {
                const std::lock_guard<std::mutex> lock(lines_mutex);
                lines.push_back(std::move(line));
            },
            [&hands](int key, float velocity) {
                hands.note(true, key, velocity);
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
                hands.note(false, key, 0);
            },
            [&plugin_index] {
                plugin_index.start();
                return plugin_index.to_json().dump(-1, ' ', false, json::error_handler_t::replace);
            },
            [](std::string name, std::string group, std::string bytes) {
                std::string error;
                const fs::path file = keep_midi(name, bytes, library_drop_folder(group), &error);
                if (file.empty()) return error;
                const std::lock_guard<std::mutex> lock(lines_mutex);
                lines.push_back("load " + library_id(file));
                return std::string();
            });
        if (up) {
            publish();
            const bool window = o.windows && !o.as_json && panel.open(!o.browser);
            say(o, {{"event", "panel"}, {"url", panel.url()}},
                window ? "The controls are in their own window." : "The controls are at " + panel.url());
        } else {
            say(o, {{"event", "panel_failed"}}, "The controls could not start; type help for the commands.");
        }
    }

    if (first) {
        if (!begin(*first) && followed.size() == 1 && o.seconds > 0) return 1;
    } else {
        say(o, {{"event", "waiting"}}, "Waiting for the first build of " + followed[0].label + "...");
    }
    if (session && !o.as_json)
        std::cout << "  on " << (o.null_device ? std::string("no device") : session->host().device_name()) << " at "
                  << session->host().sample_rate() << " Hz, " << lo.block << "-frame blocks, " << lo.tempo
                  << " BPM. Rebuild to reload" << (o.seconds > 0 ? "" : "; Ctrl-C to stop") << ". Type help for the commands." << std::endl;

    const auto start = std::chrono::steady_clock::now();
    double peak = 0, worst = 0, overall_peak = 0, overall_worst = 0, last_line = 0;
    bool hung = false;
    int failed_reloads = 0;
    auto last_answer = std::chrono::steady_clock::now();
    std::uint64_t last_current = 0;
    LiveStats s;
    std::uint64_t late_logged = 0;
    double late_at = -1;
    while (!g_interrupted && !quit) {
        if (o.panel) {
            // The page wants fresher news than the rest of this loop needs.
            const auto wake = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
            for (auto at = wake - std::chrono::milliseconds(200); at <= wake; at += std::chrono::milliseconds(50)) {
                std::this_thread::sleep_until(at);
                publish();
                const std::lock_guard<std::mutex> lock(lines_mutex);
                if (!lines.empty()) break;
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(o.interval_ms < 250 ? o.interval_ms : 250));
        }
        midi.tick();
        const auto now = std::chrono::steady_clock::now();
        const double t = std::chrono::duration<double>(now - start).count();

        // A new build?
        for (auto& f : followed) {
            const auto ev = f.watch.step(snapshot(f.bundle), now);
            if (ev == BuildWatch::Event::Started && !o.as_json) std::cout << "Building " << f.label << "..." << std::endl;
            if (ev != BuildWatch::Event::Ready) continue;
            if (!session) {
                begin(f);
                continue;
            }
            const LoadReport rep = session->reload(f.bundle);
            const auto notices = session->take_notices();
            if (rep.ok) {
                ++reloads;
                playing_info = rep.info;
                hung = false;
                last_answer = now;
                say(o, {{"event", "reloaded"}, {"build", utf8(f.bundle)}, {"info", rep.info}, {"state", rep.state},
                        {"state_bytes", rep.state_bytes}, {"seconds", rep.seconds}},
                    "Reloaded " + f.label + ": " + describe(rep) + ".");
                tell(notices);
            } else {
                tell(notices);
                ++failed_reloads;
                say(o, {{"event", "reload_failed"}, {"build", utf8(f.bundle)}, {"error", rep.error}},
                    "The new build of " + f.label + " did not load (" + rep.error + "); the last one keeps playing.");
            }
        }
        std::vector<std::string> typed;
        {
            std::lock_guard<std::mutex> lock(lines_mutex);
            typed.swap(lines);
        }
        for (const auto& line : typed)
            if (!quit) run_command(line);
        if (quit) break;
        if (!session) {
            if (o.seconds > 0 && t >= o.seconds) break;
            continue;
        }

        session->tick();
        tell(session->take_notices());

        const LiveStats now_stats = session->host().take_stats();
        peak = std::max(peak, now_stats.peak);
        worst = std::max(worst, now_stats.worst_load);
        overall_peak = std::max(overall_peak, now_stats.peak);
        overall_worst = std::max(overall_worst, now_stats.worst_load);
        s = now_stats;
        level = now_stats.peak;
        plugin_load = now_stats.worst_load;
        g_beat = session->host().beats();
        if (s.late > late_logged && t - late_at >= 1.0) {
            char text[96];
            std::snprintf(text, sizeof text, "%llu late blocks (%llu in all); the slowest took %.0f%% of its time",
                          static_cast<unsigned long long>(s.late - late_logged), static_cast<unsigned long long>(s.late),
                          now_stats.worst_load * 100.0);
            g_log.line(text, g_beat);
            late_logged = s.late;
            late_at = t;
        }
        late_seen = s.late;

        // A live helper that has answered nothing in time for 3 s is stuck, or its plugin is far too slow.
        const bool crashed = session->current() && session->current()->crashed;
        if (s.current_blocks != last_current || session->host().swapping()) {
            last_current = s.current_blocks;
            last_answer = now;
            if (hung) say(o, {{"event", "answering"}}, "The plugin is answering again.");
            hung = false;
        } else if (!hung && !crashed && now - last_answer > std::chrono::seconds(3)) {
            hung = true;
            say(o, {{"event", "hung"}},
                "The plugin has not answered in time for 3 s: it is hung, or much too slow for " +
                    std::to_string(lo.block) + "-frame blocks. Playing silence.");
        }

        if (o.as_json && t - last_line >= 1.0) {
            last_line = t;
            std::cout << json{{"event", "stats"}, {"t", t}, {"blocks", s.blocks}, {"late", s.late}, {"peak", peak},
                              {"slowest", worst}}.dump() << std::endl;
            peak = worst = 0;
        }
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
    const bool crashed = session && session->current() && session->current()->crashed;
    json effects = json::array();
    if (session)
        for (const auto& e : session->effects())
            effects.push_back(
                {{"name", e.name}, {"loaded", e.run != nullptr}, {"bypassed", e.bypassed || e.failed}});
    const std::uint64_t changes = session ? session->host().changes() : 0;
    hands.set(nullptr);
    if (session) {
        session->stop();
        tell(session->take_notices());
        // What was played last, kept without being asked: one file, replaced each time.
        fs::path file;
        std::string why;
        if (s.blocks * std::uint64_t(lo.block) > 10u * std::uint64_t(session->host().sample_rate())) {
            if (keep_audio(LiveHost::kKeptSeconds, "last session", &file, &why) > 0)
                say(o, {{"event", "kept"}, {"file", utf8(file)}}, "The end of this session is kept as " + utf8(file));
            else say(o, {{"event", "not_kept"}, {"error", why}}, "");
        }
    }
    {
        char text[128];
        std::snprintf(text, sizeof text, "Ended: %llu blocks, %llu late, %d reloads, peak %.1f dB",
                      static_cast<unsigned long long>(s.blocks), static_cast<unsigned long long>(s.late), reloads, db(overall_peak));
        g_log.line(text);
        if (!o.as_json && session) std::cout << "The log is " << utf8(g_log.file()) << std::endl;
    }
    if (o.as_json)
        std::cout << json{{"event", "summary"}, {"blocks", s.blocks}, {"late", s.late}, {"swaps", s.swaps}, {"pattern_changes", changes},
                          {"reloads", reloads}, {"failed_reloads", failed_reloads}, {"crashed", crashed},
                          {"hung", hung}, {"peak", overall_peak}, {"slowest", overall_worst}, {"effects", effects}}
                         .dump()
                  << std::endl;
    if (!session && !first) return 2;
    return crashed ? 3 : 0;
}

}   // namespace

int main(int argc, char** argv) {
    Options o;
    if (!parse(argc, argv, &o)) {
        usage();
        return 64;
    }
    if (o.command == "grooves") {
        std::cout << GrooveControl::list() << std::endl;
        return 0;
    }
    if (o.command == "plugins") {
        PluginIndex index(plugin_index_file(), helper_path());
        index.start();
        json j;
        do {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            j = index.to_json();
        } while (j["scanning"].get<bool>());
        if (o.as_json) {
            std::cout << j["plugins"].dump(-1, ' ', false, json::error_handler_t::replace) << std::endl;
            return 0;
        }
        for (const char* kind : {"effect", "instrument", "unknown"}) {
            bool header = false;
            for (const auto& p : j["plugins"]) {
                if (p["kind"] != kind) continue;
                if (!header) std::cout << (header = true, std::string(kind) == "unknown" ? "Could not be read" : std::string(kind) + "s") << ":\n";
                std::cout << "  " << p["name"].get<std::string>() << "  (" << p["format"].get<std::string>()
                          << (p["vendor"].get<std::string>().empty() ? "" : ", " + p["vendor"].get<std::string>())
                          << ")  " << (std::string(kind) == "unknown" ? p.value("error", std::string()) : p["category"].get<std::string>()) << "\n";
            }
        }
        return 0;
    }
    if (o.command == "play") return cmd_play(o);
    return o.command == "targets" ? cmd_targets(o) : cmd_watch(o);
}
