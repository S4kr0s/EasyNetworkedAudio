#pragma once
#include "MicTransport.h"
#include <CoreAudio/CoreAudio.h>
#include <ena.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Core Audio buffer lists on one side, ena_source and ena_sink on the other. Safe in audio callbacks.
void silence(AudioBufferList *);
// `lastStream`: a tap's audio is in the last stream of its aggregate device.
void captureAudio(ena_source *, const AudioBufferList *, int left, int right, bool lastStream, uint64_t hostTime, int64_t latency);
void playbackAudio(ena_sink *, AudioBufferList *, int firstChannel, uint64_t hostTime, int64_t latency);

// Feeds Easy Network Mic from a realtime thread of its own. Several sinks are mixed.
typedef struct MicPump MicPump;
MicPump *micPumpCreate(AudioObjectID device);     // NULL when no usable driver is installed
void micPumpAdd(MicPump *, ena_sink *);
void micPumpRemove(MicPump *, ena_sink *);        // returns once the pump no longer reads the sink
int micPumpError(MicPump *);
void micPumpDestroy(MicPump *);
bool micDriverUsable(AudioObjectID device, bool *current, bool *output); // output: can also stand in as the system's output

// Local playback of macOS 15 system audio.
typedef struct LocalMonitor LocalMonitor;
LocalMonitor *monitorCreate(double rate);
void monitorDestroy(LocalMonitor *);
void monitorGain(LocalMonitor *, float);
void monitorWrite(LocalMonitor *, const AudioBufferList *, int64_t now);
void monitorRead(LocalMonitor *, AudioBufferList *, int64_t now, int64_t heard);
int64_t audioNanoseconds(uint64_t hostTime);

#ifdef __cplusplus
}
#endif
