#include "settings.h"
#include "../../../../packages/core/src/platform.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <set>
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>

namespace ena {

std::string hex(uint64_t v) { char b[17]; std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v)); return b; }
uint64_t unhex(const std::string &t) { uint64_t v = 0; const auto r = std::from_chars(t.data(), t.data() + t.size(), v, 16); return r.ec == std::errc() && r.ptr == t.data() + t.size() ? v : 0; }
uint64_t randomID() { uint64_t v = 0; while (!v) ena_random(&v, 8); return v; }
std::string utf8(const wchar_t *text) {
    if (!text) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr); std::string s(size_t(std::max(n, 1)) - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, s.data(), n, nullptr, nullptr); return s;
}
std::wstring wide(const std::string &text) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0); std::wstring s(size_t(std::max(n, 1)) - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, s.data(), n); return s;
}

namespace {
constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string base64(const std::array<uint8_t, 32> &in) {
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        const uint32_t v = uint32_t(in[i]) << 16 | (i + 1 < in.size() ? in[i + 1] << 8 : 0) | (i + 2 < in.size() ? in[i + 2] : 0);
        out += kDigits[v >> 18]; out += kDigits[v >> 12 & 63]; out += i + 1 < in.size() ? kDigits[v >> 6 & 63] : '='; out += i + 2 < in.size() ? kDigits[v & 63] : '=';
    }
    return out;
}
bool unbase64(const std::string &in, std::array<uint8_t, 32> &out) {
    if (in.size() != 44 || in[43] != '=') return false;
    uint32_t bits = 0; int have = 0; size_t n = 0;
    for (size_t i = 0; i < 43; ++i) {
        const char *d = std::strchr(kDigits, in[i]); if (!d || !*d) return false;
        bits = bits << 6 | uint32_t(d - kDigits); have += 6; if (have >= 8) { have -= 8; if (n < 32) out[n++] = uint8_t(bits >> have); }
    }
    return n == 32;
}
constexpr const char *kModes[] = {"fastest", "balanced", "steady"};
bool validStream(int id) { return id >= 0 && id < ENA_MAX_STREAMS; }
template <class T> void field(char (&out)[ENA_TEXT], const T &s) {
    size_t n = std::min<size_t>(s.size(), ENA_TEXT - 1); if (n < s.size()) while (n && (uint8_t(s[n]) & 0xC0) == 0x80) --n; // never half a letter
    std::memset(out, 0, ENA_TEXT); std::memcpy(out, s.data(), n);
}
std::vector<std::string> strings(const Json &j) { std::vector<std::string> v; for (auto &[_, i] : j.items) if (i.type == Json::Text) v.push_back(i.str()); return v; }
} // namespace

ena_peer Peer::native() const { ena_peer p{}; p.id = unhex(computer); std::memcpy(p.key, key.data(), 32); field(p.name, name); field(p.address, address); return p; }

ReceiveRoute Settings::receive(const std::string &peer, int stream) const {
    for (auto &r : receives) if (r.peer == peer && r.stream == stream) return r;
    ReceiveRoute r; r.peer = peer; r.stream = stream; return r;
}
void Settings::set(const ReceiveRoute &r) { std::erase_if(receives, [&](auto &o) { return o.peer == r.peer && o.stream == r.stream; }); receives.push_back(r); }
double unixTime() { FILETIME t; GetSystemTimePreciseAsFileTime(&t); return double((uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) - 116444736000000000ull) / 1e7; }
bool Settings::answer(const std::string &peer, const PeerState::Ask &a) {
    const std::string id = peer + ":" + std::to_string(a.stream); const auto last = answered.find(id);
    if (a.at <= (last == answered.end() ? 0 : last->second) || a.at > unixTime() + 86400) return false; // a time far ahead would block all later wishes
    answered[id] = a.at; return true;
}
void Settings::keepAnswers(const Settings &before) {
    for (auto &[id, at] : before.answered) if (std::any_of(peers.begin(), peers.end(), [&](auto &p) { return id.rfind(p.id(), 0) == 0; })) { double &mine = answered[id]; mine = std::max(mine, at); }
}
void Settings::add(const Peer &p) {
    const std::string id = p.id();
    for (auto &old : peers) if (old.computer == p.computer && !p.computer.empty() && old.id() != id) {
        const std::string was = old.id(); std::erase_if(answered, [&](auto &a) { return a.first.rfind(was, 0) == 0; });
        for (auto &r : receives) if (r.peer == was) r.peer = id;
        for (auto &s : sends) std::replace(s.targets.begin(), s.targets.end(), was, id);
    }
    std::erase_if(peers, [&](auto &old) { return old.id() == id || (!p.computer.empty() && old.computer == p.computer); }); peers.push_back(p);
}

