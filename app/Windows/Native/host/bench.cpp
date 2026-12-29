// Black-box latency measurement, the counterpart of app/Core/Bench.swift with the same logs. It shares no code with the audio path it judges.
//
//     --bench-click  <device> <seconds> <log>          plays quiet clicks, logs when each one leaves the device (by the driver's account) and when it was written
//     --bench-tone   <device> <seconds> <log>          plays the quiet, steady tone that --bench-purity on a Mac listens for
//     --bench-listen <device> <seconds> <log>          records an input (or what an output plays), logs when each click arrives
//     --bench-clock-serve <port> <seconds>             answers clock questions from the other machine
//     --bench-clock-ask <host> <port> <log>            logs other clock minus this clock, from the fastest answers
//
// <device>: an endpoint id, "default" (output), or a part of the name. --bench-listen also takes "mixer" (or "mixer:<process id>"): the moment the Windows mixer
// has finished a block, which is the earliest any speaker could play it. Virtual cables add up to 150 ms after that and hide it in their clocks.
// `--bench-short` lets --bench-click use the shortest period
// instead of the 10 ms of ordinary apps. Times are QueryPerformanceCounter nanoseconds of the sample itself, not of the wake-up.
#include "bench.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <algorithm>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <avrt.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h> // needs mmdeviceapi.h before it
using Microsoft::WRL::ComPtr;

namespace {
constexpr float kLevel = 0.0005f; constexpr double kPeriod = 0.25;

double now() { static const double scale = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1e9 / double(f.QuadPart); }(); LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart) * scale; }
std::string line(const char *format, auto... values) { char b[256]; std::snprintf(b, sizeof b, format, values...); return b; }
int finish(const std::string &log, const std::vector<std::string> &lines, bool ok) {
    FILE *f = nullptr; if (fopen_s(&f, log.c_str(), "wb") || !f) return 2;
    for (auto &l : lines) std::fprintf(f, "%s\n", l.c_str());
    std::fclose(f); return ok ? 0 : 1;
}

struct Device { ComPtr<IMMDevice> device; bool output = false; };
Device find(const std::string &wanted, bool outputFirst) {
    ComPtr<IMMDeviceEnumerator> all; Device found; if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)))) return found;
    if (wanted == "default") { all->GetDefaultAudioEndpoint(eRender, eConsole, &found.device); found.output = true; return found; }
    wchar_t text[512]; MultiByteToWideChar(CP_UTF8, 0, wanted.c_str(), -1, text, 512);
    for (const EDataFlow flow : {outputFirst ? eRender : eCapture, outputFirst ? eCapture : eRender}) {
        ComPtr<IMMDeviceCollection> list; UINT n = 0; if (FAILED(all->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &list)) || FAILED(list->GetCount(&n))) continue;
        for (UINT i = 0; i < n; ++i) {
            ComPtr<IMMDevice> d; ComPtr<IPropertyStore> store; wchar_t *id = nullptr; PROPVARIANT name; PropVariantInit(&name);
            if (FAILED(list->Item(i, &d)) || FAILED(d->GetId(&id)) || FAILED(d->OpenPropertyStore(STGM_READ, &store)) || FAILED(store->GetValue(PKEY_Device_FriendlyName, &name))) continue;
            const bool hit = !wcscmp(id, text) || (name.vt == VT_LPWSTR && wcsstr(name.pwszVal, text)); CoTaskMemFree(id); PropVariantClear(&name);
            if (hit) { found.device = d; found.output = flow == eRender; return found; }
        }
    }
    return found;
}

