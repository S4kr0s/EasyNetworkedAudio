#include "playout.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>

namespace ena {
namespace {
constexpr unsigned kChunk = 128;
constexpr unsigned kSplice = 240;                    // frames of crossfade when latency is cut in one step
constexpr unsigned kRamp = 48;                       // frames of fade around a dropout
constexpr int64_t kSpan = 1'000'000'000;               // lateness remembers kSpans of these
constexpr double kSkip = 0.0015;                     // seconds; smaller steps in the device's time are noise
constexpr double kSkipHolds = 0.01;                  // seconds a larger one must last, and
constexpr double kSkipBlocks = 8;                    // blocks
constexpr int64_t kPause = 50'000'000;                // after this long without a packet the sender may have stopped its clock
constexpr double kLook = 0.005, kReach = 0.02;        // seconds: how much of the wave is compared, how far around a jump may land
constexpr double kAlike = 0.9;                       // jumps that sound as if nothing had happened
constexpr int kTries = 8;                            // windows to wait for one; noise and beats may have none, then the most alike near the full way has to do
constexpr double kStretch = 0.045;                   // seconds of sound that may be played twice before it gets quiet instead
constexpr double kGather = 0.03;                     // seconds of packets to look at before the first sound
constexpr double kWindow = 0.25;                     // seconds between corrections
constexpr double kProportional = 0.15, kIntegral = 0.01, kMaxCorrection = 800e-6, kMaxDrift = 400e-6, kSettle = 12;

// Twice the longest wait and the largest device block.
unsigned ringSize(double rate, double step, const PlayoutPolicy &p) { return std::bit_ceil(std::max(1u << 15, unsigned(2 * ((2 * p.ceiling + 0.03) * rate + Playout::kBlock * step)))); }
double besselI0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 40 && term > 1e-16 * sum; ++k) { term *= 0.25 * x * x / (double(k) * k); sum += term; }
    return sum;
}
} // namespace

std::shared_ptr<const Playout::Table> Playout::filter(double cutoff) {
    static std::mutex lock; static std::map<double, std::weak_ptr<const Table>> cache;
    std::lock_guard hold(lock);
    if (auto known = cache[cutoff].lock()) return known;
    std::erase_if(cache, [](auto &c) { return c.second.expired(); });
    auto t = std::make_shared<Table>(size_t(kPhases + 1) * kTaps);
    const double beta = 7.5, scale = 1 / besselI0(beta), pi = 3.14159265358979323846;
    for (int phase = 0; phase <= kPhases; ++phase) {
        double sum = 0; float *row = t->data() + phase * kTaps;
        for (int k = 0; k < kTaps; ++k) {
            const double x = k - (kHalf - 1) - double(phase) / kPhases, u = x / kHalf;
            const double window = std::fabs(u) < 1 ? besselI0(beta * std::sqrt(1 - u * u)) * scale : 0;
            const double v = window * (x == 0 ? cutoff : std::sin(pi * x * cutoff) / (pi * x));
            row[k] = float(v); sum += v;
        }
        for (int k = 0; k < kTaps; ++k) row[k] = float(row[k] / sum);
    }
    cache[cutoff] = t;
    return t;
}

Playout::Playout(double source, double device, PlayoutPolicy p)
    : sourceRate(source), deviceRate(device), ring(ringSize(source, source / device, p)), mask(unsigned(ring.size()) - 1), half(unsigned(ring.size()) / 2), policy(p), step(source / device), table(filter(source > device ? 0.95 * device / source : 1.0)), margin(p.floor) {
    scratch.resize(size_t((kChunk * step * 1.01 + kTaps + 4)) * 2); spare.resize(kChunk * 2); wave.resize(2 * (size_t((2 * kLook + kReach) * source) + 64));
    marginMs = margin * 1000;
}

