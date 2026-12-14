// DEBUG-ONLY (task FIX-DECODE-THROUGHPUT-P1, role C-MEDIA): pin/regression
// guards for the P1 decode-throughput fix. The P0 fix (FIX-DECODE-OFF-MAIN,
// merged) moved the decode FEED off the main thread onto ONE shared serial
// queue, which fixed the runloop freeze but left TWO throughput defects,
// plus a misleading error count:
//
// 1. The VT session was created with a nil decoderSpecification = the VT
//    DEFAULT, which on this build selects the macOS AppleAVD/
//    VTDecoderXPCService HARDWARE path — pathological (0.13-19 fps,
//    14-21 s warmup, 40 s blocks; the P0 off-main feed was a workaround for
//    its backpressure). Software decode measured 29.35 fps @1280x666, first
//    decode 68-137 ms, 0 errors, 300/300 32BGRA presented — 7.8x faster
//    with 10-16x headroom at ~6% of one core. FIX: default to a software
//    decoderSpecification, with a REMOTEWINDOWS_FORCE_HW_DECODE env-var
//    escape hatch (value "1" restores the nil/VT-default HW path).
// 2. ONE shared serial decode queue is a head-of-line bottleneck — a slow
//    stream's VT backpressure stalls EVERY other window's feed (DIAG probe:
//    charmap longestStall 14846 ms -> 0 with per-stream queues). FIX: a
//    per-windowID registry of SERIAL queues (per-stream ordering preserved,
//    cross-window parallelism; each window owns a distinct
//    VTDecompressionSession/StreamSession — no shared VT state).
// 3. On a DPI/surface re-announce the VT session is released; every
//    non-keyframe before the next keyframe hit the §9.5 gate and counted as
//    a decode error (the gate's 0->7->35->92 error staircase) — a MISLEADING
//    count, not a decoder fault (the release is correct: SPS/PPS arrive
//    in-band with the next keyframe). FIX (approach (b)): reclassify those
//    frames as AWAITING-KEYFRAME (awaitingKeyframeCount), PRESERVING the
//    MediaReconnectSuite pin that a mid-GOP P on a genuinely FRESH session
//    (resetDecoders installs fresh StreamSessions, flag unset) still counts
//    as an error.
//
// Test-shape disclosure (as the P0 suite did): the App-side dispatch
// (case 2) is pinned at SOURCE level — the test target depends only on
// RemoteWindowsCore and CANNOT import the App executable target. The
// decoder-spec pin (case 1) is a source-shape pin here + a behavioral pin
// on VideoPipeline.decoderSpecification(environment:) added with the
// implementation. The re-announce reclassification (cases 3-4) is a GENUINE
// runtime discriminator: case 3 FAILS against the pre-fix shape (the error
// staircase -> decodeErrorCount becomes 1) and passes post-fix; case 4 is a
// regression guard pinning the MediaReconnectSuite contract (passes
// pre-fix AND post-fix by design).
#if DEBUG
import CoreVideo
import Foundation
import VideoToolbox
@testable import RemoteWindowsCore

enum VideoDecodeThroughputSuite {
    /// Locate VideoPipeline.swift via #filePath (compile-time absolute
    /// path — CWD-independent), mirroring VideoDecodeFeedSuite's
    /// appControllerSource().
    static func videoPipelineSource() -> String? {
        let testsDir = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
        let packageRoot = testsDir.deletingLastPathComponent()
            .deletingLastPathComponent()
        let url = packageRoot
            .appendingPathComponent("Sources/RemoteWindowsCore/Video/VideoPipeline.swift")
        return try? String(contentsOf: url, encoding: .utf8)
    }

