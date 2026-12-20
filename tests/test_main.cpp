// Tests for target discovery and build watching. Each test builds the files it reads in a temporary folder:
// CMake File API replies shaped like a Ninja build on macOS and a Visual Studio build on Windows.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <fstream>
#include <iostream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <set>

#include "copies.h"
#include "discovery.h"
#include "ipc.h"
#include "jucer.h"
#include "groove_control.h"
#include "grooves.h"
#include "library.h"
#include "midi_file.h"
#include "pattern.h"
#include "plugin_index.h"
#include "watch.h"

namespace {

using namespace hotload;
int failures = 0;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            ++failures;                                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond << "\n"; \
        }                                                                                 \
    } while (0)

void write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

// A path as JSON and CMakeCache.txt hold it: forward slashes on every platform, as CMake writes them.
std::string jp(const fs::path& p) { return utf8(p.generic_u8string()); }

fs::path temp_dir(const std::string& name) {
    const fs::path d = fs::temp_directory_path() / ("juce-hotload-test-" + name);
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}

std::string target_json(const std::string& name, const std::string& type, const std::string& artifact) {
    std::string j = R"({"name":")" + name + R"(","type":")" + type + R"(")";
    // Several artifacts, separated by '|'.
    if (!artifact.empty()) {
        std::string list;
        size_t from = 0;
        for (;;) {
            const auto bar = artifact.find('|', from);
            list += std::string(list.empty() ? "" : ",") + R"({"path":")" + artifact.substr(from, bar - from) + R"("})";
            if (bar == std::string::npos) break;
            from = bar + 1;
        }
        j += R"(,"artifacts":[)" + list + "]";
    }
    return j + "}";
}

// A build folder with a reply to this tool's query: `configs` names the configurations, and each gets the
// targets from `targets` (name, type, artifact path with {C} for the configuration).
struct T { std::string name, type, artifact; };
fs::path fake_build(const fs::path& root, const std::vector<std::string>& configs, const std::vector<T>& targets) {
    const fs::path src = root / "proj", build = src / "build";
    write(src / "CMakeLists.txt", "project(x)\n");
    write(build / "CMakeCache.txt", "CMAKE_HOME_DIRECTORY:INTERNAL=" + jp(src) +
                                        "\nCMAKE_GENERATOR:INTERNAL=Ninja\nCMAKE_COMMAND:INTERNAL=cmake\n");
    const fs::path reply = build / ".cmake" / "api" / "v1" / "reply";
    std::string confs;
    for (const auto& c : configs) {
        std::string ts;
        for (const auto& t : targets) {
            std::string art = t.artifact;
            for (auto pos = art.find("{C}"); pos != std::string::npos; pos = art.find("{C}"))
                art.replace(pos, 3, c);
            const std::string file = "target-" + t.name + "-" + c + ".json";
            write(reply / file, target_json(t.name, t.type, art));
            ts += std::string(ts.empty() ? "" : ",") + R"({"name":")" + t.name + R"(","jsonFile":")" + file + R"("})";
        }
        confs += std::string(confs.empty() ? "" : ",") + R"({"name":")" + c + R"(","targets":[)" + ts + "]}";
    }
    write(reply / "codemodel-v2-1.json", R"({"paths":{"build":")" + jp(build) + R"(","source":")" + jp(src) +
                                             R"("},"configurations":[)" + confs + "]}");
    write(reply / "index-2026-01-01T00-00-00-0000.json",
          R"({"reply":{"client-juce-hotload":{"query.json":{"responses":[{"kind":"codemodel","jsonFile":"codemodel-v2-1.json"}]}}}})");
    return src;
}

void test_mac_ninja() {
    const fs::path root = temp_dir("mac");
    const fs::path src = fake_build(root, {"Debug"}, {
        {"MyPlugin", "STATIC_LIBRARY", "MyPlugin_artefacts/{C}/libMy Plugin_SharedCode.a"},
        {"MyPlugin_VST3", "MODULE_LIBRARY", "MyPlugin_artefacts/{C}/VST3/My Plugin.vst3/Contents/MacOS/My Plugin"},
        {"MyPlugin_CLAP", "MODULE_LIBRARY", "MyPlugin_artefacts/{C}/CLAP/My Plugin.clap/Contents/MacOS/My Plugin"},
        {"MyPlugin_AU", "MODULE_LIBRARY", "MyPlugin_artefacts/{C}/AU/My Plugin.component/Contents/MacOS/My Plugin"},
        {"MyPlugin_Standalone", "EXECUTABLE", "MyPlugin_artefacts/{C}/Standalone/My Plugin.app/Contents/MacOS/My Plugin"},
        {"MyPlugin_vst3_helper", "UTILITY", ""},
        {"juceaide", "EXECUTABLE", "JUCE/tools/juceaide"},
    });
    const auto dirs = find_build_dirs(src);
    CHECK(dirs.size() == 1);
    if (dirs.empty()) return;
    std::string err;
    const auto arts = plugin_artifacts(read_artifacts(dirs[0].build, &err));
    CHECK(err.empty());
    CHECK(arts.size() == 4);   // VST3, CLAP, AU, Standalone; not the shared code, helper or juceaide
    for (const auto& a : arts) {
        CHECK(a.plugin == "MyPlugin");
        CHECK(a.config == "Debug");
    }
    if (arts.size() == 4) {
        CHECK(arts[0].format == Format::VST3);
        CHECK(arts[0].bundle.filename() == "My Plugin.vst3");
        CHECK(arts[1].format == Format::CLAP);
        CHECK(arts[1].bundle.filename() == "My Plugin.clap");
        CHECK(arts[2].format == Format::AU);
        CHECK(arts[3].format == Format::Standalone);
        CHECK(arts[3].bundle.filename() == "My Plugin.app");
    }
}

