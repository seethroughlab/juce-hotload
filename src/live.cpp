#include "live.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "miniaudio.h"

namespace hotload {

bool parse_source(const std::string& s, Source* out) {
    if (s == "silence") *out = Source::Silence;
    else if (s == "sine") *out = Source::Sine;
    else if (s == "noise") *out = Source::Noise;
    else if (s == "pulse") *out = Source::Pulse;
    else if (s == "live") *out = Source::Live;
    else return false;
    return true;
}

const char* source_name(Source s) {
    switch (s) {
        case Source::Silence: return "silence";
        case Source::Sine: return "sine";
        case Source::Noise: return "noise";
        case Source::Pulse: return "pulse";
        case Source::Live: return "live";
    }
    return "silence";
}

namespace {

// Floats kept as bits so the audio thread can publish a running maximum without locks.
void store_max(std::atomic<std::uint64_t>& a, double v) {
    std::uint64_t old = a.load(std::memory_order_relaxed);
    double cur;
    std::memcpy(&cur, &old, sizeof cur);
    while (v > cur) {
        std::uint64_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        if (a.compare_exchange_weak(old, bits, std::memory_order_relaxed)) return;
        std::memcpy(&cur, &old, sizeof cur);
    }
}

double take_double(std::atomic<std::uint64_t>& a) {
    const std::uint64_t bits = a.exchange(0, std::memory_order_relaxed);
    double v;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}

// One helper as the audio thread sees it.
struct Slot {
    LiveTarget t;
    std::uint32_t sent = 0;          // the last request number written
    ShmEvent pending[kMaxEvents];    // events not yet delivered (skipped blocks, notes replayed on a swap)
    int num_pending = 0;
    bool waiting = false;            // a request this callback is waiting on

    bool active() const { return t.audio != nullptr; }
    void reset(LiveTarget target) {
        t = target;
        sent = target.audio ? target.audio->block()->request.load() : 0;
        num_pending = 0;
        waiting = false;
    }
    void add_pending(const ShmEvent& e) {
        if (num_pending < kMaxEvents) pending[num_pending++] = e;
    }
};

}   // namespace

struct LiveHost::Impl {
    LiveOptions o;
    ma_context context{};
    ma_device device{};
    bool duplex = false;                        // the device is listening to its input too
    std::atomic<int> source_now{0};             // a Source: what an effect hears, read once a block
    Source blk_source = Source::Silence;
    bool context_ok = false, device_ok = false;
    double sr = 48000;

    // Audio thread state.
    Slot cur, next;
    Slot fx[kSlots];            // by slot
    int order[kSlots] = {};     // the slots played, in turn
    int num_order = 0;
    std::uint32_t chain_seen = 0;    // the last chain change taken
    int fade_in_left = 0;            // samples still to fade in after a chain change
    std::int64_t sample_pos = 0;
    std::uint32_t noise = 12345;
    ScheduledEvent scratch[kMaxEvents];
    Sequencer seq;
    double block_tempo = 120;

    // A change on its way to the audio thread, and the used ones on their way back to be freed.
    struct Change {
        Pattern pattern;
        bool has_pattern = false;
        double tempo = 0;
    };
    std::atomic<Change*> pending_change{nullptr};
    std::atomic<Change*> spent[4] = {};
    std::atomic<std::uint64_t> changes{0};
    std::atomic<bool> pause{false};
    bool was_paused = false, paused_now = false;   // the audio thread's

    // Notes played by hand, on their way to the audio thread (one reader; writers take the lock).
    static constexpr std::uint32_t kLive = 256;
    ScheduledEvent live_notes[kLive];
    std::atomic<std::uint32_t> live_in{0}, live_out{0};
    std::mutex live_lock;
    float live_held[128] = {};

    // The last note-ons, for showing: number << 32 | live << 16 | key << 8 | velocity.
    static constexpr std::uint64_t kPlayed = 128;
    std::atomic<std::uint64_t> played[kPlayed] = {};
    std::uint64_t played_count = 0;
    std::atomic<double> now_beats{0}, now_tempo{0};

    // Everything sent to the device, over and over in the same few minutes of memory (made before it starts).
    std::vector<std::atomic<float>> kept;
    std::atomic<std::uint64_t> kept_frames{0};

