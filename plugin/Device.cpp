#include "MicTransport.h"
#include <array>
#include <aspl/Device.hpp>
#include <aspl/Driver.hpp>
#include <aspl/Plugin.hpp>
#include <aspl/Tracer.hpp>
#include <cmath>
#include <cstring>
#include <mutex>
#include <dispatch/dispatch.h>

namespace {
constexpr unsigned kPeriod = 512; constexpr size_t kRing = 16384, kMask = kRing - 1;
static_assert((kRing & kMask) == 0 && sizeof(ENAMicBlock) == ENAMicHeader + ENAMicMaxFrames * 2 * sizeof(float));
struct Frame { std::atomic<int64_t> time{INT64_MIN}; std::atomic<uint64_t> audio{0}; };
static_assert(std::atomic<uint64_t>::is_always_lock_free && std::atomic<int64_t>::is_always_lock_free);

class Microphone final : public aspl::Device {
    std::array<Frame, kRing> frames; const uint64_t origin = mach_absolute_time(); const double ticks = enaTicksPerFrame(); std::mutex writers;
    int64_t now() const { return enaFrame(origin, ticks, mach_absolute_time()); }
  public:
    Microphone(std::shared_ptr<aspl::Context> ctx, aspl::DeviceParameters p) : Device(ctx, p) {
        for (const auto property : {ENAMicProperty, ENAMicPropertyV2})
            RegisterCustomProperty(property,
                std::function<CFPropertyListRef()>([this] { return CFNumberCreate(nullptr, kCFNumberSInt64Type, &origin); }),
                std::function<void(CFPropertyListRef)>([](CFPropertyListRef) {}));
    }
    OSStatus SetPropertyData(AudioObjectID id, pid_t pid, const AudioObjectPropertyAddress *addr, UInt32 qSize, const void *q, UInt32 size, const void *data) override {
        if (!addr) return kAudioHardwareIllegalOperationError;
        if ((addr->mSelector != ENAMicProperty && addr->mSelector != ENAMicPropertyV2) || id != GetID()) return Device::SetPropertyData(id, pid, addr, qSize, q, size, data);
        if (!data || size != sizeof(CFPropertyListRef)) return kAudioHardwareBadPropertySizeError;
        const auto val = *static_cast<const CFPropertyListRef *>(data);
        if (!val || CFGetTypeID(val) != CFDataGetTypeID()) return kAudioHardwareIllegalOperationError;
        const CFIndex bytes = CFDataGetLength(static_cast<CFDataRef>(val)), count = (bytes - ENAMicHeader) / 8;
        if (count < 1 || count > ENAMicMaxFrames || bytes != ENAMicHeader + count * 8 || (addr->mSelector == ENAMicPropertyV2 && count != ENAMicFramesV2)) return kAudioHardwareBadPropertySizeError;
        const UInt8 *raw = CFDataGetBytePtr(static_cast<CFDataRef>(val));
        uint64_t blockOrigin = 0; int64_t first = 0; std::memcpy(&blockOrigin, raw, 8); std::memcpy(&first, raw + 8, 8);
        std::lock_guard lock(writers); const int64_t cur = now();
        if (blockOrigin != origin || first < 0 || first > cur + ENAMicRate / 4) return kAudioHardwareIllegalOperationError;
        if (first < cur - ENAMicRate / 4) return noErr;
        for (int i = 0; i < count; ++i) frames[static_cast<uint64_t>(first + i) & kMask].time.store(INT64_MIN, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (int i = 0; i < count; ++i) { uint64_t b = 0; std::memcpy(&b, raw + ENAMicHeader + i * 8, 8); frames[static_cast<uint64_t>(first + i) & kMask].audio.store(b, std::memory_order_relaxed); }
        std::atomic_thread_fence(std::memory_order_release);
        for (int i = 0; i < count; ++i) frames[static_cast<uint64_t>(first + i) & kMask].time.store(first + i, std::memory_order_relaxed);
        return noErr;
    }
    OSStatus GetZeroTimeStampImpl(UInt32, Float64 *s, UInt64 *h, UInt64 *seed) override { *s = (now() / kPeriod) * kPeriod; *h = origin + llround(*s * ticks); *seed = 1; return noErr; }
    OSStatus WillDoIOOperationImpl(UInt32, UInt32 op, Boolean *doIO, Boolean *inPlace) override { *doIO = op == kAudioServerPlugInIOOperationReadInput; *inPlace = true; return noErr; }
    OSStatus DoIOOperationImpl(AudioObjectID, UInt32, UInt32 op, UInt32 n, const AudioServerPlugInIOCycleInfo *cycle, void *data, void *) override {
        if (op != kAudioServerPlugInIOOperationReadInput || !cycle || !data) return noErr;
        auto *audio = static_cast<float *>(data);
        for (int64_t t = llround(cycle->mInputTime.mSampleTime); n > 0;) {
            const UInt32 chunk = n > 256 ? 256 : n; uint64_t valid[4] = {}; bool any = false;
            for (UInt32 i = 0; i < chunk; ++i) { const int64_t ts = t + i; if (frames[static_cast<uint64_t>(ts) & kMask].time.load(std::memory_order_relaxed) == ts) { valid[i >> 6] |= 1ULL << (i & 63); any = true; } }
            if (!any) { std::memset(audio, 0, chunk * 8); }
            else {
                std::atomic_thread_fence(std::memory_order_acquire);
                for (UInt32 i = 0; i < chunk; ++i) { uint64_t b = frames[static_cast<uint64_t>(t + i) & kMask].audio.load(std::memory_order_relaxed); std::memcpy(audio + 2 * i, &b, 8); }
                std::atomic_thread_fence(std::memory_order_acquire);
                for (UInt32 i = 0; i < chunk; ++i) { const int64_t ts = t + i; if (!((valid[i >> 6] >> (i & 63)) & 1ULL) || frames[static_cast<uint64_t>(ts) & kMask].time.load(std::memory_order_relaxed) != ts) audio[2 * i] = audio[2 * i + 1] = 0.f; }
            }
            audio += 2 * chunk; t += chunk; n -= chunk;
        }
        return noErr;
    }
};

// The output and its hidden reader use the same timeline, even when HAL starts
// them at different times or chooses different block sizes for the two clients.
struct Loop {
    const uint64_t origin = mach_absolute_time();
    const double ticks = enaTicksPerFrame();
    std::array<Frame, kRing> frames;
};

class LoopDevice final : public aspl::Device {
    std::shared_ptr<Loop> loop;
    const bool output;
  public:
    LoopDevice(std::shared_ptr<aspl::Context> ctx, aspl::DeviceParameters p, std::shared_ptr<Loop> ring, bool out)
        : Device(ctx, p), loop(ring), output(out) {}

