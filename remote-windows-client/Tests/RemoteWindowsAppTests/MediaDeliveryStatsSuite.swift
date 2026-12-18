// DEBUG-ONLY (packet P8b, role C-PERF): regression guards for the
// CLIENT delivery + integrity telemetry (packet-loss / retransmit
// observability, design note `p8_packet_loss_design.md` §5/§6.3/§9).
//
// Feature: the macOS Client gains an ADDITIVE delivery + integrity
// telemetry surface — `MediaDeliveryStats` (per connection epoch):
// `frames_received`/`gaps` expose the EXISTING per-stream
// `MediaStreamState` `frameCount`/`gapCount`; the integrity counters
// count the §9.6 typed-close family (GCM-auth failures, malformed
// headers, unknown streams — pre-fix: typed close reasons only,
// UNCOUNTED). The App target logs them to os_log (the client's ONLY
// log surface — no client file log) at a BOUNDED cadence (~2 s while
// a channel is open + the final summary at close).
//
// BOUNDARIES (design note §3/§7 — anti-conflation + no wire change):
// - the four counter families (obsolete drops / gaps / TCP
//   retransmits / integrity errors) stay DISTINCT named families —
//   NO merged "packet loss" number anywhere;
// - `packetCounter` (the GCM nonce driver) is NOT exposed and NOT
//   repurposed;
// - zero protocol/wire change (the canonical proto is untouched).
//
// WHY THIS SPLIT (seam-then-flip + house source-shape pins):
// - The stats surface + the counting live in RemoteWindowsCore
//   (importable by this runner) → GENUINE BEHAVIORAL cases against
//   the REAL loopback receive path (the FakeMediaServer pattern).
//   The RED commit lands the minimal seam (`MediaDeliveryStats` API +
//   `MediaChannel.deliveryStats`/`deliverySnapshot()` with the
//   pre-fix behavior: the delivery counters are never exposed and
//   the integrity counters are never fed); the T5/T6 cases fail at
//   RUNTIME for exactly that symptom while the suite COMPILES (house
//   rule: RED in a compiling configuration — a test pinning a
//   not-yet-existing API would fail to compile, which is NOT a RED).
//   The fix commit wires the exposure + the counting.
// - The App-target os_log wiring CANNOT be imported by the test
//   runner (Package.swift: the runner depends ONLY on
//   RemoteWindowsCore) and needs a live display — that contract is
//   pinned with the house SOURCE-SHAPE method (VideoCropModeSuite /
//   FullScreenExitRestoreSuite precedent; a moved/removed site
//   FAILS the pin rather than silently skipping).
//
// CASES:
// 1. deliveryStatsSnapshotCountsFramesAndGaps — T5 (design note
//    §6.3): the loopback receive path delivers N frames on two
//    streams with ONE deliberate frame_seq gap → the snapshot
//    reports frames_received/gaps per stream (the EXISTING counters
//    exposed), the log detail carries the machine-readable tokens,
//    and a FRESH connection epoch resets the counters (the deltas
//    align to epoch boundaries — mirrors the Host's per-Conn reset).
// 2. integrityErrorsAreTypedAndCountedNotLost — T6 (design note
//    §6.3): a corrupted GCM tag + a malformed header + an unknown
//    stream → the typed §9.6 ClosedReason STILL fires AND the NEW
//    integrity counter increments, kept DISTINCT from the
//    gap/received counters (never merged, never "loss").
// 3. deliveryStatsPerStreamLogFieldsAreBounded — risk #4 (design
//    note §9 item 4): the per-stream log surface is bounded
//    (<= 8 entries — the Host's kMaxPerStreamStats mirror — + the
//    capped marker); the totals still count every stream.
// 4. mediaTelemetryIsWiredIntoAppController — source-shape pin:
//    the os.log wiring (bounded ~2 s sampling + the final summary
//    with the typed reason; counters/machine IDs only).
//
// MUST NOT CLAIM (design note §6.4): no case here claims to have
// induced REAL TCP loss/retransmission (loopback cannot — §4.5);
// the distinction tests prove counter SEMANTICS and seam plumbing
// only — live-LAN numbers come from the Area-4 evidence run only.
#if DEBUG
import Foundation
import Network
@testable import RemoteWindowsCore