    void keep(const float* out, int frames) {
        const std::uint64_t size = kept.size() / 2, at = kept_frames.load(std::memory_order_relaxed);
        if (size == 0) return;
        for (int i = 0; i < frames; ++i) {
            const std::size_t k = static_cast<std::size_t>((at + std::uint64_t(i)) % size) * 2;
            kept[k].store(out[i * 2], std::memory_order_relaxed);
            kept[k + 1].store(out[i * 2 + 1], std::memory_order_relaxed);
        }
        kept_frames.store(at + std::uint64_t(frames), std::memory_order_release);
    }

    void show(const ScheduledEvent& e, bool live) {
        if (!e.on) return;
        const std::uint64_t n = ++played_count;
        played[n % kPlayed].store(n << 32 | std::uint64_t(live) << 16 | std::uint64_t(e.key & 127) << 8 |
                                      std::uint64_t(std::clamp(e.velocity, 0.0f, 1.0f) * 127.0f),
                                  std::memory_order_relaxed);
    }

    // Puts the hand-played notes in front of the pattern's `ne` events, at the start of the block.
    int add_live(int ne) {
        const std::uint32_t from = live_out.load(std::memory_order_relaxed);
        const std::uint32_t waiting = live_in.load(std::memory_order_acquire) - from;
        const int n = std::min(static_cast<int>(waiting), kMaxEvents - ne);
        if (n <= 0) return ne;
        for (int i = ne - 1; i >= 0; --i) scratch[i + n] = scratch[i];
        for (int i = 0; i < n; ++i) {
            scratch[i] = live_notes[(from + std::uint32_t(i)) % kLive];
            live_held[scratch[i].key & 127] = scratch[i].on ? scratch[i].velocity : 0.0f;
            show(scratch[i], true);
        }
        live_out.store(from + std::uint32_t(n), std::memory_order_release);
        return ne + n;
    }

    void free_spent() {
        for (auto& s : spent) delete s.exchange(nullptr, std::memory_order_acq_rel);
    }
    int fade_total = 0, fade_done = 0;
    bool timing_set = false;
    std::uint64_t cur_blocks = 0;

    // Main thread to audio thread: a swap request. Audio thread to main thread: the retired helper.
    std::atomic<bool> swap_requested{false};
    LiveTarget swap_target;
    std::atomic<bool> retired_ready{false};
    LiveTarget retired;
    std::atomic<bool> in_swap{false};

    std::atomic<std::uint64_t> blocks{0}, late{0}, swaps{0}, worst_load{0}, peak{0}, current_blocks{0};
    std::atomic<bool> fx_bypass[kSlots] = {};
    std::atomic<std::uint64_t> fx_answered[kSlots] = {};
    std::atomic<std::uint64_t> fx_load[kSlots] = {};

    // Main thread to audio thread: a new chain, written before chain_request is raised and read only once it is.
    // Audio thread to main thread: chain_done (the change taken) and the slots let go of.
    int req_order[kSlots] = {};
    int req_count = 0;
    int front = -1, req_front = -1;   // the instrument before the plugin
    LiveTarget req_added[kSlots];
    std::uint32_t req_freed = 0;
    std::atomic<std::uint32_t> chain_request{0}, chain_done{0}, freed{0};

    int chain_fade() const { return std::max(1, static_cast<int>(0.003 * sr)); }

    void apply_chain(std::uint32_t seen) {
        for (int k = 0; k < req_count; ++k) order[k] = req_order[k];
        num_order = req_count;
        for (int e = 0; e < kSlots; ++e) {
            if (req_added[e].audio) fx[e].reset(req_added[e]);
            else if (req_freed & (1u << e)) fx[e].reset({});
        }
        if (req_front != front) {
            front = req_front;
            // It joins in the middle: the notes held now are its to hold.
            if (front >= 0) hold_notes(fx[front]);
        }
        chain_seen = seen;
        freed.fetch_or(req_freed, std::memory_order_acq_rel);
        chain_done.store(seen, std::memory_order_release);
        fade_in_left = chain_fade();
    }