void test_windows_visual_studio() {
    const fs::path root = temp_dir("win");
    const fs::path src = fake_build(root, {"Debug", "Release"}, {
        {"MyPlugin_VST3", "MODULE_LIBRARY",
         "MyPlugin_artefacts/{C}/VST3/My Plugin.vst3/Contents/x86_64-win/My Plugin.vst3|"
         "MyPlugin_artefacts/{C}/VST3/My Plugin.vst3/Contents/x86_64-win/My Plugin.pdb"},
        {"MyPlugin_CLAP", "MODULE_LIBRARY", "MyPlugin_artefacts/{C}/CLAP/My Plugin.clap"},
    });
    std::string err;
    const auto arts = plugin_artifacts(read_artifacts(find_build_dirs(src).at(0).build, &err));
    CHECK(arts.size() == 4);   // two formats x two configurations; the .pdb dropped
    if (arts.size() == 4) {
        CHECK(arts[0].format == Format::VST3 && arts[0].config == "Debug");
        CHECK(arts[0].bundle.filename() == "My Plugin.vst3");
        CHECK(arts[0].bundle.parent_path().filename() == "VST3");   // the folder, not the file inside it
        CHECK(arts[1].config == "Release");
        CHECK(arts[2].format == Format::CLAP);
        CHECK(arts[2].bundle == arts[2].binary);                      // a Windows CLAP is a single file
    }
}

void test_no_reply_yet() {
    const fs::path root = temp_dir("noreply");
    write(root / "proj" / "build" / "CMakeCache.txt", "CMAKE_HOME_DIRECTORY:INTERNAL=" + jp(root / "proj") + "\n");
    const auto dirs = find_build_dirs(root / "proj");
    CHECK(dirs.size() == 1);
    CHECK(reply_index(dirs.at(0).build).empty());
    CHECK(write_query(dirs.at(0).build));
    CHECK(!write_query(dirs.at(0).build));   // already there
    std::string err;
    CHECK(read_artifacts(dirs.at(0).build, &err).empty());
    CHECK(!err.empty());
}

void test_other_projects_build_ignored() {
    const fs::path root = temp_dir("other");
    write(root / "proj" / "CMakeLists.txt", "");
    write(root / "proj" / "vendor" / "build" / "CMakeCache.txt", "CMAKE_HOME_DIRECTORY:INTERNAL=/somewhere/else\n");
    CHECK(find_build_dirs(root / "proj").empty());
}

void test_module_info_json5() {
    const fs::path root = temp_dir("moduleinfo");
    const fs::path b = root / "X.vst3";
    write(b / "Contents" / "Resources" / "moduleinfo.json", R"({
  "Name": "X, the plugin",
  "Version": "1.2.3",
  "Factory Info": { "Vendor": "Night Songs", "Flags": { "Unicode": true, }, },
  "Classes": [
    { "CID": "AAAA", "Category": "Component Controller Class", },
    { "CID": "ABCDEF019182FAEB4A75636544656D30", "Category": "Audio Module Class", "Sub Categories": [ "Fx", ], },
  ],
})");
    const auto m = read_module_info(b);
    CHECK(m.has_value());
    if (m) {
        CHECK(m->name == "X, the plugin");   // a comma inside a string is kept
        CHECK(m->vendor == "Night Songs");
        CHECK(m->audio_class_id == "ABCDEF019182FAEB4A75636544656D30");
    }
}

void test_plugin_of_target() {
    CHECK(plugin_of_target("Synth_VST3") == "Synth");
    CHECK(plugin_of_target("Synth_Standalone") == "Synth");
    CHECK(plugin_of_target("Synth") == "Synth");
    CHECK(plugin_of_target("_VST3") == "_VST3");
}

