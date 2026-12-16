#include "midi_file.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "discovery.h"
#include "memory.h"

namespace hotload {
namespace {

constexpr std::size_t kMaxFile = 4u << 20;
constexpr std::size_t kMaxNotes = 100000;

// Reads big-endian numbers from a range; past its end, everything is 0 and `ok` is false.
struct Reader {
    const unsigned char* p;
    const unsigned char* end;
    bool ok = true;

    std::size_t left() const { return static_cast<std::size_t>(end - p); }
    unsigned byte() {
        if (p >= end) {
            ok = false;
            return 0;
        }
        return *p++;
    }
    std::uint32_t number(int bytes) {
        std::uint32_t v = 0;
        for (int i = 0; i < bytes; ++i) v = v << 8 | byte();
        return v;
    }
    std::uint32_t variable() {
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const unsigned b = byte();
            v = v << 7 | (b & 127);
            if (!(b & 128)) return v;
        }
        ok = false;
        return 0;
    }
    void skip(std::size_t n) {
        if (n > left()) {
            ok = false;
            n = left();
        }
        p += n;
    }
};

std::string read_all(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

}   // namespace

bool parse_midi(const std::string& bytes, MidiSong* out, std::string* error) {
    MidiSong song;
    const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
    Reader file{data, data + bytes.size()};
    if (bytes.size() > kMaxFile) {
        *error = "it is too big for a MIDI file (over 4 MB)";
        return false;
    }
    if (bytes.size() < 14 || bytes.compare(0, 4, "MThd") != 0) {
        *error = "it is not a MIDI file";
        return false;
    }
    file.skip(4);
    const std::uint32_t header = file.number(4);
    file.number(2);   // the format: every track is played at once, whichever it is
    file.number(2);   // the number of tracks: counted by reading them
    const std::uint32_t division = file.number(2);
    file.skip(header > 6 ? header - 6 : 0);
    double ticks = division & 0x7FFF;   // per quarter note
    if (division & 0x8000) {
        // Ticks of a second (film frames): laid out at 120 BPM.
        ticks = double(256 - (division >> 8)) * double(division & 255) / 2.0;
        song.tempo = 120;
    }
    if (!file.ok || ticks <= 0) {
        *error = "its header is damaged";
        return false;
    }

    double tempo_at = -1, meter_at = -1;
    while (file.left() >= 8) {
        const bool track = std::equal(file.p, file.p + 4, "MTrk");
        file.skip(4);
        const std::size_t size = std::min<std::size_t>(file.number(4), file.left());
        Reader r{file.p, file.p + size};
        file.skip(size);
        if (!track) continue;

        std::uint64_t tick = 0;
        unsigned status = 0;
        std::vector<std::deque<std::size_t>> open(16 * 128);   // notes sounding, oldest first
        const auto close = [&](std::size_t n) {
            song.notes[n].length = std::max(double(tick) / ticks - song.notes[n].beat, 1.0 / 64);
        };
        while (r.left() > 0 && r.ok) {
            tick += r.variable();
            const unsigned b = r.byte();
            if (b == 0xFF) {
                const unsigned type = r.byte();
                const std::size_t n = r.variable();
                const double beat = double(tick) / ticks;
                if (type == 0x51 && n == 3 && !(division & 0x8000)) {
                    const std::uint32_t us = r.number(3);
                    const double bpm = us ? 60e6 / us : 0;
                    if (bpm > 0) {
                        if (song.tempo > 0 && std::fabs(song.tempo - bpm) > 0.01) song.tempo_changes = true;
                        if (tempo_at < 0 || beat < tempo_at) {
                            tempo_at = beat;
                            song.tempo = bpm;
                        }
                    }
                } else if (type == 0x58 && n >= 2) {
                    const unsigned top = r.byte(), power = r.byte();
                    r.skip(n - 2);
                    if (top > 0 && power <= 6 && (meter_at < 0 || beat < meter_at)) {
                        meter_at = beat;
                        song.beats_per_bar = top * 4.0 / double(1 << power);
                    }
                } else {
                    r.skip(n);
                }
                if (type == 0x2F) break;
                continue;
            }
            if (b == 0xF0 || b == 0xF7) {
                r.skip(r.variable());
                continue;
            }
            unsigned first = b;
            if (b & 0x80) {
                status = b;
                first = r.byte();
            }
            if (status < 0x80 || status >= 0xF0) break;   // not MIDI from here on
            const unsigned kind = status & 0xF0;
            const unsigned second = kind == 0xC0 || kind == 0xD0 ? 0 : r.byte();
            if (!r.ok || (kind != 0x90 && kind != 0x80)) continue;
            const int channel = int(status & 15), key = int(first & 127);
            auto& sounding = open[std::size_t(channel * 128 + key)];
            if (kind == 0x90 && second > 0) {
                if (song.notes.size() >= kMaxNotes) {
                    *error = "it has over 100,000 notes";
                    return false;
                }
                sounding.push_back(song.notes.size());
                song.notes.push_back({double(tick) / ticks, 0, key, channel + 1, float(second & 127) / 127.0f});
            } else if (!sounding.empty()) {
                close(sounding.front());
                sounding.pop_front();
            }
        }
        for (const auto& s : open)
            for (const std::size_t n : s) close(n);
    }
    if (song.notes.empty()) {
        *error = "it has no notes";
        return false;
    }
    std::stable_sort(song.notes.begin(), song.notes.end(),
                     [](const MidiSong::Note& a, const MidiSong::Note& b) { return a.beat < b.beat; });
    for (int c = 1; c <= 16; ++c)
        if (std::any_of(song.notes.begin(), song.notes.end(), [c](const auto& n) { return n.channel == c; }))
            song.channels.push_back(c);
    if (song.tempo > 0) song.tempo = std::clamp(song.tempo, 20.0, 400.0);
    *out = std::move(song);
    return true;
}

Pattern MidiSong::pattern(int channel) const {
    Pattern p;
    p.name = name;
    p.beats_per_bar = beats_per_bar;
    double from = -1, to = 0;
    for (const auto& n : notes) {
        if (channel && n.channel != channel) continue;
        // From the whole file's first note, so every channel starts at the same place.
        if (from < 0) from = std::floor(notes.front().beat / beats_per_bar + 1e-6) * beats_per_bar;
        p.notes.push_back({n.beat - from, n.length, n.key, n.velocity});
    }
    for (const auto& n : notes) to = std::max(to, n.beat + n.length - std::max(from, 0.0));
    // A note that rings a little past a bar line does not add a bar.
    p.loop_beats = std::max(1.0, std::ceil((to - 0.25) / beats_per_bar)) * beats_per_bar;
    while (!p.notes.empty() && p.notes.back().beat >= p.loop_beats) p.loop_beats += beats_per_bar;
    for (auto& n : p.notes) n.length = std::min(n.length, p.loop_beats - 1.0 / 64);
    index_pattern(&p);
    return p;
}

bool read_midi(const fs::path& file, MidiSong* out, std::string* error) {
    std::error_code ec;
    const auto size = fs::is_regular_file(file, ec) ? fs::file_size(file, ec) : 0;
    if (ec || size == 0) {
        *error = "it cannot be read";
        return false;
    }
    if (size > kMaxFile) {
        *error = "it is too big for a MIDI file (over 4 MB)";
        return false;
    }
    if (!parse_midi(read_all(file), out, error)) return false;
    out->name = utf8(file.stem());
    return true;
}

fs::path midi_folder() {
    const fs::path sessions = memory_dir();
    return (sessions.filename() == "sessions" ? sessions.parent_path() : sessions) / "MIDI";
}

std::vector<fs::path> midi_files() {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(midi_folder(), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string ext = utf8(it->path().extension());
        if (ext == ".mid" || ext == ".midi" || ext == ".MID") out.push_back(it->path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

fs::path keep_midi(const std::string& name, const std::string& bytes, std::string* error) {
    MidiSong song;
    if (!parse_midi(bytes, &song, error)) return {};
    // Only the last part of the name, and nothing a file system could take for anything else.
    std::string stem = name.substr(name.find_last_of("/\\") == std::string::npos ? 0 : name.find_last_of("/\\") + 1);
    if (const auto dot = stem.find_last_of('.'); dot != std::string::npos) stem = stem.substr(0, dot);
    for (char& c : stem)
        if (static_cast<unsigned char>(c) < 32 || std::string("<>:\"|?*").find(c) != std::string::npos) c = '_';
    while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.')) stem.pop_back();
    while (!stem.empty() && (stem.front() == ' ' || stem.front() == '.')) stem.erase(0, 1);
    if (stem.empty()) stem = "MIDI";
    if (stem.size() > 120) {
        std::size_t n = 120;
        while (n > 0 && (static_cast<unsigned char>(stem[n]) & 0xC0) == 0x80) --n;   // not inside a character
        stem.resize(n);
    }
    std::error_code ec;
    fs::create_directories(midi_folder(), ec);
    for (int i = 1; i < 1000; ++i) {
        const fs::path to = midi_folder() / from_utf8(stem + (i > 1 ? " " + std::to_string(i) : "") + ".mid");
        if (fs::exists(to, ec)) {
            if (read_all(to) == bytes) return to;
            continue;
        }
        std::ofstream f(to, std::ios::binary);
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        f.close();
        if (f) return to;
        fs::remove(to, ec);
        break;
    }
    *error = "it could not be written to " + utf8(midi_folder());
    return {};
}

}   // namespace hotload
