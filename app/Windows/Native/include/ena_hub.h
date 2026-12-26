// The Windows app's side of ena.dll: settings, devices and the engine, kept in agreement. The user interface talks JSON to it.
//
// Every function may be called from any thread and returns quickly. Functions that return text give its length in bytes (UTF-8,
// no zero at the end) and write nothing when `capacity` is too small; call again with more room.
#pragma once
#include "ena.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct ena_hub ena_hub;
enum { ENA_HUB_STATUS = 1, ENA_HUB_SETTINGS = 2, ENA_HUB_DEVICES = 4 };
// Comes from a worker thread. `what`: ENA_HUB_ bits of what to read again. Do not call ena_hub_stop from here.
typedef void (*ena_hub_changed)(void *context, int what);

// `profile`: null or a name for a second instance with its own settings. `version`: shown to the other computers.
ENA_API ena_hub *ena_hub_start(const char *profile, const char *version, ena_hub_changed changed, void *context);
ENA_API void ena_hub_stop(ena_hub *);
// For pairing (ena_pair_*) and ena_nearby_list. Valid until ena_hub_stop.
ENA_API ena_engine *ena_hub_engine(ena_hub *);

// The content of settings.json. The hub also changes it itself: a peer's name or address, or an output that a peer asked for.
ENA_API int ena_hub_settings(ena_hub *, char *out, int capacity);
// Takes effect and is written to settings.json. False when the text is not JSON.
ENA_API bool ena_hub_apply(ena_hub *, const char *json, int length);
// Stores the computer from a finished pairing (ENA_PAIR_DONE) and ends the pairing. False when there is none.
ENA_API bool ena_hub_keep_pairing(ena_hub *);

// {"inputs":[{"id","name","kind","channels","rate"}],"outputs":[...]}; kind: system, app, input, default, speaker
ENA_API int ena_hub_devices(ena_hub *, char *out, int capacity);
// {"peers":[{"id","name","address","online","wireless","roundTrip","incoming":[0],"state":{...}}],
//  "sends":[{"id","running","rate","error"}],
//  "receives":[{"peer","stream","running","rate","latency","margin","drift","gaps","error"}],
//  "networkError"}; errors are English texts or null
ENA_API int ena_hub_status(ena_hub *, char *out, int capacity);
// Asks a peer to play one of our streams on another of its outputs.
ENA_API void ena_hub_ask(ena_hub *, const char *peer, int stream, const char *output);

typedef struct { char id[24]; float left, right; } ena_level; // id: the stream for what is sent ("0"), "peer:stream" for what is received
// Peaks since the last call. Meant for a visible window, at its frame rate.
ENA_API int ena_hub_levels(ena_hub *, ena_level *out, int capacity);

#ifdef __cplusplus
}
#endif