void test_build_watch() {
    using namespace std::chrono_literals;
    using E = BuildWatch::Event;
    BuildWatch w(500ms);
    const auto t0 = BuildWatch::Clock::now();
    Snapshot built{true, 100, 1000, 3};
    w.baseline(built);
    CHECK(w.step(built, t0) == E::None);                  // what was there at the start is not news
    CHECK(w.step(built, t0 + 2s) == E::None);

    Snapshot linking{true, 200, 400, 3};
    CHECK(w.step(linking, t0 + 3s) == E::Started);
    Snapshot linked{true, 210, 1200, 3};
    CHECK(w.step(linked, t0 + 3100ms) == E::None);        // still changing
    CHECK(w.step(linked, t0 + 3300ms) == E::None);        // not settled yet
    CHECK(w.step(linked, t0 + 3700ms) == E::Ready);
    CHECK(w.step(linked, t0 + 5s) == E::None);            // reported once

    CHECK(w.step(Snapshot{}, t0 + 6s) == E::Removed);     // a clean build
    CHECK(w.step(Snapshot{}, t0 + 7s) == E::None);
    CHECK(w.step(linked, t0 + 8s) == E::Started);
    CHECK(w.step(linked, t0 + 9s) == E::Ready);           // the same build back counts as a build
}

void test_snapshot_sees_changes() {
    const fs::path root = temp_dir("snap");
    const fs::path b = root / "P.vst3";
    CHECK(!snapshot(b).exists);
    write(b / "Contents" / "MacOS" / "P", "abc");
    const auto s1 = snapshot(b);
    CHECK(s1.exists && s1.files == 1 && s1.bytes == 3);
    write(b / "Contents" / "Resources" / "moduleinfo.json", "{}");
    CHECK(!(snapshot(b) == s1));
    // A single-file plugin (a CLAP on Linux, or Windows) rebuilt with the same size: only its time changes. Linux's
    // file clock counts from 2174, so the time is below zero there.
    const fs::path one = root / "P.clap";
    write(one, "same");
    const auto o1 = snapshot(one);
    fs::last_write_time(one, fs::last_write_time(one) + std::chrono::seconds(5));
    const auto o2 = snapshot(one);
    CHECK(o1.exists && o2.exists && o1.bytes == o2.bytes && o2.newest > o1.newest);
}

void test_build_copies() {
    const fs::path root = temp_dir("copies");
    const fs::path bundle = root / "build" / "My Plugin.vst3";
    write(bundle / "Contents" / "MacOS" / "My Plugin", "v1");
    fs::path c1, c2;
    {
        BuildCopies copies(root / "copies");
        std::string err;
        c1 = copies.copy(bundle, &err);
        CHECK(err.empty());
        CHECK(c1.filename() == "My Plugin.vst3");
        CHECK(fs::exists(c1 / "Contents" / "MacOS" / "My Plugin"));
        write(bundle / "Contents" / "MacOS" / "My Plugin", "v2");   // the next build
        c2 = copies.copy(bundle, &err);
        CHECK(c2 != c1 && fs::exists(c2));
        std::ifstream in(c2 / "Contents" / "MacOS" / "My Plugin");
        std::string text;
        in >> text;
        CHECK(text == "v2");
        copies.prune({c2});
        CHECK(!fs::exists(c1));
        CHECK(fs::exists(c2));
        CHECK(copies.copy(root / "missing.vst3", &err).empty() && !err.empty());
    }
    CHECK(!fs::exists(c2));   // the run's copies go when it ends
    CHECK(fs::exists(bundle)); // and the build itself is never touched
}

}   // namespace

// The pattern scheduler: every note-on and note-off once per loop, in frame order, across block boundaries.
void test_pattern_schedule() {
    Pattern p;
    CHECK(make_pattern("arp", &p));
    CHECK(!make_pattern("nonsense", &p));
    CHECK(make_pattern("chord", &p));
    const double sr = 48000, tempo = 120;   // 24000 frames per beat
    ScheduledEvent ev[kMaxEvents];
    int ons = 0, offs = 0;
    std::int64_t pos = 0;
    const int block = 333;   // not a divisor of anything, to cross boundaries everywhere
    const double loop_frames = p.loop_beats * 24000;
    bool ordered = true, first_at_zero = false;
    for (double done = 0; done < loop_frames; done += block) {
        const int frames = static_cast<int>(std::min<double>(block, loop_frames - done));   // stop at the loop's end
        const int n = schedule(p, pos, frames, sr, tempo, ev, kMaxEvents);
        for (int i = 0; i < n; ++i) {
            if (ev[i].on) ++ons; else ++offs;
            if (i > 0 && ev[i].frame < ev[i - 1].frame) ordered = false;
            if (done == 0 && ev[i].on && ev[i].frame == 0) first_at_zero = true;
            CHECK(ev[i].frame >= 0 && ev[i].frame < frames);
        }
        pos += frames;
    }
    CHECK(ons == 12);    // four chords of three notes
    CHECK(offs == 12);
    CHECK(ordered);
    CHECK(first_at_zero);

    // A loop played over and over in odd-sized blocks at an awkward tempo: one note-on per note per loop.
    {
        Pattern arp;
        CHECK(make_pattern("arp", &arp));
        const double tempo2 = 97.3;   // not a whole number of frames per beat
        const auto total = static_cast<std::int64_t>(std::llround(50 * arp.loop_beats * sr * 60 / tempo2));
        int count = 0;
        for (std::int64_t at = 0; at < total;) {
            const int n = static_cast<int>(std::min<std::int64_t>(257, total - at));
            const int m = schedule(arp, at, n, sr, tempo2, ev, kMaxEvents);
            for (int i = 0; i < m; ++i) count += ev[i].on ? 1 : 0;
            at += n;
        }
        CHECK(count == 16 * 50);
    }

    Pattern none;
    CHECK(make_pattern("none", &none));

    // Drums: a two-bar groove on General MIDI notes, the kick on the downbeat; "kit" walks every GM drum note.
    Pattern drums, kit;
    CHECK(make_pattern("drums", &drums));
    CHECK(drums.loop_beats == 8);
    bool kick_on_one = false, all_gm = true;
    for (const auto& n : drums.notes) {
        kick_on_one = kick_on_one || (n.key == 36 && n.beat == 0.0);
        all_gm = all_gm && n.key >= 35 && n.key <= 59;
    }
    CHECK(kick_on_one);
    CHECK(all_gm);
    CHECK(make_pattern("kit", &kit));
    CHECK(kit.notes.size() == 25 && kit.loop_beats == 25);
    CHECK(schedule(none, 0, 512, sr, tempo, ev, kMaxEvents) == 0);
}