    // Opens the device for playback, or for playback and its input. The callback is not running.
    bool open_device(bool with_input, ma_uint32 rate) {
        ma_device_config cfg = ma_device_config_init(with_input ? ma_device_type_duplex : ma_device_type_playback);
        cfg.playback.format = ma_format_f32;
        cfg.playback.channels = 2;
        if (with_input) {
            cfg.capture.format = ma_format_f32;
            cfg.capture.channels = 2;
        }
        cfg.sampleRate = rate;
        cfg.periodSizeInFrames = static_cast<ma_uint32>(o.block);
        cfg.dataCallback = &Impl::callback;
        cfg.pUserData = this;
        cfg.noPreSilencedOutputBuffer = MA_TRUE;
        if (ma_device_init(&context, &cfg, &device) != MA_SUCCESS) return false;
        device_ok = true;
        duplex = with_input;
        return true;
    }

    static void callback(ma_device* d, void* out, const void* in, ma_uint32 frames) {
        static_cast<Impl*>(d->pUserData)->process(static_cast<float*>(out), static_cast<const float*>(in),
                                                  static_cast<int>(frames));
    }

    float input_sample(std::int64_t pos) {
        if (paused_now) return 0.0f;
        const double frames_per_beat = sr * 60.0 / block_tempo;
        switch (blk_source) {
            case Source::Silence:
            case Source::Live: return 0.0f;   // Live is read from the device, in process()
            case Source::Sine: return 0.25f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 220.0 * double(pos) / sr));
            case Source::Noise:
                noise = noise * 1664525u + 1013904223u;
                return 0.2f * (static_cast<float>(noise >> 8) / 8388608.0f - 1.0f);
            case Source::Pulse: {
                // A short click on every beat.
                const double into = std::fmod(double(pos), frames_per_beat);
                return into < 32 ? 0.8f * static_cast<float>(1.0 - into / 32.0) : 0.0f;
            }
        }
        return 0.0f;
    }

    // Writes this block to a slot and rings its helper. `in` holds `in_count` channels; the helper's inputs take
    // them in turn (a mono source fills every input). Returns false (keeping the events) when the helper is still
    // busy with an earlier block that missed its deadline.
    bool send(Slot& s, const ScheduledEvent* ev, int ne, int n, double beat0, const float* const* in, int in_count) {
        ShmBlock* b = s.t.audio->block();
        if (b->done.load(std::memory_order_acquire) != s.sent) {
            for (int i = 0; i < ne; ++i)
                s.add_pending({0, std::uint8_t(ev[i].on), std::uint8_t(ev[i].key), 0, 0, ev[i].velocity});
            return false;
        }
        int count = 0;
        for (int i = 0; i < s.num_pending; ++i) b->events[count++] = s.pending[i];
        s.num_pending = 0;
        for (int i = 0; i < ne && count < kMaxEvents; ++i)
            b->events[count++] = {std::uint32_t(ev[i].frame), std::uint8_t(ev[i].on), std::uint8_t(ev[i].key), 0, 0,
                                  ev[i].velocity};
        b->num_events = static_cast<std::uint32_t>(count);
        b->frames = static_cast<std::uint32_t>(n);
        b->playing = paused_now ? 0 : 1;
        b->tempo = block_tempo;
        b->beats = beat0;
        b->sample_pos = sample_pos;
        b->inputs = static_cast<std::uint32_t>(s.t.inputs);
        b->outputs = static_cast<std::uint32_t>(s.t.outputs);
        for (int c = 0; c < s.t.inputs && c < kMaxChannels; ++c) {
            if (in_count > 0) std::memcpy(b->in[c], in[std::min(c, in_count - 1)], sizeof(float) * size_t(n));
            else std::fill(b->in[c], b->in[c] + n, 0.0f);
        }
        s.sent = s.sent + 1;
        b->request.store(s.sent, std::memory_order_release);
        s.t.audio->ring_helper();
        s.waiting = true;
        return true;
    }

    // Waits for a slot's answer until `until`. Returns true with the output ready to read, and how long the plugin
    // took in `ns`.
    bool receive(Slot& s, std::chrono::steady_clock::time_point until, std::uint64_t* ns) {
        if (!s.waiting) return false;
        s.waiting = false;
        ShmBlock* b = s.t.audio->block();
        const auto now = std::chrono::steady_clock::now();
        const auto left = until > now ? until - now : std::chrono::nanoseconds(1000);
        const std::uint32_t seen = s.sent - 1;
        if (b->done.load(std::memory_order_acquire) != s.sent &&
            !(s.t.audio->wait_app_side(seen, static_cast<std::uint64_t>(
                  std::chrono::duration_cast<std::chrono::nanoseconds>(left).count())) &&
              b->done.load(std::memory_order_acquire) == s.sent))
            return false;
        *ns = b->process_ns;
        return true;
    }

    static void read_stereo(const Slot& s, int i, float* l, float* r) {
        const ShmBlock* b = s.t.audio->block();
        const int outs = s.t.outputs;
        *l = outs > 0 ? b->out[0][i] : 0.0f;
        *r = outs > 1 ? b->out[1][i] : *l;
    }

    void hold_notes(Slot& s) {
        for (int k = 0; k < 128; ++k)
            if (const float v = std::max(seq.held[k], live_held[k]); v > 0)
                s.add_pending({0, 1, std::uint8_t(k), 0, 0, v});
    }
    // With an instrument in front the notes are its, unless the plugin takes no sound anyway.
    bool gets_notes(const Slot& s) const { return front < 0 || s.t.inputs == 0; }

    void begin_swap() {
        next.reset(swap_target);
        // The new build plays the notes being held now, so a held chord carries on through the swap.
        if (gets_notes(next)) hold_notes(next);
        fade_total = std::max(1, static_cast<int>(o.crossfade * sr));
        fade_done = 0;
    }

    void end_swap() {
        retired = cur.t;
        cur = next;
        next.reset({});
        cur_blocks = 0;
        swaps.fetch_add(1, std::memory_order_relaxed);
        retired_ready.store(true, std::memory_order_release);
        in_swap.store(false, std::memory_order_release);
    }

    void process(float* out, const float* in, int frames) {
        if (!timing_set) {
            make_audio_thread(double(frames) / sr);
            timing_set = true;
        }
        std::fill(out, out + frames * 2, 0.0f);
        if (!next.active() && swap_requested.load(std::memory_order_acquire) && !retired_ready.load()) {
            swap_requested.store(false, std::memory_order_relaxed);
            begin_swap();
        }
        const auto start = std::chrono::steady_clock::now();
        const auto until = start + std::chrono::nanoseconds(static_cast<std::int64_t>(o.deadline * 1e9 * frames / sr));
        double out_peak = 0;
        float input[kMaxFrames], input_r[kMaxFrames];
        float mix[2][kMaxFrames];

        for (int at = 0; at < frames;) {
            const int n = std::min(o.block, frames - at);
            Change* bar_change = nullptr;
            int bar = -1;
            int ne = 0;
            paused_now = pause.load(std::memory_order_acquire);
            if (paused_now || was_paused) ne = seq.release_held(scratch, kMaxEvents);
            if (pending_change.load(std::memory_order_acquire)) {
                // Nobody is waiting for the bar line while it is paused: the music is moved on to it.
                if (paused_now || was_paused) seq.skip_to_bar(sr);
                if ((bar = seq.next_bar(n, sr)) >= 0) bar_change = pending_change.exchange(nullptr, std::memory_order_acq_rel);
            }
            was_paused = paused_now;
            const double beat0 = seq.beats;
            block_tempo = seq.tempo;
            if (paused_now) {
                if (bar_change)
                    seq.advance(0, sr, scratch + ne, kMaxEvents - ne, 0,
                                bar_change->has_pattern ? &bar_change->pattern : nullptr, bar_change->tempo);
            } else ne = bar_change ? seq.advance(n, sr, scratch, kMaxEvents, bar,
                                                bar_change->has_pattern ? &bar_change->pattern : nullptr, bar_change->tempo)
                                  : seq.advance(n, sr, scratch, kMaxEvents);
            if (bar_change) {
                changes.fetch_add(1, std::memory_order_relaxed);
                for (auto& s : spent) {
                    Change* empty = nullptr;
                    if (s.compare_exchange_strong(empty, bar_change, std::memory_order_acq_rel)) break;
                }
            }
            for (int i = 0; i < ne; ++i) show(scratch[i], false);
            ne = add_live(ne);
            now_beats.store(seq.beats, std::memory_order_relaxed);
            now_tempo.store(seq.tempo, std::memory_order_relaxed);
            blk_source = static_cast<Source>(source_now.load(std::memory_order_relaxed));
            const float* source[2] = {input, input};
            if (blk_source == Source::Live && in && !paused_now) {
                // The device's input, stereo (miniaudio makes a mono microphone two channels).
                for (int i = 0; i < n; ++i) {
                    input[i] = in[size_t(at + i) * 2];
                    input_r[i] = in[size_t(at + i) * 2 + 1];
                }
                source[1] = input_r;
            } else {
                for (int i = 0; i < n; ++i) input[i] = input_sample(sample_pos + i);
            }
            std::uint64_t front_ns = 0;
            bool front_ok = true;
            if (front >= 0) {
                // The instrument first: what it plays is what the plugin hears (silence while it is late or failed).
                std::fill(input, input + n, 0.0f);
                std::fill(input_r, input_r + n, 0.0f);
                source[1] = input_r;
                if (!fx_bypass[front].load(std::memory_order_acquire)) {
                    Slot& s = fx[front];
                    front_ok = send(s, scratch, ne, n, beat0, source, 2) && receive(s, until, &front_ns);
                    if (front_ok) {
                        fx_answered[front].fetch_add(1, std::memory_order_relaxed);
                        store_max(fx_load[front], double(front_ns) * 1e-9 / (double(n) / sr));
                        for (int i = 0; i < n; ++i) read_stereo(s, i, &input[i], &input_r[i]);
                    }
                }
            }

            const bool sent_cur = cur.active() && send(cur, scratch, gets_notes(cur) ? ne : 0, n, beat0, source, 2);
            const bool sent_next = next.active() && send(next, scratch, gets_notes(next) ? ne : 0, n, beat0, source, 2);
            std::uint64_t ns_cur = 0, ns_next = 0;
            const bool got_cur = sent_cur && receive(cur, until, &ns_cur);
            const bool got_next = sent_next && receive(next, until, &ns_next);
            // The block counts as late when the helper that is heard did not answer.
            const bool heard = next.active() ? (got_cur || got_next) : got_cur;
            if (heard && got_cur && !next.active()) current_blocks.store(++cur_blocks, std::memory_order_relaxed);

            for (int i = 0; i < n; ++i) {
                float l = 0, r = 0;
                if (next.active()) {
                    // Equal-power crossfade; a side that did not answer is silent.
                    const double x = std::min(1.0, double(fade_done + i) / fade_total);
                    const float go = static_cast<float>(std::cos(x * 1.5707963267948966));
                    const float gn = static_cast<float>(std::sin(x * 1.5707963267948966));
                    float ol = 0, orr = 0, nl = 0, nr = 0;
                    if (got_cur) read_stereo(cur, i, &ol, &orr);
                    if (got_next) read_stereo(next, i, &nl, &nr);
                    l = go * ol + gn * nl;
                    r = go * orr + gn * nr;
                } else if (got_cur) {
                    read_stereo(cur, i, &l, &r);
                }
                mix[0][i] = l;
                mix[1][i] = r;
            }

            // The effects, in turn, within the same deadline. They are fed even when the plugin was late (with
            // silence), so their time runs on; a late effect silences the block.
            // A chain change waiting is taken at the end of this block, which fades out first.
            const std::uint32_t change = chain_request.load(std::memory_order_acquire);
            const bool changing = change != chain_seen;
            bool chain_ok = true;
            std::uint64_t chain_ns = front_ns;
            for (int k = 0; k < num_order && chain_ok; ++k) {
                const int e = order[k];
                if (fx_bypass[e].load(std::memory_order_acquire)) continue;
                Slot& s = fx[e];
                const float* stereo[2] = {mix[0], mix[1]};
                std::uint64_t ns = 0;
                if (!send(s, nullptr, 0, n, beat0, stereo, 2) || !receive(s, until, &ns)) {
                    chain_ok = false;
                    break;
                }
                fx_answered[e].fetch_add(1, std::memory_order_relaxed);
                store_max(fx_load[e], double(ns) * 1e-9 / (double(n) / sr));
                chain_ns += ns;
                for (int i = 0; i < n; ++i) read_stereo(s, i, &mix[0][i], &mix[1][i]);
            }
            if (changing) {
                const int f = std::min(n, chain_fade());
                for (int i = n - f; i < n; ++i) {
                    const float g = static_cast<float>(n - 1 - i) / static_cast<float>(f);
                    mix[0][i] *= g;
                    mix[1][i] *= g;
                }
            } else if (fade_in_left > 0) {
                const int f = chain_fade();
                const int m = std::min(n, fade_in_left);
                for (int i = 0; i < m; ++i) {
                    const float g = static_cast<float>(f - fade_in_left + i) / static_cast<float>(f);
                    mix[0][i] *= g;
                    mix[1][i] *= g;
                }
                fade_in_left -= m;
            }

            const bool on_time = heard && chain_ok && front_ok;
            if (on_time) {
                blocks.fetch_add(1, std::memory_order_relaxed);
                store_max(worst_load, double(std::max(ns_cur, ns_next) + chain_ns) * 1e-9 / (double(n) / sr));
            } else if (cur.active() || next.active()) {
                late.fetch_add(1, std::memory_order_relaxed);
            }
            for (int i = 0; i < n; ++i) {
                const float l = on_time ? mix[0][i] : 0.0f, r = on_time ? mix[1][i] : 0.0f;
                out[(at + i) * 2] = l;
                out[(at + i) * 2 + 1] = r;
                out_peak = std::max(out_peak, double(std::max(std::fabs(l), std::fabs(r))));
            }
            if (next.active()) {
                // A dead or silent old helper is no reason to keep fading.
                if (!cur.active()) fade_done = fade_total;
                fade_done += n;
                if (fade_done >= fade_total && got_next) end_swap();
                else if (fade_done >= fade_total * 4) end_swap();   // the new build is slow to answer: swap anyway
            }
            if (changing) apply_chain(change);
            sample_pos += n;
            at += n;
        }
        store_max(peak, out_peak);
        keep(out, frames);
    }
};

