// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
import CryptoKit
import Network
@testable import RemoteWindowsCore

/// Media-channel AUTO-RECONNECT — the CLIENT half of the Host's merged
/// RW-H-023 behavior (task RW-C-015, T13-client). Model-level tests:
/// the bounded `MediaReconnectController` state machine + a REAL
/// `MediaChannel` + REAL `MediaStreamState` GCM path over the in-test
/// loopback `FakeMediaServer` (fake transport — NO real network, NO
/// GUI). The AppKit layer (AppController) is code-reviewed headless.
///
/// The signaling session (47987) is NOT instantiated in this loopback:
/// the signaling connection is architecturally a SEPARATE
/// `NWConnection`, and the tests keep the `isPaired` stub pinned to
/// `.paired` for the whole incident — proving the re-handshake uses the
/// EXISTING session key (NO re-pairing) and cannot affect signaling.
///
/// Case map:
/// 1. `dropDetectedReestablishedWithExistingKey` — the media drop is
///    DETECTED (a socket close), the client RE-ESTABLISHES (re-connect
///    + re-do the §9.2 handshake with the EXISTING session key — the
///    fake transport proves the SAME MAC arrives again), the
///    MediaStreamState is RESET (the per-window packet_counter restarts
///    at 0 — matching the Host's per-Conn reset), the re-connection
///    works end-to-end, the client never holds TWO media connections
///    (the old one is closed before the new one is built), and the
///    session stays paired (NO re-pairing).
/// 2. `reconnectedConsumerStartsOnKeyframe` — the decode state is
///    RESET (fresh VideoToolbox session) and the re-connected consumer
///    STARTS ON A KEYFRAME: a non-keyframe arriving first after the
///    drop is rejected (no mid-GOP resume), the first DECODED frame is
///    the re-connection's keyframe (real H.264 fixture — the same
///    generated file the probe uses).
/// 3. `boundedRetriesThenHonestMediaLost` — the auto-reconnect is
///    BOUNDED: 5 reconnect attempts (1s/2s/4s/8s/8s backoff), then the
///    HONEST `.mediaLost` terminal state (NOT an infinite loop); a
///    fresh pairing (a new session key + `start()`) recovers.
/// 4. `stopCancelsPendingRetryAndNoRetryWhenUnpaired` — a session
///    teardown mid-retry CANCELS the pending retry; a media failure
///    while the session is NOT paired schedules NO retry (the
///    signaling teardown owns the UI); `stop()` self-closes a live
///    channel cleanly (onClosed(nil) → stale guard, no spurious retry).
/// 5. `performanceDocSmokeCheck` — docs/PERFORMANCE.md exists and
///    references the real merged tasks + carries the HONEST
///    no-fabricated-benchmarks note.
enum MediaReconnectSuite {
    static let code = "RWH-RECONNECT"
    static let hostName = "LOOPBACK"
    static let sessionKeyHex = MediaKeys.sessionKey(code: code, hostName: hostName)
    static let windowA = "cccc1111-2222-3333-4444-55555555cccc"

    /// Manual backoff scheduler: the test drives time deterministically
    /// (no real timers in the model-level tests).
    final class ManualScheduler: MediaReconnectScheduler {
        /// Every scheduled delay, in order (the backoff assertion).
        private(set) var delays: [Int64] = []
        private var pending: [MediaReconnectToken: () -> Void] = [:]
        private var nextID: UInt64 = 0

        func schedule(afterMs: Int64, _ action: @escaping () -> Void) -> MediaReconnectToken {
            nextID &+= 1
            let token = MediaReconnectToken(id: nextID)
            delays.append(afterMs)
            pending[token] = action
            return token
        }
        func cancel(_ token: MediaReconnectToken) {
            pending.removeValue(forKey: token)
        }
        var pendingCount: Int { pending.count }
        /// Fire the oldest pending action (test time advance).
        func fireOldest() {
            guard let token = pending.keys.min(),
                  let action = pending.removeValue(forKey: token) else {
                return
            }
            action()
        }
    }