Settings Settings::read(const Json &j) {
    Settings s; if (const auto v = j["computer"].str(); unhex(v)) s.computer = v;
    for (int i = 0; i < 3; ++i) if (j["mode"].str() == kModes[i]) s.mode = ena_mode(i);
    s.visible = j["visible"].yes(true); s.resume = j["resume"].yes(true); s.paused = j["paused"].yes(); s.port = j["port"].whole(ENA_PORT); if (s.port < 1 || s.port > 65535) s.port = ENA_PORT;
    for (auto &[_, p] : j["peers"].items) { Peer x; x.computer = p["computer"].str(); x.name = p["name"].str(); x.address = p["address"].str(); if (unbase64(p["key"].str(), x.key) && s.peers.size() < ENA_MAX_PEERS) s.peers.push_back(x); }
    for (auto &[_, r] : j["sends"].items) { SendRoute x; x.id = r["id"].whole(-1); x.source = r["source"].str(); x.left = r["left"].whole(0); x.right = r["right"].whole(1); x.mute = r["mute"].yes(); x.targets = strings(r["targets"]); x.on = r["on"].yes(true); if (validStream(x.id)) s.sends.push_back(x); }
    for (auto &[_, r] : j["receives"].items) { ReceiveRoute x; x.peer = r["peer"].str(); x.stream = r["stream"].whole(-1); x.output = r["output"].str(kDefaultOutput); x.pair = r["pair"].whole(0); x.volume = r["volume"].num(1); x.on = r["on"].yes(true); if (validStream(x.stream)) s.receives.push_back(x); }
    for (auto &[name, v] : j["answered"].items) s.answered[name] = v.num();
    return s;
}
// The Swift side reads routes and peers strictly, so every field is always written.
Json Settings::json() const {
    Json p = Json::list(), s = Json::list(), r = Json::list(), a = Json::object();
    for (auto &x : peers) p.add(Json::object().set("key", base64(x.key)).set("computer", x.computer).set("name", x.name).set("address", x.address));
    for (auto &x : sends) { Json t = Json::list(); for (auto &i : x.targets) t.add(i); s.add(Json::object().set("id", x.id).set("source", x.source).set("left", x.left).set("right", x.right).set("mute", x.mute).set("targets", t).set("on", x.on)); }
    for (auto &x : receives) r.add(Json::object().set("peer", x.peer).set("stream", x.stream).set("output", x.output).set("pair", x.pair).set("volume", x.volume).set("on", x.on));
    for (auto &[name, v] : answered) a.set(name, v);
    return Json::object().set("computer", computer).set("mode", kModes[mode]).set("visible", visible).set("resume", resume).set("paused", paused).set("port", port).set("peers", p).set("sends", s).set("receives", r).set("answered", a);
}

