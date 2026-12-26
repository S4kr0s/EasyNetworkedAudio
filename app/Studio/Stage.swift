import AudioLink
import EasyKit
import SwiftUI

func symbol(kind: String, os: String = "macos") -> String {
    switch kind { case "laptop": "laptopcomputer"; case "mini": "macmini"; case "studio": "macstudio"; case "imac": "desktopcomputer"; default: os == "windows" ? "pc" : "desktopcomputer" }
}
let sendTint = T.series3, receiveTint = T.series2

/// This computer, its peers, and a cable for each direction. A cable swings with the sound that runs through it, towards the arrow.
struct Stage: View {
    @ObservedObject var studio: Studio; var compact = false, moving = true, add: () -> Void = {}
    private var row: CGFloat { compact ? 44 : (studio.peers.count > 3 ? 62 : studio.peers.count > 1 ? 76 : 96) }
    private var side: CGFloat { compact ? 38 : 118 }
    private var far: CGFloat { compact ? (studio.peers.isEmpty ? 160 : 126) : 190 }
    var body: some View {
        let peers = studio.peers, rows = max(1, peers.count)
        HStack(spacing: 0) {
            here.frame(width: side)
            Cables(studio: studio, waves: studio.waves, row: row, compact: compact, moving: moving).frame(maxWidth: .infinity).frame(height: row * CGFloat(rows)).padding(.horizontal, compact ? 4 : 10)
            VStack(spacing: 0) { if peers.isEmpty { empty.frame(height: row) } else { ForEach(peers) { there($0).frame(height: row) } } }.frame(width: far)
        }
    }
    private var here: some View {
        VStack(spacing: 6) {
            Image(systemName: symbol(kind: studio.kind)).font(.system(size: compact ? 20 : 32, weight: .regular)).foregroundStyle(T.ink)
            if !compact { Text(studio.name).font(T.headline).lineLimit(2).multilineTextAlignment(.center).truncationMode(.middle).fixedSize(horizontal: false, vertical: true); Text("This computer").font(T.label).foregroundStyle(T.inkSecondary) }
        }.help(studio.name)
    }
    private func there(_ p: PeerStatus) -> some View {
        HStack(spacing: compact ? 8 : 12) {
            Image(systemName: symbol(kind: p.state.kind, os: p.state.os)).font(.system(size: compact ? 17 : 24)).frame(width: compact ? 24 : 36).foregroundStyle(p.online ? T.ink : T.inkDisabled)
            VStack(alignment: .leading, spacing: 2) {
                Text(p.name).font(compact ? T.label : T.headline).lineLimit(compact ? 1 : 2).truncationMode(.middle).foregroundStyle(p.online ? T.ink : T.inkSecondary)
                if let ms = studio.latency(p) { Text(String(format: tr("%.1f ms"), ms)).font(compact ? T.label : T.metric).monospacedDigit().foregroundStyle(T.live).help(tr("From the sound on one computer to the sound on the other.")) }
                else { Text(p.online ? tr("Connected") : tr("Not reachable")).font(T.label).foregroundStyle(T.inkSecondary) }
            }
            Spacer(minLength: 0)
            if !compact, p.online, p.wireless { Image(systemName: "wifi").font(T.label).foregroundStyle(T.inkSecondary).help(tr("Over Wi-Fi. A network cable makes the delay shorter and steadier.")) }
        }.accessibilityElement(children: .combine)
    }
    private var empty: some View {
        Button(action: add) {
            HStack(spacing: 10) { Image(systemName: "plus"); Text("Add a computer").lineLimit(1) }.font(compact ? T.label : T.headline).foregroundStyle(T.accentText).frame(maxWidth: .infinity).frame(height: compact ? 34 : 54)
                .overlay(RoundedRectangle(cornerRadius: T.radiusMd).strokeBorder(T.hairlineStrong, style: StrokeStyle(lineWidth: 1, dash: [5, 4]))).contentShape(Rectangle())
        }.buttonStyle(.plain)
    }
}

private struct Cables: View {
    @ObservedObject var studio: Studio; let waves: Waves, row: CGFloat, compact, moving: Bool
    @Environment(\.accessibilityReduceMotion) private var still
    var body: some View {
        let peers = studio.peers, live = studio.live && moving && waves.demo == nil
        TimelineView(.animation(minimumInterval: still ? 0.25 : 1 / 60, paused: !live)) { clock in
            Canvas { ctx, size in
                let now = waves.demo ?? CACurrentMediaTime(); _ = clock.date
                if peers.isEmpty { cable(from: CGPoint(x: 0, y: size.height / 2), to: CGPoint(x: size.width, y: size.height / 2)).stroke(T.hairlineStrong, dash: [2, 5], in: &ctx) }
                for (i, p) in peers.enumerated() {
                    let there = row * (CGFloat(i) + 0.5), spread = min(CGFloat(24), (size.height * 0.7) / CGFloat(peers.count)), here = size.height / 2 + (CGFloat(i) - CGFloat(peers.count - 1) / 2) * spread, gap: CGFloat = compact ? 7 : peers.count > 1 ? 11 : 17
                    let sends = studio.settings.sends.filter { $0.targets.contains(p.id) && studio.status.sends[$0.id]?.running == true }.map { "send \($0.id)" }, receives = studio.status.receives.filter { $0.peer == p.id && $0.running }.map(\.id)
                    let half = peers.count > 1 ? gap * 0.55 : gap
                    draw(cable(from: CGPoint(x: 2, y: here - half), to: CGPoint(x: size.width, y: there - gap)), tracks: sends, tint: sendTint, live: p.online && studio.sends(to: p), known: studio.settings.sends.contains { $0.targets.contains(p.id) && $0.on }, now: now, in: &ctx)
                    draw(cable(from: CGPoint(x: size.width - 2, y: there + gap), to: CGPoint(x: 0, y: here + half)), tracks: receives, tint: receiveTint, live: !receives.isEmpty, known: !p.incoming.isEmpty, now: now, in: &ctx)
                }
            }
        }.accessibilityHidden(true)
    }

