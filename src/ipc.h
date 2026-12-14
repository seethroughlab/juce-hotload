#pragma once
// The audio path between the app and a helper: one block of shared memory and two doorbells.
//
// The app's audio callback writes a block (input audio, note events, transport), bumps `request` and rings the
// helper. The helper processes it, writes the output, sets `done` to the same number and rings back. The app waits
// for `done` only until the block's deadline: a late block plays as silence, and no new block is sent until the
// helper has caught up, so the helper never reads a buffer that is being rewritten.
//
// Waking: macOS uses os_sync_wait_on_address on the counters themselves (shared between processes, macOS 14.4+);
// Windows uses a pair of named auto-reset events. Neither side ever takes a lock.
#include <atomic>
#include <cstdint>
#include <string>

namespace hotload {

constexpr std::uint32_t kShmMagic = 0x314C484A;   // "JHL1"
constexpr std::uint32_t kShmVersion = 1;
constexpr int kMaxFrames = 4096;
constexpr int kMaxChannels = 8;
constexpr int kMaxEvents = 512;

struct ShmEvent {
    std::uint32_t frame;
    std::uint8_t on, key, channel, pad;
    float velocity;
};

static_assert(std::atomic<std::uint32_t>::is_always_lock_free, "the counters must be lock-free between processes");

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)   // the counters are padded to their own cache lines on purpose
#endif
struct ShmBlock {
    std::uint32_t magic, version;
    std::uint32_t max_frames, inputs, outputs;   // set by the app; the helper checks them

    alignas(64) std::atomic<std::uint32_t> request;   // written by the app
    alignas(64) std::atomic<std::uint32_t> done;      // written by the helper
    alignas(64) std::atomic<std::uint32_t> quit;      // the app asks the helper's audio thread to stop

    // The block, valid from the app's write of `request` until the helper's write of `done`.
    std::uint32_t frames;
    std::uint32_t num_events;
    std::uint32_t playing;
    double tempo;
    double beats;
    std::int64_t sample_pos;
    ShmEvent events[kMaxEvents];
    // Written by the helper with `done`: how long process() took, in nanoseconds.
    std::uint64_t process_ns;

    float in[kMaxChannels][kMaxFrames];
    float out[kMaxChannels][kMaxFrames];
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

class SharedAudio {
public:
    SharedAudio() = default;
    ~SharedAudio();
    SharedAudio(const SharedAudio&) = delete;
    SharedAudio& operator=(const SharedAudio&) = delete;

    // The app: makes a new, zeroed region with a fresh name. The name is removed from the system when the
    // helper has opened it (forget_name) or when this object goes.
    bool create(std::string* error);
    // The helper: opens the region the app named.
    bool open(const std::string& name, std::string* error);
    // Removes the name (macOS): the mapping stays valid for both processes. On Windows a name lasts while any
    // process holds the mapping open, so this does nothing there.
    void forget_name();

    const std::string& name() const { return name_; }
    ShmBlock* block() const { return block_; }

    // The app rings the helper after bumping `request`; the helper rings back after setting `done`.
    void ring_helper();
    void ring_app();
    // Waits until `counter` is no longer `seen`, at most `timeout_ns`. Returns true if it changed.
    bool wait_helper_side(std::uint32_t seen, std::uint64_t timeout_ns);   // on `request`
    bool wait_app_side(std::uint32_t seen, std::uint64_t timeout_ns);      // on `done`

private:
    void close();
    std::string name_;
    ShmBlock* block_ = nullptr;
    bool owner_ = false;
    bool named_ = false;
#ifdef _WIN32
    void* mapping_ = nullptr;
    void* to_helper_ = nullptr;   // events
    void* to_app_ = nullptr;
#endif
};

// Gives the calling thread real-time scheduling for audio with the given block period. Best effort.
void make_audio_thread(double period_seconds);

}   // namespace hotload
