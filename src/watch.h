#pragma once
// Noticing that a build has finished: a bundle's files are polled, and a build counts as ready once they have
// changed and then stayed the same for a while (JUCE writes several files, and a post-build step writes
// moduleinfo.json after the link). Polling works the same on every platform and file system.
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>

namespace hotload {

// What a bundle looks like on disk right now. Two equal snapshots mean nothing was written in between.
struct Snapshot {
    bool exists = false;
    std::int64_t newest = 0;     // newest file time, in the file clock's ticks
    std::uintmax_t bytes = 0;    // all files' sizes added up
    std::uint32_t files = 0;
    bool operator==(const Snapshot&) const = default;
};

Snapshot snapshot(const std::filesystem::path& bundle);

// One bundle's watch. `step` is fed a snapshot and the time, and says what happened; it reads no clock and no
// disk, so it is tested on its own.
class BuildWatch {
public:
    enum class Event { None, Started, Ready, Removed };
    using Clock = std::chrono::steady_clock;

    explicit BuildWatch(std::chrono::milliseconds settle = std::chrono::milliseconds(750)) : settle_(settle) {}

    // The first snapshot: what is there already counts as built, with no event.
    void baseline(const Snapshot& s);
    Event step(const Snapshot& s, Clock::time_point now);
    const Snapshot& ready() const { return ready_; }

private:
    std::chrono::milliseconds settle_;
    Snapshot ready_;           // the last build reported ready (or the baseline)
    Snapshot last_;            // the last snapshot seen
    Clock::time_point changed_at_{};
    bool building_ = false;
};

const char* event_name(BuildWatch::Event e);

}   // namespace hotload
