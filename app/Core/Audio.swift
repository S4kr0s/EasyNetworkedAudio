import CoreAudio
import Engine
import Foundation

private func check(_ status: OSStatus, _ action: String) throws { if status != noErr { throw Issue(L("%@ failed (%d). Check Privacy & Security → Screen & System Audio Recording.", action, Int(status))) } }
let system = AudioObjectID(kAudioObjectSystemObject)
func address(_ key: UInt32, _ scope: UInt32 = kAudioObjectPropertyScopeGlobal) -> AudioObjectPropertyAddress { .init(mSelector: key, mScope: scope, mElement: kAudioObjectPropertyElementMain) }

extension AudioObjectID {
    func get<T>(_ key: UInt32, _ scope: UInt32 = kAudioObjectPropertyScopeGlobal, fallback: T) -> T {
        var a = address(key, scope), v = fallback, n = UInt32(MemoryLayout<T>.size)
        return withUnsafeMutablePointer(to: &v) { AudioObjectGetPropertyData(self, &a, 0, nil, &n, $0) } == noErr ? v : fallback
    }
    func string(_ key: UInt32) -> String? { self.get(key, fallback: Optional<Unmanaged<CFString>>.none)?.takeRetainedValue() as String? }
    func ids(_ key: UInt32, _ scope: UInt32 = kAudioObjectPropertyScopeGlobal) -> [AudioObjectID] {
        var a = address(key, scope), n: UInt32 = 0; guard AudioObjectGetPropertyDataSize(self, &a, 0, nil, &n) == noErr, n >= 4 else { return [] }
        var vals = [UInt32](repeating: 0, count: Int(n) / 4); return AudioObjectGetPropertyData(self, &a, 0, nil, &n, &vals) == noErr ? Array(vals.prefix(Int(n) / 4)) : []
    }
    func channels(_ scope: UInt32) -> Int {
        var a = address(kAudioDevicePropertyStreamConfiguration, scope), n: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(self, &a, 0, nil, &n) == noErr, n >= UInt32(MemoryLayout<AudioBufferList>.size) else { return 0 }
        let info = UnsafeMutableRawPointer.allocate(byteCount: Int(n), alignment: 16); defer { info.deallocate() }
        guard AudioObjectGetPropertyData(self, &a, 0, nil, &n, info) == noErr else { return 0 }
        return UnsafeMutableAudioBufferListPointer(info.assumingMemoryBound(to: AudioBufferList.self)).reduce(0) { $0 + Int($1.mNumberChannels) }
    }
    var rate: Int { Int(self.get(kAudioDevicePropertyNominalSampleRate, fallback: 0.0).rounded()) }
    var isAlive: Bool { self.get(kAudioDevicePropertyDeviceIsAlive, fallback: UInt32(1)) != 0 }
}

public struct AudioPort: Hashable, Identifiable, Sendable {
    public let id, name: String; public let channels, rate: Int; public let object: AudioObjectID
    public static let legacyFeed = "de.sakros.ena.feed", mic = "de.sakros.ena.mic", mix = "system", systemDefault = "default"
    /// Mixers that tap apps with mutedWhenTapped and play a processed copy. A global tap still hears the muted original, so it would carry every sound twice.
    static let replayingMixers = ["de.sakros.EasyVolume"]
    static func isPublicDevice(_ uid: String) -> Bool {
        uid != legacyFeed && uid != ENAOutputUID && uid != ENAReaderUID && !uid.hasPrefix("ena.tap.")
    }
    public var isTap: Bool { id == Self.mix || id.hasPrefix("app:") }
    public var isMic: Bool { id == Self.mic }
    public var bundleID: String? { id.hasPrefix("app:") ? String(id.dropFirst(4)) : nil }
    public init(id: String, name: String, channels: Int, rate: Int, object: AudioObjectID = 0) { self.id = id; self.name = name; self.channels = channels; self.rate = rate; self.object = object }
}

