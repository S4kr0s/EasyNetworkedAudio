import AppKit
import AudioLink
import EasyKit
import SwiftUI

/// `--pictures <folder>` draws the windows with made-up computers into PNG files, without showing anything on a screen.
/// Controls lose their colour in a window that is not active, and these windows never are.
private final class ActiveWindow: NSWindow { override var isKeyWindow: Bool { true }; override var isMainWindow: Bool { true }; @objc(hasKeyAppearance) var keyLook: Bool { true }; @objc(_hasActiveAppearance) var activeLook: Bool { true }; @objc(_hasActiveControls) var activeControls: Bool { true } }

@MainActor enum Pictures {
    static func runIfAsked() -> Bool {
        let a = CommandLine.arguments; guard let i = a.firstIndex(of: "--pictures"), i + 1 < a.count else { return false }
        let folder = URL(filePath: a[i + 1]); try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true); NSApp.setActivationPolicy(.prohibited)
        let state = WindowState(); ThisComputer.demoName = "Mac mini"
        for dark in [true, false] {
            let look = dark ? "dark" : "light"
            func window(_ name: String, _ s: Studio) { save(Dashboard(studio: s, window: state, openSettings: {}), dark, folder, "\(name)-\(look)") }
            func panel(_ name: String, _ s: Studio) { save(MenuPanel(studio: s, maxBodyHeight: 620, open: {}, settings: {}, add: {}).background(T.surfacePanel).clipShape(RoundedRectangle(cornerRadius: T.radiusPanel, style: .continuous)).padding(14).background(LinearGradient(colors: [.teal, .indigo], startPoint: .topLeading, endPoint: .bottomTrailing)), dark, folder, "\(name)-\(look)") }
            window("window-two", demo(1)); window("window-many", demo(3)); window("window-idle", demo(1, live: false)); window("window-empty", demo(0)); panel("panel-two", demo(1)); panel("panel-many", demo(3)); panel("panel-empty", demo(0))
            save(AddComputer(studio: demo(0, nearby: true)) {}, dark, folder, "add-\(look)"); save(AddComputer(studio: demo(0, pairing: .compare(name: "Studio PC", code: "493817", incoming: true))) {}, dark, folder, "code-\(look)")
            save(SettingsView(studio: demo(2), updater: nil, add: {}), dark, folder, "settings-\(look)")
        }
        let icons = HStack(spacing: 24) { ForEach(0..<3) { n in Image(nsImage: MenuIcon.image(live: n == 1, paused: n == 2)).renderingMode(.template) } }.padding(20).scaleEffect(1); save(icons.foregroundStyle(.primary).background(T.surfaceWindow), true, folder, "icons")
        return true
    }

    private static func save<V: View>(_ view: V, _ dark: Bool, _ folder: URL, _ name: String) {
        let host = NSHostingView(rootView: view.environment(\.colorScheme, dark ? .dark : .light)); host.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
        let w = ActiveWindow(contentRect: NSRect(x: -20000, y: -20000, width: 100, height: 100), styleMask: [.borderless], backing: .buffered, defer: false); w.appearance = host.appearance; w.contentView = host
        for _ in 0..<3 { w.setContentSize(host.fittingSize); host.layoutSubtreeIfNeeded(); RunLoop.main.run(until: Date() + 0.05) }
        let size = host.bounds.size; guard size.width > 1, let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(size.width * 2), pixelsHigh: Int(size.height * 2), bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) else { return }
        rep.size = size; host.cacheDisplay(in: host.bounds, to: rep); try? rep.representation(using: .png, properties: [:])?.write(to: folder.appending(path: name + ".png"))
    }

    private static func demo(_ count: Int, live: Bool = true, pairing: PairingStep = .idle, nearby: Bool = false) -> Studio {
        var s = Settings(), now = Status(), c = Catalog(); c.driver = .current; s.computer = "00000000000000aa"
        c.inputs = [AudioPort(id: "system", name: tr("System audio"), channels: 2, rate: 48000), AudioPort(id: "app:com.apple.Music", name: "Music", channels: 2, rate: 48000), AudioPort(id: "app:com.apple.Safari", name: "Safari", channels: 2, rate: 48000), AudioPort(id: "usb", name: "USB Microphone", channels: 2, rate: 48000)]
        c.outputs = [AudioPort(id: "default", name: "MacBook Speakers", channels: 2, rate: 48000), AudioPort(id: AudioPort.mic, name: "Easy Network Mic", channels: 2, rate: 48000)]
        let all: [(String, String, String, Bool, Double)] = [("MacBook Pro", "laptop", "macos", false, 3.6), ("Studio PC", "desktop", "windows", false, 6.8), ("Living Room", "mini", "macos", true, 14.2)]
        for (n, x) in all.prefix(count).enumerated() {
            let peer = Peer(key: Data((0..<32).map { UInt8($0 + n) }), computer: "", name: x.0, address: "192.168.1.\(20 + n)"); s.peers.append(peer)
            var p = PeerStatus(); p.id = peer.id; p.name = x.0; p.address = peer.address; p.online = true; p.wireless = x.3; p.roundTrip = 0.6; p.state.kind = x.1; p.state.os = x.2; p.state.name = x.0
            p.state.outputs = [.init(id: "default", name: "Speakers", kind: "default"), .init(id: "hp", name: "Headphones", kind: "speaker")]; p.state.streams = [.init(id: 0, name: n == 0 ? "USB Microphone" : "Spotify", kind: n == 0 ? "input" : "app", slow: n == 1 ? .init("app", app: "Discord", output: "Headphones (Oculus)") : nil)]
            if live { p.state.playing = [.init(stream: 0, output: "default", ms: x.4), .init(stream: 1, output: "hp", ms: x.4)] }; p.incoming = n < 2 && live ? [0] : []; now.peers.append(p)
            if n < 2, live { var r = ReceiveStatus(); r.peer = p.id; r.running = true; r.latency = x.4 - 0.2; r.rate = 48000; now.receives.append(r); if n == 0 { var route = ReceiveRoute(peer: p.id, stream: 0); route.output = AudioPort.mic; s.set(route) } }
        }
        if count > 0 { s.sends = [SendRoute(id: 0, source: "system", targets: s.peers.map(\.id), on: live)]; var x = SendStatus(); x.running = live; x.rate = 48000; x.slow = count > 1 ? .init("app", app: "Discord", output: "USB Headset") : nil; now.sends[0] = x }
        if count > 2 { s.sends.append(SendRoute(id: 1, source: "app:com.apple.Music", targets: [s.peers[1].id])); var x = SendStatus(); x.running = true; now.sends[1] = x }
        let list = nearby ? [Nearby(id: "1", name: "MacBook Pro", address: "192.168.1.20", paired: false), Nearby(id: "2", name: "Studio PC", address: "192.168.1.21", paired: false)] : []
        let studio = Studio(demo: s, status: now, catalog: c, pairing: pairing, nearby: list); studio.waves.demo = 3.37; return studio
    }
}
