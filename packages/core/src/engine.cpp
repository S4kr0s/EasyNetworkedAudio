// Finds other computers, pairs with them, keeps an encrypted session with each, and moves audio.
//
// Every packet starts with 0xEA and a type. Handshakes are sealed with the pair's shared key and carry fresh X25519 keys,
// so each session has its own keys and old recordings stay useless. Data packets are sealed with the session's keys.
#include "engine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace ena;

namespace {
constexpr uint8_t kMagic = 0xEA;
enum Type : uint8_t { kBeacon = 1, kPair, kInit, kAnswer, kData };
enum Inner : uint8_t { kPing = 1, kPong, kAudio, kState };
enum Step : uint8_t { kRequest = 1, kReply, kReveal, kConfirm, kCancel };
constexpr int64_t kSilence = 2500 * kMs;           // offline after this long without a packet
constexpr unsigned kChunk = 80;                    // frames; new audio plus an equal repeat stay below 1400 bytes
constexpr size_t kStatePart = 1000, kStateLimit = 16384;

class Writer {
  public:
    std::vector<uint8_t> bytes;
    template <class T> Writer &put(T v) { const auto *p = reinterpret_cast<const uint8_t *>(&v); bytes.insert(bytes.end(), p, p + sizeof v); return *this; }
    Writer &raw(const void *p, size_t n) { const auto *b = static_cast<const uint8_t *>(p); bytes.insert(bytes.end(), b, b + n); return *this; }
    Writer &text(const std::string &s) { const uint8_t n = uint8_t(std::min<size_t>(s.size(), ENA_TEXT - 1)); put(n); return raw(s.data(), n); }
};
class Reader {
  public:
    Reader(const uint8_t *d, size_t n) : at(d), left(n) {}
    template <class T> T get() { T v{}; raw(&v, sizeof v); return v; }
    void raw(void *out, size_t n) { if (n > left) { ok = false; left = 0; std::memset(out, 0, n); return; } std::memcpy(out, at, n); at += n; left -= n; }
    std::string text() { char b[256]; const uint8_t n = get<uint8_t>(); raw(b, n); return ok ? clean({b, n}) : ""; }
    const uint8_t *at; size_t left; bool ok = true;

  private:
    // Names come from strangers: no control characters, and never longer than our own fields.
    static std::string clean(std::string s) { std::string r; for (char c : s) if (uint8_t(c) >= 32 && c != 127) r += c; while (r.size() >= ENA_TEXT || (!r.empty() && r.size() == ENA_TEXT - 1 && (r.back() & 0x80))) r.pop_back(); return r; }
};
void copyText(char (&out)[ENA_TEXT], const std::string &s) { std::memset(out, 0, ENA_TEXT); std::memcpy(out, s.data(), std::min<size_t>(s.size(), ENA_TEXT - 1)); }
std::string addressText(const Address &a) { return a.port == ENA_PORT ? a.text() : a.text() + ":" + std::to_string(a.port); }
Address parseAddress(const std::string &text) {
    const auto colon = text.rfind(':'); if (colon == std::string::npos) return resolve(text, ENA_PORT);
    const int port = std::atoi(text.c_str() + colon + 1); return port > 0 && port < 65536 ? resolve(text.substr(0, colon), uint16_t(port)) : Address{};
}
uint32_t freshTag() { uint32_t t = 0; while (!t) randomBytes(&t, 4); return t; }
void raise(std::atomic<float> &peak, float v) { if (v > peak.load(std::memory_order_relaxed)) peak.store(v, std::memory_order_relaxed); }
PlayoutPolicy policyFor(ena_mode mode) {
    switch (mode) {
    case ENA_FASTEST: return {0.0003, 0.020, 1};
    case ENA_BALANCED: return {0.0015, 0.050};
    default: return {0.012, 0.150};
    }
}
} // namespace

// ---- Audio in

int64_t ena_source::timeOf(uint64_t frame) const {
    uint64_t first = 0; int64_t time = 0;
    for (int tries = 0; !time && tries < 8; ++tries) { // again if the writer went all the way round and is in the newest one right now
        const uint64_t count = blockCount.load(std::memory_order_acquire); if (!count) break;
        for (uint64_t n = count; n > 0 && count - n < kBlocks; --n) { // from the newest back to the one that holds the frame, or the oldest we still know
            const Block &b = blocks[(n - 1) % kBlocks]; const uint64_t f = b.first.load(std::memory_order_acquire); const int64_t t = b.time.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire); if (f == UINT64_MAX || b.first.load(std::memory_order_relaxed) != f || (time && f >= first)) break; // just overwritten
            first = f; time = t; if (f <= frame) break;
        }
    }
    return (time ? time : now()) + int64_t((double(frame) - double(first)) * (time ? 1e9 / rate : 0));
}

void ena_source_write(ena_source *s, const float *left, const float *right, int stride, int frames, int64_t time) {
    if (!s || frames <= 0 || !left || !right) return;
    const uint64_t head = s->head.load(std::memory_order_relaxed);
    if (head + frames - s->slowest.load(std::memory_order_acquire) > ena_source::kRing / 2) { s->dropped.fetch_add(uint64_t(frames), std::memory_order_relaxed); }
    float l = 0, r = 0;
    for (int i = 0; i < frames; ++i) {
        const float a = left[i * stride], b = right[i * stride], both[2] = {a, b}; uint64_t bits; std::memcpy(&bits, both, 8);
        s->ring[(head + i) & ena_source::kMask].store(bits, std::memory_order_relaxed); l = std::max(l, std::fabs(a)); r = std::max(r, std::fabs(b));
    }
    raise(s->left, l); raise(s->right, r);
    const uint64_t count = s->blockCount.load(std::memory_order_relaxed); auto &block = s->blocks[count % ena_source::kBlocks];
    block.first.store(UINT64_MAX, std::memory_order_relaxed); std::atomic_thread_fence(std::memory_order_release);
    block.time.store(time, std::memory_order_relaxed); block.first.store(head, std::memory_order_release); s->blockCount.store(count + 1, std::memory_order_release);
    s->head.store(head + frames, std::memory_order_release); s->engine->wake.signal();
}