LiveHost::LiveHost() : impl_(std::make_unique<Impl>()) {}
LiveHost::~LiveHost() { stop(); }

bool LiveHost::start(const LiveOptions& o, LiveTarget first, const std::vector<LiveTarget>& slots,
                     const std::vector<int>& order, std::string* error, int front) {
    stop();
    auto& m = *impl_;
    m.o = o;
    m.o.block = std::clamp(o.block, 16, kMaxFrames);
    m.cur.reset(first);
    m.next.reset({});
    m.seq = Sequencer{};
    m.seq.pattern = o.pattern;
    m.seq.tempo = m.block_tempo = o.tempo;
    m.was_paused = m.paused_now = false;
    if (slots.size() > static_cast<size_t>(kSlots) || order.size() > slots.size()) {
        *error = "at most " + std::to_string(kMaxEffects) + " effects";
        return false;
    }
    m.front = m.req_front = front;
    m.num_order = 0;
    for (int e : order)
        if (e >= 0 && e < static_cast<int>(slots.size())) m.order[m.num_order++] = e;
    for (int e = 0; e < kSlots; ++e) {
        m.fx[e].reset(e < static_cast<int>(slots.size()) ? slots[static_cast<size_t>(e)] : LiveTarget{});
        m.fx_bypass[e].store(false);
        m.fx_answered[e].store(0);
        m.fx_load[e].store(0);
    }
    m.chain_seen = 0;
    m.fade_in_left = 0;
    m.chain_request.store(0);
    m.chain_done.store(0);
    m.freed.store(0);

    ma_backend null_backend[] = {ma_backend_null};
    if (ma_context_init(o.null_device ? null_backend : nullptr, o.null_device ? 1 : 0, nullptr, &m.context) !=
        MA_SUCCESS) {
        *error = "cannot start the audio system";
        return false;
    }
    m.context_ok = true;
    m.source_now.store(static_cast<int>(o.source));
    if (!m.open_device(o.source == Source::Live, static_cast<ma_uint32>(o.sample_rate))) {
        *error = o.source == Source::Live ? "cannot open the audio device with its input" : "cannot open the audio device";
        stop();
        return false;
    }
    m.sr = m.device.sampleRate;
    // Two seconds more than is ever asked for, so that what is being read is not being written over.
    m.kept = std::vector<std::atomic<float>>((kKeptSeconds + 2) * static_cast<std::size_t>(m.sr) * 2);
    m.kept_frames.store(0);
    if (ma_device_start(&m.device) != MA_SUCCESS) {
        *error = "cannot start the audio device";
        stop();
        return false;
    }
    return true;
}

