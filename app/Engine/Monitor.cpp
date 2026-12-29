#include "../../packages/core/src/playout.h"
#include "Engine.h"

// Same drift correction and sample rate conversion as network playback. One
// writer (the hidden 48 kHz input), one reader (the user's hardware clock).
struct LocalMonitor {
    ena::Playout player;
    uint64_t frame = 0;
    std::atomic<float> gain{1};
    float stereo[2 * ena::Playout::kBlock];
    explicit LocalMonitor(double rate) : player(48000, rate, {0.003, 0.030}) {}
};

LocalMonitor *monitorCreate(double rate) { return new LocalMonitor(rate); }
void monitorDestroy(LocalMonitor *m) { delete m; }
void monitorGain(LocalMonitor *m, float gain) { m->gain.store(gain, std::memory_order_relaxed); }

void monitorWrite(LocalMonitor *m, const AudioBufferList *in, int64_t now) {
    if (!in || !in->mNumberBuffers) return;
    const auto &b = in->mBuffers[0];
    if (!b.mData || b.mNumberChannels != 2) return;
    const unsigned n = b.mDataByteSize / 8;
    m->player.write(m->frame, static_cast<const float *>(b.mData), n, now);
    m->frame += n;
}

void monitorRead(LocalMonitor *m, AudioBufferList *out, int64_t now, int64_t heard) {
    if (!out || !out->mNumberBuffers) return;
    const auto &b = out->mBuffers[0];
    if (!b.mNumberChannels) return;
    const unsigned n = b.mDataByteSize / (4 * b.mNumberChannels);
    if (n > ena::Playout::kBlock) return;
    m->player.read(m->stereo, n, now, heard);
    const float gain = m->gain.load(std::memory_order_relaxed);
    unsigned channel = 0;
    for (unsigned i = 0; i < out->mNumberBuffers && channel < 2; ++i) {
        const auto &dst = out->mBuffers[i];
        if (!dst.mData || !dst.mNumberChannels || dst.mDataByteSize / (4 * dst.mNumberChannels) < n) return;
        for (unsigned c = 0; c < dst.mNumberChannels && channel < 2; ++c, ++channel)
            for (unsigned j = 0; j < n; ++j)
                static_cast<float *>(dst.mData)[j * dst.mNumberChannels + c] = m->stereo[2 * j + channel] * gain;
    }
}
