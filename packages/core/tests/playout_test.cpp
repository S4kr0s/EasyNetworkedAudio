// A sender, a jittery network and a device on two different clocks, simulated in virtual time.
#include "../src/playout.h"
#include "test.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <random>

using ena::Playout;
namespace {
struct Setup {
    double from = 48000, to = 48000, drift = 0;          // drift: how much faster the sender's clock runs
    unsigned packet = 32, block = 32, repeat = 32;       // repeat: frames each packet carries again
    double network = 0.0002, jitter = 0.0002, loss = 0, seconds = 20, stallAt = -1, stall = 0, stallEvery = 1e9;
    double queueAt = -1, queue = 0, queueFor = 0, queueEvery = 1e9; // a copy fills the line: for `queueFor` every packet waits `queue`, then the line empties
    double skipAt = -1, skip = 0, skipEvery = 1e9, wobble = 0, pauseAt = 1e9, pause = 0; // the sender's own clock for frames stands still for `pause`; the device leaves out this much time; its time stamps are off by up to `wobble`
    double hz = 1000; float right = 1; double rightHz = 0; bool noise = false; // right: that channel as a multiple of the left one, or its own tone; noise instead of a tone
    ena::PlayoutPolicy policy{0.0005, 0.015};
};
struct Outcome { double silent = 0, latency = 0, worstLatency = 0, thdn = 0; uint64_t gaps = 0, repaired = 0; double drift = 0, worstDrift = 0; std::vector<float> left, right; int marred = 0, clicks = 0; double crack = -200; };

Outcome simulate(const Setup &s, unsigned seed = 1) {
    Playout playout(s.from, s.to, s.policy); std::mt19937 random(seed); std::uniform_real_distribution<double> uniform(0, 1);
    struct InFlight { double at; uint64_t first; }; std::vector<InFlight> wire; Outcome o{};
    const double sender = s.from * (1 + s.drift); std::vector<float> samples((s.packet + s.repeat) * 2), out(s.block * 2);
    auto tone = [&](double frame, double hz) {
        if (s.noise) { uint64_t h = (uint64_t(frame) + 1) * 0x9E3779B97F4A7C15ull; h = (h ^ h >> 30) * 0xBF58476D1CE4E5B9ull; h = (h ^ h >> 27) * 0x94D049BB133111EBull; return float(double(h >> 32) / 4294967296.0 - 0.5); }
        return float(0.5 * std::sin(2 * 3.14159265358979 * hz * frame / s.from));
    };
    auto fill = [&](unsigned i, double frame) { samples[2 * i] = tone(frame, s.hz); samples[2 * i + 1] = s.rightHz ? tone(frame, s.rightHz) : s.right * samples[2 * i]; };
    uint64_t sent = 0; double worst = 0, sum = 0, nextSkip = s.skipAt; int count = 0;
    for (uint64_t block = 0; block * s.block / s.to < s.seconds; ++block) {
        const double t = 0.05 + block * s.block / s.to;
        if (nextSkip > 0 && t > nextSkip) { nextSkip += s.skipEvery; block += uint64_t(s.skip * s.to / s.block); continue; } // the device asks now; the block is heard one block later
        auto late = [&](uint64_t frame) { return frame / sender > s.pauseAt ? s.pause : 0; };
        while ((sent + s.packet) / sender + late(sent) <= t) {
            const double ready = (sent + s.packet) / sender + late(sent); double arrives = ready + s.network + s.jitter * uniform(random);
            if (const double since = ready - s.stallAt; s.stallAt > 0 && since > 0 && std::fmod(since, s.stallEvery) < s.stall) arrives = ready - std::fmod(since, s.stallEvery) + s.stall + s.network;
            if (const double since = ready - s.queueAt; s.queueAt > 0 && since > 0) { const double in = std::fmod(since, s.queueEvery); if (in < s.queueFor) arrives += s.queue; else arrives = std::max(arrives, ready - in + s.queueFor + s.queue); }
            if (uniform(random) >= s.loss) wire.push_back({arrives, sent});
            sent += s.packet;
        }
        std::stable_sort(wire.begin(), wire.end(), [](auto &a, auto &b) { return a.at < b.at; });
        while (!wire.empty() && wire.front().at <= t) {
            const uint64_t first = wire.front().first; const int64_t arrived = int64_t(wire.front().at * 1e9) + 1; wire.erase(wire.begin());
            for (unsigned i = 0; i < s.packet; ++i) fill(i, double(first + i));
            playout.setCapture(first, int64_t((first / sender + late(first)) * 1e9) + 1);
            playout.write(first, samples.data(), s.packet, arrived);
            if (s.repeat && first >= s.repeat) {
                for (unsigned i = 0; i < s.repeat; ++i) fill(i, double(first - s.repeat + i));
                playout.write(first - s.repeat, samples.data(), s.repeat, 0);
            }
        }
        playout.read(out.data(), s.block, int64_t(t * 1e9) + 1, int64_t((t + s.block / s.to + (block % 7 == 0 ? s.wobble * (2 * uniform(random) - 1) : 0)) * 1e9));
        for (unsigned i = 0; i < s.block; ++i) { o.left.push_back(out[2 * i]); o.right.push_back(out[2 * i + 1]); }
        o.worstDrift = std::max(o.worstDrift, std::fabs(playout.driftPpm - s.drift * 1e6));
        if (t > 1 && std::all_of(out.begin(), out.end(), [](float v) { return std::fabs(v) < 1e-6f; })) o.silent += s.block / s.to;
        if (t > s.seconds * 0.5 && playout.playing && out[2 * s.block - 2] != 0) { const double l = playout.latencyMs; worst = std::max(worst, l); sum += l; ++count; }
    }
    // Fit the tone in short pieces of the last second (the speed changes by a few ppm); what remains is noise and distortion.
    const size_t piece = size_t(s.to / 50), from = o.left.size() - piece * 50; double noise = 0, signal = 0;
    for (int k = 0; k < 50; ++k) {
        const float *x = o.left.data() + from + k * piece; double least = 1e18, power = 0;
        for (int ppm = -60; ppm <= 60; ++ppm) {
            const double w = 2 * 3.14159265358979 * s.hz * sender / s.from / s.to * (1 + ppm * 0.5e-6); double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0, residual = 0, fitted = 0;
            for (size_t i = 0; i < piece; ++i) { const double c = std::cos(w * i), q = std::sin(w * i); cc += c * c; ss += q * q; cs += c * q; xc += x[i] * c; xs += x[i] * q; }
            const double det = cc * ss - cs * cs, a = (xc * ss - xs * cs) / det, b = (xs * cc - xc * cs) / det;
            for (size_t i = 0; i < piece; ++i) { const double fit = a * std::cos(w * i) + b * std::sin(w * i); fitted += fit * fit; residual += (x[i] - fit) * (x[i] - fit); }
            if (residual < least) { least = residual; power = fitted; }
        }
        noise += least; signal += power;
    }
    // Pieces of 5 ms in which anything but the tone can be heard (clicks), or the tone is missing or too quiet as well.
    auto listen = [&](const std::vector<float> &x, double hz, double level) {
        for (size_t at = size_t(s.to), n = size_t(s.to / 200); at + n <= x.size(); at += n) {
            const double w = 2 * 3.14159265358979 * hz / s.to; double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0, xx = 0; for (size_t i = 0; i < n; ++i) { const double c = std::cos(w * i), q = std::sin(w * i), v = x[at + i]; cc += c * c; ss += q * q; cs += c * q; xc += v * c; xs += v * q; xx += v * v; }
            const double det = cc * ss - cs * cs, a = (xc * ss - xs * cs) / det, b = (xs * cc - xc * cs) / det, rest = xx - a * xc - b * xs; o.clicks += rest > 0.001 * level * n; if (rest > 0.001 * level * n || xx < 0.85 * level * n) ++o.marred;
        }
    };
    // The loudest thing above 2 kHz, where a low tone has nothing: a click.
    auto crackle = [&](std::vector<float> x) {
        for (int pass = 0; pass < 4; ++pass) { const double k = std::exp(-2 * 3.14159265358979 * 2000 / s.to); double y = 0, last = x[0]; for (float &v : x) { y = k * (y + v - last); last = v; v = float(y); } }
        for (size_t i = size_t(s.to); i < x.size(); ++i) o.crack = std::max(o.crack, 20 * std::log10(std::fabs(double(x[i])) + 1e-9));
    };
    crackle(o.left); crackle(o.right); listen(o.left, s.hz, 0.125); if (s.rightHz) listen(o.right, s.rightHz, 0.125); else if (s.right != 1 && s.right != 0) listen(o.right, s.hz, 0.125 * s.right * s.right);
    const double best = 10 * std::log10(noise / signal);
    o.thdn = best; o.latency = sum / count; o.worstLatency = worst; o.gaps = playout.gaps; o.repaired = playout.repaired; o.drift = playout.driftPpm;
    if (std::getenv("VERBOSE")) std::printf("   %g->%g drift %g block %u: %.2f ms worst %.2f, gaps %llu repaired %llu, %.1f dB, %.1f ppm (off by up to %.1f), %d pieces marred, %d with clicks, loudest %.0f dB\n", s.from, s.to, s.drift * 1e6, s.block, o.latency, o.worstLatency, (unsigned long long)o.gaps, (unsigned long long)o.repaired, o.thdn, o.drift, o.worstDrift, o.marred, o.clicks, o.crack);
    return o;
}
} // namespace

