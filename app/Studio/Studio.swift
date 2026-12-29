import AVFoundation
import AppKit
import AudioLink
import EasyKit
import SwiftUI

typealias T = EasyTokens
typealias Settings = AudioLink.Settings // not SwiftUI's settings scene
func tr(_ key: String) -> String { NSLocalizedString(key, bundle: .main, comment: "") }
func tr(_ key: String, _ arguments: CVarArg...) -> String { String(format: tr(key), locale: .current, arguments: arguments) }

/// What the windows and the menu bar show, and the only place that changes settings.
@MainActor final class Studio: ObservableObject {
    @Published var settings: Settings { didSet { if settings != oldValue { changed() } } }
    @Published private(set) var status = Status()
    @Published private(set) var catalog = Catalog()
    @Published private(set) var pairing = PairingStep.idle
    @Published private(set) var nearby = [Nearby]()
    @Published private(set) var microphone = AVCaptureDevice.authorizationStatus(for: .audio)
    @Published private(set) var trouble: String?
    let waves = Waves(), name = ThisComputer.name, kind = ThisComputer.kind
    /// Called when another computer wants to pair while no window shows it.
    var onPairingRequest: () -> Void = {}
    private var hub: Hub?, monitor: AudioMonitor?, saving: DispatchWorkItem?, levels: Timer?, pairingTimer: Timer?, watchers = 0

    init(settings: Settings) { self.settings = settings; if !settings.resume { self.settings.paused = true } }
    /// Shows made-up computers for screenshots. Nothing is opened, sent or saved.
    init(demo settings: Settings, status: Status, catalog: Catalog, pairing: PairingStep = .idle, nearby: [Nearby] = []) { self.settings = settings; self.status = status; self.catalog = catalog; self.pairing = pairing; self.nearby = nearby }

