import AudioLink
import EasyKit
import SwiftUI

struct Dashboard: View {
    @ObservedObject var studio: Studio; let window: WindowState, openSettings: () -> Void
    @State var adding = false
    /// The card with a breath of colour from both sides. Mixed here and not laid over it, because a second rounding shows as soft stripes. The steps in between round off the bend in the middle.
    private var glow: [Color] {
        (-8...8).map { let at = Double($0) / 8, much = ((at * at + 0.0625).squareRoot() - 0.25) / (1.0625.squareRoot() - 0.25); return T.surfaceCard.mix(with: at < 0 ? sendTint : receiveTint, by: 0.07 * much, in: .device) }
    }

    var body: some View {
        VStack(spacing: 14) {
            header
            Stage(studio: studio, moving: window.visible) { adding = true }.padding(.vertical, 16).padding(.horizontal, 18).background {
                RoundedRectangle(cornerRadius: T.radiusCard).fill(LinearGradient(colors: glow, startPoint: .leading, endPoint: .trailing)).overlay(RoundedRectangle(cornerRadius: T.radiusCard).strokeBorder(T.hairline, lineWidth: 0.5))
            }
            if !studio.settings.peers.isEmpty { HStack(alignment: .top, spacing: 14) { sending; receiving }.fixedSize(horizontal: false, vertical: true) }
            if !studio.settings.peers.isEmpty { footer }
            if let text = studio.trouble ?? studio.status.networkError { Problem(text: text).frame(maxWidth: .infinity, alignment: .leading) }
        }.padding(.horizontal, 20).padding(.top, 4).padding(.bottom, 16).frame(width: 760).foregroundStyle(T.ink).background(T.surfaceWindow)
            .sheet(isPresented: Binding(get: { adding || incoming }, set: { if !$0 { adding = false; studio.cancelPairing() } })) { AddComputer(studio: studio) { adding = false } }
    }
    private var incoming: Bool { switch studio.pairing { case .compare(_, _, true), .waiting, .done: true; default: false } }

    private var header: some View {
        HStack(spacing: 8) {
            Text("EasyNetworkedAudio").font(.system(size: 17, weight: .bold)).padding(.leading, 66) // beside the window's own buttons
            Spacer(); StateChip(studio: studio)
            tool(studio.settings.paused ? "play.fill" : "pause.fill", studio.settings.paused ? tr("Resume all sound") : tr("Pause all sound")) { studio.settings.paused.toggle() }.disabled(studio.settings.peers.isEmpty)
            tool("plus", tr("Add a computer")) { adding = true }
            tool("gearshape", tr("Settings")) { openSettings() }
        }.frame(height: 30)
    }
    private func tool(_ symbol: String, _ help: String, action: @escaping () -> Void) -> some View { ToolButton(symbol: symbol, help: help, action: action) }

    private var sending: some View {
        DashboardCard(tr("Send"), systemImage: "arrow.up.right", color: sendTint) {
            VStack(alignment: .leading, spacing: 12) {
                if studio.settings.sends.isEmpty { hint("Choose what the other computers should hear: everything, one app or an input.") }
                ForEach(studio.settings.sends) { r in SendRow(studio: studio, route: r); if r.id != studio.settings.sends.last?.id { Hairline() } }
            }.padding(.top, 4).frame(maxHeight: .infinity, alignment: .top)
        } trailing: {
            Menu { SourceMenu(studio: studio, current: nil) { studio.addSource($0) } } label: { Label("Add source", systemImage: "plus").font(T.label).foregroundStyle(T.accentText).contentShape(Rectangle()) }.menuStyle(.button).buttonStyle(.plain).menuIndicator(.hidden).disabled(studio.settings.freeStream == nil)
        }
    }
    private var receiving: some View {
        DashboardCard(tr("Receive"), systemImage: "arrow.down.left", color: receiveTint) {
            VStack(alignment: .leading, spacing: 12) {
                let list = studio.status.receives
                if list.isEmpty { hint(studio.peers.contains(where: \.online) ? "Nothing arrives right now. Start sending on another computer and it appears here." : "None of your computers is reachable. Open EasyNetworkedAudio there.") }
                ForEach(list) { r in ReceiveRow(studio: studio, stream: r); if r.id != list.last?.id { Hairline() } }
            }.padding(.top, 4).frame(maxHeight: .infinity, alignment: .top)
        }
    }
    private func hint(_ text: LocalizedStringKey) -> some View { Text(text).font(T.body).foregroundStyle(T.inkSecondary).fixedSize(horizontal: false, vertical: true).frame(maxWidth: .infinity, minHeight: 58, alignment: .topLeading) }

