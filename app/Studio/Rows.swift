import AudioLink
import EasyKit
import SwiftUI

func symbol(source p: AudioPort?) -> String { guard let p else { return "questionmark.circle" }; return p.id == AudioPort.mix ? "macwindow.on.rectangle" : p.isTap ? "music.note" : p.name.localizedCaseInsensitiveContains("BlackHole") || p.name.localizedCaseInsensitiveContains("virtual") ? "arrow.triangle.branch" : "mic" }
func symbol(stream kind: String) -> String { switch kind { case "app": "music.note"; case "input": "mic"; default: "macwindow.on.rectangle" } }
func symbol(output id: String, kind: String = "") -> String { id == AudioPort.mic || kind == "mic" ? "mic.fill" : "speaker.wave.2" }

/// The app's own icon when the source is an app.
struct SourceIcon: View {
    let id: String, port: AudioPort?, tint: Color; var size: CGFloat = 26
    var body: some View {
        ZStack {
            if id.hasPrefix("app:"), let url = NSWorkspace.shared.urlForApplication(withBundleIdentifier: String(id.dropFirst(4))) { Image(nsImage: NSWorkspace.shared.icon(forFile: url.path)).resizable().frame(width: size, height: size) }
            else { RoundedRectangle(cornerRadius: size * 0.27).fill(tint.opacity(0.16)); Image(systemName: symbol(source: port)).font(.system(size: size * 0.46, weight: .medium)).foregroundStyle(tint) }
        }.frame(width: size, height: size).accessibilityHidden(true)
    }
}

/// A quiet text button that opens a menu: the value itself, with a small chevron.
struct Choice<Content: View>: View {
    let title: String; var icon: String?, font = T.body, ink = T.ink; @ViewBuilder let content: () -> Content
    @State private var hovered = false
    var body: some View {
        Menu { content() } label: {
            HStack(spacing: 5) { if let icon { Image(systemName: icon).font(T.label).foregroundStyle(T.inkSecondary) }; Text(title).font(font).foregroundStyle(ink).lineLimit(1).truncationMode(.middle); Image(systemName: "chevron.up.chevron.down").font(.system(size: 8, weight: .semibold)).foregroundStyle(T.inkSecondary) }
                .padding(.horizontal, 7).frame(height: 22).background(hovered ? T.surfaceTileHover : T.surfaceTile, in: RoundedRectangle(cornerRadius: T.radiusSm)).contentShape(Rectangle())
        }.menuStyle(.button).buttonStyle(.plain).menuIndicator(.hidden).onHover { hovered = $0 }
    }
}

struct SourceMenu: View {
    @ObservedObject var studio: Studio; let current: String?, choose: (String) -> Void
    var body: some View {
        item(studio.port(AudioPort.mix)); let all = studio.catalog.inputs
        Section("Apps with sound") { ForEach(all.filter { $0.bundleID != nil }) { item($0) } }
        Section("Inputs") { ForEach(all.filter { !$0.isTap }) { item($0) } }
    }
    @ViewBuilder private func item(_ p: AudioPort?) -> some View { if let p { Toggle(isOn: Binding(get: { p.id == current }, set: { _ in choose(p.id) })) { Label(p.name, systemImage: symbol(source: p)) } } }
}

