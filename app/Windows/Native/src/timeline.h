// Keeps a captured stream continuous. Endpoint loopback stops while nothing plays, and any device may skip frames under load;
// the receiver expects frame numbers that move with time, so the holes are filled with silence.
#pragma once
#include <algorithm>
#include <cmath>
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
    // `start`: when frame 0 was heard, by one report made at `now`. True when the device ran dry since the last ones and played nothing for a block.
    bool report(int64_t now, int64_t start, int64_t block = INT64_MAX) {
        if (now - turned > kWindow) { low[1] = turned ? low[0] : INT64_MAX; low[0] = INT64_MAX; turned = now; if (!began) began = now; }
        low[0] = std::min(low[0], start); const int64_t best = std::min(low[0], low[1]), off = best - zero;
        const bool settled = now - began >= 4 * kWindow, dry = known && off > std::min(kSkip, block / 4 * 3);
        if (dry || !known || off < (settled ? -kSkip : 0)) zero = best;
        else if (settled) zero += off / 64;
        known = true; return dry && settled; // while a stream starts, the device may take its time
    }
    explicit operator bool() const { return known; }
    int64_t of(uint64_t frame, double rate) const { return zero + int64_t(double(frame) * 1e9 / rate); }

  private:
    static constexpr int64_t kWindow = 30'000'000, kSkip = 4'000'000; // coarse steps seen once per block leave up to one block of doubt
    int64_t low[2] = {INT64_MAX, INT64_MAX}, turned = 0, began = 0, zero = 0;
    bool known = false;
};

// When to hand a block to the device. Windows asks for the next one as soon as it has taken the last, but takes it only one block
// later (measured: 0.5 to 1 ms before it asks again). What we hand over right away waits all that time for nothing, 7 of 10 ms on
// Realtek's driver. So we wait, and keep only `spare` in hand, or more on a computer that wakes us late.
class Handover {
  public:
    Handover(int64_t block, int64_t spare) : block(block), least(spare), most(std::max(spare, 2 * block)) {}

    // Windows asked at `now`. Returns when to write; that may be in the past.
    int64_t asked(int64_t now) {
        due = due && now > due + block && now < due + 4 * block ? due + block + block / 2000 : now; // it may ask late, never early
        return plan = due + std::max<int64_t>(block - spare(), 0);
    }
    // We really wrote at `now`.
    void wrote(int64_t now) {
        if (now - turned > kMemory) { worst[1] = turned ? worst[0] : 0; worst[0] = 0; turned = now; }
        worst[0] = std::max(worst[0], now - plan); if (now - plan > kRest) heldUp = now;
    }
    // A block came too late at about `now`. If we were not held up, or it keeps happening, this device takes blocks earlier than others.
    // Steam's virtual microphone wakes us unevenly, which looks like being held up, and takes two blocks at once several times a second.
    void missed(int64_t now) {
        if (now - counted > 5'000'000'000) { counted = now; misses = 0; }
        if (now - heldUp > 200'000'000 || ++misses > 15) least = std::min(spare() + kStep, most);
    }
    int64_t spare() const { return std::clamp(std::max(worst[0], worst[1]) + kRest, least, most); } // from writing to the next request
    int64_t cushion() const { return std::max<int64_t>(spare() - block, 0); }                       // to keep in the device beyond one block

  private:
    static constexpr int64_t kRest = 800'000, kStep = 750'000, kMemory = 60'000'000'000;
    const int64_t block; int64_t least; const int64_t most;
    int misses = 0; int64_t due = 0, plan = 0, turned = 0, heldUp = 0, counted = 0, worst[2] = {0, 0};
};

// Single samples near full level with nothing like them on either side: no sound, but a mark that a driver put in.
inline int loneSpikes(const float *x, int frames, int channels) {
    int found = 0;
    for (int i = 1; i + 1 < frames; ++i) { const float here = x[i * channels]; if (std::fabs(here) > 0.9f && std::fabs(here - x[(i - 1) * channels]) > 0.7f && std::fabs(here - x[(i + 1) * channels]) > 0.7f) ++found; }
    return found;
}

} // namespace ena
