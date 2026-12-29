import AVFoundation
import Engine
import Foundation

/// What each computer tells its peers about itself. Shared with the Windows app; every field is optional there.
public struct PeerState: Codable, Equatable, Sendable {
    /// Why a sound takes the slow way: "app" (`app` plays on `output`, not on the default one), "output" (Windows: `output` hands over late), "single" (one app is sent), "driver" (ours is missing or old).
    public struct Slow: Codable, Equatable, Sendable { public var why: String, app: String, output: String; public init(_ why: String, app: String = "", output: String = "") { self.why = why; self.app = app; self.output = output } }
    public struct Stream: Codable, Equatable, Sendable { public var id: Int, name: String, kind: String, slow: Slow?; public init(id: Int, name: String, kind: String, slow: Slow? = nil) { self.id = id; self.name = name; self.kind = kind; self.slow = slow } }
    public struct Output: Codable, Equatable, Sendable, Identifiable { public var id: String, name: String, kind: String; public init(id: String, name: String, kind: String) { self.id = id; self.name = name; self.kind = kind } }
    public struct Playing: Codable, Equatable, Sendable { public var stream: Int, output: String, ms: Double; public init(stream: Int, output: String, ms: Double) { self.stream = stream; self.output = output; self.ms = ms } }
    public struct Ask: Codable, Equatable, Sendable { public var stream: Int, output: String, at: Double } // `at`: when it was made. Each wish counts once.
    public var name = "", os = "", kind = "desktop", app = ""
    public var streams = [Stream](), outputs = [Output](), playing = [Playing](), muted = [Int]()
    public var asks = [Ask]() // wishes to move my streams to another output of yours
    public init() {}
    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self); func read<T: Decodable>(_ key: CodingKeys, _ into: inout T) { if let v = try? c.decode(T.self, forKey: key) { into = v } }
        read(.name, &name); read(.os, &os); read(.kind, &kind); read(.app, &app); read(.streams, &streams); read(.outputs, &outputs); read(.playing, &playing); read(.muted, &muted); read(.asks, &asks)
    }
    /// What arrives comes from another computer: short names without control characters, each id once, sensible numbers.
    public func cleaned() -> PeerState {
        func short(_ t: String) -> String { var r = "", bytes = 0; for c in t.unicodeScalars where c.properties.generalCategory != .control { bytes += UTF8.width(c); if bytes > 63 { break }; r.unicodeScalars.append(c) }; return r }
        func once<T, K: Hashable>(_ list: [T], _ limit: Int, _ key: (T) -> K) -> [T] { var seen = Set<K>(); return Array(list.filter { seen.insert(key($0)).inserted }.prefix(limit)) }
        func real(_ id: String) -> Bool { id.utf8.count < 256 } // no device has a longer one
        let ours = 0..<Int(ENA_MAX_STREAMS); var s = self; s.name = short(name); s.os = short(os); s.kind = short(kind); s.app = short(app)
        s.streams = once(streams.filter { ours.contains($0.id) }, ours.count) { $0.id }.map { .init(id: $0.id, name: short($0.name), kind: short($0.kind), slow: $0.slow.map { .init(short($0.why), app: short($0.app), output: short($0.output)) }) }
        s.outputs = once(outputs.filter { real($0.id) }, 32) { $0.id }.map { .init(id: $0.id, name: short($0.name), kind: short($0.kind)) }
        s.playing = once(playing.filter { ours.contains($0.stream) && real($0.output) }, ours.count) { $0.stream }.map { .init(stream: $0.stream, output: $0.output, ms: min(max($0.ms, 0), 10000)) }
        s.muted = once(muted.filter(ours.contains), ours.count) { $0 }; s.asks = once(asks.filter { ours.contains($0.stream) && real($0.output) }, ours.count) { $0.stream }
        return s
    }
}