// Shared memory between two mappings of the same name, and the doorbell's deadline.
void test_shared_audio() {
    SharedAudio app, helper;
    std::string err;
    CHECK(app.create(&err));
    CHECK(helper.open(app.name(), &err));
    app.block()->in[1][7] = 0.5f;
    CHECK(helper.block()->in[1][7] == 0.5f);
    // Nobody answers: the wait gives up close to its deadline.
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(!app.wait_app_side(0, 5'000'000));
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ms >= 4 && ms < 200);
    // An answer from the other side ends the wait.
    helper.block()->done.store(1);
    helper.ring_app();
    CHECK(app.wait_app_side(0, 1'000'000'000));
    app.forget_name();
#ifndef _WIN32
    SharedAudio late;
    CHECK(!late.open(app.name(), &err));   // the name is gone; the mappings stay
#endif
    CHECK(helper.block()->in[1][7] == 0.5f);
}

// Every groove is well formed, plays only the eight core drum notes, and varies without doubling a hit.
void test_plugin_category() {
    CHECK(plugin_category("Fx|Reverb", "Room", false) == "Reverb");
    CHECK(plugin_category("Fx|Spatial", "kHs Reverb", false) == "Reverb");          // the name, over a vague tag
    CHECK(plugin_category("Fx|Spatial", "kHs Stereo", false) == "Stereo & utility");
    CHECK(plugin_category("Fx", "kHs Trance Gate", false) == "Modulation");        // not dynamics
    CHECK(plugin_category("Fx", "kHs Gate", false) == "Dynamics");
    CHECK(plugin_category("Fx", "kHs Phase Distortion", false) == "Distortion");   // not modulation
    CHECK(plugin_category("Fx", "TDR Nova", false) == "EQ & filter");
    CHECK(plugin_category("Fx", "ValhallaSupermassive", false) == "Other");
    CHECK(plugin_category("audio-effect|filter|delay|reverb|multi-effects", "Surge XT Effects", false) == "Multi-effect");
    CHECK(plugin_category("audio-effect|delay|stereo", "Echoes", false) == "Delay");
    CHECK(plugin_category("Fx|Dynamics", "Squash", false) == "Dynamics");
    CHECK(plugin_category("Instrument|Synth", "Serum 2", true) == "Synth");
    CHECK(plugin_category("Instrument|Drum", "Kit", true) == "Drums");
    CHECK(plugin_category("instrument|sampler", "Thing", true) == "Sampler");
    CHECK(plugin_category("Instrument", "EZkeys 2", true) == "Keys");
    CHECK(plugin_category("Instrument", "Chord Tool", true) == "Other");
}

void test_grooves() {
    CHECK(check_grooves().empty());
    if (!check_grooves().empty()) std::cerr << check_grooves() << "\n";
    CHECK(grooves().size() >= 20);
    const std::set<int> core = {36, 38, 39, 42, 45, 46, 49, 51};
    for (const auto& g : grooves())
        for (const bool vary : {false, true}) {
            Pattern p, again;
            CHECK(make_groove(g.name, vary, &p));
            CHECK(make_groove(g.name, vary, &again));
            CHECK(p.notes.size() == again.notes.size() && p.notes.size() > 4);
            std::set<std::pair<int, long long>> seen;
            for (const auto& n : p.notes) {
                CHECK(core.count(n.key) == 1);
                CHECK(n.beat >= 0 && n.beat < p.loop_beats);
                CHECK(n.velocity > 0 && n.velocity <= 1);
                if (!seen.insert({n.key, std::llround(n.beat * 1e6)}).second) {
                    std::cerr << g.name << (vary ? " varied" : "") << ": key " << n.key << " twice at " << n.beat << "\n";
                    CHECK(false);
                }
            }
        }
    CHECK(find_groove("WALTZ") >= 0);
    CHECK(find_groove("walt") == find_groove("waltz"));
    CHECK(find_groove("s") == -1);   // more than one
    CHECK(find_groove("nothing") == -1);
}

// A change of groove lands on the bar line to the sample, ends held notes, and a change of tempo neither doubles nor
// drops the beat it lands on.
void test_change_at_bar() {
    const double sr = 48000;
    Sequencer s;
    s.tempo = 97.3;
    s.pattern.notes = {{0, 8, 60, 1.0f}, {0, 0.1, 36, 1.0f}, {1, 0.1, 36, 1.0f}, {2, 0.1, 36, 1.0f}, {3, 0.1, 36, 1.0f}};
    s.pattern.loop_beats = 4;
    s.pattern.notes[0].length = 3.9;
    Pattern next;
    next.beats_per_bar = 3;
    next.loop_beats = 3;
    next.notes = {{0, 0.1, 38, 1.0f}, {1, 0.1, 38, 1.0f}, {2, 0.1, 38, 1.0f}};
    const std::int64_t bar = std::llround(4 * sr * 60 / 97.3);
    std::vector<std::int64_t> kicks, snares;
    std::int64_t pos = 0, changed = -1, tempo_at = -1;
    bool asked = false, tempo_asked = false, sixty_on = false;
    ScheduledEvent ev[kMaxEvents];
    while (pos < 20 * 48000) {
        if (pos > 48000 && changed < 0) asked = true;                       // in the middle of the first bar
        if (changed >= 0 && pos > changed + 200000 && tempo_at < 0) tempo_asked = true;
        const int n = 251;
        int at = -1, m = 0;
        if (asked && (at = s.next_bar(n, sr)) >= 0) {
            m = s.advance(n, sr, ev, kMaxEvents, at, &next, 120);
            changed = pos + at;
            asked = false;
        } else if (tempo_asked && (at = s.next_bar(n, sr)) >= 0) {
            m = s.advance(n, sr, ev, kMaxEvents, at, nullptr, 60);
            tempo_at = pos + at;
            tempo_asked = false;
        } else {
            m = s.advance(n, sr, ev, kMaxEvents);
        }
        int last = 0;
        for (int i = 0; i < m; ++i) {
            CHECK(ev[i].frame >= last && ev[i].frame < n);
            last = ev[i].frame;
            if (ev[i].key == 60) sixty_on = ev[i].on;
            if (ev[i].on && ev[i].key == 36) kicks.push_back(pos + ev[i].frame);
            if (ev[i].on && ev[i].key == 38) snares.push_back(pos + ev[i].frame);
        }
        pos += n;
    }
    CHECK(changed == bar);
    CHECK(kicks.size() == 4 && kicks.back() < bar);
    CHECK(!sixty_on);
    CHECK(!snares.empty() && snares[0] == changed);
    CHECK(tempo_at > changed && (tempo_at - changed) % 72000 == 0);   // three beats at 120
    for (size_t i = 1; i < snares.size(); ++i)
        CHECK(snares[i] - snares[i - 1] == (snares[i - 1] >= tempo_at ? 48000 : 24000));

    // A held note ends at the change, not later.
    Sequencer h;
    h.pattern.loop_beats = 8;
    h.pattern.notes = {{0, 7, 60, 1.0f}};
    h.tempo = 120;
    (void)h.advance(90000, sr, ev, kMaxEvents);
    CHECK(h.held[60] > 0);
    Pattern silent;
    const int at = h.next_bar(12000, sr);
    CHECK(at == 6000);
    const int m = h.advance(12000, sr, ev, kMaxEvents, at, &silent, 0);
    CHECK(m == 1 && !ev[0].on && ev[0].key == 60 && ev[0].frame == 6000 && h.held[60] == 0);
    CHECK(h.next_bar(64, sr) == 0);   // nothing playing: a change happens at once
}

void test_groove_commands() {
    GrooveControl c("waltz", 0, false);
    const int waltz = find_groove("waltz");
    const auto& g = grooves();
    auto next = c.handle("]\r");
    CHECK(next.has_pattern && next.pattern.name == g[size_t(waltz) + 1].name && next.tempo == g[size_t(waltz) + 1].tempo);
    CHECK(c.handle("[").pattern.name == "waltz");
    CHECK(c.handle("tempo 133").tempo == 133);
    CHECK(c.handle("groove broken").tempo == 133);
    CHECK(c.handle("tempo auto").tempo == g[size_t(find_groove("broken"))].tempo);
    CHECK(c.handle("vary").pattern.loop_beats == 64);
    CHECK(c.handle("groove 1").pattern.name == g[0].name);
    CHECK(c.handle("[").pattern.name == g.back().name);
    CHECK(c.handle("]").pattern.name == g[0].name);
    CHECK(c.handle("groove chord").pattern.name == "chord");
    CHECK(!c.handle("groove nope").has_pattern);
    CHECK(c.handle("tempo fast").tempo == 0);
    CHECK(!c.handle("chain").handled);
    CHECK(!c.handle("").handled);
}

void number(std::string* s, std::uint32_t v, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) *s += static_cast<char>(v >> (8 * i) & 255);
}
std::string midi_bytes(const std::string& track, int division = 96) {
    std::string s = "MThd";
    number(&s, 6, 4), number(&s, 1, 2), number(&s, 1, 2), number(&s, std::uint32_t(division), 2);
    s += "MTrk";
    number(&s, std::uint32_t(track.size()), 4);
    return s + track;
}

