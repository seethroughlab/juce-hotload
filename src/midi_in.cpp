#include "midi_in.h"

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#elif defined(__APPLE__)
#include <CoreMIDI/CoreMIDI.h>
#elif defined(__linux__)
#include <alsa/asoundlib.h>
#include <poll.h>
#include <atomic>
#include <thread>
#endif

namespace hotload {

struct MidiIn::Impl {
    Note note;
    std::mutex note_lock;   // devices may call from different threads
    int mode = 1;           // 0 none, 1 all, 2 only `chosen`
    std::string chosen;

    bool wanted(const std::string& name) const { return mode == 1 || (mode == 2 && name == chosen); }

    void message(unsigned status, unsigned d1, unsigned d2) {
        const unsigned kind = status & 0xF0;
        if (kind != 0x90 && kind != 0x80) return;
        const std::lock_guard<std::mutex> g(note_lock);
        note(kind == 0x90 && d2 > 0, int(d1 & 127), float(d2 & 127) / 127.0f);
    }

#if defined(__APPLE__)
    struct Source {
        MIDIEndpointRef ref = 0;
        std::string name;
        bool on = false;
    };
    MIDIClientRef client = 0;
    MIDIPortRef port = 0;
    std::vector<Source> sources;

    static void read(const MIDIPacketList* list, void* self, void*) {
        const MIDIPacket* p = &list->packet[0];
        for (UInt32 i = 0; i < list->numPackets; ++i, p = MIDIPacketNext(p))
            for (UInt16 k = 0; k < p->length;) {
                const unsigned s = p->data[k];
                if (s < 0x80 || s == 0xF0) break;   // the rest of a system exclusive: not notes
                const UInt16 size = s >= 0xF0 ? (s == 0xF2 ? 3 : s == 0xF1 || s == 0xF3 ? 2 : 1)
                                              : ((s & 0xE0) == 0xC0 ? 2 : 3);
                if (k + size > p->length) break;
                if (size == 3 && s < 0xF0) static_cast<Impl*>(self)->message(s, p->data[k + 1], p->data[k + 2]);
                k = static_cast<UInt16>(k + size);
            }
    }

    void open() {
        if (MIDIClientCreate(CFSTR("juce-hotload"), nullptr, nullptr, &client) != noErr) return;
        MIDIInputPortCreate(client, CFSTR("in"), &Impl::read, this, &port);
        scan();
    }
    void close() {
        if (port) MIDIPortDispose(port);
        if (client) MIDIClientDispose(client);
    }
    void scan() {
        if (!port) return;
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);   // where CoreMIDI learns of devices coming and going
        std::vector<Source> now;
        for (ItemCount i = 0; i < MIDIGetNumberOfSources(); ++i) {
            Source s;
            s.ref = MIDIGetSource(i);
            CFStringRef name = nullptr;
            char text[256] = "MIDI device";
            if (MIDIObjectGetStringProperty(s.ref, kMIDIPropertyDisplayName, &name) == noErr && name) {
                CFStringGetCString(name, text, sizeof text, kCFStringEncodingUTF8);
                CFRelease(name);
            }
            s.name = text;
            for (const auto& old : sources)
                if (old.ref == s.ref) s.on = old.on;
            if (wanted(s.name) != s.on) {
                const OSStatus e = s.on ? MIDIPortDisconnectSource(port, s.ref) : MIDIPortConnectSource(port, s.ref, nullptr);
                if (e == noErr) s.on = !s.on;
            }
            now.push_back(std::move(s));
        }
        sources = std::move(now);
    }
#elif defined(_WIN32)
    struct Source {
        std::string name;
        HMIDIIN handle = nullptr;
        bool on = false;
    };
    std::vector<Source> sources;

    static void CALLBACK read(HMIDIIN, UINT msg, DWORD_PTR self, DWORD_PTR data, DWORD_PTR) {
        if (msg == MIM_DATA)
            reinterpret_cast<Impl*>(self)->message(unsigned(data & 0xFF), unsigned((data >> 8) & 0xFF),
                                                   unsigned((data >> 16) & 0xFF));
    }
    static void shut(Source& s) {
        if (s.handle) {
            midiInStop(s.handle);
            midiInClose(s.handle);
        }
        s.handle = nullptr;
        s.on = false;
    }
    void open() { scan(); }
    void close() {
        for (auto& s : sources) shut(s);
    }
    void scan() {
        std::vector<std::string> names;
        for (UINT i = 0; i < midiInGetNumDevs(); ++i) {
            MIDIINCAPSA caps{};
            names.push_back(midiInGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR ? caps.szPname : "MIDI device");
        }
        bool same = names.size() == sources.size();
        for (size_t i = 0; same && i < names.size(); ++i) same = names[i] == sources[i].name;
        if (!same) {   // devices are known by number only, and the numbers have moved
            close();
            sources.clear();
            for (auto& n : names) sources.push_back({n, nullptr, false});
        }
        for (size_t i = 0; i < sources.size(); ++i) {
            Source& s = sources[i];
            if (wanted(s.name) == s.on) continue;
            if (s.on) {
                shut(s);
            } else if (midiInOpen(&s.handle, UINT(i), reinterpret_cast<DWORD_PTR>(&Impl::read),
                                  reinterpret_cast<DWORD_PTR>(this), CALLBACK_FUNCTION) == MMSYSERR_NOERROR) {
                midiInStart(s.handle);
                s.on = true;
            }
        }
    }
#elif defined(__linux__)
    // The ALSA sequencer: one input port of our own, connected from each device port that is heard. Notes are read
    // on a thread of our own.
    struct Source {
        std::string name;
        int client = 0, port = 0;
        bool on = false;
    };
    std::vector<Source> sources;
    snd_seq_t* seq = nullptr;
    int me = -1;                      // our port
    std::atomic<bool> reading{false};
    std::thread reader;