    private var footer: some View {
        HStack(spacing: 10) {
            Text("Delay").font(T.label).foregroundStyle(T.inkSecondary); ModePicker(studio: studio).frame(width: 236)
            Text(ModePicker.hint(studio.settings.mode)).font(T.label).foregroundStyle(T.inkSecondary).lineLimit(1); Spacer(minLength: 4)
            let gaps = studio.status.receives.reduce(0) { $0 + $1.gaps }
            if gaps > 0 { Text(gaps == 1 ? tr("1 gap") : tr("%d gaps", Int(gaps))).font(T.label).monospacedDigit().foregroundStyle(T.inkSecondary).help(tr("Short dropouts since the sound started. If they add up, choose Balanced or Steady.")) }
        }
    }
}

struct StateChip: View {
    @ObservedObject var studio: Studio
    var body: some View {
        if studio.settings.peers.isEmpty { StatusChip(tr("Not set up")) }
        else if studio.settings.paused { StatusChip(tr("Paused"), state: .warning) }
        else if studio.live { StatusChip(tr("Live"), state: .live) }
        else { StatusChip(studio.peers.contains(where: \.online) ? tr("Connected") : tr("Waiting")) }
    }
}

struct ToolButton: View {
    let symbol, help: String, action: () -> Void
    @State private var hovered = false; @Environment(\.isEnabled) private var enabled
    var body: some View { Button(action: action) { Image(systemName: symbol).font(.system(size: 13, weight: .medium)).foregroundStyle(enabled ? T.ink : T.inkDisabled).frame(width: 28, height: 26).background(hovered && enabled ? T.surfaceTileHover : .clear, in: RoundedRectangle(cornerRadius: T.radiusSm)).contentShape(Rectangle()) }.buttonStyle(.plain).onHover { hovered = $0 }.help(help).accessibilityLabel(help) }
}