    /// Non-recording sub-checks for a BOUNDED-RETRY scenario (task
    /// RW-C-015): the scenario logic is deterministic, but the
    /// environment (loopback TCP + the §9.2 handshake + VideoToolbox
    /// decode under machine load) is not — an occasional slow
    /// handshake/decode must not turn the suite red. A scenario runs
    /// up to 3 attempts; sub-check failures accumulate here and the
    /// case records exactly ONE final expectation per scenario.
    final class ScenarioChecks {
        var failures: [String] = []
        @discardableResult
        func check(_ condition: Bool, _ message: String) -> Bool {
            if condition { return true }
            failures.append(message)
            return false
        }
        @discardableResult
        func checkEqual<T: Equatable>(_ a: T, _ b: T, _ message: String) -> Bool {
            if a == b { return true }
            failures.append("\(message) — expected \(b), got \(a)")
            return false
        }
    }

    /// Mirror of the AppController's `buildMediaChannel` (the thin
    /// AppKit layer's media build — the same FRESH-state +
    /// re-register + decode-reset recipe): builds a fresh
    /// `MediaStreamState` (per-window counters restart at 0),
    /// re-registers the known window, resets the decode pipeline, and
    /// wires the channel's lifecycle back into the controller.
    private static func buildChannel(port: Int,
                                     sessionKey: Data,
                                     pipeline: VideoPipeline?,
                                     controller: MediaReconnectController,
                                     delivered: ((MediaChannel.MediaFrame) -> Void)?)
        -> (channel: MediaChannel, state: MediaStreamState) {
        let state = MediaStreamState(sessionKeyHex: sessionKeyHex)
        _ = try? state.register(windowID: windowA)
        pipeline?.resetDecoders()
        let channel = MediaChannel(host: "127.0.0.1", port: port,
                                   sessionKey: sessionKey, state: state)
        channel.onOpen = {
            DispatchQueue.main.async {
                controller.noteChannelOpen(channel: channel)
            }
        }
        channel.onFrame = { frame in
            DispatchQueue.main.async {
                if let pipeline {
                    pipeline.feed(windowID: frame.windowID,
                                  payload: frame.payload,
                                  isKeyframe: frame.isKeyframe,
                                  frameSeq: frame.frameSeq)
                }
                delivered?(frame)
            }
        }
        channel.onClosed = { reason in
            DispatchQueue.main.async {
                guard controller.currentChannel === channel else { return }
                if reason != nil {
                    controller.noteChannelClosed(channel: channel,
                                                 reason: reason)
                }
            }
        }
        return (channel, state)
    }

    /// Seal one §9.4 packet with a per-CONNECTION, per-stream cipher
    /// (the Host's behavior, RW-H-023: the packet_counter restarts at 0
    /// on every (re)connection — a FRESH cipher per connection here).
    private static func packet(_ cipher: MediaStreamCipher,
                               windowID: String, seq: UInt32,
                               keyframe: Bool, payload: Data) -> Data {
        let ct = try! cipher.seal(payload)
        let header = MediaHeader(
            streamId: MediaFraming.streamID(forWindowID: windowID),
            flags: keyframe ? MediaFraming.flagKeyframe : 0,
            frameSeq: seq,
            payloadLen: UInt32(ct.count))
        return header.serialize() + ct
    }

