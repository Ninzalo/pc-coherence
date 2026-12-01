// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "RemoteWindows",
    defaultLocalization: "en",
    platforms: [
        .macOS(.v13),
    ],
    targets: [
        // Platform-independent Client services: protocol adapter, framing,
        // validation, FPS policy (later), preferences, localization. Shared
        // by the app executable and the test runner. Swift 5 language mode:
        // strict-concurrency adoption is a tracked follow-up (docs/STATUS.md).
        .target(
            name: "RemoteWindowsCore",
            path: "Sources/RemoteWindowsCore",
            resources: [
                .process("Resources"),
            ],
            swiftSettings: [
                .swiftLanguageMode(.v5),
            ],
        ),
        // The macOS Client executable (AppKit bootstrap + feature UI).
        .executableTarget(
            name: "RemoteWindowsApp",
            dependencies: ["RemoteWindowsCore"],
            path: "Sources/RemoteWindowsApp",
            swiftSettings: [
                .swiftLanguageMode(.v5),
            ],
        ),
        // Test runner: a plain executable. Why not `swift test`/XCTest: this
        // development machine has the Swift Command Line Tools only (no
        // Xcode), and the XCTest framework ships with Xcode, not the CLT.
        // The suites use a minimal assertion harness (Tests/.../Harness.swift);
        // run with `swift run RemoteWindowsAppTests` (exit 0 = all pass).
        .executableTarget(
            name: "RemoteWindowsAppTests",
            dependencies: ["RemoteWindowsCore"],
            path: "Tests/RemoteWindowsAppTests",
            swiftSettings: [
                .swiftLanguageMode(.v5),
            ],
        ),
        // Headless media decode probe (task RW-C-006, role C-CONNECTION):
        // connects to a REAL host (signaling pairing or a pre-derived
        // session key), receives the section-9 media channel, decodes H.264
        // through the shared production `VideoPipeline` (decode-only, no
        // GUI), and reports machine-parseable decode metrics. `--loopback`
        // proves the decode path against an in-process fake media server
        // with an embedded H.264 fixture (no real host required — the real
        // LAN E2E is separately HUMAN-gated on WGC consent).
        .executableTarget(
            name: "RemoteWindowsMediaProbe",
            dependencies: ["RemoteWindowsCore"],
            path: "Sources/RemoteWindowsMediaProbe",
            swiftSettings: [
                .swiftLanguageMode(.v5),
            ],
        ),
    ],
)