Json slowJson(const PeerState::Slow &s) { return Json::object().set("why", s.why).set("app", s.app).set("output", s.output); }
PeerState PeerState::read(const Json &j) {
    PeerState s; s.name = j["name"].str(); s.os = j["os"].str(); s.kind = j["kind"].str("desktop"); s.app = j["app"].str();
    for (auto &[_, x] : j["streams"].items) s.streams.push_back({x["id"].whole(-1), x["name"].str(), x["kind"].str(), {x["slow"]["why"].str(), x["slow"]["app"].str(), x["slow"]["output"].str()}});
    for (auto &[_, x] : j["outputs"].items) s.outputs.push_back({x["id"].str(), x["name"].str(), x["kind"].str()});
    for (auto &[_, x] : j["playing"].items) s.playing.push_back({x["stream"].whole(-1), x["output"].str(), x["ms"].num()});
    for (auto &[_, x] : j["muted"].items) s.muted.push_back(x.whole(-1));
    for (auto &[_, x] : j["asks"].items) s.asks.push_back({x["stream"].whole(-1), x["output"].str(), x["at"].num()});
    return s;
}
PeerState PeerState::cleaned() const {
    auto tidy = [](const std::string &t) {
        std::string r;
        for (size_t i = 0; i < t.size();) {
            const auto c = uint8_t(t[i]); size_t n = 1; while (i + n < t.size() && (uint8_t(t[i + n]) & 0xC0) == 0x80) ++n; // one letter with all its bytes
            const bool control = c < 0x20 || c == 0x7F || (c == 0xC2 && n == 2 && uint8_t(t[i + 1]) < 0xA0);
            if (!control) { if (r.size() + n > 63) break; r.append(t, i, n); }
            i += n;
        }
        return r;
    };
    auto once = [](const auto &list, size_t limit, auto key) {
        auto out = list; out.clear(); std::set<decltype(key(list[0]))> seen;
        for (auto &x : list) if (out.size() < limit && seen.insert(key(x)).second) out.push_back(x);
        return out;
    };
    auto ours = [](auto list, auto key) { std::erase_if(list, [&](auto &x) { return key(x) < 0 || key(x) >= ENA_MAX_STREAMS; }); return list; };
    auto real = [](auto list, auto key) { std::erase_if(list, [&](auto &x) { return key(x).size() > 255; }); return list; }; auto output = [](auto &x) { return x.output; }; // no device has a longer id
    auto id = [](auto &x) { return x.id; }; auto stream = [](auto &x) { return x.stream; }; auto self = [](int x) { return x; };
    PeerState s; s.name = tidy(name); s.os = tidy(os); s.kind = tidy(kind); s.app = tidy(app);
    s.streams = once(ours(streams, id), ENA_MAX_STREAMS, id); s.outputs = once(real(outputs, id), 32, id); for (auto &x : s.streams) { x.name = tidy(x.name); x.kind = tidy(x.kind); x.slow = {tidy(x.slow.why), tidy(x.slow.app), tidy(x.slow.output)}; } for (auto &x : s.outputs) { x.name = tidy(x.name); x.kind = tidy(x.kind); }
    s.playing = once(real(ours(playing, stream), output), ENA_MAX_STREAMS, stream); for (auto &x : s.playing) x.ms = std::clamp(x.ms, 0.0, 10000.0);
    s.muted = once(ours(muted, self), ENA_MAX_STREAMS, self); s.asks = once(real(ours(asks, stream), output), ENA_MAX_STREAMS, stream); return s;
}
Json PeerState::json() const {
    Json st = Json::list(), ou = Json::list(), pl = Json::list(), mu = Json::list(), as = Json::list();
    for (auto &x : streams) { auto o = Json::object().set("id", x.id).set("name", x.name).set("kind", x.kind); if (!x.slow.why.empty()) o.set("slow", slowJson(x.slow)); st.add(o); }
    for (auto &x : outputs) ou.add(Json::object().set("id", x.id).set("name", x.name).set("kind", x.kind));
    for (auto &x : playing) pl.add(Json::object().set("stream", x.stream).set("output", x.output).set("ms", x.ms));
    for (int x : muted) mu.add(x);
    for (auto &x : asks) as.add(Json::object().set("stream", x.stream).set("output", x.output).set("at", x.at));
    return Json::object().set("name", name).set("os", os).set("kind", kind).set("app", app).set("streams", st).set("outputs", ou).set("playing", pl).set("muted", mu).set("asks", as);
}

// ---- The file