public struct Catalog: Equatable, Sendable {
    public enum Driver: Sendable { case missing, outdated, current }
    public var inputs = [AudioPort](), outputs = [AudioPort](), driver = Driver.missing
    public init() {}
    /// Devices, plus running apps that play sound. `appNames`: bundle id to name; only apps listed there are offered.
    public static func read(appNames: [String: String]) -> Catalog {
        var c = Catalog(), micDevice: AudioDeviceID?
        for dev in system.ids(kAudioHardwarePropertyDevices) {
            guard let uid = dev.string(kAudioDevicePropertyDeviceUID), AudioPort.isPublicDevice(uid), let name = dev.string(kAudioObjectPropertyName), case let hz = dev.rate, hz > 0 else { continue }
            if uid == AudioPort.mic { micDevice = dev; continue }
            let i = dev.channels(kAudioObjectPropertyScopeInput), o = dev.channels(kAudioObjectPropertyScopeOutput)
            if i >= 1 { c.inputs.append(AudioPort(id: uid, name: name, channels: i, rate: hz, object: dev)) }
            if o >= 2 { c.outputs.append(AudioPort(id: uid, name: name, channels: o, rate: hz, object: dev)) }
        }
        let byName = { (a: AudioPort, b: AudioPort) in a.name.localizedStandardCompare(b.name) == .orderedAscending }
        c.inputs.sort(by: byName); c.outputs.sort(by: byName)
        let output = SystemOutput.realDefault(mic: micDevice), rate = output.rate
        if let port = c.outputs.first(where: { $0.object == output }) { c.outputs.insert(AudioPort(id: AudioPort.systemDefault, name: port.name, channels: 2, rate: rate, object: output), at: 0) }
        c.inputs.insert(AudioPort(id: AudioPort.mix, name: L("System audio"), channels: 2, rate: rate, object: output), at: 0)
        let own = Bundle.main.bundleIdentifier; var seen = Set<String>()
        for b in system.ids(kAudioHardwarePropertyProcessObjectList).compactMap({ $0.string(kAudioProcessPropertyBundleID) }) where !b.isEmpty && b != own && seen.insert(b).inserted {
            if let name = appNames[b] { c.inputs.append(AudioPort(id: "app:" + b, name: name, channels: 2, rate: rate, object: output)) }
        }
        if let micDevice {
            var current = false, output = false
            if micDriverUsable(micDevice, &current, &output) {
                if #unavailable(macOS 26), !output { current = false } // only macOS 15 needs the driver's output
                c.driver = current ? .current : .outdated; c.outputs.append(AudioPort(id: AudioPort.mic, name: "Easy Network Mic", channels: 2, rate: Int(ENAMicRate), object: micDevice)) } else { c.driver = .outdated }
        }
        return c
    }
}

public final class AudioMonitor {
    private static let selectors: [AudioObjectPropertySelector] = [kAudioHardwarePropertyDevices, kAudioHardwarePropertyProcessObjectList, kAudioHardwarePropertyDefaultOutputDevice]
    private let queue = DispatchQueue(label: "de.sakros.ena.hal-monitor", qos: .utility), onChange: @Sendable () -> Void
    private var block: AudioObjectPropertyListenerBlock?, pending: DispatchWorkItem?, devices = Set<AudioObjectID>()
    public init(onChange: @escaping @Sendable () -> Void) { self.onChange = onChange }
    public func start() {
        guard block == nil else { return }; let l: AudioObjectPropertyListenerBlock = { [weak self] _, _ in self?.schedule() }; block = l
        for sel in Self.selectors { var a = address(sel); AudioObjectAddPropertyListenerBlock(system, &a, queue, l) }
        queue.async { [weak self] in self?.watchRates() }
    }
    /// A device may change its sample rate at any time; what is open on it must be opened again.
    private func watchRates() {
        guard let l = block else { return }; let now = Set(system.ids(kAudioHardwarePropertyDevices)); var a = address(kAudioDevicePropertyNominalSampleRate)
        for d in now.subtracting(devices) { AudioObjectAddPropertyListenerBlock(d, &a, queue, l) }; devices = now // the system drops the listeners of a device that is gone
    }
    public func refreshNow() { schedule(delay: 0) }
    private func schedule(delay: Double = 0.25) {
        queue.async { [weak self] in
            guard let self else { return }; self.pending?.cancel()
            let item = DispatchWorkItem { [weak self] in self?.watchRates(); self?.onChange() }
            self.pending = item; delay <= 0 ? self.queue.async(execute: item) : self.queue.asyncAfter(deadline: .now() + delay, execute: item)
        }
    }
    public func stop() { pending?.cancel(); pending = nil; guard let l = block else { return }; block = nil; for sel in Self.selectors { var a = address(sel); AudioObjectRemovePropertyListenerBlock(system, &a, queue, l) }; var a = address(kAudioDevicePropertyNominalSampleRate); for d in devices { AudioObjectRemovePropertyListenerBlock(d, &a, queue, l) }; devices = [] }
    deinit { stop() }
}