void Playout::write(uint64_t first, const float *stereo, unsigned frames, int64_t arrived) {
    const bool repeated = arrived == 0;
    const uint64_t newest = end.load(std::memory_order_relaxed);
    if (first + frames + half < newest) return;
    unsigned fresh = 0;
    for (unsigned i = 0; i < frames; ++i) {
        const uint64_t frame = first + i; Slot &slot = ring[frame & mask];
        if (slot.stamp.load(std::memory_order_relaxed) >= frame + 1) continue;
        uint64_t bits; std::memcpy(&bits, stereo + 2 * i, 8);
        slot.stamp.store(0, std::memory_order_relaxed); std::atomic_thread_fence(std::memory_order_release);
        slot.bits.store(bits, std::memory_order_relaxed); slot.stamp.store(frame + 1, std::memory_order_release); ++fresh;
    }
    if (first < begin.load(std::memory_order_relaxed)) { if (begin.load(std::memory_order_relaxed) == UINT64_MAX || !repeated) begin.store(first, std::memory_order_release); }
    if (first + frames > newest) end.store(first + frames, std::memory_order_release);
    else if (repeated && fresh) repaired.fetch_add(fresh, std::memory_order_relaxed);
    if (repeated || !fresh) return;
    double zero = arrivalZero.load(std::memory_order_relaxed); const double nominal = double(first) * 1e9 / sourceRate;
    if (zero == 0) { zero = double(arrived) - nominal; spanStart = arrived; arrivalZero.store(zero, std::memory_order_release); }
    double late = (double(arrived) - zero - nominal) / 1e9;
    // After a pause of the sender everything counts from the new packets: its clock for frames stood still.
    const bool paused = lastArrival && arrived - lastArrival > kPause; lastArrival = arrived;
    if (paused || arrived - spanStart > kSpan) { if (paused) resumed = (span + 1) % kSpans; else resumed = -1; span = (span + 1) % kSpans; spans[span] = {}; spanStart = arrived; }
    Span &here = spans[span]; const Span &before = spans[(span + kSpans - 1) % kSpans]; here.best = std::min(here.best, late);
    // Each second counts relative to its own fastest packet, so the drift between both clocks does not add up while it is remembered.
    const double base = resumed == span ? here.best : std::min(here.best, before.best), last = std::min(policy.ceiling, before.worst - (resumed == span ? before.best : std::min(before.best, base)));
    here.worst = std::max(here.worst, std::min(late, base + policy.ceiling)); // a longer stall is not worth waiting for
    double extra[kSpans]; for (int i = 0; i < kSpans; ++i) extra[i] = std::min(policy.ceiling, i == span ? here.worst - base : spans[i].worst - spans[i].best);
    recent.store(base + std::max(extra[span], last), std::memory_order_release);
    std::nth_element(extra, extra + policy.forgive, extra + kSpans, std::greater<>());
    lateness.store(base + std::max(0.0, extra[policy.forgive]), std::memory_order_release);
}

// One frame, unless it is lost or the network thread replaces it at this moment.
bool Playout::take(uint64_t frame, uint64_t &bits) const {
    const Slot &slot = ring[frame & mask]; if (slot.stamp.load(std::memory_order_acquire) != frame + 1) return false;
    bits = slot.bits.load(std::memory_order_relaxed); std::atomic_thread_fence(std::memory_order_acquire); return slot.stamp.load(std::memory_order_relaxed) == frame + 1;
}

// Copies source frames into `scratch`. Lost frames become a straight line between their neighbours: no click.
void Playout::fetch(int64_t first, int count) {
    float *x = scratch.data(); int hole = -1; bool lost = false; const int64_t start = int64_t(begin.load(std::memory_order_acquire));
    float before[2] = {0, 0};
    for (int i = 0; i < count; ++i) {
        const int64_t frame = first + i; bool valid = false;
        if (uint64_t bits; frame >= 0 && take(uint64_t(frame), bits)) { std::memcpy(x + 2 * i, &bits, 8); valid = true; }
        if (valid) {
            if (hole >= 0) {
                const float n = float(i - hole + 1);
                for (int j = hole; j < i; ++j) for (int c = 0; c < 2; ++c) x[2 * j + c] = before[c] + (x[2 * i + c] - before[c]) * float(j - hole + 1) / n;
                hole = -1;
            }
            before[0] = x[2 * i]; before[1] = x[2 * i + 1];
        } else { if (hole < 0) hole = i; if (frame >= start) lost = true; }
    }
    if (hole >= 0) for (int j = hole; j < count; ++j) { const float k = 1.f - float(std::min(j - hole + 1, int(kRamp))) / float(kRamp); x[2 * j] = before[0] * k; x[2 * j + 1] = before[1] * k; }
    if (lost && !lossOpen) gaps.fetch_add(1, std::memory_order_relaxed);
    lossOpen = lost;
}