namespace {
struct Closer { void operator()(HANDLE h) const { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); } };
using File = std::unique_ptr<void, Closer>;
// Full access for this user, nothing for anyone else: the file holds the shared keys.
class OnlyMe {
  public:
    OnlyMe() {
        HANDLE raw = nullptr; if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return;
        const File token(raw); DWORD size = 0; GetTokenInformation(raw, TokenUser, nullptr, 0, &size); std::vector<uint8_t> user(size); wchar_t *sid = nullptr;
        if (!GetTokenInformation(raw, TokenUser, user.data(), size, &size) || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(user.data())->User.Sid, &sid)) return;
        const std::wstring rule = std::wstring(L"D:P(A;OICI;FA;;;") + sid + L")"; LocalFree(sid);
        ConvertStringSecurityDescriptorToSecurityDescriptorW(rule.c_str(), SDDL_REVISION_1, &attributes.lpSecurityDescriptor, nullptr);
    }
    ~OnlyMe() { if (attributes.lpSecurityDescriptor) LocalFree(attributes.lpSecurityDescriptor); }
    OnlyMe(const OnlyMe &) = delete;
    explicit operator bool() const { return attributes.lpSecurityDescriptor != nullptr; }
    SECURITY_ATTRIBUTES *get() { return &attributes; }
    void close(const std::wstring &folder) { // one that was there before
        BOOL has = FALSE, usual = FALSE; ACL *list = nullptr; if (!GetSecurityDescriptorDacl(attributes.lpSecurityDescriptor, &has, &list, &usual) || !has) return;
        std::wstring name = folder; SetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, list, nullptr);
    }

  private:
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
};
} // namespace

std::wstring Settings::directory(const std::string &profile) {
    wchar_t *local = nullptr; std::wstring base; const HRESULT r = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &local); if (SUCCEEDED(r)) base = local;
    CoTaskMemFree(local); if (FAILED(r)) throw Issue{"Your settings could not be read. Restart the app."}; return base + L"\\EasyNetworkedAudio" + (profile.empty() ? L"" : L"-" + wide(profile));
}
std::optional<Settings> Settings::load(const std::string &profile) {
    const std::wstring path = directory(profile) + L"\\settings.json";
    const Issue failed{"Your settings could not be read. Restart the app."}; File file;
    for (int i = 0;; ++i) { // a backup or a virus scanner may hold it for a moment
        file.reset(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr)); if (file.get() != INVALID_HANDLE_VALUE) break;
        const DWORD why = GetLastError(); if (why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND) return {};
        if (i == 20) throw failed; Sleep(100);
    }
    LARGE_INTEGER size{}; if (!GetFileSizeEx(file.get(), &size)) throw failed; std::string text(size_t(std::clamp<int64_t>(size.QuadPart, 0, 4 << 20)), 0); DWORD got = 0;
    if (!ReadFile(file.get(), text.data(), DWORD(text.size()), &got, nullptr)) throw failed;
    text.resize(got); const auto json = Json::parse(text.rfind("\xEF\xBB\xBF", 0) == 0 ? std::string_view(text).substr(3) : text);
    if (json && json->type == Json::Object) return read(*json);
    OnlyMe me; if (!me) return {}; // pairings may still be rescued by hand, but nobody else may read them
    const File copy(CreateFileW((path + L".damaged").c_str(), GENERIC_WRITE, 0, me.get(), CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)); if (copy.get() != INVALID_HANDLE_VALUE) WriteFile(copy.get(), text.data(), DWORD(text.size()), &got, nullptr);
    return {};
}
void Settings::save(const std::string &profile) const {
    const Issue failed{"Your settings could not be saved."}; const std::wstring folder = directory(profile), path = folder + L"\\settings.json", temporary = folder + L"\\" + wide(hex(randomID())) + L".tmp"; OnlyMe me;
    if (!me) throw failed; // rather not at all than readable for others
    if (!CreateDirectoryW(folder.c_str(), me.get())) { if (GetLastError() != ERROR_ALREADY_EXISTS) throw failed; me.close(folder); }
    const std::string text = json().dump(); DWORD wrote = 0; bool good = false;
    {
        const File file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, me.get(), CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        good = file.get() != INVALID_HANDLE_VALUE && WriteFile(file.get(), text.data(), DWORD(text.size()), &wrote, nullptr) && wrote == text.size() && FlushFileBuffers(file.get());
    }
    if (!good || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileW(temporary.c_str()); throw failed; }
}

} // namespace ena