    // Override the public entry points: libASPL's default wrappers take its IO mutex.
    OSStatus GetZeroTimeStamp(AudioObjectID, UInt32, Float64 *s, UInt64 *h, UInt64 *seed) override {
        *s = enaFrame(loop->origin, loop->ticks, mach_absolute_time()) / kPeriod * kPeriod;
        *h = loop->origin + llround(*s * loop->ticks); *seed = 1; return noErr;
    }
    OSStatus WillDoIOOperation(AudioObjectID, UInt32, UInt32 op, Boolean *doIO, Boolean *inPlace) override {
        *doIO = op == (output ? kAudioServerPlugInIOOperationWriteMix : kAudioServerPlugInIOOperationReadInput);
        *inPlace = true; return noErr;
    }
    OSStatus BeginIOOperation(AudioObjectID, UInt32, UInt32, UInt32, const AudioServerPlugInIOCycleInfo *) override { return noErr; }
    OSStatus EndIOOperation(AudioObjectID, UInt32, UInt32, UInt32, const AudioServerPlugInIOCycleInfo *) override { return noErr; }
    OSStatus DoIOOperation(AudioObjectID, AudioObjectID, UInt32, UInt32 op, UInt32 n, const AudioServerPlugInIOCycleInfo *cycle, void *data, void *) override {
        if (!cycle || !data) return noErr;
        auto *audio = static_cast<float *>(data);
        if (output && op == kAudioServerPlugInIOOperationWriteMix) {
            int64_t t = llround(cycle->mOutputTime.mSampleTime);
            for (UInt32 i = 0; i < n; ++i, ++t) {
                auto &f = loop->frames[t & kMask];
                uint64_t bits; std::memcpy(&bits, audio + 2 * i, 8);
                f.time.store(INT64_MIN, std::memory_order_relaxed);
                f.audio.store(bits, std::memory_order_release);
                f.time.store(t, std::memory_order_release);
            }
        } else if (!output && op == kAudioServerPlugInIOOperationReadInput) {
            int64_t t = llround(cycle->mInputTime.mSampleTime);
            for (UInt32 i = 0; i < n; ++i, ++t) {
                auto &f = loop->frames[t & kMask];
                uint64_t bits = 0;
                if (f.time.load(std::memory_order_acquire) == t) {
                    bits = f.audio.load(std::memory_order_acquire);
                    if (f.time.load(std::memory_order_relaxed) != t) bits = 0;
                }
                std::memcpy(audio + 2 * i, &bits, 8);
            }
        }
        return noErr;
    }
};

// Only the control path touches the lease. Never call HAL under the property
// setter or keep the plug-in alive through its own microphone.
struct OutputLease {
    std::weak_ptr<aspl::Plugin> plugin;
    std::shared_ptr<aspl::Context> ctx;
    aspl::DeviceParameters params;
    std::shared_ptr<LoopDevice> output, reader;
    dispatch_queue_t queue = dispatch_queue_create("de.sakros.ena.output", DISPATCH_QUEUE_SERIAL);
    uint64_t generation = 0;
    std::mutex lock;
    CFStringRef real = CFSTR("");
    ~OutputLease() { CFRelease(real); dispatch_release(queue); }