public struct PeerStatus: Equatable, Sendable, Identifiable {
    public var id = "", name = "", address = "", online = false, wireless = false, roundTrip = 0.0, state = PeerState(), incoming = [Int]()
    public init() {}
}
public struct SendStatus: Equatable, Sendable { public var running = false, rate = 0, error: String?, slow: PeerState.Slow?; public init() {} }
public struct ReceiveStatus: Equatable, Sendable, Identifiable {
    public var peer = "", stream = 0, running = false, rate = 0, latency = 0.0, margin = 0.0, drift = 0.0, gaps: UInt64 = 0, repaired: UInt64 = 0, error: String?
    public var id: String { peer + ":\(stream)" }
    public init() {}
}
public struct Status: Equatable, Sendable {
    public var peers = [PeerStatus](), sends = [Int: SendStatus](), receives = [ReceiveStatus](), networkError: String?
    public init() {}
}
public struct Level: Equatable, Sendable { public var left: Float = 0, right: Float = 0; public init(_ l: Float = 0, _ r: Float = 0) { left = l; right = r }; public var peak: Float { max(left, right) } }
public struct Levels: Equatable, Sendable { public var sends = [Int: Level](), receives = [String: Level](); public init() {} }
public struct Nearby: Equatable, Sendable, Identifiable { public var id, name, address: String; public var paired: Bool; public init(id: String, name: String, address: String, paired: Bool) { self.id = id; self.name = name; self.address = address; self.paired = paired } }
public enum PairingStep: Equatable, Sendable { case idle, calling, compare(name: String, code: String, incoming: Bool), waiting(name: String, code: String), failed, done(Peer) }

/// Keeps the devices, the engine and the settings in agreement. Everything runs on one queue; opening a device may take a while.
public final class Hub {
    private let queue = DispatchQueue(label: "de.sakros.ena.hub", qos: .userInitiated), onStatus: (Status) -> Void, onSettings: (Settings) -> Void
    private var engine: OpaquePointer?, settings: Settings, catalog = Catalog(), status = Status(), timer: DispatchSourceTimer?, mic: OpaquePointer?, activity: NSObjectProtocol?
    private let systemOutput = SystemOutput()
    private struct SendKey: Equatable { var port: AudioPort, left: Int, right: Int, mute: Bool, mode: Mode }
    private struct ReceiveKey: Equatable { var port: AudioPort, pair: Int, mode: Mode }
    private var captures = [Int: (key: SendKey, device: Capture)](), playbacks = [String: (key: ReceiveKey, device: Playback)]()
    private var failures = [String: (text: String, until: DispatchTime)](), states = [String: (version: UInt32, state: PeerState)](), asks = [String: PeerState]()

    /// `onSettings` reports what the hub changed itself: a peer's id or address, or an output a peer asked for.
    public init(settings: Settings, onStatus: @escaping (Status) -> Void, onSettings: @escaping (Settings) -> Void) { self.settings = settings; self.onStatus = onStatus; self.onSettings = onSettings }

    public func start() {
        queue.async { [self] in
            guard engine == nil else { return }
            engine = ena_create(UInt64(settings.computer, radix: 16) ?? randomID(), ThisComputer.name, UInt16(clamping: settings.port), settings.visible); applyPeers()
            let t = DispatchSource.makeTimerSource(queue: queue); t.schedule(deadline: .now(), repeating: .milliseconds(200), leeway: .milliseconds(40)); t.setEventHandler { [weak self] in self?.tick() }; timer = t; t.resume()
        }
    }
    public func stop() {
        queue.sync {
            timer?.cancel(); timer = nil; systemOutput.stop(); captures.values.forEach { $0.device.stop() }; captures = [:]; playbacks.values.forEach { $0.device.stop() }; playbacks = [:]
            micPumpDestroy(mic); mic = nil; ena_destroy(engine); engine = nil; if let activity { ProcessInfo.processInfo.endActivity(activity) }; activity = nil
        }
    }
    public func apply(_ new: Settings) { queue.async { [self] in let peers = new.peers != settings.peers; if new.sends != settings.sends || new.receives != settings.receives || new.mode != settings.mode || new.paused != settings.paused { failures = [:] }; let granted = settings.answered; settings = new; settings.answered.merge(granted.filter { id, _ in new.peers.contains { id.hasPrefix($0.id) } }, uniquingKeysWith: max); guard let engine else { return }; ena_set_visible(engine, new.visible); if peers { applyPeers() }; tick() } }
    public func apply(_ new: Catalog) { queue.async { [self] in catalog = new; failures = [:]; tick() } }

    /// Asks a peer to play one of our streams on another of its outputs.
    public func ask(_ peer: String, stream: Int, output: String) { queue.async { [self] in var a = asks[peer] ?? PeerState(); a.asks.removeAll { $0.stream == stream }; a.asks.append(.init(stream: stream, output: output, at: Date().timeIntervalSince1970)); asks[peer] = a; tick() } }

    /// Peaks since the last call. Meant for a visible window, at its frame rate.
    public func levels(_ done: @escaping (Levels) -> Void) {
        queue.async { [self] in
            var l = Levels(); for (id, c) in captures { var s = ena_source_stats(); ena_source_read_stats(c.device.source, &s); l.sends[id] = Level(s.left, s.right) }
            for (id, p) in playbacks { var s = ena_sink_stats(); ena_sink_read_stats(p.device.sink, &s); l.receives[id] = Level(s.left, s.right) }
            done(l)
        }
    }