final class AudioIO {
    private static let listenerQueue = DispatchQueue(label: "de.sakros.ena.device-alive", qos: .utility)
    private let tapped: AudioObjectID; private var device: AudioObjectID, watched: AudioObjectID = 0, tap: AudioObjectID = 0, aggregate: AudioObjectID = 0; private var aliveBlock: AudioObjectPropertyListenerBlock?, proc: AudioDeviceIOProcID?
    var rate: Int { device.rate }
    /// What the hardware adds after (output) or before (input) the timestamps of its buffers.
    func latency(input: Bool) -> Int64 {
        let scope = input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput; var a = address(kAudioDevicePropertyLatency, scope), frames: UInt32 = 0, n = UInt32(4)
        AudioObjectGetPropertyData(device, &a, 0, nil, &n, &frames)
        // macOS 15 stamps tapped sound late: by the safety buffer of the tap plus one block of the tapped device (measured: 31 to 33 ms). Newer systems have no such buffer.
        if tap != 0 { a = address(kAudioDevicePropertySafetyOffset, scope); var safety: UInt32 = 0; AudioObjectGetPropertyData(device, &a, 0, nil, &n, &safety); if safety > 0 { frames += safety + tapped.get(kAudioDevicePropertyBufferFrameSize, fallback: UInt32(512)) } }
        return rate > 0 ? Int64(frames) * 1_000_000_000 / Int64(rate) : 0
    }
    /// The block size is this process's own; other apps keep theirs.
    func setBlock(_ frames: Int) {
        var a = address(kAudioDevicePropertyBufferFrameSizeRange), range = AudioValueRange(mMinimum: 32, mMaximum: 4096), n = UInt32(MemoryLayout<AudioValueRange>.size); AudioObjectGetPropertyData(device, &a, 0, nil, &n, &range)
        a = address(kAudioDevicePropertyBufferFrameSize); var size = UInt32(min(max(Double(frames), range.mMinimum), range.mMaximum)); AudioObjectSetPropertyData(device, &a, 0, nil, 4, &size)
    }
    init(port: AudioPort, mute: Bool = false, onDisconnect: (() -> Void)? = nil) throws {
        device = port.object; tapped = port.object; guard (8000...192000).contains(port.rate) else { throw Issue(L("%@ needs a sample rate from 8 to 192 kHz.", port.name)) }
        if port.isTap { do { try makeTap(port, mute: mute) } catch { stop(); throw error } }
        else if let onDisconnect {
            var a = address(kAudioDevicePropertyDeviceIsAlive); let dev = device, b: AudioObjectPropertyListenerBlock = { _, _ in if !dev.isAlive { onDisconnect() } }
            if AudioObjectAddPropertyListenerBlock(dev, &a, Self.listenerQueue, b) == noErr { watched = dev; aliveBlock = b }
        }
    }
    private func makeTap(_ port: AudioPort, mute: Bool) throws {
        let procs = system.ids(kAudioHardwarePropertyProcessObjectList), desc: CATapDescription
        if port.id == AudioPort.mix {
            let own = procs.filter { $0.get(kAudioProcessPropertyPID, fallback: pid_t(-1)) == getpid() }, left = AudioPort.replayingMixers + [Bundle.main.bundleIdentifier].compactMap { $0 } // a second copy of this app plays received sound too
            let others = procs.filter { !own.contains($0) && left.contains($0.string(kAudioProcessPropertyBundleID) ?? "") }
            desc = CATapDescription(stereoGlobalTapButExcludeProcesses: own + others)
            if #available(macOS 26, *), let id = Bundle.main.bundleIdentifier { desc.bundleIDs = [id] + AudioPort.replayingMixers; desc.isProcessRestoreEnabled = true }
            else if own.isEmpty { throw Issue(L("Waiting for macOS to register this app\u{2019}s own playback.")) }
        } else {
            let sel = procs.filter { $0.string(kAudioProcessPropertyBundleID) == String(port.id.dropFirst(4)) }; guard !sel.isEmpty else { throw Issue(L("Start playback in %@ first.", port.name)) }
            desc = CATapDescription(stereoMixdownOfProcesses: sel); if #available(macOS 26, *) { desc.isProcessRestoreEnabled = true }
        }
        desc.name = "EasyNetworkedAudio · " + port.name; desc.isPrivate = true; desc.muteBehavior = mute ? .mutedWhenTapped : .unmuted
        try check(AudioHardwareCreateProcessTap(desc, &tap), L("Capturing %@", port.name)); guard let tapUID = tap.string(kAudioTapPropertyUID) else { throw Issue(L("No audio tap available.")) }
        let cfg: [String: Any] = [kAudioAggregateDeviceNameKey: desc.name, kAudioAggregateDeviceUIDKey: "ena.tap." + UUID().uuidString, kAudioAggregateDeviceIsPrivateKey: true, kAudioAggregateDeviceTapAutoStartKey: true, kAudioAggregateDeviceTapListKey: [[kAudioSubTapUIDKey: tapUID]]]
        try check(AudioHardwareCreateAggregateDevice(cfg as CFDictionary, &aggregate), L("Preparing stereo tap")); device = aggregate
    }
    func run(input: Bool, block: @escaping AudioDeviceIOBlock) throws {
        try check(AudioDeviceCreateIOProcIDWithBlock(&proc, device, nil, block), L("Opening audio device")); guard let proc else { throw Issue(L("Audio device unavailable.")) }
        let scope = input ? kAudioObjectPropertyScopeOutput : kAudioObjectPropertyScopeInput
        if device.channels(scope) > 0 {
            var a = address(kAudioDevicePropertyIOProcStreamUsage, scope), n: UInt32 = 0; try check(AudioObjectGetPropertyDataSize(device, &a, 0, nil, &n), L("Reading audio streams"))
            guard let off = MemoryLayout<AudioHardwareIOProcStreamUsage>.offset(of: \.mStreamIsOn), n >= UInt32(off + 4) else { throw Issue(L("Missing stream usage map.")) }
            let bytes = UnsafeMutableRawPointer.allocate(byteCount: Int(n), alignment: 16); defer { bytes.deallocate() }
            bytes.bindMemory(to: AudioHardwareIOProcStreamUsage.self, capacity: 1).pointee.mIOProc = unsafeBitCast(proc, to: UnsafeMutableRawPointer.self)
            try check(AudioObjectGetPropertyData(device, &a, 0, nil, &n, bytes), L("Checking audio streams")); memset(bytes + off, 0, Int(n) - off)
            try check(AudioObjectSetPropertyData(device, &a, 0, nil, n, bytes), L("Isolating audio direction"))
        }
        try check(AudioDeviceStart(device, proc), L("Starting audio"))
    }
    func stop() {
        if let b = aliveBlock, watched != 0 { var a = address(kAudioDevicePropertyDeviceIsAlive); AudioObjectRemovePropertyListenerBlock(watched, &a, Self.listenerQueue, b); aliveBlock = nil; watched = 0 }
        if let proc { AudioDeviceStop(device, proc); AudioDeviceDestroyIOProcID(device, proc); self.proc = nil }
        if aggregate != 0 { AudioHardwareDestroyAggregateDevice(aggregate); aggregate = 0 }; if tap != 0 { AudioHardwareDestroyProcessTap(tap); tap = 0 }
    }
    deinit { stop() }
}