enum MediaDeliveryStatsSuite {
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

    /// Extract the body of the first function whose signature contains
    /// `signature` via depth-counted braces (line comments and string
    /// literals skipped). Returns nil when the signature or the
    /// matching close is absent — callers treat that as a pin failure
    /// (the site moved and must be re-pinned, not silently skipped).
    static func funcBody(_ source: String, signature: String) -> String? {
        guard let marker = source.range(of: signature) else { return nil }
        var idx = marker.upperBound
        while idx < source.endIndex, source[idx] != "{" {
            idx = source.index(after: idx)
        }
        guard idx < source.endIndex else { return nil }
        var depth = 1
        var inString = false
        var inLineComment = false
        idx = source.index(after: idx)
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

    // MARK: fixture constants (the MediaStreamSuite pattern — a
    // distinct code so this suite's derived keys/streams are its own)

    static let code = "RWH-P8BSTATS"
    static let hostName = "LOOPBACK"
    static let sessionKeyHex = MediaKeys.sessionKey(code: code, hostName: hostName)
    static let windowA = "cccc1111-2222-3333-4444-55555555aaaa"
    static let windowB = "dddd1111-2222-3333-4444-55555555bbbb"

    static let cases: [Harness.Case] = [
        // MARK: T5 — the delivery snapshot (Core — behavioral)

        .case("deliveryStatsSnapshotCountsFramesAndGaps") {
            // T5 (design note §6.3): the NEW client delivery-stats
            // snapshot reports frames_received + gaps per stream from
            // the REAL loopback receive path, and a FRESH connection
            // epoch resets them (the deltas align to epoch boundaries
            // — mirrors the Host's per-Conn reset, RW-H-023).
            let sessionKey = MediaKeys.rawSessionKey(code: code, hostName: hostName)
            let server = FakeMediaServer(mode: .accept(sessionKey: sessionKey))
            try server.start()
            defer { server.stop() }

            // Client-side stream registration (control-channel stand-in).
            let state = MediaStreamState(sessionKeyHex: sessionKeyHex)
            _ = try state.register(windowID: windowA)
            _ = try state.register(windowID: windowB)

            // Server side: the same §9.3 derivations + per-stream
            // ciphers (the MediaStreamSuite pattern).
            let cipherA = MediaStreamCipher(
                keyData: try MediaKeys.mediaKey(sessionKeyHex: sessionKeyHex,
                                                windowID: windowA),
                noncePrefix: try MediaKeys.noncePrefix(sessionKeyHex: sessionKeyHex,
                                                       windowID: windowA))
            let cipherB = MediaStreamCipher(
                keyData: try MediaKeys.mediaKey(sessionKeyHex: sessionKeyHex,
                                                windowID: windowB),
                noncePrefix: try MediaKeys.noncePrefix(sessionKeyHex: sessionKeyHex,
                                                       windowID: windowB))

            // Frame plan: A: 0 (keyframe), 1, 2, 4, 5 — ONE deliberate
            // gap (seq 3 never arrives → exactly 1 gap). B: 0
            // (keyframe), 1 — no gap. The seal counters auto-increment
            // per packet in order (NOT the header frame_seq — RW-C-005).
            let plan: [(windowID: String, cipher: MediaStreamCipher,
                        seq: UInt32, keyframe: Bool)] = [
                (windowA, cipherA, 0, true),
                (windowA, cipherA, 1, false),
                (windowA, cipherA, 2, false),
                (windowA, cipherA, 4, false),
                (windowA, cipherA, 5, false),
                (windowB, cipherB, 0, true),
                (windowB, cipherB, 1, false),
            ]
            var stream = Data()
            for (i, frame) in plan.enumerated() {
                let plaintext = Data((0..<32).map { UInt8(($0 &* 7) &+ i) })
                let ct = try frame.cipher.seal(plaintext)
                let header = MediaHeader(
                    streamId: MediaFraming.streamID(forWindowID: frame.windowID),
                    flags: frame.keyframe ? MediaFraming.flagKeyframe : 0,
                    frameSeq: frame.seq,
                    payloadLen: UInt32(ct.count))
                stream.append(header.serialize())
                stream.append(ct)
            }

            server.onChannelOpen = { conn in
                conn.send(content: stream,
                          completion: .contentProcessed { _ in })
            }

            var received = 0
            let lock = NSLock()
            let channel = MediaChannel(host: "127.0.0.1",
                                       port: Int(server.port),
                                       sessionKey: sessionKey, state: state)
            channel.onFrame = { _ in
                lock.lock(); received += 1; lock.unlock()
            }
            channel.connect()

            harness.expect(waitUntil(timeout: 15, "7 frames delivered") {
                lock.lock()
                let n = received
                lock.unlock()
                return n >= 7
            }, "all 7 planned frames must arrive before the snapshot is read")

            // The snapshot: per-stream delivery counters — the EXISTING
            // frameCount/gapCount EXPOSED; frames_received and gaps
            // per stream; the integrity counters still 0 (this epoch
            // has no integrity error).
            let snapshot = channel.deliverySnapshot()
            harness.expectEqual(snapshot.streams.count, 2,
                                "both registered streams appear in the delivery snapshot")
            if let a = snapshot.streams.first(where: { $0.windowID == windowA }) {
                harness.expectEqual(a.framesReceived, 5,
                                    "window A frames_received == 5 (every GCM-open packet — the EXISTING frameCount exposed, not repurposed)")
                harness.expectEqual(a.gaps, 1,
                                    "window A gaps == 1 (the deliberate seq-3 discontinuity — a producer-side drop/resync signal, NEVER packet loss)")
            } else {
                try harness.fail("window A missing from the delivery snapshot — pre-fix the delivery counters are never exposed")
            }
            if let b = snapshot.streams.first(where: { $0.windowID == windowB }) {
                harness.expectEqual(b.framesReceived, 2,
                                    "window B frames_received == 2")
                harness.expectEqual(b.gaps, 0,
                                    "window B gaps == 0 (no discontinuity)")
            } else {
                try harness.fail("window B missing from the delivery snapshot")
            }
            harness.expectEqual(snapshot.integrityGcmAuthFailures, 0,
                                "the GCM-auth integrity counter stays 0 in a clean epoch")
            harness.expectEqual(snapshot.integrityMalformedHeaders, 0,
                                "the malformed-header integrity counter stays 0 in a clean epoch")
            harness.expectEqual(snapshot.integrityUnknownStreams, 0,
                                "the unknown-stream integrity counter stays 0 in a clean epoch")

            // The os_log detail: bounded key=value machine surface —
            // counters + machine IDs ONLY (content policy), the exact
            // tokens the E2E evidence harness greps.
            let detail = snapshot.logDetail
            harness.expect(detail.contains("frames_received=7"),
                           "the log detail carries the frames_received total (7 = 5 + 2) — got: \(detail)")
            harness.expect(detail.contains("gaps=1"),
                           "the log detail carries the gaps total — got: \(detail)")
            harness.expect(detail.contains("stream_frames.\(windowA)=5"),
                           "the log detail carries the per-stream frames field — got: \(detail)")
            harness.expect(detail.contains("stream_gaps.\(windowA)=1"),
                           "the log detail carries the per-stream gaps field — got: \(detail)")
            harness.expect(detail.contains("integrity_gcm_auth_failures=0")
                           && detail.contains("integrity_malformed_headers=0")
                           && detail.contains("integrity_unknown_streams=0"),
                           "the log detail carries the DISTINCT integrity family fields — got: \(detail)")

            // EPOCH RESET (design note §2.3/§9 item 5): a reconnect
            // builds a FRESH channel + FRESH stream state — the new
            // epoch's counters start at 0 and count ONLY their own
            // epoch (the old epoch's snapshot is unaffected; the
            // deltas align to epoch boundaries).
            let server2 = FakeMediaServer(mode: .accept(sessionKey: sessionKey))
            try server2.start()
            defer { server2.stop() }
            let state2 = MediaStreamState(sessionKeyHex: sessionKeyHex)
            _ = try state2.register(windowID: windowA)
            let cipherA2 = MediaStreamCipher(
                keyData: try MediaKeys.mediaKey(sessionKeyHex: sessionKeyHex,
                                                windowID: windowA),
                noncePrefix: try MediaKeys.noncePrefix(sessionKeyHex: sessionKeyHex,
                                                       windowID: windowA))
            var stream2 = Data()
            for (i, seq) in [UInt32(0), UInt32(1)].enumerated() {
                // &* 3 (NOT &* 11): the payload byte expression must
                // stay within UInt8 (31*3+1 = 94) — the house pattern's
                // overflow bound.
                let plaintext = Data((0..<32).map { UInt8(($0 &* 3) &+ i) })
                let ct = try cipherA2.seal(plaintext)
                let header = MediaHeader(
                    streamId: MediaFraming.streamID(forWindowID: windowA),
                    flags: i == 0 ? MediaFraming.flagKeyframe : 0,
                    frameSeq: seq,
                    payloadLen: UInt32(ct.count))
                stream2.append(header.serialize())
                stream2.append(ct)
            }
            server2.onChannelOpen = { conn in
                conn.send(content: stream2,
                          completion: .contentProcessed { _ in })
            }
            var received2 = 0
            let lock2 = NSLock()
            let channel2 = MediaChannel(host: "127.0.0.1",
                                        port: Int(server2.port),
                                        sessionKey: sessionKey, state: state2)
            channel2.onFrame = { _ in
                lock2.lock(); received2 += 1; lock2.unlock()
            }
            channel2.connect()

            harness.expect(waitUntil(timeout: 15, "epoch-2 frames delivered") {
                lock2.lock()
                let n = received2
                lock2.unlock()
                return n >= 2
            }, "the fresh epoch must deliver its own frames")

            let snapshot2 = channel2.deliverySnapshot()
            if let a2 = snapshot2.streams.first(where: { $0.windowID == windowA }) {
                harness.expectEqual(a2.framesReceived, 2,
                                    "the fresh epoch starts at 0 and counts ONLY its own frames (no leak from epoch 1)")
                harness.expectEqual(a2.gaps, 0,
                                    "the fresh epoch's gap counter is unaffected by epoch 1")
            } else {
                try harness.fail("window A missing from the epoch-2 snapshot")
            }
            harness.expectEqual(snapshot2.integrityGcmAuthFailures, 0,
                                "the fresh epoch's integrity counters start at 0")

            // The OLD epoch's snapshot is unaffected by the new one
            // (per-epoch objects — the deltas align to epoch
            // boundaries, design note §9 item 5).
            harness.expectEqual(snapshot.streams.count, 2,
                                "epoch 1's snapshot is unchanged after epoch 2 ran")
        },

        // MARK: T6 — the integrity family (Core — behavioral)

        .case("integrityErrorsAreTypedAndCountedNotLost") {
            // T6 (design note §6.3): the §9.6 integrity family is
            // TYPED (the close reasons still fire) AND COUNTED — and
            // the integrity counters stay DISTINCT from the
            // gap/received families (anti-conflation: never merged,
            // never "loss"). Three phases, each its own connection
            // epoch (every integrity error ends the epoch by design).
            let sessionKey = MediaKeys.rawSessionKey(code: code, hostName: hostName)

            // --- Phase (a): a corrupted GCM tag --------------------
            // One VALID frame (seq 0) + one packet whose ciphertext
            // byte is flipped (the GCM tag check MUST fail). The
            // typed .authenticationFailed close must STILL fire AND
            // the NEW integrity counter must increment; the valid
            // frame stays counted as received, the corrupted one is
            // counted NEITHER as received NOR as a gap.
            let serverA = FakeMediaServer(mode: .accept(sessionKey: sessionKey))
            try serverA.start()
            defer { serverA.stop() }
            let stateA = MediaStreamState(sessionKeyHex: sessionKeyHex)
            _ = try stateA.register(windowID: windowA)
            let cipherA = MediaStreamCipher(
                keyData: try MediaKeys.mediaKey(sessionKeyHex: sessionKeyHex,
                                                windowID: windowA),
                noncePrefix: try MediaKeys.noncePrefix(sessionKeyHex: sessionKeyHex,
                                                       windowID: windowA))
            var streamA = Data()
            for (i, spec) in [(UInt32(0), true), (UInt32(1), false)].enumerated() {
                let plaintext = Data((0..<32).map { UInt8(($0 &* 5) &+ i) })
                var ct = try cipherA.seal(plaintext)
                if i == 1 {
                    // Corrupt the ciphertext: the GCM tag check MUST
                    // fail (§9.6 authenticationFailed — never a crash,
                    // FR-13).
                    ct[0] ^= 0x01
                }
                let header = MediaHeader(
                    streamId: MediaFraming.streamID(forWindowID: windowA),
                    flags: spec.1 ? MediaFraming.flagKeyframe : 0,
                    frameSeq: spec.0,
                    payloadLen: UInt32(ct.count))
                streamA.append(header.serialize())
                streamA.append(ct)
            }
            serverA.onChannelOpen = { conn in
                conn.send(content: streamA,
                          completion: .contentProcessed { _ in })
            }
            var receivedA = 0
            let lockA = NSLock()
            var closedA = false
            var reasonA: MediaChannel.ClosedReason?
            let channelA = MediaChannel(host: "127.0.0.1",
                                        port: Int(serverA.port),
                                        sessionKey: sessionKey, state: stateA)
            channelA.onFrame = { _ in
                lockA.lock(); receivedA += 1; lockA.unlock()
            }
            channelA.onClosed = { reason in
                closedA = true
                reasonA = reason
            }
            channelA.connect()

            harness.expect(waitUntil(timeout: 15, "typed authenticationFailed close") {
                closedA
            }, "the corrupted GCM tag must close the channel with the typed reason")
            lockA.lock()
            let receivedCountA = receivedA
            lockA.unlock()
            harness.expectEqual(receivedCountA, 1,
                                "the valid frame before the corruption is delivered (and counted)")
            switch reasonA {
            case .authenticationFailed(let streamID):
                harness.expectEqual(streamID,
                                    MediaFraming.streamID(forWindowID: windowA),
                                    "the typed §9.6 authenticationFailed close STILL fires with the stream id")
            default:
                try harness.fail("expected authenticationFailed close, got \(String(describing: reasonA))")
            }
            harness.expectEqual(channelA.state, MediaChannel.State.closed,
                                "the channel is closed after the integrity error")
            let snapshotA = channelA.deliverySnapshot()
            harness.expectEqual(snapshotA.integrityGcmAuthFailures, 1,
                                "the NEW GCM-auth integrity counter increments (pre-fix: typed-close-only, uncounted)")
            harness.expectEqual(snapshotA.integrityMalformedHeaders, 0,
                                "the GCM family stays DISTINCT from the malformed-header family")
            harness.expectEqual(snapshotA.integrityUnknownStreams, 0,
                                "the GCM family stays DISTINCT from the unknown-stream family")
            if let a = snapshotA.streams.first(where: { $0.windowID == windowA }) {
                harness.expectEqual(a.framesReceived, 1,
                                    "the corrupted packet is NOT counted as received (it never passed GCM open) — the families stay distinct")
                harness.expectEqual(a.gaps, 0,
                                    "the corrupted packet is NOT counted as a gap (the integrity family is distinct from the gap family)")
            } else {
                try harness.fail("window A missing from the phase-(a) snapshot")
            }

            // --- Phase (b): a malformed §9.4 header -----------------
            // Bad magic → the typed .malformedHeader close STILL fires
            // AND the NEW malformed-header counter increments; NO
            // frame is counted (received/gaps stay 0).
            let serverB = FakeMediaServer(mode: .accept(sessionKey: sessionKey))
            try serverB.start()
            defer { serverB.stop() }
            let stateB = MediaStreamState(sessionKeyHex: sessionKeyHex)
            _ = try stateB.register(windowID: windowA)
            var malformed = Data([0xFF])   // bad magic
            malformed.append(Data(repeating: 0, count: MediaFraming.headerBytes - 1))
            malformed.append(Data([0x00, 0x00]))
            serverB.onChannelOpen = { conn in
                conn.send(content: malformed,
                          completion: .contentProcessed { _ in })
            }
            var closedB = false
            var reasonB: MediaChannel.ClosedReason?
            let channelB = MediaChannel(host: "127.0.0.1",
                                        port: Int(serverB.port),
                                        sessionKey: sessionKey, state: stateB)
            channelB.onClosed = { reason in
                closedB = true
                reasonB = reason
            }
            channelB.connect()

            harness.expect(waitUntil(timeout: 15, "typed malformedHeader close") {
                closedB
            }, "the malformed header must close the channel with the typed reason")
            switch reasonB {
            case .malformedHeader:
                harness.expect(true,
                               "the typed §9.6 malformedHeader close STILL fires")
            default:
                try harness.fail("expected malformedHeader close, got \(String(describing: reasonB))")
            }
            let snapshotB = channelB.deliverySnapshot()
            harness.expectEqual(snapshotB.integrityMalformedHeaders, 1,
                                "the NEW malformed-header integrity counter increments (pre-fix: typed-close-only, uncounted)")
            harness.expectEqual(snapshotB.integrityGcmAuthFailures, 0,
                                "the malformed-header family stays DISTINCT from the GCM family")
            harness.expectEqual(snapshotB.integrityUnknownStreams, 0,
                                "the malformed-header family stays DISTINCT from the unknown-stream family")
            if let a = snapshotB.streams.first(where: { $0.windowID == windowA }) {
                harness.expectEqual(a.framesReceived, 0,
                                    "a malformed header counts NO frame (the integrity family is distinct from received)")
                harness.expectEqual(a.gaps, 0,
                                    "a malformed header counts NO gap (the integrity family is distinct from gaps)")
            } else {
                try harness.fail("window A missing from the phase-(b) snapshot")
            }

            // --- Phase (c): a packet for an unregistered stream -----
            // stream_id with no registered window → the typed
            // .unknownStream close STILL fires AND the NEW
            // unknown-stream counter increments.
            let serverC = FakeMediaServer(mode: .accept(sessionKey: sessionKey))
            try serverC.start()
            defer { serverC.stop() }
            let stateC = MediaStreamState(sessionKeyHex: sessionKeyHex)
            _ = try stateC.register(windowID: windowA)   // only A registered
            let foreignID = UInt16(0xBEEF)   // not streamID(windowA)
            var packetC = MediaHeader(streamId: foreignID, frameSeq: 0,
                                      payloadLen: 3).serialize()
            packetC.append(Data([0x01, 0x02, 0x03]))
            serverC.onChannelOpen = { conn in
                conn.send(content: packetC,
                          completion: .contentProcessed { _ in })
            }
            var closedC = false
            var reasonC: MediaChannel.ClosedReason?
            let channelC = MediaChannel(host: "127.0.0.1",
                                        port: Int(serverC.port),
                                        sessionKey: sessionKey, state: stateC)
            channelC.onClosed = { reason in
                closedC = true
                reasonC = reason
            }
            channelC.connect()

            harness.expect(waitUntil(timeout: 15, "typed unknownStream close") {
                closedC
            }, "the unknown stream must close the channel with the typed reason")
            switch reasonC {
            case .unknownStream(let id):
                harness.expectEqual(id, foreignID,
                                    "the typed §9.6 unknownStream close STILL fires with the stream id")
            default:
                try harness.fail("expected unknownStream close, got \(String(describing: reasonC))")
            }
            let snapshotC = channelC.deliverySnapshot()
            harness.expectEqual(snapshotC.integrityUnknownStreams, 1,
                                "the NEW unknown-stream integrity counter increments (pre-fix: typed-close-only, uncounted)")
            harness.expectEqual(snapshotC.integrityGcmAuthFailures, 0,
                                "the unknown-stream family stays DISTINCT from the GCM family")
            harness.expectEqual(snapshotC.integrityMalformedHeaders, 0,
                                "the unknown-stream family stays DISTINCT from the malformed-header family")
            if let a = snapshotC.streams.first(where: { $0.windowID == windowA }) {
                harness.expectEqual(a.framesReceived, 0,
                                    "an unknown-stream packet counts NO frame")
                harness.expectEqual(a.gaps, 0,
                                    "an unknown-stream packet counts NO gap")
            } else {
                try harness.fail("window A missing from the phase-(c) snapshot")
            }
        },

        // MARK: the bounded log surface (Core — behavioral)

        .case("deliveryStatsPerStreamLogFieldsAreBounded") {
            // Risk #4 (design note §9 item 4): the per-stream log
            // surface is BOUNDED — <= 8 per-stream entries (the
            // Host's kMaxPerStreamStats cap mirrored) + a
            // stream_stats_capped marker; the totals still count
            // EVERY stream. Pure Core (no loopback needed): the
            // counters stay 0 — the cap is about the ENTRY count.
            let state = MediaStreamState(sessionKeyHex: sessionKeyHex)
            for i in 0..<10 {
                _ = try state.register(windowID: String(
                    format: "eeee0000-0000-4000-8000-00000000%04d", i))
            }
            let stats = MediaDeliveryStats()
            let detail = stats.snapshot(streamState: state).logDetail
            harness.expect(detail.contains("streams=10"),
                           "the streams total counts every registered stream — got: \(detail)")
            harness.expect(detail.contains("stream_stats_capped=10"),
                           "the per-stream fields are capped (the Host's kMaxPerStreamStats mirror) + the capped marker — got: \(detail)")
            let frameFields = detail.components(separatedBy: "stream_frames.").count - 1
            harness.expectEqual(frameFields, 8,
                                "exactly 8 per-stream frames fields (the bounded surface)")
        },

        // MARK: App-target wiring (house SOURCE-SHAPE pins — the runner
        // cannot import the App executable target; see the header)

        .case("mediaTelemetryIsWiredIntoAppController") {
            // The os_log wiring (the client's ONLY log surface — no
            // client file log): bounded ~2 s sampling while a channel
            // is open + the final summary at close with the typed
            // reason; counters + machine IDs ONLY (content policy).
            guard let source = sourceFile(
                "Sources/RemoteWindowsApp/App/AppController.swift") else {
                try harness.fail("AppController.swift not found — re-pin the P8b telemetry wiring (the site moved)")
            }
            harness.expect(source.contains("import os.log"),
                           "the App target must import os.log (the client's only log surface); pre-fix no telemetry wiring exists")
            harness.expect(source.contains("category: \"MediaDelivery\""),
                           "the telemetry Logger must use a dedicated category; pre-fix no telemetry Logger exists")
            harness.expect(source.contains("media.channel_open"),
                           "the epoch-start marker must be logged (anti-conflation rule 3: the client logs channel open/close with the typed reason); pre-fix absent")
            harness.expect(source.contains("media.channel_close"),
                           "the epoch-end marker must be logged; pre-fix absent")
            harness.expect(source.contains("media.delivery_stats"),
                           "the bounded delivery-stats event must be logged; pre-fix absent")
            guard let buildBody = funcBody(source,
                                           signature: "func buildMediaChannel(") else {
                try harness.fail("buildMediaChannel not found — re-pin the telemetry wiring (the site moved)")
            }
            harness.expect(buildBody.contains("startMediaStatsSampling(channel: channel)"),
                           "the channel open must start the bounded sampling; pre-fix no sampling exists")
            harness.expect(buildBody.contains("media.channel_close"),
                           "the channel close must log the FINAL summary with the typed reason; pre-fix absent")
            harness.expect(buildBody.contains("stopMediaStatsSampling(for: channel)"),
                           "the channel close must stop the sampling; pre-fix absent")
            guard let samplingBody = funcBody(source,
                                              signature: "func startMediaStatsSampling(") else {
                try harness.fail("startMediaStatsSampling not found — re-pin the telemetry wiring (the site moved)")
            }
            harness.expect(samplingBody.contains("Timer(timeInterval: 2.0"),
                           "the sampling cadence must be BOUNDED (~2 s — design note §9 item 4); pre-fix no sampler exists")
            harness.expect(samplingBody.contains("deliverySnapshot()"),
                           "the sampler must read the NEW delivery-stats snapshot; pre-fix absent")
        },
    ]
}
#endif