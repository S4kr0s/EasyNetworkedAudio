// ena-host: ena.dll without a window, for tests and measurements (see bench.cpp for the --bench flags).
//
//     --headless <seconds> <log> [--profile <name>]    runs the routes of settings.json, writes its status to <log>
//     --devices  [<log>]                                lists what can be sent and played on
#include "../src/json.h"
#include "bench.h"
#include "ena_hub.h"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
#include <windows.h>

namespace {
std::string text(int (*read)(ena_hub *, char *, int), ena_hub *h) { std::string s(4096, 0); for (;;) { const int n = read(h, s.data(), int(s.size())); const bool fits = n <= int(s.size()); s.resize(size_t(n)); if (fits) return s; } }
void write(const std::string &path, const std::string &content) {
    FILE *f = stdout; if (!path.empty() && (fopen_s(&f, (path + ".new").c_str(), "wb") || !f)) return;
    std::fwrite(content.data(), 1, content.size(), f); if (path.empty()) return;
    std::fclose(f); MoveFileExA((path + ".new").c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}
// The same lines as the headless mode on macOS.
std::string summary(const ena::Json &s) {
    std::string out; char b[512]; const auto error = [](const ena::Json &j) { return j["error"].str("-"); };
    for (auto &[_, p] : s["peers"].items) { std::snprintf(b, sizeof b, "peer %s online %d wireless %d rtt %.2f at %s\n", p["name"].str().c_str(), p["online"].yes(), p["wireless"].yes(), p["roundTrip"].num(), p["address"].str().c_str()); out += b; }
    for (auto &[_, p] : s["sends"].items) { std::snprintf(b, sizeof b, "send %d running %s rate %d direct %d error %s\n", p["id"].whole(), p["running"].yes() ? "true" : "false", p["rate"].whole(), p["direct"].yes(), error(p).c_str()); out += b; }
    for (auto &[_, p] : s["receives"].items) {
        std::snprintf(b, sizeof b, "receive %s:%d running %d latency %.2f margin %.2f drift %.1f gaps %.0f dry %d error %s\n", p["peer"].str().c_str(), p["stream"].whole(), p["running"].yes(), p["latency"].num(), p["margin"].num(), p["drift"].num(), p["gaps"].num(), p["dry"].whole(), error(p).c_str()); out += b;
    }
    return out + s["networkError"].str("network ok");
}
} // namespace

int wmain(int count, wchar_t **raw) {
    std::vector<std::string> a; for (int i = 1; i < count; ++i) { char b[1024]; WideCharToMultiByte(CP_UTF8, 0, raw[i], -1, b, sizeof b, nullptr, nullptr); a.push_back(b); }
    if (const int code = bench(a); code >= 0) return code;
    const auto after = [&](const char *flag, size_t n) { const auto i = std::find(a.begin(), a.end(), flag); return size_t(a.end() - i) > n && (i + ptrdiff_t(n))->rfind("--", 0) != 0 ? *(i + ptrdiff_t(n)) : std::string(); };
    const std::string profile = after("--profile", 1); const bool devices = std::find(a.begin(), a.end(), "--devices") != a.end(); const std::string log = devices ? after("--devices", 1) : after("--headless", 2);
    if (!devices && log.empty()) { std::puts("ena-host --headless <seconds> <log> [--profile <name>] | --devices [<log>] | --bench-..."); return 2; }

    const HANDLE changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ena_hub *hub = ena_hub_start(profile.c_str(), ENA_VERSION, [](void *event, int) { SetEvent(event); }, changed);
    if (devices) { std::string list; for (int i = 0; i < 100 && list.size() < 40; ++i) { WaitForSingleObject(changed, 100); list = text(ena_hub_devices, hub); } write(log, list + "\n"); ena_hub_stop(hub); return 0; }
    const ULONGLONG end = GetTickCount64() + ULONGLONG(std::atof(after("--headless", 1).c_str()) * 1000);
    while (GetTickCount64() < end) if (WaitForSingleObject(changed, 200) == WAIT_OBJECT_0) if (const auto s = ena::Json::parse(text(ena_hub_status, hub))) write(log, summary(*s));
    ena_hub_stop(hub); return 0;
}
