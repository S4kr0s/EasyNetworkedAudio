#pragma once
#include "../include/ena.h"
#include "platform.h"
#include "playout.h"
#include "secure.h"
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

constexpr int64_t kMs = 1'000'000;

struct ena_source {
    static constexpr uint64_t kRing = 1 << 15, kMask = kRing - 1, kBlocks = 1024;
    ena_engine *engine; const int stream; const double rate; const uint16_t epoch;
    // Written by the audio callback, read by the sender thread.
    std::vector<std::atomic<uint64_t>> ring = std::vector<std::atomic<uint64_t>>(kRing); // left and right in one piece
    struct Block { std::atomic<uint64_t> first{UINT64_MAX}; std::atomic<int64_t> time{0}; } blocks[kBlocks];
    std::atomic<uint64_t> head{0}, slowest{0}, dropped{0}, packets{0}, blockCount{0};
    std::atomic<float> left{0}, right{0};
    // Guarded by the engine's lock.
    struct Target { uint64_t peer; uint64_t next; };
    std::vector<Target> targets;
    ena_source(ena_engine *e, int s, double r, uint16_t n) : engine(e), stream(s), rate(r), epoch(n) {}
    int64_t timeOf(uint64_t frame) const;
};

struct ena_sink {
    ena_engine *engine; const uint64_t peer; const int stream; const double rate; const ena_mode mode;
    std::atomic<ena::Playout *> playout{nullptr}, reading{nullptr};
    std::atomic<float> gain{1}, left{0}, right{0}; float smooth = 1;
    std::vector<float> scratch = std::vector<float>(2 * ena::Playout::kBlock);
    // Guarded by the engine's lock.
    uint16_t epoch = 0;
    std::vector<ena::Playout *> retired; // replaced, but the audio thread may still be in it: see `reading`
    ena_sink(ena_engine *e, uint64_t p, int s, double r, ena_mode m) : engine(e), peer(p), stream(s), rate(r), mode(m) {}
    void start(double sourceRate, uint16_t newEpoch);
    ~ena_sink();
};

struct ena_engine {
    struct Path {
        ena::Address address; double rtt = 0; int64_t heard = 0, asked = 0; struct Trip { int64_t at = 0; double rtt = 0; } trips[48] = {}; unsigned count = 0; // 48 trips: 10 s of the path in use
        // The best trip of the last 10 s: what the way itself takes, whatever a busy computer adds now and then. 0 if there are fewer than `least`.
        double best(int64_t t, unsigned least) const { double b = 0; unsigned n = 0; for (auto &x : trips) if (x.at && t - x.at < 10'000'000'000) { ++n; if (b == 0 || x.rtt < b) b = x.rtt; } return n < least ? 0 : b; }
    };
    struct Incoming { double rate = 0; uint16_t epoch = 0; int64_t heard = 0; ena_sink *sink = nullptr; };
    struct Peer {
        ena_peer info{}; uint64_t handle = 0;
        ena::Session current, previous;
        // Answers we gave to somebody who knows the key. One becomes `current` with its first packet. Several, because an old question can be sent again by anyone who recorded it, and must not push out the real one.
        struct Offer { ena::Session session; ena::Key open{}; std::vector<uint8_t> answer; int64_t made = 0; } offers[4];
        // Our own attempt to connect
        std::unique_ptr<ena::KeyPair> attempt; uint32_t attemptTag = 0; int64_t attemptMade = 0, attemptSent = 0; std::vector<uint8_t> attemptPacket;
        ena::Address hint; std::string hintText; int64_t hintTime = 0;
        std::vector<Path> paths; int path = -1;
        int64_t heard = 0, onlineSince = 0, lastPing = 0, lastProbe = 0; bool online = false, localWireless = false, remoteWireless = false; int64_t wirelessChecked = 0;
        struct Clock { int64_t at = 0; double rtt = 0, offset = 0; } clock[16]; int clocks = 0; double offset = 0, rtt = 0; // offset: their clock minus ours
        std::string stateOut, stateIn, stateParts; uint32_t versionOut = 0, versionAcked = 0, versionIn = 0, versionParts = 0; size_t partsHave = 0; int64_t stateSent = 0;
        Incoming incoming[ENA_MAX_STREAMS];
        bool wireless() const { return localWireless || remoteWireless; }
    };
    struct Nearby { uint64_t id; std::string name; ena::Address address; int64_t heard; };
    struct Pair {
        ena_pair_phase phase = ENA_PAIR_IDLE; bool incoming = false, accepted = false, confirmed = false, haveKey = false;
        uint64_t theirId = 0; std::string name, target; ena::Address address; ena::KeyPair mine; uint8_t nonce[16]{}, theirNonce[16]{}, commitment[32]{}; ena::Key theirs{}, key{}; char code[8]{};
        int64_t began = 0, sent = 0, heard = 0;
        bool open() const { return phase == ENA_PAIR_CALLING || phase == ENA_PAIR_COMPARE || phase == ENA_PAIR_WAITING; }
        void fail() { phase = ENA_PAIR_FAILED; haveKey = accepted = false; crypto_wipe(key.data(), 32); }
        Pair() = default; Pair(const Pair &) = default; Pair &operator=(const Pair &) = default; ~Pair() { crypto_wipe(key.data(), 32); }
    };

    const uint64_t id; const uint16_t port; std::string name;
    ena::Lock lock; ena::Socket socket; ena::Wake wake;
    std::atomic<bool> stopping{false}, visible; std::atomic<int> networkError{0}; std::atomic<bool> bound{false};
    std::vector<std::unique_ptr<Peer>> peers; std::vector<ena_source *> sources; std::vector<Nearby> nearby; Pair pair;
    uint16_t lastEpoch = 0; // tells a new source from the one before it
    // Names can take many seconds to resolve. Nobody waits for the threads that do it.
    struct Lookup { uint64_t peer; std::string text; ena::Address result; std::atomic<bool> done{false}; }; std::vector<std::shared_ptr<Lookup>> lookups; // peer 0: the pairing
    int calls = 0; int64_t lastCall = 0; // pairing requests from outside since the last success, and when the last one came
    std::vector<ena::Interface> networks; int64_t networksRead = 0, beaconSent = 0;
    std::thread receiver, sender, controller;

    ena_engine(uint64_t id, const char *name, uint16_t port, bool visible);
    ~ena_engine();

    void receiveLoop();
    void sendLoop();
    void controlLoop();

    // The following run with the lock held.
    Peer *find(uint64_t handle);
    void handle(const ena::Address &from, const uint8_t *data, size_t size, int64_t arrived);
    void handleBeacon(const ena::Address &from, const uint8_t *data, size_t size);
    void handleInit(const ena::Address &from, const uint8_t *data, size_t size);
    void handleAnswer(const ena::Address &from, const uint8_t *data, size_t size);
    void handleData(const ena::Address &from, const uint8_t *data, size_t size, int64_t arrived);
    void handleAudio(Peer &, const uint8_t *plain, size_t size, int64_t arrived);
    void handlePair(const ena::Address &from, const uint8_t *data, size_t size);
    void sendPair(uint8_t step, bool ask = false);
    void finishKeys();
    void lookUp(int64_t t);
    void connect(Peer &, int64_t t);
    void maintain(Peer &, int64_t t);
    void ping(Peer &, int path, int64_t t);
    void drop(Peer &);
    int pathFor(Peer &, const ena::Address &);
    void transmit(Peer &, const void *plain, size_t size, int path = -1);
    void raw(const ena::Address &, const void *data, size_t size);
    std::vector<uint8_t> beacon(bool reply) const;
};
