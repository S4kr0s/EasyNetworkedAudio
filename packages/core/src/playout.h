// Turns packets that arrive with network jitter, on another computer's audio clock, into a steady stream for this device.
//
// Classic jitter buffers steer the average fill level. This one compares two times on this computer's clock:
//   lateness  how long after its nominal time each packet really arrived (the worst of the last few seconds counts, see `forgive`)
//   patience  how long after its nominal time a frame is really needed by the device
// and keeps patience just above lateness, so audio never waits longer than the network makes it. Both are independent of
// how packets and device blocks happen to line up, which drifts all the time and would show up as noise in a fill level.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace ena {

struct PlayoutPolicy {
    double floor;    // smallest safety margin, seconds
    double ceiling;  // largest margin it may grow to after dropouts
    int forgive = 0; // stalls in the last seconds that cost one gap each instead of more latency for everything after them
};

class Playout {
  public:
    static constexpr int kTaps = 48, kHalf = kTaps / 2, kPhases = 256;
    static constexpr unsigned kBlock = 4096; // the most frames one read() may ask for

    Playout(double sourceRate, double deviceRate, PlayoutPolicy policy);

    // Network thread. Frames may come twice, late or out of order. `arrived`: now, or 0 for the repeated copy of older frames.
    void write(uint64_t first, const float *stereo, unsigned frames, int64_t arrived);
    // `captured` is the capture time of `frame` on this computer's clock.
    void setCapture(uint64_t frame, int64_t captured) { captureZero.store(double(captured) - double(frame) * 1e9 / sourceRate, std::memory_order_relaxed); }

    // Audio thread. Fills interleaved stereo; `asked` is now, `heard` is when the first frame will be audible.
    void read(float *stereo, unsigned frames, int64_t asked, int64_t heard);

    const double sourceRate, deviceRate;
    std::atomic<uint64_t> gaps{0}, repaired{0};
    std::atomic<double> latencyMs{0}, marginMs{0}, driftPpm{0};
    std::atomic<bool> playing{false};

  private:
    using Table = std::vector<float>; // (kPhases + 1) * kTaps
    static std::shared_ptr<const Table> filter(double cutoff);
    void produce(float *out, unsigned frames);
    void render(double from, double increment, float *out, unsigned frames);
    bool take(uint64_t frame, uint64_t &bits) const;
    void fetch(int64_t first, int count);
    void steer(double patience, unsigned frames, double room);
    double match(double at, double least, double most, double &likeness);
    void stretch(double missing, unsigned frames, double available);

    // Shared: one writer (network), one reader (audio). `stamp` is frame + 1 once `bits` holds that frame.
    struct Slot { std::atomic<uint64_t> bits{0}, stamp{0}; };
    std::vector<Slot> ring; const unsigned mask, half; // a power of two that holds the longest wait and the largest block twice, and half of it
    std::atomic<uint64_t> begin{UINT64_MAX}, end{0};
    std::atomic<double> captureZero{0}, arrivalZero{0}, lateness{0}, recent{0};
    static constexpr int kSpans = 8; struct Span { double worst = -1e9, best = 1e9; }; Span spans[kSpans]; int span = 0, resumed = -1; int64_t spanStart = 0, lastArrival = 0; // network thread only

    // Audio thread only.
    const PlayoutPolicy policy;
    const double step;
    std::shared_ptr<const Table> table;
    std::vector<float> scratch, spare, wave;
    double position = 0, margin, correction = 0, integral = 0;
    double windowLow = 0, windowTime = 0, starvedTime = 0, settled = 0, latency = 0;
    double lastTarget = 0, chosen = 0, slowed = 0; // see steer()
    double promised = 0;                 // how late a packet could be before the last dropout
    double fadePosition = 0;             // where the outgoing copy of a splice reads
    double stalledEnd = -1;              // the stream stopped here; wait for it to move on
    double timeline = 0, offset = 0, stepTime = 0, watched = 0; // when the next block should be heard, and for how long the device has been off by `offset`; how long we know it
    double stretched = 0, dryEnd = 0;    // seconds of sound played twice lately; where the stream ended when it last ran dry
    unsigned fadeLeft = 0, rampIn = 0, stepLeft = 0; int tries = 0;
    float last[2] = {0, 0}, step0[2] = {0, 0}; // `step0` fades out: what a jump back would have clicked by
    bool dried = false, jumped = true, running = false, starved = false, lossOpen = false;
};

} // namespace ena