void test_midi_file() {
    using B = std::string;
    // 3/4 at 150 BPM; an empty bar; a note on channel 1, one on 10 by running status with velocity 0 as its end.
    const B track = B("\0\xFF\x58\x04\x03\x02\x18\x08", 8) + B("\0\xFF\x51\x03\x06\x1A\x80", 7) +
                    B("\x82\x20\x90\x3C\x64", 5) + B("\x60\x80\x3C\0", 4) + B("\0\x99\x24\x7F", 4) +
                    B("\x30\x24\0", 3) + B("\0\xFF\x2F\0", 4);
    MidiSong song;
    std::string error;
    CHECK(parse_midi(midi_bytes(track), &song, &error));
    CHECK(song.notes.size() == 2 && std::fabs(song.tempo - 150) < 0.01 && song.beats_per_bar == 3);
    CHECK((song.channels == std::vector<int>{1, 10}));
    const Pattern all = song.pattern(), drums = song.pattern(10);
    CHECK(all.loop_beats == 3 && all.notes.size() == 2 && all.notes[0].beat == 0 && all.notes[0].length == 1);
    CHECK(drums.notes.size() == 1 && drums.notes[0].beat == 1 && drums.notes[0].length == 0.5 && drums.notes[0].key == 36);
    CHECK(!parse_midi("RIFF and something else", &song, &error) && !error.empty());
    CHECK(!parse_midi(midi_bytes(B("\0\xFF\x2F\0", 4)), &song, &error));
    CHECK(!parse_midi(midi_bytes(track, 0), &song, &error));
    // Damaged files end in an error or in notes, never anything worse.
    const B good = midi_bytes(track);
    std::uint32_t seed = 1;
    for (int i = 0; i < 20000; ++i) {
        B bad = good.substr(0, 14 + (seed >> 8) % (good.size() - 13));
        for (int k = 0; k < 4; ++k) {
            seed = seed * 1664525u + 1013904223u;
            bad[(seed >> 8) % bad.size()] = static_cast<char>(seed >> 24);
        }
        MidiSong s;
        if (parse_midi(bad, &s, &error)) (void)s.pattern();
    }
    // Indexed or not, a pattern plays the same events.
    for (const char* name : {"chord", "drums", "shuffle", "bonkers"}) {
        Pattern a;
        CHECK(make_pattern(name, &a));
        Pattern b = a;
        index_pattern(&b);
        ScheduledEvent x[kMaxEvents], y[kMaxEvents];
        bool same = true;
        const auto less = [](const ScheduledEvent& p, const ScheduledEvent& q) {
            return std::tie(p.frame, p.on, p.key, p.velocity) < std::tie(q.frame, q.on, q.key, q.velocity);
        };
        for (std::int64_t at = 0; at < 48000 * 60; at += 256) {
            const int n = schedule(a, at, 256, 48000, 133, x, kMaxEvents), m = schedule(b, at, 256, 48000, 133, y, kMaxEvents);
            std::sort(x, x + n, less), std::sort(y, y + m, less);
            same = same && n == m;
            for (int i = 0; i < n && same; ++i) same = !less(x[i], y[i]) && !less(y[i], x[i]);
        }
        CHECK(same);
    }
}

