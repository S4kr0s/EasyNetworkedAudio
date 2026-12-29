// Windows audio: what can be captured or played on, and the streams themselves (WASAPI shared mode, event driven).
#pragma once
#include "echo.h"
#include "settings.h"
#include "../../../../packages/core/src/platform.h"
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <wrl/client.h>

struct IAudioClient;
struct IAudioCaptureClient;
struct IAudioRenderClient;
struct IAudioClock;
struct IAudioEndpointVolume;
struct IAudioEndpointVolumeCallback;
struct IAudioSessionControl;
struct IAudioSessionEvents;

namespace ena {

struct Port {
    std::string id, name, kind; // kind: "system", "app", "input", "default" or "speaker", as peers get to see it
    int channels = 2, rate = 48000;
    std::wstring device;        // the endpoint; empty for sound taken from processes
    DWORD process = 0;          // the first process of the app
    bool direct = false;        // system audio: this output plays all of it, so it can be heard there (see Capture)
    bool operator==(const Port &) const = default;
};
struct Catalog {
    std::vector<Port> inputs, outputs;
    bool operator==(const Catalog &) const = default;
    static const Port *find(const std::vector<Port> &list, const std::string &id);
};

// Watches devices and the apps that play sound. `onChange` comes from its own thread, first right after the start.
class Watcher {
  public:
    explicit Watcher(std::function<void(Catalog)> onChange);
    ~Watcher();
    void refresh() { SetEvent(changed); }

  private:
    void run();
    std::function<void(Catalog)> onChange;
    HANDLE changed, stopping;
    std::thread thread;
};

// A thread that Windows Audio wakes once per block.
class Stream {
  public:
    // An error text once the device is gone or refuses to go on; the owner then closes the stream.
    const char *lost() const { return failure.load(); }

  protected:
    Stream();
    ~Stream();
    void start(const char *name, std::function<HRESULT()> body);
    void stop();
    bool wait(DWORD milliseconds, HRESULT &result); // false: end now
    Microsoft::WRL::ComPtr<IAudioClient> client;
    HANDLE ready, stopping;

  private:
    std::thread thread;
    std::atomic<const char *> failure{nullptr};
};

// Plays silence in the shortest blocks an output has. Windows then mixes everything on that output in such short blocks,
// not only 10 ms at a time, and keeps mixing while nothing else plays.
class Pace : Stream {
  public:
    Pace(const Port &, ena_mode);
    ~Pace();
    using Stream::lost;

  private:
    Microsoft::WRL::ComPtr<IAudioRenderClient> render;
    UINT32 period = 0;
};

// A device, an app or the whole system feeding one stream. Constructors throw Issue.
//
// System audio has two ways in. Windows can leave out our own playback itself, but then takes 35 to 50 ms, and that is all it offers for a
// single app. What an output plays can be had before it is heard; `direct` takes that way and removes our own playback here (echo.h).
class Capture : Stream {
  public:
    Capture(ena_engine *, const Port &, const SendRoute &, ena_mode);
    ~Capture();
    using Stream::lost;
    bool isDirect() const { return direct; }
    ena_source *source = nullptr;
    int rate = 0;

  private:
    HRESULT run();
    Microsoft::WRL::ComPtr<IAudioCaptureClient> capture;
    int channels = 2, left = 0, right = 1;
    void removeOwn(float *stereo, int frames, int64_t heard);
    bool openDirect(const Port &, ena_mode);
    bool loopback = false, direct = false, changed = false;
    std::unique_ptr<Pace> pace;
    std::vector<Remover> removers; Remover::Room room; uint64_t output = 0; std::wstring device;
    struct VolumeHook { // follows what the output's volume does to the sound before we get it
        Microsoft::WRL::ComPtr<IAudioEndpointVolume> volume; Microsoft::WRL::ComPtr<IAudioEndpointVolumeCallback> watch; const Slider *slider = nullptr;
        void release() { if (volume && watch) volume->UnregisterControlChangeNotify(watch.Get()); watch.Reset(); volume.Reset(); slider = nullptr; }
        ~VolumeHook() { release(); }
    } hook;
    bool pauses = false; // endpoint loopback: no packets while nothing plays
};

// True once this Windows turned out unable to leave out our own playback. System audio then comes from the default output, with everything on it.
bool systemAudioHearsEverything();
// True for an output that changes the sound (an effect, for example), so that our own playback cannot be removed from it.
bool outputChangesSound(const std::wstring &device);

// A stream from another computer, playing on a device here.
class Playback : Stream {
  public:
    Playback(ena_engine *, uint64_t peer, int stream, const Port &, int pair, ena_mode);
    ~Playback();
    using Stream::lost;
    std::atomic<int> dry{0}; // how often a block came too late for the device
    ena_sink *sink = nullptr;
    int rate = 0;

  private:
    HRESULT run();
    void release();
    Microsoft::WRL::ComPtr<IAudioRenderClient> render;
    Microsoft::WRL::ComPtr<IAudioClock> clock;
    int channels = 2, first = 0;
    OwnSound *own = nullptr;
    Microsoft::WRL::ComPtr<IAudioSessionControl> session; Microsoft::WRL::ComPtr<IAudioSessionEvents> sessionWatch;
    UINT32 period = 0, buffer = 0; // frames
    int64_t spare = 0; // how long before the device needs it a block should be there
};

} // namespace ena