    void publish(aspl::Plugin &owner) {
        auto loop = std::make_shared<Loop>();
        auto p = params; p.Name = "EasyNetworkedAudio"; p.ModelUID = p.DeviceUID = ENAOutputUID;
        output = std::make_shared<LoopDevice>(ctx, p, loop, true);
        aspl::StreamParameters s; s.Direction = aspl::Direction::Output;
        s.Format = {ENAMicRate, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, 8, 1, 8, 2, 32, 0};
        output->AddStreamAsync(s);
        output->AddVolumeControlAsync(kAudioObjectPropertyScopeOutput);
        output->AddMuteControlAsync(kAudioObjectPropertyScopeOutput);
        p.ModelUID = p.DeviceUID = ENAReaderUID; p.CanBeDefault = false;
        reader = std::make_shared<LoopDevice>(ctx, p, loop, false);
        reader->SetIsHidden(true);
        s.Direction = aspl::Direction::Input; reader->AddStreamAsync(s);
        owner.AddDevice(reader); owner.AddDevice(output);
    }
};

void registerOutput(const std::shared_ptr<aspl::Plugin> &plugin, const std::shared_ptr<Microphone> &mic,
                    const std::shared_ptr<aspl::Context> &ctx, const aspl::DeviceParameters &p) {
    auto lease = std::make_shared<OutputLease>();
    lease->plugin = plugin; lease->ctx = ctx; lease->params = p;
    mic->RegisterCustomProperty(ENAOutputProperty,
        std::function<CFStringRef()>([lease] {
            std::lock_guard guard(lease->lock);
            return CFStringCreateCopy(nullptr, lease->real);
        }),
        std::function<void(CFStringRef)>([lease](CFStringRef uid) {
            if (!uid || CFGetTypeID(uid) != CFStringGetTypeID() || !CFStringGetLength(uid)) return;
            {
                std::lock_guard guard(lease->lock);
                CFRelease(lease->real); lease->real = CFStringCreateCopy(nullptr, uid);
            }
            dispatch_async(lease->queue, ^{
                auto owner = lease->plugin.lock(); if (!owner) return;
                if (!lease->output) lease->publish(*owner);
                auto generation = ++lease->generation;
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), lease->queue, ^{
                    if (lease->generation != generation) return;
                    if (auto plugin = lease->plugin.lock()) {
                        plugin->RemoveDevice(lease->output); plugin->RemoveDevice(lease->reader);
                    }
                    lease->output.reset(); lease->reader.reset();
                });
            });
        }));
}

auto create() {
    auto ctx = std::make_shared<aspl::Context>(std::make_shared<aspl::Tracer>(aspl::Tracer::Mode::Noop));
    auto plugin = std::make_shared<aspl::Plugin>(ctx, aspl::PluginParameters{.Manufacturer = "EasyNetworkedAudio"});
    aspl::DeviceParameters p; p.Name = "Easy Network Mic"; p.ModelUID = p.DeviceUID = "de.sakros.ena.mic"; p.Manufacturer = "EasyNetworkedAudio";
    p.SampleRate = ENAMicRate; p.ChannelCount = 2; p.ClockDomain = 0x454e4131; p.ZeroTimeStampPeriod = kPeriod;
    p.ClockIsStable = p.CanBeDefault = p.EnableMixing = true; p.CanBeDefaultForSystemSounds = p.EnableRealtimeTracing = false; p.Latency = p.SafetyOffset = 0;
    auto dev = std::make_shared<Microphone>(ctx, p);
    aspl::StreamParameters s; s.Direction = aspl::Direction::Input; s.StartingChannel = 1;
    s.Format = {ENAMicRate, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, 8, 1, 8, 2, 32, 0};
    registerOutput(plugin, dev, ctx, p);
    dev->AddStreamAsync(s); plugin->AddDevice(dev); return std::make_shared<aspl::Driver>(ctx, plugin);
}
} // namespace

extern "C" __attribute__((visibility("default"))) void *NetworkMicFactory(CFAllocatorRef, CFUUIDRef type) {
    if (!CFEqual(type, kAudioServerPlugInTypeUUID)) return nullptr;
    static auto driver = create(); return driver->GetReference();
}
