// Does what app/Core/Hub.swift does on macOS. Everything happens on one thread; opening a device may take a while.
#pragma once
#include "audio.h"
#include "ena_hub.h"
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

struct ena_hub {
    ena_hub(std::string profile, std::string version, ena_hub_changed changed, void *context);
    ~ena_hub();

    void apply(ena::Settings next);
    bool keepPairing();
    void ask(const std::string &peer, int stream, const std::string &output);
    int levels(ena_level *out, int capacity);
    int text(const std::string &from, char *out, int capacity);
    std::string statusText, settingsText, devicesText; // guarded by `lock`
    ena_engine *engine = nullptr;

  private:
    struct SendKey { ena::Port port; int left, right; ena_mode mode; bool operator==(const SendKey &) const = default; };
    struct ReceiveKey { ena::Port port; int pair; ena_mode mode; bool operator==(const ReceiveKey &) const = default; };
    struct Sending { SendKey key; std::unique_ptr<ena::Capture> device; };
    struct Receiving { ReceiveKey key; std::unique_ptr<ena::Playback> device; };
    struct PeerNow { std::string id, name, address; bool online = false, wireless = false; double roundTrip = 0; ena::PeerState state; std::vector<int> incoming; };
    struct SendNow { int id = 0; bool running = false, direct = false; int rate = 0; std::string error; ena::PeerState::Slow slow; };
    struct ReceiveNow { std::string peer; int stream = 0; bool running = false; int rate = 0; double latency = 0, margin = 0, drift = 0; uint64_t gaps = 0; int dry = 0; std::string error; std::string id() const { return peer + ":" + std::to_string(stream); } };
    struct Now { std::vector<PeerNow> peers; std::vector<SendNow> sends; std::vector<ReceiveNow> receives; std::string networkError; };

    void run();
    void post(std::function<void()> work);
    void tick();
    void applyPeers();
    void keep(const ena::Settings &next, bool tellUser); // stores what the hub itself changed
    void save();
    bool doWork(); // true if there was any
    void updateSends(Now &);
    ena::PeerState::Slow slow(const ena::Port &) const;
    void updateReceives(Now &);
    void obey(const ena::PeerState &, const std::string &peer, ena::Settings &);
    void tell(const Now &);
    void close(int send);
    void close(const std::string &receive);
    void fail(const std::string &key, const std::string &text, int milliseconds = 3000);
    bool blocked(const std::string &key) const;
    std::string failure(const std::string &key) const;
    void publish(std::string &where, std::string text, int what);

    const std::string profile, version;
    const ena_hub_changed changed; void *const context;
    ena::Wake wake; std::atomic<bool> stopping{false};

    std::mutex lock; // guards the texts above, `work`, and the two maps against `levels`; never held while a device opens or closes
    std::deque<std::function<void()>> work;
    std::map<int, Sending> captures; std::map<std::string, Receiving> playbacks;

    // Only used by the hub's thread.
    ena::Settings settings; ena::Catalog catalog;
    std::map<std::string, std::pair<std::string, int64_t>> failures;
    std::map<std::string, std::pair<uint32_t, ena::PeerState>> states; std::map<std::string, ena::PeerState> asks;
    int64_t lastTick = 0, saveAgain = 0; bool busy = false, unsaved = false;
    std::string saveProblem; bool mayWrite = true; // false: settings.json is there but could not be read, so it is left alone

    std::unique_ptr<ena::Watcher> watcher;
    std::thread thread;
};