void ena_engine::sendLoop() {
    struct Packet { Address to; size_t size; uint8_t data[1500]; }; std::vector<Packet> out(64);
    while (!stopping) {
        wake.wait(100); size_t count;
        do {
            count = 0;
            {
                std::lock_guard hold(lock);
                for (auto *s : sources) {
                    const uint64_t head = s->head.load(std::memory_order_acquire); uint64_t slowest = head;
                    for (auto &target : s->targets) {
                        Peer *p = find(target.peer); if (!p || !p->online || p->path < 0) { target.next = head; continue; }
                        if (head - target.next > ena_source::kRing / 4) target.next = head - kChunk; // stopped for too long: only fresh audio matters
                        const bool wireless = p->wireless(); const unsigned least = wireless ? unsigned(s->rate * 0.0025) : 1; // fewer, larger packets where air time is scarce
                        while (head - target.next >= least && count < out.size()) {
                            const unsigned n = unsigned(std::min<uint64_t>(head - target.next, kChunk)); const uint64_t back = wireless ? std::max<uint64_t>(n, uint64_t(s->rate * 0.005)) : n, first = target.next;
                            const unsigned repeat = first >= back ? n : 0; uint8_t plain[28 + kChunk * 16];
                            plain[0] = kAudio; plain[1] = uint8_t(s->stream); std::memcpy(plain + 2, &s->epoch, 2); const uint32_t rate = uint32_t(s->rate); std::memcpy(plain + 4, &rate, 4);
                            const int64_t time = s->timeOf(first); std::memcpy(plain + 8, &first, 8); std::memcpy(plain + 16, &time, 8);
                            plain[24] = uint8_t(n); plain[25] = uint8_t(repeat); const uint16_t back16 = uint16_t(back); std::memcpy(plain + 26, &back16, 2);
                            auto *pcm = plain + 28;
                            auto copy = [&](uint64_t from, unsigned frames) { for (unsigned i = 0; i < frames; ++i, pcm += 8) { const uint64_t bits = s->ring[(from + i) & ena_source::kMask].load(std::memory_order_relaxed); std::memcpy(pcm, &bits, 8); } };
                            copy(first, n); if (repeat) copy(first - back, repeat);
                            Packet &packet = out[count++]; packet.to = p->paths[size_t(p->path)].address; packet.size = p->current.seal(packet.data, plain, size_t(pcm - plain), kMagic, kData);
                            target.next += n; s->packets.fetch_add(1, std::memory_order_relaxed);
                        }
                        slowest = std::min(slowest, target.next);
                    }
                    s->slowest.store(slowest, std::memory_order_release);
                }
            }
            for (size_t i = 0; i < count; ++i) if (const int e = socket.send(out[i].to, out[i].data, out[i].size)) networkError = e;
        } while (count == out.size());
    }
}

// ---- Audio out

void ena_sink::start(double sourceRate, uint16_t newEpoch) {
    auto *old = playout.exchange(new Playout(sourceRate, rate, policyFor(mode))); epoch = newEpoch; if (old) retired.push_back(old);
}
ena_sink::~ena_sink() { delete playout.load(); for (auto *r : retired) delete r; }

void ena_sink_read(ena_sink *s, float *left, float *right, int stride, int frames, int64_t time, bool add) {
    if (!s || !left || !right) return;
    Playout *p; do s->reading = p = s->playout; while (p != s->playout); // from here on nobody deletes it
    const int64_t asked = now(); float l = 0, r = 0;
    for (int done = 0; done < frames;) {
        const int n = p ? std::min(frames - done, int(Playout::kBlock)) : frames - done; float *x = s->scratch.data(); // a block in one piece: all of it is needed now
        if (p) p->read(x, unsigned(n), asked, time + int64_t(done * 1e9 / s->rate));
        const float goal = s->gain.load(std::memory_order_relaxed);
        for (int i = 0; i < n; ++i) {
            s->smooth += 0.002f * (goal - s->smooth); const float a = p ? x[2 * i] * s->smooth : 0, b = p ? x[2 * i + 1] * s->smooth : 0; const int at = (done + i) * stride;
            if (add) { left[at] += a; right[at] += b; } else { left[at] = a; right[at] = b; }
            l = std::max(l, std::fabs(a)); r = std::max(r, std::fabs(b));
        }
        done += n;
    }
    s->reading = nullptr; raise(s->left, l); raise(s->right, r);
}

