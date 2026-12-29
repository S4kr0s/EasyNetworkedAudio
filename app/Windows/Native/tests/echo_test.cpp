// Runs on macOS too (scripts/core-tests.sh): nothing here is about Windows.
#include "../../../../packages/core/tests/test.h"
#include "../src/echo.h"
#include <functional>
#include <memory>
#include <random>

using namespace ena;

namespace {
constexpr double kRate = 48000, kPi = 3.14159265358979323846;
using Sound = std::function<float(int64_t, int)>; // frame, channel
Sound silent() { return [](int64_t, int) { return 0.f; }; }
Sound tone(double hz, double level) { return [=](int64_t f, int c) { return float(level * std::sin(2 * kPi * hz * double(f) / kRate + c)); }; }
Sound noise(double level, unsigned seed) { return [=](int64_t f, int c) { uint64_t x = (uint64_t(f) * 2 + uint64_t(c) + 1) * 0x9E3779B97F4A7C15ull ^ seed; x ^= x >> 31; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 29; return float(level * (double(x >> 11) / 4503599627370496.0 - 1)); }; }
Sound music(double level, double root) { // chords with a beat, a few tones and some air
    return [=](int64_t f, int c) { const double t = double(f) / kRate, beat = std::exp(-6 * std::fmod(t, 0.5)); double v = 0; for (double k : {1.0, 1.26, 1.5, 2.0, 3.01}) v += std::sin(2 * kPi * root * k * t + c * k); return float(level * (0.15 * v * (0.4 + beat)) + noise(level * 0.05 * beat, 7)(f, c)); };
}

// An output that plays `others` and our own stream, which begins at captured frame 5000 and really sits `behind` frames after where the clocks put it.
struct Result { double left, before, first; bool found, hopeless; };
struct Setup { int behind = 90, block = 128, skipAt = 0, skip = 0, endAt = 0; double drift = 0, wobble = 0, gain = 1; bool effect = false; double level = 1; };
Result play(const Sound &others, const Sound &ours, Setup u = {}) {
    static Remover::Room room;
    auto own = std::make_unique<OwnSound>(); auto remover = std::make_unique<Remover>(kRate); own->begin(); own->gain = float(u.gain); std::mt19937 dice(1); std::uniform_real_distribution<double> d(-1, 1);
    const int64_t start = 5000, t0 = 1'000'000'000'000; int64_t written = 0; double wrong = 0, whole = 0, early = 0; float x[2 * 512], want[2 * 512]; float held = 0;
    for (int64_t at = 0; at < int64_t(6 * kRate); at += u.block) {
        const int64_t skipped = u.skipAt && at >= u.skipAt ? u.skip : 0; // our stream ran dry and goes on later
        while (written < at + 2000 - start && (!u.endAt || written < u.endAt)) { float b[256]; for (int i = 0; i < 128; ++i) for (int c = 0; c < 2; ++c) b[2 * i + c] = ours(written + i, c); own->write(b, b + 1, 2, 128); written += 128; }
        const double zero = double(start + skipped - u.behind); own->heard(t0 + int64_t((zero + d(dice) * u.wobble) * 1e9 / kRate));
        for (int i = 0; i < u.block; ++i) for (int c = 0; c < 2; ++c) {
            const int64_t f = at + i - start - skipped; const float o = others(at + i, c), mine = f >= 0 && f < written ? float(u.gain * u.level) * ours(f, c) : 0.f; want[2 * i + c] = o; x[2 * i + c] = o + mine;
            if (u.effect) { held += 0.2f * (x[2 * i + c] - held); x[2 * i + c] = std::tanh(6 * held) * 0.4f; }
        }
        double b = 0; for (int i = 0; i < 2 * u.block; ++i) b += std::pow(x[i] - want[i], 2);
        remover->remove(*own, x, u.block, t0 + int64_t(double(at) * 1e9 / kRate), room);
        double e = 0; for (int i = 0; i < 2 * u.block; ++i) e += std::pow(x[i] - want[i], 2);
        if (at > start + 4800) { wrong += e; whole += b; } else early += e; // 0.1 s to find it
    }
    return {10 * std::log10(wrong / whole + 1e-20), whole, early, remover->found(), remover->hopeless()};
}
} // namespace

TEST(our_own_sound_disappears_from_what_an_output_plays) {
    for (int behind : {-40, 26, 90, 96, 300}) for (int block : {128, 441, 480}) {
        const Result r = play(silent(), music(0.3, 110), {.behind = behind, .block = block, .wobble = 1}); CHECK(r.found && r.left < -90, r.left);
    }
    return {};
}
TEST(it_disappears_below_other_sound_too) { // two steady tones of the same pitch are the one case nothing can tell apart
    for (const Sound &others : {music(0.3, 147), noise(0.01, 3), tone(440, 0.3)}) for (const Sound &ours : {music(0.3, 110), noise(0.1, 5), tone(523, 0.2), music(0.03, 98)}) {
        const Result r = play(others, ours, {.wobble = 1}); CHECK(r.found && r.left < -60, r.left); CHECK(!r.hopeless, r.left);
    }
    return {};
}
TEST(the_volume_mixer_counts) { const Result r = play(music(0.3, 147), music(0.3, 110), {.gain = 0.37}); CHECK(r.left < -60, r.left); return {}; }
TEST(a_skip_is_followed) { const Result r = play(music(0.2, 147), music(0.3, 110), {.skipAt = 96000, .skip = 700, .wobble = 1}); CHECK(r.left < -20, r.left); return {}; }
TEST(others_stay_untouched_when_we_are_silent_or_have_ended) {
    const Result quiet = play(music(0.3, 147), silent()); CHECK(quiet.first == 0 && !quiet.hopeless, quiet.first);
    const Result ended = play(music(0.3, 147), music(0.3, 110), {.endAt = 48000}); CHECK(ended.left < -60, ended.left); return {};
}
TEST(turning_the_volume_never_makes_it_louder) {
    constexpr int64_t ms = 1'000'000; Slider s(1); CHECK(s.undo(0.5f, 0) == 1, s.undo(0.5f, 0));
    s.set(0.01f, 1000 * ms); CHECK(s.undo(0.5f, 1005 * ms) == 1, 0); CHECK(std::fabs(s.undo(0.005f, 1051 * ms) - 100) < 0.01, s.undo(0.005f, 1051 * ms)); // still the block from before, then the quiet ones
    for (int i = 0; i < 40; ++i) s.set(0.01f + 0.01f * float(i), (2000 + 5 * i) * ms); CHECK(s.undo(0.01f, 2200 * ms) <= 1 / 0.39f, s.undo(0.01f, 2200 * ms));
    CHECK(s.undo(0.9f, 3000 * ms) == 1, 0); // turned up, but nobody told us yet
    s.set(0, 4000 * ms); CHECK(s.undo(0, 5000 * ms) <= 10000, 0); return {};
}
TEST(an_output_that_changes_our_sound_is_noticed) {
    CHECK(play(silent(), music(0.5, 110), {.level = 0.8}).hopeless, 0); CHECK(play(music(0.2, 147), noise(0.4, 5), {.level = 0.8}).hopeless, 0); CHECK(play(music(0.2, 147), music(0.3, 110), {.level = 1.3}).hopeless, 0);
    CHECK(play(silent(), music(0.5, 110), {.effect = true}).hopeless, 0); CHECK(play(music(0.2, 147), noise(0.4, 5), {.effect = true}).hopeless, 0); return {};
}
