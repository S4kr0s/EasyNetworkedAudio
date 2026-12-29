#include "audio.h"
#include "timeline.h"
#include <initguid.h>
#include <algorithm>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <audiopolicy.h>
#include <cstring>
#include <endpointvolume.h>
#include <map>
#include <mmdeviceapi.h>
#include <mutex>
#include <set>
#include <tlhelp32.h>
#include <wrl/implements.h>
#include <functiondiscoverykeys_devpkey.h> // needs mmdeviceapi.h before it

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::FtmBase;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

namespace ena {
namespace {

struct Com { const HRESULT entered = CoInitializeEx(nullptr, COINIT_MULTITHREADED); ~Com() { if (SUCCEEDED(entered)) CoUninitialize(); } };
struct Handle {
    HANDLE raw = nullptr;
    Handle() = default;
    explicit Handle(HANDLE h) : raw(h) {}
    Handle(Handle &&o) noexcept : raw(std::exchange(o.raw, nullptr)) {}
    Handle &operator=(Handle &&o) noexcept { std::swap(raw, o.raw); return *this; }
    ~Handle() { if (raw && raw != INVALID_HANDLE_VALUE) CloseHandle(raw); }
};
using Format = std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)>;

const char *reason(HRESULT r) {
    switch (r) {
    case AUDCLNT_E_DEVICE_INVALIDATED: case AUDCLNT_E_RESOURCES_INVALIDATED: case HRESULT_FROM_WIN32(ERROR_NOT_FOUND): return "The device was disconnected.";
    case AUDCLNT_E_DEVICE_IN_USE: case AUDCLNT_E_EXCLUSIVE_MODE_ONLY: return "Another app has reserved this device for itself.";
    case AUDCLNT_E_SERVICE_NOT_RUNNING: return "The Windows Audio service is not running.";
    case E_ACCESSDENIED: return "Allow desktop apps to use the microphone in Settings, Privacy & security, Microphone.";
    case AUDCLNT_E_UNSUPPORTED_FORMAT: return "This device uses a sound format that is not supported.";
    default: return "The device could not be opened.";
    }
}
void check(HRESULT r) { if (FAILED(r)) throw Issue{reason(r)}; }

ComPtr<IMMDeviceEnumerator> enumerator() { ComPtr<IMMDeviceEnumerator> e; check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e))); return e; }
bool isFloat(const WAVEFORMATEX &f) {
    return f.wBitsPerSample == 32 && (f.wFormatTag == WAVE_FORMAT_IEEE_FLOAT || (f.wFormatTag == WAVE_FORMAT_EXTENSIBLE && reinterpret_cast<const WAVEFORMATEXTENSIBLE &>(f).SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT));
}

// Opens an endpoint in shared mode with the shortest period that suits the mode. Returns the period in frames.
UINT32 openShared(const std::wstring &id, ena_mode mode, DWORD flags, ComPtr<IAudioClient> &client, Format &format) {
    ComPtr<IMMDevice> device; check(enumerator()->GetDevice(id.c_str(), &device)); WAVEFORMATEX *raw = nullptr; ComPtr<IAudioClient3> modern;
    if (!flags && SUCCEEDED(device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, &modern))) { // loopback only exists on the older interface
        check(modern->GetMixFormat(&raw)); format.reset(raw); if (!isFloat(*raw)) check(AUDCLNT_E_UNSUPPORTED_FORMAT);
        UINT32 usual = 0, step = 0, least = 0, most = 0;
        if (SUCCEEDED(modern->GetSharedModeEnginePeriod(raw, &usual, &step, &least, &most)) && step) {
            const UINT32 wanted = UINT32(ena_mode_block(mode, raw->nSamplesPerSec)), period = std::clamp((wanted + step - 1) / step * step, least, most);
            if (SUCCEEDED(modern->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, raw, nullptr))) { client = modern; return period; }
        }
    }
    check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client));
    check(client->GetMixFormat(&raw)); format.reset(raw); if (!isFloat(*raw)) check(AUDCLNT_E_UNSUPPORTED_FORMAT);
    REFERENCE_TIME period = 0; check(client->GetDevicePeriod(&period, nullptr));
    check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | flags, 0, 0, raw, nullptr));
    return UINT32((period * raw->nSamplesPerSec + 5'000'000) / 10'000'000);
}

