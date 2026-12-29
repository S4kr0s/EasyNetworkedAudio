import CoreAudio
import Engine
import Testing
@testable import AudioLink

@Test func systemOutputNeedsAnOnlineMixAndPlaysAtMostOneCopy() {
    var s = Settings()
    let online: Set<String> = ["peer"]
    s.sends = [SendRoute(id: 0, source: "app:player", targets: ["peer"]),
               SendRoute(id: 1, source: AudioPort.mix, targets: ["offline"])]
    #expect(SystemOutput.localPlayback(s, online: online) == nil)
    s.sends[1].targets = ["peer"]
    s.sends[1].mute = true
    #expect(SystemOutput.localPlayback(s, online: online) == false)
    s.sends.append(SendRoute(id: 2, source: AudioPort.mix, targets: ["peer"]))
    #expect(SystemOutput.localPlayback(s, online: online) == true)
    s.paused = true
    #expect(SystemOutput.localPlayback(s, online: online) == nil)
    s.paused = false
    s.sends[1].on = false
    s.sends[2].on = false
    #expect(SystemOutput.localPlayback(s, online: online) == nil)
}

@Test func appsOnAnOutputOfTheirOwnKeepTheTap() {
    var e = Elsewhere()
    let start = DispatchTime.now()
    let steps: [(playing: [pid_t: Bool], after: Double, tap: Bool)] = [
        ([1: true, 2: false], 0, false),
        ([1: false, 2: false], 2, false), // moved over in time
        ([1: true], 4, false),
        ([1: true], 7, true),
        ([1: false], 60, true), // nobody is away from the tap, but this app would be again
        ([:], 61, false)
    ]
    for step in steps {
        let tap = e.keepsTap(step.playing, at: start + step.after)
        #expect(tap == step.tap, "after \(step.after) s")
    }
}

@Test func catalogOmitsBothSidesOfTheLoop() {
    #expect(!AudioPort.isPublicDevice(ENAOutputUID))
    #expect(!AudioPort.isPublicDevice(ENAReaderUID))
    #expect(!AudioPort.isPublicDevice("ena.tap.test"))
    #expect(AudioPort.isPublicDevice(AudioPort.mic))
    #expect(AudioPort.isPublicDevice("speakers"))
}

@Test func monitorFollowsAnotherClockAndOnlyAttenuatesLocalPlayback() throws {
    let pipe = try #require(monitorCreate(44100))
    defer { monitorDestroy(pipe) }
    let input = UnsafeMutablePointer<Float>.allocate(capacity: 256)
    let output = UnsafeMutablePointer<Float>.allocate(capacity: 256)
    defer { input.deallocate(); output.deallocate() }
    var src = AudioBufferList(mNumberBuffers: 1, mBuffers: AudioBuffer(mNumberChannels: 2, mDataByteSize: 1024, mData: input))
    var dst = AudioBufferList(mNumberBuffers: 1, mBuffers: AudioBuffer(mNumberChannels: 2, mDataByteSize: 1024, mData: output))
    for j in 0..<128 { input[2 * j] = 0.75; input[2 * j + 1] = -0.5 }
    var next = 1e9, worst: Float = 0
    // 30 seconds with a device 180 ppm fast, including a software volume change and mute.
    for block in 0..<10336 {
        let now = 1e9 + Double(block) * 128e9 / (44100 * 1.00018)
        while next <= now { monitorWrite(pipe, &src, Int64(next)); next += 128e9 / 48000 }
        let gain: Float = block < 5000 ? 1 : block < 10000 ? 0.25 : 0
        monitorGain(pipe, gain)
        monitorRead(pipe, &dst, Int64(now), Int64(now) + 3_000_000)
        if block > 100 {
            for j in 0..<256 { worst = max(worst, abs(output[j] - input[j] * gain)) }
        }
    }
    #expect(worst < 0.0001)
    #expect(input[0] == 0.75 && input[1] == -0.5)
}