void LiveHost::stop() {
    auto& m = *impl_;
    if (m.device_ok) ma_device_uninit(&m.device);
    if (m.context_ok) ma_context_uninit(&m.context);
    m.device_ok = m.context_ok = false;
    m.duplex = false;
    m.free_spent();   // the audio thread is gone
    delete m.pending_change.exchange(nullptr);
}

bool LiveHost::set_source(Source src, std::string* error) {
    auto& m = *impl_;
    const bool want_input = src == Source::Live;
    if (m.device_ok && m.duplex != want_input) {
        // The device is opened again, with or without its input; the callback is stopped meanwhile.
        const ma_uint32 rate = static_cast<ma_uint32>(m.sr);
        ma_device_uninit(&m.device);
        m.device_ok = false;
        bool ok = m.open_device(want_input, rate) && ma_device_start(&m.device) == MA_SUCCESS;
        if (!ok) {
            if (m.device_ok) ma_device_uninit(&m.device);
            m.device_ok = false;
            // Back as it was.
            if (!m.open_device(!want_input, rate) || ma_device_start(&m.device) != MA_SUCCESS) {
                if (error) *error = "the audio device stopped and could not be opened again";
                return false;
            }
            if (error) *error = want_input ? "the sound card's input can't be opened" : "the audio device can't be opened without its input";
            return false;
        }
    }
    m.source_now.store(static_cast<int>(src), std::memory_order_relaxed);
    m.o.source = src;
    return true;
}

