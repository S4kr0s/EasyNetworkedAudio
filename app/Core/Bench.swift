import CoreAudio
import Foundation

/// Black-box latency measurement. It shares no code with the audio path it judges.
///
///     --bench-click  <device UID> <seconds> <log>          plays quiet clicks, logs when each one leaves the device
///     --bench-listen <device UID> <seconds> <log>          records an input, logs when each click arrives
///     --bench-tone   <device UID> <seconds> <log>          plays a quiet, steady tone
///     --bench-purity <device UID> <seconds> <log>          records it and logs every moment that is not that tone
///     --bench-clock-serve <port> <seconds>                 answers clock questions from the other machine
///     --bench-clock-ask <host> <port> <log>                logs other clock minus this clock, from the fastest answers
///     --headless <seconds> <log>                           runs the routes of a --profile without any window, logs its status
///
/// Times are host-clock nanoseconds of the sample itself (device timestamps), not of the callback. scripts/latency.py joins the logs.
public enum Bench {
    public static func runIfAsked(_ args: [String] = CommandLine.arguments, appNames: () -> [String: String]) {
        func rest(_ flag: String, _ count: Int) -> [String]? {
            guard let i = args.firstIndex(of: flag), args.count > i + count else { return nil }
            return Array(args[(i + 1)...(i + count)])
        }
        if let a = rest("--headless", 2) { headless(seconds: Double(a[0]) ?? 30, log: a[1], appNames: appNames()) }
        if let a = rest("--bench-click", 3) { click(uid: a[0], seconds: Double(a[1]) ?? 10, log: a[2]) }
        if let a = rest("--bench-listen", 3) { listen(uid: a[0], seconds: Double(a[1]) ?? 10, log: a[2]) }
        if let a = rest("--bench-tone", 3) { click(uid: a[0], seconds: Double(a[1]) ?? 10, log: a[2], tone: true) }
        if let a = rest("--bench-purity", 3) { listen(uid: a[0], seconds: Double(a[1]) ?? 10, log: a[2], tone: true) }
        if let a = rest("--bench-clock-serve", 2) { serveClock(port: UInt16(a[0]) ?? 0, seconds: Double(a[1]) ?? 60) }
        if let a = rest("--bench-clock-ask", 3) { askClock(host: a[0], port: UInt16(a[1]) ?? 0, log: a[2]) }
        // A mistyped call must not open the app on somebody's screen.
        if let odd = args.first(where: { $0.hasPrefix("--bench") || $0 == "--headless" }) { FileHandle.standardError.write(Data("\(odd): wrong arguments, see Bench.swift\n".utf8)); exit(64) }
    }

    /// The real hub and the real devices, just no user interface.
    static func headless(seconds: Double, log: String, appNames: [String: String]) -> Never {
        let settings = Settings.load(); var saved = settings
        let hub = Hub(settings: settings, onStatus: { s in
            let sends = s.sends.map { "send \($0.key) running \($0.value.running) rate \($0.value.rate) error \($0.value.error ?? "-")" }
            let receives = s.receives.map { String(format: "receive %@ running %d latency %.2f margin %.2f drift %.1f gaps %llu repaired %llu error %@", $0.id, $0.running ? 1 : 0, $0.latency, $0.margin, $0.drift, $0.gaps, $0.repaired, $0.error ?? "-") }
            let peers = s.peers.map { String(format: "peer %@ online %d wireless %d rtt %.2f at %@", $0.name, $0.online ? 1 : 0, $0.wireless ? 1 : 0, $0.roundTrip, $0.address) }
            let late = s.peers.flatMap { p in p.state.streams.compactMap { x in x.slow.map { "slow \(p.name) \(x.id) \($0.why) \($0.app) > \($0.output)" } } }
            try? (peers + late + sends + receives + [s.networkError ?? "network ok"]).joined(separator: "\n").write(toFile: log, atomically: true, encoding: .utf8)
        }, onSettings: { saved = $0; try? saved.save() })
        hub.apply(Catalog.read(appNames: appNames)); hub.start()
        let monitor = AudioMonitor { hub.apply(Catalog.read(appNames: appNames)) }
        monitor.start()
        DispatchQueue.main.asyncAfter(deadline: .now() + seconds) { monitor.stop(); hub.stop(); exit(0) }
        RunLoop.main.run(); exit(0)
    }

