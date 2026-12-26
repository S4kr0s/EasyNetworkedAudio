import AppKit
import AudioLink
import Combine
import EasyKit
import EasyUpdater
import SwiftUI

/// Whether anything of the window can be seen. Drawing and level meters rest otherwise.
@MainActor final class WindowState: ObservableObject { @Published var visible = true }

@main @MainActor final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
    static func main() {
        Bench.runIfAsked(appNames: { var m = [String: String](); for a in NSWorkspace.shared.runningApplications { if let b = a.bundleIdentifier { m[b] = a.localizedName ?? b } }; return m })
        let app = NSApplication.shared; if Pictures.runIfAsked() { return }
        let delegate = AppDelegate(); app.delegate = delegate; withExtendedLifetime(delegate) { app.run() }
    }

    private lazy var studio = Studio(settings: Settings.load()); private lazy var updater = AppUpdater()
    private var item: NSStatusItem?, panel: FloatingPanelController?, window: NSWindow?, settingsWindow: NSWindow?, pairWindow: NSWindow?
    private let state = WindowState(); private var watching = false, observers = Set<AnyCancellable>()

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.accessory); installMenu()
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength); self.item = item
        item.button?.target = self; item.button?.action = #selector(statusClicked); item.button?.sendAction(on: [.leftMouseUp, .rightMouseUp]); drawIcon()
        studio.objectWillChange.receive(on: DispatchQueue.main).sink { [weak self] _ in self?.drawIcon() }.store(in: &observers)
        panel = FloatingPanelController { [weak self, studio] in
            let height = item.button?.window?.screen?.visibleFrame.height ?? 700
            MenuPanel(studio: studio, maxBodyHeight: max(200, min(620, height - 150)), open: { self?.showWindow() }, settings: { self?.showSettings() }, add: { self?.showWindow(adding: true) })
        }
        panel?.onSettings = { [weak self] in self?.showSettings() }; panel?.onClose = { [studio] in studio.watch(false) }
        studio.onPairingRequest = { [weak self] in guard let self else { return }; if window?.isVisible != true { showWindow() }; NSApp.requestUserAttention(.informationalRequest) }
        studio.start(); if studio.settings.peers.isEmpty || !launchedAtLogin { showWindow() }
    }
    private var launchedAtLogin: Bool { NSAppleEventManager.shared().currentAppleEvent.map { $0.eventID == kAEOpenApplication && $0.paramDescriptor(forKeyword: keyAEPropData)?.enumCodeValue == keyAELaunchedAsLogInItem } ?? false }
    func applicationDidBecomeActive(_ notification: Notification) { studio.cameBack() }
    func applicationWillTerminate(_ notification: Notification) { panel?.close(); studio.stop() }
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool { showWindow(); return false }

    private var shownIcon: (Bool, Bool)?
    private func drawIcon() { let now = (studio.live, studio.settings.paused); if let s = shownIcon, s == now { return }; shownIcon = now; item?.button?.image = MenuIcon.image(live: now.0, paused: now.1) }
    @objc private func statusClicked(_ button: NSStatusBarButton) {
        if NSApp.currentEvent?.type == .rightMouseUp {
            panel?.close(); let menu = NSMenu()
            menu.addItem(ActionItem(studio.settings.paused ? tr("Resume all sound") : tr("Pause all sound")) { [studio] in studio.settings.paused.toggle() })
            menu.addItem(ActionItem(tr("Open EasyNetworkedAudio")) { [weak self] in self?.showWindow() }); menu.addItem(ActionItem(tr("Settings…")) { [weak self] in self?.showSettings() }); menu.addItem(.separator())
            menu.addItem(withTitle: tr("Quit"), action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q"); item?.menu = menu; button.performClick(nil); item?.menu = nil; return
        }
        panel?.toggle(relativeTo: button); if panel?.isShown == true { studio.watch(true) }
    }

    // MARK: Windows. The Dock icon is there only while one of them is open.

    private func showWindow(adding: Bool = false) {
        panel?.close()
        if let window, adding { window.contentViewController = nil; window.close(); self.window = nil }
        if window == nil {
            let host = NSHostingController(rootView: Dashboard(studio: studio, window: state, openSettings: { [weak self] in self?.showSettings() }, adding: adding)); host.sizingOptions = [.preferredContentSize]; host.safeAreaRegions = []
            let w = make(host, title: "EasyNetworkedAudio"); w.styleMask.insert(.fullSizeContentView); w.titlebarAppearsTransparent = true; w.titleVisibility = .hidden; w.styleMask.insert(.miniaturizable); w.isMovableByWindowBackground = true
            w.toolbar = NSToolbar(); w.toolbarStyle = .unifiedCompact // an empty one: it puts the window's buttons on the height of the title
            w.setContentSize(host.view.fittingSize); w.center(); window = w
        }
        present(window)
    }
    private func showSettings() {
        panel?.close()
        if settingsWindow == nil { settingsWindow = make(NSHostingController(rootView: SettingsView(studio: studio, updater: updater.isAvailable ? updater : nil, add: { [weak self] in self?.showWindow(adding: true) })), title: tr("Settings")) }
        present(settingsWindow)
    }
    private func make(_ content: NSViewController, title: String) -> NSWindow { let w = NSWindow(contentViewController: content); w.title = title; w.styleMask = [.titled, .closable]; w.isReleasedWhenClosed = false; w.delegate = self; w.setContentSize(content.view.fittingSize); w.center(); return w }
    private func present(_ w: NSWindow?) { NSApp.setActivationPolicy(.regular); NSApp.activate(ignoringOtherApps: true); w?.makeKeyAndOrderFront(nil); w?.makeFirstResponder(nil); look() }
    func windowWillClose(_ notification: Notification) {
        let closing = notification.object as? NSWindow
        DispatchQueue.main.async { [self] in
            if closing === settingsWindow { settingsWindow = nil }; if closing === window { window = nil }; look()
            if window == nil, settingsWindow == nil { NSApp.setActivationPolicy(.accessory) }
        }
    }
    func windowDidChangeOcclusionState(_ notification: Notification) { look() }
    private func look() { let on = window?.isVisible == true && window?.occlusionState.contains(.visible) == true; if state.visible != on { state.visible = on }; if watching != on { watching = on; studio.watch(on) } }

    private func installMenu() {
        let menu = NSMenu(), app = NSMenu(), edit = NSMenu(title: tr("Edit")), view = NSMenu(title: tr("Window"))
        app.addItem(AboutWindow.menuItem { [studio] in About.info(studio) }); app.addItem(updater.makeMenuItem()); app.addItem(.separator())
        app.addItem(ActionItem(tr("Settings…"), key: ",") { [weak self] in self?.showSettings() }); app.addItem(.separator()); app.addItem(withTitle: tr("Quit"), action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        for (title, action, key) in [(tr("Cut"), #selector(NSText.cut(_:)), "x"), (tr("Copy"), #selector(NSText.copy(_:)), "c"), (tr("Paste"), #selector(NSText.paste(_:)), "v"), (tr("Select All"), #selector(NSText.selectAll(_:)), "a")] { edit.addItem(withTitle: title, action: action, keyEquivalent: key) }
        view.addItem(withTitle: tr("Close"), action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w"); view.addItem(withTitle: tr("Minimize"), action: #selector(NSWindow.performMiniaturize(_:)), keyEquivalent: "m")
        for sub in [app, edit, view] { let i = NSMenuItem(); i.submenu = sub; menu.addItem(i) }; NSApp.mainMenu = menu
    }
}

private final class ActionItem: NSMenuItem {
    private let run: () -> Void
    init(_ title: String, key: String = "", run: @escaping () -> Void) { self.run = run; super.init(title: title, action: #selector(fire), keyEquivalent: key); target = self }
    @available(*, unavailable) required init(coder: NSCoder) { fatalError() }
    @objc private func fire() { run() }
}

enum About {
    @MainActor static func info(_ studio: Studio) -> AboutInfo {
        AboutInfo(license: "GPL-3.0", repository: URL(string: "https://github.com/S4kr0s/EasyNetworkedAudio") ?? AboutInfo.website, support: [], diagnosticsFields: {
            [DiagnosticsField("Delay mode", studio.settings.mode.rawValue), DiagnosticsField("Computers", studio.peers.map { "\($0.state.os.isEmpty ? "?" : $0.state.os) \($0.online ? "online" : "offline")\($0.wireless ? " Wi-Fi" : "")" }.joined(separator: ", ")),
             DiagnosticsField("Sending", "\(studio.status.sends.values.filter(\.running).count) of \(studio.settings.sends.count)"), DiagnosticsField("Receiving", studio.status.receives.map { String(format: "%.1f ms, %d Hz, %d gaps", $0.latency, $0.rate, Int($0.gaps)) }.joined(separator: "; ")), DiagnosticsField("Mic driver", "\(studio.catalog.driver)")]
        })
    }
}
