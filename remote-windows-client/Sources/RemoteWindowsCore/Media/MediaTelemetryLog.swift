// DEBUG-ONLY seam source (packet P8b-file-channel, role C-PERF): the P8b
// ALTERNATE telemetry channel — a best-effort FILE sink for the media
// delivery telemetry. See the suite header in
// Tests/RemoteWindowsAppTests/MediaTelemetryLogSuite.swift for the full
// rationale (acceptance finding 2026-12-18: logd drops os_log info/notice
// machine-wide on some Macs — proven 78,732 msgs/6 min, zero I/N — making
// the media.channel_open / media.delivery_stats / media.channel_close
// events unobservable there).
//
// This is the COMPILE seam for the house seam-then-flip RED: the full type
// ships, but `log(_:)` is a NO-OP (the pre-fix behavior — nothing is
// persisted), so MediaTelemetryLogSuite compiles and fails at RUNTIME for
// exactly that symptom. The GREEN commit replaces the no-op body with the
// real append + wires the three AppController emission sites.
import Foundation

/// P8b alternate telemetry channel (CLIENT half; acceptance finding
/// 2026-12-18): `logd` drops os_log info/notice messages machine-wide on
/// some Macs (proven: 78,732 messages/6 min, zero I/N), making the
/// `media.channel_open` / `media.delivery_stats` / `media.channel_close`
/// events unobservable there. This ADDITIVE file sink mirrors the Windows
/// Host's `host.log` file approach and reuses the `FavoritesStore`
/// product-directory convention, so the SAME bounded, machine-readable
/// events remain retrievable on logd-locked-down machines. The os_log
/// channel is UNCHANGED (dual channel). Content policy is identical to the
/// os_log surface: counters + machine-readable IDs ONLY — never
/// keys/nonces/frame payloads/window titles
/// (`MediaDeliveryStats.Snapshot.logDetail` is already policy-safe; this
/// sink only adds a UTC timestamp and persists the string).
public final class MediaTelemetryLog {

    /// Default file: `~/Library/Application Support/RemoteWindows/telemetry.log`
    /// (same product directory as `FavoritesStore.defaultFileURL`).
    public static var defaultFileURL: URL {
        let base = FileManager.default
            .urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
                .appendingPathComponent("Library/Application Support", isDirectory: true)
        return base.appendingPathComponent("RemoteWindows", isDirectory: true)
            .appendingPathComponent("telemetry.log")
    }

    /// Single-generation size cap. Telemetry is low-rate (~1 line / 2 s
    /// while connected); this bounds disk use. On overflow the file rotates
    /// to `telemetry.log.1` (overwriting any prior `.1`) and a fresh file
    /// starts. An instance variable so tests can shrink it.
    public var maxSizeBytes: Int = 8 * 1024 * 1024

    public let fileURL: URL
    private let lock = NSLock()

    public init(fileURL: URL = MediaTelemetryLog.defaultFileURL) {
        self.fileURL = fileURL
    }

    /// Append one timestamped event line. BEST-EFFORT: never throws, never
    /// crashes the caller (the video path must not depend on telemetry).
    /// Production call sites are all main-queue (the sampler Timer + the
    /// channel's main-queue open/close closures); the lock makes direct and
    /// test use safe too.
    public func log(_ event: String) {
        appendLine("\(Self.timestampFormatter.string(from: Date())) \(event)\n")
    }

    // MARK: GREEN implementation (packet P8b-file-channel)

    private static let timestampFormatter: ISO8601DateFormatter = {
        let f = ISO8601DateFormatter()
        f.formatOptions = [.withInternetDateTime]   // "2026-12-18T13:06:53Z" (UTC), matches host.log
        return f
    }()

    private func appendLine(_ line: String) {
        lock.lock()
        defer { lock.unlock() }
        rotateIfNeeded()
        try? FileManager.default.createDirectory(at: fileURL.deletingLastPathComponent(),
                                                 withIntermediateDirectories: true)
        guard let data = line.data(using: .utf8) else { return }
        if let handle = try? FileHandle(forWritingTo: fileURL) {
            defer { try? handle.close() }
            _ = try? handle.seekToEnd()
            try? handle.write(contentsOf: data)
        } else {
            try? data.write(to: fileURL)
        }
    }

    private func rotateIfNeeded() {
        guard let attrs = try? FileManager.default.attributesOfItem(atPath: fileURL.path),
              let size = (attrs[.size] as? NSNumber)?.intValue,
              size >= maxSizeBytes else { return }
        let rotated = URL(fileURLWithPath: fileURL.path + ".1")
        try? FileManager.default.removeItem(at: rotated)
        try? FileManager.default.moveItem(at: fileURL, to: rotated)
    }
}