int click(const std::string &id, double seconds, const std::string &log, bool brief, bool tone = false) {
    const Device d = find(id, true); if (!d.device || !d.output) return finish(log, {"error,no output " + id}, false);
    ComPtr<IAudioClient3> client; ComPtr<IAudioRenderClient> render; ComPtr<IAudioClock> clock; WAVEFORMATEX *f = nullptr; UINT32 usual = 0, step = 0, least = 0, most = 0, buffer = 0; UINT64 frequency = 1; const HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HRESULT r = d.device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, &client); if (SUCCEEDED(r)) r = client->GetMixFormat(&f);
    if (SUCCEEDED(r) && brief) { r = client->GetSharedModeEnginePeriod(f, &usual, &step, &least, &most); if (SUCCEEDED(r)) r = client->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, least, f, nullptr); }
    else if (SUCCEEDED(r)) r = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, f, nullptr);
    if (SUCCEEDED(r)) r = client->SetEventHandle(ready); if (SUCCEEDED(r)) r = client->GetBufferSize(&buffer); if (SUCCEEDED(r)) r = client->GetService(IID_PPV_ARGS(&render)); if (SUCCEEDED(r)) r = client->GetService(IID_PPV_ARGS(&clock)); if (SUCCEEDED(r)) r = clock->GetFrequency(&frequency);
    if (FAILED(r)) return finish(log, {line("error,open %08lx", r)}, false);
    const double rate = f->nSamplesPerSec; const int channels = f->nChannels; const UINT64 every = UINT64(rate * kPeriod); UINT64 written = 0; struct Position { double time, zero; }; std::vector<Position> positions; positions.reserve(size_t(seconds * 1000)); struct Click { UINT64 frame; double written; }; std::vector<Click> clicks;
    DWORD task = 0; AvSetMmThreadCharacteristicsW(L"Pro Audio", &task); BYTE *data = nullptr; render->GetBuffer(buffer, &data); render->ReleaseBuffer(buffer, AUDCLNT_BUFFERFLAGS_SILENT); written = buffer; client->Start();
    for (const double end = now() + seconds * 1e9; now() < end;) {
        WaitForSingleObject(ready, 500); UINT64 at = 0, stamp = 0; if (clock->GetPosition(&at, &stamp) == S_OK && at) positions.push_back({double(stamp) * 100, double(stamp) * 100 - double(at) * 1e9 / double(frequency)});
        UINT32 padding = 0; if (FAILED(client->GetCurrentPadding(&padding))) break; if (tone && !padding && written > buffer) clicks.push_back({written, now()}); // ran dry: a gap of this program
        const UINT32 n = buffer - padding; if (!n || FAILED(render->GetBuffer(n, &data))) continue;
        auto *x = reinterpret_cast<float *>(data);
        if (tone) for (UINT32 i = 0; i < n; ++i) { const float v = 0.002f * float(std::sin(2 * 3.14159265358979323846 * 997 * double(written + i) / rate)); for (int c = 0; c < channels; ++c) *x++ = v; }
        else for (UINT32 i = 0; i < n; ++i) { const bool hit = (written + i) % every == every - 1; for (int c = 0; c < channels; ++c) *x++ = hit ? kLevel : 0; if (hit) clicks.push_back({written + i, now()}); }
        render->ReleaseBuffer(n, 0); written += n;
    }
    client->Stop(); REFERENCE_TIME latency = 0; client->GetStreamLatency(&latency);
    // A driver that reports its position in coarse steps can only make a click look later, so the earliest answer nearby is the true one.
    std::vector<std::string> lines = {line("info,rate %.0f buffer %u stream latency %.2f ms", rate, buffer, double(latency) / 1e4)};
    if (tone) { lines.push_back(line("tone,ran dry %zu times", clicks.size())); return finish(log, lines, true); }
    for (const Click &c : clicks) {
        const double offset = double(c.frame) * 1e9 / rate; double zero = 1e300; for (auto &p : positions) if (std::fabs(p.time - (p.zero + offset)) < 5e8) zero = std::min(zero, p.zero);
        if (zero < 1e300 && !positions.empty() && zero + offset < positions.back().time) lines.push_back(line("click,%.0f,%.0f", zero + offset, c.written));
    }
    return finish(log, lines, lines.size() > 1);
}