struct Activated : RuntimeClass<RuntimeClassFlags<ClassicCom>, FtmBase, IActivateAudioInterfaceCompletionHandler> {
    Handle done{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    STDMETHOD(ActivateCompleted)(IActivateAudioInterfaceAsyncOperation *) override { SetEvent(done.raw); return S_OK; }
};
constexpr int kProcessRate = 48000; // process loopback has no format of its own; Windows converts to what we ask for

// Everything that `process` and its children play, or everything else. Works from Windows 10 2004 with updates.
HRESULT openProcesses(DWORD process, bool leaveOut, ComPtr<IAudioClient> &client) {
    AUDIOCLIENT_ACTIVATION_PARAMS wish{}; wish.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    wish.ProcessLoopbackParams = {process, leaveOut ? PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE : PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE};
    PROPVARIANT packed{}; packed.vt = VT_BLOB; packed.blob.cbSize = sizeof wish; packed.blob.pBlobData = reinterpret_cast<BYTE *>(&wish);
    auto handler = Make<Activated>(); ComPtr<IActivateAudioInterfaceAsyncOperation> operation; ComPtr<IUnknown> result; HRESULT inner = E_FAIL;
    HRESULT r = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &packed, handler.Get(), &operation); if (FAILED(r)) return r;
    if (WaitForSingleObject(handler->done.raw, 5000) != WAIT_OBJECT_0) return E_PENDING;
    r = operation->GetActivateResult(&inner, &result); if (FAILED(r)) return r; if (FAILED(inner)) return inner;
    r = result.As(&client); if (FAILED(r)) return r;
    const WAVEFORMATEX f{WAVE_FORMAT_IEEE_FLOAT, 2, kProcessRate, kProcessRate * 8, 8, 32, 0};
    return client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 0, 0, &f, nullptr);
}
// ENA_ENDPOINT_LOOPBACK=1 takes the way of older systems, to test it.
std::atomic<bool> hearsEverything{GetEnvironmentVariableW(L"ENA_ENDPOINT_LOOPBACK", nullptr, 0) != 0}; std::atomic<int> refused{0}; // how often in a row

} // namespace

bool systemAudioHearsEverything() { return hearsEverything; }
const Port *Catalog::find(const std::vector<Port> &list, const std::string &id) {
    for (auto &p : list) if (p.id == id || (id.rfind(kAppPrefix, 0) == 0 && _stricmp(p.id.c_str(), id.c_str()) == 0)) return &p;
    return nullptr;
}

// ---- Devices and apps

namespace {

struct Notifier : RuntimeClass<RuntimeClassFlags<ClassicCom>, IMMNotificationClient> {
    Handle changed; explicit Notifier(HANDLE h) { DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &changed.raw, 0, FALSE, DUPLICATE_SAME_ACCESS); } // its own: Windows may still call while the watcher ends
    HRESULT tell() { SetEvent(changed.raw); return S_OK; }
    STDMETHOD(OnDeviceStateChanged)(LPCWSTR, DWORD) override { return tell(); }
    STDMETHOD(OnDeviceAdded)(LPCWSTR) override { return tell(); }
    STDMETHOD(OnDeviceRemoved)(LPCWSTR) override { return tell(); }
    STDMETHOD(OnDefaultDeviceChanged)(EDataFlow, ERole, LPCWSTR) override { return tell(); }
    STDMETHOD(OnPropertyValueChanged)(LPCWSTR, const PROPERTYKEY key) override { return key == PKEY_AudioEngine_DeviceFormat || key == PKEY_Device_FriendlyName ? tell() : S_OK; }
};
struct Variant { PROPVARIANT v; Variant() { PropVariantInit(&v); } ~Variant() { PropVariantClear(&v); } Variant(const Variant &) = delete; };

bool lessByName(const Port &a, const Port &b) {
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, wide(a.name).c_str(), -1, wide(b.name).c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
}
std::wstring describe(DWORD process) { // the name a program gives itself, such as "Google Chrome"
    const Handle h(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process)); wchar_t path[1024]; DWORD size = 1024; if (!h.raw || !QueryFullProcessImageNameW(h.raw, 0, path, &size)) return {};
    DWORD unused = 0; const DWORD bytes = GetFileVersionInfoSizeW(path, &unused); std::vector<uint8_t> info(bytes); if (!bytes || !GetFileVersionInfoW(path, 0, bytes, info.data())) return {};
    struct { WORD language, codepage; } *language = nullptr; UINT n = 0; if (!VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void **>(&language), &n) || n < 4) return {};
    wchar_t key[64], *text = nullptr; swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", language->language, language->codepage);
    return VerQueryValueW(info.data(), key, reinterpret_cast<void **>(&text), &n) && n > 1 ? text : L"";
}

