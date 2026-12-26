import Foundation
import Testing

@testable import AudioLink

private final class Side: @unchecked Sendable {
    private let lock = NSLock(); private var status = Status(), settings: Settings; private(set) var hub: Hub!
    init(_ s: Settings) { settings = s; hub = Hub(settings: s, onStatus: { [weak self] v in self?.lock.withLock { self?.status = v } }, onSettings: { [weak self] v in self?.lock.withLock { self?.settings = v } }) }
    var now: Status { lock.withLock { status } }; var saved: Settings { lock.withLock { settings } }
}
private func until(_ seconds: Double = 8, _ done: () -> Bool) async -> Bool { for _ in 0..<Int(seconds * 20) { if done() { return true }; try? await Task.sleep(for: .milliseconds(50)) }; return done() }

// Two complete hubs talk over this machine's own network. No audio device is opened.
@Test func twoComputersFindEachOtherAndOneMovesTheOthersOutput() async throws {
    let key = Data((0..<32).map { _ in UInt8.random(in: 0...255) }), port = Int.random(in: 51000...58000)
    var a = Settings(), b = Settings(); a.port = port; b.port = port + 1; a.visible = false; b.visible = false
    a.peers = [Peer(key: key, name: "b", address: "127.0.0.1:\(port + 1)")]; b.peers = [Peer(key: key, name: "a", address: "127.0.0.1:\(port)")]; b.mode = .steady
    let id = a.peers[0].id, one = Side(a), two = Side(b); var c = Catalog(); c.outputs = [AudioPort(id: "default", name: "Speakers", channels: 2, rate: 48000), AudioPort(id: "hp", name: "Headphones", channels: 2, rate: 48000)]
    two.hub.apply(c); one.hub.start(); two.hub.start(); defer { one.hub.stop(); two.hub.stop() }
    #expect(await until { one.now.peers.first?.state.outputs.count == 2 && two.now.peers.first?.online == true })
    #expect(one.now.peers.first?.state.os == "macos" && one.now.peers.first?.state.name == ThisComputer.name)
    #expect(one.saved.peers[0].computer == b.computer)
    one.hub.ask(id, stream: 0, output: "hp"); #expect(await until { two.saved.receive(id, 0).output == "hp" })
    one.hub.ask(id, stream: 0, output: "not there"); try? await Task.sleep(for: .milliseconds(600)); #expect(two.saved.receive(id, 0).output == "hp")
    // Muted here since then: a wish for another stream must not repeat the old one.
    var changed = two.saved, muted = changed.receive(id, 0); muted.on = false; changed.set(muted); two.hub.apply(changed)
    one.hub.ask(id, stream: 1, output: "hp"); #expect(await until { two.saved.receive(id, 1).output == "hp" }); #expect(two.saved.receive(id, 0).on == false)
    // A new wish for the muted stream moves it, but does not switch it on.
    one.hub.ask(id, stream: 0, output: "default"); #expect(await until { two.saved.receive(id, 0).output == "default" }); #expect(two.saved.receive(id, 0).on == false)
}
@Test func twoComputersPairWithTheSameNumber() async throws {
    let port = Int.random(in: 51000...58000); var a = Settings(), b = Settings(); a.port = port; b.port = port + 1
    let one = Side(a), two = Side(b); one.hub.start(); two.hub.start(); defer { one.hub.stop(); two.hub.stop() }
    func step(_ s: Side) async -> PairingStep { await withCheckedContinuation { c in s.hub.pairing { p, _ in c.resume(returning: p) } } }
    one.hub.pair(with: "127.0.0.1:\(port + 1)"); var first = "", second = ""
    for _ in 0..<100 { if case .compare(_, let x, false) = await step(one) { first = x }; if case .compare(_, let x, true) = await step(two) { second = x }; if !first.isEmpty, !second.isEmpty { break }; try await Task.sleep(for: .milliseconds(50)) }
    #expect(first.count == 6 && first == second); one.hub.acceptPairing(); two.hub.acceptPairing()
    var keys = [Data](); for _ in 0..<100 { keys = []; for s in [one, two] { if case .done(let p) = await step(s) { keys.append(p.key) } }; if keys.count == 2 { break }; try await Task.sleep(for: .milliseconds(50)) }
    #expect(keys.count == 2 && keys.first == keys.last)
}