    func start() {
        guard hub == nil else { return }
        let hub = Hub(settings: settings, onStatus: { [weak self] s in DispatchQueue.main.async { self?.status = s } }, onSettings: { [weak self] s in DispatchQueue.main.async { self?.learn(s) } })
        self.hub = hub; hub.start(); refresh()
        let m = AudioMonitor { [weak self] in DispatchQueue.main.async { self?.refresh() } }; m.start(); monitor = m
        pairingTimer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in MainActor.assumeIsolated { self?.lookAround() } }
        askForMicrophone()
    }
    func stop() { levels?.invalidate(); pairingTimer?.invalidate(); monitor?.stop(); save(); hub?.stop(); hub = nil }

    func refresh() {
        var names = [String: String](); for a in NSWorkspace.shared.runningApplications { if let b = a.bundleIdentifier, let n = a.localizedName, names[b] == nil { names[b] = n } }
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in let c = Catalog.read(appNames: names); DispatchQueue.main.async { guard let self, self.hub != nil else { return }; if c != self.catalog { self.catalog = c; self.askForMicrophone() }; self.hub?.apply(c) } }
    }

    // MARK: Settings

    private func changed() {
        guard let hub else { return }; hub.apply(settings); askForMicrophone()
        saving?.cancel(); let work = DispatchWorkItem { [weak self] in self?.save() }; saving = work; DispatchQueue.main.asyncAfter(deadline: .now() + 0.3, execute: work)
    }
    private func save() { guard hub != nil else { return }; saving?.cancel(); saving = nil; do { try settings.save(); trouble = nil } catch { trouble = error.localizedDescription } }
    /// Takes over only what the hub found out. The person may have changed other things meanwhile.
    private func learn(_ new: Settings) {
        var s = settings
        for p in new.peers { if let i = s.peers.firstIndex(where: { $0.id == p.id }) { s.peers[i] = p } }
        for (id, time) in new.answered where time > s.answered[id] ?? 0 { s.answered[id] = time; for r in new.receives where "\(r.peer):\(r.stream)" == id { var mine = s.receive(r.peer, r.stream); mine.output = r.output; mine.pair = r.pair; s.set(mine) } }
        settings = s
    }
    private func askForMicrophone() {
        microphone = AVCaptureDevice.authorizationStatus(for: .audio)
        let usesDriver: Bool
        if #available(macOS 26, *) { usesDriver = false } else { usesDriver = catalog.driver == .current }
        guard microphone == .notDetermined, settings.sends.contains(where: { $0.on && !$0.source.hasPrefix("app:") && ($0.source != AudioPort.mix || usesDriver) }) else { return }
        AVCaptureDevice.requestAccess(for: .audio) { [weak self] _ in DispatchQueue.main.async { guard let self else { return }; self.microphone = AVCaptureDevice.authorizationStatus(for: .audio) } }
    }
    /// The person may come back from System Settings.
    func cameBack() { if hub != nil { askForMicrophone() } }

    // MARK: Routes

    func addSource(_ id: String) { guard let n = settings.freeStream else { return }; settings.sends.append(SendRoute(id: n, source: id, targets: settings.peers.map(\.id))) }
    func removeSource(_ id: Int) { settings.sends.removeAll { $0.id == id } }
    func edit(_ id: Int, _ change: (inout SendRoute) -> Void) { if let i = settings.sends.firstIndex(where: { $0.id == id }) { change(&settings.sends[i]) } }
    func choose(source: String, for id: Int) { edit(id) { $0.source = source; $0.left = 0; $0.right = (port(source)?.channels ?? 2) > 1 ? 1 : 0; $0.mute = false } }
    func edit(_ r: ReceiveStatus, _ change: (inout ReceiveRoute) -> Void) { var x = settings.receive(r.peer, r.stream); change(&x); settings.set(x) }
    func play(_ stream: Int, on output: String, at peer: String) { hub?.ask(peer, stream: stream, output: output) }

    func port(_ id: String) -> AudioPort? { catalog.inputs.first { $0.id == id } }
    func output(_ id: String) -> AudioPort? { catalog.outputs.first { $0.id == id } }
    func peer(_ id: String) -> PeerStatus { status.peers.first { $0.id == id } ?? { var p = PeerStatus(); p.id = id; p.name = settings.peers.first { $0.id == id }?.name ?? ""; return p }() }
    var peers: [PeerStatus] { settings.peers.map { peer($0.id) } }

    /// Why a sound takes longer than it could, for the line below it.
    static func slower(_ s: PeerState.Slow?) -> String? {
        switch s?.why {
        case "app": s!.output.isEmpty ? nil : tr("Slower because %1$@ plays on %2$@", s!.app, s!.output)
        case "output": tr("Slower because of the output %@", s!.output)
        case "single": tr("Slower because only one app is sent")
        case "driver": tr("Slower until the virtual microphone is installed or updated")
        default: nil
        }
    }
    func problem(_ r: SendRoute) -> String? {
        guard r.on, !settings.paused else { return nil }
        if let p = port(r.source), !p.isTap {
            if microphone == .denied || microphone == .restricted { return tr("Allow Microphone access in Privacy & Security.") }
            if p.name.localizedCaseInsensitiveContains("BlackHole"), status.receives.contains(where: { $0.running && (settings.receive($0.peer, $0.stream).output == p.id) }) { return tr("This would send what arrives here straight back.") }
        }
        return status.sends[r.id]?.error
    }
    /// From sound here to sound there, or the other way round; the longer one counts.
    func latency(_ p: PeerStatus) -> Double? { (status.receives.filter { $0.peer == p.id && $0.running }.map(\.latency) + p.state.playing.map(\.ms)).filter { $0 > 0 }.max() }
    func sends(to p: PeerStatus) -> Bool { p.online && settings.sends.contains { $0.targets.contains(p.id) && status.sends[$0.id]?.running == true } }
    func receives(from p: PeerStatus) -> Bool { status.receives.contains { $0.peer == p.id && $0.running } }
    var live: Bool { status.receives.contains(where: \.running) || status.sends.values.contains(where: \.running) }

    // MARK: Pairing

    func pair(with address: String) { pairing = .calling; hub?.pair(with: address) }
    func acceptPairing() { hub?.acceptPairing(); lookAround() }
    func cancelPairing() { hub?.cancelPairing(); pairing = .idle }
    private func lookAround() {
        hub?.pairing { [weak self] step, list in
            DispatchQueue.main.async {
                guard let self else { return }; if list != self.nearby { self.nearby = list }; let before = self.pairing; guard step != before else { return }
                if case .done = before, step == .idle { return } // stays until the person has read it
                if case .done(let peer) = step {
                    self.hub?.cancelPairing(); let fresh = !self.settings.peers.contains { $0.computer == peer.computer }; var s = self.settings
                    // Pairing the same computer again replaces its key and keeps its routes.
                    if let i = s.peers.firstIndex(where: { $0.computer == peer.computer }) { let old = s.peers[i].id; s.peers[i] = peer; for j in s.sends.indices { s.sends[j].targets = s.sends[j].targets.map { $0 == old ? peer.id : $0 } }; for j in s.receives.indices where s.receives[j].peer == old { s.receives[j].peer = peer.id } } else { s.peers.append(peer) }
                    if fresh, s.sends.isEmpty { s.sends.append(SendRoute(id: 0, source: AudioPort.mix, targets: [peer.id], on: false)) }
                    self.settings = s
                }
                self.pairing = step; if case .compare(_, _, true) = step, before == .idle { self.onPairingRequest() }
            }
        }
    }

    // MARK: Levels, only while something shows them

    func watch(_ on: Bool) {
        watchers = max(0, watchers + (on ? 1 : -1)); guard hub != nil else { return }
        if watchers == 0 { levels?.invalidate(); levels = nil } else if levels == nil {
            let t = Timer(timeInterval: 1 / 30, repeats: true) { [weak self] _ in MainActor.assumeIsolated { self?.hub?.levels { l in DispatchQueue.main.async { self?.waves.push(l) } } } }; RunLoop.main.add(t, forMode: .common); levels = t
        }
    }
}

