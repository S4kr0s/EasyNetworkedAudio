#include "Device.cpp"
#include <cassert>
#include <chrono>
#include <thread>

constexpr int kLead = 512;

int main() {
    auto driver = create();
    auto plugin = driver->GetPlugin();
    assert(plugin->GetDeviceCount() == 1);
    auto input = plugin->GetDeviceByIndex(0);
    const auto id = input->GetID();
    assert(input->GetDeviceUID() == "de.sakros.ena.mic");
    assert(input->GetStreamCount(aspl::Direction::Output) == 0);
    assert(input->GetStreamCount(aspl::Direction::Input) == 1);
    auto stream = input->GetStreamByIndex(aspl::Direction::Input, 0);
    assert(stream && stream->GetPhysicalFormat().mChannelsPerFrame == 2);
    Boolean performs = true, inPlace = false;
    assert(input->WillDoIOOperation(id, 1, kAudioServerPlugInIOOperationWriteMix, &performs, &inPlace) ==
           noErr);
    assert(!performs);
    assert(input->WillDoIOOperation(id, 1, kAudioServerPlugInIOOperationReadInput, &performs, &inPlace) ==
           noErr);
    assert(performs && inPlace);

    AudioObjectPropertyAddress addr{ENAMicProperty, kAudioObjectPropertyScopeGlobal, 0};
    assert(input->HasProperty(id, 1, &addr));
    Boolean writable = false;
    assert(input->IsPropertySettable(id, 1, &addr, &writable) == noErr && writable);
    auto readClock = [&] {
        CFPropertyListRef value = nullptr;
        UInt32 size = sizeof(value);
        int64_t anchor = 0;
        assert(input->GetPropertyData(id, 1, &addr, 0, nullptr, size, &size, &value) == noErr);
        assert(value && CFGetTypeID(value) == CFNumberGetTypeID());
        assert(CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt64Type, &anchor));
        CFRelease(value);
        assert(anchor > 0);
        return static_cast<uint64_t>(anchor);
    };
    ENAMicBlock block{};
    block.origin = readClock();
    auto send = [&](size_t length = sizeof(ENAMicBlock)) {
        CFPropertyListRef value = CFDataCreate(nullptr, reinterpret_cast<UInt8 *>(&block), length);
        auto result = input->SetPropertyData(id, 1, &addr, 0, nullptr, sizeof(value), &value);
        CFRelease(value);
        return result;
    };
    assert(send(1) == kAudioHardwareBadPropertySizeError);
    block.origin++;
    assert(send() == kAudioHardwareIllegalOperationError);
    block.origin--;
    block.first = INT64_MAX;
    assert(send() == kAudioHardwareIllegalOperationError);
    AudioServerPlugInIOCycleInfo cycle{};
    std::array<float, 2 * ENAMicMaxFrames> captured{};
    auto receive = [&](int64_t start, UInt32 client = 1) {
        cycle.mInputTime.mSampleTime = start;
        captured.fill(1);
        assert(input->DoIOOperation(id, stream->GetID(), client, kAudioServerPlugInIOOperationReadInput,
                                    ENAMicMaxFrames, &cycle, captured.data(), nullptr) == noErr);
    };
    auto expectSilence = [&] {
        for (auto sample : captured)
            assert(sample == 0.f);
    };
    const auto ticks = enaTicksPerFrame();
    const auto start = enaFrame(block.origin, ticks, mach_absolute_time()) + kLead;
    for (int i = 0; i < 200; ++i) {
        block.first = start + i * ENAMicMaxFrames;
        while (enaFrame(block.origin, ticks, mach_absolute_time()) + kLead < block.first)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        receive(block.first);
        expectSilence();
        for (int j = 0; j < 2 * ENAMicMaxFrames; ++j)
            block.samples[j] = ((j + i) % 512 - 256) / 256.f;
        assert(send() == noErr);
        receive(block.first);
        assert(std::equal(captured.begin(), captured.end(), block.samples));
        receive(block.first, 2);
        assert(std::equal(captured.begin(), captured.end(), block.samples));
    }
    assert(readClock() == block.origin);
    receive(start);
    expectSilence();
    receive(block.first + ENAMicMaxFrames);
    expectSilence();

    // Short blocks written just ahead of the clock, as the app sends them.
    constexpr int kShort = 48;
    int64_t at = block.first + ENAMicMaxFrames; // after everything sent so far
    for (int i = 0; i < 400; ++i, at += kShort) {
        while (enaFrame(block.origin, ticks, mach_absolute_time()) + 2 * kShort < at)
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        block.first = at;
        for (int j = 0; j < 2 * kShort; ++j) block.samples[j] = (i * 96 + j) % 1000 / 1000.f;
        assert(send(ENAMicHeader + kShort * 8) == noErr);
        receive(at);
        assert(std::equal(block.samples, block.samples + 2 * kShort, captured.begin()));
        for (size_t j = 2 * kShort; j < captured.size(); ++j) assert(captured[j] == 0.f);
    }
    assert(send(ENAMicHeader) == kAudioHardwareBadPropertySizeError);
    assert(send(ENAMicHeader + 12) == kAudioHardwareBadPropertySizeError);
    addr.mSelector = ENAMicPropertyV2;
    assert(input->HasProperty(id, 1, &addr) && readClock() == block.origin);
    assert(send(ENAMicHeader + kShort * 8) == kAudioHardwareBadPropertySizeError);
    assert(send() == noErr);
    puts("PASS 19200 frames in 1 ms blocks, old 256-frame property still works");
    puts("PASS 51200 exact stereo frames, two mic clients, one input, zero outputs, stale data silent");
    // A renewable lease adds a separate stereo output and hidden reader.
    addr.mSelector = ENAOutputProperty;
    auto renew = [&] {
        CFStringRef uid = CFSTR("test.speakers");
        assert(input->SetPropertyData(id, 1, &addr, 0, nullptr, sizeof uid, &uid) == noErr);
        CFStringRef real = nullptr; UInt32 size = sizeof real;
        assert(input->GetPropertyData(id, 1, &addr, 0, nullptr, size, &size, &real) == noErr);
        assert(real && CFEqual(real, uid)); CFRelease(real);
    };
    renew();
    for (int i = 0; i < 100 && plugin->GetDeviceCount() != 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    auto out = plugin->GetDeviceByID(plugin->GetDeviceIDByUID(ENAOutputUID));
    auto reader = plugin->GetDeviceByID(plugin->GetDeviceIDByUID(ENAReaderUID));
    assert(out && reader && !out->GetIsHidden() && reader->GetIsHidden());
    assert(!reader->GetCanBeDefaultDevice() && out->GetCanBeDefaultDevice());
    assert(!out->GetStreamCount(aspl::Direction::Input) && !reader->GetStreamCount(aspl::Direction::Output));
    auto speaker = out->GetStreamByIndex(aspl::Direction::Output, 0);
    auto hidden = reader->GetStreamByIndex(aspl::Direction::Input, 0);
    assert(speaker && hidden && speaker->GetPhysicalFormat().mBytesPerFrame == 8 && hidden->GetPhysicalFormat().mBytesPerFrame == 8);
    out->GetVolumeControlByIndex(kAudioObjectPropertyScopeOutput, 0)->SetScalarValue(0.25f);
    out->GetMuteControlByIndex(kAudioObjectPropertyScopeOutput, 0)->SetIsMuted(true);
    cycle.mOutputTime.mSampleTime = kRing - 8;
    assert(out->DoIOOperation(out->GetID(), speaker->GetID(), 1, kAudioServerPlugInIOOperationWriteMix, 48, &cycle, block.samples, nullptr) == noErr);
    auto readMix = [&](int64_t first) {
        cycle.mInputTime.mSampleTime = first;
        captured.fill(1);
        assert(reader->DoIOOperation(reader->GetID(), hidden->GetID(), 1, kAudioServerPlugInIOOperationReadInput,
                                     ENAMicMaxFrames, &cycle, captured.data(), nullptr) == noErr);
    };
    readMix(kRing - 10);
    for (int i = 0; i < captured.size(); ++i) assert(captured[i] == (i >= 4 && i < 100 ? block.samples[i - 4] : 0));
    readMix(2 * kRing - 10);
    expectSilence();
    std::this_thread::sleep_for(std::chrono::milliseconds(1050));
    renew();
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    assert(plugin->GetDeviceCount() == 3 && plugin->GetDeviceIDByUID(ENAOutputUID) == out->GetID());
    for (int i = 0; i < 150 && plugin->GetDeviceCount() != 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(plugin->GetDeviceCount() == 1 && plugin->GetDeviceByIndex(0) == input);
    assert(!input->GetStreamCount(aspl::Direction::Output));
    puts("PASS lease renews and expires, hidden reader carries the original mix across wrap even when muted");
}