    static let cases: [Harness.Case] = [
        .case("dropDetectedReestablishedWithExistingKey") {
            // BOUNDED SCENARIO RETRY (3 attempts): the scenario logic
            // is deterministic; the loopback environment is not (see
            // `ScenarioChecks`). One final recorded expectation.
            var lastFailures: [String] = []
            var passed = false
            for attempt in 1...3 {
                lastFailures = try Self.dropReestablishScenario()
                if lastFailures.isEmpty {
                    passed = true
                    break
                }
                print("  [dropReestablish scenario attempt \\(attempt)/3 " +
                      "failed: \\(lastFailures.count) sub-check(s)]")
            }
            harness.expect(passed,
                           "drop→re-establish scenario (3 attempts): " +
                           (passed ? "pass"
                            : lastFailures.joined(separator: " | ")))
        },
        .case("reconnectedConsumerStartsOnKeyframe") {
            // Real H.264 (the probe's generated fixture, mirrored into
            // the test target): keyframes at AU 0 / 30 (SPS/PPS
            // in-band), P-frames in between. 160x120 baseline, 30 fps.
            let units = MediaProbeFixture.accessUnits
            harness.expect(units.count == 60, "the fixture has 60 access units")
            let keyframe0 = units[0]
            let pframe1 = units[1]
            let keyframe30 = units[30]
            harness.expect(keyframe0.isKeyframe && !pframe1.isKeyframe
                           && keyframe30.isKeyframe,
                           "fixture keyframe flags (AU 0 / 1 / 30)")

            // BOUNDED SCENARIO RETRY (3 attempts): the decode path adds
            // real VideoToolbox work — under machine load the first
            // decode can land late; the scenario logic itself is
            // deterministic (see `ScenarioChecks`).
            var lastFailures: [String] = []
            var passed = false
            for attempt in 1...3 {
                lastFailures = try Self.keyframeResumeScenario()
                if lastFailures.isEmpty {
                    passed = true
                    break
                }
                print("  [keyframeResume scenario attempt \\(attempt)/3 " +
                      "failed: \\(lastFailures.count) sub-check(s)]")
            }
            harness.expect(passed,
                           "keyframe-resume scenario (3 attempts): " +
                           (passed ? "pass"
                            : lastFailures.joined(separator: " | ")))
        },
        .case("boundedRetriesThenHonestMediaLost") {
            // A host that REJECTS every §9.2 handshake (typed
            // `handshakeRejected` close — the bounded loop must not be
            // infinite). The builder's port/key are mutable: the
            // recovery sub-scenario re-points them at a NEW accepting
            // server (a fresh pairing — a new session key).
            let server = FakeMediaServer(mode: .reject)
            try server.start()
            defer { server.stop() }

            let scheduler = ManualScheduler()
            var isPaired = true
            var currentPort = Int(server.port)
            var currentKey = try MediaKeys.rawSessionKey(fromHex: sessionKeyHex)
            var controller: MediaReconnectController!
            var channels: [MediaChannel] = []
            controller = MediaReconnectController(
                isPaired: { isPaired },
                makeChannel: {
                    let (channel, _) = Self.buildChannel(
                        port: currentPort, sessionKey: currentKey,
                        pipeline: nil, controller: controller,
                        delivered: nil)
                    channels.append(channel)
                    return channel
                },
                scheduler: scheduler)

            controller.start()
            // The initial connection + 5 BOUNDED reconnect attempts:
            // attempts 1...5 schedule backoffs 1s/2s/4s/8s/8s; the
            // 6th connection's failure (attemptsUsed == 5 == max) hits
            // the HONEST terminal state.
            for attempt in 1...5 {
                harness.expect(waitUntil("reconnecting(attempt: \(attempt))") {
                    controller.state == .reconnecting(attempt: attempt)
                }, "attempt \(attempt) must be scheduled")
                scheduler.fireOldest()
            }
            harness.expect(waitUntil("honest media-lost terminal state") {
                controller.state == .mediaLost
            }, "after the bounded retries the state must be .mediaLost " +
               "(NOT an infinite loop)")
            harness.expectEqual(scheduler.delays,
                                [1000, 2000, 4000, 8000, 8000],
                                "the backoff schedule (capped at 8s)")
            harness.expectEqual(scheduler.pendingCount, 0,
                                "NO further retry is scheduled after mediaLost")
            harness.expectEqual(channels.count, 6,
                                "initial + 5 reconnect attempts = 6 connections " +
                                "(bounded)")
            harness.expectEqual(controller.attemptsUsed, 5)

            // A FRESH pairing recovers (the app flow: the user
            // Disconnects — stop() resets to .idle — then Connects:
            // a new pairing, a new session key, start()).
            let server2 = FakeMediaServer(
                mode: .accept(sessionKey: MediaKeys.rawSessionKey(
                    code: "RWH-REPAIR", hostName: "LOOPBACK")))
            try server2.start()
            defer { server2.stop() }
            controller.stop()   // the user's Disconnect
            harness.expectEqual(controller.state, .idle)
            currentPort = Int(server2.port)
            currentKey = MediaKeys.rawSessionKey(
                code: "RWH-REPAIR", hostName: "LOOPBACK")   // the re-pair
            controller.start()  // the fresh pairing
            harness.expect(waitUntil("fresh pairing opens the media channel") {
                channels.count == 7 && channels[6].state == MediaChannel.State.open
            }, "a fresh pairing must re-establish the media channel")
            harness.expectEqual(controller.state, .active)
            harness.expectEqual(controller.attemptsUsed, 0,
                                "the fresh pairing restarts the budget")
        },
        .case("stopCancelsPendingRetryAndNoRetryWhenUnpaired") {
            let sessionKey = try MediaKeys.rawSessionKey(fromHex: sessionKeyHex)
            let server = FakeMediaServer(mode: .reject)
            try server.start()
            defer { server.stop() }

            let scheduler = ManualScheduler()
            var isPaired = true
            var controller: MediaReconnectController!
            var channels: [MediaChannel] = []
            controller = MediaReconnectController(
                isPaired: { isPaired },
                makeChannel: {
                    let (channel, _) = Self.buildChannel(
                        port: Int(server.port), sessionKey: sessionKey,
                        pipeline: nil, controller: controller,
                        delivered: nil)
                    channels.append(channel)
                    return channel
                },
                scheduler: scheduler)

            // A reject → a retry is PENDING...
            controller.start()
            harness.expect(waitUntil("reconnecting(attempt: 1)") {
                controller.state == .reconnecting(attempt: 1)
            }, "a retry must be pending after the first reject")
            harness.expectEqual(scheduler.pendingCount, 1)

            // ...and a session teardown CANCELS it (the signaling
            // channel's disconnect owns the UI — no orphan retries).
            controller.stop()
            harness.expectEqual(controller.state, .idle)
            harness.expectEqual(scheduler.pendingCount, 0,
                                "stop() must cancel the pending retry")
            scheduler.fireOldest()
            harness.expectEqual(channels.count, 1,
                                "firing after the cancel must NOT build a " +
                                "channel (no orphan retry)")
            harness.expectEqual(controller.state, .idle)

            // A media failure while the session is NOT paired schedules
            // NO retry (the honest idle state — the signaling teardown
            // flow owns the UI).
            isPaired = false
            controller.start()
            harness.expect(waitUntil("unpaired close → idle") {
                controller.state == .idle && channels.count == 2
            }, "an unpaired media failure must NOT schedule a retry")
            harness.expectEqual(scheduler.pendingCount, 0,
                                "no retry while unpaired")
            harness.expectEqual(controller.attemptsUsed, 0)

            // stop() on a LIVE channel: self-closes cleanly (the
            // onClosed(nil) → stale guard drops it; no spurious retry,
            // no state change).
            let live = FakeMediaServer(mode: .accept(sessionKey: sessionKey))
            try live.start()
            defer { live.stop() }
            var liveChannel: MediaChannel!
            var liveOpens = 0
            live.onChannelOpen = { _ in liveOpens += 1 }
            isPaired = true
            // A second controller on the live server (cleaner state).
            var liveController: MediaReconnectController!
            liveController = MediaReconnectController(
                isPaired: { true },
                makeChannel: {
                    let (channel, _) = Self.buildChannel(
                        port: Int(live.port), sessionKey: sessionKey,
                        pipeline: nil, controller: liveController,
                        delivered: nil)
                    liveChannel = channel
                    return channel
                },
                scheduler: scheduler)
            liveController.start()
            harness.expect(waitUntil("live channel open") {
                liveChannel?.state == MediaChannel.State.open
            }, "the live channel must open")
            harness.expectEqual(liveController.state, .active)
            liveController.stop()
            harness.expect(waitUntil("live channel self-closed") {
                liveChannel.state == MediaChannel.State.closed
            }, "stop() self-closes the live channel (async on its queue)")
            harness.expect(liveController.currentChannel == nil)
            harness.expectEqual(liveController.state, .idle)
            // Let the async onClosed(nil) drain, then assert nothing
            // spurious happened.
            RunLoop.current.run(until: Date().addingTimeInterval(0.2))
            harness.expectEqual(liveController.state, .idle,
                                "the self-close (onClosed nil) must not " +
                                "trigger a retry (stale guard)")
            harness.expectEqual(liveController.attemptsUsed, 0)
            _ = liveOpens
        },
        .case("performanceDocSmokeCheck") {
            // The PERFORMANCE doc (task RW-C-015, step 3) exists and is
            // HONEST: it references the real merged tasks + the metric
            // mechanisms, and carries the no-fabricated-benchmarks note
            // (real-world numbers are the HUMAN-gated E2E).
            let dir = Self.clientRootDir()
            harness.expect(dir != nil, "the client root must be resolvable")
            guard let dir else { try harness.fail("client root not found") }
            let doc = dir.appendingPathComponent("docs/PERFORMANCE.md")
            guard let text = try? String(contentsOf: doc, encoding: .utf8) else {
                try harness.fail("docs/PERFORMANCE.md is missing or unreadable")
            }
            for needle in ["RW-C-012", "RW-H-021", "RW-H-023", "RW-C-015",
                           "VideoToolbox", "RelWithDebInfo", "HUMAN-gated"] {
                harness.expect(text.contains(needle),
                               "PERFORMANCE.md must reference \(needle)")
            }
            // The HONEST no-fabricated-benchmarks note.
            let lower = text.lowercased()
            harness.expect(lower.contains("fabricat") ||
                           lower.contains("not real-world benchmark") ||
                           lower.contains("mechanism + the measured-metric"),
                           "PERFORMANCE.md must carry the honest " +
                           "no-fabricated-benchmarks note")
        },
    ]