void ena_engine::handleAudio(Peer &p, const uint8_t *plain, size_t size, int64_t arrived) {
    if (size < 28) return;
    Reader in(plain + 1, size - 1); const unsigned stream = in.get<uint8_t>(); const uint16_t epoch = in.get<uint16_t>(); const uint32_t rate = in.get<uint32_t>();
    const uint64_t first = in.get<uint64_t>(); const int64_t time = in.get<int64_t>(); const unsigned n = in.get<uint8_t>(), repeat = in.get<uint8_t>(), back = in.get<uint16_t>();
    if (stream >= ENA_MAX_STREAMS || rate < 8000 || rate > 192000 || !n || in.left != size_t(n + repeat) * 8 || first > (1ull << 52) || (repeat && back > first)) return;
    Incoming &i = p.incoming[stream];
    if (i.epoch != epoch) { if (i.heard && arrived - i.heard < 300 * kMs && int16_t(epoch - i.epoch) < 0) return; i.epoch = epoch; } // a late packet of the stream before
    i.rate = rate; i.heard = arrived; if (!i.sink) return;
    if (const Playout *old = i.sink->playout.load(std::memory_order_relaxed); i.sink->epoch != epoch || !old || old->sourceRate != rate) { if (i.sink->retired.size() > 4) return; i.sink->start(rate, epoch); }
    Playout *out = i.sink->playout.load(std::memory_order_relaxed);
    float pcm[2 * 255]; std::memcpy(pcm, in.at, size_t(n) * 8);
    if (p.clocks) out->setCapture(first, time - int64_t(p.offset));
    out->write(first, pcm, n, arrived);
    if (repeat) { std::memcpy(pcm, in.at + size_t(n) * 8, size_t(repeat) * 8); out->write(first - back, pcm, repeat, 0); }
}

// ---- Sessions

ena_engine::Peer *ena_engine::find(uint64_t handle) { for (auto &p : peers) if (p->handle == handle) return p.get(); return nullptr; }

void ena_engine::raw(const Address &to, const void *data, size_t size) { if (to) { if (const int e = socket.send(to, data, size)) networkError = e; else networkError = 0; } }

void ena_engine::transmit(Peer &p, const void *plain, size_t size, int path) {
    if (path < 0) path = p.path; if (!p.current || path < 0 || size > 1400) return;
    uint8_t packet[1500]; raw(p.paths[size_t(path)].address, packet, p.current.seal(packet, plain, size, kMagic, kData));
}

int ena_engine::pathFor(Peer &p, const Address &a) {
    for (size_t i = 0; i < p.paths.size(); ++i) if (p.paths[i].address == a) return int(i);
    if (p.paths.size() >= 8) { int oldest = p.path == 0 ? 1 : 0; for (int i = 0; i < int(p.paths.size()); ++i) if (i != p.path && p.paths[size_t(i)].heard < p.paths[size_t(oldest)].heard) oldest = i; p.paths[size_t(oldest)] = {a}; return oldest; }
    p.paths.push_back({a}); return int(p.paths.size() - 1);
}

void ena_engine::drop(Peer &p) {
    p.current = p.previous = {}; for (auto &o : p.offers) o = {}; p.online = false; p.path = -1; p.paths.clear(); p.clocks = 0; p.rtt = 0; p.versionAcked = p.versionIn = p.versionParts = 0; p.stateIn.clear(); p.attempt.reset();
    for (auto &i : p.incoming) i.heard = 0;
}

// Sealed greeting: who I am, a fresh public key, and the tag I want to see on packets for me.
static std::vector<uint8_t> greeting(uint8_t type, const void *address, size_t addressSize, const ena_peer &peer, uint64_t id, const Key &open, uint32_t tag, uint64_t echo) {
    Writer w; w.put(kMagic).put(type).raw(address, addressSize); const size_t header = w.bytes.size();
    Writer inside; inside.put(id).raw(open.data(), 32).put(tag).put(echo);
    uint8_t nonce[24], mac[16]; randomBytes(nonce, 24); std::vector<uint8_t> sealed(inside.bytes.size());
    crypto_aead_lock(sealed.data(), mac, peer.key, nonce, w.bytes.data(), header, inside.bytes.data(), inside.bytes.size());
    return w.raw(nonce, 24).raw(mac, 16).raw(sealed.data(), sealed.size()).bytes;
}
struct Greeting { uint64_t id; Key open; uint32_t tag; uint64_t echo; };
static bool readGreeting(const uint8_t *data, size_t size, size_t header, const ena_peer &peer, Greeting &out) {
    constexpr size_t inside = 8 + 32 + 4 + 8; if (size != header + 40 + inside) return false;
    uint8_t plain[inside]; if (crypto_aead_unlock(plain, data + header + 24, peer.key, data + header, data, header, data + header + 40, inside) != 0) return false;
    Reader r(plain, inside); out.id = r.get<uint64_t>(); r.raw(out.open.data(), 32); out.tag = r.get<uint32_t>(); out.echo = r.get<uint64_t>(); return out.tag != 0;
}
static uint64_t short64(const Key &k) { uint64_t v; std::memcpy(&v, k.data(), 8); return v; }

void ena_engine::connect(Peer &p, int64_t t) {
    if (t - p.attemptSent < 500 * kMs) return;
    if (!p.attempt || t - p.attemptMade > 5000 * kMs) {
        p.attempt = std::make_unique<KeyPair>(); p.attemptTag = freshTag(); p.attemptMade = t;
        p.attemptPacket = greeting(kInit, &p.handle, 8, p.info, id, p.attempt->open, p.attemptTag, 0);
    }
    p.attemptSent = t; std::vector<Address> tries; auto add = [&](const Address &a) { if (a && std::find(tries.begin(), tries.end(), a) == tries.end()) tries.push_back(a); };
    add(p.hint);
    for (auto &n : nearby) if (n.id == p.info.id || (!p.info.id && std::none_of(peers.begin(), peers.end(), [&](auto &o) { return o->info.id == n.id; }))) add(n.address);
    for (auto &a : tries) raw(a, p.attemptPacket.data(), p.attemptPacket.size());
}

