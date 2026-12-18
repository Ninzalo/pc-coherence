// DEBUG-ONLY (packet P8b-file-channel, role C-PERF): regression guards for
// the P8b ALTERNATE telemetry channel — the client media-telemetry FILE
// sink (`MediaTelemetryLog`, RemoteWindowsCore/Media).
//
// WHY (acceptance finding 2026-12-18, Area 4): the CLIENT's only log
// surface is os_log (`AppController.mediaLog`, subsystem
// com.pc-coherence.remotewindows, category MediaDelivery), and `logd`
// drops os_log info/notice messages machine-wide on some Macs (proven on
// this Mac: 78,732 messages/6 min, ZERO info/notice) — making the
// `media.channel_open` / `media.delivery_stats` / `media.channel_close`
// events (packet P8b) unobservable there. The fix is ADDITIVE and
// DUAL-CHANNEL: the same bounded, machine-readable events are ALSO
// persisted to `~/Library/Application Support/RemoteWindows/telemetry.log`
// (the FavoritesStore product-directory convention; mirrors the Windows
// Host's `host.log` file approach), bypassing logd entirely. The os_log
// emissions are NOT modified — machines where os_log works lose nothing.
//
// BOUNDARIES:
// - content policy identical to the os_log surface: counters +
//   machine-readable IDs ONLY — never keys/nonces/frame payloads/window
//   titles (`MediaDeliveryStats.Snapshot.logDetail` is already
//   policy-safe; the sink only adds a UTC timestamp);
// - bounded disk use: 8 MiB cap + single-generation rotation to
//   `telemetry.log.1`;
// - best-effort: the sink NEVER throws / crashes the caller (the video
//   path must not depend on telemetry);
// - zero protocol/wire change; zero host change.
//
// WHY THIS SPLIT (seam-then-flip + house source-shape pin):
// - `MediaTelemetryLog` lives in RemoteWindowsCore (importable by this
//   runner) → GENUINE BEHAVIORAL cases. The RED commit lands the full
//   type with the pre-fix behavior (`log(_:)` is a NO-OP — nothing is
//   persisted); the behavioral cases fail at RUNTIME for exactly that
//   symptom while the suite COMPILES (house rule: RED in a compiling
//   configuration — a test pinning a not-yet-existing API would fail to
//   compile, which is NOT a RED). The GREEN commit implements the real
//   append + rotation.
// - The App-target wiring CANNOT be imported by the test runner
//   (Package.swift: the runner depends ONLY on RemoteWindowsCore) — the
//   three AppController emission sites + the sink property are pinned
//   with the house SOURCE-SHAPE method (MediaDeliveryStatsSuite /
//   VideoCropModeSuite precedent; a moved/removed site FAILS the pin
//   rather than silently skipping).
//
// CASES:
// 1. logAppendsTimestampedEventLine — one '<ISO8601-UTC> <event>' line
//    per log() call (UTC timestamp + the event token; the host.log
//    line format).
// 2. logCreatesMissingParentDirectory — the first write creates missing
//    parent directories.
// 3. logRotatesAtSizeCap — overflow (size >= maxSizeBytes) rotates the
//    live file to telemetry.log.1 BEFORE the next append; the live file
//    then holds only the new line (single generation).
// 4. logIsBestEffortOnUnwritablePath — an unwritable target (parent is a
//    regular file) returns without crashing/throwing.
// 5. mediaTelemetryFileSinkIsWiredIntoAppController — source-shape pin:
//    the sink property + the THREE AppController emission sites
//    (channel_open / delivery_stats / channel_close).
//
// NOT RUN here (deferred to the deploy/E2E gate): LIVE observability —
// reading telemetry.log during a real connected session (the whole point
// of the channel) requires the deployed client + the Windows Host.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

enum MediaTelemetryLogSuite {
    // MARK: source-shape helpers (house method — duplicated
    // self-contained per suite convention; see VideoCropModeSuite)

    /// Locate a production source file via #filePath (compile-time
    /// absolute path — CWD-independent). The test runner cannot import
    /// the App executable target, so the wiring sites are pinned at
    /// the source level.
    static func sourceFile(_ relativePath: String) -> String? {
        let testsDir = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
        let packageRoot = testsDir.deletingLastPathComponent()
            .deletingLastPathComponent()
        let url = packageRoot.appendingPathComponent(relativePath)
        return try? String(contentsOf: url, encoding: .utf8)
    }

