#include "library.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "discovery.h"
#include "grooves.h"
#include "helper_process.h"
#include "memory.h"

namespace hotload {
namespace {

// The starter subfolders, in the order they are shown; the folders you add come after them.
const char* const kStarters[] = {"Drums", "Bass", "Chords", "Arps", "Leads", "Pads"};

struct Builtin {
    const char* group;
    const char* name;
    const char* about;
};
const Builtin kBuiltins[] = {
    {"Chords", "chord", "C, A minor, F, G: a held chord a bar"},
    {"Arps", "arp", "sixteenths up and down a C major seventh"},
    {"Bass", "bass", "eighths, root and octave, C to F"},
    {"Checks", "climb", "a note a beat from C1 to C7: where in the range something misbehaves"},
    {"Checks", "hit", "a short, loud note on every beat: transients and envelopes"},
    {"Checks", "kit", "every General MIDI drum note, one a beat: which pads are mapped"},
    {"Checks", "drums", "a General MIDI groove with an open hat choked and a tom fill"},
};

bool is_midi(const fs::path& p) {
    std::string ext = utf8(p.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext == ".mid" || ext == ".midi";
}

// A note in a starter file: beat, length (in quarter notes), key, velocity from 1 to 127.
struct N {
    double beat, length;
    int key, velocity;
};

void put_variable(std::string* out, std::uint32_t v) {
    char bytes[5];
    int n = 0;
    bytes[n++] = char(v & 0x7F);
    while (v >>= 7) bytes[n++] = char((v & 0x7F) | 0x80);
    while (n) out->push_back(bytes[--n]);
}

// A standard MIDI file (format 0, 480 ticks a quarter note) of `notes` on `channel` (1 to 16).
std::string midi_bytes(double tempo, int beats_per_bar, int channel, std::vector<N> notes) {
    struct E {
        std::uint32_t tick;
        bool on;
        int key, velocity;
    };
    std::vector<E> events;
    for (const N& n : notes) {
        events.push_back({std::uint32_t(std::lround(n.beat * 480)), true, n.key, n.velocity});
        events.push_back({std::uint32_t(std::lround((n.beat + n.length) * 480)), false, n.key, 0});
    }
    std::stable_sort(events.begin(), events.end(),
                     [](const E& a, const E& b) { return a.tick < b.tick || (a.tick == b.tick && !a.on && b.on); });
    std::string track;
    const std::uint32_t us = std::uint32_t(std::lround(60e6 / tempo));
    track += std::string("\x00\xFF\x51\x03", 4) + char(us >> 16) + char(us >> 8 & 0xFF) + char(us & 0xFF);
    track += std::string("\x00\xFF\x58\x04", 4) + char(beats_per_bar) + std::string("\x02\x18\x08", 3);
    std::uint32_t at = 0;
    for (const E& e : events) {
        put_variable(&track, e.tick - at);
        at = e.tick;
        track += char((e.on ? 0x90 : 0x80) | ((channel - 1) & 15));
        track += char(e.key & 0x7F);
        track += char(e.on ? std::clamp(e.velocity, 1, 127) : 0);
    }
    track += std::string("\x00\xFF\x2F\x00", 4);
    const auto be32 = [](std::uint32_t v) {
        return std::string{char(v >> 24), char(v >> 16 & 0xFF), char(v >> 8 & 0xFF), char(v & 0xFF)};
    };
    return std::string("MThd\x00\x00\x00\x06\x00\x00\x00\x01\x01\xE0", 14) + "MTrk" + be32(std::uint32_t(track.size())) + track;
}

struct Starter {
    const char* folder;
    const char* name;
    double tempo;
    int channel;
    std::vector<N> notes;
};

// A few short phrases for each starter folder, written for juce-hotload: something to hear an instrument by.
std::vector<Starter> starters() {
    std::vector<Starter> out;
    enum { Kick = 36, Snare = 38, Hat = 42, OpenHat = 46, Ride = 51 };

    {   // Drums
        Starter boom{"Drums", "Boom bap", 90, 10, {}};
        for (double b : {0.0, 1.75, 2.5, 4.0, 5.75, 6.5, 6.75}) boom.notes.push_back({b, 0.1, Kick, b == 0 || b == 4 ? 118 : 96});
        for (double b : {1.0, 3.0, 5.0, 7.0}) boom.notes.push_back({b, 0.1, Snare, 112});
        for (int i = 0; i < 16; ++i) boom.notes.push_back({i * 0.5, 0.1, i == 15 ? OpenHat : Hat, i % 2 ? 58 : 84});
        out.push_back(boom);

        Starter motorik{"Drums", "Motorik", 126, 10, {}};
        for (double b : {0.0, 2.0, 2.5}) motorik.notes.push_back({b, 0.1, Kick, 110});
        for (double b : {1.0, 3.0}) motorik.notes.push_back({b, 0.1, Snare, 104});
        for (int i = 0; i < 8; ++i) motorik.notes.push_back({i * 0.5, 0.1, Ride, i % 2 ? 70 : 92});
        out.push_back(motorik);
    }
    {   // Bass
        Starter octaves{"Bass", "Octaves", 120, 1, {}};
        const int roots[4] = {33, 29, 36, 31};   // A, F, C, G
        for (int bar = 0; bar < 4; ++bar)
            for (int i = 0; i < 8; ++i) octaves.notes.push_back({bar * 4 + i * 0.5, 0.4, roots[bar] + (i % 2 ? 12 : 0), i % 2 ? 84 : 108});
        out.push_back(octaves);

        Starter walking{"Bass", "Walking", 112, 1, {}};
        const int line[16] = {43, 45, 46, 47, 48, 46, 45, 44, 41, 45, 48, 52, 50, 48, 45, 42};   // Gm7, C7, Fmaj7, D7
        for (int i = 0; i < 16; ++i) walking.notes.push_back({double(i), 0.85, line[i], i % 4 ? 88 : 104});
        out.push_back(walking);

        Starter sub{"Bass", "Sub pulse", 84, 1, {{0, 7.8, 38, 100}, {8, 3.8, 34, 96}, {12, 3.8, 36, 96}}};
        out.push_back(sub);

        Starter acid{"Bass", "Acid", 128, 1, {}};
        const int keys[16] = {36, 36, 48, 36, 39, 0, 46, 36, 36, 48, 36, 43, 36, 0, 46, 48};
        for (int i = 0; i < 16; ++i)
            if (keys[i]) acid.notes.push_back({i * 0.25, i % 3 == 2 ? 0.25 : 0.18, keys[i], i % 4 == 2 || i == 15 ? 124 : 84});
        out.push_back(acid);
    }
    {   // Chords
        Starter slow{"Chords", "Slow changes", 76, 1, {}};
        const int chords[4][4] = {{53, 57, 60, 64}, {52, 55, 59, 62}, {50, 53, 57, 60}, {48, 52, 55, 59}};
        for (int bar = 0; bar < 4; ++bar)
            for (int k : chords[bar]) slow.notes.push_back({bar * 4.0, 3.9, k, 80});
        out.push_back(slow);

        Starter stabs{"Chords", "Offbeat stabs", 118, 1, {}};
        const int am7[4] = {57, 60, 64, 67}, dm9[4] = {53, 57, 60, 64};
        for (int bar = 0; bar < 4; ++bar)
            for (double b : {0.5, 1.5, 2.5, 3.5})
                for (int k : bar < 2 ? am7 : dm9) stabs.notes.push_back({bar * 4 + b, 0.2, k, b == 0.5 ? 104 : 88});
        out.push_back(stabs);

        Starter pulse{"Chords", "Pulse", 124, 1, {}};
        const std::vector<int> dmaj[4] = {{62, 66, 69}, {61, 64, 69}, {59, 62, 66}, {59, 62, 67}};   // D, A, Bm, G
        for (int bar = 0; bar < 4; ++bar)
            for (int i = 0; i < 8; ++i)
                for (int k : dmaj[bar]) pulse.notes.push_back({bar * 4 + i * 0.5, 0.4, k, i % 2 ? 72 : 96});
        out.push_back(pulse);
    }
    {   // Arps
        Starter updown{"Arps", "Up and down", 120, 1, {}};
        const int am[8] = {57, 60, 64, 69, 72, 69, 64, 60}, f[8] = {53, 57, 60, 65, 69, 65, 60, 57};
        for (int i = 0; i < 32; ++i) updown.notes.push_back({i * 0.25, 0.2, i < 16 ? am[i % 8] : f[i % 8], i % 4 ? 76 : 100});
        out.push_back(updown);

        Starter thirds{"Arps", "Broken thirds", 110, 1, {}};
        const int up[16] = {60, 64, 62, 65, 64, 67, 65, 69, 67, 71, 69, 72, 71, 74, 72, 76};
        for (int i = 0; i < 32; ++i) thirds.notes.push_back({i * 0.25, 0.2, i < 16 ? up[i] : up[31 - i], i % 4 ? 74 : 98});
        out.push_back(thirds);

        Starter triplets{"Arps", "Triplets", 96, 1, {}};
        const int em[6] = {52, 55, 59, 64, 59, 55}, c[6] = {48, 52, 55, 60, 55, 52};
        for (int i = 0; i < 24; ++i) triplets.notes.push_back({i / 3.0, 0.3, i < 12 ? em[i % 6] : c[i % 6], i % 3 ? 74 : 98});
        out.push_back(triplets);
    }
    {   // Leads
        Starter call{"Leads", "Call and answer", 100, 1,
                     {{0, 0.5, 62, 96}, {0.5, 0.5, 65, 88}, {1, 1, 67, 96}, {2, 1.5, 69, 104},
                      {8, 0.5, 72, 100}, {8.5, 0.5, 69, 88}, {9, 0.5, 67, 88}, {9.5, 0.5, 65, 84}, {10, 1, 64, 92}, {11, 4.5, 62, 96}}};
        out.push_back(call);

        Starter tones{"Leads", "Long tones", 70, 1, {{0, 3.5, 69, 92}, {4, 1.5, 67, 84}, {5.5, 2.4, 65, 88}, {8, 3.5, 64, 92}, {12, 3.8, 62, 96}}};
        out.push_back(tones);

        Starter run{"Leads", "Pentatonic run", 132, 1, {}};
        const int pent[16] = {57, 60, 62, 64, 67, 69, 72, 74, 76, 79, 81, 84, 81, 79, 76, 74};
        for (int i = 0; i < 16; ++i) run.notes.push_back({i * 0.25, 0.22, pent[i], i % 4 ? 80 : 104});
        run.notes.push_back({4, 1.5, 72, 100});
        run.notes.push_back({5.5, 0.5, 69, 88});
        run.notes.push_back({6, 1.9, 67, 92});
        out.push_back(run);
    }
    {   // Pads
        Starter two{"Pads", "Two chords", 72, 1, {}};
        for (int k : {50, 57, 60, 64, 65}) two.notes.push_back({0, 7.8, k, 72});   // Dm9
        for (int k : {46, 53, 57, 62}) two.notes.push_back({8, 7.8, k, 72});       // B-flat major seventh
        out.push_back(two);

        Starter drone{"Pads", "Drone and motion", 66,
                      1, {{0, 15.8, 50, 76}, {0, 15.8, 65, 64}, {0, 7.8, 57, 70}, {8, 3.8, 58, 70}, {12, 3.8, 55, 70}}};
        out.push_back(drone);
    }
    return out;
}

// Sorts groups: the starters in their order, then the rest by name, then Unsorted, then Checks.
int rank(const std::string& g) {
    for (int i = 0; i < int(std::size(kStarters)); ++i)
        if (g == kStarters[i]) return i;
    if (g == "Unsorted") return 1000;
    if (g == "Checks") return 1001;
    return 100;
}

// The .mid files anywhere in the library, by path; `folders` gets the names of its top folders.
std::vector<fs::path> library_files(std::vector<std::string>* folders = nullptr) {
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(library_folder(), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code e;
        if (folders && it.depth() == 0 && it->is_directory(e)) folders->push_back(utf8(it->path().filename()));
        if (it->is_regular_file(e) && is_midi(it->path())) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    return files;
}

}   // namespace

fs::path library_folder() {
    if (const char* d = std::getenv("JUCE_HOTLOAD_STATE_DIR"); d && *d) return memory_dir() / "MIDI";
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    return (home && *home ? from_utf8(home) : fs::temp_directory_path()) / "Music" / "juce-hotload" / "MIDI";
}

fs::path bundled_library() {
    std::error_code ec;
    if (const char* d = std::getenv("JUCE_HOTLOAD_BUNDLED_MIDI")) return *d && fs::is_directory(from_utf8(d), ec) ? from_utf8(d) : fs::path();
    if (const char* d = std::getenv("JUCE_HOTLOAD_STATE_DIR"); d && *d) return {};
    const fs::path here = program_folder();
    for (const fs::path& p : {here / ".." / "Resources" / "MIDI", here / "MIDI", here / ".." / "MIDI"})
        if (fs::is_directory(p, ec)) return fs::weakly_canonical(p, ec);
    return {};
}

void seed_library() {
    std::error_code ec;
    const fs::path root = library_folder();
    if (fs::exists(root, ec)) return;
    for (const char* s : kStarters) fs::create_directories(root / s, ec);
    for (const Starter& s : starters()) {
        std::ofstream f(root / s.folder / from_utf8(std::string(s.name) + ".mid"), std::ios::binary);
        const std::string bytes = midi_bytes(s.tempo, 4, s.channel, s.notes);
        f.write(bytes.data(), std::streamsize(bytes.size()));
    }
    if (const fs::path from = bundled_library(); !from.empty())
        fs::copy(from, root, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
}

std::string library_id(const fs::path& file) {
    std::error_code ec;
    const fs::path rel = fs::relative(file, library_folder(), ec);
    if (ec || rel.empty() || utf8(*rel.begin()) == "..") return {};
    std::string id = utf8(rel.parent_path() / rel.stem());
    std::replace(id.begin(), id.end(), '\\', '/');
    return id;
}

std::vector<LibraryGroup> library() {
    std::map<std::string, LibraryGroup> by_name;
    const auto group = [&](const std::string& name) -> LibraryGroup& {
        LibraryGroup& g = by_name[name];
        g.name = name;
        g.pitched = pitched_group(name);
        return g;
    };
    for (const auto& g : grooves()) group("Drums").items.push_back({g.name, g.name, "", g.feel, g.tempo, true});
    for (const Builtin& b : kBuiltins) group(b.group).items.push_back({b.name, b.name, "", b.about, 0, true});

    std::vector<std::string> folders;
    for (const fs::path& f : library_files(&folders)) {
        const std::string id = library_id(f);
        if (id.empty()) continue;
        const auto slash = id.find('/');
        LibraryItem item{id, utf8(f.stem()), "", "", 0, false};
        if (slash != std::string::npos) {
            const auto next = id.find('/', slash + 1);
            if (next != std::string::npos) item.genre = id.substr(slash + 1, next - slash - 1);
        }
        group(slash == std::string::npos ? "Unsorted" : id.substr(0, slash)).items.push_back(std::move(item));
    }
    for (const auto& f : folders) group(f);   // an empty one shows too
    std::vector<LibraryGroup> out;
    for (auto& [name, g] : by_name) out.push_back(std::move(g));
    std::stable_sort(out.begin(), out.end(), [](const LibraryGroup& a, const LibraryGroup& b) { return rank(a.name) < rank(b.name); });
    return out;
}

fs::path library_file(const std::string& id_or_name) {
    fs::path found;
    int same_name = 0;
    for (const fs::path& f : library_files()) {
        if (library_id(f) == id_or_name) return f;
        if (utf8(f.stem()) == id_or_name && ++same_name == 1) found = f;
    }
    return same_name == 1 ? found : fs::path();
}

std::string library_group(const std::string& id) {
    for (const Builtin& b : kBuiltins)
        if (id == b.name) return b.group;
    if (find_groove(id) >= 0 && grooves()[size_t(find_groove(id))].name == id) return "Drums";
    const auto slash = id.find('/');
    return slash == std::string::npos ? std::string() : id.substr(0, slash);
}

bool pitched_group(const std::string& group) { return group != "Drums"; }

bool library_pitched(const std::string& id) {
    return id != "kit" && id != "drums" && id != "none" && pitched_group(library_group(id));
}

fs::path library_drop_folder(const std::string& group) {
    std::error_code ec;
    // At most two plain names: a group and a genre in it.
    std::vector<std::string> parts;
    for (std::size_t at = 0;;) {
        const auto slash = group.find('/', at);
        parts.push_back(group.substr(at, slash == std::string::npos ? std::string::npos : slash - at));
        if (slash == std::string::npos) break;
        at = slash + 1;
    }
    bool plain = parts.size() <= 2;
    fs::path in = library_folder();
    for (const auto& p : parts) {
        plain = plain && !p.empty() && p != "." && p != ".." && p.find_first_of("\\:") == std::string::npos;
        in /= from_utf8(p);
    }
    if (plain && fs::is_directory(in, ec)) return in;
    return library_folder();
}

}   // namespace hotload