void Playout::render(double from, double increment, float *out, unsigned frames) {
    const int64_t base = int64_t(std::floor(from)) - (kHalf - 1), final = int64_t(std::floor(from + (frames - 1) * increment)) + kHalf;
    fetch(base, int(final - base + 1));
    for (unsigned i = 0; i < frames; ++i) {
        const double at = from + i * increment, whole = std::floor(at), scaled = (at - whole) * kPhases; const int phase = std::min(int(scaled), kPhases - 1);
        const float mix = float(scaled - phase), *h0 = table->data() + phase * kTaps, *h1 = h0 + kTaps, *x = scratch.data() + 2 * (int64_t(whole) - (kHalf - 1) - base);
        float l[4] = {}, r[4] = {};
        for (int k = 0; k < kTaps; k += 4) for (int j = 0; j < 4; ++j) { const float h = h0[k + j] + mix * (h1[k + j] - h0[k + j]); l[j] += h * x[2 * (k + j)]; r[j] += h * x[2 * (k + j) + 1]; }
        out[2 * i] = l[0] + l[1] + l[2] + l[3]; out[2 * i + 1] = r[0] + r[1] + r[2] + r[3];
    }
}

// Finds the jump from `at`, between `least` and `most` frames, after which the wave goes on as before: the sound just before both places is the most alike. Of equal ones the last, which keeps the delay short.
double Playout::match(double at, double least, double most, double &likeness) {
    const int stride = std::max(1, int(std::lround(sourceRate / 48000))), look = int(kLook * sourceRate) / stride & ~7, places = int(std::min(most - least, kReach * sourceRate)) / stride + 1;
    const int64_t here = int64_t(std::floor(at)), from = here + int64_t(std::ceil(least));
    // Left and right one after the other, compared each with itself: a sum of both would be blind for what cancels out in it.
    auto load = [&](float *l, float *r, int64_t first, int count) {
        for (int i = 0; i < count; ++i) {
            float both[2] = {0, 0}; const int64_t frame = first + int64_t(i) * stride; if (uint64_t bits; frame >= 0 && take(uint64_t(frame), bits)) std::memcpy(both, &bits, 8);
            l[i] = both[0]; r[i] = both[1];
        }
    };
    float *a[2] = {wave.data(), wave.data() + look}, *b[2] = {a[1] + look, a[1] + 2 * look + places}; load(a[0], a[1], here - int64_t(look) * stride, look); load(b[0], b[1], from - int64_t(look) * stride, look + places);
    const double quiet = 1e-9 * look; double mine = quiet, theirs = quiet, best = -2, top = -2, score[3] = {-2, -2, -2}, before = -2, offset = 0; int place = 0;
    for (int c = 0; c < 2; ++c) for (int i = 0; i < look; ++i) { mine += double(a[c][i]) * a[c][i]; theirs += double(b[c][i]) * b[c][i]; }
    for (int k = 0; k < places; ++k) {
        float sum[8] = {}; for (int c = 0; c < 2; ++c) for (int i = 0; i < look; i += 8) for (int j = 0; j < 8; ++j) sum[j] += a[c][i + j] * b[c][k + i + j];
        double dot = quiet; for (float v : sum) dot += v;
        const double alike = 2 * dot / (mine + std::max(theirs, quiet)); // the level counts too, or any piece of a slow wave would do
        if (const double worth = alike + 0.03 * k / places; worth > top) { top = worth; best = alike; place = k; score[0] = before; score[1] = alike; score[2] = -2; } else if (k == place + 1) score[2] = alike;
        before = alike; for (const float *x : b) theirs += double(x[k + look]) * x[k + look] - double(x[k]) * x[k];
    }
    if (score[0] > -2 && score[2] > -2) if (const double bend = score[0] - 2 * score[1] + score[2]; bend < 0) offset = std::clamp(0.5 * (score[0] - score[2]) / bend, -0.5, 0.5);
    likeness = best; return std::clamp(double(from - here) + (place + offset) * stride, least, std::max(least, most));
}

// Nothing new has arrived in time: play the last wave once more instead of falling silent. steer() catches up later.
void Playout::stretch(double missing, unsigned frames, double available) {
    double alike; const double least = missing + std::min(frames * step, 0.003 * sourceRate), increment = step * (1 + correction), first = double(begin.load(std::memory_order_acquire)) + kHalf + kLook * sourceRate;
    if (position > available || position - least < first) return; // a skip went past everything, or too little has come so far
    const double back = -match(position, std::max(-least - kReach * sourceRate, first - position), -least, alike);
    position -= back; stretched += back / sourceRate; repaired.fetch_add(uint64_t(back), std::memory_order_relaxed);
    float sound[2]; render(position - increment, increment, sound, 1); for (int c = 0; c < 2; ++c) step0[c] = last[c] - sound[c];
    stepLeft = kRamp; fadeLeft = 0; windowLow = 1e18; windowTime = 0; jumped = true;
}