// Which programs have opened a sound stream. An app stays listed until it ends, so a pause does not make it vanish.
class Apps {
  public:
    void read(const std::vector<ComPtr<IMMDevice>> &devices, std::vector<Port> &out, std::map<std::wstring, std::string> &busy) {
        std::map<DWORD, bool> playing; std::map<std::wstring, DWORD> by; std::map<std::wstring, ComPtr<IAudioSessionManager2>> kept;
        for (auto &d : devices) {
            wchar_t *raw = nullptr; if (FAILED(d->GetId(&raw))) continue; const std::wstring id = raw; CoTaskMemFree(raw);
            auto &manager = kept[id]; manager = managers[id]; if (!manager && FAILED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager))) continue;
            ComPtr<IAudioSessionEnumerator> sessions; int count = 0; if (FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&count))) { manager.Reset(); continue; }
            for (int i = 0; i < count; ++i) {
                ComPtr<IAudioSessionControl> session; ComPtr<IAudioSessionControl2> more; AudioSessionState state{}; DWORD process = 0;
                if (FAILED(sessions->GetSession(i, &session)) || FAILED(session.As(&more)) || more->IsSystemSoundsSession() == S_OK || FAILED(session->GetState(&state)) || state == AudioSessionStateExpired) continue;
                if (SUCCEEDED(more->GetProcessId(&process)) && process && process != GetCurrentProcessId()) { playing[process] |= state == AudioSessionStateActive; if (state == AudioSessionStateActive) by.emplace(id, process); }
            }
        }
        managers = std::move(kept);
        // Those that may not be watched, such as an app run as administrator, count as ended once they have no stream: their number may belong to another one next.
        std::erase_if(members, [&](auto &m) { return m.second.handle.raw ? ended(m.second.handle) : !playing.count(m.first); });
        std::erase_if(roots, [&](auto &r) { return r.second.handle.raw ? ended(r.second.handle) : std::none_of(members.begin(), members.end(), [&](auto &m) { return m.second.root == r.first; }); });
        std::erase_if(members, [&](auto &m) { return !roots.count(m.second.root); }); // its first process has ended but it plays on: look for its place again
        for (auto &[_, r] : roots) r.playing = false;
        if (std::any_of(playing.begin(), playing.end(), [&](auto &p) { return !members.count(p.first); })) { snapshot(); for (auto &[process, _] : playing) if (!members.count(process)) adopt(process); }
        for (auto &[process, active] : playing) if (auto m = members.find(process); m != members.end()) if (auto r = roots.find(m->second.root); r != roots.end()) r->second.playing |= active;
        for (auto &[id, process] : by) { const auto m = members.find(process); const auto r = m == members.end() ? roots.end() : roots.find(m->second.root); busy[id] = r == roots.end() ? "Windows" : r->second.name; }
        std::map<std::string, DWORD> best; // several copies of one program: the one that plays, and no needless switching
        for (auto &[process, r] : roots) {
            const auto b = best.find(r.key); if (b == best.end()) { best[r.key] = process; continue; }
            const auto rank = [&](DWORD p) { return roots[p].playing * 2 + (chosen[r.key] == p); }; if (rank(process) > rank(b->second)) b->second = process;
        }
        chosen = best;
        for (auto &[_, process] : best) { auto &r = roots[process]; Port p; p.id = kAppPrefix + r.exe; p.name = r.name; p.kind = "app"; p.rate = kProcessRate; p.process = process; out.push_back(p); }
    }

  private:
    struct Root { Handle handle; std::string exe, key, name; bool playing = false; };
    struct Member { Handle handle; DWORD root = 0; };
    struct Process { DWORD parent; std::wstring exe; };
    static bool ended(const Handle &h) { return WaitForSingleObject(h.raw, 0) == WAIT_OBJECT_0; }
    static uint64_t born(DWORD process) {
        const Handle h(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process)); FILETIME made{}, x, y, z; if (h.raw) GetProcessTimes(h.raw, &made, &x, &y, &z);
        return uint64_t(made.dwHighDateTime) << 32 | made.dwLowDateTime;
    }
    void snapshot() {
        processes.clear(); const Handle all(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)); PROCESSENTRY32W e{}; e.dwSize = sizeof e;
        if (all.raw != INVALID_HANDLE_VALUE) for (BOOL ok = Process32FirstW(all.raw, &e); ok; ok = Process32NextW(all.raw, &e)) processes[e.th32ProcessID] = {e.th32ParentProcessID, e.szExeFile};
    }
    void adopt(DWORD process) {
        const auto self = processes.find(process); if (self == processes.end() || _wcsicmp(self->second.exe.c_str(), L"svchost.exe") == 0) return; // Windows' own services
        DWORD root = process; auto here = self; // browsers play from a helper process: go up to the first process of the same program
        for (int i = 0; i < 16; ++i) {
            const auto parent = processes.find(here->second.parent); if (parent == processes.end()) break;
            const bool same = _wcsicmp(parent->second.exe.c_str(), here->second.exe.c_str()) == 0, hosted = _wcsicmp(here->second.exe.c_str(), L"msedgewebview2.exe") == 0; // web views belong to the app around them
            if ((!same && !hosted) || parent->first == GetCurrentProcessId() || born(parent->first) > born(here->first)) break;
            root = parent->first; here = parent;
        }
        members[process] = {Handle(OpenProcess(SYNCHRONIZE, FALSE, process)), root}; if (roots.count(root)) return;
        Root r; r.handle = Handle(OpenProcess(SYNCHRONIZE, FALSE, root)); r.exe = utf8(here->second.exe.c_str()); r.name = utf8(describe(root).c_str());
        std::wstring lower = here->second.exe; CharLowerBuffW(lower.data(), DWORD(lower.size())); r.key = utf8(lower.c_str());
        if (r.name.empty()) r.name = r.exe.substr(0, r.exe.rfind('.')); roots[root] = std::move(r);
    }
    std::map<std::wstring, ComPtr<IAudioSessionManager2>> managers;
    std::map<DWORD, Process> processes; std::map<DWORD, Member> members; std::map<DWORD, Root> roots; std::map<std::string, DWORD> chosen;
};

