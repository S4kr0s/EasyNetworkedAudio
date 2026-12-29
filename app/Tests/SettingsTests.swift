import Foundation
import Testing

@testable import AudioLink

private func folder() throws -> URL { let u = FileManager.default.temporaryDirectory.appending(path: "ena-" + UUID().uuidString); try FileManager.default.createDirectory(at: u, withIntermediateDirectories: true); return u }
private let key = Data(1...32)

@Test func version1KeepsItsPairAndBothRoutes() throws {
    let dir = try folder(); defer { try? FileManager.default.removeItem(at: dir) }
    try Data(#"{"ethernetOnly":true,"host":"old.local","preferredAddress":"192.168.1.5","key":"\#(key.base64EncodedString())"}"#.utf8).write(to: dir.appending(path: "pair.json"))
    let routes = Data(#"{"source":"usb","destination":"de.sakros.ena.mic","left":2,"right":3,"pair":0,"buffer":48,"mute":false,"resume":true,"send":true,"receive":true}"#.utf8)
    let s = Settings.fromVersion1(directory: dir, routes: routes, peerName: "Laptop"), id = try #require(s.peers.first?.id)
    #expect(s.peers.count == 1 && s.peers[0].name == "Laptop" && s.peers[0].address == "192.168.1.5")
    let send = try #require(s.sends.first); #expect(send.source == "usb" && send.left == 2 && send.right == 3 && send.on && send.targets == [id])
    #expect(s.receive(id, 0).output == AudioPort.mic && s.receive(id, 0).on && s.resume)
    // Version 1 did not start by itself unless asked to: the routes stay, but wait.
    let quiet = Settings.fromVersion1(directory: dir, routes: Data(String(decoding: routes, as: UTF8.self).replacingOccurrences(of: "\"resume\":true", with: "\"resume\":false").utf8), peerName: nil); #expect(!quiet.resume && quiet.sends[0].on)
}
@Test func nothingToTakeOverMeansFreshSettings() throws {
    let dir = try folder(); defer { try? FileManager.default.removeItem(at: dir) }
    let s = Settings.fromVersion1(directory: dir, routes: nil, peerName: nil); #expect(s.peers.isEmpty && s.sends.isEmpty && s.mode == .balanced && s.computer.count == 16)
}
@Test func settingsSurviveAWriteAndUnknownOrBrokenParts() throws {
    var s = Settings(); let peer = Peer(key: key, name: "PC"); s.peers = [peer]; s.sends = [SendRoute(id: 0, source: "system", targets: [peer.id])]; s.mode = .steady; s.paused = true
    var r = ReceiveRoute(peer: peer.id, stream: 1); r.volume = 0.5; s.set(r)
    #expect(try JSONDecoder().decode(Settings.self, from: JSONEncoder().encode(s)) == s)
    let odd = try JSONDecoder().decode(Settings.self, from: Data(#"{"mode":"warp","port":50000,"future":1,"peers":"broken","computer":""}"#.utf8))
    #expect(odd.mode == .balanced && odd.port == 50000 && odd.peers.isEmpty && UInt64(odd.computer, radix: 16) ?? 0 != 0)
}
@Test func forgettingAComputerRemovesEverythingAboutIt() {
    var s = Settings(); let a = Peer(key: key, name: "A"), b = Peer(key: Data(2...33), name: "B"); s.peers = [a, b]; s.sends = [SendRoute(id: 0, source: "system", targets: [a.id, b.id])]; s.set(ReceiveRoute(peer: a.id, stream: 0)); s.answered[a.id + ":0"] = 1
    s.forget(a.id); #expect(s.peers == [b] && s.sends[0].targets == [b.id] && s.receives.isEmpty && s.answered.isEmpty)
}
@Test func computersGetTheRightPicture() {
    #expect(ThisComputer.kind(product: "Mac mini (2024)", battery: false) == "mini"); #expect(ThisComputer.kind(product: "MacBook Pro", battery: true) == "laptop")
    #expect(ThisComputer.kind(product: "Mac Studio", battery: false) == "studio"); #expect(ThisComputer.kind(product: "iMac", battery: false) == "imac"); #expect(ThisComputer.kind(product: "Mac Pro", battery: false) == "desktop")
}
@Test func stateFromANewerOrOtherSystemIsStillReadable() throws {
    let s = try JSONDecoder().decode(PeerState.self, from: Data(#"{"name":"PC","os":"windows","new":[1],"streams":[{"id":0,"name":"Game","kind":"app"},{"id":1,"name":"All","kind":"system","slow":{"why":"app","app":"Discord","output":"Headphones"}}],"playing":7}"#.utf8))
    #expect(s.streams[0].slow == nil && s.streams[1].slow == .init("app", app: "Discord", output: "Headphones"))
    #expect(s.name == "PC" && s.os == "windows" && s.streams.count == 2 && s.playing.isEmpty && s.outputs.isEmpty)
}
@Test func stateFromAPeerIsCleaned() {
    var s = PeerState(); s.name = "A\nB" + String(repeating: "ü", count: 90); s.outputs = (0..<50).map { .init(id: "\($0 / 2)", name: "x", kind: "speaker") }; s.streams = [.init(id: 0, name: "a", kind: "app"), .init(id: 0, name: "b", kind: "app"), .init(id: 99, name: "c", kind: "app")]
    s.playing = [.init(stream: 0, output: "0", ms: 1e300), .init(stream: -1, output: "0", ms: 1)]; let c = s.cleaned()
    #expect(c.name.hasPrefix("ABü") && c.name.utf8.count <= 63 && c.outputs.count == 25 && c.streams.map(\.name) == ["a"] && c.playing.count == 1 && c.playing[0].ms == 10000)
    var l = PeerState(); let endless = String(repeating: "x", count: 300); l.streams = [.init(id: 0, name: "a", kind: "a\np" + String(repeating: "p", count: 100))]; l.outputs = [.init(id: endless, name: "o", kind: "s"), .init(id: "real", name: "o", kind: "s\n")]; l.playing = [.init(stream: 1, output: endless, ms: 1)]
    let d = l.cleaned(); #expect(d.streams[0].kind.utf8.count == 63 && d.outputs.map(\.id) == ["real"] && d.outputs[0].kind == "s" && d.playing.isEmpty)
}
