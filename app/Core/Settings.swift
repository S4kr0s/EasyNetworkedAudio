import IOKit
import Engine
import Foundation
import SystemConfiguration

public struct Issue: LocalizedError, Equatable { public let errorDescription: String?; public init(_ detail: String) { errorDescription = detail } }

/// How low the delay may go. The same names are used on Windows and in settings.json.
public enum Mode: String, Codable, CaseIterable, Sendable {
    case fastest, balanced, steady
    var engine: ena_mode { switch self { case .fastest: ENA_FASTEST; case .balanced: ENA_BALANCED; case .steady: ENA_STEADY } }
}

/// A paired computer. `key` is the shared secret: it stays in settings.json, which only this user can read.
public struct Peer: Codable, Identifiable, Equatable, Sendable {
    public var key: Data, computer: String = "", name: String, address: String = ""
    public var id: String { hex(handle) }
    var handle: UInt64 { key.withUnsafeBytes { ena_peer_handle($0.bindMemory(to: UInt8.self).baseAddress) } }
    public init(key: Data, computer: String = "", name: String, address: String = "") { self.key = key; self.computer = computer; self.name = name; self.address = address }
}

/// One source on this computer and the computers it goes to.
public struct SendRoute: Codable, Identifiable, Equatable, Sendable {
    public var id: Int, source: String, left = 0, right = 1, mute = false, targets = [String](), on = true
    public init(id: Int, source: String, targets: [String] = [], on: Bool = true) { self.id = id; self.source = source; self.targets = targets; self.on = on }
}

/// Where a stream from another computer plays here.
public struct ReceiveRoute: Codable, Equatable, Sendable {
    public var peer: String, stream: Int, output = AudioPort.systemDefault, pair = 0, volume = 1.0, on = true
    public init(peer: String, stream: Int) { self.peer = peer; self.stream = stream }
}

public struct Settings: Codable, Equatable, Sendable {
    public var computer = hex(randomID()), mode = Mode.balanced, visible = true, resume = true, paused = false, port = Int(ENA_PORT)
    public var peers = [Peer](), sends = [SendRoute](), receives = [ReceiveRoute]()
    /// When the newest wish that was granted was made, by "peer:stream". See PeerState.Ask.
    public var answered = [String: Double]()
    public init() {}

    public func receive(_ peer: String, _ stream: Int) -> ReceiveRoute { receives.first { $0.peer == peer && $0.stream == stream } ?? ReceiveRoute(peer: peer, stream: stream) }
    public mutating func set(_ r: ReceiveRoute) { receives.removeAll { $0.peer == r.peer && $0.stream == r.stream }; receives.append(r) }
    public mutating func forget(_ peer: String) {
        peers.removeAll { $0.id == peer }; receives.removeAll { $0.peer == peer }; answered = answered.filter { !$0.key.hasPrefix(peer) }
        for i in sends.indices { sends[i].targets.removeAll { $0 == peer } }
    }
    public var freeStream: Int? { (0..<Int(ENA_MAX_STREAMS)).first { n in !sends.contains { $0.id == n } } }