void readDevices(IMMDeviceEnumerator *all, EDataFlow flow, std::vector<Port> &out, std::vector<ComPtr<IMMDevice>> *devices) {
    ComPtr<IMMDeviceCollection> list; UINT count = 0; if (FAILED(all->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &list)) || FAILED(list->GetCount(&count))) return;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> d; ComPtr<IPropertyStore> store; wchar_t *id = nullptr; if (FAILED(list->Item(i, &d)) || FAILED(d->GetId(&id))) continue;
        Port p; p.device = id; p.id = utf8(id); p.kind = flow == eRender ? "speaker" : "input"; CoTaskMemFree(id); if (devices) devices->push_back(d);
        Variant name, format; if (FAILED(d->OpenPropertyStore(STGM_READ, &store)) || FAILED(store->GetValue(PKEY_Device_FriendlyName, &name.v)) || FAILED(store->GetValue(PKEY_AudioEngine_DeviceFormat, &format.v))) continue;
        if (format.v.vt != VT_BLOB || format.v.blob.cbSize < sizeof(PCMWAVEFORMAT)) continue;
        const auto *f = reinterpret_cast<const WAVEFORMATEX *>(format.v.blob.pBlobData); p.channels = f->nChannels; p.rate = int(f->nSamplesPerSec); p.name = name.v.vt == VT_LPWSTR ? utf8(name.v.pwszVal) : p.id;
        if (p.rate >= 8000 && p.rate <= 192000 && p.channels >= (flow == eRender ? 2 : 1)) out.push_back(p);
    }
    std::sort(out.begin(), out.end(), lessByName);
}
// The volume of an output that has no volume control of its own: Windows then turns the sound down before anybody gets it. 1 for all others.
float softVolume(IAudioEndpointVolume *v, bool &silent) {
    DWORD hardware = 0; BOOL muted = FALSE; float level = 0; silent = false; if (FAILED(v->QueryHardwareSupport(&hardware))) return 1;
    if (!(hardware & ENDPOINT_HARDWARE_SUPPORT_MUTE) && SUCCEEDED(v->GetMute(&muted)) && muted) silent = true;
    if (hardware & ENDPOINT_HARDWARE_SUPPORT_VOLUME || FAILED(v->GetMasterVolumeLevel(&level))) return 1;
    if (level < -90) silent = true;
    return std::pow(10.f, level / 20);
}
bool plays(IMMDevice *d) { ComPtr<IAudioEndpointVolume> v; bool silent = false; if (SUCCEEDED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &v))) softVolume(v.Get(), silent); return !silent; }

struct Elsewhere { int64_t seen = 0; std::string app, output; };
Catalog readCatalog(IMMDeviceEnumerator *all, Apps &apps, Elsewhere &elsewhere) {
    Catalog c; std::vector<ComPtr<IMMDevice>> outputs; std::vector<Port> running; readDevices(all, eCapture, c.inputs, nullptr); readDevices(all, eRender, c.outputs, &outputs);
    Port system; system.id = kSystemAudio; system.name = "System audio"; system.kind = "system"; system.rate = kProcessRate; ComPtr<IMMDevice> main; wchar_t *id = nullptr;
    if (SUCCEEDED(all->GetDefaultAudioEndpoint(eRender, eConsole, &main)) && SUCCEEDED(main->GetId(&id))) {
        const std::wstring found = id; CoTaskMemFree(id); const auto p = std::find_if(c.outputs.begin(), c.outputs.end(), [&](auto &o) { return o.device == found; });
        if (p != c.outputs.end()) { Port d = *p; d.id = kDefaultOutput; d.kind = "default"; system.device = d.device; if (hearsEverything) system.rate = d.rate; c.outputs.insert(c.outputs.begin(), d); }
    }
    // Sound on a second output would be missing from what the first one plays. Then all of it is collected the slow way, until that has been over for a while.
    std::map<std::wstring, std::string> busy; apps.read(outputs, running, busy); busy.erase(system.device);
    if (!busy.empty()) { const auto &[device, app] = *busy.begin(); const auto p = std::find_if(c.outputs.begin(), c.outputs.end(), [&, device = device](auto &o) { return o.device == device; }); elsewhere = {now(), app, p == c.outputs.end() ? "" : p->name}; }
    const bool split = elsewhere.seen && now() - elsewhere.seen <= 30'000'000'000; if (split) { c.elsewhereApp = elsewhere.app; c.elsewhereOutput = elsewhere.output; }
    system.direct = !hearsEverything && !system.device.empty() && !split && plays(main.Get());
    c.inputs.insert(c.inputs.begin(), system); std::sort(running.begin(), running.end(), lessByName); c.inputs.insert(c.inputs.end(), running.begin(), running.end()); return c;
}

} // namespace

