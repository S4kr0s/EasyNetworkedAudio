#pragma once
#include <CoreAudio/CoreAudio.h>
#include <mach/mach_time.h>
#include <stdint.h>

// How the app hands audio to the Easy Network Mic driver: stamped stereo blocks through a custom property.
// Reading the property gives the host time of frame 0. ENAMicProperty carries blocks of any size up to ENAMicMaxFrames,
// so they can be short and late. ENAMicPropertyV2 is what drivers up to 1.1 offer: always 256 frames.
enum { ENAMicProperty = 0x656e4d33, ENAMicPropertyV2 = 0x656e4d32, ENAMicRate = 48000, ENAMicFramesV2 = 256, ENAMicMaxFrames = 256 };
typedef struct { uint64_t origin; int64_t first; float samples[2 * ENAMicMaxFrames]; } ENAMicBlock;
enum { ENAMicHeader = 16 };

static inline double enaTicksPerFrame(void) {
    mach_timebase_info_data_t info; mach_timebase_info(&info);
    return 1e9 * info.denom / (info.numer * (double)ENAMicRate);
}
static inline int64_t enaFrame(uint64_t origin, double ticksPerFrame, uint64_t now) {
    return now <= origin ? 0 : (int64_t)((now - origin) / ticksPerFrame);
}

// A CFString containing the real output UID. Writing it leases both devices for two seconds.
enum { ENAOutputProperty = 0x656e4f31 }; // enO1
#define ENAOutputUID "de.sakros.ena.output"
#define ENAReaderUID "de.sakros.ena.reader"
