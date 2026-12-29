#include "hub.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <future>
#include <powerbase.h>
#include <set>

using namespace ena;

namespace {
constexpr int64_t kSecond = 1'000'000'000;

std::string computerName() { wchar_t b[256]; DWORD n = 256; return GetComputerNameExW(ComputerNamePhysicalDnsHostname, b, &n) && n ? utf8(b) : "PC"; }
const char *computerKind() {
    static const char *kind = [] { const auto role = PowerDeterminePlatformRoleEx(POWER_PLATFORM_ROLE_V2); return role == PlatformRoleMobile || role == PlatformRoleSlate ? "laptop" : "desktop"; }();
    return kind;
}
// While audio runs, Windows must not slow this process down in the background.
void stayAwake(bool on) {
    PROCESS_POWER_THROTTLING_STATE s{PROCESS_POWER_THROTTLING_CURRENT_VERSION, on ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0u, 0};
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof s);
}
Json orNull(const std::string &s) { return s.empty() ? Json() : Json(s); }
Json describe(const std::vector<Port> &ports) {
    Json list = Json::list(); for (auto &p : ports) list.add(Json::object().set("id", p.id).set("name", p.name).set("kind", p.kind).set("channels", p.channels).set("rate", p.rate)); return list;
}
} // namespace

ena_hub::ena_hub(std::string p, std::string v, ena_hub_changed f, void *c) : profile(std::move(p)), version(std::move(v)), changed(f), context(c) {
    std::optional<Settings> saved; try { saved = Settings::load(profile); if (saved) settings = *saved; } catch (const Issue &e) { mayWrite = false; saveProblem = e.text; }
    settingsText = settings.json().dump(); statusText = "{}"; devicesText = "{\"inputs\":[],\"outputs\":[]}";
    if (!saved) save(); // from now on this computer has its id
    engine = ena_create(unhex(settings.computer), computerName().c_str(), uint16_t(settings.port), settings.visible); applyPeers();
    watcher = std::make_unique<Watcher>([this](Catalog next) {
        post([this, next = std::move(next)] { catalog = next; failures.clear(); publish(devicesText, Json::object().set("inputs", describe(catalog.inputs)).set("outputs", describe(catalog.outputs)).dump(), ENA_HUB_DEVICES); });
    });
    thread = workerThread("ena.hub", [this] { run(); });
}
ena_hub::~ena_hub() { stopping = true; wake.signal(); thread.join(); watcher.reset(); ena_destroy(engine); } // the thread uses the watcher to its end

void ena_hub::run() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED); int64_t due = 0;
    while (!stopping) {
        wake.wait(int(std::clamp<int64_t>((due - now()) / 1'000'000, 0, 200)));
        if (doWork() || now() >= due) { tick(); due = now() + kSecond / 5; }
    }
    doWork(); if (unsaved) save(); // a change made just before the end counts too
    while (!captures.empty()) close(captures.begin()->first);
    while (!playbacks.empty()) close(std::string(playbacks.begin()->first));
    if (SUCCEEDED(com)) CoUninitialize();
}
bool ena_hub::doWork() { std::deque<std::function<void()>> todo; { std::lock_guard hold(lock); todo.swap(work); } for (auto &f : todo) f(); return !todo.empty(); }
void ena_hub::post(std::function<void()> f) { { std::lock_guard hold(lock); work.push_back(std::move(f)); } wake.signal(); }
void ena_hub::publish(std::string &where, std::string text, int what) { { std::lock_guard hold(lock); if (where == text) return; where = std::move(text); } if (changed) changed(context, what); }
int ena_hub::text(const std::string &from, char *out, int capacity) { std::lock_guard hold(lock); const int n = int(from.size()); if (out && n <= capacity) std::memcpy(out, from.data(), size_t(n)); return n; }