    // MARK: Pairing

    public func pair(with address: String) { queue.async { [self] in guard let engine else { return }; ena_pair_start(engine, address) } }
    public func acceptPairing() { queue.async { [self] in guard let engine else { return }; ena_pair_accept(engine) } }
    public func cancelPairing() { queue.async { [self] in guard let engine else { return }; ena_pair_cancel(engine) } }
    public func pairing(_ done: @escaping (PairingStep, [Nearby]) -> Void) {
        queue.async { [self] in
            guard let engine else { return done(.idle, []) }
            var p = ena_pairing(), list = [ena_nearby](repeating: ena_nearby(), count: 32); ena_pair_status(engine, &p); let n = Int(ena_nearby_list(engine, &list, Int32(32))), name = text(p.name), code = text(p.code), step: PairingStep
            switch p.phase {
            case ENA_PAIR_CALLING: step = p.incoming ? .idle : .calling
            case ENA_PAIR_COMPARE: step = .compare(name: name, code: code, incoming: p.incoming)
            case ENA_PAIR_WAITING: step = .waiting(name: name, code: code)
            case ENA_PAIR_FAILED: step = .failed
            case ENA_PAIR_DONE: step = .done(Peer(key: withUnsafeBytes(of: p.peer.key) { Data($0) }, computer: hex(p.peer.id), name: name, address: text(p.peer.address)))
            default: step = .idle
            }
            done(step, list.prefix(n).map { Nearby(id: hex($0.id), name: text($0.name), address: text($0.address), paired: $0.paired) }.sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending })
        }
    }

    // MARK: The queue's side

    private func applyPeers() {
        guard let engine else { return }
        let wanted = Set(settings.peers.map(\.id)); for id in Set(playbacks.keys.map { String($0.split(separator: ":")[0]) }).subtracting(wanted) { for k in playbacks.keys where k.hasPrefix(id) { playbacks.removeValue(forKey: k)?.device.stop() } }
        var list = settings.peers.map { p in var c = ena_peer(); c.id = UInt64(p.computer, radix: 16) ?? 0; copy(p.name, &c.name); copy(p.address, &c.address); withUnsafeMutableBytes(of: &c.key) { $0.copyBytes(from: p.key) }; return c }
        ena_set_peers(engine, &list, Int32(list.count)); states = states.filter { wanted.contains($0.key) }
    }
    private func fail(_ key: String, _ error: Error) { failures[key] = (error.localizedDescription, .now() + 3) }
    private func blocked(_ key: String) -> Bool { failures[key].map { $0.until > .now() } ?? false }

    private func tick() {
        guard let engine else { return }
        var next = Status(), infos = [ena_peer_info](repeating: ena_peer_info(), count: Int(ENA_MAX_PEERS)), learned = settings; let count = Int(ena_peers(engine, &infos, Int32(ENA_MAX_PEERS)))
        for (i, info) in infos.prefix(count).enumerated() where i < settings.peers.count {
            var p = PeerStatus(); let saved = settings.peers[i]; p.id = saved.id; p.online = info.online; p.wireless = info.wireless; p.roundTrip = info.rtt_ms; p.address = text(info.peer.address)
            if info.online, info.state_version != 0, states[p.id]?.version != info.state_version {
                var buffer = [CChar](repeating: 0, count: 16384); let n = Int(ena_peer_state(engine, saved.handle, &buffer, 16384))
                if n > 0, let s = (try? JSONDecoder().decode(PeerState.self, from: buffer.withUnsafeBytes { Data($0.prefix(n)) }))?.cleaned() { states[p.id] = (info.state_version, s) }
            }
            if info.online, let s = states[p.id]?.state { obey(s, from: p.id, &learned) }
            if !info.online { states[p.id]?.version = 0 }
            p.state = states[p.id]?.state ?? PeerState(); p.name = p.state.name.isEmpty ? saved.name : p.state.name
            if info.peer.id != 0 { learned.peers[i].computer = hex(info.peer.id) }; if info.online { learned.peers[i].name = p.name; if !p.address.isEmpty { learned.peers[i].address = p.address } }
            if info.online { p.incoming = (0..<Int(ENA_MAX_STREAMS)).filter { ena_incoming(engine, saved.handle, Int32($0), nil) } }
            next.peers.append(p)
        }
        if learned != settings { settings = learned; onSettings(learned) }
        updateSends(engine, &next); updateReceives(engine, &next)
        let error = ena_network_error(engine); if !ena_bound(engine) { next.networkError = L("Port %d is in use by another app.", settings.port) } else if error == EHOSTUNREACH || error == EPERM, !next.peers.contains(where: \.online) { next.networkError = L("Allow EasyNetworkedAudio in Privacy & Security → Local Network.") }
        tell(engine, next)
        let busy = !captures.isEmpty || !playbacks.isEmpty
        if busy, activity == nil { activity = ProcessInfo.processInfo.beginActivity(options: [.userInitiatedAllowingIdleSystemSleep, .latencyCritical], reason: "Live audio") } else if !busy, let a = activity { ProcessInfo.processInfo.endActivity(a); activity = nil }
        if next != status { status = next; onStatus(next) }
    }

    private func updateSends(_ engine: OpaquePointer, _ next: inout Status) {
        let online = Set(next.peers.filter(\.online).map(\.id)); for id in captures.keys where !settings.sends.contains(where: { $0.id == id }) { captures.removeValue(forKey: id)?.device.stop() }
        var reader: AudioPort?
        if #unavailable(macOS 26) {
            if catalog.driver == .current, let play = SystemOutput.localPlayback(settings, online: online),
               let mic = catalog.outputs.first(where: { $0.isMic }), AVCaptureDevice.authorizationStatus(for: .audio) == .authorized {
                reader = systemOutput.update(mic: mic.object, play: play)
            } else { systemOutput.stop() }
        }
        for r in settings.sends {
            let on = r.on && !settings.paused; var s = SendStatus(); let name = "send \(r.id)", targets = settings.peers.filter { online.contains($0.id) && r.targets.contains($0.id) }.map(\.handle), port = (r.source == AudioPort.mix ? reader : nil) ?? catalog.inputs.first { $0.id == r.source }
            let key = port.map { SendKey(port: $0, left: r.left, right: r.right, mute: r.mute, mode: settings.mode) }
            if let open = captures[r.id], !on || targets.isEmpty || key == nil || open.key != key! { captures.removeValue(forKey: r.id); open.device.stop() }
            if on, !catalog.inputs.isEmpty, port == nil { s.error = L("This source is not available right now.") }
            let allowed = port?.isTap != false || AVCaptureDevice.authorizationStatus(for: .audio) == .authorized // without it a device delivers silence
            if on, !targets.isEmpty, let port, let key, allowed, captures[r.id] == nil, !blocked(name) {
                do { captures[r.id] = (key, try Capture(engine, stream: r.id, port: port, route: r, mode: settings.mode) { [weak self] in self?.lost(send: r.id) }); failures[name] = nil } catch { fail(name, error) }
            }
            if let c = captures[r.id] { var t = targets; ena_source_targets(c.device.source, &t, Int32(t.count)); s.running = true; s.rate = c.device.rate; s.slow = slow(c.key.port) } else if on, s.error == nil { s.error = failures[name]?.text }
            next.sends[r.id] = s
        }
        if let reader, !captures.values.contains(where: { $0.key.port == reader }) {
            systemOutput.fallback()
            for r in settings.sends where r.source == AudioPort.mix { failures["send \(r.id)"] = nil }
        }
    }
    /// Only macOS 15 hands the sound of other apps over late, and only where our own output cannot take its place.
    private func slow(_ port: AudioPort) -> PeerState.Slow? {
        guard #unavailable(macOS 26), port.isTap else { return nil }
        if port.id != AudioPort.mix { return .init("single") }
        return catalog.driver == .current ? systemOutput.away : .init("driver")
    }
    private func updateReceives(_ engine: OpaquePointer, _ next: inout Status) {
        var wanted = Set<String>()
        for p in next.peers where p.online {
            for stream in Set(p.incoming).union(p.state.streams.map(\.id).filter { (0..<Int(ENA_MAX_STREAMS)).contains($0) }).sorted() { // announced ones stay listed while they are silent
                let r = settings.receive(p.id, stream), on = r.on && !settings.paused; var s = ReceiveStatus(); s.peer = p.id; s.stream = stream; let id = s.id, port = catalog.outputs.first { $0.id == r.output }; guard let handle = UInt64(p.id, radix: 16) else { continue }
                if on, let port, p.incoming.contains(stream) {
                    wanted.insert(id); let key = ReceiveKey(port: port, pair: r.pair, mode: settings.mode)
                    if let open = playbacks[id], open.key != key { playbacks.removeValue(forKey: id); open.device.stop() }
                    if port.isMic, mic == nil { mic = micPumpCreate(port.object); if mic == nil { fail(id, Issue(L("Install or update Easy Network Mic in Settings."))) } }
                    if playbacks[id] == nil, !blocked(id), !port.isMic || mic != nil {
                        do { playbacks[id] = (key, try Playback(engine, peer: handle, stream: stream, port: port, pair: r.pair, mode: settings.mode, mic: port.isMic ? mic : nil) { [weak self] in self?.lost(receive: id) }); failures[id] = nil } catch { fail(id, error) }
                    }
                } else if on, port == nil, !catalog.outputs.isEmpty { s.error = L("This output is not available right now.") }
                if let open = playbacks[id] {
                    ena_sink_gain(open.device.sink, Float(r.volume)); var x = ena_sink_stats(); ena_sink_peek_stats(open.device.sink, &x); s.running = x.playing; s.rate = Int(x.rate); s.latency = x.latency_ms; s.margin = x.margin_ms; s.drift = x.drift_ppm; s.gaps = x.gaps; s.repaired = x.repaired
                } else if s.error == nil { s.error = failures[id]?.text }
                next.receives.append(s)
            }
        }
        for id in playbacks.keys where !wanted.contains(id) { playbacks.removeValue(forKey: id)?.device.stop() }
        if let m = mic { if micPumpError(m) != 0 || !playbacks.values.contains(where: { $0.key.port.isMic }) { for (id, p) in playbacks where p.key.port.isMic { p.device.stop(); playbacks[id] = nil }; micPumpDestroy(m); mic = nil } }
    }
    private func lost(send id: Int) { queue.async { [weak self] in guard let self else { return }; captures.removeValue(forKey: id)?.device.stop(); fail("send \(id)", Issue(L("The device was disconnected."))) } }
    private func lost(receive id: String) { queue.async { [weak self] in guard let self else { return }; playbacks.removeValue(forKey: id)?.device.stop(); fail(id, Issue(L("The device was disconnected."))) } }

    /// A wish moves a stream to another output. It never switches one on that is off here, and a time far ahead would block all later wishes.
    private func obey(_ s: PeerState, from peer: String, _ settings: inout Settings) {
        guard !catalog.outputs.isEmpty else { return } // the devices are not read yet
        for a in s.asks where a.at < Date().timeIntervalSince1970 + 86400 && a.at > settings.answered["\(peer):\(a.stream)"] ?? 0 {
            settings.answered["\(peer):\(a.stream)"] = a.at; guard catalog.outputs.contains(where: { $0.id == a.output }) else { continue }; var r = settings.receive(peer, a.stream); if r.output != a.output { r.output = a.output; r.pair = 0 }; settings.set(r)
        }
    }
    /// Tells every peer what it gets from here and where its own streams play.
    private func tell(_ engine: OpaquePointer, _ now: Status) {
        for (p, saved) in zip(now.peers, settings.peers) where p.online {
            var s = asks[p.id] ?? PeerState(); s.name = ThisComputer.name; s.os = "macos"; s.kind = ThisComputer.kind; s.app = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
            s.streams = settings.sends.filter { $0.on && !settings.paused && $0.targets.contains(p.id) }.compactMap { r in catalog.inputs.first { $0.id == r.source }.map { .init(id: r.id, name: $0.name, kind: $0.id == AudioPort.mix ? "system" : $0.isTap ? "app" : "input", slow: now.sends[r.id]?.slow) } }
            s.outputs = catalog.outputs.prefix(32).map { .init(id: $0.id, name: $0.name, kind: $0.isMic ? "mic" : $0.id == AudioPort.systemDefault ? "default" : "speaker") }
            for r in now.receives where r.peer == p.id { let route = settings.receive(p.id, r.stream); if settings.paused || !route.on { s.muted.append(r.stream) } else { s.playing.append(.init(stream: r.stream, output: route.output, ms: r.running ? (r.latency * 2).rounded() / 2 : 0)) } }
            let encoder = JSONEncoder(); encoder.outputFormatting = .sortedKeys; if let data = try? encoder.encode(s) { data.withUnsafeBytes { ena_set_state(engine, saved.handle, $0.bindMemory(to: CChar.self).baseAddress, Int32($0.count)) } }
        }
    }
}

private func text<T>(_ field: T) -> String { withUnsafeBytes(of: field) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) } }
private func copy<T>(_ s: String, _ field: inout T) { withUnsafeMutableBytes(of: &field) { b in b.initializeMemory(as: UInt8.self, repeating: 0); var bytes = Array(s.utf8.prefix(b.count - 1)); while String(validatingUTF8: bytes.map { CChar(bitPattern: $0) } + [0]) == nil { bytes.removeLast() }; b.copyBytes(from: bytes) } }