/// Find a computer, compare six digits on both screens, done.
struct AddComputer: View {
    @ObservedObject var studio: Studio; let close: () -> Void
    @State private var address = ""
    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            switch studio.pairing {
            case .compare(let name, let code, _): compare(name, code, waiting: false)
            case .waiting(let name, let code): compare(name, code, waiting: true)
            case .calling: wait
            case .failed: message("wifi.exclamationmark", tr("That did not work"), tr("The other computer refused, or it did not answer. Open EasyNetworkedAudio there and try again.")); buttons { Button("Try again") { studio.cancelPairing() }.keyboardShortcut(.defaultAction) }
            case .done(let p): message("checkmark.circle.fill", tr("%@ is connected", p.name), tr("Both computers remember each other. The sound between them is encrypted."), tint: T.live); buttons(cancel: false) { Button("Done") { studio.cancelPairing(); close() }.keyboardShortcut(.defaultAction) }
            case .idle: find
            }
        }.padding(22).frame(width: 420).background(T.surfaceWindow).foregroundStyle(T.ink)
    }
    @ViewBuilder private var find: some View {
        VStack(alignment: .leading, spacing: 4) { Text("Add a computer").font(T.metricHero); Text("Open EasyNetworkedAudio on the other Mac or Windows PC. Both must be in the same network.").font(T.body).foregroundStyle(T.inkSecondary).fixedSize(horizontal: false, vertical: true) }
        VStack(spacing: 0) {
            let list = studio.nearby.filter { !$0.name.isEmpty && !$0.paired }
            if list.isEmpty { HStack(spacing: 8) { ProgressView().controlSize(.small); Text("Looking for computers…").font(T.body).foregroundStyle(T.inkSecondary) }.frame(maxWidth: .infinity, minHeight: 64) }
            ForEach(list) { n in
                HStack(spacing: 10) { Image(systemName: "desktopcomputer").foregroundStyle(T.inkSecondary).frame(width: 22); VStack(alignment: .leading, spacing: 1) { Text(n.name).font(T.headline); Text(n.address).font(T.label).foregroundStyle(T.inkSecondary) }; Spacer(); Button("Connect") { studio.pair(with: n.address) } }.padding(.horizontal, 12).frame(height: 48)
                if n.id != list.last?.id { Hairline().padding(.leading, 44) }
            }
        }.background(T.surfaceCard, in: RoundedRectangle(cornerRadius: T.radiusMd)).overlay(RoundedRectangle(cornerRadius: T.radiusMd).strokeBorder(T.hairline, lineWidth: 0.5))
        HStack { TextField("Not in the list? Enter its address", text: $address).textFieldStyle(.roundedBorder).onSubmit(call); Button("Connect", action: call).disabled(address.trimmingCharacters(in: .whitespaces).isEmpty) }
        buttons { EmptyView() }
    }
    private func call() { let a = address.trimmingCharacters(in: .whitespaces); if !a.isEmpty { studio.pair(with: a) } }
    @ViewBuilder private var wait: some View { HStack(spacing: 12) { ProgressView().controlSize(.small); Text("Calling the other computer…").font(T.headline) }.frame(maxWidth: .infinity, minHeight: 110); buttons { EmptyView() } }
    @ViewBuilder private func compare(_ name: String, _ code: String, waiting: Bool) -> some View {
        VStack(alignment: .leading, spacing: 4) { Text(tr("Connect to %@?", name)).font(T.metricHero).fixedSize(horizontal: false, vertical: true); Text("Only continue if both screens show the same number.").font(T.body).foregroundStyle(T.inkSecondary) }
        Text(code.prefix(3) + "\u{2009}\u{2009}" + code.dropFirst(3)).font(.system(size: 44, weight: .semibold, design: .rounded)).monospacedDigit().tracking(5).frame(maxWidth: .infinity, minHeight: 92).background(T.surfaceCard, in: RoundedRectangle(cornerRadius: T.radiusMd)).overlay(RoundedRectangle(cornerRadius: T.radiusMd).strokeBorder(T.hairline, lineWidth: 0.5)).accessibilityLabel(code.map(String.init).joined(separator: " "))
        if waiting { HStack(spacing: 8) { ProgressView().controlSize(.small); Text(tr("Now confirm on %@.", name)).font(T.body).foregroundStyle(T.inkSecondary) } }
        buttons { if !waiting { Button("The numbers match") { studio.acceptPairing() }.keyboardShortcut(.defaultAction) } }
    }
    private func message(_ symbol: String, _ title: String, _ text: String, tint: Color = T.warn) -> some View { VStack(spacing: 8) { Image(systemName: symbol).font(.system(size: 34)).foregroundStyle(tint); Text(title).font(T.metricHero).multilineTextAlignment(.center); Text(text).font(T.body).foregroundStyle(T.inkSecondary).multilineTextAlignment(.center).fixedSize(horizontal: false, vertical: true) }.frame(maxWidth: .infinity).padding(.vertical, 8) }
    private func buttons<C: View>(cancel: Bool = true, @ViewBuilder _ content: () -> C) -> some View { HStack { Spacer(); if cancel { Button("Cancel") { studio.cancelPairing(); close() }.keyboardShortcut(.cancelAction) }; content() } }
}
