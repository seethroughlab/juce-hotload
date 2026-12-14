// juce-hotload: target discovery and build watching (milestone 1).
//
//   juce-hotload targets [project-or-build-dir] [--json] [--no-configure]
//   juce-hotload watch   [project-or-build-dir] [--json] [--no-configure] [--config NAME]
//                           [--interval MS] [--settle MS]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "discovery.h"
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
};

void usage() {
    std::cerr << "usage:\n"
                 "  juce-hotload targets [project-or-build-dir] [--json] [--no-configure]\n"
                 "  juce-hotload watch   [project-or-build-dir] [--json] [--no-configure] [--config NAME]\n"
                 "                          [--interval MS] [--settle MS]\n";
}

bool parse(int argc, char** argv, Options* o) {
    if (argc < 2) return false;
    o->command = argv[1];
    if (o->command != "targets" && o->command != "watch") return false;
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

}   // namespace

int main(int argc, char** argv) {
    Options o;
    if (!parse(argc, argv, &o)) {
        usage();
        return 64;
    }
    return o.command == "targets" ? cmd_targets(o) : cmd_watch(o);
}