/// Peaks of the last two seconds, so the drawing can let them travel along the cable.
@MainActor final class Waves: ObservableObject {
    struct Track { var times = [Double](), values = [Double](); var level = Level() }
    private(set) var tracks = [String: Track]()
    @Published private(set) var levels = [String: Level]()
    /// Frozen time and invented sound for screenshots.
    var demo: Double?

    static func loudness(_ peak: Float) -> Double { let db = 20 * log10(Double(max(peak, 1e-6))); return min(1, max(0, (db + 54) / 50)) }
    func push(_ l: Levels, at now: Double = CACurrentMediaTime()) {
        var all = [String: Level](); for (id, v) in l.sends { all["send \(id)"] = v }; for (id, v) in l.receives { all[id] = v }
        for (id, v) in all {
            var t = tracks[id] ?? Track(); let fall = Float(0.80); t.level = Level(max(v.left, t.level.left * fall), max(v.right, t.level.right * fall))
            t.times.append(now); t.values.append(max(Self.loudness(v.peak), (t.values.last ?? 0) * 0.86)); if t.times.count > 80 { t.times.removeFirst(16); t.values.removeFirst(16) }; tracks[id] = t
        }
        tracks = tracks.filter { all[$0.key] != nil }; let next = tracks.mapValues(\.level); if next != levels { levels = next }
    }
    func level(_ id: String) -> Level { levels[id] ?? Level() }
    func decibels(_ id: String) -> Double { demo != nil ? -14 : 20 * log10(Double(max(level(id).peak, 1e-6))) }
    func value(_ id: String, at time: Double) -> Double {
        if demo != nil { let x = time * 5 + Double(id.hashValueStable % 7); return max(0.1, min(1, 0.55 + 0.3 * sin(x) + 0.25 * sin(x * 2.3 + 1))) }
        guard let t = tracks[id], let last = t.times.last else { return 0 }; if time >= last { return t.values.last ?? 0 }
        var i = t.times.count - 1; while i > 0, t.times[i - 1] > time { i -= 1 }; guard i > 0 else { return 0 }
        let a = t.times[i - 1], b = t.times[i], k = b > a ? (time - a) / (b - a) : 0; return t.values[i - 1] + (t.values[i] - t.values[i - 1]) * k
    }
}
private extension String { var hashValueStable: Int { unicodeScalars.reduce(7) { ($0 &* 31 &+ Int($1.value)) & 0xffff } } }
