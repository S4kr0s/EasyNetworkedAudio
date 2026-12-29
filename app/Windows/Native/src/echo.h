// Takes our own playback out of what an output plays. The fast way to hear system audio (see Capture) hears everything on the
// output, so sound that came from another computer would go straight back to it.
//
// Windows adds up the streams of an output without touching them: subtracting our samples leaves exactly the others, once we
// know at which frame ours begin. The clocks of both streams tell that to within 2 ms (measured), and the rest comes from comparing.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace ena {

// What one playback has handed to Windows. Written by its audio thread, read by the one that captures.
class OwnSound {
  public:
    static constexpr uint64_t kFrames = 1 << 15; // 170 ms at 192 kHz; Windows holds less than 60
    void begin() { ends.store(UINT64_MAX, std::memory_order_relaxed); zero.store(INT64_MIN, std::memory_order_relaxed); gain.store(1, std::memory_order_relaxed); count.store(0, std::memory_order_relaxed); run.fetch_add(1, std::memory_order_release); }
    void write(const float *left, const float *right, int stride, int frames) { // null: silence
        const uint64_t at = count.load(std::memory_order_relaxed);
        for (int i = 0; i < frames; ++i) { const float x[2] = {left ? left[i * stride] : 0.f, right ? right[i * stride] : 0.f}; uint64_t bits; std::memcpy(&bits, x, 8); ring[(at + uint64_t(i)) % kFrames].store(bits, std::memory_order_relaxed); }
        count.store(at + uint64_t(frames), std::memory_order_release);
    }
    void heard(int64_t frameZero) { zero.store(frameZero, std::memory_order_relaxed); } // when frame 0 was heard, by the device's clock
    void finish(uint64_t unplayed) { ends.store(count.load(std::memory_order_relaxed) - unplayed, std::memory_order_release); } // what was still waiting is never mixed
    // Frames that are not there, before the first and after the last, are silent.
    void read(int64_t first, int frames, float *stereo) const {
        const int64_t end = int64_t(std::min(count.load(std::memory_order_acquire), ends.load(std::memory_order_acquire))), start = std::max<int64_t>(0, end - int64_t(kFrames) + 4096);
        for (int i = 0; i < frames; ++i) { const int64_t f = first + i; const uint64_t bits = f >= start && f < end ? ring[uint64_t(f) % kFrames].load(std::memory_order_relaxed) : 0; std::memcpy(stereo + 2 * i, &bits, 8); }
    }
    std::atomic<uint64_t> run{0}, count{0}, ends{UINT64_MAX};
    std::atomic<int64_t> zero{INT64_MIN};
    std::atomic<float> gain{1}; // the slider of this app in the Windows volume mixer

  private:
    std::vector<std::atomic<uint64_t>> ring = std::vector<std::atomic<uint64_t>>(kFrames);
};

// Removes one OwnSound from a captured stream. Lives on the capturing thread; nothing here allocates.
class Remover {
  public:
    static constexpr int kEarly = 64, kUsual = 128, kPlaces = 640, kBlock = 512; // places count from kEarly frames ahead of where the clocks put our sound; it sits 26 to 96 behind that (measured)

    struct Room { float ours[2 * (kBlock + kPlaces)] = {}, steps[2 * (kBlock + kPlaces)] = {}; }; // to work in; one for all removers of a thread

    explicit Remover(double rate) : rate(rate) {}

    // `heard`: when the first of these frames is heard. At most kBlock frames.
    void remove(const OwnSound &own, float *stereo, int frames, int64_t heard, Room &room) {
        const uint64_t run = own.run.load(std::memory_order_acquire); const int64_t zero = own.zero.load(std::memory_order_relaxed);
        if (run != seen) { seen = run; anchored = false; fresh(); } // a new stream; it most likely sits where the last one did
        if (!run || zero == INT64_MIN) return;
        const double expected = double(heard - zero) * rate / 1e9;
        if (!anchored || std::fabs(double(anchor) - expected) > kSlack) { anchor = std::llround(expected); anchored = true; fresh(); } // it began, or one of both skipped
        const int64_t first = anchor; anchor += frames;
        if (first > int64_t(own.count.load(std::memory_order_acquire)) + kPlaces || first + frames + kEarly < 0) return;
        float *ours = room.ours; own.read(first + kEarly - kPlaces, frames + kPlaces, ours); // at place p, captured frame i is ours[kPlaces - p + i]
        const float gain = own.gain.load(std::memory_order_relaxed); if (gain != 1) for (int i = 0; i < 2 * (frames + kPlaces); ++i) ours[i] *= gain;
        if (place < 0 || bad > 0 || checks < kEager || turn++ % 8 == 0) compare(stereo, frames, room);
        if (place < 0) return;
        const float *y = ours + 2 * (kPlaces - place); for (int i = 0; i < 2 * frames; ++i) stereo[i] -= y[i];
    }
    bool found() const { return place >= 0; }
    // Our sound should be plain to see but is not: something between the mixer and here changes it, such as an effect.
    bool hopeless() const { return bad > 0.5 * rate; }