void ena_engine::handleInit(const Address &from, const uint8_t *data, size_t size) {
    if (size < 10) return;
    uint64_t handle; std::memcpy(&handle, data + 2, 8); Peer *p = find(handle); Greeting g; if (!p || !readGreeting(data, size, 10, p->info, g) || g.id == id) return;
    Peer::Offer *offer = nullptr, *oldest = p->offers; int64_t newest = 0; const int64_t t = now();
    for (auto &o : p->offers) { if (!o.answer.empty() && o.open == g.open) offer = &o; if (o.made < oldest->made) oldest = &o; newest = std::max(newest, o.made); }
    if (!offer) {
        if (newest && t - newest < 20 * kMs) return; // the question is repeated anyway
        KeyPair mine; const uint32_t tag = freshTag(); auto s = Session::agree(*reinterpret_cast<const Key *>(p->info.key), mine, g.open, false, tag, g.tag); if (!s) return;
        offer = oldest; *offer = {s, g.open, greeting(kAnswer, &g.tag, 4, p->info, id, mine.open, tag, short64(g.open)), t}; p->info.id = g.id;
    }
    raw(from, offer->answer.data(), offer->answer.size());
}

void ena_engine::handleAnswer(const Address &from, const uint8_t *data, size_t size) {
    if (size < 6) return;
    uint32_t tag; std::memcpy(&tag, data + 2, 4);
    for (auto &p : peers) {
        Greeting g; if (!p->attempt || p->attemptTag != tag || !readGreeting(data, size, 6, p->info, g) || g.echo != short64(p->attempt->open)) continue;
        auto s = Session::agree(*reinterpret_cast<const Key *>(p->info.key), *p->attempt, g.open, true, tag, g.tag); if (!s) return;
        if (p->current) p->previous = p->current;
        p->current = s; p->attempt.reset(); p->info.id = g.id;
        if (!p->online || p->path < 0) p->path = pathFor(*p, from);
        const int64_t t = now(); for (int i = 0; i < 3; ++i) ping(*p, p->path, t); return; // the first packet makes the other side switch over
    }
}

void ena_engine::ping(Peer &p, int path, int64_t t) {
    Writer w; w.put(uint8_t(kPing)).put(t).put(uint8_t(path)).put(uint8_t(p.localWireless)).put(p.versionIn);
    p.paths[size_t(path)].asked = t; transmit(p, w.bytes.data(), w.bytes.size(), path);
}

void ena_engine::handleData(const Address &from, const uint8_t *data, size_t size, int64_t arrived) {
    if (size > 1500) return;
    uint32_t tag; std::memcpy(&tag, data + 2, 4); uint8_t plain[1500];
    for (auto &owner : peers) {
        Peer &p = *owner; Session *s = p.current.localTag == tag ? &p.current : p.previous.localTag == tag ? &p.previous : nullptr, *offered = nullptr;
        if (!s) for (auto &o : p.offers) if (o.session && o.session.localTag == tag) s = offered = &o.session;
        if (!s || !*s) continue;
        if (!s->open(plain, data, size)) return;
        if (offered) { p.previous = p.current; p.current = *offered; *offered = {}; if (!p.online) p.attempt.reset(); }
        const int path = pathFor(p, from); Path &here = p.paths[size_t(path)];
        if (p.path < 0 || arrived - p.paths[size_t(p.path)].heard > 1000 * kMs) p.path = path;
        here.heard = p.heard = arrived; if (!p.online) { p.online = true; p.onlineSince = arrived; p.lastPing = 0; p.wirelessChecked = 0; copyText(p.info.address, addressText(from)); }
        const size_t n = size - Session::kHeader - Session::kTag; Reader in(plain + 1, n - 1);
        switch (plain[0]) {
        case kAudio: handleAudio(p, plain, n, arrived); break;
        case kPing: {
            const int64_t theirs = in.get<int64_t>(); const uint8_t which = in.get<uint8_t>(), wireless = in.get<uint8_t>(); const uint32_t have = in.get<uint32_t>(); if (!in.ok) return;
            p.remoteWireless = wireless; p.versionAcked = have;
            Writer w; w.put(uint8_t(kPong)).put(theirs).put(which).put(arrived).put(p.versionIn).put(now()); transmit(p, w.bytes.data(), w.bytes.size(), path); break;
        }
        case kPong: {
            const int64_t sent = in.get<int64_t>(); const uint8_t which = in.get<uint8_t>(); const int64_t got = in.get<int64_t>(); const uint32_t have = in.get<uint32_t>(); const int64_t back = in.get<int64_t>();
            const double rtt = (double(arrived) - double(sent)) - (double(back) - double(got)); if (!in.ok || rtt < 0 || rtt > 5e9 || which >= p.paths.size()) return;
            p.versionAcked = have; Path &asked = p.paths[which]; asked.rtt = asked.rtt == 0 ? rtt : asked.rtt * 0.8 + rtt * 0.2; asked.heard = arrived; asked.trips[asked.count++ % 48] = {arrived, rtt};
            if (int(which) == p.path) {
                p.rtt = asked.rtt; p.clock[p.clocks++ % 16] = {arrived, rtt, ((double(got) - double(sent)) + (double(back) - double(arrived))) / 2};
                const Peer::Clock *best = &p.clock[0]; for (int i = 1; i < std::min(p.clocks, 16); ++i) if (p.clock[i].rtt < best->rtt) best = &p.clock[i];
                p.offset = best->offset; // the fastest answer was delayed least, so it tells the time best
            } else if (p.path >= 0 && asked.best(arrived, 1) < 0.6 * p.paths[size_t(p.path)].best(arrived, 4)) { // best against best: a few late packets on the cable must not move the sound to Wi-Fi
                p.path = which; p.clocks = 0; copyText(p.info.address, addressText(asked.address)); }
            break;
        }
        case kState: {
            const uint32_t version = in.get<uint32_t>(); const size_t total = in.get<uint16_t>(), offset = in.get<uint16_t>(); if (!in.ok || total > kStateLimit || offset + in.left > total || version == p.versionIn) return;
            if (version != p.versionParts) { p.versionParts = version; p.partsHave = 0; p.stateParts.assign(total, '\0'); }
            if (offset != p.partsHave || p.stateParts.size() != total) return; // parts are repeated until they came in order
            std::memcpy(p.stateParts.data() + offset, in.at, in.left); p.partsHave += in.left;
            if (p.partsHave == total) { p.stateIn = p.stateParts; p.versionIn = version; Writer w; w.put(uint8_t(kPing)).put(now()).put(uint8_t(path)).put(uint8_t(p.localWireless)).put(p.versionIn); transmit(p, w.bytes.data(), w.bytes.size(), path); }
            break;
        }
        default: break;
        }
        return;
    }
}

