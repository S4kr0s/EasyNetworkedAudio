import AppKit
import AudioToolbox
import Engine
import Foundation

private let volume = kAudioHardwareServiceDeviceProperty_VirtualMainVolume
private let mute = kAudioDevicePropertyMute
private let outputScope = kAudioObjectPropertyScopeOutput

extension AudioObjectID {
    static func device(_ uid: String) -> AudioObjectID {
        var a = address(kAudioHardwarePropertyTranslateUIDToDevice), key = uid as CFString, id: UInt32 = 0, n: UInt32 = 4
        return withUnsafePointer(to: &key) { AudioObjectGetPropertyData(system, &a, UInt32(MemoryLayout<CFString>.size), $0, &n, &id) } == noErr ? id : 0
    }

    private func set<T>(_ selector: UInt32, _ scope: UInt32, _ value: T) -> Bool {
        var a = address(selector, scope), writable: DarwinBoolean = false
        guard AudioObjectIsPropertySettable(self, &a, &writable) == noErr, writable.boolValue else { return false }
        return withUnsafePointer(to: value) { AudioObjectSetPropertyData(self, &a, 0, nil, UInt32(MemoryLayout<T>.size), $0) } == noErr
    }
    fileprivate func renew(_ uid: String) -> Bool { set(UInt32(ENAOutputProperty), kAudioObjectPropertyScopeGlobal, uid as CFString) }
    fileprivate func makeDefault() -> Bool { system.set(kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, self) }
    fileprivate func setVolume(_ v: Float) -> Bool { set(volume, outputScope, v) }
    fileprivate func setMute(_ m: UInt32) -> Bool { set(mute, outputScope, m) }
    fileprivate var level: Float { self.get(volume, outputScope, fallback: Float(1)) }
    fileprivate var muted: UInt32 { self.get(mute, outputScope, fallback: UInt32(0)) }
}

/// One local copy regardless of how many routes send the mix. Neither client
/// opens the system default by name. It may already be our own output.
private final class Monitor {
    let source, destination: AudioIO
    let pipe: OpaquePointer

    init(input: AudioPort, output: AudioPort) throws {
        source = try AudioIO(port: input)
        destination = try AudioIO(port: output)
        let p = monitorCreate(Double(output.rate))!
        pipe = p
        source.setBlock(SystemOutput.block)
        destination.setBlock(128)
        try source.run(input: true) { now, input, _, _, _ in
            monitorWrite(p, input, audioNanoseconds(now.pointee.mHostTime))
        }
        try destination.run(input: false) { now, _, _, out, time in
            silence(out)
            monitorRead(p, out, audioNanoseconds(now.pointee.mHostTime), audioNanoseconds(time.pointee.mHostTime))
        }
    }
    deinit { source.stop(); destination.stop(); monitorDestroy(pipe) }
}

/// Owned by the hub queue. Renewing on its normal tick also lets a hung app
/// lose the device. Core Audio then selects a physical output by itself.
final class SystemOutput {
    static let block = 128

    /// nil means leave the default alone. Multiple routes share one monitor.
    static func localPlayback(_ settings: Settings, online: Set<String>) -> Bool? {
        guard !settings.paused else { return nil }
        let mixes = settings.sends.filter { $0.source == AudioPort.mix && $0.on && !online.isDisjoint(with: $0.targets) }
        return mixes.isEmpty ? nil : mixes.contains { !$0.mute }
    }

    private static var current: AudioObjectID { system.get(kAudioHardwarePropertyDefaultOutputDevice, fallback: UInt32(0)) }
    static func realDefault(mic: AudioObjectID?) -> AudioObjectID {
        let id = current
        guard id.string(kAudioDevicePropertyDeviceUID) == ENAOutputUID else { return id }
        guard let uid = mic?.string(UInt32(ENAOutputProperty)), AudioPort.isPublicDevice(uid) else { return 0 }
        return .device(uid)
    }

    private var output: AudioObjectID = 0
    private var real: AudioPort?, monitor: Monitor?
    private var lastLevel: Float = 1, lastMute: UInt32 = 0
    private var gain: Float = 1, silenced = false
    private var retry = DispatchTime.now(), pause = 5.0, opened = DispatchTime.now(), failedOn: AudioObjectID = 0
    private var elsewhere = Elsewhere()
    private(set) var away: PeerState.Slow? // the app that keeps us from taking the place of the default output

    func stop() {
        if output != 0, Self.current == output, let real, real.object.isAlive { _ = real.object.makeDefault() }
        monitor = nil; real = nil; output = 0
    }