/// One source on this computer: what it is, where it goes, and whether it is on.
struct SendRow: View {
    @ObservedObject var studio: Studio; let route: SendRoute; var compact = false
    private var port: AudioPort? { studio.port(route.source) }
    private var name: String { port?.name ?? studio.status.sends[route.id].flatMap { _ in route.source.hasPrefix("app:") ? String(route.source.dropFirst(4)).components(separatedBy: ".").last : nil } ?? tr("Missing source") }
    var body: some View {
        VStack(alignment: .leading, spacing: compact ? 6 : 9) {
            HStack(spacing: 9) {
                SourceIcon(id: route.source, port: port, tint: sendTint, size: compact ? 22 : 26)
                Choice(title: name, font: T.headline) { SourceMenu(studio: studio, current: route.source) { studio.choose(source: $0, for: route.id) } }
                Spacer(minLength: 4)
                if !compact { options }
                Toggle(name, isOn: Binding(get: { route.on }, set: { v in studio.edit(route.id) { $0.on = v } })).toggleStyle(.switch).labelsHidden().controlSize(.mini).tint(sendTint).help(route.on ? tr("Stop sending") : tr("Start sending"))
            }
            VStack(spacing: 3) { ForEach(studio.peers) { target($0) } }.padding(.leading, compact ? 31 : 35)
            if studio.status.sends[route.id]?.running == true { LevelLine(waves: studio.waves, id: "send \(route.id)").padding(.leading, compact ? 31 : 35) }
            if let text = Studio.slower(studio.status.sends[route.id]?.slow) { Slower(text: text).padding(.leading, compact ? 31 : 35) }
            if let text = studio.problem(route) { Problem(text: text).padding(.leading, compact ? 31 : 35) }
        }
    }
    private func target(_ p: PeerStatus) -> some View {
        let on = route.targets.contains(p.id), playing = p.state.playing.first { $0.stream == route.id }, output = playing.flatMap { x in p.state.outputs.first { $0.id == x.output } }
        return HStack(spacing: 7) {
            Button { studio.edit(route.id) { if on { $0.targets.removeAll { $0 == p.id } } else { $0.targets.append(p.id) } } } label: {
                HStack(spacing: 7) { Image(systemName: on ? "checkmark.circle.fill" : "circle").foregroundStyle(on ? (p.online ? sendTint : T.inkSecondary) : T.inkDisabled); Text(p.name).foregroundStyle(on ? T.ink : T.inkSecondary).lineLimit(1).truncationMode(.middle) }.contentShape(Rectangle())
            }.buttonStyle(.plain).help(on ? tr("Stop sending to %@", p.name) : tr("Send to %@ too", p.name)).accessibilityAddTraits(on ? .isSelected : [])
            Spacer(minLength: 6)
            if on, p.online, !p.state.outputs.isEmpty, route.on {
                if p.state.muted.contains(route.id) { Text("Off there").foregroundStyle(T.inkSecondary) }
                else {
                    Choice(title: output.map { $0.name } ?? tr("Choose output"), icon: symbol(output: output?.id ?? "", kind: output?.kind ?? ""), font: T.label, ink: T.inkSecondary) {
                        Section("Play on, at \(p.name)") { ForEach(p.state.outputs) { o in Toggle(o.kind == "default" ? tr("Default output (%@)", o.name) : o.name, isOn: Binding(get: { o.id == playing?.output }, set: { _ in studio.play(route.id, on: o.id, at: p.id) })) } }
                    }.frame(maxWidth: compact ? 130 : 170, alignment: .trailing)
                }
            } else if on, !p.online { Text("Not reachable").foregroundStyle(T.inkSecondary) }
        }.font(T.label).frame(height: 22)
    }
    private var options: some View {
        Menu {
            if let p = port, p.isTap { Toggle("Also play on this computer", isOn: Binding(get: { !route.mute }, set: { v in studio.edit(route.id) { $0.mute = !v } })) }
            else if let p = port, p.channels > 1 {
                Picker("Left channel", selection: Binding(get: { route.left }, set: { v in studio.edit(route.id) { $0.left = v } })) { ForEach(0..<p.channels, id: \.self) { Text("Input \($0 + 1)").tag($0) } }
                Picker("Right channel", selection: Binding(get: { route.right }, set: { v in studio.edit(route.id) { $0.right = v } })) { ForEach(0..<p.channels, id: \.self) { Text("Input \($0 + 1)").tag($0) } }
            }
            Divider(); Button("Remove", role: .destructive) { studio.removeSource(route.id) }
        } label: { Image(systemName: "ellipsis").foregroundStyle(T.inkSecondary).frame(width: 22, height: 22).contentShape(Rectangle()) }.menuStyle(.button).buttonStyle(.plain).menuIndicator(.hidden).help(tr("Options"))
    }
}

/// A stream from another computer: where it plays here, how loud, and whether it is on.
struct ReceiveRow: View {
    @ObservedObject var studio: Studio; let stream: ReceiveStatus; var compact = false
    var body: some View {
        let p = studio.peer(stream.peer), route = studio.settings.receive(stream.peer, stream.stream), source = p.state.streams.first { $0.id == stream.stream }, inset: CGFloat = compact ? 31 : 35, size: CGFloat = compact ? 22 : 26
        VStack(alignment: .leading, spacing: compact ? 6 : 9) {
            HStack(spacing: 9) {
                ZStack { RoundedRectangle(cornerRadius: size * 0.27).fill(receiveTint.opacity(0.16)); Image(systemName: symbol(stream: source?.kind ?? "")).font(.system(size: size * 0.46, weight: .medium)).foregroundStyle(receiveTint) }.frame(width: size, height: size).accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 1) { Text(source?.kind == "system" ? tr("System audio") : source?.name ?? tr("Sound")).font(T.headline).lineLimit(1); Text(tr("from %@", p.name)).font(T.label).foregroundStyle(T.inkSecondary).lineLimit(1).truncationMode(.middle) }
                Spacer(minLength: 4)
                Toggle(p.name, isOn: Binding(get: { route.on }, set: { v in studio.edit(stream) { $0.on = v } })).toggleStyle(.switch).labelsHidden().controlSize(.mini).tint(receiveTint).help(route.on ? tr("Stop playing this here") : tr("Play this here"))
            }
            if route.on {
                HStack(spacing: 6) {
                    let port = studio.output(route.output)
                    Choice(title: port?.name ?? tr("Missing output"), icon: symbol(output: route.output), font: T.label) {
                        ForEach(studio.catalog.outputs) { o in Toggle(o.id == AudioPort.systemDefault ? tr("Default output (%@)", o.name) : o.name, isOn: Binding(get: { o.id == route.output }, set: { _ in studio.edit(stream) { $0.output = o.id; $0.pair = 0 } })) }
                    }
                    if let port, port.channels > 2 { Choice(title: "\(route.pair + 1) + \(route.pair + 2)", font: T.label) { ForEach(Array(stride(from: 0, to: port.channels - 1, by: 2)), id: \.self) { n in Toggle("Channels \(n + 1) + \(n + 2)", isOn: Binding(get: { route.pair == n }, set: { _ in studio.edit(stream) { $0.pair = n } })) } } }
                    Spacer(minLength: 4)
                    if stream.running { Text(String(format: tr("%.1f ms"), stream.latency)).font(T.label).monospacedDigit().foregroundStyle(T.inkSecondary) }
                }.padding(.leading, inset)
                if stream.running, let text = Studio.slower(source?.slow) { Slower(text: text).padding(.leading, inset) }
                Volume(waves: studio.waves, id: stream.id, volume: Binding(get: { route.volume * 100 }, set: { v in studio.edit(stream) { $0.volume = v / 100 } })).padding(.leading, inset)
                if let text = stream.error { Problem(text: text).padding(.leading, inset) }
            }
        }
    }
}

