import Engine
import Foundation
import MicTestHost
import Testing

private let driver = ProcessInfo.processInfo.environment["ENA_TEST_DRIVER"] ?? ".build/mic/EasyNetworkMic.driver/Contents/MacOS/EasyNetworkMic"

// The built driver runs inside the test, so the installed one is left alone.
@Test(.enabled(if: FileManager.default.fileExists(atPath: driver))) func builtDriverHandsSoundToApps() throws {
    let origin = enaTestLoad(driver); try #require(origin != 0)
    var block = ENAMicBlock(); block.origin = origin; block.first = enaFrame(origin, enaTicksPerFrame(), mach_absolute_time()) + 512
    let sent = (0..<512).map { Float($0) / 1024 }; withUnsafeMutableBytes(of: &block.samples) { b in sent.withUnsafeBytes { b.copyMemory(from: $0) } }
    var heard = [Float](repeating: 0, count: 512); let data = withUnsafeBytes(of: block) { Data($0) } as CFData
    #expect(enaTestTransfer(data, &heard, 512) == noErr); #expect(heard == sent)
}