    void open() {
        if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK) < 0) {
            seq = nullptr;   // no sequencer (no sound card, a container): no devices
            return;
        }
        snd_seq_set_client_name(seq, "juce-hotload");
        me = snd_seq_create_simple_port(seq, "input", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
                                        SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
        if (me < 0) {
            snd_seq_close(seq);
            seq = nullptr;
            return;
        }
        reading = true;
        reader = std::thread([this] { read_loop(); });
        scan();
    }
    void close() {
        reading = false;
        if (reader.joinable()) reader.join();
        if (seq) snd_seq_close(seq);   // its connections go with it
        seq = nullptr;
        for (auto& s : sources) s.on = false;
    }
    void read_loop() {
        const int n = snd_seq_poll_descriptors_count(seq, POLLIN);
        std::vector<pollfd> fds(size_t(n > 0 ? n : 0));
        if (n > 0) snd_seq_poll_descriptors(seq, fds.data(), unsigned(n), POLLIN);
        while (reading) {
            if (::poll(fds.data(), nfds_t(fds.size()), 100) <= 0) continue;
            snd_seq_event_t* ev = nullptr;
            while (snd_seq_event_input(seq, &ev) >= 0 && ev) {
                if (ev->type == SND_SEQ_EVENT_NOTEON)
                    message(0x90, ev->data.note.note, ev->data.note.velocity);
                else if (ev->type == SND_SEQ_EVENT_NOTEOFF)
                    message(0x80, ev->data.note.note, 0);
            }
        }
    }
    // Every port another program or a device offers to send from, but the system's own and MIDI Through (which only
    // echoes what is sent to it).
    std::vector<Source> ports() {
        std::vector<Source> out;
        snd_seq_client_info_t* ci = nullptr;
        snd_seq_port_info_t* pi = nullptr;
        snd_seq_client_info_alloca(&ci);
        snd_seq_port_info_alloca(&pi);
        const int mine = snd_seq_client_id(seq);
        snd_seq_client_info_set_client(ci, -1);
        while (snd_seq_query_next_client(seq, ci) >= 0) {
            const int client = snd_seq_client_info_get_client(ci);
            const std::string cname = snd_seq_client_info_get_name(ci);
            if (client == SND_SEQ_CLIENT_SYSTEM || client == mine || cname == "Midi Through") continue;
            snd_seq_port_info_set_client(pi, client);
            snd_seq_port_info_set_port(pi, -1);
            while (snd_seq_query_next_port(seq, pi) >= 0) {
                const unsigned caps = snd_seq_port_info_get_capability(pi);
                if ((caps & (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) !=
                        (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ) ||
                    (caps & SND_SEQ_PORT_CAP_NO_EXPORT))
                    continue;
                const std::string pname = snd_seq_port_info_get_name(pi);
                out.push_back({pname == cname || pname.rfind(cname, 0) == 0 ? pname : cname + ": " + pname, client,
                               snd_seq_port_info_get_port(pi), false});
            }
        }
        return out;
    }
    void scan() {
        if (!seq) return;
        std::vector<Source> now = ports();
        for (auto& n : now)
            for (const auto& s : sources)
                if (s.client == n.client && s.port == n.port && s.name == n.name) n.on = s.on;
        for (auto& s : now) {
            if (wanted(s.name) == s.on) continue;
            if (s.on) {
                snd_seq_disconnect_from(seq, me, s.client, s.port);
                s.on = false;
            } else if (snd_seq_connect_from(seq, me, s.client, s.port) >= 0) {
                s.on = true;
            }
        }
        sources = std::move(now);   // a port that went away took its connection with it
    }
#else
    struct Source {
        std::string name;
        bool on = false;
    };
    std::vector<Source> sources;
    void open() {}
    void close() {}
    void scan() {}
#endif
};

MidiIn::MidiIn(Note note) : impl_(std::make_unique<Impl>()) {
    impl_->note = std::move(note);
    impl_->open();
}
MidiIn::~MidiIn() { impl_->close(); }
void MidiIn::tick() { impl_->scan(); }
std::vector<MidiDevice> MidiIn::devices() const {
    std::vector<MidiDevice> out;
    for (const auto& s : impl_->sources) out.push_back({s.name, s.on});
    return out;
}
void MidiIn::all() {
    impl_->mode = 1;
    impl_->scan();
}
void MidiIn::none() {
    impl_->mode = 0;
    impl_->scan();
}
bool MidiIn::only(int index) {
    if (index < 0 || index >= int(impl_->sources.size())) return false;
    impl_->mode = 2;
    impl_->chosen = impl_->sources[size_t(index)].name;
    impl_->scan();
    return true;
}

}   // namespace hotload