/// A device or tap that feeds one stream.
final class Capture {
    private let io: AudioIO; let source: OpaquePointer; let rate: Int
    init(_ engine: OpaquePointer, stream: Int, port: AudioPort, route: SendRoute, mode: Mode, onDisconnect: @escaping () -> Void) throws {
        let stereo = port.isTap || port.id == ENAReaderUID
        let left = stereo ? 0 : route.left, right = stereo ? 1 : (port.channels == 1 ? 0 : route.right)
        guard (0..<max(port.channels, 2)).contains(left), port.isTap || (left < port.channels && right < port.channels) else { throw Issue(L("Choose channels that %@ has.", port.name)) }
        io = try AudioIO(port: port, mute: route.mute && port.isTap, onDisconnect: onDisconnect); rate = io.rate
        guard let s = ena_source_create(engine, Int32(stream), Double(rate)) else { io.stop(); throw Issue(L("%@ needs a sample rate from 8 to 192 kHz.", port.name)) }
        source = s; io.setBlock(port.id == ENAReaderUID ? SystemOutput.block : Int(ena_mode_block(mode.engine, Double(rate)))); let latency = io.latency(input: true), tap = port.isTap
        do { try io.run(input: true) { _, input, time, output, _ in silence(output); captureAudio(s, input, Int32(left), Int32(right), tap, time.pointee.mHostTime, latency) } }
        catch { io.stop(); ena_source_destroy(s); throw error }
    }
    func stop() { io.stop(); ena_source_destroy(source) }
}

/// A stream from another computer, playing on a device here or into Easy Network Mic.
final class Playback {
    private var io: AudioIO?, mic: OpaquePointer?; let sink: OpaquePointer; let output: String
    init(_ engine: OpaquePointer, peer: UInt64, stream: Int, port: AudioPort, pair: Int, mode: Mode, mic: OpaquePointer?, onDisconnect: @escaping () -> Void) throws {
        output = port.id; let first = pair + 1 < port.channels ? pair : 0
        let device = port.isMic ? nil : try AudioIO(port: port, onDisconnect: onDisconnect)
        guard let s = ena_sink_create(engine, peer, Int32(stream), Double(device?.rate ?? Int(ENAMicRate)), mode.engine) else { device?.stop(); throw Issue(L("%@ is not ready.", port.name)) }
        sink = s; io = device; self.mic = mic
        guard let device else { if let mic { micPumpAdd(mic, s) }; return }
        device.setBlock(Int(ena_mode_block(mode.engine, Double(device.rate)))); let latency = device.latency(input: false)
        do { try device.run(input: false) { _, _, _, out, time in playbackAudio(s, out, Int32(first), time.pointee.mHostTime, latency) } } catch { device.stop(); ena_sink_destroy(s); throw error }
    }
    func stop() { if let mic { micPumpRemove(mic, sink) }; io?.stop(); io = nil; ena_sink_destroy(sink) }
}