    // Tolerates files from other versions: what is missing or unreadable keeps its default.
    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        func read<T: Decodable>(_ key: CodingKeys, _ into: inout T) { if let v = try? c.decode(T.self, forKey: key) { into = v } }
        read(.computer, &computer); read(.mode, &mode); read(.visible, &visible); read(.resume, &resume); read(.paused, &paused); read(.port, &port)
        read(.peers, &peers); read(.sends, &sends); read(.receives, &receives); read(.answered, &answered)
        peers.removeAll { $0.key.count != 32 }; sends.removeAll { !(0..<Int(ENA_MAX_STREAMS)).contains($0.id) }; if UInt64(computer, radix: 16) ?? 0 == 0 { computer = hex(randomID()) }
    }

    /// `--profile name` keeps a second instance (tests, screenshots) away from the real settings.
    public static let profile: String? = { let a = CommandLine.arguments; return a.firstIndex(of: "--profile").flatMap { a.indices.contains($0 + 1) ? a[$0 + 1] : nil } }()
    public static var directory: URL { FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Application Support/EasyNetworkedAudio" + (profile.map { "-" + $0 } ?? "")) }
    static var file: URL { directory.appendingPathComponent("settings.json") }

    public static func load() -> Settings {
        if let data = try? Data(contentsOf: file), let saved = try? JSONDecoder().decode(Settings.self, from: data) { return saved }
        return profile == nil ? fromVersion1(directory: directory, routes: UserDefaults.standard.data(forKey: "routes"), peerName: UserDefaults.standard.string(forKey: "peerName")) : Settings()
    }
    public func save() throws {
        let fm = FileManager.default, temporary = Self.directory.appendingPathComponent(UUID().uuidString), encoder = JSONEncoder(); encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        try fm.createDirectory(at: Self.directory, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700]); chmod(Self.directory.path, 0o700); chmod(Self.directory.appendingPathComponent("pair.json").path, 0o600); defer { try? fm.removeItem(at: temporary) }
        guard fm.createFile(atPath: temporary.path, contents: try encoder.encode(self), attributes: [.posixPermissions: 0o600]), rename(temporary.path, Self.file.path) == 0 else { throw Issue(L("Your settings could not be saved.")) }
    }

    /// Version 1 knew exactly one peer (pair.json) and one route each way (user defaults).
    static func fromVersion1(directory: URL, routes: Data?, peerName: String?) -> Settings {
        struct Pair: Decodable { var host: String, key: Data, preferredAddress: String? }
        struct Routes: Decodable { var source: String, destination: String, left: Int, right: Int, pair: Int, mute: Bool, send: Bool, receive: Bool, resume: Bool }
        var s = Settings()
        guard let data = try? Data(contentsOf: directory.appendingPathComponent("pair.json")), let old = try? JSONDecoder().decode(Pair.self, from: data), old.key.count == 32 else { return s }
        let peer = Peer(key: old.key, name: peerName ?? L("Paired computer"), address: old.preferredAddress ?? old.host); s.peers = [peer]
        if let routes, let r = try? JSONDecoder().decode(Routes.self, from: routes) {
            var send = SendRoute(id: 0, source: r.source, targets: [peer.id], on: r.send); send.left = r.left; send.right = r.right; send.mute = r.mute; s.sends = [send]
            var receive = ReceiveRoute(peer: peer.id, stream: 0); receive.output = r.destination.isEmpty || r.destination == AudioPort.legacyFeed ? AudioPort.systemDefault : r.destination; receive.pair = r.pair; receive.on = r.receive; s.receives = [receive]; s.resume = r.resume
        }
        return s
    }
}

func hex(_ v: UInt64) -> String { String(format: "%016llx", v) }
func randomID() -> UInt64 { var v: UInt64 = 0; while v == 0 { ena_random(&v, 8) }; return v }
/// Core's few user-visible texts live in the app's own string table.
func L(_ key: String) -> String { NSLocalizedString(key, bundle: .main, comment: "") }
func L(_ key: String, _ arguments: CVarArg...) -> String { String(format: L(key), arguments: arguments) }

public enum ThisComputer {
    public static var name: String { demoName ?? (SCDynamicStoreCopyComputerName(nil, nil) as String?) ?? "Mac" }
    nonisolated(unsafe) public static var demoName: String?
    public static let kind: String = {
        // Current model numbers ("Mac16,11") say nothing, the product name does: "Mac mini (2024)".
        let entry = IORegistryEntryFromPath(kIOMainPortDefault, "IODeviceTree:/product"); defer { if entry != 0 { IOObjectRelease(entry) } }
        let data = entry == 0 ? nil : IORegistryEntryCreateCFProperty(entry, "product-name" as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? Data
        return kind(product: data.map { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) } ?? name, battery: hasBattery)
    }()
    static func kind(product: String, battery: Bool) -> String {
        let p = product.lowercased(); if battery || p.contains("macbook") { return "laptop" }
        for kind in ["mini", "studio", "imac"] where p.contains(kind) { return kind }
        return "desktop"
    }
    private static var hasBattery: Bool {
        let s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery")); guard s != 0 else { return false }; defer { IOObjectRelease(s) }
        return IORegistryEntryCreateCFProperty(s, "BatteryInstalled" as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? Bool ?? false
    }
}