// A new user's library: the starters, and the patterns that come with juce-hotload copied in beside them.
void test_bundled_library() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("jhl-bundled-" + std::to_string(std::random_device{}()));
    const fs::path from = dir / "bundled";
    fs::create_directories(from / "Bass" / "Jazz");
    {
        std::ofstream f(from / "Bass" / "Jazz" / "Walk.mid", std::ios::binary);
        f << "MThd";
    }
#ifdef _WIN32
    _putenv_s("JUCE_HOTLOAD_STATE_DIR", (dir / "state").string().c_str());
    _putenv_s("JUCE_HOTLOAD_BUNDLED_MIDI", from.string().c_str());
#else
    setenv("JUCE_HOTLOAD_STATE_DIR", (dir / "state").string().c_str(), 1);
    setenv("JUCE_HOTLOAD_BUNDLED_MIDI", from.string().c_str(), 1);
#endif
    CHECK(bundled_library() == from);
    seed_library();
    CHECK(fs::exists(library_folder() / "Bass" / "Jazz" / "Walk.mid"));   // the bundled one
    CHECK(!library_file("Bass/Walking").empty());                          // and the starter beside it
#ifdef _WIN32
    _putenv_s("JUCE_HOTLOAD_BUNDLED_MIDI", "");
#else
    unsetenv("JUCE_HOTLOAD_BUNDLED_MIDI");