    static let level: Float = 0.0005, period = 0.25
    private static let timebase: Double = { var t = mach_timebase_info_data_t(); mach_timebase_info(&t); return Double(t.numer) / Double(t.denom) }()
    private static func ns(_ host: UInt64) -> Double { Double(host) * timebase }
    private static func finish(_ log: String, _ lines: [String], ok: Bool) -> Never {
        try? (lines.joined(separator: "\n") + "\n").write(toFile: log, atomically: true, encoding: .utf8)
        exit(ok ? 0 : 1)
    }
    private static func property<T>(_ id: AudioObjectID, _ key: UInt32, _ scope: UInt32, _ fallback: T) -> T {
        var a = AudioObjectPropertyAddress(mSelector: key, mScope: scope, mElement: 0), v = fallback, n = UInt32(MemoryLayout<T>.size)
        return withUnsafeMutablePointer(to: &v) { AudioObjectGetPropertyData(id, &a, 0, nil, &n, $0) } == noErr ? v : fallback
    }
    private static func device(_ uid: String) -> AudioObjectID {
        let system = AudioObjectID(kAudioObjectSystemObject)
        if uid == "default" { return property(system, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, 0) }
        var a = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyTranslateUIDToDevice, mScope: kAudioObjectPropertyScopeGlobal, mElement: 0)
        var cf = uid as CFString, id = AudioObjectID(0), n = UInt32(4)
        _ = withUnsafePointer(to: &cf) { AudioObjectGetPropertyData(system, &a, UInt32(MemoryLayout<CFString>.size), $0, &n, &id) }
        return id
    }

    static func click(uid: String, seconds: Double, log: String, tone: Bool = false) -> Never {
        let dev = device(uid); guard dev != 0 else { finish(log, ["error,no device \(uid)"], ok: false) }
        let rate: Double = property(dev, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, 48000), every = Int(rate * period)
        let cap = Int(seconds / period) + 16, times = UnsafeMutablePointer<Double>.allocate(capacity: cap)
        var count = 0, frame = 0, due = 0.0, proc: AudioDeviceIOProcID?; let turn = 2 * Double.pi * toneHz / rate
        AudioDeviceCreateIOProcIDWithBlock(&proc, dev, nil) { _, _, _, out, at in
            let list = UnsafeMutableAudioBufferListPointer(out)
            guard let b = list.first, let raw = b.mData, b.mNumberChannels > 0 else { return }
            let ch = Int(b.mNumberChannels), n = Int(b.mDataByteSize) / 4 / ch, p = raw.assumingMemoryBound(to: Float.self)
            if tone { for i in 0..<n { let v = toneLevel * Float(sin(turn * Double(frame + i))); for c in 0..<ch { p[i * ch + c] = v } }; frame += n
                // The device left out some time: that is a gap of this computer, not of what is measured.
                if due > 0, abs(at.pointee.mSampleTime - due) > 1, count < cap { times[count] = Double(frame - n) / rate; count += 1 }; due = at.pointee.mSampleTime + Double(n); return }
            for i in 0..<n {
                let hit = (frame + i) % every == every - 1
                for c in 0..<ch { p[i * ch + c] = hit ? level : 0 }
                if hit && count < cap { times[count] = ns(at.pointee.mHostTime) + Double(i) / rate * 1e9; count += 1 }
            }
            frame += n
        }
        let began = Date().timeIntervalSince1970; AudioDeviceStart(dev, proc); Thread.sleep(forTimeInterval: seconds); AudioDeviceStop(dev, proc)
        if tone { finish(log, ["info,played \(frame) frames"] + (0..<count).map { String(format: "skip,%.2f", began + times[$0]) }, ok: frame > 0) }
        let latency: UInt32 = property(dev, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput, 0)
        finish(log, ["info,rate \(rate) device latency \(latency) frames"] + (0..<count).map { String(format: "click,%.0f", times[$0]) }, ok: count > 0)
    }

    static func listen(uid: String, seconds: Double, log: String, tone: Bool = false) -> Never {
        let dev = device(uid); guard dev != 0 else { finish(log, ["error,no device \(uid)"], ok: false) }
        let rate: Double = property(dev, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, 48000), cap = Int((seconds + 2) * rate)
        let pcm = UnsafeMutablePointer<Float>.allocate(capacity: cap); pcm.initialize(repeating: 0, count: cap)
        let blocks = UnsafeMutablePointer<(Int, Double, Double)>.allocate(capacity: cap / 16)
        // The input timestamp describes the sample, not when it reached the callback.
        if uid == "de.sakros.ena.reader" {
            var a = AudioObjectPropertyAddress(mSelector: kAudioDevicePropertyBufferFrameSize, mScope: kAudioObjectPropertyScopeGlobal, mElement: 0)
            var size: UInt32 = 128
            AudioObjectSetPropertyData(dev, &a, 0, nil, 4, &size)
        }
        var used = 0, blockCount = 0, proc: AudioDeviceIOProcID?
        AudioDeviceCreateIOProcIDWithBlock(&proc, dev, nil) { _, input, at, output, _ in
            let arrived = mach_absolute_time()
            for b in UnsafeMutableAudioBufferListPointer(output) { if let d = b.mData { memset(d, 0, Int(b.mDataByteSize)) } }
            let list = UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: input))
            guard let b = list.first, let raw = b.mData, b.mNumberChannels > 0 else { return }
            let ch = Int(b.mNumberChannels), n = Int(b.mDataByteSize) / 4 / ch, p = raw.assumingMemoryBound(to: Float.self)
            guard used + n <= cap, blockCount < cap / 16 else { return }
            for i in 0..<n { pcm[used + i] = p[i * ch] }
            blocks[blockCount] = (used, ns(at.pointee.mHostTime), ns(arrived)); blockCount += 1; used += n
        }
        let began = Date().timeIntervalSince1970; AudioDeviceStart(dev, proc); Thread.sleep(forTimeInterval: seconds); AudioDeviceStop(dev, proc)
        var lines = ["info,rate \(rate) frames \(used) blocks \(blockCount)"], i = 0, block = 0
        if tone {
            for b in 1..<max(1, blockCount) { let lost = blocks[b].1 - blocks[b - 1].1 - Double(blocks[b].0 - blocks[b - 1].0) / rate * 1e9; if lost > 2e6 { lines.append(String(format: "recorder skipped,%.2f s,%.0f ms", Double(blocks[b].0) / rate, lost / 1e6)) } }
            finish(log, lines + [String(format: "started,%.2f", began)] + purity(pcm, used, rate), ok: used > 0)
        }
        let threshold = level * 0.35, hold = Int(rate * 0.1)
        while i < used {
            guard abs(pcm[i]) > threshold else { i += 1; continue }
            var best = i; for j in i..<min(used, i + 64) where abs(pcm[j]) > abs(pcm[best]) { best = j }
            let l = best > 0 ? abs(pcm[best - 1]) : 0, m = abs(pcm[best]), r = best + 1 < used ? abs(pcm[best + 1]) : 0, d = l - 2 * m + r
            let frame = Double(best) + (d == 0 ? 0 : Double(0.5 * (l - r) / d))
            while block + 1 < blockCount && blocks[block + 1].0 <= best { block += 1 }
            lines.append(String(format: "heard,%.0f,%.6f", blocks[block].1 + (frame - Double(blocks[block].0)) / rate * 1e9, m))
            lines.append(String(format: "callback,%.0f", blocks[block].2)); i = best + hold
        }
        finish(log, lines, ok: lines.contains { $0.hasPrefix("heard") })
    }

    static let toneHz = 997.0, toneLevel: Float = 0.002
    /// Fits the tone in pieces of 5 ms. What does not fit is noise or a disturbance, in dB below the tone.
    private static func purity(_ x: UnsafePointer<Float>, _ count: Int, _ rate: Double) -> [String] {
        let piece = Int(rate * 0.005), w = 2 * Double.pi * toneHz / rate; var rest = [Double](), size = [Double]()
        for start in stride(from: 0, to: count - piece, by: piece) {
            var cc = 0.0, ss = 0.0, cs = 0.0, xc = 0.0, xs = 0.0, xx = 0.0
            for i in 0..<piece { let v = Double(x[start + i]), c = cos(w * Double(i)), s = sin(w * Double(i)); cc += c * c; ss += s * s; cs += c * s; xc += v * c; xs += v * s; xx += v * v }
            let det = cc * ss - cs * cs, a = (xc * ss - xs * cs) / det, b = (xs * cc - xc * cs) / det
            rest.append(max(0, xx - a * xc - b * xs) / Double(piece)); size.append((a * a + b * b).squareRoot())
        }
        let full = Double(toneLevel) * Double(toneLevel) / 2, db = rest.map { 10 * log10($0 / full + 1e-12) }, sorted = db.sorted()
        let bad = db.indices.filter { db[$0] > -50 || abs(size[$0] / Double(toneLevel) - 1) > 0.05 }
        var events = [(Int, Int)](); for i in bad { if let last = events.last, i - last.1 <= 2 { events[events.count - 1].1 = i } else { events.append((i, i)) } }
        guard !sorted.isEmpty else { return ["error,nothing recorded"] }
        return [String(format: "purity,rest median %.1f dB,99 %% below %.1f dB,disturbances %d,disturbed %.0f ms of %.0f s", sorted[sorted.count / 2], sorted[sorted.count * 99 / 100], events.count, Double(events.reduce(0) { $0 + $1.1 - $1.0 + 1 }) * 5, Double(count) / rate)]
            + events.map { String(format: "disturbance,at %.2f s,%d ms,%.0f dB,level %.2f", Double($0.0) * 0.005, ($0.1 - $0.0 + 1) * 5, db[$0.0...$0.1].max()!, size[$0.0...$0.1].min()! / Double(toneLevel)) }
    }

    private static func socketAddress(_ host: String?, _ port: UInt16) -> sockaddr_in {
        var a = sockaddr_in(); a.sin_family = sa_family_t(AF_INET); a.sin_port = port.bigEndian
        a.sin_addr.s_addr = host.map { inet_addr($0) } ?? INADDR_ANY
        return a
    }
    static func serveClock(port: UInt16, seconds: Double) -> Never {
        let fd = socket(AF_INET, SOCK_DGRAM, 0), size = socklen_t(MemoryLayout<sockaddr_in>.size); var me = socketAddress(nil, port)
        guard withUnsafePointer(to: &me, { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(fd, $0, size) } }) == 0 else { exit(1) }
        DispatchQueue.global().asyncAfter(deadline: .now() + seconds) { exit(0) }
        while true {
            var from = sockaddr_in(), len = size, id: UInt64 = 0
            let n = withUnsafeMutablePointer(to: &from) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { recvfrom(fd, &id, 8, 0, $0, &len) } }
            guard n == 8 else { continue }
            var answer = (id, ns(mach_absolute_time()))
            _ = withUnsafePointer(to: &from) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { sendto(fd, &answer, 16, 0, $0, len) } }
        }
    }
    static func askClock(host: String, port: UInt16, log: String) -> Never {
        let fd = socket(AF_INET, SOCK_DGRAM, 0), size = socklen_t(MemoryLayout<sockaddr_in>.size); var peer = socketAddress(host, port)
        var tv = timeval(tv_sec: 0, tv_usec: 200_000); setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
        var samples = [(rtt: Double, offset: Double)]()
        for i in 1...400 {
            var id = UInt64(i); let t0 = ns(mach_absolute_time())
            _ = withUnsafePointer(to: &peer) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { sendto(fd, &id, 8, 0, $0, size) } }
            var answer: (UInt64, Double) = (0, 0); let n = recv(fd, &answer, 16, 0), t1 = ns(mach_absolute_time())
            if n == 16 && answer.0 == id { samples.append((t1 - t0, answer.1 - (t0 + t1) / 2)) }
            usleep(3000)
        }
        samples.sort { $0.rtt < $1.rtt }
        guard samples.count > 20 else { finish(log, ["error,only \(samples.count) answers"], ok: false) }
        let best = samples.prefix(10).map(\.offset).sorted()
        finish(log, [String(format: "offset,%.0f,%.0f,%.0f", best[5], samples[0].rtt, best[9] - best[0])], ok: true)
    }
}
