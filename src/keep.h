#pragma once
// What a session of `play` leaves behind on this computer: recordings of what was heard, and a plain-text log of what
// happened and when.
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace hotload {

namespace fs = std::filesystem;

// Music/juce-hotload, and the logs folder beside the remembered sessions. $JUCE_HOTLOAD_STATE_DIR moves both into it.
fs::path recordings_folder();
fs::path logs_folder();
// The local time as "2026-12-15 22.41.07", which any file system takes.
std::string time_stamp();

// Interleaved stereo as a 24-bit WAV file, through a temporary file so a failure never leaves half of one.
bool write_wav24(const fs::path& file, const std::vector<float>& stereo, int sample_rate, std::string* error);

// One line per thing that happened: the time, the beat, the words. The last 50 logs are kept.
class SessionLog {
public:
    bool open(const std::string& name);
    void line(const std::string& text, double beat = -1);   // every line of `text` is written
    const fs::path& file() const { return file_; }

private:
    fs::path file_;
    std::ofstream out_;
};

}   // namespace hotload