Source LiveHost::source() const { return static_cast<Source>(impl_->source_now.load(std::memory_order_relaxed)); }

bool LiveHost::swap_to(LiveTarget next) {
    auto& m = *impl_;
    if (m.in_swap.load(std::memory_order_acquire)) return false;
    m.swap_target = next;
    m.in_swap.store(true, std::memory_order_release);
    m.swap_requested.store(true, std::memory_order_release);
    return true;
}

LiveTarget LiveHost::take_retired() {
    auto& m = *impl_;
    if (!m.retired_ready.load(std::memory_order_acquire)) return {};
    LiveTarget r = m.retired;
    m.retired = {};
    m.retired_ready.store(false, std::memory_order_release);
    return r;
}

void LiveHost::bypass_effect(int slot) { set_effect_bypass(slot, true); }

void LiveHost::set_effect_bypass(int slot, bool bypassed) {
    if (slot >= 0 && slot < kSlots) impl_->fx_bypass[slot].store(bypassed, std::memory_order_release);
}

std::uint64_t LiveHost::effect_answered(int slot) const {
    return (slot >= 0 && slot < kSlots) ? impl_->fx_answered[slot].load(std::memory_order_relaxed) : 0;
}

double LiveHost::take_effect_load(int slot) {
    return (slot >= 0 && slot < kSlots) ? take_double(impl_->fx_load[slot]) : 0.0;
}

