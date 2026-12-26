// Windows audio: what can be captured or played on, and the streams themselves (WASAPI shared mode, event driven).
#pragma once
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

namespace ena {

struct Port {
    std::string id, name, kind; // kind: "system", "app", "input", "default" or "speaker", as peers get to see it
    int channels = 2, rate = 48000;
    std::wstring device;        // the endpoint; empty for sound taken from processes
    DWORD process = 0;          // the first process of the app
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

// A device, an app or the whole system feeding one stream. Constructors throw Issue.
class Capture : Stream {
  public:
    Capture(ena_engine *, const Port &, const SendRoute &, ena_mode);
    ~Capture();
    using Stream::lost;
    ena_source *source = nullptr;
    int rate = 0;

  private:
    HRESULT run();
    Microsoft::WRL::ComPtr<IAudioCaptureClient> capture;
    int channels = 2, left = 0, right = 1;
    bool loopback = false;
    bool pauses = false; // endpoint loopback: no packets while nothing plays
};

// True once this Windows turned out unable to leave out our own playback. System audio then comes from the default output, with everything on it.
bool systemAudioHearsEverything();

// A stream from another computer, playing on a device here.
class Playback : Stream {
  public:
    Playback(ena_engine *, uint64_t peer, int stream, const Port &, int pair, ena_mode);
    ~Playback();
    using Stream::lost;
    ena_sink *sink = nullptr;
    int rate = 0;

  private:
    HRESULT run();
    Microsoft::WRL::ComPtr<IAudioRenderClient> render;
    Microsoft::WRL::ComPtr<IAudioClock> clock;
    int channels = 2, first = 0;
    UINT32 period = 0, buffer = 0, cushion = 0; // frames; cushion: kept in the device beyond one period, against late wake-ups
};

} // namespace ena