TEST(playout_wired_latency_is_a_few_blocks) {
    const Outcome o = simulate({}); // 0.67 capture + 0.4 network + 0.5 margin + 0.67 playback + 0.5 filter + up to one packet of alignment = about 3.4 ms
    CHECK(o.gaps == 0, o.gaps); CHECK(o.latency < 3.6, o.latency); CHECK(o.worstLatency < 4.0, o.worstLatency);
    return {};
}
TEST(playout_follows_a_drifting_clock) {
    for (double drift : {-120e-6, 40e-6, 120e-6}) {
        Setup s; s.drift = drift; s.seconds = 90; const Outcome o = simulate(s);
        CHECK(o.gaps == 0, o.gaps); CHECK(o.latency < 4.0, o.latency); CHECK(std::fabs(o.drift - drift * 1e6) < 25, o.drift);
    }
    return {};
}
TEST(playout_is_clean_at_different_rates) {
    struct { double from, to, hz, limit; } cases[] = {{48000, 48000, 1000, -90}, {48000, 48000, 10000, -80}, {48000, 44100, 1000, -84}, {44100, 48000, 1000, -84}, {96000, 48000, 5000, -85}, {44100, 48000, 15000, -70}};
    for (auto &c : cases) {
        Setup s; s.from = c.from; s.to = c.to; s.hz = c.hz; s.jitter = 0; s.seconds = 60; const Outcome o = simulate(s); if (std::getenv("VERBOSE")) std::printf("   tone %g\n", c.hz);
        if (o.gaps || o.thdn > c.limit) return failed("from rate", c.from) + failed("to rate", c.to) + failed("tone", c.hz) + failed("gaps", double(o.gaps)) + failed("noise and distortion dB", o.thdn);
    }
    return {};
}
TEST(playout_repairs_single_losses_without_a_gap) {
    Setup s; s.loss = 0.01; s.policy.floor = 0.001; const Outcome o = simulate(s);
    CHECK(o.repaired > 1000, o.repaired); CHECK(o.gaps < 12, o.gaps); CHECK(o.latency < 5, o.latency);
    return {};
}
TEST(playout_adapts_to_wifi_jitter) {
    Setup s; s.packet = 128; s.repeat = 32; s.jitter = 0.008; s.network = 0.002; s.seconds = 60; s.policy = {0.0005, 0.04}; const Outcome o = simulate(s);
    CHECK(o.gaps < 25, o.gaps); CHECK(o.latency < 22, o.latency);
    return {};
}
TEST(playout_recovers_from_a_stall) {
    Setup s; s.stallAt = 5; s.stall = 0.08; s.seconds = 30; const Outcome o = simulate(s);
    CHECK(o.gaps <= 3, o.gaps); CHECK(o.latency < 20, o.latency); // back near the margin, not 80 ms behind for good
    return {};
}
TEST(playout_fastest_forgives_one_stall_but_not_many) {
    Setup s; s.policy = {0.0003, 0.02, 1}; s.stallAt = 10.5; s.stall = 0.012; s.seconds = 14; const Outcome once = simulate(s); // measured from second 7
    CHECK(once.gaps == 0 && once.repaired > 0, once.gaps); CHECK(once.latency < 4.5, once.latency);
    s.stallAt = 2; s.stallEvery = 3; s.seconds = 60; const Outcome often = simulate(s);
    CHECK(often.gaps <= 3, often.gaps); CHECK(often.latency < 17, often.latency);
    return {};
}
TEST(playout_a_skipping_device_does_not_make_sound_late) {
    Setup s; s.skipAt = 1; s.skip = 0.045; s.skipEvery = 1.7; s.seconds = 30; const Outcome o = simulate(s);
    CHECK(o.latency < 4.5, o.latency); CHECK(o.gaps <= 19, o.gaps); // late for a moment only, and one gap each: the device made it
    for (double skip : {0.25, 0.4, 1.0, 3.0}) { s = {}; s.skipAt = 5; s.skip = skip; s.seconds = 12; const Outcome l = simulate(s); CHECK(l.gaps <= 1, l.gaps); CHECK(l.silent < 0.045, l.silent); CHECK(l.latency < 4.5, l.latency); }
    s = {}; s.wobble = 0.005; const Outcome w = simulate(s); CHECK(w.gaps == 0, w.gaps); CHECK(w.latency < 4, w.latency);
    return {};
}
TEST(playout_early_stalls_are_not_taken_for_clock_drift) {
    Setup s; s.policy = {0.0003, 0.02, 1}; s.stallAt = 1; s.stall = 0.006;
    for (double every : {0.4, 0.9, 2.1}) for (double seconds : {11., 40.}) { s.stallEvery = every; s.seconds = seconds; const Outcome o = simulate(s); CHECK(std::fabs(o.drift) < 10, o.drift); }
    s.stall = 0.03; s.stallEvery = 0.4; s.seconds = 11; const Outcome o = simulate(s); CHECK(std::fabs(o.drift) < 200, o.drift); // more than the margin may cover: gaps stay, but the speed must not run away
    return {};
}
TEST(playout_a_stall_teaches_no_drift_in_any_mode) {
    for (const ena::PlayoutPolicy &policy : {ena::PlayoutPolicy{0.0003, 0.02, 1}, ena::PlayoutPolicy{0.0015, 0.05}, ena::PlayoutPolicy{0.012, 0.15}}) for (double at : {2., 15.}) { Setup s; s.policy = policy; s.stallAt = at; s.stall = 0.035; s.seconds = 40; const Outcome o = simulate(s); CHECK(o.worstDrift < 2, o.worstDrift); }
    return {};
}
TEST(playout_after_a_skip_in_a_stall_nothing_is_repeated) { // playback is ahead of everything that has come
    Setup s; s.stallAt = 3; s.stall = 0.05; s.skipAt = 3.001; s.skip = 0.05; s.seconds = 8; const Outcome o = simulate(s); CHECK(o.gaps <= 1, o.gaps); CHECK(o.repaired == 0, o.repaired); CHECK(o.worstDrift < 2, o.worstDrift);
    return {};
}
TEST(playout_huge_blocks_fit_at_any_two_rates) {
    for (double from : {96000., 192000.}) for (double to : {8000., 16000.}) { Setup s; s.from = from; s.to = to; s.block = Playout::kBlock; s.packet = s.repeat = 80; s.hz = 440; s.policy = {0.0003, 0.02, 1}; s.seconds = 12; const Outcome o = simulate(s); CHECK(o.gaps == 0, o.gaps); CHECK(o.thdn < -80, o.thdn); }
    return {};
}
TEST(playout_low_rates_catch_up_quickly) {
    for (double rate : {11025., 12000., 16000.}) { Setup s; s.from = s.to = rate; s.hz = 1000; s.policy = {0.0003, 0.02, 1}; s.stallAt = 3; s.stall = 0.012; s.seconds = 8; const Outcome o = simulate(s); CHECK(o.gaps == 0, o.gaps); CHECK(o.worstLatency < 13, o.worstLatency); } // measured from second 4
    return {};
}
TEST(playout_a_stall_right_at_the_start_does_not_play_what_never_was) {
    Playout p(48000, 48000, {0.0015, 0.05}); std::vector<float> in(2 * 80, 0.5f), out(2 * 4096); int64_t t = 1'000'000'000; const uint64_t zero = 500000; // the reader joins in the middle
    for (int i = 0; i < 53; ++i) p.write(zero + uint64_t(i) * 80, in.data(), 80, t + int64_t(i * 80 * 1e9 / 48000));
    t += int64_t(53 * 80 * 1e9 / 48000); float least = 1; bool on = false;
    for (int k = 0; k < 2; ++k) { p.read(out.data(), 4096, t, t); t += int64_t(4096 * 1e9 / 48000); on |= p.playing; if (k == 0) for (int i = 200; i < 4096; ++i) least = std::min(least, out[2 * i]); }
    CHECK(on, 0); CHECK(least > 0.49, least); CHECK(p.repaired == 0, p.repaired);
    return {};
}
TEST(playout_high_rates_have_room_for_long_waits) {
    for (double rate : {96000., 192000.}) { Setup s; s.from = s.to = rate; s.packet = s.repeat = 80; s.block = 1024; s.policy = {0.012, 0.150}; s.stallAt = 5; s.stall = 0.1; s.stallEvery = 1.5; s.seconds = 14; const Outcome o = simulate(s); CHECK(o.gaps <= 4, o.gaps); CHECK(o.thdn < -40, o.thdn); CHECK(o.latency > 90 && o.latency < 200, o.latency); }
    return {};
}
TEST(playout_goes_on_after_the_sender_paused) {
    for (double pause : {0.1, 0.7, 1.5, 5.0}) for (int forgive : {0, 1}) { Setup s; s.policy = {0.0003, 0.02, forgive}; s.pauseAt = 4; s.pause = pause; s.seconds = 6 + pause; const Outcome o = simulate(s); CHECK(o.gaps <= 1, o.gaps); CHECK(o.silent < pause + 0.05, o.silent - pause); CHECK(o.latency < 5 || pause > 1, o.latency); }
    return {};
}
TEST(playout_a_late_packet_is_not_heard) {
    for (double hz : {220., 997., 3000.}) for (double rate : {44100., 48000., 96000.}) {
        Setup s; s.from = rate; s.hz = hz; s.policy = {0.0003, 0.02, 1}; s.stallAt = 3; s.stall = 0.009; s.stallEvery = 9.1; s.seconds = 40; Outcome o = simulate(s); CHECK(o.gaps == 0, o.gaps); CHECK(o.repaired > 300, o.repaired); CHECK(o.marred <= 1, o.marred);
    }
    return {};
}
TEST(playout_a_late_packet_is_not_heard_whatever_the_channels_have_in_common) {
    for (float right : {-1.f, -2.f, -0.5f, 0.f}) { Setup s; s.hz = 220; s.right = right; s.policy = {0.0003, 0.02, 1}; s.stallAt = 3; s.stall = 0.009; s.stallEvery = 9.1; s.seconds = 40; const Outcome o = simulate(s); CHECK(o.gaps == 0, o.gaps); CHECK(o.repaired > 300, o.repaired); CHECK(o.marred <= 1, o.marred); CHECK(o.crack < -70, o.crack); }
    Setup s; s.hz = 180; s.rightHz = 317; s.policy = {0.0003, 0.02, 1}; s.stallAt = 3; s.stall = 0.009; s.stallEvery = 9.1; s.seconds = 40; const Outcome o = simulate(s); CHECK(o.gaps == 0, o.gaps); CHECK(o.crack < -45, o.crack); // two tones that never meet again: no place is right, the nearest one must do
    return {};
}
TEST(playout_deep_bass_is_repeated_by_whole_waves) {
    Setup s; s.hz = 50; s.policy = {0.0003, 0.02, 1}; s.stallAt = 3; s.stall = 0.009; s.seconds = 6; const Outcome o = simulate(s); CHECK(o.gaps == 0, o.gaps); CHECK(o.repaired > 900 && o.repaired < 1100, o.repaired); // one wave has 960 frames
    return {};
}
TEST(playout_noise_does_not_stay_late_after_a_stall) { // no place in it is like another
    Setup s; s.noise = true; s.policy = {0.0003, 0.02, 1}; s.stallAt = 5; s.stall = 0.015; s.seconds = 17; const Outcome o = simulate(s); CHECK(o.gaps == 0 && o.repaired > 0, o.gaps); CHECK(o.worstLatency < 5, o.worstLatency); // measured from second 8.5
    s.drift = -120e-6; s.stallAt = 40; s.seconds = 46; const Outcome d = simulate(s); CHECK(std::fabs(d.drift + 120) < 30, d.drift); // the way back is no clock drift
    return {};
}
TEST(playout_large_device_blocks_need_no_more_than_themselves) {
    Setup s; s.block = 512; const Outcome o = simulate(s); // the block must exist when asked for and is heard a block later: 21.3 ms, the rest as above
    CHECK(o.gaps == 0, o.gaps); CHECK(o.latency < 24, o.latency);
    s.wobble = 0.005; const Outcome w = simulate(s); CHECK(w.gaps == 0, w.gaps); s.skipAt = 5; s.skip = 0.06; const Outcome k = simulate(s); CHECK(k.gaps <= 1, k.gaps); CHECK(k.latency < 24, k.latency);
    return {};
}
TEST(playout_stops_quietly_and_starts_again) {
    Setup s; s.stallAt = 5; s.stall = 1; s.seconds = 12; const Outcome o = simulate(s);
    float peak = 0, step = 0; for (size_t i = 48000; i + 1 < o.left.size(); ++i) { peak = std::max(peak, std::fabs(o.left[i])); step = std::max(step, std::fabs(o.left[i + 1] - o.left[i])); }
    CHECK(peak < 0.56, peak); CHECK(step < 0.12, step); CHECK(o.latency < 20, o.latency); // a click would be a step of up to 0.5
    return {};
}
TEST(playout_a_copy_on_the_same_line_is_not_heard) { // measured: a copy at full speed makes every packet wait 16.5 ms in the sender's network card
    Setup s; s.policy = {0.0003, 0.02, 1}; s.block = 128; s.seconds = 60; s.queueAt = 5; s.queue = 0.0165; s.queueFor = 0.7; s.queueEvery = 6.5; s.hz = 440; Outcome o = simulate(s); CHECK(o.gaps == 0, o.gaps); CHECK(o.marred == 0, o.marred);
    s.queueFor = 8; s.queueEvery = 1e9; o = simulate(s); CHECK(o.gaps == 0, o.gaps); CHECK(o.marred == 0, o.marred); CHECK(o.latency < 7.5, o.latency); return {}; // and afterwards the delay is short again
}