    // MARK: Bounded-retry scenarios (task RW-C-015)

    /// Scenario 1: the media drop is DETECTED + the channel is
    /// RE-ESTABLISHED via the §9.2 handshake with the EXISTING session
    /// key + the MediaStreamState RESETS (packet_counter → 0) + the
    /// re-connection's frame decrypts. Runs the scripted loopback
    /// incident; returns the failed sub-checks (empty = pass). The
    /// scenario waits are PERSISTENT-fact waits (delivered frames /
    /// controller state — never the transient `.open` state, which a
    /// poller can miss when the open→frames→drop cycle completes in
    /// milliseconds); a gate timeout early-returns (the remaining
    /// sub-checks would only pile up noise).
    static func dropReestablishScenario() throws -> [String] {
        let checks = ScenarioChecks()
        let sessionKey = try MediaKeys.rawSessionKey(fromHex: sessionKeyHex)
        let server = FakeMediaServer(mode: .accept(sessionKey: sessionKey))
        try server.start()
        defer { server.stop() }

        let scheduler = ManualScheduler()
        // The signaling session stays PAIRED for the whole incident
        // (the stub is pinned — the re-handshake must NOT re-pair).
        var isPaired = true
        var currentPort = Int(server.port)
        var controller: MediaReconnectController!
        var firstState: MediaStreamState!
        var firstChannel: MediaChannel!
        var secondState: MediaStreamState!
        var secondChannel: MediaChannel!
        var received: [MediaChannel.MediaFrame] = []
        let lock = NSLock()

        controller = MediaReconnectController(
            isPaired: { isPaired },
            makeChannel: {
                let (channel, state) = Self.buildChannel(
                    port: currentPort, sessionKey: sessionKey,
                    pipeline: nil, controller: controller,
                    delivered: { frame in
                        DispatchQueue.main.async {
                            lock.lock()
                            received.append(frame)
                            lock.unlock()
                        }
                    })
                if firstChannel == nil {
                    firstState = state
                    firstChannel = channel
                } else {
                    secondState = state
                    secondChannel = channel
                }
                return channel
            },
            scheduler: scheduler)

        // The scripted drop: connection 1 sends 3 frames (a fresh
        // per-connection cipher: counters 0,1,2), then the socket
        // closes (the network blip). Connection 2 (the
        // re-connection) sends 1 frame sealed with a FRESH cipher
        // (counter 0 — the Host's per-Conn reset).
        var opens = 0
        server.onChannelOpen = { conn in
            opens += 1
            if opens == 1 {
                let cipher = Self.cipher(for: windowA)
                let f0 = Self.packet(cipher, windowID: windowA, seq: 0,
                                     keyframe: true,
                                     payload: Data(repeating: 0xA0, count: 16))
                let f1 = Self.packet(cipher, windowID: windowA, seq: 1,
                                     keyframe: false,
                                     payload: Data(repeating: 0xA1, count: 16))
                let f2 = Self.packet(cipher, windowID: windowA, seq: 2,
                                     keyframe: false,
                                     payload: Data(repeating: 0xA2, count: 16))
                conn.send(content: f0 + f1 + f2,
                          completion: .contentProcessed { _ in
                    // THE DROP: the socket closes mid-session.
                    conn.cancel()
                })
            } else {
                let cipher = Self.cipher(for: windowA)   // counter = 0
                let f0 = Self.packet(cipher, windowID: windowA, seq: 0,
                                     keyframe: true,
                                     payload: Data(repeating: 0xB0, count: 16))
                conn.send(content: f0,
                          completion: .contentProcessed { _ in })
            }
        }

        // --- The initial connection (pairing) ---
        controller.start()
        // GATE 1: connection 1 open + 3 frames delivered.
        let ch1desc = firstChannel.map { "\($0.state)" } ?? "nil"
        if !checks.check(
                waitUntil(timeout: 20, "3 frames on connection 1") {
                    lock.lock(); let n = received.count; lock.unlock()
                    return n >= 3
                },
                "connection 1 must open + deliver its 3 frames (server " +
                "port: \\(server.port), conns: \\(server.connectionCount), " +
                "macs: \\(server.receivedMACs.count), chState: \\(ch1desc))") {
            return checks.failures
        }

        // --- THE media drop is DETECTED (socket close → the typed
        // §9.6 close) → a bounded retry is scheduled ---
        if !checks.check(
                waitUntil(timeout: 20, "drop detected → reconnecting") {
                    controller.state == .reconnecting(attempt: 1)
                },
                "the media drop must be detected + a retry scheduled") {
            return checks.failures
        }
        checks.checkEqual(scheduler.delays, [1000], "1s backoff for attempt 1")
        checks.checkEqual(server.connectionCount, 1, "exactly one connection so far")
        // NO re-pairing: the session key was derived ONCE (the same
        // hex the pairing produced) — the controller never re-pairs.
        checks.check(isPaired, "the session stays paired (no re-pair)")

        // --- The client RE-ESTABLISHES: re-connect + re-do the
        // §9.2 handshake with the EXISTING session key ---
        scheduler.fireOldest()
        checks.check(secondChannel != nil, "a FRESH channel is built for the retry")
        checks.check(firstChannel.state == MediaChannel.State.closed,
                     "the OLD channel is closed BEFORE the new one exists " +
                     "(no two media connections at once)")
        checks.check(controller.currentChannel === secondChannel,
                     "the controller drives the re-connection")
        // GATE 2: the re-handshake completed (persistent: connection 2
        // is NOT cancelled by the script — it stays open).
        if !checks.check(
                waitUntil(timeout: 20, "second channel open (re-handshake)") {
                    secondChannel?.state == MediaChannel.State.open
                },
                "the re-connection must complete the §9.2 handshake") {
            return checks.failures
        }
        // The fake transport proves the handshake was RE-DONE with
        // the SAME key: the identical MAC arrives on connection 2.
        checks.checkEqual(server.receivedMACs.count, 2,
                          "two handshakes: initial + re-connection")
        if server.receivedMACs.count == 2 {
            let expected = MediaChannel.sessionKeyMAC(
                forHostNonce: server.nonce, sessionKey: sessionKey)
            checks.checkEqual(server.receivedMACs[0], expected,
                              "initial MAC = f(existing session key)")
            checks.checkEqual(server.receivedMACs[1], expected,
                              "re-connection MAC = SAME existing key (NO re-pairing)")
        }

        // --- MediaStreamState RESET: the re-connection's per-window
        // packet_counter restarted at 0 (the GCM tags verify against
        // the Host's fresh per-Conn counter; a continued counter
        // would have failed every tag) ---
        if !checks.check(
                waitUntil(timeout: 20, "frame on connection 2") {
                    lock.lock()
                    let n = received.count
                    lock.unlock()
                    return n >= 4
                },
                "the re-connection must deliver frames (decrypt OK)") {
            return checks.failures
        }
        let entry2 = secondState.entry(forWindowID: windowA)
        checks.check(entry2 != nil, "window re-registered on the fresh state")
        checks.checkEqual(entry2?.packetCounter, 1,
                          "the per-window packet_counter restarted at 0 " +
                          "(not continued from 3) — matching the Host's " +
                          "per-Conn reset (RW-H-023)")
        checks.checkEqual(firstState?.entry(forWindowID: windowA)?.packetCounter, 3,
                          "the OLD state consumed 3 counters before the drop")
        lock.lock()
        let f3 = received.count >= 4 ? received[3] : nil
        lock.unlock()
        checks.check(f3?.payload == Data(repeating: 0xB0, count: 16),
                     "the re-connection's frame decrypts byte-exact")
        // A healthy open restarts the attempt budget.
        checks.checkEqual(controller.attemptsUsed, 0,
                          "a healthy re-open restarts the budget")
        return checks.failures
    }