Watcher::Watcher(std::function<void(Catalog)> f) : onChange(std::move(f)), changed(CreateEventW(nullptr, FALSE, TRUE, nullptr)), stopping(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
    thread = workerThread("ena.devices", [this] { run(); });
}
Watcher::~Watcher() { SetEvent(stopping); thread.join(); CloseHandle(changed); CloseHandle(stopping); }
void Watcher::run() {
    const Com com; ComPtr<IMMDeviceEnumerator> all; const auto notifier = Make<Notifier>(changed); Apps apps; Catalog last; bool first = true; Elsewhere elsewhere;
    const HANDLE events[] = {stopping, changed};
    while (WaitForMultipleObjects(2, events, FALSE, 2000) != WAIT_OBJECT_0) { // new apps are not announced, so look every two seconds
        if (!first && WaitForSingleObject(stopping, 30) == WAIT_OBJECT_0) break; // changes come in bursts
        if (!all) { try { all = enumerator(); all->RegisterEndpointNotificationCallback(notifier.Get()); } catch (const Issue &) { continue; } }
        Catalog now = readCatalog(all.Get(), apps, elsewhere); if (first || now != last) { first = false; last = now; onChange(std::move(now)); }
    }
    if (all) all->UnregisterEndpointNotificationCallback(notifier.Get());
}

// ---- Streams

