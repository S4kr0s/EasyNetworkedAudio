// settings.json and the state each computer shares with its peers. Both are the same on macOS: app/Core/Settings.swift and Hub.swift.
#pragma once
#include "json.h"
#include "ena.h"
#include <array>
#include <map>
#include <string>
#include <vector>

namespace ena {

struct Issue { std::string text; };

inline constexpr char kDefaultOutput[] = "default", kSystemAudio[] = "system", kAppPrefix[] = "app:";

std::string hex(uint64_t v);
uint64_t unhex(const std::string &text); // 0 when it is not a number
uint64_t randomID();
std::string utf8(const wchar_t *text);
std::wstring wide(const std::string &text);

struct Peer {
    std::array<uint8_t, 32> key{};
    std::string computer, name, address;
    uint64_t handle() const { return ena_peer_handle(key.data()); }
    std::string id() const { return hex(handle()); }
    ena_peer native() const;
    bool operator==(const Peer &) const = default;
};
struct SendRoute {
    int id = 0; std::string source; int left = 0, right = 1; bool mute = false; std::vector<std::string> targets; bool on = true;
    bool operator==(const SendRoute &) const = default;
};
double unixTime(); // seconds since 1970, as on macOS

struct ReceiveRoute {
    std::string peer; int stream = 0; std::string output = kDefaultOutput; int pair = 0; double volume = 1; bool on = true;
    bool operator==(const ReceiveRoute &) const = default;
};

struct PeerState {
    // Why a sound takes the slow way: "app" (`app` plays on `output`, not on the default one), "output" (`output` hands over late), "single" (one app is sent), "driver" (macOS). Empty: it does not.
    struct Slow { std::string why, app, output; bool operator==(const Slow &) const = default; };
    struct Stream { int id = 0; std::string name, kind; Slow slow{}; bool operator==(const Stream &) const = default; };
    struct Output { std::string id, name, kind; bool operator==(const Output &) const = default; };
    struct Playing { int stream = 0; std::string output; double ms = 0; bool operator==(const Playing &) const = default; };
    struct Ask { int stream = 0; std::string output; double at = 0; bool operator==(const Ask &) const = default; };
    std::string name, os, kind = "desktop", app;
    std::vector<Stream> streams; std::vector<Output> outputs; std::vector<Playing> playing; std::vector<int> muted;
    std::vector<Ask> asks; // wishes to move my streams to another output of yours. `at`: when, in seconds since 1970. Each wish counts once.
    bool operator==(const PeerState &) const = default;

    static PeerState read(const Json &);
    // What arrives comes from another computer: short names without control characters, each id once, sensible numbers.
    PeerState cleaned() const;
    Json json() const;
};
Json slowJson(const PeerState::Slow &);

struct Settings {
    std::string computer = hex(randomID()); ena_mode mode = ENA_BALANCED; bool visible = true, resume = true, paused = false; // paused: everything stops, the routes stay
    int port = ENA_PORT;
    std::vector<Peer> peers; std::vector<SendRoute> sends; std::vector<ReceiveRoute> receives; std::map<std::string, double> answered;
    bool operator==(const Settings &) const = default;

    ReceiveRoute receive(const std::string &peer, int stream) const;
    void set(const ReceiveRoute &);
    bool answer(const std::string &peer, const PeerState::Ask &); // true once per wish, for wishes newer than the last one for that stream
    // The app sends its whole settings back; wishes granted in the meantime must not count as new again.
    void keepAnswers(const Settings &before);
    // A computer that is paired again gets a new key and with it a new id; its routes move along.
    void add(const Peer &);

    static Settings read(const Json &);
    Json json() const;
    // `profile` keeps a second instance (tests, screenshots) away from the real settings.
    static std::wstring directory(const std::string &profile);
    // Nothing when there is no file yet or it is damaged (then a copy is kept). Throws Issue when it is there but cannot be read: it must not be replaced then.
    static std::optional<Settings> load(const std::string &profile);
    void save(const std::string &profile) const; // throws Issue
};

} // namespace ena
