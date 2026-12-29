// Real engines talking over the loopback interface.
#include "../include/ena.h"
#include "../src/engine.h"
#include "../src/secure.h"
#include "test.h"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

namespace {
void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
template <class F> bool until(int ms, F ready) { for (int i = 0; i < ms / 5; ++i) { if (ready()) return true; pause(5); } return ready(); }
struct Engine {
    ena_engine *e; uint16_t port; std::vector<ena_peer> peers;
    Engine(uint64_t id, const char *name, uint16_t p) : e(ena_create(id, name, p, true)), port(p) {}
    ~Engine() { ena_destroy(e); }
    void add(const ena_peer &p) { peers.push_back(p); ena_set_peers(e, peers.data(), int(peers.size())); }
    ena_pairing pairing() const { ena_pairing p; ena_pair_status(e, &p); return p; }
    bool online(uint64_t peer) const { ena_peer_info i[16]; const int n = ena_peers(e, i, 16); for (int k = 0; k < n; ++k) if (ena_peer_handle(i[k].peer.key) == peer) return i[k].online; return false; }
};
ena_peer known(const uint8_t *key, const char *name, uint64_t id, int port) { ena_peer p{}; std::memcpy(p.key, key, 32); std::strcpy(p.name, name); p.id = id; if (port) std::snprintf(p.address, sizeof p.address, "127.0.0.1:%d", port); return p; }
// Hyper-V reserves blocks of 100 ports in this range, so ask for each port first.
uint16_t freePort() {
    static uint16_t next = uint16_t(50100 + (ena_now() / 1000000) % 8000); ena::Socket probe;
    while (!probe.open(next)) ++next;
    probe.close(); return next++;
}
// Feeds a source and drains a sink the way two audio devices would, and reports what came out.
struct Heard { double latency; uint64_t gaps; float peak; uint64_t repaired; double drift; };
Heard playHere(ena_source *source, std::vector<ena_sink *> sinks, int ms, double rate, int block = 48) {
    std::vector<float> room(size_t(block) * 4); float *in = room.data(), *out = in + 2 * block; const int64_t start = ena_now(); int64_t frame = 0; float peak = 0; ena_sink_stats s{}; double latency = 0;
    while (ena_now() - start < int64_t(ms) * 1000000) {
        for (int i = 0; i < block; ++i) in[2 * i] = in[2 * i + 1] = 0.25f * std::sin(float(frame + i) * 0.05f);
        const int64_t due = start + int64_t((frame + block) * 1e9 / rate); while (ena_now() < due) std::this_thread::sleep_for(std::chrono::microseconds(100));
        ena_source_write(source, in, in + 1, 2, block, start + int64_t(frame * 1e9 / rate)); frame += block;
        for (auto *k : sinks) { ena_sink_read(k, out, out + 1, 2, block, ena_now() + int64_t(block * 1e9 / rate), false); for (int i = 0; i < 2 * block; ++i) peak = std::max(peak, std::fabs(out[i])); }
    }
    ena_sink_read_stats(sinks[0], &s); if (std::getenv("VERBOSE")) std::printf("   latency %.2f margin %.2f gaps %llu\n", s.latency_ms, s.margin_ms, (unsigned long long)s.gaps); latency = s.latency_ms; return {latency, s.gaps, peak, s.repaired, s.drift_ppm};
}
// On a realtime thread, as a device would: this must hold on a busy machine too.
Heard play(ena_source *source, std::vector<ena_sink *> sinks, int ms, int block = 48) { Heard h{}; ena::realtimeThread("test.device", [&] { h = playHere(source, sinks, ms, 48000, block); }).join(); return h; }
} // namespace