// ---- Discovery

std::vector<uint8_t> ena_engine::beacon(bool reply) const { return Writer().put(kMagic).put(uint8_t(kBeacon)).put(uint8_t(2)).put(uint8_t(reply)).put(id).text(visible ? name : "").bytes; }

void ena_engine::handleBeacon(const Address &from, const uint8_t *data, size_t size) {
    Reader in(data + 2, size - 2); const uint8_t version = in.get<uint8_t>(), reply = in.get<uint8_t>(); const uint64_t who = in.get<uint64_t>(); const std::string called = in.text();
    if (!in.ok || version != 2 || who == id || !who) return;
    const int64_t t = now(); auto known = std::find_if(nearby.begin(), nearby.end(), [&](auto &n) { return n.id == who && n.address == from; });
    if (known != nearby.end()) { known->heard = t; known->name = called; }
    else {
        if (nearby.size() >= 64 || std::count_if(nearby.begin(), nearby.end(), [&](auto &n) { return n.address.ip == from.ip; }) >= 4) return;
        nearby.push_back({who, called, from, t}); if (!reply) { const auto b = beacon(true); raw(from, b.data(), b.size()); }
        for (auto &p : peers) if (!p->online) p->attemptSent = 0;
    }
}

// ---- Pairing: A commits to its key, B shows its key, A reveals. Both screens then show six digits computed from everything.
// Someone in the middle would have to guess the digits before seeing the other side's key.

void ena_engine::sendPair(uint8_t step, bool ask) {
    Writer w; w.put(kMagic).put(uint8_t(kPair)).put(uint8_t(2)).put(step); const Pair &p = pair;
    switch (step) {
    case kRequest: w.put(id).text(name).raw(p.commitment, 32); break;
    case kReply: w.put(id).text(name).raw(p.commitment, 32).raw(p.mine.open.data(), 32).raw(p.nonce, 16); break;
    case kReveal: w.raw(p.mine.open.data(), 32).raw(p.nonce, 16); break;
    case kConfirm: { uint8_t proof[16]; hash(proof, 16, {label("ena2 confirm"), {p.key.data(), 32}, {&id, 8}}); w.put(uint8_t(ask)).raw(proof, 16); break; }
    default: w.raw(p.commitment, 32); break;
    }
    pair.sent = now(); raw(p.address, w.bytes.data(), w.bytes.size());
}

void ena_engine::finishKeys() {
    Pair &p = pair; Key shared; if (!p.mine.with(p.theirs, shared)) { p.fail(); return; }
     const Key &a = p.incoming ? p.theirs : p.mine.open, &b = p.incoming ? p.mine.open : p.theirs;
    const uint8_t *na = p.incoming ? p.theirNonce : p.nonce, *nb = p.incoming ? p.nonce : p.theirNonce; const uint64_t ia = p.incoming ? p.theirId : id, ib = p.incoming ? id : p.theirId;
    hash(p.key.data(), 32, {label("ena2 pair"), {shared.data(), 32}, {a.data(), 32}, {b.data(), 32}}); crypto_wipe(shared.data(), 32);
    uint8_t digest[8]; hash(digest, 8, {label("ena2 code"), {a.data(), 32}, {b.data(), 32}, {na, 16}, {nb, 16}, {&ia, 8}, {&ib, 8}}); uint64_t v; std::memcpy(&v, digest, 8);
    std::snprintf(p.code, sizeof p.code, "%06u", unsigned(v % 1000000)); p.haveKey = true; p.phase = ENA_PAIR_COMPARE;
}