    struct Cable {
        let a, b, c, d: CGPoint, length: CGFloat
        func at(_ t: CGFloat) -> (point: CGPoint, normal: CGPoint) {
            let u = 1 - t, x = u * u * u * a.x + 3 * u * u * t * b.x + 3 * u * t * t * c.x + t * t * t * d.x, y = u * u * u * a.y + 3 * u * u * t * b.y + 3 * u * t * t * c.y + t * t * t * d.y
            let dx = 3 * u * u * (b.x - a.x) + 6 * u * t * (c.x - b.x) + 3 * t * t * (d.x - c.x), dy = 3 * u * u * (b.y - a.y) + 6 * u * t * (c.y - b.y) + 3 * t * t * (d.y - c.y), n = max(0.001, hypot(dx, dy))
            return (CGPoint(x: x, y: y), CGPoint(x: -dy / n, y: dx / n))
        }
        var path: Path { var p = Path(); p.move(to: a); p.addCurve(to: d, control1: b, control2: c); return p }
        func stroke(_ color: Color, dash: [CGFloat] = [], in ctx: inout GraphicsContext) { ctx.stroke(path, with: .color(color), style: StrokeStyle(lineWidth: 1.25, lineCap: .round, dash: dash)) }
    }
    private func cable(from a: CGPoint, to d: CGPoint) -> Cable { let k = (d.x - a.x) * 0.5; return Cable(a: a, b: CGPoint(x: a.x + k, y: a.y), c: CGPoint(x: d.x - k, y: d.y), d: d, length: hypot(d.x - a.x, d.y - a.y)) }

    private func draw(_ c: Cable, tracks: [String], tint: Color, live: Bool, known: Bool, now: Double, in ctx: inout GraphicsContext) {
        let color = live ? tint : known ? tint.opacity(0.4) : T.hairlineStrong, way: CGFloat = c.d.x > c.a.x ? 1 : -1, head: CGFloat = compact ? 5 : 6.5
        // The plug it leaves and the arrow it arrives with.
        ctx.fill(Path(ellipseIn: CGRect(x: c.a.x - 2.25, y: c.a.y - 2.25, width: 4.5, height: 4.5)), with: .color(color))
        var arrow = Path(); arrow.move(to: CGPoint(x: c.d.x - way * head, y: c.d.y - head * 0.72)); arrow.addLine(to: c.d); arrow.addLine(to: CGPoint(x: c.d.x - way * head, y: c.d.y + head * 0.72))
        ctx.stroke(arrow, with: .color(color), style: StrokeStyle(lineWidth: compact ? 1.5 : 1.75, lineCap: .round, lineJoin: .round))
        guard live, !still || waves.demo != nil else { c.stroke(color, in: &ctx); return }
        // Three strings share one loudness; each swings with its own wavelength. All of them move towards the arrow.
        let steps = max(24, Int(c.length / 2)), height: CGFloat = compact ? 5.5 : row > 80 ? 14 : 9, travel = 0.75
        let strings: [(wave: CGFloat, speed: Double, size: CGFloat, alpha: Double, width: CGFloat)] = [(46, 2.1, -0.55, 0.28, 1), (31, 2.7, 0.75, 0.45, 1.1), (22, 3.3, 1, 1, 1.5)]
        let loud: [CGFloat] = (0...steps).map { i in
            let t = CGFloat(i) / CGFloat(steps), end = min(1, min(t / 0.16, (1 - t) / 0.16)), ease = end * end * (3 - 2 * end)
            return CGFloat(tracks.map { waves.value($0, at: now - Double(t) * travel) }.max() ?? 0) * ease * height
        }
        for s in strings {
            var line = Path()
            for i in 0...steps {
                let t = CGFloat(i) / CGFloat(steps), p = c.at(t), swing = loud[i] * s.size * sin(2 * .pi * (t * c.length / s.wave - CGFloat((now * s.speed).truncatingRemainder(dividingBy: 1))))
                let q = CGPoint(x: p.point.x + p.normal.x * swing, y: p.point.y + p.normal.y * swing); if i == 0 { line.move(to: q) } else { line.addLine(to: q) }
            }
            ctx.stroke(line, with: .color(tint.opacity(s.alpha)), style: StrokeStyle(lineWidth: s.width, lineCap: .round, lineJoin: .round))
        }
    }
}