void ena_hub::save() {
    if (!mayWrite) return;
    try { settings.save(profile); unsaved = false; saveProblem.clear(); } catch (const Issue &e) { unsaved = true; saveProblem = e.text; saveAgain = now() + 5 * kSecond; }
}
void ena_hub::keep(const Settings &next, bool tellUser) {
    settings = next; save();
    std::string text = settings.json().dump(); if (tellUser) publish(settingsText, std::move(text), ENA_HUB_SETTINGS); else { std::lock_guard hold(lock); settingsText = std::move(text); }
}
void ena_hub::apply(Settings next) {
    post([this, next = std::move(next)]() mutable {
        next.keepAnswers(settings); const bool peers = next.peers != settings.peers; if (next.sends != settings.sends || next.receives != settings.receives || next.mode != settings.mode || next.paused != settings.paused) failures.clear();
        if (next != settings) keep(next, false);
        ena_set_visible(engine, settings.visible); if (peers) applyPeers();
    });
}
bool ena_hub::keepPairing() {
    ena_pairing p; ena_pair_status(engine, &p); if (p.phase != ENA_PAIR_DONE) return false;
    Peer peer; std::memcpy(peer.key.data(), p.peer.key, 32); peer.computer = hex(p.peer.id); peer.name = p.name; peer.address = p.peer.address; ena_pair_cancel(engine); auto stored = std::make_shared<std::promise<void>>(); auto done = stored->get_future();
    auto store = [this, peer, stored] { Settings next = settings; next.add(peer); keep(next, true); applyPeers(); stored->set_value(); };
    if (std::this_thread::get_id() == thread.get_id()) store(); else post(store);
    return done.wait_for(std::chrono::seconds(10)) == std::future_status::ready; // whoever reads the settings next finds the new computer in them
}
void ena_hub::ask(const std::string &peer, int stream, const std::string &output) {
    post([=, this] {
        PeerState &a = asks[peer]; std::erase_if(a.asks, [&](auto &x) { return x.stream == stream; }); a.asks.push_back({stream, output, unixTime()});
    });
}
int ena_hub::levels(ena_level *out, int capacity) {
    std::lock_guard hold(lock); int n = 0;
    auto add = [&](const std::string &id, float l, float r) { if (n >= capacity) return; ena_level &x = out[n++]; x = {}; std::memcpy(x.id, id.data(), std::min(id.size(), sizeof x.id - 1)); x.left = l; x.right = r; };
    for (auto &[id, c] : captures) { ena_source_stats s; ena_source_read_stats(c.device->source, &s); add(std::to_string(id), s.left, s.right); }
    for (auto &[id, p] : playbacks) { ena_sink_stats s; ena_sink_read_stats(p.device->sink, &s); add(id, s.left, s.right); }
    return n;
}

// ---- The hub's thread

void ena_hub::fail(const std::string &key, const std::string &text, int milliseconds) { failures[key] = {text, now() + milliseconds * 1'000'000ll}; }
bool ena_hub::blocked(const std::string &key) const { const auto f = failures.find(key); return f != failures.end() && f->second.second > now(); }
std::string ena_hub::failure(const std::string &key) const { const auto f = failures.find(key); return f == failures.end() ? "" : f->second.first; }
void ena_hub::close(int id) { std::unique_ptr<Capture> old; { std::lock_guard hold(lock); if (auto c = captures.find(id); c != captures.end()) { old = std::move(c->second.device); captures.erase(c); } } }
void ena_hub::close(const std::string &id) { std::unique_ptr<Playback> old; { std::lock_guard hold(lock); if (auto p = playbacks.find(id); p != playbacks.end()) { old = std::move(p->second.device); playbacks.erase(p); } } }

void ena_hub::applyPeers() {
    std::set<std::string> wanted; std::vector<ena_peer> list; for (auto &p : settings.peers) { wanted.insert(p.id()); list.push_back(p.native()); }
    std::vector<std::string> gone; for (auto &[id, _] : playbacks) if (!wanted.count(id.substr(0, id.find(':')))) gone.push_back(id);
    for (auto &id : gone) close(id);
    ena_set_peers(engine, list.data(), int(list.size())); std::erase_if(states, [&](auto &s) { return !wanted.count(s.first); }); std::erase_if(asks, [&](auto &a) { return !wanted.count(a.first); });
}