#endif
    CHECK(bundled_library().empty());   // with JUCE_HOTLOAD_STATE_DIR set: none unless named
    std::error_code ec;
    fs::remove_all(dir, ec);
}

void test_library() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("jhl-library-" + std::to_string(std::random_device{}()));
#ifdef _WIN32
    _putenv_s("JUCE_HOTLOAD_STATE_DIR", dir.string().c_str());
#else
    setenv("JUCE_HOTLOAD_STATE_DIR", dir.string().c_str(), 1);
#endif
    seed_library();
    std::vector<std::string> names;
    int files = 0;
    for (const auto& g : library()) {
        names.push_back(g.name);
        for (const auto& i : g.items) {
            if (i.builtin) continue;
            ++files;
            MidiSong song;
            std::string error;
            // Every starter file reads back, with its tempo and notes that fit a loop.
            CHECK(read_midi(library_file(i.id), &song, &error) && song.tempo > 0 && !song.notes.empty());
            CHECK(song.pattern().loop_beats >= 4 && library_group(i.id) == g.name);
        }
    }
    CHECK((names == std::vector<std::string>{"Drums", "Bass", "Chords", "Arps", "Leads", "Pads", "Checks"}));
    CHECK(files >= 12 && library()[0].items.size() > grooves().size());
    // What you delete stays deleted.
    fs::remove(library_file("Bass/Acid"));
    seed_library();
    CHECK(library_file("Bass/Acid").empty() && !library_file("Walking").empty());
    // Drums are not transposed; the rest is, and nothing falls off the keyboard.
    CHECK(!library_pitched("backbeat") && !library_pitched("Drums/Motorik") && !library_pitched("kit"));
    CHECK(library_pitched("chord") && library_pitched("Bass/Walking") && library_pitched("Mine/x"));
    Pattern climb;
    CHECK(make_pattern("climb", &climb));
    const Pattern up = transposed(climb, 40);
    CHECK(up.notes.size() < climb.notes.size() && up.notes.front().key == climb.notes.front().key + 40);
    CHECK(library_drop_folder("Bass") == library_folder() / "Bass" && library_drop_folder("../x") == library_folder());
    // A group's subfolders are its genres: a file there is in the group, with the genre.
    fs::create_directories(library_folder() / "Bass" / "Jazz" / "Deeper");
    fs::copy_file(library_file("Bass/Walking"), library_folder() / "Bass" / "Jazz" / "Walk.mid");
    fs::copy_file(library_file("Bass/Walking"), library_folder() / "Bass" / "Jazz" / "Deeper" / "Walk2.mid");
    std::string jazz, deeper, plain = "?";
    for (const auto& g : library())
        for (const auto& i : g.items) {
            if (i.id == "Bass/Jazz/Walk") jazz = g.name + ":" + i.genre;
            if (i.id == "Bass/Jazz/Deeper/Walk2") deeper = g.name + ":" + i.genre;
            if (i.id == "Bass/Walking") plain = i.genre;
        }
    CHECK(jazz == "Bass:Jazz" && deeper == "Bass:Jazz" && plain.empty());
    CHECK(library_group("Bass/Jazz/Walk") == "Bass" && library_pitched("Bass/Jazz/Walk") && !library_file("Walk").empty());
    CHECK(library_drop_folder("Bass/Jazz") == library_folder() / "Bass" / "Jazz");
    CHECK(library_drop_folder("Bass/../Bass") == library_folder() && library_drop_folder("Bass/Jazz/Deeper") == library_folder());
    CHECK(library_drop_folder("Bass/Rock") == library_folder() && library_drop_folder("Bass/") == library_folder());
    fs::remove_all(dir);
#ifdef _WIN32
    _putenv_s("JUCE_HOTLOAD_STATE_DIR", "");
#else
    unsetenv("JUCE_HOTLOAD_STATE_DIR");
#endif
}

