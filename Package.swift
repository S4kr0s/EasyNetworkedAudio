// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "EasyNetworkedAudio",
    defaultLocalization: "en",
    platforms: [.macOS(.v15)],
    dependencies: [
        .package(url: "https://github.com/S4kr0s/EasyKit.git", exact: "1.0.1"),
    ],
    targets: [
        // The engine both apps share. The Windows app builds the same files with MSBuild (app/Windows).
        .target(name: "ENACore", path: "packages/core", exclude: ["tests", "vendor/monocypher/LICENCE.md"], sources: ["src", "vendor"], publicHeadersPath: "include",
                linkerSettings: [.linkedFramework("SystemConfiguration"), .linkedFramework("CoreFoundation")]),
        .target(name: "Engine", dependencies: ["ENACore"], path: "app/Engine"),
        .target(name: "AudioLink", dependencies: ["Engine"], path: "app/Core"),
        .executableTarget(name: "EasyNetworkedAudio", dependencies: [
            "AudioLink", .product(name: "EasyKit", package: "EasyKit"), .product(name: "EasyUpdater", package: "EasyKit"),
        ], path: "app/Studio"),
        .target(name: "MicTestHost", dependencies: ["Engine"], path: "plugin/TestHost"),
        .testTarget(name: "AudioLinkTests", dependencies: ["AudioLink", "MicTestHost"], path: "app/Tests"),
    ],
    swiftLanguageModes: [.v5],
    cxxLanguageStandard: .cxx20
)
