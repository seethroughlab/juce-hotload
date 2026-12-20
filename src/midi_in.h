#pragma once
// Notes from the MIDI devices plugged into this computer: CoreMIDI on macOS, WinMM on Windows, the ALSA sequencer
// on Linux. Every device is heard
// unless one is chosen; devices that come and go while it runs are picked up by tick().
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace hotload {

struct MidiDevice {
    std::string name;
    bool on = false;
};

class MidiIn {
public:
    // Called on a MIDI thread, one note at a time. Velocity is 0 to 1; a note-off has `on` false.
    using Note = std::function<void(bool on, int key, float velocity)>;
    explicit MidiIn(Note note);
    ~MidiIn();

    void tick();   // from the thread that made it, now and then
    std::vector<MidiDevice> devices() const;
    void all();             // hear every device (the default)
    void none();            // hear none
    bool only(int index);   // hear one, from 0

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}   // namespace hotload