    static let cases: [Harness.Case] = [
        .case("decoderSpecificationDefaultsToSoftwareDecode") {
            // SOURCE-SHAPE PIN (compiles against the pre-fix source and
            // FAILS there: genuine discriminator — the software default must
            // not silently regress to nil/HW). The behavioral pin on the
            // decoderSpecification(environment:) seam is added with the
            // implementation.
            guard let source = videoPipelineSource() else {
                try harness.fail("cannot read VideoPipeline.swift via #filePath "
                    + "— the source-shape pin cannot run (re-pin, do not skip)")
            }
            harness.expect(!source.contains("decoderSpecification: nil"),
                "the VTDecompressionSessionCreate call site must NOT pass a "
                + "nil decoderSpecification (nil = the VT default = the "
                + "pathological AppleAVD HW path: 0.13-19 fps, 14-21 s "
                + "warmup, 40 s blocks)")
            harness.expect(source.contains("REMOTEWINDOWS_FORCE_HW_DECODE"),
                "the software-decode default must carry the documented "
                + "env-var escape hatch (REMOTEWINDOWS_FORCE_HW_DECODE) to "
                + "re-enable the hardware path")
            harness.expect(source.contains("kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder"),
                "the decoder specification must reference the SDK constant "
                + "kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder "
                + "(the software-decode switch)")
            // BEHAVIORAL PIN (post-fix): the seam is unit-testable via the
            // injectable environment. Default (no env var) = a software
            // specification with EnableHardwareAcceleratedVideoDecoder
            // FALSE; the escape hatch (value "1") = nil (VT/HW default).
            let defaultSpec = VideoPipeline.decoderSpecification(environment: [:])
            harness.expect(defaultSpec != nil,
                "default (no env var) must produce a SOFTWARE-decode "
                + "specification (not nil = the VT/HW default)")
            if let defaultSpec {
                let dict = defaultSpec as NSDictionary
                let raw = dict.object(
                    forKey: kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder)
                harness.expect(raw != nil,
                    "the specification must set "
                    + "kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder")
                harness.expectEqual((raw as? NSNumber)?.boolValue ?? true, false,
                    "EnableHardwareAcceleratedVideoDecoder must be FALSE "
                    + "(software decode default — the AppleAVD HW path is "
                    + "pathological on this build: 0.13-19 fps, 14-21 s "
                    + "warmup, 40 s blocks)")
            }
            harness.expect(
                VideoPipeline.decoderSpecification(
                    environment: ["REMOTEWINDOWS_FORCE_HW_DECODE": "1"]) == nil,
                "REMOTEWINDOWS_FORCE_HW_DECODE=*** escape hatch must "
                + "restore the VT default (nil specification = "
                + "hardware-preferred) for A/B measurement")
            // Call-site shape: production session creation routes through
            // the seam (not a literal nil).
            harness.expect(source.contains("decoderSpecification: VideoPipeline.decoderSpecification()"),
                "the VTDecompressionSessionCreate call site must pass the "
                + "decoderSpecification seam (not a literal nil)")
        },
        .case("appControllerDecodeFeedUsesPerStreamSerialQueues") {
            // SOURCE-SHAPE PIN (the test target CANNOT import the App
            // executable target — same disclosure as the P0 suite). GENUINE
            // DISCRIMINATOR: fails against the pre-fix shape (ONE shared
            // decode queue), passes post-fix (per-windowID serial queue
            // registry + teardown cleanup).
            guard let source = VideoDecodeFeedSuite.appControllerSource() else {
                try harness.fail("cannot read AppController.swift via #filePath "
                    + "— the source-shape pin cannot run (re-pin, do not skip)")
            }
            guard let body = VideoDecodeFeedSuite.onFrameBody(source) else {
                try harness.fail("channel.onFrame handler not found in "
                    + "AppController.swift — the dispatch site moved; re-pin")
            }
            harness.expect(!source.contains("private let decodeQueue = DispatchQueue"),
                "the single shared decode-queue declaration must be GONE "
                + "(replaced by the per-windowID registry)")
            harness.expect(source.contains("[String: DispatchQueue]"),
                "a per-windowID decode-queue registry must exist")
            harness.expect(body.contains("decodeQueue(for: frame.windowID)"),
                "onFrame must dispatch each window's feed onto ITS OWN "
                + "serial queue (decodeQueue(for: frame.windowID)) — one "
                + "shared queue head-of-line-stalls every stream behind a "
                + "slow one's VT backpressure")
            harness.expect(body.contains(".async") && body.contains("pipeline.feed"),
                "onFrame must still dispatch pipeline.feed asynchronously "
                + "(the P0 off-main contract)")
            harness.expect(!body.contains("DispatchQueue.main"),
                "the feed must NOT hop onto the main thread (the P0 contract)")
            // Every decode-labelled queue declaration must be SERIAL
            // (per-stream frame ordering into the VT session depends on it).
            var serialFound = false
            for line in source.split(separator: "\n") {
                guard line.contains("DispatchQueue(label:") else { continue }
                let lower = line.lowercased()
                guard lower.contains("decode") else { continue }
                harness.expect(!lower.contains(".concurrent"),
                    "the per-stream decode queue must be SERIAL (a "
                    + "concurrent queue would reorder frames into the VT "
                    + "session): \(line.trimmingCharacters(in: .whitespaces))")
                serialFound = true
            }
            harness.expect(serialFound,
                "a per-stream serial decode queue declaration must exist")
            harness.expect(source.contains("removeDecodeQueue(windowID:"),
                "window teardown must remove the stream's queue (the "
                + "registry must not grow unboundedly)")
            harness.expect(source.contains("removeAllDecodeQueues()"),
                "media-channel / session stop must clear the queue registry")
        },
        .case("reAnnouncedStreamReclassifiesKeyframeGateFrames") {
            // GENUINE RUNTIME DISCRIMINATOR: a re-announce
            // (register-on-existing) releases the VT session; the
            // pre-keyframe P-frames hitting the §9.5 gate must NOT count as
            // decode errors (the 0->7->35->92 staircase was a misleading
            // count, not a decoder fault). Against the pre-fix shape
            // decodeErrorCount becomes 1 here -> this case FAILS (genuine
            // RED). The frame is a non-keyframe with NO VT session: it is
            // rejected at the §9.5 keyframe gate BEFORE any NAL parsing /
            // VT work, so the payload content is never touched (no real
            // decode needed for this contract).
            let pipeline = VideoPipeline()
            let windowID = "p1-reannounce-reclass"
            pipeline.register(windowID: windowID)   // fresh stream
            pipeline.register(windowID: windowID)   // re-announce (releases session)
            pipeline.feed(windowID: windowID,
                          payload: Data([0, 0, 0, 1, 0x41, 0xAB]),
                          isKeyframe: false, frameSeq: 7)
            let m = pipeline.metrics().first(where: { $0.windowID == windowID })
            harness.expect(m != nil,
                "the stream must stay registered across a re-announce")
            harness.expectEqual(m?.decodeErrorCount ?? 99, 0,
                "a pre-keyframe P on a re-announce-RELEASED session must "
                + "NOT count as a decode error — approach (b) reclassifies "
                + "it as awaiting-keyframe (the error staircase was a "
                + "misleading count, not a decoder fault)")
            harness.expectEqual(m?.decodedFrameCount ?? 0, 0,
                "the reclassified frame must not decode")
            harness.expectEqual(m?.awaitingKeyframeCount ?? 0, 1,
                "the reclassified frame must increment the awaiting-keyframe "
                + "counter (approach (b) counts it instead of "
                + "decodeErrorCount)")
            pipeline.removeAll()
        },
        .case("freshSessionMidGopFrameStillCountsAsDecodeError") {
            // REGRESSION GUARD (passes pre-fix AND post-fix by design): the
            // MediaReconnectSuite contract at unit level. resetDecoders
            // installs FRESH StreamSessions with the awaiting-keyframe flag
            // UNSET, so a mid-GOP P on a genuinely fresh session STILL
            // counts as a decode error (§9.5; MediaReconnectSuite pins
            // decodeErrorCount == 1). The re-announce reclassification must
            // NOT leak into the fresh-session path.
            let pipeline = VideoPipeline()
            let windowID = "p1-fresh-midgop"
            pipeline.register(windowID: windowID)
            pipeline.resetDecoders()   // media-reconnect shape: fresh sessions
            pipeline.feed(windowID: windowID,
                          payload: Data([0, 0, 0, 1, 0x41, 0xAB]),
                          isKeyframe: false, frameSeq: 0)
            let m = pipeline.metrics().first(where: { $0.windowID == windowID })
            harness.expectEqual(m?.decodeErrorCount ?? 0, 1,
                "a mid-GOP P on a FRESH session must still count as a "
                + "decode error — the re-announce reclassification must NOT "
                + "leak into the fresh-session path (MediaReconnectSuite "
                + "decodeErrorCount == 1 pin)")
            pipeline.removeAll()
        },
    ]
}
#endif