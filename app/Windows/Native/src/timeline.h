// Keeps a captured stream continuous. Endpoint loopback stops while nothing plays, and any device may skip frames under load;
// the receiver expects frame numbers that move with time, so the holes are filled with silence.
#pragma once
#include <algorithm>
#include <cstdint>

namespace ena {

class Timeline {
  public:
    static constexpr int64_t kJitter = 3'000'000; // device timestamps wander by up to 1.6 ms (measured on VB-CABLE)
    static constexpr int64_t kLimit = 500'000'000;

    explicit Timeline(double rate) : rate(rate) {}

    // Real frames that start at `time`. Returns how many silent frames belong before them, or -1 when the stream must start over.
    int before(int64_t time, int frames) {
        int missing = 0;
        if (end && (time - end > kLimit || end - time > kLimit)) return -1;
        if (end && time - end > kJitter) missing = int(double(time - end) * rate / 1e9);
        end = time + length(frames); return missing;
    }
    // No packet came. Returns how many silent frames may be sent by now without getting ahead of real audio that is still on its way.
    int idle(int64_t now, int64_t delay) {
        if (!end) { end = now - delay; return 0; }
        const int64_t gap = now - delay - end; if (gap <= 0) return 0;
        const int frames = int(double(std::min(gap, kLimit)) * rate / 1e9); end += length(frames); return frames;
    }
    int64_t written() const { return end; } // the time right after the last frame

  private:
    int64_t length(int frames) const { return int64_t(frames * 1e9 / rate); }
    const double rate;
    int64_t end = 0;
};

// Turns a device's position reports into the time each frame is heard. Drivers may report in coarse steps (10 ms on VB-CABLE), which
// only ever makes frames look later, so the earliest report of the last blocks counts. The result moves smoothly with the
// device's clock and jumps only when the device really skipped.
class HeardClock {
  public:
    // `start`: when frame 0 was heard, by one report made at `now`.
    void report(int64_t now, int64_t start) {
        if (now - turned > kWindow) { low[1] = turned ? low[0] : INT64_MAX; low[0] = INT64_MAX; turned = now; if (!began) began = now; }
        low[0] = std::min(low[0], start); const int64_t best = std::min(low[0], low[1]), off = best - zero;
        if (now - began < 4 * kWindow ? off < 0 || !known : off > kSkip || off < -kSkip) zero = best;
        else if (now - began >= 4 * kWindow) zero += off / 64;
        known = true;
    }
    explicit operator bool() const { return known; }
    int64_t of(uint64_t frame, double rate) const { return zero + int64_t(double(frame) * 1e9 / rate); }

  private:
    static constexpr int64_t kWindow = 30'000'000, kSkip = 4'000'000; // coarse steps seen once per block leave up to one block of doubt
    int64_t low[2] = {INT64_MAX, INT64_MAX}, turned = 0, began = 0, zero = 0;
    bool known = false;
};

} // namespace ena
