// The shared engine of EasyNetworkedAudio: pairing, encrypted links to several computers, and low-latency playout.
// The macOS app calls it from Swift, the Windows app through ena.dll. Platform audio I/O lives outside.
//
// Threads: *_write and *_read are for realtime audio callbacks (no locks, no allocation). Everything else is for the UI
// or a worker thread. Stop a device's callback before you destroy its source or sink.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef _WIN32
#define ENA_API __declspec(dllexport)
#else
#define ENA_API __attribute__((visibility("default")))
#endif
#ifdef __cplusplus
extern "C" {
#endif

// The port is below 49152: above, Hyper-V and WSL reserve ports at random. Version 1 used 49372.
enum { ENA_PORT = 47372, ENA_MAX_PEERS = 16, ENA_MAX_STREAMS = 8, ENA_TEXT = 64 };

typedef struct ena_engine ena_engine;
typedef struct ena_source ena_source;
typedef struct ena_sink ena_sink;

// Nanoseconds on the clock that audio devices stamp their buffers with (mach_absolute_time, QueryPerformanceCounter).
ENA_API int64_t ena_now(void);
ENA_API void ena_random(void *bytes, int count);

// ---- Engine and paired computers

// `id` names this computer on the network. Create it once with ena_random and keep it.
ENA_API ena_engine *ena_create(uint64_t id, const char *name, uint16_t port, bool visible);
ENA_API void ena_destroy(ena_engine *);
ENA_API void ena_set_visible(ena_engine *, bool visible);
// 0, or the errno of the last failed send. EHOSTUNREACH on macOS usually means Local Network access is off.
ENA_API int ena_network_error(ena_engine *);
ENA_API bool ena_bound(ena_engine *);

typedef struct {
    uint64_t id;               // 0 until the first contact (pairings made by version 1)
    uint8_t key[32];           // the shared secret; keep it private
    char name[ENA_TEXT];
    char address[ENA_TEXT];    // last known address or a host name; may be empty
} ena_peer;

typedef struct {
    ena_peer peer;
    bool online, wireless;     // wireless: either end of the path is on Wi-Fi
    double rtt_ms;
    uint32_t state_version;    // changes when ena_peer_state has something new
} ena_peer_info;

ENA_API uint64_t ena_peer_handle(const uint8_t key[32]);
ENA_API void ena_set_peers(ena_engine *, const ena_peer *, int count);
ENA_API int ena_peers(ena_engine *, ena_peer_info *out, int capacity);

// A small text (JSON) that each side shares with one peer. Delivered in order, the newest wins. At most 16 KB.
ENA_API void ena_set_state(ena_engine *, uint64_t peer, const char *text, int length);
ENA_API int ena_peer_state(ena_engine *, uint64_t peer, char *out, int capacity);

// ---- Finding and pairing

typedef struct { uint64_t id; char name[ENA_TEXT]; char address[ENA_TEXT]; bool paired; } ena_nearby;
ENA_API int ena_nearby_list(ena_engine *, ena_nearby *out, int capacity);

typedef enum { ENA_PAIR_IDLE, ENA_PAIR_CALLING, ENA_PAIR_COMPARE, ENA_PAIR_WAITING, ENA_PAIR_DONE, ENA_PAIR_FAILED } ena_pair_phase;
typedef struct {
    ena_pair_phase phase;
    bool incoming;
    char name[ENA_TEXT];
    char code[8];              // six digits that must match on both screens
    ena_peer peer;             // valid in ENA_PAIR_DONE: store it and pass it to ena_set_peers
} ena_pairing;
ENA_API void ena_pair_start(ena_engine *, const char *address);
ENA_API void ena_pair_accept(ena_engine *);
ENA_API void ena_pair_cancel(ena_engine *);
ENA_API void ena_pair_status(ena_engine *, ena_pairing *out);

// ---- Sending

typedef struct { float left, right; uint64_t dropped, packets; } ena_source_stats;   // levels: peak since the last call
ENA_API ena_source *ena_source_create(ena_engine *, int stream, double rate);
ENA_API void ena_source_destroy(ena_source *);
ENA_API void ena_source_targets(ena_source *, const uint64_t *peers, int count);
// `time`: when the first frame was captured (or will be heard here, for system audio).
ENA_API void ena_source_write(ena_source *, const float *left, const float *right, int stride, int frames, int64_t time);
ENA_API void ena_source_read_stats(ena_source *, ena_source_stats *out);

// ---- Receiving

typedef enum { ENA_FASTEST, ENA_BALANCED, ENA_STEADY } ena_mode;
typedef struct {
    float left, right;         // peak since the last call
    double latency_ms;         // from capture on the peer to playback here, both device clocks compared
    double margin_ms, drift_ppm;
    uint64_t gaps, repaired;   // audible gaps; frames saved by the repeated copy
    double rate;
    bool playing;
} ena_sink_stats;
// The device block size that suits a mode, in frames.
ENA_API int ena_mode_block(ena_mode, double rate);
// True while a peer sends this stream; also gives its sample rate.
ENA_API bool ena_incoming(ena_engine *, uint64_t peer, int stream, double *rate);
ENA_API ena_sink *ena_sink_create(ena_engine *, uint64_t peer, int stream, double rate, ena_mode);
ENA_API void ena_sink_destroy(ena_sink *);
ENA_API void ena_sink_gain(ena_sink *, float gain);
// `time`: when the first frame will be heard. `add` mixes into the buffer instead of replacing it.
ENA_API void ena_sink_read(ena_sink *, float *left, float *right, int stride, int frames, int64_t time, bool add);
ENA_API void ena_sink_read_stats(ena_sink *, ena_sink_stats *out);
ENA_API void ena_sink_peek_stats(ena_sink *, ena_sink_stats *out);      // the same, but leaves the peaks alone

#ifdef __cplusplus
}
#endif