/// Volume and level in one line. The mark is 100 %; a click on the number goes back to it.
private struct Volume: View {
    @ObservedObject var waves: Waves; let id: String; @Binding var volume: Double
    private let knob: CGFloat = 14
    var body: some View {
        HStack(spacing: 8) {
            Image(systemName: volume == 0 ? "speaker.slash" : "speaker.wave.1").font(T.label).foregroundStyle(T.inkSecondary).frame(width: 14)
            GeometryReader { box in
                let travel = box.size.width - knob, x = travel * volume / 200
                ZStack(alignment: .leading) {
                    Meter(decibels: waves.decibels(id)).scaleEffect(y: 5 / 3).padding(.horizontal, knob / 2)
                    Rectangle().fill(T.hairlineStrong).frame(width: 1, height: 11).offset(x: box.size.width / 2)
                    Circle().fill(LinearGradient(colors: [T.knob, T.knobShade], startPoint: .top, endPoint: .bottom)).frame(width: knob, height: knob).shadow(color: .black.opacity(0.35), radius: 1.5, y: 0.5).offset(x: x)
                }.frame(maxHeight: .infinity).contentShape(Rectangle())
                    .gesture(DragGesture(minimumDistance: 0).onChanged { g in let v = min(200, max(0, (g.location.x - knob / 2) / max(1, travel) * 200)); volume = abs(v - 100) < 5 ? 100 : v.rounded() })
            }.frame(height: 20)
            Button { volume = 100 } label: { Text("\(Int(volume)) %").font(T.label).monospacedDigit().foregroundStyle(volume > 100 ? T.warn : T.inkSecondary).frame(width: 40, alignment: .trailing) }.buttonStyle(.plain).help(tr("Back to 100 %"))
        }.accessibilityRepresentation { Slider(value: $volume, in: 0...200, step: 5) { Text("Volume") } }
    }
}
private struct LevelLine: View { @ObservedObject var waves: Waves; let id: String; var body: some View { Meter(decibels: waves.decibels(id)) } }
struct Slower: View { let text: String; var body: some View { Text(text).font(T.label).foregroundStyle(T.inkSecondary).fixedSize(horizontal: false, vertical: true).frame(maxWidth: .infinity, alignment: .leading) } }
struct Problem: View { let text: String; var body: some View { Label(text, systemImage: "exclamationmark.triangle.fill").font(T.label).foregroundStyle(T.warn).fixedSize(horizontal: false, vertical: true) } }

struct ModePicker: View {
    @ObservedObject var studio: Studio
    static func name(_ m: Mode) -> String { switch m { case .fastest: tr("Fastest"); case .balanced: tr("Balanced"); case .steady: tr("Steady") } }
    static func hint(_ m: Mode) -> String { switch m { case .fastest: tr("As little delay as the devices and the network allow."); case .balanced: tr("A little more delay, fewer gaps on a busy computer."); case .steady: tr("For Wi-Fi with dropouts or an overloaded computer.") } }
    var body: some View { Picker("Delay", selection: $studio.settings.mode) { ForEach(Mode.allCases, id: \.self) { Text(Self.name($0)).tag($0) } }.labelsHidden().pickerStyle(.segmented).controlSize(.small).help(Self.hint(studio.settings.mode)) }
}

struct Hairline: View { var body: some View { Rectangle().fill(T.hairline).frame(height: 1) } }