void ena_hub::tick() {
    const int64_t t = now();
    if (lastTick && t - lastTick > 5 * kSecond) { // the computer slept: streams that survived would carry on seconds late
        while (!captures.empty()) close(captures.begin()->first);
        while (!playbacks.empty()) close(std::string(playbacks.begin()->first));
        failures.clear(); watcher->refresh();
    }
    Now next; ena_peer_info infos[ENA_MAX_PEERS]; const int count = ena_peers(engine, infos, ENA_MAX_PEERS); Settings learned = settings;
    for (int i = 0; i < std::min(count, int(settings.peers.size())); ++i) {
        const ena_peer_info &info = infos[i]; const Peer &saved = settings.peers[size_t(i)]; const uint64_t handle = saved.handle();
        PeerNow p; p.id = hex(handle); p.online = info.online; p.wireless = info.wireless; p.roundTrip = info.rtt_ms; p.address = info.peer.address; auto known = states.find(p.id);
        if (info.online && info.state_version && !catalog.inputs.empty() && (known == states.end() || known->second.first != info.state_version)) {
            char buffer[16384]; const int n = ena_peer_state(engine, handle, buffer, sizeof buffer); const auto json = Json::parse({buffer, size_t(n)});
            if (n > 0 && json) { states[p.id] = {info.state_version, PeerState::read(*json).cleaned()}; known = states.find(p.id); }
        }
        if (known != states.end()) { if (info.online) obey(known->second.second, p.id, learned); else known->second.first = 0; p.state = known->second.second; }
        p.name = p.state.name.empty() ? saved.name : p.state.name; Peer &l = learned.peers[size_t(i)];
        if (info.peer.id) l.computer = hex(info.peer.id);
        if (info.online) { l.name = p.name; if (!p.address.empty()) l.address = p.address; for (int s = 0; s < ENA_MAX_STREAMS; ++s) if (ena_incoming(engine, handle, s, nullptr)) p.incoming.push_back(s); }
        next.peers.push_back(std::move(p));
    }
    if (learned != settings) keep(learned, true); else if (unsaved && t >= saveAgain) save();
    updateSends(next); updateReceives(next);
    if (!ena_bound(engine)) next.networkError = "Port " + std::to_string(settings.port) + " is not available. Another app or Windows itself uses it.";
    else next.networkError = saveProblem;
    tell(next);
    if (const bool audio = !captures.empty() || !playbacks.empty(); audio != busy) { busy = audio; stayAwake(audio); }

    Json peers = Json::list(), sends = Json::list(), receives = Json::list();
    for (auto &p : next.peers) {
        Json in = Json::list(); for (int s : p.incoming) in.add(s);
        peers.add(Json::object().set("id", p.id).set("name", p.name).set("address", p.address).set("online", p.online).set("wireless", p.wireless).set("roundTrip", std::round(p.roundTrip * 100) / 100).set("incoming", in).set("state", p.state.json()));
    }
    for (auto &s : next.sends) sends.add(Json::object().set("id", s.id).set("running", s.running).set("rate", s.rate).set("direct", s.direct).set("error", orNull(s.error)).set("slow", s.slow.why.empty() ? Json() : slowJson(s.slow)));
    for (auto &r : next.receives) receives.add(Json::object().set("peer", r.peer).set("stream", r.stream).set("running", r.running).set("rate", r.rate).set("latency", std::round(r.latency * 100) / 100).set("margin", std::round(r.margin * 100) / 100).set("drift", std::round(r.drift * 10) / 10).set("gaps", double(r.gaps)).set("dry", r.dry).set("error", orNull(r.error)));
    publish(statusText, Json::object().set("peers", peers).set("sends", sends).set("receives", receives).set("networkError", orNull(next.networkError)).dump(), ENA_HUB_STATUS);
    lastTick = now();
}

// Why this source comes late, as far as the user can do something about it.
PeerState::Slow ena_hub::slow(const Port &port) const {
    if (port.kind == "app") return {"single", "", ""};
    if (port.kind != "system" || systemAudioHearsEverything()) return {};
    if (!catalog.elsewhereOutput.empty()) return {"app", catalog.elsewhereApp, catalog.elsewhereOutput};
    const Port *output = Catalog::find(catalog.outputs, kDefaultOutput); return output ? PeerState::Slow{"output", "", output->name} : PeerState::Slow{};
}

