#include "live.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "miniaudio.h"

namespace hotload {

bool parse_source(const std::string& s, Source* out) {
    if (s == "silence") *out = Source::Silence;
    else if (s == "sine") *out = Source::Sine;
    else if (s == "noise") *out = Source::Noise;
    else if (s == "pulse") *out = Source::Pulse;
    else return false;
    return true;
}

const char* source_name(Source s) {
    switch (s) {
        case Source::Silence: return "silence";
        case Source::Sine: return "sine";
        case Source::Noise: return "noise";
        case Source::Pulse: return "pulse";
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
    bool context_ok = false, device_ok = false;
    double sr = 48000;

    // Audio thread state.
    Slot cur, next;
    Slot fx[kMaxEffects];
    int num_fx = 0;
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
    std::atomic<bool> fx_bypass[kMaxEffects] = {};
    std::atomic<std::uint64_t> fx_answered[kMaxEffects] = {};

    static void callback(ma_device* d, void* out, const void*, ma_uint32 frames) {
        static_cast<Impl*>(d->pUserData)->process(static_cast<float*>(out), static_cast<int>(frames));
    }

    float input_sample(std::int64_t pos) {
        const double frames_per_beat = sr * 60.0 / block_tempo;
        switch (o.source) {
            case Source::Silence: return 0.0f;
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
        b->playing = 1;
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

    void begin_swap() {
        next.reset(swap_target);
        // The new build plays the notes being held now, so a held chord carries on through the swap.
        for (int k = 0; k < 128; ++k)
            if (seq.held[k] > 0) next.add_pending({0, 1, std::uint8_t(k), 0, 0, seq.held[k]});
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

    void process(float* out, int frames) {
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
        float input[kMaxFrames];
        float mix[2][kMaxFrames];

        for (int at = 0; at < frames;) {
            const int n = std::min(o.block, frames - at);
            const double beat0 = seq.beats;
            block_tempo = seq.tempo;
            Change* change = nullptr;
            int bar = -1;
            if (pending_change.load(std::memory_order_relaxed) && (bar = seq.next_bar(n, sr)) >= 0)
                change = pending_change.exchange(nullptr, std::memory_order_acq_rel);
            const int ne = change ? seq.advance(n, sr, scratch, kMaxEvents, bar,
                                                change->has_pattern ? &change->pattern : nullptr, change->tempo)
                                  : seq.advance(n, sr, scratch, kMaxEvents);
            if (change) {
                changes.fetch_add(1, std::memory_order_relaxed);
                for (auto& s : spent) {
                    Change* empty = nullptr;
                    if (s.compare_exchange_strong(empty, change, std::memory_order_acq_rel)) break;
                }
            }
            for (int i = 0; i < n; ++i) input[i] = input_sample(sample_pos + i);
            const float* source[1] = {input};

            const bool sent_cur = cur.active() && send(cur, scratch, ne, n, beat0, source, 1);
            const bool sent_next = next.active() && send(next, scratch, ne, n, beat0, source, 1);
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
            bool chain_ok = true;
            std::uint64_t chain_ns = 0;
            for (int e = 0; e < num_fx && chain_ok; ++e) {
                if (fx_bypass[e].load(std::memory_order_acquire)) continue;
                Slot& s = fx[e];
                const float* stereo[2] = {mix[0], mix[1]};
                std::uint64_t ns = 0;
                if (!send(s, nullptr, 0, n, beat0, stereo, 2) || !receive(s, until, &ns)) {
                    chain_ok = false;
                    break;
                }
                fx_answered[e].fetch_add(1, std::memory_order_relaxed);
                chain_ns += ns;
                for (int i = 0; i < n; ++i) read_stereo(s, i, &mix[0][i], &mix[1][i]);
            }

            const bool on_time = heard && chain_ok;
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
            sample_pos += n;
            at += n;
        }
        store_max(peak, out_peak);
    }
};

LiveHost::LiveHost() : impl_(std::make_unique<Impl>()) {}
LiveHost::~LiveHost() { stop(); }

bool LiveHost::start(const LiveOptions& o, LiveTarget first, const std::vector<LiveTarget>& chain,
                     std::string* error) {
    stop();
    auto& m = *impl_;
    m.o = o;
    m.o.block = std::clamp(o.block, 16, kMaxFrames);
    m.cur.reset(first);
    m.next.reset({});
    m.seq = Sequencer{};
    m.seq.pattern = o.pattern;
    m.seq.tempo = m.block_tempo = o.tempo;
    if (chain.size() > static_cast<size_t>(kMaxEffects)) {
        *error = "at most " + std::to_string(kMaxEffects) + " effects";
        return false;
    }
    m.num_fx = static_cast<int>(chain.size());
    for (int e = 0; e < kMaxEffects; ++e) {
        m.fx[e].reset(e < m.num_fx ? chain[static_cast<size_t>(e)] : LiveTarget{});
        m.fx_bypass[e].store(false);
        m.fx_answered[e].store(0);
    }

    ma_backend null_backend[] = {ma_backend_null};
    if (ma_context_init(o.null_device ? null_backend : nullptr, o.null_device ? 1 : 0, nullptr, &m.context) !=
        MA_SUCCESS) {
        *error = "cannot start the audio system";
        return false;
    }
    m.context_ok = true;
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    cfg.sampleRate = static_cast<ma_uint32>(o.sample_rate);
    cfg.periodSizeInFrames = static_cast<ma_uint32>(m.o.block);
    cfg.dataCallback = &Impl::callback;
    cfg.pUserData = &m;
    cfg.noPreSilencedOutputBuffer = MA_TRUE;
    if (ma_device_init(&m.context, &cfg, &m.device) != MA_SUCCESS) {
        *error = "cannot open the audio device";
        stop();
        return false;
    }
    m.device_ok = true;
    m.sr = m.device.sampleRate;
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
    m.free_spent();   // the audio thread is gone
    delete m.pending_change.exchange(nullptr);
}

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

void LiveHost::bypass_effect(int i) {
    if (i >= 0 && i < kMaxEffects) impl_->fx_bypass[i].store(true, std::memory_order_release);
}

std::uint64_t LiveHost::effect_answered(int i) const {
    return (i >= 0 && i < kMaxEffects) ? impl_->fx_answered[i].load(std::memory_order_relaxed) : 0;
}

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