// Once per window: compare the lowest patience with what the network needs and correct the playback speed, or splice when far off.
// `room`: how many frames playback could jump ahead and still find everything there.
void Playout::steer(double patience, unsigned frames, double room) {
    windowLow = std::min(windowLow, patience); windowTime += frames / deviceRate;
    if (windowTime < kWindow) return;
    margin = std::max(policy.floor, margin * (1 - 0.01 * windowTime));
    const double target = lateness.load(std::memory_order_acquire) + margin, error = windowLow - target, moved = target - lastTarget; lastTarget = target;
    // `chosen` is the part of the error that is no clock drift: the target just moved, or playback jumped. It is worked off like the rest, but not learned.
    if (jumped) { chosen = -error; jumped = false; } else if (std::fabs(moved) > 500e-6 * windowTime) chosen += moved;
    double jump = 0, alike = 0;
    if (error > std::max(0.0015, margin) && !fadeLeft && error * sourceRate <= room) jump = match(position, std::max(tries < kTries ? 0.0005 : 0.8 * error, error - kReach) * sourceRate, error * sourceRate, alike);
    if (jump <= 0) tries = 0;
    if (alike > kAlike || (jump > 0 && (error > 1.5 * kReach || tries++ == kTries))) { tries = 0; fadePosition = position; fadeLeft = kSplice; position += jump; jumped = true; correction = integral; slowed = 0; }
    else { // a small rest goes away by playing a little faster
        const double gain = settled < kSettle ? 4 : 1, drift = error + chosen; settled += windowTime; // learn the other clock quickly, then hold it gently
        if (std::fabs(drift) < 0.001 || drift * integral < 0) integral = std::clamp(integral + std::clamp(drift, -0.0005, 0.0005) * kIntegral * gain * gain * windowTime, -kMaxDrift, kMaxDrift);
        correction = std::clamp(error * kProportional * gain + integral, -kMaxCorrection, kMaxCorrection);
        double worked = std::clamp(chosen * kProportional * gain, integral - kMaxCorrection, integral + kMaxCorrection) * windowTime; // no faster than the speed really allows
        if (worked > 0) std::swap(worked, slowed); else slowed = 0; // playing slower, the lowest patience is the one at the start of a window: it shows only what the window before has done
        chosen -= worked;
    }
    marginMs.store(margin * 1000, std::memory_order_relaxed); driftPpm.store(integral * 1e6, std::memory_order_relaxed);
    windowLow = 1e18; windowTime = 0;
}

// Renders frames that are known to be there, with the crossfade of a splice and the fade-in after a dropout.
void Playout::produce(float *out, unsigned frames) {
    const double increment = step * (1 + correction);
    render(position, increment, out, frames); position += frames * increment;
    if (fadeLeft) {
        render(fadePosition, increment, spare.data(), frames); fadePosition += frames * increment;
        for (unsigned i = 0; i < frames && fadeLeft; ++i, --fadeLeft) { const float old = float(fadeLeft) / kSplice; for (int c = 0; c < 2; ++c) out[2 * i + c] += old * (spare[2 * i + c] - out[2 * i + c]); }
    }
    for (unsigned i = 0; i < frames && stepLeft; ++i, --stepLeft) { const float g = float(stepLeft) / kRamp; out[2 * i] += g * step0[0]; out[2 * i + 1] += g * step0[1]; }
    for (unsigned i = 0; i < frames && rampIn; ++i, --rampIn) { const float g = 1.f - float(rampIn) / kRamp; out[2 * i] *= g; out[2 * i + 1] *= g; }
    last[0] = out[2 * frames - 2]; last[1] = out[2 * frames - 1];
}