void ena_hub::updateSends(Now &next) {
    std::vector<int> gone; for (auto &[id, _] : captures) if (std::none_of(settings.sends.begin(), settings.sends.end(), [&, id = id](auto &r) { return r.id == id; })) gone.push_back(id);
    for (int id : gone) close(id);
    for (auto &r : settings.sends) {
        const bool on = r.on && !settings.paused; SendNow s; s.id = r.id; const std::string name = "send " + std::to_string(r.id); const Port *port = Catalog::find(catalog.inputs, r.source); std::vector<uint64_t> targets;
        for (auto &p : next.peers) if (p.online && std::find(r.targets.begin(), r.targets.end(), p.id) != r.targets.end()) targets.push_back(unhex(p.id));
        // Only on systems that cannot leave out our own playback: two computers would send each other's sound back and forth.
        const bool shared = port && port->kind == "system" && std::any_of(playbacks.begin(), playbacks.end(), [&](auto &p) { return p.second.key.port.device == port->device; }), feedback = shared && systemAudioHearsEverything();
        const bool wanted = on && !targets.empty() && port && !feedback; SendKey key{port ? *port : Port{}, r.left, r.right, settings.mode};
        if (shared && outputChangesSound(port->device)) key.port.direct = false;
        if (on && !catalog.inputs.empty() && !port) s.error = "This source is not available right now.";
        if (on && feedback) s.error = "On this version of Windows, system audio cannot be sent while sound from another computer plays on the same output.";
        if (auto c = captures.find(r.id); c != captures.end()) {
            if (const char *lost = c->second.device->lost()) { fail(name, lost, 300); close(r.id); watcher->refresh(); }
            else if (!wanted || !(c->second.key == key)) close(r.id);
        }
        if (wanted && !captures.count(r.id) && !blocked(name)) {
            try { Sending made{key, std::make_unique<Capture>(engine, key.port, r, settings.mode)}; { std::lock_guard hold(lock); captures.emplace(r.id, std::move(made)); } failures.erase(name); }
            catch (const Issue &e) { fail(name, e.text); if (systemAudioHearsEverything()) watcher->refresh(); }
        }
        if (auto c = captures.find(r.id); c != captures.end()) { ena_source_targets(c->second.device->source, targets.data(), int(targets.size())); s.running = true; s.rate = c->second.device->rate; s.direct = c->second.device->isDirect(); if (!s.direct) s.slow = slow(*port); }
        else if (on && s.error.empty()) s.error = failure(name);
        next.sends.push_back(s);
    }
}

void ena_hub::updateReceives(Now &next) {
    std::set<std::string> wanted;
    for (auto &p : next.peers) {
      if (!p.online) continue;
      const std::set<int> arriving(p.incoming.begin(), p.incoming.end()); std::set<int> listed = arriving;
      for (auto &s : p.state.streams) if (s.id >= 0 && s.id < ENA_MAX_STREAMS) listed.insert(s.id); // announced ones stay listed while they are silent
      for (int stream : listed) {
        const ReceiveRoute r = settings.receive(p.id, stream); ReceiveNow s; s.peer = p.id; s.stream = stream; const std::string id = s.id(); const Port *port = Catalog::find(catalog.outputs, r.output); const bool on = r.on && !settings.paused;
        if (on && port && arriving.count(stream)) {
            wanted.insert(id); const ReceiveKey key{*port, r.pair, settings.mode};
            if (auto o = playbacks.find(id); o != playbacks.end()) {
                if (const char *lost = o->second.device->lost()) { fail(id, lost, 300); close(id); watcher->refresh(); }
                else if (!(o->second.key == key)) close(id);
            }
            if (!playbacks.count(id) && !blocked(id)) {
                try { Receiving made{key, std::make_unique<Playback>(engine, unhex(p.id), stream, *port, r.pair, settings.mode)}; { std::lock_guard hold(lock); playbacks.emplace(id, std::move(made)); } failures.erase(id); }
                catch (const Issue &e) { fail(id, e.text); }
            }
        } else if (on && !port && !catalog.outputs.empty()) s.error = "This output is not available right now.";
        if (auto o = playbacks.find(id); o != playbacks.end() && wanted.count(id)) {
            ena_sink *sink = o->second.device->sink; ena_sink_gain(sink, float(r.volume)); ena_sink_stats x; ena_sink_peek_stats(sink, &x);
            s.running = x.playing; s.rate = int(x.rate); s.latency = x.latency_ms; s.margin = x.margin_ms; s.drift = x.drift_ppm; s.gaps = x.gaps; s.dry = o->second.device->dry;
        } else if (s.error.empty()) s.error = failure(id);
        next.receives.push_back(s);
      }
    }
    std::vector<std::string> gone; for (auto &[id, _] : playbacks) if (!wanted.count(id)) gone.push_back(id);
    for (auto &id : gone) close(id);
}