struct Opened : Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, Microsoft::WRL::FtmBase, IActivateAudioInterfaceCompletionHandler> {
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    STDMETHOD(ActivateCompleted)(IActivateAudioInterfaceAsyncOperation *) override { SetEvent(done); return S_OK; }
};
// Everything any program plays, or only what `process` plays, straight from the Windows mixer: no driver and no virtual cable in between.
HRESULT openMixer(ComPtr<IAudioClient> &client, DWORD process) {
    AUDIOCLIENT_ACTIVATION_PARAMS p{}; p.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK; p.ProcessLoopbackParams = {process ? process : GetCurrentProcessId(), process ? PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE : PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE};
    PROPVARIANT v{}; v.vt = VT_BLOB; v.blob.cbSize = sizeof p; v.blob.pBlobData = reinterpret_cast<BYTE *>(&p); auto opened = Microsoft::WRL::Make<Opened>(); ComPtr<IActivateAudioInterfaceAsyncOperation> op; ComPtr<IUnknown> result; HRESULT inner = E_FAIL;
    HRESULT r = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &v, opened.Get(), &op); if (FAILED(r)) return r;
    WaitForSingleObject(opened->done, 5000); r = op->GetActivateResult(&inner, &result); return FAILED(r) ? r : FAILED(inner) ? inner : result.As(&client);
}

int listen(const std::string &id, double seconds, const std::string &log) {
    const bool mixer = id.rfind("mixer", 0) == 0; Device d; if (!mixer) d = find(id, false); if (!mixer && !d.device) return finish(log, {"error,no device " + id}, false);
    ComPtr<IAudioClient> client; ComPtr<IAudioCaptureClient> capture; WAVEFORMATEX plain{WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 384000, 8, 32, 0}, *f = &plain; const HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HRESULT r = mixer ? openMixer(client, id.size() > 6 ? DWORD(std::atoi(id.c_str() + 6)) : 0) : d.device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client); if (SUCCEEDED(r) && !mixer) r = client->GetMixFormat(&f);
    if (SUCCEEDED(r)) r = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | (d.output || mixer ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0), 2'000'000, 0, f, nullptr);
    if (SUCCEEDED(r)) r = client->SetEventHandle(ready); if (SUCCEEDED(r)) r = client->GetService(IID_PPV_ARGS(&capture));
    if (FAILED(r)) return finish(log, {line("error,open %08lx", r)}, false);
    const double rate = f->nSamplesPerSec; const int channels = f->nChannels; std::vector<float> pcm; pcm.reserve(size_t((seconds + 2) * rate)); struct Block { size_t first; double time; }; std::vector<Block> blocks; blocks.reserve(size_t(seconds * 1000));
    DWORD task = 0; AvSetMmThreadCharacteristicsW(L"Pro Audio", &task); client->Start();
    for (const double end = now() + seconds * 1e9; now() < end;) {
        WaitForSingleObject(ready, 100); BYTE *data = nullptr; UINT32 n = 0; DWORD flags = 0; UINT64 at = 0, stamp = 0;
        while (capture->GetBuffer(&data, &n, &flags, &at, &stamp) == S_OK) {
            blocks.push_back({pcm.size(), double(stamp) * 100 + (mixer ? n * 1e9 / rate : 0)}); const auto *x = reinterpret_cast<const float *>(data);
            for (UINT32 i = 0; i < n; ++i) pcm.push_back(flags & AUDCLNT_BUFFERFLAGS_SILENT ? 0 : x[i * UINT32(channels)]);
            capture->ReleaseBuffer(n);
        }
    }
    client->Stop(); std::vector<std::string> lines = {line("info,rate %.0f frames %zu blocks %zu%s", rate, pcm.size(), blocks.size(), mixer ? " mixer" : d.output ? " loopback" : "")}; const float threshold = kLevel * 0.35f; const size_t hold = size_t(rate * 0.1); size_t block = 0;
    for (size_t i = 0; i < pcm.size();) {
        if (std::fabs(pcm[i]) <= threshold) { ++i; continue; }
        size_t best = i; for (size_t j = i; j < std::min(pcm.size(), i + 64); ++j) if (std::fabs(pcm[j]) > std::fabs(pcm[best])) best = j;
        const float l = best ? std::fabs(pcm[best - 1]) : 0, m = std::fabs(pcm[best]), n = best + 1 < pcm.size() ? std::fabs(pcm[best + 1]) : 0, bend = l - 2 * m + n;
        const double frame = double(best) + (bend == 0 ? 0 : 0.5 * double(l - n) / double(bend)); while (block + 1 < blocks.size() && blocks[block + 1].first <= best) ++block;
        lines.push_back(line("heard,%.0f,%.6f", blocks[block].time + (frame - double(blocks[block].first)) / rate * 1e9, double(m))); i = best + hold;
    }
    return finish(log, lines, lines.size() > 1);
}