// A Projucer project: where Xcode and Visual Studio put each configuration's plugin, by the Projucer's own rules.
void test_jucer() {
    const fs::path file = fs::path("proj") / "My Synth.jucer";
    const std::string xml = R"(<?xml version="1.0" encoding="UTF-8"?>
<!-- written by hand, as the Projucer would -->
<JUCERPROJECT name="My Synth" projectType="audioplug" pluginFormats="buildVST3,buildAU">
  <MAINGROUP id="a" name="My Synth"><GROUP id="b" name="Source"/></MAINGROUP>
  <EXPORTFORMATS>
    <XCODE_MAC targetFolder="Builds/MacOSX">
      <CONFIGURATIONS>
        <CONFIGURATION name="Debug" isDebug="1"/>
        <CONFIGURATION name="Release" isDebug="0" targetName="Synth &amp; Co" binaryPath="out/mac"/>
      </CONFIGURATIONS>
    </XCODE_MAC>
    <VS2022>
      <CONFIGURATIONS>
        <CONFIGURATION name="Debug" winArchitecture="ARM64"/>
        <CONFIGURATION name="Release" binaryPath="..\shared\bin"/>
      </CONFIGURATIONS>
    </VS2022>
  </EXPORTFORMATS>
</JUCERPROJECT>
)";
    std::string err;
    auto p = parse_jucer(xml, file, &err);
    CHECK(p.has_value());
    if (!p) return;
    CHECK(p->name == "My Synth" && p->type == "audioplug");
    CHECK(p->formats.size() == 2);
    CHECK(p->exporters.size() == 2);
    if (p->exporters.size() != 2) return;
    const auto& mac = p->exporters[0];
    const auto& vs = p->exporters[1];
    CHECK(mac.kind == "XCODE_MAC" && vs.kind == "VS2022");
    CHECK(vs.folder == (fs::path("proj") / "Builds" / "VisualStudio2022").lexically_normal());   // the default
    CHECK(mac.configs.size() == 2 && mac.configs[0].target_name == "My Synth");   // defaults to the name
    CHECK(mac.configs.size() == 2 && mac.configs[1].target_name == "Synth & Co"); // entities decoded

    const auto m = jucer_artifacts(*p, mac);
    CHECK(m.size() == 4);   // VST3 and AU, Debug and Release
    if (m.size() == 4) {
        CHECK(m[0].format == Format::VST3 && m[0].config == "Debug");
        CHECK(m[0].bundle == (fs::path("proj") / "Builds" / "MacOSX" / "build" / "Debug" / "My Synth.vst3").lexically_normal());
        CHECK(m[1].bundle == (fs::path("proj") / "out" / "mac" / "Synth & Co.vst3").lexically_normal());
        CHECK(m[2].format == Format::AU && m[2].bundle.filename() == "My Synth.component");
    }
    const auto w = jucer_artifacts(*p, vs);
    CHECK(w.size() == 2);   // no AU on Windows
    if (w.size() == 2) {
        CHECK(w[0].bundle == (fs::path("proj") / "Builds" / "VisualStudio2022" / "ARM64" / "Debug" / "VST3" / "My Synth.vst3").lexically_normal());
        CHECK(w[1].bundle == (fs::path("proj") / ".." / "shared" / "bin" / "VST3" / "My Synth.vst3").lexically_normal());
    }

    // Not a plugin: no builds. Not a Projucer project, or broken XML: refused, with a reason.
    auto app = parse_jucer(R"(<JUCERPROJECT name="App" projectType="guiapp"><EXPORTFORMATS><XCODE_MAC/></EXPORTFORMATS></JUCERPROJECT>)", file, &err);
    CHECK(app && app->exporters.size() == 1 && jucer_artifacts(*app, app->exporters[0]).empty());
    err.clear();
    CHECK(!parse_jucer("<project name=\"x\"/>", file, &err) && !err.empty());
    for (const char* bad : { "", "<JUCERPROJECT", "<JUCERPROJECT name=\"x></JUCERPROJECT>", "<JUCERPROJECT></OTHER>",
                             "<JUCERPROJECT/><JUCERPROJECT/>", "<!-- never closed", "<JUCERPROJECT a=b/>", "<a&#99999999;>" }) {
        err.clear();
        CHECK(!parse_jucer(bad, file, &err) && !err.empty());
    }
    std::string deep;
    for (int i = 0; i < 100000; ++i) deep += "<a>";
    CHECK(!parse_jucer(deep, file, &err));   // refused, without running out of stack
    CHECK(legal_file_name("A/B: \"C\"?") == "AB C");

    // Finding the file: the folder's own .jucer, not macOS's "._" metadata beside it.
    const fs::path dir = temp_dir("jucer");
    for (const char* name : { "Synth.jucer", "._Synth.jucer", "notes.txt" }) std::ofstream(dir / name) << "x";
    const auto found = find_jucer_files(dir);
    CHECK(found.size() == 1 && found[0].filename() == "Synth.jucer");
    CHECK(find_jucer_files(dir / "Synth.jucer").size() == 1);
}

int main() {
    test_midi_file();
    test_library();
    test_grooves();
    test_change_at_bar();
    test_groove_commands();
    test_pattern_schedule();
    test_shared_audio();
    test_build_copies();
    test_plugin_category();
    test_bundled_library();
    test_jucer();
    test_mac_ninja();
    test_windows_visual_studio();
    test_no_reply_yet();
    test_other_projects_build_ignored();
    test_module_info_json5();
    test_plugin_of_target();
    test_build_watch();
    test_snapshot_sees_changes();
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "all tests passed\n";
    return 0;
}