void Playout::read(float *stereo, unsigned frames, int64_t asked, int64_t heard) {
    if (!frames) return;
    const double available = double(end.load(std::memory_order_acquire)), increment = step * (1 + correction), late = lateness.load(std::memory_order_acquire);
    const double needed = std::floor((frames - 1) * step * (1 + kMaxCorrection)) + 2 + kHalf; // source frames past `position` that this block can touch at most
    const double age = double(asked) - arrivalZero.load(std::memory_order_acquire);
    auto patience = [&] { return (age - (position + needed) * 1e9 / sourceRate) / 1e9; };
    // The device left out some time (its own thread was held up). Leave out the same sound, or everything after it would be late.
    // Its clock may also just wobble, so only a step that stays counts.
    const double length = frames / deviceRate, off = timeline == 0 ? 0 : (double(heard) - timeline) / 1e9;
    if (timeline == 0) timeline = double(heard);
    if (std::fabs(off) <= kSkip) { stepTime = 0; timeline += 0.01 * off * 1e9; }
    else {
        offset = stepTime == 0 ? off : std::fabs(off) < std::fabs(offset) ? off : offset; if (off * offset < 0) stepTime = 0; else stepTime += length;
        if (stepTime > std::max(kSkipHolds, (kSkipBlocks - 0.5) * length)) {
            timeline += offset * 1e9; stepTime = 0;
            if (running && !starved && offset > 0 && watched > 10 * kSkipHolds) { gaps.fetch_add(1, std::memory_order_relaxed); position += std::floor(offset * sourceRate); rampIn = kRamp; fadeLeft = 0; windowLow = 1e18; windowTime = 0; jumped = true; }
        }
    }
    timeline += length * 1e9; watched += length;
    if (running && available - position - needed > half) running = false;
    if (!running) {
        playing.store(false, std::memory_order_relaxed);
        const uint64_t start = begin.load(std::memory_order_acquire);
        const double from = std::floor(std::min(available, (age / 1e9 - late - margin) * sourceRate) - needed);
        if (start == UINT64_MAX || from < double(start) || available - double(start) < kGather * sourceRate || available == stalledEnd) { std::memset(stereo, 0, frames * 2 * sizeof(float)); return; }
        timeline = double(heard) + length * 1e9; stepTime = 0; // a skip up to here is dealt with
        dried = false; stretched = 0; position = from; // `late` and `margin` stay below half the ring
        running = true; starved = false; rampIn = kRamp; fadeLeft = 0; windowLow = 1e18; windowTime = 0; jumped = true;
        playing.store(true, std::memory_order_relaxed);
    }
    double missing = position + needed - available; unsigned good = frames; stretched = std::max(0.0, stretched - 0.1 * length);
    if (missing > 0 && !starved) { if (!dried) { dried = true; promised = late + margin; dryEnd = available; } if (stretched < kStretch) { stretch(missing, frames, available); missing = position + needed - available; } }
    if (starved && (missing > 0 || patience() < late + 0.5 * margin)) good = 0;
    else if (missing > 0) good = unsigned(std::clamp(std::floor((available - kHalf - 2 - position) / increment), 0.0, double(frames)));
    else {
        if (starved) { starved = false; rampIn = kRamp; }
        if (dried && available > dryEnd + needed) { // packets are back
            dried = false;
            // The network was later than promised: lateness deals with that. Otherwise this computer was, so keep a little more in reserve.
            if (recent.load(std::memory_order_acquire) <= promised) { margin = std::min(policy.ceiling, margin * 1.3 + 0.0001); marginMs.store(margin * 1000, std::memory_order_relaxed); }
        }
        if (stepTime == 0) steer(patience(), frames, -missing); // while a skip is being confirmed, everything looks late
        if (const double zero = captureZero.load(std::memory_order_relaxed); zero != 0) {
            const double ms = (double(heard) - zero - position * 1e9 / sourceRate) / 1e6;
            latency = latency == 0 || std::fabs(ms - latency) > 5 ? ms : latency + 0.05 * (ms - latency); latencyMs.store(latency, std::memory_order_relaxed);
        }
    }
    for (unsigned done = 0; done < good;) { const unsigned n = std::min(good - done, kChunk); produce(stereo + 2 * done, n); done += n; }
    if (good == frames) return;

    // Ran dry: let the last sample fade out, wait for the network.
    if (!starved) { starved = true; starvedTime = 0; gaps.fetch_add(1, std::memory_order_relaxed); }
    for (unsigned i = good; i < frames; ++i) for (int c = 0; c < 2; ++c) { last[c] *= 0.93f; if (std::fabs(last[c]) < 1e-7f) last[c] = 0; stereo[2 * i + c] = last[c]; }
    fadeLeft = 0; windowLow = 1e18; windowTime = 0; jumped = true; starvedTime += frames / deviceRate;
    if (starvedTime > 0.3) { running = false; stalledEnd = available; }
}

} // namespace ena