  private:
    static constexpr double kSlack = 48; static constexpr int kEager = 100;
    void fresh() { std::fill(std::begin(score), std::end(score), 0.0); energy = heardEnergy = samples = bad = 0; checks = 0; }

    // Which place explains best what was heard? Steps from frame to frame are compared instead of the wave itself, which makes the peak sharp.
    void compare(const float *x, int frames, Room &room) {
        const float *ours = room.ours; ++checks; double e = 0, h = 0; float dx[2 * kBlock], *dy = room.steps;
        for (int c = 0; c < 2; ++c) dx[c] = 0;
        for (int i = 2; i < 2 * frames; ++i) { dx[i] = x[i] - x[i - 2]; h += double(dx[i]) * dx[i]; }
        for (int i = 2; i < 2 * (frames + kPlaces); ++i) dy[i] = ours[i] - ours[i - 2];
        const int middle = kPlaces - (place < 0 ? kUsual : place); for (int i = 2; i < 2 * frames; ++i) e += double(dy[2 * middle + i]) * dy[2 * middle + i];
        if (e < 1e-12 * frames) return; // we are silent
        for (int p = 1; p < kPlaces; ++p) {
            const float *y = dy + 2 * (kPlaces - p); float sum[8] = {}; int i = 2;
            for (; i + 8 <= 2 * frames; i += 8) for (int j = 0; j < 8; ++j) sum[j] += dx[i + j] * y[i + j];
            for (; i < 2 * frames; ++i) sum[0] += dx[i] * y[i];
            score[p] += double(sum[0]) + sum[1] + sum[2] + sum[3] + sum[4] + sum[5] + sum[6] + sum[7];
        }
        energy += e; heardEnergy += h; samples += 2 * frames;
        const int best = int(std::max_element(score + 1, score + kPlaces) - score);
        const auto noise = [&](int p) { return std::sqrt(std::max(heardEnergy - 2 * score[p] + energy, 0.0) * energy / samples); }; // how far the others may push a score by chance
        const double sure = 6 * noise(best); const bool plain = score[best] > 0.7 * energy && score[best] > sure;
        if (plain && place < 0) place = best;
        else if (plain && best != place && score[best] - score[place] > sure * 0.7 + 1e-6 * energy) place = best;
        // The same sum tells when it cannot work: strong enough to be seen, yet not seen, or louder or quieter than what we played.
        const bool visible = energy > 12 * std::sqrt(heardEnergy * energy / samples), changed = plain && std::fabs(score[best] - energy) > 0.1 * energy + sure;
        if ((visible && score[best] < 0.7 * energy) || changed) bad += frames; else if (plain) bad = 0;
        if (samples > 4 * rate) { for (double &s : score) s *= 0.5; energy *= 0.5; heardEnergy *= 0.5; samples *= 0.5; }
    }

    double rate; uint64_t seen = 0; int64_t anchor = 0; bool anchored = false; int place = -1, checks = 0, turn = 0;
    double score[kPlaces] = {}, energy = 0, heardEnergy = 0, samples = 0, bad = 0;
};

// Outputs without a volume control of their own hand over the sound after Windows has turned it down, so we turn it up again. What
// comes now may have been mixed a moment ago, and Windows tells late: when in doubt it stays too quiet, never too loud.
class Slider {
  public:
    explicit Slider(float level) { set(level, INT64_MIN / 2); }
    void set(float level, int64_t now) { // one thread at a time
        const unsigned n = count.load(std::memory_order_relaxed); auto &e = past[n % kPast]; e.since.store(now, std::memory_order_relaxed); e.level.store(level, std::memory_order_relaxed); count.store(n + 1, std::memory_order_release);
    }
    // What to multiply a block with. `peak`: its loudest sample.
    float undo(float peak, int64_t now) const {
        float loudest = 1e-4f; const unsigned n = count.load(std::memory_order_acquire);
        for (unsigned i = 1; i <= std::min(n, kPast - 1); ++i) { const auto &e = past[(n - i) % kPast]; loudest = std::max(loudest, e.level.load(std::memory_order_relaxed)); if (now - e.since.load(std::memory_order_relaxed) > kHold) break; }
        return peak > 1.2f * loudest ? 1 : 1 / loudest; // Windows limits to full level before the volume: louder than that means it was turned up just now
    }

  private:
    static constexpr unsigned kPast = 16; static constexpr int64_t kHold = 50'000'000; // the longest way from the mixer to us is 20 ms
    struct Entry { std::atomic<int64_t> since{0}; std::atomic<float> level{1}; };
    Entry past[kPast]; std::atomic<unsigned> count{0};
};

} // namespace ena
