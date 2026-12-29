#include "Engine.h"
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

typedef struct { float *data; int stride, frames; } Lane;
static Lane lane(const AudioBufferList *list, int channel) {
    if (!list || channel < 0) return (Lane){0};
    for (unsigned i = 0; i < list->mNumberBuffers; ++i) {
        const AudioBuffer *b = list->mBuffers + i; const int n = (int)b->mNumberChannels;
        if (channel < n && b->mData) return (Lane){(float *)b->mData + channel, n, (int)(b->mDataByteSize / (sizeof(float) * (unsigned)n))};
        channel -= n;
    }
    return (Lane){0};
}
static mach_timebase_info_data_t base;
__attribute__((constructor)) static void readTimebase(void) { mach_timebase_info(&base); } // before any audio thread runs
int64_t audioNanoseconds(uint64_t host) {
    return (int64_t)(host * base.numer / base.denom);
}

void silence(AudioBufferList *out) { if (out) for (unsigned i = 0; i < out->mNumberBuffers; ++i) if (out->mBuffers[i].mData) memset(out->mBuffers[i].mData, 0, out->mBuffers[i].mDataByteSize); }

void captureAudio(ena_source *source, const AudioBufferList *in, int left, int right, bool lastStream, uint64_t hostTime, int64_t latency) {
    if (!in) return;
    int offset = 0; if (lastStream) for (unsigned i = 1; i < in->mNumberBuffers; ++i) offset += (int)in->mBuffers[i - 1].mNumberChannels;
    const Lane l = lane(in, offset + left), r = lane(in, offset + right); if (!l.data || !r.data || l.stride != r.stride) return;
    ena_source_write(source, l.data, r.data, l.stride, l.frames < r.frames ? l.frames : r.frames, audioNanoseconds(hostTime) - latency);
}
void playbackAudio(ena_sink *sink, AudioBufferList *out, int first, uint64_t hostTime, int64_t latency) {
    silence(out); const Lane l = lane(out, first), r = lane(out, first + 1); if (!l.data || !r.data || l.stride != r.stride) return;
    ena_sink_read(sink, l.data, r.data, l.stride, l.frames < r.frames ? l.frames : r.frames, audioNanoseconds(hostTime) + latency, false);
}

// ---- Easy Network Mic

enum { MaxSinks = 16, BlockFrames = 48, LeadFrames = 96, LeadFramesV2 = 512 };
struct MicPump {
    AudioObjectID device; UInt32 property; int frames, lead; uint64_t origin; double ticks;
    os_unfair_lock lock; ena_sink *sinks[MaxSinks]; int count; atomic_bool stop; atomic_int error; pthread_t thread;
};
static AudioObjectPropertyAddress at(UInt32 key) { return (AudioObjectPropertyAddress){key, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain}; }
static bool offers(AudioObjectID device, UInt32 key) { AudioObjectPropertyAddress a = at(key); Boolean settable = false; return AudioObjectHasProperty(device, &a) && AudioObjectIsPropertySettable(device, &a, &settable) == noErr && settable; }
bool micDriverUsable(AudioObjectID device, bool *current, bool *output) { const bool new = offers(device, ENAMicProperty); if (current) *current = new; if (output) *output = offers(device, ENAOutputProperty); return new || offers(device, ENAMicPropertyV2); }

static void *pump(void *context) {
    MicPump *p = context; pthread_setname_np("ena.mic"); mach_timebase_info_data_t base; mach_timebase_info(&base);
    const double ms = 1e6 * base.denom / base.numer; // ticks
    thread_time_constraint_policy_data_t policy = {(uint32_t)ms, (uint32_t)(0.3 * ms), (uint32_t)ms, 1};
    thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&policy, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    const size_t size = ENAMicHeader + (size_t)p->frames * 2 * sizeof(float); AudioObjectPropertyAddress address = at(p->property); int64_t next = -1;
    while (!atomic_load(&p->stop)) {
        const int64_t now = enaFrame(p->origin, p->ticks, mach_absolute_time()); if (next < now) next = now + p->lead / 2;
        while (next + p->frames <= now + p->lead + p->frames && !atomic_load(&p->stop)) {
            ENAMicBlock block; memset(&block, 0, sizeof block); block.origin = p->origin; block.first = next; const int64_t heard = audioNanoseconds(p->origin + (uint64_t)(next * p->ticks));
            os_unfair_lock_lock(&p->lock); for (int i = 0; i < p->count; ++i) ena_sink_read(p->sinks[i], block.samples, block.samples + 1, 2, p->frames, heard, true); os_unfair_lock_unlock(&p->lock);
            CFDataRef data = CFDataCreate(NULL, (const UInt8 *)&block, (CFIndex)size); CFPropertyListRef value = data;
            const OSStatus status = AudioObjectSetPropertyData(p->device, &address, 0, NULL, sizeof value, &value); CFRelease(data);
            if (status != noErr) { atomic_store(&p->error, status); mach_wait_until(mach_absolute_time() + (uint64_t)(200 * ms)); break; }
            atomic_store(&p->error, 0); next += p->frames;
        }
        mach_wait_until(p->origin + (uint64_t)((next + p->frames - p->lead - p->frames) * p->ticks) + (uint64_t)(0.05 * ms));
    }
    return NULL;
}
MicPump *micPumpCreate(AudioObjectID device) {
    bool current = false; if (!micDriverUsable(device, &current, NULL)) return NULL;
    MicPump *p = calloc(1, sizeof *p); p->device = device; p->property = current ? ENAMicProperty : ENAMicPropertyV2; p->frames = current ? BlockFrames : ENAMicFramesV2; p->lead = current ? LeadFrames : LeadFramesV2; p->ticks = enaTicksPerFrame(); p->lock = OS_UNFAIR_LOCK_INIT;
    AudioObjectPropertyAddress a = at(p->property); CFTypeRef origin = NULL; UInt32 size = sizeof origin; int64_t value = 0;
    const bool ok = AudioObjectGetPropertyData(device, &a, 0, NULL, &size, &origin) == noErr && origin && CFGetTypeID(origin) == CFNumberGetTypeID() && CFNumberGetValue(origin, kCFNumberSInt64Type, &value) && value > 0;
    if (origin) CFRelease(origin); if (!ok) { free(p); return NULL; }
    p->origin = (uint64_t)value; if (pthread_create(&p->thread, NULL, pump, p) != 0) { free(p); return NULL; } return p;
}
void micPumpAdd(MicPump *p, ena_sink *s) { os_unfair_lock_lock(&p->lock); if (p->count < MaxSinks) p->sinks[p->count++] = s; os_unfair_lock_unlock(&p->lock); }
void micPumpRemove(MicPump *p, ena_sink *s) { os_unfair_lock_lock(&p->lock); for (int i = 0; i < p->count; ++i) if (p->sinks[i] == s) { p->sinks[i] = p->sinks[--p->count]; break; } os_unfair_lock_unlock(&p->lock); }
int micPumpError(MicPump *p) { return atomic_load(&p->error); }
void micPumpDestroy(MicPump *p) { if (!p) return; atomic_store(&p->stop, true); pthread_join(p->thread, NULL); free(p); }
