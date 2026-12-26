import AudioLink
import EasyKit
import SwiftUI

/// The menu bar panel: the same picture and the same rows as the window, in small.
struct MenuPanel: View {
    @ObservedObject var studio: Studio; let maxBodyHeight: CGFloat, open, settings, add: () -> Void
    var body: some View {
        Panel("EasyNetworkedAudio", open: open, settings: settings, quit: { NSApp.terminate(nil) }, hostBacked: true, maxBodyHeight: maxBodyHeight) {
            HStack(spacing: 4) { StateChip(studio: studio); if !studio.settings.peers.isEmpty { ToolButton(symbol: studio.settings.paused ? "play.fill" : "pause.fill", help: studio.settings.paused ? tr("Resume all sound") : tr("Pause all sound")) { studio.settings.paused.toggle() } } }
        } content: {
            well { Stage(studio: studio, compact: true, add: add) }
            if !studio.settings.peers.isEmpty {
                if !studio.settings.sends.isEmpty { section("Send"); well { ForEach(studio.settings.sends) { r in SendRow(studio: studio, route: r, compact: true); if r.id != studio.settings.sends.last?.id { Hairline() } } } }
                if !studio.status.receives.isEmpty { section("Receive"); well { ForEach(studio.status.receives) { r in ReceiveRow(studio: studio, stream: r, compact: true); if r.id != studio.status.receives.last?.id { Hairline() } } } }
                HStack { Text("Delay").font(T.label).foregroundStyle(T.inkSecondary); Spacer(); ModePicker(studio: studio).frame(width: 220) }.padding(.vertical, 2)
            }
            if let text = studio.trouble ?? studio.status.networkError { Problem(text: text) }
        }
    }
    private func section(_ title: LocalizedStringKey) -> some View { Text(title).font(T.sectionLabel).foregroundStyle(T.inkSecondary).padding(.leading, 2).padding(.top, 2) }
    private func well<C: View>(@ViewBuilder _ content: () -> C) -> some View { VStack(alignment: .leading, spacing: 9, content: content).padding(10).frame(maxWidth: .infinity, alignment: .leading).background(T.surfaceTile, in: RoundedRectangle(cornerRadius: T.radiusMd)).overlay(RoundedRectangle(cornerRadius: T.radiusMd).strokeBorder(T.hairline, lineWidth: 0.5)) }
}

/// Three bars, with an arrow while sound runs. Drawn here because no system symbol says "sound to another computer".
enum MenuIcon {
    static func image(live: Bool, paused: Bool) -> NSImage {
        let image = NSImage(size: NSSize(width: 20, height: 16), flipped: false) { _ in
            NSColor.black.withAlphaComponent(paused ? 0.45 : 1).set()
            for (x, h) in [(2.0, 5.0), (5.4, 11.0), (8.8, 7.0)] { NSBezierPath(roundedRect: NSRect(x: x, y: 8 - h / 2, width: 1.9, height: h), xRadius: 0.95, yRadius: 0.95).fill() }
            let p = NSBezierPath(); p.lineWidth = 1.6; p.lineCapStyle = .round; p.lineJoinStyle = .round
            if live { p.move(to: NSPoint(x: 12.8, y: 8)); p.line(to: NSPoint(x: 18.2, y: 8)); p.move(to: NSPoint(x: 15.8, y: 10.6)); p.line(to: NSPoint(x: 18.4, y: 8)); p.line(to: NSPoint(x: 15.8, y: 5.4)); p.stroke() }
            else if paused { p.move(to: NSPoint(x: 14.2, y: 5.4)); p.line(to: NSPoint(x: 14.2, y: 10.6)); p.move(to: NSPoint(x: 17.4, y: 5.4)); p.line(to: NSPoint(x: 17.4, y: 10.6)); p.stroke() }
            else { NSBezierPath(ovalIn: NSRect(x: 14, y: 6.4, width: 3.2, height: 3.2)).fill() }
            return true
        }
        image.isTemplate = true; image.accessibilityDescription = "EasyNetworkedAudio"; return image
    }
}