    /// All processes with sound, and whether any of it goes to another device than `output` right now.
    private static func playing(to output: AudioObjectID) -> [pid_t: Bool] {
        var found = [pid_t: Bool]()
        for p in system.ids(kAudioHardwarePropertyProcessObjectList) {
            let pid = p.get(kAudioProcessPropertyPID, fallback: pid_t(-1)), plays = p.get(kAudioProcessPropertyIsRunningOutput, fallback: UInt32(0)) != 0
            found[pid] = output != 0 && pid != getpid() && plays && p.ids(kAudioProcessPropertyDevices, kAudioObjectPropertyScopeOutput).contains { $0 != output }
        }
        return found
    }

    private static func name(_ apps: Set<pid_t>, besides real: AudioObjectID) -> PeerState.Slow? {
        for p in system.ids(kAudioHardwarePropertyProcessObjectList) {
            let pid = p.get(kAudioProcessPropertyPID, fallback: pid_t(-1)); guard apps.contains(pid), let app = NSRunningApplication(processIdentifier: pid)?.localizedName else { continue }
            for d in p.ids(kAudioProcessPropertyDevices, kAudioObjectPropertyScopeOutput) where d != real { if let uid = d.string(kAudioDevicePropertyDeviceUID), AudioPort.isPublicDevice(uid), let output = d.string(kAudioObjectPropertyName) { return .init("app", app: app, output: output) } }
        }
        return nil
    }

    /// Every try moves all sound to another output and back, so a way that keeps failing is tried less and less.
    func fallback() {
        if output != 0, DispatchTime.now() > opened + 60 { pause = 5 }
        stop(); failedOn = Self.current; retry = .now() + pause; pause = min(pause * 6, 600)
    }

    func update(mic: AudioObjectID, play: Bool) -> AudioPort? {
        if Self.current != failedOn, output == 0, retry > .now() { pause = 5; retry = .now() } // another output, another chance
        guard DispatchTime.now() >= retry else { return nil }
        if elsewhere.keepsTap(Self.playing(to: output), at: .now()) { away = Self.name(elsewhere.apps, besides: real?.object ?? Self.current) ?? away; stop(); return nil }
        away = nil
        let selected = Self.current
        let device = selected == output ? real?.object ?? 0 : selected
        guard device != 0, device.isAlive, let uid = device.string(kAudioDevicePropertyDeviceUID),
              AudioPort.isPublicDevice(uid), device.channels(outputScope) >= 2, mic.renew(uid) else { fallback(); return nil }

        // Publishing HAL devices is asynchronous. Wait only on first open, never in IO.
        if output == 0 {
            for _ in 0..<30 {
                if AudioObjectID.device(ENAOutputUID) != 0 && AudioObjectID.device(ENAReaderUID) != 0 { break }
                usleep(10_000)
            }
        }
        let virtual = AudioObjectID.device(ENAOutputUID), reader = AudioObjectID.device(ENAReaderUID)
        guard virtual != 0, reader != 0, virtual.isAlive, reader.isAlive else { fallback(); return nil }
        let input = AudioPort(id: ENAReaderUID, name: "EasyNetworkedAudio", channels: 2, rate: 48000, object: reader)
        let destination = AudioPort(id: uid, name: device.string(kAudioObjectPropertyName) ?? uid, channels: 2, rate: device.rate, object: device)
        if real != destination || output != virtual {
            if output == 0 { opened = .now() }
            monitor = nil; real = destination; output = virtual
            _ = output.setVolume(device.level); _ = output.setMute(device.muted)
            lastLevel = output.level; lastMute = output.muted
            gain = 1; silenced = false
        }
        if !play { monitor = nil }
        if play && monitor == nil {
            do { monitor = try Monitor(input: input, output: destination) }
            catch { fallback(); return nil }
        }
        let level = output.level, muted = output.muted
        if level != lastLevel { gain = device.setVolume(level) ? 1 : level; lastLevel = level }
        if muted != lastMute { silenced = !device.setMute(muted) && muted != 0; lastMute = muted }
        if let monitor { monitorGain(monitor.pipe, silenced ? 0 : gain) }
        if selected != virtual && !virtual.makeDefault() { fallback(); return nil }
        return input
    }
}

/// An app may play straight to a device of its choice and never reach our output. The tap hears it, so the tap
/// takes over until that app quits. Apps that follow the default output get time to move over first.
struct Elsewhere {
    private var since = [pid_t: DispatchTime](); private(set) var apps = Set<pid_t>()
    mutating func keepsTap(_ playing: [pid_t: Bool], at now: DispatchTime) -> Bool {
        apps = apps.filter { playing[$0] != nil }
        since = since.filter { playing[$0.key] == true }
        for (pid, away) in playing where away {
            let start = since[pid] ?? now
            since[pid] = start
            if now >= start + 3 { apps.insert(pid) }
        }
        return !apps.isEmpty
    }
}