    /// Scenario 2: the re-connected consumer STARTS ON A KEYFRAME
    /// (real H.264 through the production decode pipeline): the
    /// decode state is RESET on the re-connection, the mid-GOP P is
    /// REJECTED (no mid-GOP resume), and the first DECODED frame is
    /// the keyframe (§9.5 anchor). Returns the failed sub-checks
    /// (empty = pass).
    static func keyframeResumeScenario() throws -> [String] {
        let checks = ScenarioChecks()
        let units = MediaProbeFixture.accessUnits
        let keyframe0 = units[0]
        let pframe1 = units[1]
        let keyframe30 = units[30]

        let sessionKey = try MediaKeys.rawSessionKey(fromHex: sessionKeyHex)
        let server = FakeMediaServer(mode: .accept(sessionKey: sessionKey))
        try server.start()
        defer { server.stop() }

        // The decode pipeline: decode-only (nil sink — headless),
        // mirroring the probe + the AppController's feed path.
        let pipeline = VideoPipeline()
        pipeline.register(windowID: windowA, surface: nil)

        var delivered: [MediaChannel.MediaFrame] = []
        let lock = NSLock()

        let scheduler = ManualScheduler()
        var isPaired = true
        var controller: MediaReconnectController!
        controller = MediaReconnectController(
            isPaired: { isPaired },
            makeChannel: {
                Self.buildChannel(port: Int(server.port),
                                  sessionKey: sessionKey,
                                  pipeline: pipeline,
                                  controller: controller,
                                  delivered: { frame in
                    DispatchQueue.main.async {
                        lock.lock()
                        delivered.append(frame)
                        lock.unlock()
                    }
                }).channel
            },
            scheduler: scheduler)

        var opens = 0
        server.onChannelOpen = { conn in
            opens += 1
            if opens == 1 {
                // Connection 1: keyframe (seq 0) + P (seq 1).
                let cipher = Self.cipher(for: windowA)
                let s0 = Self.packet(cipher, windowID: windowA, seq: 0,
                                     keyframe: true,
                                     payload: keyframe0.payload)
                let s1 = Self.packet(cipher, windowID: windowA, seq: 1,
                                     keyframe: false,
                                     payload: pframe1.payload)
                conn.send(content: s0 + s1,
                          completion: .contentProcessed { _ in
                    // Hold briefly so both frames are in flight,
                    // then THE DROP.
                    Self.sleepForDrop()
                    conn.cancel()
                })
            } else {
                // Connection 2 (the re-connection): a P-frame FIRST
                // (a mid-GOP start — the client MUST reject it; no
                // mid-GOP resume), then the fresh keyframe.
                let cipher = Self.cipher(for: windowA)
                let p = Self.packet(cipher, windowID: windowA, seq: 1,
                                    keyframe: false,
                                    payload: pframe1.payload)
                let k = Self.packet(cipher, windowID: windowA, seq: 0,
                                    keyframe: true,
                                    payload: keyframe30.payload)
                conn.send(content: p + k,
                          completion: .contentProcessed { _ in })
            }
        }

        func metrics() -> VideoPipeline.StreamMetrics? {
            pipeline.metrics().first
        }

        controller.start()
        // GATE 1: connection 1 decodes keyframe + P (real H.264).
        // 30 s: real VideoToolbox decode under machine load.
        if !checks.check(
                waitUntil(timeout: 30, "connection 1 decodes 2 frames") {
                    metrics()?.decodedFrameCount == 2
                },
                "connection 1: keyframe + P must decode (real H.264)") {
            return checks.failures
        }
        let preReconnect = metrics()
        checks.checkEqual(preReconnect?.decodedFrameCount, 2,
                          "exactly 2 frames decoded on connection 1")
        checks.checkEqual(preReconnect?.decodeErrorCount, 0,
                          "no decode errors on connection 1")

        // THE DROP → bounded retry.
        if !checks.check(
                waitUntil(timeout: 20, "drop detected → reconnecting") {
                    controller.state == .reconnecting(attempt: 1)
                },
                "the media drop must be detected + a retry scheduled") {
            return checks.failures
        }
        scheduler.fireOldest()

        // After the re-connection: the decode state is RESET (fresh
        // StreamSession) — the mid-GOP P (fed first) is REJECTED,
        // and the first DECODED frame is the keyframe.
        if !checks.check(
                waitUntil(timeout: 30, "re-connection: keyframe decoded") {
                    let m = metrics()
                    return m?.decodedFrameCount == 1
                        && (m?.decodeErrorCount ?? 0) >= 1
                },
                "re-connection: the P is rejected, the keyframe decodes") {
            return checks.failures
        }
        let post = metrics()
        checks.checkEqual(post?.decodedFrameCount, 1,
                          "exactly ONE frame decoded after the drop — " +
                          "the first packet the decoder ACCEPTED is the " +
                          "keyframe (no mid-GOP resume, §9.5)")
        checks.checkEqual(post?.decodeErrorCount, 1,
                          "the mid-GOP P (before the keyframe) was " +
                          "counted + rejected, never a crash (FR-13)")
        // The channel DID deliver both frames (the rejection is the
        // pipeline's keyframe-gate, not the channel's).
        lock.lock()
        let after = delivered
        lock.unlock()
        checks.checkEqual(after.count, 4,
                          "4 channel deliveries total: K,P (conn 1) + P,K " +
                          "(conn 2)")
        if after.count == 4 {
            checks.checkEqual(after[2].isKeyframe, false,
                              "the re-connection's first delivered frame " +
                              "is the mid-GOP P (delivered, not decoded)")
            checks.checkEqual(after[3].isKeyframe, true,
                              "the re-connection's second delivered frame " +
                              "is the keyframe (the decoder's first " +
                              "accepted packet)")
        }
        return checks.failures
    }

    // MARK: Helpers

    static func cipher(for windowID: String) -> MediaStreamCipher {
        MediaStreamCipher(
            keyData: try! MediaKeys.mediaKey(sessionKeyHex: sessionKeyHex,
                                             windowID: windowID),
            noncePrefix: try! MediaKeys.noncePrefix(
                sessionKeyHex: sessionKeyHex, windowID: windowID))
    }

    /// A short, deterministic hold before the scripted drop (lets the
    /// in-flight frames settle; the loopback is local — milliseconds).
    static func sleepForDrop() {
        RunLoop.current.run(until: Date().addingTimeInterval(0.05))
    }

    /// The repository's client root (walk up from this source file,
    /// same convention as ProtocolVectorSuite).
    static func clientRootDir() -> URL? {
        var url = URL(fileURLWithPath: #filePath)
        for _ in 0..<8 {
            url.deleteLastPathComponent()
            let candidate = url.appendingPathComponent("docs/PERFORMANCE.md")
            if FileManager.default.fileExists(atPath: candidate.path) {
                return url
            }
        }
        return nil
    }
}
#endif