    static let cases: [Harness.Case] = [
        // MARK: the file sink (Core — behavioral)

        .case("logAppendsTimestampedEventLine") {
            // One '<ISO8601-UTC> <event>' line per log() call — the
            // host.log line format (UTC timestamp + the machine-readable
            // event token). Pre-fix: the no-op seam writes NOTHING.
            let url = FileManager.default.temporaryDirectory
                .appendingPathComponent("rwh-telemetry-\(UUID().uuidString)/telemetry.log")
            let sink = MediaTelemetryLog(fileURL: url)
            sink.log("media.channel_open")
            let text = (try? String(contentsOf: url, encoding: .utf8)) ?? ""
            let lines = text.split(separator: "\n").map(String.init)
            harness.expect(lines.count == 1,
                           "exactly one line written, got \(lines.count) — pre-fix the no-op seam persists nothing")
            harness.expect(lines.first?.hasSuffix(" media.channel_open") == true,
                           "line ends with the event token: \(lines.first ?? "<none>")")
            harness.expect(lines.first?.hasPrefix("20") == true
                           && lines.first?.contains("T") == true
                           && lines.first?.hasSuffix("Z media.channel_open") == true,
                           "line is '<ISO8601-UTC> media.channel_open': \(lines.first ?? "<none>")")
            try? FileManager.default.removeItem(at: url.deletingLastPathComponent())
        },

        .case("logCreatesMissingParentDirectory") {
            // The first write creates missing parent directories (a fresh
            // machine has no telemetry.log yet). Pre-fix: nothing exists.
            let base = FileManager.default.temporaryDirectory
                .appendingPathComponent("rwh-telemetry-mkdir-\(UUID().uuidString)")
            let url = base.appendingPathComponent("nested/telemetry.log")   // parents do NOT exist
            MediaTelemetryLog(fileURL: url).log("media.channel_open")
            harness.expect(FileManager.default.fileExists(atPath: url.path),
                           "missing parent directories are created on first write — pre-fix nothing is written")
            try? FileManager.default.removeItem(at: base)
        },

        .case("logRotatesAtSizeCap") {
            // Overflow rotates the live file to telemetry.log.1 BEFORE the
            // next append (single generation; the cap is an instance
            // variable so this test can shrink it). Pre-fix: no rotation,
            // no .1, no live file.
            let url = FileManager.default.temporaryDirectory
                .appendingPathComponent("rwh-telemetry-rot-\(UUID().uuidString)/telemetry.log")
            let sink = MediaTelemetryLog(fileURL: url)
            sink.maxSizeBytes = 64                        // shrink the cap so the test is fast
            let long = String(repeating: "x", count: 80)  // each line > cap
            sink.log("media.delivery_stats \(long)")      // line 1 (file created, now > cap)
            sink.log("media.delivery_stats \(long)")      // line 2 triggers rotation BEFORE append
            harness.expect(FileManager.default.fileExists(atPath: url.path + ".1"),
                           "overflow rotates to telemetry.log.1 — pre-fix no file/rotation exists")
            let current = ((try? String(contentsOf: url, encoding: .utf8)) ?? "")
                .split(separator: "\n").count
            harness.expect(current == 1,
                           "after rotation the live file holds only the new line, got \(current)")
            try? FileManager.default.removeItem(at: url.deletingLastPathComponent())
        },

        .case("logIsBestEffortOnUnwritablePath") {
            // BEST-EFFORT contract: an unwritable target (parent is an
            // existing REGULAR file) must return without crashing/throwing
            // — the video path must never depend on telemetry.
            let blocker = FileManager.default.temporaryDirectory
                .appendingPathComponent("rwh-telemetry-block-\(UUID().uuidString)")
            try? "x".write(to: blocker, atomically: true, encoding: .utf8)
            let url = blocker.appendingPathComponent("telemetry.log")  // parent is a file → unwritable
            MediaTelemetryLog(fileURL: url).log("media.channel_open")  // MUST NOT crash / throw
            harness.expect(true,
                           "best-effort log on an unwritable path returns without crashing")
            try? FileManager.default.removeItem(at: blocker)
        },

        // MARK: App-target wiring (house SOURCE-SHAPE pin — the runner
        // cannot import the App executable target; see the header)

        .case("mediaTelemetryFileSinkIsWiredIntoAppController") {
            // The dual-channel wiring: the sink property + the THREE
            // emission sites beside the EXISTING os_log calls (the os_log
            // lines themselves are NOT modified). Pre-fix: no file sink
            // wiring exists at all.
            guard let src = sourceFile(
                "Sources/RemoteWindowsApp/App/AppController.swift") else {
                try harness.fail("AppController.swift not found — re-pin the P8b file-channel wiring (the site moved)")
            }
            harness.expect(src.contains("mediaTelemetryLog"),
                           "AppController declares the mediaTelemetryLog sink; pre-fix no file sink exists")
            harness.expect(src.contains("mediaTelemetryLog.log(\"media.channel_open\")"),
                           "the channel_open site writes to the file sink; pre-fix absent")
            harness.expect(src.contains("mediaTelemetryLog.log(\"media.delivery_stats"),
                           "the delivery_stats site writes to the file sink; pre-fix absent")
            harness.expect(src.contains("mediaTelemetryLog.log(\"media.channel_close"),
                           "the channel_close site writes to the file sink; pre-fix absent")
        },
    ]
}
#endif