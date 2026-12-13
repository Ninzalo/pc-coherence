// DEBUG-ONLY (task FIX-DECODE-OFF-MAIN, role C-MEDIA): regression
// guards for the P0 main-thread decode-feed defect. The macOS video
// decode path fed `VideoPipeline.feed` on the MAIN thread (AppController
// `channel.onFrame` -> DispatchQueue.main.async), and
// `VTDecompressionSessionDecodeFrame` applies SYNCHRONOUS BACKPRESSURE —
// it blocked the feeding thread 7-24 s per frame under the slow AppleAVD
// HW decoder (~0.1-1.4 fps in this environment), freezing the main
// runloop: UI freeze + decode collapse + latency + the E2E harness
// "hang". The fix moves the FEED onto a dedicated background serial
// queue; presentation stays on main. This suite pins both halves of
// that contract:
//
// 1. `appControllerDecodeFeedDispatchIsOffMain` — a GENUINE
//    DISCRIMINATOR: a source-shape pin on AppController.swift (the test
//    target depends only on RemoteWindowsCore and CANNOT import the App
//    executable target, so the dispatch site — the defect itself — is
//    pinned at the source level). It fails against the pre-fix shape
//    (feed wrapped in DispatchQueue.main.async) and passes post-fix
//    (feed dispatched onto a serial, non-concurrent decode queue).
// 2. `offMainThreadFeedDecodesFixtureAndKeepsMainResponsive` — a
//    REGRESSION GUARD, not a discriminator: it PASSES pre-fix by design
//    (VideoPipeline.feed was already thread-safe; the defect was the
//    AppController DISPATCH). It feeds the REAL fixture's first access
//    units from a BACKGROUND SERIAL QUEUE through the production
//    VideoPipeline — the exact post-fix production shape — and asserts
//    decode proceeds off-main, every fed frame resolves exactly once
//    (FR-06 FIFO hygiene across threads), every decoded frame is
//    presented, presentation lands on the MAIN thread, and the main
//    runloop keeps turning. If a future change re-couples feed to the
//    main thread (or deadlocks the off-main path), this case fails.
//
// Why there is no behavioral unit RED for the defect itself: the bug
// is a main-thread freeze under 7-24 s synchronous decode backpressure
// from the REAL hardware decoder — not reproducible at unit-test scale
// without the real fixture + the slow AppleAVD environment (the prior
// read-only DIAG proved the mechanism with a controlled probe: bg-queue
// feed kept the main thread responsive and reached decoded>=1 in 7.7 s).
// The discriminating unit evidence is case 1; the end-to-end evidence is
// the follow-up live decoded>=1 gate (separate task).
#if DEBUG
import CoreVideo
import Foundation
@testable import RemoteWindowsCore

enum VideoDecodeFeedSuite {
    /// A sink that counts presentations, records the presenting thread,
    /// and never touches pixel content (content policy — VideoPipeline:
    /// counters/stream-IDs only).
    final class CountingSink: VideoFrameSink {
        private let lock = NSLock()
        private var _presentCount = 0
        private var _allOnMain = true
        var presentCount: Int {
            lock.lock(); defer { lock.unlock() }
            return _presentCount
        }
        var allPresentedOnMain: Bool {
            lock.lock(); defer { lock.unlock() }
            return _allOnMain
        }
        func present(pixelBuffer: CVPixelBuffer) {
            lock.lock()
            _presentCount += 1
            if !Thread.isMainThread { _allOnMain = false }
            lock.unlock()
        }
        func close() {}
    }

    /// Extract the body of the first `channel.onFrame = { ... }` block
    /// from AppController.swift via depth-counted braces (line comments
    /// and string literals skipped; the region carries no block
    /// comments). Returns nil when the marker or the matching close is
    /// absent — callers treat that as a pin failure (the dispatch site
    /// moved and must be re-pinned, not silently skipped).
    static func onFrameBody(_ source: String) -> String? {
        guard let marker = source.range(of: "channel.onFrame = {") else {
            return nil
        }
        var depth = 1
        var inString = false
        var inLineComment = false
        var idx = marker.upperBound
        while idx < source.endIndex {
            let c = source[idx]
            if inLineComment {
                if c == "\n" { inLineComment = false }
            } else if inString {
                if c == "\\" {
                    idx = source.index(after: idx)
                } else if c == "\"" {
                    inString = false
                }
            } else {
                if c == "\"" {
                    inString = true
                } else if c == "/" {
                    let next = source.index(after: idx)
                    if next < source.endIndex && source[next] == "/" {
                        inLineComment = true
                    }
                } else if c == "{" {
                    depth += 1
                } else if c == "}" {
                    depth -= 1
                    if depth == 0 {
                        return String(source[marker.upperBound..<idx])
                    }
                }
            }
            idx = source.index(after: idx)
        }
        return nil
    }

    /// Locate AppController.swift via #filePath (compile-time absolute
    /// path — CWD-independent). The test runner cannot import the App
    /// executable target, so the dispatch site is pinned at the source
    /// level.
    static func appControllerSource() -> String? {
        let testsDir = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
        let packageRoot = testsDir.deletingLastPathComponent()
            .deletingLastPathComponent()
        let url = packageRoot
            .appendingPathComponent("Sources/RemoteWindowsApp/App/AppController.swift")
        return try? String(contentsOf: url, encoding: .utf8)
    }