struct Answer { uint64_t id; double time; };
SOCKET udp(uint16_t port, int timeout) {
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP); sockaddr_in me{}; me.sin_family = AF_INET; me.sin_port = htons(port);
    const DWORD t = DWORD(timeout); setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&t), sizeof t); return bind(s, reinterpret_cast<sockaddr *>(&me), sizeof me) == 0 ? s : INVALID_SOCKET;
}
int serveClock(uint16_t port, double seconds) {
    const SOCKET s = udp(port, 200); if (s == INVALID_SOCKET) return 1;
    for (const double end = now() + seconds * 1e9; now() < end;) {
        sockaddr_in from{}; int size = sizeof from; uint64_t id = 0; if (recvfrom(s, reinterpret_cast<char *>(&id), 8, 0, reinterpret_cast<sockaddr *>(&from), &size) != 8) continue;
        const Answer a{id, now()}; sendto(s, reinterpret_cast<const char *>(&a), 16, 0, reinterpret_cast<const sockaddr *>(&from), size);
    }
    return 0;
}
int askClock(const std::string &host, uint16_t port, const std::string &log) {
    const SOCKET s = udp(0, 200); sockaddr_in to{}; to.sin_family = AF_INET; to.sin_port = htons(port); inet_pton(AF_INET, host.c_str(), &to.sin_addr); struct Sample { double rtt, offset; }; std::vector<Sample> samples;
    for (uint64_t i = 1; i <= 400; ++i) {
        const double t0 = now(); sendto(s, reinterpret_cast<const char *>(&i), 8, 0, reinterpret_cast<const sockaddr *>(&to), sizeof to);
        Answer a{}; const int n = recv(s, reinterpret_cast<char *>(&a), 16, 0); const double t1 = now(); if (n == 16 && a.id == i) samples.push_back({t1 - t0, a.time - (t0 + t1) / 2}); Sleep(3);
    }
    if (samples.size() <= 20) return finish(log, {line("error,only %zu answers", samples.size())}, false);
    std::sort(samples.begin(), samples.end(), [](auto &a, auto &b) { return a.rtt < b.rtt; }); std::vector<double> best; for (int i = 0; i < 10; ++i) best.push_back(samples[size_t(i)].offset); std::sort(best.begin(), best.end());
    return finish(log, {line("offset,%.0f,%.0f,%.0f", best[5], samples[0].rtt, best[9] - best[0])}, true);
}
} // namespace

int bench(const std::vector<std::string> &a) {
    auto rest = [&](const char *flag, size_t count) { const auto i = std::find(a.begin(), a.end(), flag); return size_t(a.end() - i) > count ? std::vector<std::string>(i + 1, i + 1 + ptrdiff_t(count)) : std::vector<std::string>{}; };
    const auto number = [](const std::string &s) { return std::atof(s.c_str()); }; const auto port = [](const std::string &s) { return uint16_t(std::atoi(s.c_str())); };
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (const auto x = rest("--bench-click", 3); !x.empty()) return click(x[0], number(x[1]), x[2], std::find(a.begin(), a.end(), "--bench-short") != a.end());
    if (const auto x = rest("--bench-tone", 3); !x.empty()) return click(x[0], number(x[1]), x[2], false, true);
    if (const auto x = rest("--bench-listen", 3); !x.empty()) return listen(x[0], number(x[1]), x[2]);
    if (const auto x = rest("--bench-clock-serve", 2); !x.empty()) return serveClock(port(x[0]), number(x[1]));
    if (const auto x = rest("--bench-clock-ask", 3); !x.empty()) return askClock(x[0], port(x[1]), x[2]);
    return -1;
}
