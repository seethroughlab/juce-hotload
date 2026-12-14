#include "live.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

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

}   // namespace

struct LiveHost::Impl {
    LiveOptions o;
    SharedAudio* audio = nullptr;
    ma_context context{};
    ma_device device{};
    bool context_ok = false, device_ok = false;
    double sr = 48000;

    // Audio thread state.
    std::int64_t sample_pos = 0;
    std::uint32_t sent = 0;          // the last request number written
    std::uint32_t noise = 12345;
    ScheduledEvent scratch[kMaxEvents];
    ShmEvent pending[kMaxEvents];    // events of skipped blocks, delivered with the next block
    int num_pending = 0;
    bool timing_set = false;

    std::atomic<std::uint64_t> blocks{0}, late{0}, worst_load{0}, peak{0};

    static void callback(ma_device* d, void* out, const void*, ma_uint32 frames) {
        static_cast<Impl*>(d->pUserData)->process(static_cast<float*>(out), static_cast<int>(frames));
    }

    void fill_input(ShmBlock* b, int frames) {
        const double frames_per_beat = sr * 60.0 / o.tempo;
        for (int i = 0; i < frames; ++i) {
            const std::int64_t pos = sample_pos + i;
            float v = 0;
            switch (o.source) {
                case Source::Silence: break;
                case Source::Sine: v = 0.25f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 220.0 * double(pos) / sr)); break;
                case Source::Noise:
                    noise = noise * 1664525u + 1013904223u;
                    v = 0.2f * (static_cast<float>(noise >> 8) / 8388608.0f - 1.0f);
                    break;
                case Source::Pulse: {
                    // A short click on every beat.
                    const double into = std::fmod(double(pos), frames_per_beat);
                    v = into < 32 ? 0.8f * static_cast<float>(1.0 - into / 32.0) : 0.0f;
                    break;
                }
            }
            for (int c = 0; c < o.inputs; ++c) b->in[c][i] = v;
        }
    }

    void process(float* out, int frames) {
        if (!timing_set) {
            make_audio_thread(double(frames) / sr);
            timing_set = true;
        }
        std::fill(out, out + frames * 2, 0.0f);
        ShmBlock* b = audio->block();
        const auto start = std::chrono::steady_clock::now();
        const auto budget = std::chrono::nanoseconds(static_cast<std::int64_t>(o.deadline * 1e9 * frames / sr));
        const double frames_per_beat = sr * 60.0 / o.tempo;
        double out_peak = 0;

        for (int at = 0; at < frames;) {
            const int n = std::min(o.block, frames - at);
            const double beat0 = double(sample_pos) / frames_per_beat;
            const int ne = schedule(o.pattern, sample_pos, n, sr, o.tempo, scratch, kMaxEvents);

            if (b->done.load(std::memory_order_acquire) != sent) {
                // Still busy with a block that missed its deadline: skip this one, keep its notes for the next.
                for (int i = 0; i < ne && num_pending < kMaxEvents; ++i)
                    pending[num_pending++] = {0, std::uint8_t(scratch[i].on), std::uint8_t(scratch[i].key), 0, 0,
                                              scratch[i].velocity};
                late.fetch_add(1, std::memory_order_relaxed);
            } else {
                int count = 0;
                for (int i = 0; i < num_pending; ++i) b->events[count++] = pending[i];
                num_pending = 0;
                for (int i = 0; i < ne && count < kMaxEvents; ++i)
                    b->events[count++] = {std::uint32_t(scratch[i].frame), std::uint8_t(scratch[i].on),
                                          std::uint8_t(scratch[i].key), 0, 0, scratch[i].velocity};
                b->num_events = static_cast<std::uint32_t>(count);
                b->frames = static_cast<std::uint32_t>(n);
                b->playing = 1;
                b->tempo = o.tempo;
                b->beats = beat0;
                b->sample_pos = sample_pos;
                fill_input(b, n);
                const std::uint32_t seen = sent;
                sent = sent + 1;
                b->request.store(sent, std::memory_order_release);
                audio->ring_helper();

                const auto elapsed = std::chrono::steady_clock::now() - start;
                const auto left = budget > elapsed ? budget - elapsed : std::chrono::nanoseconds(1000);
                if (audio->wait_app_side(seen, static_cast<std::uint64_t>(left.count())) &&
                    b->done.load(std::memory_order_acquire) == sent) {
                    const int outs = static_cast<int>(b->outputs);
                    for (int i = 0; i < n; ++i) {
                        const float l = outs > 0 ? b->out[0][i] : 0.0f;
                        const float r = outs > 1 ? b->out[1][i] : l;
                        out[(at + i) * 2] = l;
                        out[(at + i) * 2 + 1] = r;
                        out_peak = std::max(out_peak, double(std::max(std::fabs(l), std::fabs(r))));
                    }
                    blocks.fetch_add(1, std::memory_order_relaxed);
                    store_max(worst_load, double(b->process_ns) * 1e-9 / (double(n) / sr));
                } else {
                    late.fetch_add(1, std::memory_order_relaxed);
                }
            }
            sample_pos += n;
            at += n;
        }
        store_max(peak, out_peak);
    }
};

LiveHost::LiveHost() : impl_(std::make_unique<Impl>()) {}
LiveHost::~LiveHost() { stop(); }

bool LiveHost::start(const LiveOptions& o, SharedAudio* audio, std::string* error) {
    stop();
    auto& m = *impl_;
    m.o = o;
    m.o.block = std::clamp(o.block, 16, kMaxFrames);
    m.audio = audio;
    m.sent = audio->block()->request.load();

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
}

int LiveHost::sample_rate() const { return static_cast<int>(impl_->sr); }

std::string LiveHost::device_name() const {
    return impl_->device_ok ? std::string(impl_->device.playback.name) : std::string();
}

LiveStats LiveHost::take_stats() {
    auto& m = *impl_;
    LiveStats s;
    s.blocks = m.blocks.load();
    s.late = m.late.load();
    s.worst_load = take_double(m.worst_load);
    s.peak = take_double(m.peak);
    return s;
}

}   // namespace hotload