void ena_engine::handlePair(const Address &from, const uint8_t *data, size_t size) {
    if (size < 4 || data[2] != 2) return;
    Reader in(data + 4, size - 4); const uint8_t step = data[3]; const int64_t t = now(); const bool busy = pair.open();
    if (step == kRequest) {
        const uint64_t who = in.get<uint64_t>(); const std::string called = in.text(); uint8_t commitment[32]; in.raw(commitment, 32); if (!in.ok || !who || who == id) return;
        if (busy && pair.incoming && pair.address == from && std::memcmp(commitment, pair.commitment, 32) == 0) { if (!pair.haveKey) sendPair(kReply); return; }
        // Both asked each other at once: the smaller id stays the one who asks.
        if (busy && !(pair.phase == ENA_PAIR_CALLING && !pair.incoming && pair.address == from && who < id)) return;
        if (!visible && !busy) return;
        // Every call shows the caller one number before the person here sees it. Without a growing pause somebody in the middle could
        // call and hang up until the number fits the one on the other screen.
        if (t - lastCall > 600'000 * kMs) calls = 0;
        if (calls && t - lastCall < (500 * kMs) << std::min(calls - 1, 7)) return;
        ++calls; lastCall = t;
        pair = Pair(); pair.incoming = true; pair.phase = ENA_PAIR_CALLING; pair.theirId = who; pair.name = called; pair.address = from; std::memcpy(pair.commitment, commitment, 32); randomBytes(pair.nonce, 16); pair.began = pair.heard = t; sendPair(kReply); return;
    }
    if (!(from == pair.address)) return;
    pair.heard = t;
    if (step == kReply && !pair.incoming && pair.phase == ENA_PAIR_CALLING) {
        const uint64_t who = in.get<uint64_t>(); const std::string called = in.text(); uint8_t commitment[32]; in.raw(commitment, 32); in.raw(pair.theirs.data(), 32); in.raw(pair.theirNonce, 16);
        if (!in.ok || !who || who == id || std::memcmp(commitment, pair.commitment, 32) != 0) return;
        pair.theirId = who; pair.name = called; finishKeys(); if (pair.haveKey) sendPair(kReveal);
    } else if (step == kReveal && pair.incoming && pair.phase == ENA_PAIR_CALLING) {
        in.raw(pair.theirs.data(), 32); in.raw(pair.theirNonce, 16); uint8_t check[32]; hash(check, 32, {label("ena2 commit"), {pair.theirs.data(), 32}, {pair.theirNonce, 16}});
        if (!in.ok || crypto_verify32(check, pair.commitment) != 0) { pair.fail(); return; }
        finishKeys();
    } else if (step == kConfirm && pair.haveKey && (busy || pair.phase == ENA_PAIR_DONE)) {
        const bool ask = in.get<uint8_t>(); uint8_t proof[16], check[16]; in.raw(proof, 16); hash(check, 16, {label("ena2 confirm"), {pair.key.data(), 32}, {&pair.theirId, 8}});
        if (!in.ok || crypto_verify16(check, proof) != 0) return;
        pair.confirmed = true; if (pair.accepted) { pair.phase = ENA_PAIR_DONE; calls = 0; if (ask) sendPair(kConfirm); }
    } else if (step == kCancel && busy) {
        uint8_t commitment[32]; in.raw(commitment, 32); if (in.ok && std::memcmp(commitment, pair.commitment, 32) == 0) pair.fail();
    }
}

// ---- Threads

void ena_engine::handle(const Address &from, const uint8_t *data, size_t size, int64_t arrived) {
    if (size < 3 || data[0] != kMagic) return;
    switch (data[1]) {
    case kData: if (size > Session::kHeader + Session::kTag) handleData(from, data, size, arrived); break;
    case kInit: handleInit(from, data, size); break;
    case kAnswer: handleAnswer(from, data, size); break;
    case kBeacon: handleBeacon(from, data, size); break;
    case kPair: handlePair(from, data, size); break;
    default: break;
    }
}

void ena_engine::receiveLoop() {
    std::vector<uint8_t> data(2048);
    while (!stopping) {
        if (!bound) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
        Address from; const int n = socket.receive(from, data.data(), data.size()); const int64_t arrived = now();
        if (n < 0) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
        if (n > 0) { std::lock_guard hold(lock); handle(from, data.data(), size_t(n), arrived); }
    }
}

void ena_engine::maintain(Peer &p, int64_t t) {
    if (p.current && t - p.heard > kSilence && p.online) drop(p);
    if (!p.online) { if (std::none_of(std::begin(p.offers), std::end(p.offers), [&](auto &o) { return o.session && t - o.made < 1000 * kMs; }) || t - p.attemptSent > 1000 * kMs) connect(p, t); return; }
    if (t - p.wirelessChecked > 3000 * kMs && p.path >= 0) {
        p.wirelessChecked = t; const uint32_t mine = localAddressFor(p.paths[size_t(p.path)].address); p.localWireless = std::any_of(networks.begin(), networks.end(), [&](auto &n) { return n.ip == mine && n.wireless; });
    }
    if (p.path >= 0 && t - p.lastPing > (t - p.onlineSince < 1000 * kMs ? 25 : 250) * kMs) { p.lastPing = t; ping(p, p.path, t); }
    if (t - p.lastProbe > 2000 * kMs) { // is there a faster way to the same computer?
        p.lastProbe = t; for (auto &n : nearby) if (n.id == p.info.id) pathFor(p, n.address);
        for (size_t i = 0; i < p.paths.size(); ++i) if (int(i) != p.path) ping(p, int(i), t);
    }
    if (p.versionAcked != p.versionOut && p.versionOut && t - p.stateSent > 150 * kMs) {
        p.stateSent = t;
        for (size_t at = 0; at < p.stateOut.size() || at == 0; at += kStatePart) {
            Writer w; const size_t n = std::min(kStatePart, p.stateOut.size() - at); w.put(uint8_t(kState)).put(p.versionOut).put(uint16_t(p.stateOut.size())).put(uint16_t(at)).raw(p.stateOut.data() + at, n); transmit(p, w.bytes.data(), w.bytes.size());
        }
    }
}

void ena_engine::lookUp(int64_t t) {
    std::erase_if(lookups, [&](auto &l) {
        if (!l->done) return false;
        if (l->peer) { if (Peer *p = find(l->peer); p && l->result && p->hintText == l->text) p->hint = l->result; }
        else if (pair.phase == ENA_PAIR_CALLING && !pair.incoming && !pair.address && pair.target == l->text) { if (l->result) pair.address = l->result; else pair.fail(); }
        return true;
    });
    auto ask = [&](uint64_t peer, const std::string &text) {
        if (lookups.size() > 2 * ENA_MAX_PEERS || std::any_of(lookups.begin(), lookups.end(), [&](auto &l) { return l->peer == peer && l->text == text; })) return;
        auto l = std::make_shared<Lookup>(); l->peer = peer; l->text = text; lookups.push_back(l); std::thread([l] { l->result = parseAddress(l->text); l->done = true; }).detach();
    };
    for (auto &p : peers) if (!p->online && p->hintText[0] && t - p->hintTime > 10000 * kMs) { p->hintTime = t; ask(p->handle, p->hintText); }
    if (pair.phase == ENA_PAIR_CALLING && !pair.address && !pair.target.empty()) ask(0, pair.target);
}

void ena_engine::controlLoop() {
    while (!stopping) {
        const int64_t t = now();
        if (!bound) { if (socket.open(port)) bound = true; else { networkError = -1; std::this_thread::sleep_for(std::chrono::milliseconds(500)); continue; } }
        if (t - networksRead > 5000 * kMs) { auto found = interfaces(); std::lock_guard hold(lock); networks = std::move(found); networksRead = t; }
        {
            std::lock_guard hold(lock); const int64_t u = now(); lookUp(u);
            if (u - beaconSent > 2000 * kMs) {
                beaconSent = u; const auto b = beacon(false); for (auto &n : networks) if (n.broadcast) raw({n.broadcast, ENA_PORT}, b.data(), b.size());
                std::erase_if(nearby, [&](auto &n) { return u - n.heard > 9000 * kMs; });
            }
            for (auto &p : peers) maintain(*p, u);
            if (pair.address && u - pair.sent > 300 * kMs) {
                if (pair.phase == ENA_PAIR_CALLING) sendPair(pair.incoming ? kReply : kRequest);
                else if (pair.phase == ENA_PAIR_COMPARE && !pair.incoming) sendPair(kReveal);
                else if (pair.phase == ENA_PAIR_WAITING) { if (!pair.incoming) sendPair(kReveal); sendPair(kConfirm, true); }
            }
            if (pair.open() && (u - pair.began > 120'000 * kMs || (pair.phase == ENA_PAIR_CALLING && u - pair.heard > 8000 * kMs))) pair.fail();
            for (auto &p : peers) for (auto &i : p->incoming) if (i.sink) std::erase_if(i.sink->retired, [&](auto *r) { if (i.sink->reading == r) return false; delete r; return true; });
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

ena_engine::ena_engine(uint64_t who, const char *called, uint16_t onPort, bool shown) : id(who), port(onPort), name(called ? called : ""), visible(shown) {
    randomBytes(&lastEpoch, 2); if (socket.open(port)) bound = true;
    receiver = realtimeThread("ena.receive", [this] { receiveLoop(); }); sender = realtimeThread("ena.send", [this] { sendLoop(); }); controller = workerThread("ena.control", [this] { controlLoop(); });
}
ena_engine::~ena_engine() { stopping = true; wake.signal(); controller.join(); sender.join(); receiver.join(); socket.close(); }

// ---- C interface

int64_t ena_now(void) { return now(); }
void ena_random(void *bytes, int count) { if (bytes && count > 0) randomBytes(bytes, size_t(count)); }
ena_engine *ena_create(uint64_t id, const char *name, uint16_t port, bool visible) { return id ? new ena_engine(id, name, port ? port : uint16_t(ENA_PORT), visible) : nullptr; }
void ena_destroy(ena_engine *e) { delete e; }
void ena_set_visible(ena_engine *e, bool visible) { e->visible = visible; }
int ena_network_error(ena_engine *e) { return e->networkError; }
bool ena_bound(ena_engine *e) { return e->bound; }

uint64_t ena_peer_handle(const uint8_t key[32]) { uint8_t h[8]; hash(h, 8, {label("ena2 handle"), {key, 32}}); uint64_t v; std::memcpy(&v, h, 8); return v ? v : 1; }

void ena_set_peers(ena_engine *e, const ena_peer *list, int count) {
    std::lock_guard hold(e->lock); std::vector<std::unique_ptr<ena_engine::Peer>> kept;
    for (int i = 0; i < std::min(count, int(ENA_MAX_PEERS)); ++i) {
        const uint64_t handle = ena_peer_handle(list[i].key); std::unique_ptr<ena_engine::Peer> p;
        for (auto &old : e->peers) if (old && old->handle == handle) p = std::move(old);
        if (!p) { p = std::make_unique<ena_engine::Peer>(); p->handle = handle; p->info = list[i]; }
        copyText(p->info.name, std::string(list[i].name, strnlen(list[i].name, ENA_TEXT))); if (list[i].id) p->info.id = list[i].id;
        const std::string hint(list[i].address, strnlen(list[i].address, ENA_TEXT)); if (hint != p->hintText) { p->hintText = hint; p->hintTime = -(1LL << 60); if (hint.empty()) p->hint = {}; }
        kept.push_back(std::move(p));
    }
    // A removed peer may still have a sink; its owner destroys it later and finds the peer gone.
    e->peers = std::move(kept);
}
int ena_peers(ena_engine *e, ena_peer_info *out, int capacity) {
    std::lock_guard hold(e->lock); int n = 0;
    for (auto &p : e->peers) { if (n >= capacity) break; out[n++] = {p->info, p->online, p->wireless(), p->rtt / 1e6, p->versionIn}; }
    return n;
}
void ena_set_state(ena_engine *e, uint64_t peer, const char *text, int length) {
    if (length < 0 || size_t(length) > kStateLimit) return;
    std::lock_guard hold(e->lock); auto *p = e->find(peer); if (!p || p->stateOut == std::string_view(text, size_t(length))) return;
    p->stateOut.assign(text, size_t(length)); p->versionOut = std::max(p->versionOut + 1, uint32_t(now() / kMs)); p->stateSent = 0;
}
int ena_peer_state(ena_engine *e, uint64_t peer, char *out, int capacity) {
    std::lock_guard hold(e->lock); auto *p = e->find(peer); if (!p || int(p->stateIn.size()) > capacity) return 0;
    std::memcpy(out, p->stateIn.data(), p->stateIn.size()); return int(p->stateIn.size());
}
int ena_nearby_list(ena_engine *e, ena_nearby *out, int capacity) {
    std::lock_guard hold(e->lock); int n = 0;
    for (auto &b : e->nearby) {
        if (n >= capacity) break; if (b.name.empty() || std::any_of(out, out + n, [&](auto &o) { return o.id == b.id; })) continue;
        ena_nearby &o = out[n++]; o.id = b.id; copyText(o.name, b.name); copyText(o.address, addressText(b.address)); o.paired = std::any_of(e->peers.begin(), e->peers.end(), [&](auto &p) { return p->info.id == b.id; });
    }
    return n;
}

void ena_pair_start(ena_engine *e, const char *address) {
    std::lock_guard hold(e->lock); auto &p = e->pair; p = {}; p.phase = ENA_PAIR_CALLING; p.target = address ? address : ""; p.began = p.heard = now(); randomBytes(p.nonce, 16);
    hash(p.commitment, 32, {label("ena2 commit"), {p.mine.open.data(), 32}, {p.nonce, 16}});
}
void ena_pair_accept(ena_engine *e) {
    std::lock_guard hold(e->lock); auto &p = e->pair; if (p.phase != ENA_PAIR_COMPARE) return;
    p.accepted = true; p.phase = p.confirmed ? ENA_PAIR_DONE : ENA_PAIR_WAITING; if (p.confirmed) e->calls = 0; e->sendPair(kConfirm, true);
}
void ena_pair_cancel(ena_engine *e) {
    std::lock_guard hold(e->lock); if (e->pair.address && e->pair.phase != ENA_PAIR_IDLE && e->pair.phase != ENA_PAIR_DONE && e->pair.phase != ENA_PAIR_FAILED) e->sendPair(kCancel);
    e->pair = {};
}
void ena_pair_status(ena_engine *e, ena_pairing *out) {
    std::lock_guard hold(e->lock); auto &p = e->pair; *out = {}; out->phase = p.phase; out->incoming = p.incoming; copyText(out->name, p.name); std::memcpy(out->code, p.code, sizeof p.code);
    if (p.phase == ENA_PAIR_DONE) { out->peer.id = p.theirId; std::memcpy(out->peer.key, p.key.data(), 32); copyText(out->peer.name, p.name); copyText(out->peer.address, addressText(p.address)); }
}

ena_source *ena_source_create(ena_engine *e, int stream, double rate) {
    if (stream < 0 || stream >= ENA_MAX_STREAMS || !(rate >= 8000 && rate <= 192000)) return nullptr;
    std::lock_guard hold(e->lock); if (!++e->lastEpoch) ++e->lastEpoch; auto *s = new ena_source(e, stream, rate, e->lastEpoch); e->sources.push_back(s); return s;
}
void ena_source_destroy(ena_source *s) { if (!s) return; { std::lock_guard hold(s->engine->lock); std::erase(s->engine->sources, s); } delete s; }
void ena_source_targets(ena_source *s, const uint64_t *peers, int count) {
    std::lock_guard hold(s->engine->lock); std::vector<ena_source::Target> next; const uint64_t head = s->head;
    for (int i = 0; i < count; ++i) { uint64_t from = head; for (auto &t : s->targets) if (t.peer == peers[i]) from = t.next; next.push_back({peers[i], from}); }
    s->targets = std::move(next);
}
void ena_source_read_stats(ena_source *s, ena_source_stats *out) { *out = {s->left.exchange(0), s->right.exchange(0), s->dropped, s->packets}; }

int ena_mode_block(ena_mode mode, double rate) { const int base = mode == ENA_FASTEST ? 32 : mode == ENA_BALANCED ? 64 : 256; return rate > 100000 ? base * 4 : rate > 50000 ? base * 2 : base; }
bool ena_incoming(ena_engine *e, uint64_t peer, int stream, double *rate) {
    std::lock_guard hold(e->lock); auto *p = e->find(peer); if (!p || stream < 0 || stream >= ENA_MAX_STREAMS) return false;
    auto &i = p->incoming[stream]; if (rate) *rate = i.rate; return i.heard && now() - i.heard < 1000 * kMs;
}
ena_sink *ena_sink_create(ena_engine *e, uint64_t peer, int stream, double rate, ena_mode mode) {
    if (stream < 0 || stream >= ENA_MAX_STREAMS || !(rate >= 8000 && rate <= 192000)) return nullptr;
    std::lock_guard hold(e->lock); auto *p = e->find(peer); if (!p || p->incoming[stream].sink) return nullptr;
    return p->incoming[stream].sink = new ena_sink(e, peer, stream, rate, mode);
}
void ena_sink_destroy(ena_sink *s) { if (!s) return; { std::lock_guard hold(s->engine->lock); if (auto *p = s->engine->find(s->peer)) if (p->incoming[s->stream].sink == s) p->incoming[s->stream].sink = nullptr; } delete s; }
void ena_sink_gain(ena_sink *s, float gain) { s->gain = std::clamp(gain, 0.f, 4.f); }
static void sinkStats(ena_sink *s, ena_sink_stats *out, bool reset) {
    std::lock_guard hold(s->engine->lock); *out = {}; out->left = reset ? s->left.exchange(0) : s->left.load(); out->right = reset ? s->right.exchange(0) : s->right.load();
    if (Playout *p = s->playout) { out->latency_ms = p->latencyMs; out->margin_ms = p->marginMs; out->drift_ppm = p->driftPpm; out->gaps = p->gaps; out->repaired = p->repaired; out->rate = p->sourceRate; out->playing = p->playing; }
}
void ena_sink_read_stats(ena_sink *s, ena_sink_stats *out) { sinkStats(s, out, true); }
void ena_sink_peek_stats(ena_sink *s, ena_sink_stats *out) { sinkStats(s, out, false); }