bool LiveHost::set_chain(const std::vector<int>& order, const LiveTarget (&added)[kSlots], std::uint32_t freed,
                         int front) {
    auto& m = *impl_;
    if (!chain_applied() || order.size() > static_cast<size_t>(kSlots)) return false;
    m.req_count = 0;
    for (int e : order)
        if (e >= 0 && e < kSlots) m.req_order[m.req_count++] = e;
    for (int e = 0; e < kSlots; ++e) {
        m.req_added[e] = added[e];
        if (added[e].audio) {
            // The slot is not played until the change is taken, so its counters can be set here.
            m.fx_bypass[e].store(false);
            m.fx_answered[e].store(0);
            m.fx_load[e].store(0);
        }
    }
    m.req_freed = freed;
    m.req_front = front;
    m.chain_request.store(m.chain_request.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    return true;
}

bool LiveHost::chain_applied() const {
    return impl_->chain_request.load(std::memory_order_relaxed) ==
           impl_->chain_done.load(std::memory_order_acquire);
}

std::uint32_t LiveHost::take_freed() { return impl_->freed.exchange(0, std::memory_order_acq_rel); }

bool LiveHost::swapping() const { return impl_->in_swap.load(std::memory_order_acquire); }

int LiveHost::sample_rate() const { return static_cast<int>(impl_->sr); }

std::string LiveHost::device_name() const {
    return impl_->device_ok ? std::string(impl_->device.playback.name) : std::string();
}

void LiveHost::change_at_next_bar(const Pattern* pattern, double tempo) {
    impl_->free_spent();
    auto* c = new Impl::Change;
    if (pattern) c->pattern = *pattern;
    c->has_pattern = pattern != nullptr;
    c->tempo = tempo;
    // One the audio thread has not taken yet is replaced; a pattern it carried still counts unless this has its own.
    if (Impl::Change* old = impl_->pending_change.exchange(nullptr, std::memory_order_acq_rel)) {
        if (!c->has_pattern && old->has_pattern) {
            c->pattern = std::move(old->pattern);
            c->has_pattern = true;
        }
        if (c->tempo <= 0) c->tempo = old->tempo;
        delete old;
    }
    impl_->pending_change.store(c, std::memory_order_release);
}

void LiveHost::set_paused(bool paused) { impl_->pause.store(paused, std::memory_order_release); }
bool LiveHost::paused() const { return impl_->pause.load(std::memory_order_relaxed); }

void LiveHost::play_note(bool on, int key, float velocity) {
    auto& m = *impl_;
    const std::lock_guard<std::mutex> g(m.live_lock);
    const std::uint32_t at = m.live_in.load(std::memory_order_relaxed);
    if (at - m.live_out.load(std::memory_order_acquire) >= Impl::kLive) return;   // nobody is listening
    m.live_notes[at % Impl::kLive] = {0, on, key & 127, velocity};
    m.live_in.store(at + 1, std::memory_order_release);
}

std::vector<LiveHost::PlayedNote> LiveHost::played() const {
    std::vector<PlayedNote> out;
    for (const auto& p : impl_->played)
        if (const std::uint64_t v = p.load(std::memory_order_relaxed))
            out.push_back({v >> 32, int(v >> 8 & 127), float(v & 127) / 127.0f, (v >> 16 & 1) != 0});
    std::sort(out.begin(), out.end(), [](const PlayedNote& a, const PlayedNote& b) { return a.number < b.number; });
    return out;
}
std::vector<float> LiveHost::heard(double seconds) const {
    const auto& m = *impl_;
    const std::uint64_t to = m.kept_frames.load(std::memory_order_acquire), size = m.kept.size() / 2;
    if (size == 0) return {};
    const double most = std::clamp(seconds, 0.0, double(kKeptSeconds)) * double(m.sr);
    const std::uint64_t n = std::min(to, static_cast<std::uint64_t>(most));
    std::vector<float> out(static_cast<std::size_t>(n) * 2);
    for (std::uint64_t i = 0; i < n; ++i) {
        const std::size_t k = static_cast<std::size_t>((to - n + i) % size) * 2;
        out[std::size_t(i) * 2] = m.kept[k].load(std::memory_order_relaxed);
        out[std::size_t(i) * 2 + 1] = m.kept[k + 1].load(std::memory_order_relaxed);
    }
    return out;
}

double LiveHost::beats() const { return impl_->now_beats.load(std::memory_order_relaxed); }
double LiveHost::tempo() const { return impl_->now_tempo.load(std::memory_order_relaxed); }

std::uint64_t LiveHost::changes() const { return impl_->changes.load(std::memory_order_relaxed); }

LiveStats LiveHost::take_stats() {
    auto& m = *impl_;
    LiveStats s;
    s.blocks = m.blocks.load();
    s.late = m.late.load();
    s.swaps = m.swaps.load();
    s.current_blocks = m.current_blocks.load();
    s.worst_load = take_double(m.worst_load);
    s.peak = take_double(m.peak);
    return s;
}

}   // namespace hotload