// A wish moves a stream to another output. It never switches one on that is off here.
void ena_hub::obey(const PeerState &s, const std::string &peer, Settings &to) {
    if (catalog.outputs.empty()) return; // the devices are not read yet
    for (auto &a : s.asks) if (to.answer(peer, a) && Catalog::find(catalog.outputs, a.output)) {
        ReceiveRoute r = to.receive(peer, a.stream); if (r.output != a.output) { r.output = a.output; r.pair = 0; } to.set(r);
    }
}
// Tells every peer what it gets from here and where its own streams play.
void ena_hub::tell(const Now &now) {
    static const std::string name = computerName();
    for (auto &p : now.peers) if (p.online) {
        PeerState s; if (auto a = asks.find(p.id); a != asks.end()) s = a->second;
        s.name = name; s.os = "windows"; s.kind = computerKind(); s.app = version;
        for (auto &r : settings.sends) if (r.on && !settings.paused && std::find(r.targets.begin(), r.targets.end(), p.id) != r.targets.end()) if (const Port *port = Catalog::find(catalog.inputs, r.source)) { const auto n = std::find_if(now.sends.begin(), now.sends.end(), [&](auto &x) { return x.id == r.id; }); s.streams.push_back({r.id, port->name, port->kind, n == now.sends.end() ? PeerState::Slow{} : n->slow}); }
        for (size_t i = 0; i < std::min<size_t>(catalog.outputs.size(), 32); ++i) s.outputs.push_back({catalog.outputs[i].id, catalog.outputs[i].name, catalog.outputs[i].kind});
        for (auto &r : now.receives) if (r.peer == p.id) { const auto route = settings.receive(p.id, r.stream); if (settings.paused || !route.on) s.muted.push_back(r.stream); else s.playing.push_back({r.stream, route.output, r.running ? std::round(r.latency * 2) / 2 : 0}); }
        const std::string text = s.json().dump(); ena_set_state(engine, unhex(p.id), text.data(), int(text.size()));
    }
}

// ---- C interface

ena_hub *ena_hub_start(const char *profile, const char *version, ena_hub_changed changed, void *context) { return new ena_hub(profile ? profile : "", version ? version : "", changed, context); }
void ena_hub_stop(ena_hub *h) { delete h; }
ena_engine *ena_hub_engine(ena_hub *h) { return h->engine; }
int ena_hub_settings(ena_hub *h, char *out, int capacity) { return h->text(h->settingsText, out, capacity); }
int ena_hub_devices(ena_hub *h, char *out, int capacity) { return h->text(h->devicesText, out, capacity); }
int ena_hub_status(ena_hub *h, char *out, int capacity) { return h->text(h->statusText, out, capacity); }
bool ena_hub_apply(ena_hub *h, const char *json, int length) {
    if (!json || length <= 0) return false;
    const auto j = Json::parse({json, size_t(length)}); if (!j || j->type != Json::Object) return false;
    h->apply(Settings::read(*j)); return true;
}
bool ena_hub_keep_pairing(ena_hub *h) { return h->keepPairing(); }
void ena_hub_ask(ena_hub *h, const char *peer, int stream, const char *output) { if (peer && output && stream >= 0 && stream < ENA_MAX_STREAMS) h->ask(peer, stream, output); }
int ena_hub_levels(ena_hub *h, ena_level *out, int capacity) { return out ? h->levels(out, capacity) : 0; }