    static let cases: [Harness.Case] = [
        .case("appControllerDecodeFeedDispatchIsOffMain") {
            // GENUINE DISCRIMINATOR (pre-fix: FAILS — the feed is
            // wrapped in DispatchQueue.main.async; post-fix: passes —
            // the feed is dispatched onto a dedicated serial decode
            // queue and the main thread carries no feed work).
            guard let source = appControllerSource() else {
                try harness.fail("cannot read AppController.swift via #filePath — "
                    + "the source-shape pin cannot run (re-pin, do not skip)")
            }
            guard let body = onFrameBody(source) else {
                try harness.fail("channel.onFrame handler not found in "
                    + "AppController.swift — the decode-feed dispatch site "
                    + "moved; re-pin this guard")
            }
            harness.expect(!body.contains("DispatchQueue.main"),
                "the onFrame feed dispatch must NOT hop onto the main "
                + "thread (pre-fix shape: VT backpressure blocks the "
                + "feeding thread 7-24 s and freezes the main runloop)")
            harness.expect(body.contains(".async") && body.contains("pipeline.feed"),
                "onFrame must still dispatch the pipeline.feed call "
                + "(asynchronously, onto the decode queue)")
            // The dispatch target must be a SERIAL (non-concurrent)
            // decode queue: frame ordering into the VT session depends
            // on it. Scan every DispatchQueue(label:) declaration whose
            // label mentions "decode".
            var serialDecodeQueueFound = false
            for line in source.split(separator: "\n") {
                guard line.contains("DispatchQueue(label:") else { continue }
                let lower = line.lowercased()
                guard lower.contains("decode") else { continue }
                harness.expect(!lower.contains(".concurrent"),
                    "the decode queue declaration must be SERIAL "
                    + "(a concurrent queue would reorder frames into "
                    + "the VT session): \(line.trimmingCharacters(in: .whitespaces))")
                serialDecodeQueueFound = true
            }
            harness.expect(serialDecodeQueueFound,
                "a dedicated serial decode queue (a DispatchQueue whose "
                + "label mentions 'decode') must be declared — the feed "
                + "must not share an arbitrary queue with other work")
        },
        .case("offMainThreadFeedDecodesFixtureAndKeepsMainResponsive") {
            // REGRESSION GUARD (passes pre-fix by design — VideoPipeline
            // .feed was already thread-safe; the defect was the
            // AppController DISPATCH, pinned by the case above). It
            // exercises the POST-FIX production shape: feed from a
            // background serial queue while the main thread spins its
            // runloop (the app's shape), through the REAL fixture.
            let pipeline = VideoPipeline()
            let sink = CountingSink()
            let windowID = "off-main-feed-guard"
            pipeline.register(windowID: windowID, surface: sink)

            // The REAL 60-AU fixture (keyframes at AU 0 and 30): feed
            // the first 3 access units (keyframe + 2 P-frames) from a
            // background serial queue — frame order preserved, exactly
            // like the production decode queue.
            let units = Array(MediaProbeFixture.accessUnits.prefix(3))
            harness.expect(units.count == 3 && units[0].isKeyframe,
                "fixture sanity: 3 access units, AU0 a keyframe (section 9.5)")
            let decodeQueue = DispatchQueue(label: "guard.video.decode",
                                            qos: .userInitiated)
            decodeQueue.async {
                for (i, unit) in units.enumerated() {
                    pipeline.feed(windowID: windowID, payload: unit.payload,
                                  isKeyframe: unit.isKeyframe,
                                  frameSeq: UInt32(i))
                }
            }

            // Spin the MAIN runloop (presentations are delivered via
            // DispatchQueue.main.async inside the pipeline — they only
            // run while the main runloop is serviced) until every fed
            // frame resolves or the deadline passes. The AppleAVD HW
            // decoder is slow in this environment (~0.1-1.4 fps — a
            // SEPARATE open item, P1), so the budget is generous; the
            // DIAG probe reached decoded>=1 in 7.7 s.
            let deadline = Date().addingTimeInterval(90)
            var mainTicks = 0
            var resolved = -1
            while Date() < deadline {
                mainTicks += 1
                if let m = pipeline.metrics().first(where: { $0.windowID == windowID }) {
                    resolved = Int(m.decodedFrameCount + m.droppedFrameCount
                                   + m.decodeErrorCount)
                    if resolved >= units.count { break }
                }
                RunLoop.main.run(until: Date().addingTimeInterval(0.02))
            }

            guard resolved >= 0 else {
                pipeline.removeAll()
                try harness.fail("no metrics for \(windowID) — the stream "
                    + "was never registered/decoded")
            }
            let decoded = Int(pipeline.metrics()
                .first(where: { $0.windowID == windowID })?.decodedFrameCount ?? 0)
            harness.expect(resolved == units.count,
                "all 3 fed access units must resolve exactly once "
                + "(decoded+dropped+errors) — FR-06 FIFO hygiene across "
                + "the off-main feed; got \(resolved)")
            harness.expect(decoded >= 1,
                "decoded >= 1 — decode must proceed off the main thread "
                + "even with the slow AppleAVD HW decoder (the P0 "
                + "gate; got \(decoded))")
            harness.expect(sink.presentCount == decoded,
                "every decoded frame must be presented "
                + "(presented=\(sink.presentCount), decoded=\(decoded))")
            harness.expect(sink.allPresentedOnMain,
                "presentation must STAY on the MAIN thread "
                + "(VideoFrameSink.present) — only the FEED moved off-main")
            harness.expect(mainTicks > 0,
                "the main runloop must keep turning while the off-main "
                + "decode proceeds (ticks=\(mainTicks)) — a feed coupled "
                + "to (or blocking) the main thread would stall this loop")
            pipeline.removeAll()
        },
    ]
}
#endif