Stream::Stream() : ready(CreateEventW(nullptr, FALSE, FALSE, nullptr)), stopping(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
Stream::~Stream() { stop(); client.Reset(); CloseHandle(ready); CloseHandle(stopping); }
void Stream::stop() { SetEvent(stopping); if (thread.joinable()) thread.join(); }
void Stream::start(const char *name, std::function<HRESULT()> body) {
    check(client->SetEventHandle(ready));
    thread = realtimeThread(name, [this, body = std::move(body)] { const Com com; const HRESULT r = body(); client->Stop(); if (FAILED(r)) failure = reason(r); });
}
bool Stream::wait(DWORD milliseconds, HRESULT &result) {
    const HANDLE events[] = {stopping, ready}; const DWORD woke = WaitForMultipleObjects(2, events, FALSE, milliseconds); UINT32 unused = 0;
    if (woke == WAIT_OBJECT_0) { result = S_OK; return false; }
    if (woke == WAIT_TIMEOUT) { result = client->GetCurrentPadding(&unused); if (FAILED(result)) return false; result = S_FALSE; return true; }
    result = S_OK; return true;
}

namespace {
// Our playbacks, for the capture that has to take them out again. Slots are used again but never freed, so the audio threads need no lock.
struct Slot { OwnSound sound; std::atomic<uint64_t> output{0}; bool used = false; int64_t freed = 0; };
constexpr int kSlots = ENA_MAX_PEERS * ENA_MAX_STREAMS; std::atomic<Slot *> slots[kSlots]; std::mutex slotLock;
uint64_t outputKey(const std::wstring &device) { return std::hash<std::wstring>{}(device) | 1; }
OwnSound *takeSlot(const std::wstring &device) {
    std::lock_guard hold(slotLock);
    for (auto &s : slots) { Slot *p = s.load(); if (p && (p->used || now() - p->freed < 1'000'000'000)) continue; if (!p) p = new Slot; /* a slot rests until its last frames have been played */ p->used = true; p->sound.begin(); p->output = outputKey(device); s = p; return &p->sound; }
    return nullptr;
}
void giveBack(OwnSound *own) { std::lock_guard hold(slotLock); for (auto &s : slots) if (Slot *p = s.load(); p && &p->sound == own) { p->used = false; p->freed = now(); } }

std::mutex knownLock; std::map<std::wstring, bool> inTime; std::set<std::wstring> changing; // what we learned about outputs since the start

struct VolumeWatch : RuntimeClass<RuntimeClassFlags<ClassicCom>, IAudioEndpointVolumeCallback> {
    IAudioEndpointVolume *volume; Slider slider; explicit VolumeWatch(IAudioEndpointVolume *v) : volume(v), slider(level(v)) {}
    STDMETHOD(OnNotify)(AUDIO_VOLUME_NOTIFICATION_DATA *) override { slider.set(level(volume), now()); return S_OK; } // unregistered before `volume` goes
    static float level(IAudioEndpointVolume *v) { bool silent; return softVolume(v, silent); }
};
struct SessionWatch : RuntimeClass<RuntimeClassFlags<ClassicCom>, IAudioSessionEvents> {
    OwnSound *own; explicit SessionWatch(OwnSound *o) : own(o) {}
    STDMETHOD(OnSimpleVolumeChanged)(float volume, BOOL mute, LPCGUID) override { own->gain = mute ? 0 : volume; return S_OK; }
    STDMETHOD(OnDisplayNameChanged)(LPCWSTR, LPCGUID) override { return S_OK; }
    STDMETHOD(OnIconPathChanged)(LPCWSTR, LPCGUID) override { return S_OK; }
    STDMETHOD(OnChannelVolumeChanged)(DWORD, float[], DWORD, LPCGUID) override { return S_OK; }
    STDMETHOD(OnGroupingParamChanged)(LPCGUID, LPCGUID) override { return S_OK; }
    STDMETHOD(OnStateChanged)(AudioSessionState) override { return S_OK; }
    STDMETHOD(OnSessionDisconnected)(AudioSessionDisconnectReason) override { return S_OK; }
};

// Some virtual outputs (Voicemeeter, cables) hand over what they play only 100 ms later. The time stamps tell: an ordinary output
// gives us its sound before it is heard, those give it afterwards. Oculus' virtual headphones do too, and mark every 30 ms with one
// sample at full level that nobody played.
bool handsOverInTime(const std::wstring &device) {
    ComPtr<IAudioClient> client; ComPtr<IAudioCaptureClient> capture; Format format(nullptr, CoTaskMemFree); openShared(device, ENA_FASTEST, AUDCLNT_STREAMFLAGS_LOOPBACK, client, format);
    const Handle ready(CreateEventW(nullptr, FALSE, FALSE, nullptr)); check(client->SetEventHandle(ready.raw)); check(client->GetService(IID_PPV_ARGS(&capture))); check(client->Start());
    int before = 0, after = 0, marks = 0; const int channels = format->nChannels; const int64_t end = now() + 500'000'000;
    while (before + after < 12 && now() < end) {
        WaitForSingleObject(ready.raw, 50); BYTE *data = nullptr; UINT32 frames = 0; DWORD flags = 0; UINT64 position = 0, stamp = 0;
        while (capture->GetBuffer(&data, &frames, &flags, &position, &stamp) == S_OK) { if (!(flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)) ++(int64_t(stamp) * 100 > now() ? before : after); if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) marks += loneSpikes(reinterpret_cast<const float *>(data), int(frames), channels); capture->ReleaseBuffer(frames); }
    }
    client->Stop(); return before > 3 * after && marks < 2;
}
} // namespace

bool outputChangesSound(const std::wstring &device) { std::lock_guard hold(knownLock); return changing.count(device) > 0; }

Pace::Pace(const Port &port, ena_mode mode) {
    Format format(nullptr, CoTaskMemFree); period = openShared(port.device, mode, 0, client, format); check(client->GetService(IID_PPV_ARGS(&render)));
    start("ena.pace", [this] {
        BYTE *data = nullptr; UINT32 buffer = 0, waiting = 0; HRESULT r = client->GetBufferSize(&buffer); if (FAILED(r)) return r;
        const UINT32 full = std::min(2 * period, buffer); if (SUCCEEDED(render->GetBuffer(period, &data))) render->ReleaseBuffer(period, AUDCLNT_BUFFERFLAGS_SILENT);
        r = client->Start(); if (FAILED(r)) return r;
        while (wait(2000, r)) {
            if (r == S_FALSE) return AUDCLNT_E_DEVICE_INVALIDATED;
            r = client->GetCurrentPadding(&waiting); if (FAILED(r)) return r; if (waiting >= full) continue;
            r = render->GetBuffer(full - waiting, &data); if (FAILED(r)) return r; r = render->ReleaseBuffer(full - waiting, AUDCLNT_BUFFERFLAGS_SILENT); if (FAILED(r)) return r;
        }
        return r;
    });
}
Pace::~Pace() { stop(); }

// False: this output cannot be heard in time, use the slow way.
bool Capture::openDirect(const Port &port, ena_mode mode) {
    try {
        std::optional<bool> known; { std::lock_guard hold(knownLock); if (auto k = inTime.find(port.device); k != inTime.end()) known = k->second; } if (known == false) return false;
        pace = std::make_unique<Pace>(port, mode);
        if (!known) { known = handsOverInTime(port.device); std::lock_guard hold(knownLock); inTime[port.device] = *known; if (!*known) { pace.reset(); return false; } }
        ComPtr<IMMDevice> d; check(enumerator()->GetDevice(port.device.c_str(), &d)); check(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &hook.volume));
        auto watch = Make<VolumeWatch>(hook.volume.Get()); check(hook.volume->RegisterControlChangeNotify(watch.Get())); hook.watch = watch; hook.slider = &watch->slider;
        Format format(nullptr, CoTaskMemFree); openShared(port.device, mode, AUDCLNT_STREAMFLAGS_LOOPBACK, client, format); rate = int(format->nSamplesPerSec); channels = format->nChannels; if (channels != 2) check(AUDCLNT_E_UNSUPPORTED_FORMAT); // more need mixing down, which process loopback does
        device = port.device; output = outputKey(device); removers.assign(kSlots, Remover(rate)); return direct = true;
    } catch (const Issue &) { hook.release(); pace.reset(); client.Reset(); return false; }
}

Capture::Capture(ena_engine *engine, const Port &port, const SendRoute &route, ena_mode mode) {
    const bool system = port.kind == "system", app = port.kind == "app"; Format format(nullptr, CoTaskMemFree);
    if (system && port.direct && openDirect(port, mode)) {}
    else if (app) { check(openProcesses(port.process, false, client)); rate = kProcessRate; }
    else if (system && !hearsEverything) {
        const HRESULT r = openProcesses(GetCurrentProcessId(), true, client); rate = kProcessRate;
        if (SUCCEEDED(r)) refused = 0;
        else { // right after Windows started this is only a matter of time; a Windows that keeps refusing cannot do it
            if (r != AUDCLNT_E_SERVICE_NOT_RUNNING && ++refused >= 10) hearsEverything = true;
            throw Issue{"System audio is being prepared."};
        }
    }
    else { if (port.device.empty()) check(AUDCLNT_E_DEVICE_INVALIDATED); openShared(port.device, mode, system ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0, client, format); rate = int(format->nSamplesPerSec); channels = format->nChannels; pauses = system; if (channels < 1) check(AUDCLNT_E_UNSUPPORTED_FORMAT); }
    loopback = system || app;
    if (loopback) { left = 0; right = std::min(1, channels - 1); }
    else if (channels == 1) left = right = 0;
    else { left = route.left; right = route.right; if (left < 0 || right < 0 || left >= channels || right >= channels) throw Issue{"Choose channels that this device has."}; }
    check(client->GetService(IID_PPV_ARGS(&capture)));
    source = ena_source_create(engine, route.id, rate); if (!source) throw Issue{"This device needs a sample rate from 8 to 192 kHz."};
    try { start("ena.capture", [this] { return run(); }); } catch (...) { ena_source_destroy(source); throw; }
}
void Capture::VolumeHook::release() { if (volume && watch) volume->UnregisterControlChangeNotify(watch.Get()); watch.Reset(); volume.Reset(); slider = nullptr; }
Capture::VolumeHook::~VolumeHook() { release(); }
Capture::~Capture() { stop(); ena_source_destroy(source); }

void Capture::removeOwn(float *stereo, int frames, int64_t heard) {
    for (int i = 0; i < kSlots; ++i) {
        const Slot *s = slots[i].load(std::memory_order_acquire); if (!s) return; // they fill up in order
        if (s->output != output) continue;
        removers[size_t(i)].remove(s->sound, stereo, frames, heard, room);
        if (removers[size_t(i)].hopeless()) { changed = true; return; }
    }
}

// Windows stamps process loopback packets 33 to 41 ms after the mixer made them, on every device tried (Realtek, VB-CABLE, Voicemeeter, Oculus; Windows 10 and 11).
constexpr int64_t kLoopbackDelay = 35'000'000;

HRESULT Capture::run() {
    static const float quiet[512] = {}; Timeline line(rate); float mine[2 * Remover::kBlock]; HRESULT r = client->Start(); if (FAILED(r)) return r;
    const int64_t delay = loopback && !direct ? kLoopbackDelay : 0; // only shown to the user; the packets themselves keep their pace
    auto silence = [&](int frames, int64_t time) { for (int n; frames > 0; frames -= n, time += int64_t(n * 1e9 / rate)) { n = std::min(frames, 512); ena_source_write(source, quiet, quiet, 1, n, time - delay); } };
    constexpr int64_t kBehind = 25'000'000; // endpoint loopback packets are up to 20 ms old when they come
    while (wait(pauses ? 10 : 2000, r)) {
        if (r == S_FALSE) { if (!pauses) return AUDCLNT_E_DEVICE_INVALIDATED; const int64_t from = line.written(); silence(line.idle(now(), kBehind), from); continue; }
        BYTE *data = nullptr; UINT32 frames = 0; DWORD flags = 0; UINT64 position = 0, stamp = 0;
        while ((r = capture->GetBuffer(&data, &frames, &flags, &position, &stamp)) == S_OK) {
            const int64_t time = flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR ? now() - int64_t(frames * 1e9 / rate) : int64_t(stamp) * 100, from = line.written(); const int missing = line.before(time, int(frames));
            if (missing > 0) silence(missing, from);
            if (missing < 0) { capture->ReleaseBuffer(frames); return AUDCLNT_E_RESOURCES_INVALIDATED; } // the computer slept or hung: a new stream starts clean
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) silence(int(frames), time);
            else if (direct) {
                // Stamped with when it will be heard here. We have it before that, and the other computer may be faster: so what counts is when the mixer made it.
                const auto *x = reinterpret_cast<const float *>(data); float peak = 0; for (int i = 0; i < int(frames) * channels; ++i) peak = std::max(peak, std::fabs(x[i])); const float volumeUndone = hook.slider->undo(peak, now()); const int64_t mixed = std::min(time, now() - int64_t(frames * 1e9 / rate));
                for (int done = 0, n; done < int(frames); done += n) {
                    n = std::min(int(frames) - done, Remover::kBlock); for (int i = 0; i < n; ++i) { mine[2 * i] = x[(done + i) * channels + left] * volumeUndone; mine[2 * i + 1] = x[(done + i) * channels + right] * volumeUndone; }
                    removeOwn(mine, n, time + int64_t(done * 1e9 / rate)); ena_source_write(source, mine, mine + 1, 2, n, mixed + int64_t(done * 1e9 / rate));
                }
                if (changed) { capture->ReleaseBuffer(frames); std::lock_guard hold(knownLock); changing.insert(device); return AUDCLNT_E_RESOURCES_INVALIDATED; }
            }
            else { const auto *x = reinterpret_cast<const float *>(data); ena_source_write(source, x + left, x + right, channels, int(frames), time - delay); }
            capture->ReleaseBuffer(frames);
        }
        if (FAILED(r)) return r;
        if (pace && pace->lost()) return AUDCLNT_E_DEVICE_INVALIDATED;
    }
    return r;
}

Playback::Playback(ena_engine *engine, uint64_t peer, int stream, const Port &port, int pair, ena_mode mode) {
    Format format(nullptr, CoTaskMemFree); period = openShared(port.device, mode, 0, client, format); rate = int(format->nSamplesPerSec); channels = format->nChannels; first = pair >= 0 && pair + 1 < channels ? pair : 0;
    if (channels < 2) throw Issue{"This output has only one channel."};
    check(client->GetBufferSize(&buffer)); check(client->GetService(IID_PPV_ARGS(&render))); check(client->GetService(IID_PPV_ARGS(&clock)));
    spare = mode == ENA_FASTEST ? 2'500'000 : mode == ENA_BALANCED ? 5'000'000 : 8'000'000 + int64_t(period * 1e9 / rate);
    sink = ena_sink_create(engine, peer, stream, rate, mode); if (!sink) throw Issue{"This output is not ready."};
    if (first == 0) own = takeSlot(port.device); // only the first two channels are ever captured
    if (own) {
        ComPtr<ISimpleAudioVolume> volume; float level = 1; BOOL mute = FALSE; const auto watch = Make<SessionWatch>(own); sessionWatch = watch;
        if (SUCCEEDED(client->GetService(IID_PPV_ARGS(&session)))) session->RegisterAudioSessionNotification(watch.Get());
        if (SUCCEEDED(client->GetService(IID_PPV_ARGS(&volume))) && SUCCEEDED(volume->GetMasterVolume(&level)) && SUCCEEDED(volume->GetMute(&mute))) own->gain = mute ? 0 : level;
    }
    try { start("ena.playback", [this] { return run(); }); } catch (...) { release(); throw; }
}
Playback::~Playback() { stop(); release(); }
void Playback::release() { if (session && sessionWatch) session->UnregisterAudioSessionNotification(sessionWatch.Get()); if (own) { UINT32 waiting = 0; client->GetCurrentPadding(&waiting); own->finish(waiting); giveBack(own); own = nullptr; } ena_sink_destroy(sink); }

HRESULT Playback::run() {
    BYTE *data = nullptr; UINT64 frequency = 0, written = 0; HRESULT r = clock->GetFrequency(&frequency); if (FAILED(r) || !frequency) return FAILED(r) ? r : E_FAIL;
    const UINT32 begin = std::min(period, buffer); r = render->GetBuffer(begin, &data); if (FAILED(r)) return r;
    render->ReleaseBuffer(begin, AUDCLNT_BUFFERFLAGS_SILENT); written = begin; if (own) own->write(nullptr, nullptr, 0, int(begin)); r = client->Start(); if (FAILED(r)) return r;
    HeardClock device; const int64_t block = int64_t(period * 1e9 / rate); Handover handover(block, spare); const Handle timer{CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)};
    while (wait(2000, r)) {
        if (r == S_FALSE) return AUDCLNT_E_DEVICE_INVALIDATED;
        int64_t t = now(); const int64_t early = handover.asked(t) - t;
        if (LARGE_INTEGER pause; timer.raw && early > 1'000'000) { pause.QuadPart = -early / 100; if (SetWaitableTimer(timer.raw, &pause, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer.raw, 20); t = now(); }
        handover.wrote(t);
        UINT32 padding = 0; r = client->GetCurrentPadding(&padding); if (FAILED(r)) return r;
        const UINT32 full = std::min(period + UINT32(double(handover.cushion()) * rate / 1e9), buffer); if (padding >= full) continue;
        UINT64 position = 0, stamp = 0; int64_t heard = t + int64_t(padding * 1e9 / rate);
        if (clock->GetPosition(&position, &stamp) == S_OK && position && device.report(t, int64_t(stamp) * 100 - int64_t(double(position) * 1e9 / double(frequency)), block)) { handover.missed(t); ++dry; }
        if (device) { heard = device.of(written, rate); if (own) own->heard(device.of(0, rate)); }
        const UINT32 frames = full - padding; r = render->GetBuffer(frames, &data); if (FAILED(r)) return r;
        auto *x = reinterpret_cast<float *>(data); if (channels > 2) std::memset(x, 0, size_t(frames) * size_t(channels) * sizeof(float));
        ena_sink_read(sink, x + first, x + first + 1, channels, int(frames), heard, false); if (own) own->write(x + first, x + first + 1, channels, int(frames)); r = render->ReleaseBuffer(frames, 0); if (FAILED(r)) return r; written += frames;
    }
    return r;
}

} // namespace ena