TEST(secure_session_refuses_repeats_and_changes) {
    ena::KeyPair a, b; ena::Key pair{}; pair[0] = 7; auto one = ena::Session::agree(pair, a, b.open, true, 1, 2), two = ena::Session::agree(pair, b, a.open, false, 2, 1);
    std::vector<std::vector<uint8_t>> packets; for (int i = 0; i < 3000; ++i) { std::vector<uint8_t> p(64); p.resize(one.seal(p.data(), &i, 4, 0xEA, 5)); packets.push_back(p); }
    uint8_t plain[64]; int value = 0;
    for (int i : {5, 3, 4, 700, 699}) { CHECK(two.open(plain, packets[i].data(), packets[i].size()), i); std::memcpy(&value, plain, 4); CHECK(value == i, value); }
    for (int i : {5, 3, 700, 699}) CHECK(!two.open(plain, packets[i].data(), packets[i].size()), i);
    CHECK(two.open(plain, packets[701].data(), packets[701].size()), 701); CHECK(two.open(plain, packets[2999].data(), packets[2999].size()), 2999);
    CHECK(!two.open(plain, packets[701].data(), packets[701].size()), 701); CHECK(!two.open(plain, packets[10].data(), packets[10].size()), 10);
    CHECK(two.open(plain, packets[2500].data(), packets[2500].size()), 2500);
    auto broken = packets[2800]; broken.back() ^= 1; CHECK(!two.open(plain, broken.data(), broken.size()), 0); CHECK(two.open(plain, packets[2800].data(), packets[2800].size()), 0);
    pair[0] = 8; auto stranger = ena::Session::agree(pair, b, a.open, false, 2, 1); CHECK(!stranger.open(plain, packets[2801].data(), packets[2801].size()), 0);
    const ena::Key none{}; CHECK(!ena::Session::agree(pair, a, none, true, 1, 2), 0); // a key that would make the secret public
    return {};
}
TEST(pairing_shows_the_same_code_and_connects) {
    Engine a(11, "Studio Mac", freePort()), b(22, "Gaming PC", freePort()); char address[64]; std::snprintf(address, sizeof address, "127.0.0.1:%d", b.port); ena_pair_start(a.e, address);
    CHECK(until(3000, [&] { return a.pairing().phase == ENA_PAIR_COMPARE && b.pairing().phase == ENA_PAIR_COMPARE; }), a.pairing().phase * 10 + b.pairing().phase);
    CHECK(std::strlen(a.pairing().code) == 6, 0); CHECK(!std::strcmp(a.pairing().code, b.pairing().code), 0); CHECK(!std::strcmp(a.pairing().name, "Gaming PC") && !std::strcmp(b.pairing().name, "Studio Mac"), 0); CHECK(b.pairing().incoming && !a.pairing().incoming, 0);
    ena_pair_accept(a.e); pause(400); CHECK(a.pairing().phase == ENA_PAIR_WAITING, a.pairing().phase); CHECK(b.pairing().phase == ENA_PAIR_COMPARE, b.pairing().phase); // one yes is not enough
    ena_pair_accept(b.e); CHECK(until(3000, [&] { return a.pairing().phase == ENA_PAIR_DONE && b.pairing().phase == ENA_PAIR_DONE; }), 0);
    const ena_pairing pa = a.pairing(), pb = b.pairing(); CHECK(!std::memcmp(pa.peer.key, pb.peer.key, 32), 0); CHECK(pa.peer.id == 22 && pb.peer.id == 11, 0);
    a.add(pa.peer); b.add(pb.peer); const uint64_t h = ena_peer_handle(pa.peer.key); CHECK(until(4000, [&] { return a.online(h) && b.online(h); }), a.online(h));
    return {};
}
TEST(pairing_can_be_refused) {
    Engine a(11, "A", freePort()), b(22, "B", freePort()); char address[64]; std::snprintf(address, sizeof address, "127.0.0.1:%d", b.port); ena_pair_start(a.e, address);
    CHECK(until(3000, [&] { return b.pairing().phase == ENA_PAIR_COMPARE; }), 0); ena_pair_cancel(b.e); CHECK(until(3000, [&] { return a.pairing().phase == ENA_PAIR_FAILED; }), a.pairing().phase); return {};
}
// Speaks the protocol by hand, as a program of somebody else in the network could.
namespace {
struct Stranger {
    ena::Socket socket; ena::Address to; Stranger(uint16_t mine, uint16_t theirs) : to{ena::resolve("127.0.0.1", theirs)} { socket.open(mine); }
    void say(const std::vector<uint8_t> &p) { socket.send(to, p.data(), p.size()); }
    int hear(uint8_t *data, size_t size) { ena::Address from; return socket.receive(from, data, size); }
    static std::vector<uint8_t> request(uint64_t id, const uint8_t commitment[32]) { std::vector<uint8_t> p{0xEA, 2, 2, 1}; p.insert(p.end(), reinterpret_cast<uint8_t *>(&id), reinterpret_cast<uint8_t *>(&id) + 8); p.push_back(1); p.push_back('X'); p.insert(p.end(), commitment, commitment + 32); return p; }
    static std::vector<uint8_t> hangUp(const uint8_t commitment[32]) { std::vector<uint8_t> p{0xEA, 2, 2, 5}; p.insert(p.end(), commitment, commitment + 32); return p; }
};
} // namespace
TEST(pairing_numbers_cannot_be_tried_out) {
    Engine b(22, "B", freePort()); Stranger x(freePort(), b.port); uint8_t commitment[32], data[2048]; ena_random(commitment, 32); int answers = 0; const int64_t start = ena_now();
    std::atomic<bool> stop{false}; std::thread ear([&] { while (!stop) if (x.hear(data, sizeof data) > 80 && data[1] == 2 && data[3] == 2) ++answers; });
    while (ena_now() - start < 4'000'000'000) { ++commitment[0]; x.say(Stranger::request(7, commitment)); x.say(Stranger::hangUp(commitment)); pause(2); }
    stop = true; x.say({}); ear.join(); CHECK(answers >= 1 && answers <= 5, answers); return {}; // was thousands
}
TEST(nobody_else_can_step_into_a_pairing) {
    Engine a(900, "A", freePort()); ena_set_visible(a.e, false); Stranger x(freePort(), a.port); char address[64]; std::snprintf(address, sizeof address, "127.0.0.1:%d", freePort()); ena_pair_start(a.e, address); pause(100);
    uint8_t commitment[32]; ena_random(commitment, 32); for (int i = 0; i < 50; ++i) { x.say(Stranger::request(1, commitment)); pause(5); }
    CHECK(!a.pairing().incoming && a.pairing().phase == ENA_PAIR_CALLING, a.pairing().phase); return {};
}
TEST(a_recorded_greeting_sent_again_does_not_block_the_real_one) {
    uint8_t key[32], data[2048]; ena_random(key, 32); const uint64_t h = ena_peer_handle(key); Engine b(2, "B", freePort()); b.add(known(key, "A", 1, 0)); Stranger x(freePort(), b.port); std::vector<uint8_t> recorded;
    { Engine a(1, "A", freePort()); a.add(known(key, "B", 2, 0)); a.peers.clear(); a.add(known(key, "B", 2, freePort())); Stranger y(uint16_t(std::atoi(std::strchr(a.peers[0].address, ':') + 1)), b.port);
      CHECK(until(4000, [&] { const int n = y.hear(data, sizeof data); if (n > 2 && data[1] == 3) recorded.assign(data, data + n); return !recorded.empty(); }), 0); }
    std::atomic<bool> stop{false}; std::thread again([&] { while (!stop) { x.say(recorded); std::this_thread::sleep_for(std::chrono::microseconds(200)); } });
    Engine a(1, "A", freePort()); a.add(known(key, "B", 2, b.port)); const bool there = until(3000, [&] { return a.online(h) && b.online(h); }); stop = true; again.join(); CHECK(there, 0); return {};
}
TEST(only_one_side_needs_an_address_and_wrong_keys_stay_out) {
    uint8_t key[32], other[32]; ena_random(key, 32); ena_random(other, 32); Engine a(1, "A", freePort()), b(2, "B", freePort()), c(3, "C", freePort());
    a.add(known(key, "B", 0, b.port)); b.add(known(key, "A", 0, 0)); c.add(known(other, "B", 2, b.port)); const uint64_t h = ena_peer_handle(key); // id 0: a pairing taken over from version 1
    CHECK(until(4000, [&] { return a.online(h) && b.online(h); }), 0); ena_peer_info i[1]; ena_peers(a.e, i, 1); CHECK(i[0].peer.id == 2, i[0].peer.id); pause(300); CHECK(!c.online(ena_peer_handle(other)), 0); return {};
}
TEST(state_text_arrives_whole_and_in_the_newest_version) {
    uint8_t key[32]; ena_random(key, 32); Engine a(1, "A", freePort()), b(2, "B", freePort()); a.add(known(key, "B", 2, b.port)); b.add(known(key, "A", 1, a.port)); const uint64_t h = ena_peer_handle(key);
    std::string big; for (int i = 0; big.size() < 9000; ++i) big += std::to_string(i) + ","; ena_set_state(a.e, h, "old", 3); ena_set_state(a.e, h, big.data(), int(big.size())); std::vector<char> got(16384);
    CHECK(until(5000, [&] { const int n = ena_peer_state(b.e, h, got.data(), int(got.size())); return std::string(got.data(), size_t(n)) == big; }), 0);
    ena_set_state(a.e, h, "{}", 2); CHECK(until(3000, [&] { return ena_peer_state(b.e, h, got.data(), int(got.size())) == 2; }), 0); return {};
}
TEST(audio_reaches_two_computers_with_low_latency) {
    uint8_t k1[32], k2[32]; ena_random(k1, 32); ena_random(k2, 32); Engine a(1, "A", freePort()), b(2, "B", freePort()), c(3, "C", freePort());
    a.add(known(k1, "B", 2, b.port)); a.add(known(k2, "C", 3, c.port)); b.add(known(k1, "A", 1, 0)); c.add(known(k2, "A", 1, 0)); const uint64_t hb = ena_peer_handle(k1), hc = ena_peer_handle(k2);
    CHECK(until(4000, [&] { return a.online(hb) && a.online(hc) && b.online(hb) && c.online(hc); }), 0);
    auto *source = ena_source_create(a.e, 2, 48000); const uint64_t both[] = {hb, hc}; ena_source_targets(source, both, 2); auto *sb = ena_sink_create(b.e, hb, 2, 48000, ENA_BALANCED), *sc = ena_sink_create(c.e, hc, 2, 48000, ENA_BALANCED);
    const Heard h = play(source, {sb, sc}, 3000); CHECK(h.peak > 0.2 && h.peak < 0.3, h.peak); CHECK(h.latency > 1 && h.latency < 25, h.latency); double rate = 0; CHECK(ena_incoming(c.e, hc, 2, &rate) && rate == 48000, rate);
    ena_source_targets(source, both, 1); pause(100); play(source, {sb}, 1300); CHECK(!ena_incoming(c.e, hc, 2, nullptr), 0); CHECK(ena_incoming(b.e, hb, 2, nullptr), 0); // C was switched off, B goes on
    ena_source_destroy(source); ena_sink_destroy(sb); ena_sink_destroy(sc); return {};
}
TEST(a_large_device_block_is_taken_in_one_piece) {
    uint8_t key[32]; ena_random(key, 32); Engine a(1, "A", freePort()), b(2, "B", freePort()); a.add(known(key, "B", 2, b.port)); b.add(known(key, "A", 1, 0)); const uint64_t h = ena_peer_handle(key); CHECK(until(4000, [&] { return a.online(h) && b.online(h); }), 0);
    auto *source = ena_source_create(a.e, 0, 48000); ena_source_targets(source, &h, 1); auto *sink = ena_sink_create(b.e, h, 0, 48000, ENA_STEADY);
    const Heard r = play(source, {sink}, 3000, 2048); ena_source_destroy(source); ena_sink_destroy(sink); CHECK(r.peak > 0.2, r.peak); CHECK(r.gaps == 0, r.gaps); CHECK(r.repaired == 0, r.repaired); return {};
}
// A way between two engines with a delay of its own. `late` adds some, `cut` loses everything.
struct Way {
    ena::Socket socket; ena::Address a, b; std::atomic<int64_t> delay, late{0}; std::atomic<bool> cut{false}, stop{false}; std::atomic<int> audio{0};
    struct Item { int64_t due; ena::Address to; std::vector<uint8_t> data; }; std::mutex lock; std::deque<Item> items; std::thread in, out; uint16_t port;
    Way(uint16_t from, uint16_t to, double ms) : a(ena::resolve("127.0.0.1", from)), b(ena::resolve("127.0.0.1", to)), delay(int64_t(ms * 1e6)), port(freePort()) {
        socket.open(port);
        in = ena::realtimeThread("test.way.in", [this] { std::vector<uint8_t> d(2048); while (!stop) { ena::Address who; const int n = socket.receive(who, d.data(), d.size()); if (n <= 0 || cut) continue; if (n > 300) ++audio; if (delay + late == 0) { socket.send(who == a ? b : a, d.data(), size_t(n)); continue; } std::lock_guard hold(lock); items.push_back({ena_now() + delay + late, who == a ? b : a, {d.begin(), d.begin() + n}}); } });
        out = ena::realtimeThread("test.way.out", [this] { while (!stop) { { std::lock_guard hold(lock); while (!items.empty() && items.front().due <= ena_now()) { socket.send(items.front().to, items.front().data.data(), items.front().data.size()); items.pop_front(); } } std::this_thread::sleep_for(std::chrono::microseconds(100)); } });
    }
    void show(uint64_t id) { std::vector<uint8_t> p{0xEA, 1, 2, 1}; p.insert(p.end(), reinterpret_cast<uint8_t *>(&id), reinterpret_cast<uint8_t *>(&id) + 8); p.push_back(1); p.push_back('B'); socket.send(a, p.data(), p.size()); } // the beacon of B, coming this way
    ~Way() { stop = true; in.join(); out.join(); }
};
TEST(sound_stays_on_the_cable_when_packets_come_late_for_a_moment) {
    uint8_t key[32]; ena_random(key, 32); Engine a(1, "A", freePort()), b(2, "B", freePort()); Way cable(a.port, b.port, 0), wifi(a.port, b.port, 3); a.add(known(key, "B", 2, cable.port)); b.add(known(key, "A", 1, 0)); const uint64_t h = ena_peer_handle(key);
    CHECK(until(4000, [&] { return a.online(h) && b.online(h); }), 0); auto *source = ena_source_create(a.e, 0, 48000); ena_source_targets(source, &h, 1); auto *sink = ena_sink_create(b.e, h, 0, 48000, ENA_FASTEST);
    std::atomic<bool> stop{false}; std::thread device([&] { while (!stop) play(source, {sink}, 200); }); wifi.show(2); pause(2500);
    for (int i = 0; i < 6; ++i) { wifi.show(2); cable.late = 25'000'000; pause(700); cable.late = 0; pause(800); }
    const int strayed = wifi.audio; cable.cut = true; pause(3500); const int fallback = wifi.audio - strayed; cable.cut = false; wifi.show(2); pause(3500); const int before = wifi.audio; pause(1000); const int after = wifi.audio - before; stop = true; device.join();
    ena_source_destroy(source); ena_sink_destroy(sink); CHECK(strayed == 0, strayed); CHECK(fallback > 500, fallback); CHECK(after == 0, after); return {}; // the Wi-Fi is for when the cable is gone
}
TEST(a_restarted_computer_comes_back) {
    uint8_t key[32]; ena_random(key, 32); const uint16_t pa = freePort(), pb = freePort(); Engine a(1, "A", pa); a.add(known(key, "B", 2, pb)); const uint64_t h = ena_peer_handle(key); auto *source = ena_source_create(a.e, 0, 48000); ena_source_targets(source, &h, 1);
    for (int round = 0; round < 3; ++round) {
        Engine b(2, "B", pb); b.add(known(key, "A", 1, pa)); CHECK(until(5000, [&] { return b.online(h) && a.online(h); }), round);
        auto *sink = ena_sink_create(b.e, h, 0, 48000, ENA_BALANCED); const Heard heard = play(source, {sink}, 1200); ena_sink_destroy(sink); CHECK(heard.peak > 0.2, heard.peak);
    }
    ena_source_destroy(source); return {};
}
TEST(a_source_knows_when_each_frame_was_captured) {
    Engine a(1, "A", freePort()); auto *s = ena_source_create(a.e, 0, 48000); float in[32] = {}; const int64_t start = ena_now() - 1000000000;
    for (int i = 0; i < 3000; ++i) ena_source_write(s, in, in + 1, 2, 16, start + int64_t(i * 16 * 1e9 / 48000));
    for (uint64_t frame : {100, 20000, 32500, 47000, 47999, 48100}) { const double off = double(s->timeOf(frame) - start) / 1e6 - double(frame) / 48; CHECK(std::fabs(off) < 0.01, off); }
    std::atomic<bool> stop{false}; std::thread writer([&] { for (int i = 3000; !stop; ++i) ena_source_write(s, in, in + 1, 2, 16, start + int64_t(i * 16 * 1e9 / 48000)); }); double worst = 0;
    for (int i = 0; i < 200000; ++i) { const uint64_t head = s->head, frame = head - 16 * 1020; worst = std::max(worst, std::fabs(double(s->timeOf(frame) - start) / 1e6 - double(frame) / 48)); } stop = true; writer.join(); CHECK(worst < 0.01, worst);
    const uint16_t before = s->epoch; ena_source_destroy(s); s = ena_source_create(a.e, 0, 44100); const int step = int16_t(s->epoch - before); CHECK(step == 1 || step == 2, step); ena_source_destroy(s); return {};
}
TEST(quitting_does_not_wait_for_a_name_nobody_has) {
    uint8_t key[32]; ena_random(key, 32); ena_peer p = known(key, "B", 2, 0); std::strcpy(p.address, "nobody-has-this-name.local"); int64_t began; { Engine a(1, "A", freePort()); a.add(p); ena_pair_start(a.e, "nobody-has-this-either.local"); pause(150); began = ena_now(); }
    const double ms = double(ena_now() - began) / 1e6; CHECK(ms < 400, ms); return {};
}
