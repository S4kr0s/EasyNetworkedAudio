#include "MicTestHost.h"
#include "MicTransport.h"
#include <CoreAudio/AudioServerPlugIn.h>
#include <dlfcn.h>

static AudioServerPlugInDriverRef driver;
static const AudioServerPlugInHostInterface host = {0};
static AudioObjectID device, stream;
static const AudioObjectPropertyAddress transport = {ENAMicProperty, kAudioObjectPropertyScopeGlobal, 0};

static bool singleObject(AudioObjectID obj, AudioObjectPropertySelector key, AudioObjectPropertyScope scope,
                         AudioObjectID *out) {
    AudioObjectPropertyAddress a = {key, scope, 0};
    UInt32 n = 0;
    return (*driver)->GetPropertyDataSize(driver, obj, 0, &a, 0, NULL, &n) == noErr && n == sizeof(*out) &&
           (*driver)->GetPropertyData(driver, obj, 0, &a, 0, NULL, n, &n, out) == noErr && *out != 0;
}

static bool described(const AudioServerPlugInCustomPropertyInfo *desc, UInt32 key) {
    for (int i = 0; i < 2; ++i)
        if (desc[i].mSelector == key)
            return desc[i].mPropertyDataType == kAudioServerPlugInCustomPropertyDataTypeCFPropertyList &&
                   desc[i].mQualifierDataType == kAudioServerPlugInCustomPropertyDataTypeNone;
    return false;
}

uint64_t enaTestLoad(const char *binary) {
    void *handle = dlopen(binary, RTLD_LOCAL | RTLD_NOW);
    typedef void *(*Factory)(CFAllocatorRef, CFUUIDRef);
    Factory factory = handle ? (Factory)dlsym(handle, "NetworkMicFactory") : NULL;
    if (!factory || !(driver = factory(NULL, kAudioServerPlugInTypeUUID)) ||
        (*driver)->Initialize(driver, &host) != noErr)
        return 0;
    if (!singleObject(kAudioObjectPlugInObject, kAudioPlugInPropertyDeviceList, kAudioObjectPropertyScopeGlobal,
                      &device) ||
        !singleObject(device, kAudioDevicePropertyStreams, kAudioObjectPropertyScopeInput, &stream))
        return 0;
    AudioObjectPropertyAddress outAddr = {kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, 0};
    AudioObjectPropertyAddress infoAddr = {kAudioObjectPropertyCustomPropertyInfoList, kAudioObjectPropertyScopeGlobal, 0};
    AudioServerPlugInCustomPropertyInfo desc[2] = {{0}};
    UInt32 n = 0, dn = sizeof(desc);
    Boolean writable = false;
    if ((*driver)->GetPropertyDataSize(driver, device, 0, &outAddr, 0, NULL, &n) != noErr || n != 0 ||
        (*driver)->GetPropertyData(driver, device, 0, &infoAddr, 0, NULL, dn, &dn, desc) != noErr ||
        dn != sizeof(desc) || !described(desc, ENAMicProperty) || !described(desc, ENAMicPropertyV2) ||
        (*driver)->IsPropertySettable(driver, device, 0, &transport, &writable) != noErr || !writable)
        return 0;
    CFPropertyListRef clock = NULL;
    UInt32 cn = sizeof(clock);
    if ((*driver)->GetPropertyData(driver, device, 0, &transport, 0, NULL, cn, &cn, &clock) != noErr || !clock)
        return 0;
    int64_t anchor = 0;
    if (CFGetTypeID(clock) == CFNumberGetTypeID())
        CFNumberGetValue(clock, kCFNumberSInt64Type, &anchor);
    CFRelease(clock);
    return (uint64_t)anchor;
}

int32_t enaTestTransfer(CFDataRef data, float *input, size_t sampleCount) {
    if (!driver || !data || CFDataGetLength(data) != sizeof(ENAMicBlock) || sampleCount != ENAMicMaxFrames * 2)
        return kAudioHardwareBadPropertySizeError;
    ENAMicBlock block;
    CFDataGetBytes(data, CFRangeMake(0, sizeof(block)), (UInt8 *)&block);
    CFPropertyListRef payload = data;
    OSStatus s = (*driver)->SetPropertyData(driver, device, 0, &transport, 0, NULL, sizeof(payload), &payload);
    if (s != noErr)
        return s;
    AudioServerPlugInIOCycleInfo cycle = {.mInputTime.mSampleTime = (Float64)block.first};
    return (*driver)->DoIOOperation(driver, device, stream, 1, kAudioServerPlugInIOOperationReadInput, ENAMicMaxFrames,
                                    &cycle, input, NULL);
}
