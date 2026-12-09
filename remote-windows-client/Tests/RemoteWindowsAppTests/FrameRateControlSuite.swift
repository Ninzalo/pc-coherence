// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

// MARK: - Dynamic frame rate (task RW-C-012, role C-MEDIA, FR-06 client)

/// Model-level coverage of the FR-06 CLIENT half (host half RW-H-021 is
/// already on main):
/// - FPS CONTROLS: the per-window target + the global default
///   (fan-out per presented window), bounds [0 paused .. 240] enforced
///   CLIENT-SIDE (clamped, never out-of-range on the wire), PAIRED-ONLY
///   (unpaired → disabled + no packet), and the FIRE-AND-FORGET wire
///   shape (NO request_id — the host's kind table carries no flag; the
///   per-connection sequence IS carried);
/// - AUTOMATIC POLICY: sustained-degrade lowers (bounded step
///   max(1, target/4)), sustained (longer) recover raises (fixed 5 —
///   gated on ACTUAL FLOW + clamped to the achieved rate + margin,
///   issue #2), HYSTERESIS (a single-frame blip never acts), [floor 5,
///   cap 240] (at a bound = no-op), the policy NEVER pauses/un-pauses,
///   the user override pauses it until re-enabled + manual mode
///   disables it;
/// - READOUT: stream_status.actual_fps (the MEASURED emitted rate —
///   shown, never the target) + state + error code, the client's
///   decode FPS / queue depth / arrival→display latency
///   (`FrameMetricsTracker` FIFO accounting, rolling 2 s decode window,
///   desync cap);
/// - STREAM_STATUS ROUTING regression (previously dropped by the
///   `SignalingClient` default branch; now paired-only routed);
/// - PER-WINDOW independence (targets, policy state, readouts).
/// The AppKit section (steppers + toggle + 1 Hz stats line in the
/// AppController) is code-reviewed headless. No protocol change.
enum FrameRateControlSuite {

    private static func paired(_ session: FakeSession) throws {
        try session.driveToPairing()
        harness.expect(session.client.submitPairingCode(FakeSession.testCode),
                       "test pairing code must be accepted")
        try session.transport.deliver(FakeSession.pairingResult(accepted: true))
        harness.expectEqual(session.client.state, SignalingState.paired)
    }

    /// Count the `frame_rate_request` envelopes on the wire.
    private static func frameRateRequestCount(_ session: FakeSession) -> Int {
        session.transport.sentEnvelopes.filter {
            $0.kind == .frameRateRequest
        }.count
    }

    /// The last `frame_rate_request` payload on the wire.
    private static func lastFrameRateRequest(_ session: FakeSession)
        -> FrameRateRequest? {
        for env in session.transport.sentEnvelopes.reversed()
        where env.kind == .frameRateRequest {
            if case .frameRateRequest(let req) = env.payload {
                return req
            }
        }
        return nil
    }

    /// Canonical UUID window ids (the protocol `window_id` is a UUID and the
/// codec decodes it strictly — non-UUID ids would be dropped, as on the
/// host).
    private static let w1 = "11111111-1111-1111-1111-111111111111"
    private static let w2 = "22222222-2222-2222-2222-222222222222"
    private static let w3 = "33333333-3333-3333-3333-333333333333"
    private static let w4 = "44444444-4444-4444-4444-444444444444"
    private static let wX = "99999999-9999-9999-9999-999999999999"

/// Policy samples (the documented bands, `FrameRateConstants`):
    /// `bad` = queue ≥ 8 OR latency ≥ 250; `good` = queue ≤ 2 AND
    /// latency ≤ 120; `neutral` = neither band.
    private static let bad = FrameRateMetricsSample(
        decodeFps: 20, queueDepth: 9, latencyMs: 300)
    private static let good = FrameRateMetricsSample(
        decodeFps: 59, queueDepth: 1, latencyMs: 40)
    private static let neutral = FrameRateMetricsSample(
        decodeFps: 50, queueDepth: 5, latencyMs: 150)

    static let cases: [Harness.Case] = [
        // MARK: FPS controls — the fire-and-forget send

        .case("setTargetSendsFireAndForgetRequestPaired") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            // A presented window gets the global default (60) sent.
            harness.expectEqual(model.registerWindow(w1), 60,
                                "fresh window starts at the global default")
            harness.expectEqual(frameRateRequestCount(s), 1,
                                "registration sends the default once")
            // The explicit user set → one more request, right values.
            let before = s.transport.sendCount
            harness.expectEqual(model.setTarget(windowID: w1, fps: 30,
                                                byUser: true), 30)
            harness.expectEqual(s.transport.sendCount, before + 1,
                                "exactly ONE packet for one set")
            let env = s.transport.sentEnvelopes.last
            harness.expectEqual(env?.kind, RWKind.frameRateRequest,
                                "the request envelope is on the wire")
            harness.expectEqual(env?.requestID, UInt32?.none,
                                "FIRE-AND-FORGET: NO request_id (the host "
                                + "kind table carries no flag; the result "
                                + "is stream_status)")
            harness.expect(env?.sequence != nil,
                           "the per-connection sequence IS carried "
                           + "(same counter as the other control sends)")
            if case .frameRateRequest(let req)? = env?.payload {
                harness.expectEqual(req.windowID, w1,
                                    "the RIGHT window is paced")
                harness.expectEqual(req.targetFps, 30,
                                    "the RIGHT target fps is sent")
                harness.expectEqual(req.reason, RWFrameRateReason.userCap,
                                    "the reason is user_cap (the v0.1.0 "
                                    + "enum has no policy-specific value)")
            } else {
                try harness.fail("expected a frame_rate_request payload")
            }
            // Re-setting the same value by a NON-user set (the global
            // fan-out) is an honest no-op (no duplicate packet).
            let before2 = s.transport.sendCount
            _ = model.setTarget(windowID: w1, fps: 30, byUser: false)
            harness.expectEqual(s.transport.sendCount, before2,
                                "same-value non-user set → no duplicate "
                                + "request")
            // A user re-set RE-ASSERTS (one packet — explicit intent).
            _ = model.setTarget(windowID: w1, fps: 30, byUser: true)
            harness.expectEqual(s.transport.sendCount, before2 + 1,
                                "a user re-set re-asserts (one packet)")
        },

        // MARK: Paired-only (PROTOCOL §6; the RW-C-008 gate)

        .case("unpairedControlsDisabledAndSendNothing") {
            let s = FakeSession.make()
            let model = FrameRateControlModel(client: s.client)
            // Disconnected: disabled, nothing sent.
            harness.expect(!model.controlsEnabled,
                           "unpaired → controls disabled")
            harness.expectEqual(model.registerWindow(w1), nil as UInt32?,
                                "unpaired → no window registered")
            harness.expectEqual(model.setGlobalDefault(30), nil as UInt32?,
                                "unpaired → no global default")
            harness.expectEqual(model.setTarget(windowID: w1, fps: 30,
                                                byUser: true), nil as UInt32?)
            // The paired-only transport send is the authoritative gate.
            harness.expect(!s.client.sendFrameRateRequest(
                windowID: w1, targetFps: 30, reason: .userCap),
                "the transport send itself refuses unpaired")
            harness.expectEqual(s.transport.sendCount, 0,
                                "nothing on the wire unpaired")
            // Pairing (≠ paired): still disabled.
            try s.driveToPairing()
            harness.expect(!model.controlsEnabled,
                           "pairing ≠ paired → still disabled")
            harness.expect(!s.client.sendFrameRateRequest(
                windowID: w1, targetFps: 30, reason: .userCap))
            harness.expectEqual(frameRateRequestCount(s), 0)
            // Paired: enabled + everything works.
            try s.transport.deliver(FakeSession.pairingResult(accepted: true))
            harness.expect(model.controlsEnabled, "paired → enabled")
            harness.expectEqual(model.registerWindow(w1), 60)
            harness.expectEqual(frameRateRequestCount(s), 1)
        },

        // MARK: Bounds [0 paused .. 240] enforced client-side

        .case("boundsClampedClientSide") {
            harness.expectEqual(FrameRateControlModel.clamp(0), 0)
            harness.expectEqual(FrameRateControlModel.clamp(-5), 0,
                                "negative → paused")
            harness.expectEqual(FrameRateControlModel.clamp(120), 120)
            harness.expectEqual(FrameRateControlModel.clamp(240), 240)
            harness.expectEqual(FrameRateControlModel.clamp(999), 240,
                                "> ceiling → the ceiling (never on the "
                                + "wire out-of-range)")
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1)
            // Out-of-range user input is ADJUSTED (the applied value is
            // returned; the wire carries the clamped value).
            harness.expectEqual(model.setTarget(windowID: w1, fps: 999,
                                                byUser: true), 240)
            harness.expectEqual(lastFrameRateRequest(s)?.targetFps, 240)
            harness.expectEqual(model.setTarget(windowID: w1, fps: -10,
                                                byUser: true), 0)
            harness.expectEqual(lastFrameRateRequest(s)?.targetFps, 0,
                                "negative → paused (0 on the wire)")
            harness.expectEqual(model.setGlobalDefault(999), 240)
            harness.expectEqual(model.globalDefaultFps, 240)
            // The transport backstop: even a direct call with an
            // out-of-range value or an unspecified reason is refused
            // (nothing invalid is ever on the wire).
            let before = s.transport.sendCount
            harness.expect(!s.client.sendFrameRateRequest(
                windowID: w1, targetFps: 241, reason: .userCap),
                "the transport rejects > 240")
            harness.expect(!s.client.sendFrameRateRequest(
                windowID: w1, targetFps: 30, reason: .unspecified),
                "the transport rejects an unspecified reason")
            harness.expectEqual(s.transport.sendCount, before,
                                "both refusals sent NOTHING")
        },

        // MARK: The global default fans out per presented window

        .case("globalDefaultFansOutForEachPresentedWindow") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1)
            _ = model.registerWindow(w2)
            _ = model.registerWindow(w3)
            harness.expectEqual(frameRateRequestCount(s), 3,
                                "one default request per presented window")
            harness.expectEqual(model.setGlobalDefault(30), 30)
            harness.expectEqual(frameRateRequestCount(s), 6,
                                "the new default is sent for EVERY "
                                + "presented window (one request each)")
            // Every fan-out request carries the right values.
            for env in s.transport.sentEnvelopes.suffix(3)
            where env.kind == .frameRateRequest {
                if case .frameRateRequest(let req) = env.payload {
                    harness.expectEqual(req.targetFps, 30,
                                        "the fan-out carries the new "
                                        + "default")
                    harness.expect(req.windowID != "w9",
                                   "only presented windows are targeted")
                }
            }
            // A window presented AFTERWARDS gets the CURRENT default.
            harness.expectEqual(model.registerWindow(w4), 30,
                                "late windows get the current default")
            harness.expectEqual(frameRateRequestCount(s), 7)
            harness.expectEqual(model.presentedWindows,
                                [w1, w2, w3, w4],
                                "presentation order is recorded")
        },

        .case("globalDefaultFanoutDoesNotPauseAutoAdjust") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1)
            // The global default is the BASELINE (a non-user set): the
            // fan-out does NOT pause the per-window auto-adjust.
            _ = model.setGlobalDefault(45)
            harness.expectEqual(model.readout(for: w1)?.manualOverride,
                                false as Bool?,
                                "the fan-out is not a manual override")
            harness.expectEqual(model.readout(for: w1)?.autoEnabled,
                                true as Bool?,
                                "the auto policy keeps running")
            harness.expectEqual(model.readout(for: w1)?.targetFps, 45)
        },

        // MARK: The automatic policy — sustained degrade lowers

        .case("policyLowersOnSustainedDegrade") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1) // default 60, auto on
            let sendsAfterRegister = frameRateRequestCount(s)
            // 4 bad samples: the streak accumulates, NOTHING moves
            // (a move requires 5 SUSTAINED samples).
            for i in 1...4 {
                let outcome = model.applyMetrics(windowID: w1,
                                                 sample: bad)
                harness.expectEqual(outcome,
                                    FrameRateControlModel.PolicyOutcome.unchanged,
                                    "sample \(i) of 5: no move yet")
            }
            harness.expectEqual(frameRateRequestCount(s), sendsAfterRegister,
                                "no packet before the condition sustains")
            // The 5th sustained sample: the bounded step (60/4 = 15)
            // lowers 60 → 45, one packet.
            let outcome = model.applyMetrics(windowID: w1, sample: bad)
            harness.expectEqual(outcome,
                                FrameRateControlModel.PolicyOutcome
                                    .lowered(from: 60, to: 45),
                                "the bounded step is max(1, target/4)")
            harness.expectEqual(frameRateRequestCount(s),
                                sendsAfterRegister + 1,
                                "one adjustment → ONE request")
            harness.expectEqual(lastFrameRateRequest(s)?.targetFps, 45)
            harness.expectEqual(model.targetFps(for: w1), 45)
            // COOLDOWN: the condition must re-sustain from scratch
            // (no machine-gun sends).
            for i in 1...4 {
                _ = model.applyMetrics(windowID: w1, sample: bad)
            }
            harness.expectEqual(frameRateRequestCount(s),
                                sendsAfterRegister + 1,
                                "cooldown: no repeated send at 4 samples")
            harness.expectEqual(
                model.applyMetrics(windowID: w1, sample: bad),
                FrameRateControlModel.PolicyOutcome.lowered(from: 45, to: 34),
                "45 → 45 - max(1, 45/4 = 11) = 34")
            harness.expectEqual(model.targetFps(for: w1), 34)
        },

        .case("singleFrameBlipNeverChangesTarget") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1)
            let sendsAfterRegister = frameRateRequestCount(s)
            // One blip of bad metrics, then back to neutral: the streak
            // restarts — the target NEVER moves.
            for _ in 0..<20 {
                _ = model.applyMetrics(windowID: w1, sample: bad)
                _ = model.applyMetrics(windowID: w1, sample: neutral)
            }
            harness.expectEqual(model.targetFps(for: w1), 60,
                                "a single-frame blip never changes the "
                                + "target")
            harness.expectEqual(frameRateRequestCount(s), sendsAfterRegister,
                                "no packet for an unsustained condition")
            // Likewise a single good sample after a degrade streak does
            // not start a recover.
            _ = model.applyMetrics(windowID: w1, sample: bad)
            _ = model.applyMetrics(windowID: w1, sample: bad)
            _ = model.applyMetrics(windowID: w1, sample: good)
            harness.expectEqual(model.targetFps(for: w1), 60)
        },

        // MARK: The automatic policy — sustained recover raises

        .case("policyRaisesOnSustainedRecover") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1)
            // A NON-user set (no override) moves the target to 30.
            harness.expectEqual(model.setTarget(windowID: w1, fps: 30,
                                                byUser: false), 30)
            let sendsAfterSet = frameRateRequestCount(s)
            // Recovery needs 15 SUSTAINED good samples (3× the degrade
            // sustain — asymmetric anti-oscillation).
            for i in 1...14 {
                let outcome = model.applyMetrics(windowID: w1,
                                                 sample: good)
                harness.expectEqual(outcome,
                                    FrameRateControlModel.PolicyOutcome.unchanged,
                                    "sample \(i) of 15: no raise yet")
            }
            harness.expectEqual(frameRateRequestCount(s), sendsAfterSet,
                                "no packet before recovery sustains")
            let outcome = model.applyMetrics(windowID: w1, sample: good)
            harness.expectEqual(outcome,
                                FrameRateControlModel.PolicyOutcome
                                    .raised(from: 30, to: 35),
                                "the fixed raise step is 5 fps")
            harness.expectEqual(lastFrameRateRequest(s)?.targetFps, 35)
            // A neutral sample in between restarts the recover streak
            // (the condition must be sustained).
            _ = model.applyMetrics(windowID: w1, sample: good)
            _ = model.applyMetrics(windowID: w1, sample: good)
            _ = model.applyMetrics(windowID: w1, sample: neutral)
            harness.expectEqual(model.targetFps(for: w1), 35,
                                "an interrupted streak does not raise")
        },

        // MARK: The automatic policy — recovery requires ACTUAL FLOW
        // (issue #2, HI-BOX-CLIENT-INPUT-FPS-FIX)

        .case("policyRecoverRequiresActualFlowStaticWindowNeverRamps") {
            // Issue #2: recovery was decided on queue/latency ALONE —
            // a STATIC window (decodeFps 0, the host emits nothing)
            // keeps the pipeline's LAST latency sample (stale-low), so
            // the "good" test stayed true forever and the target walked
            // toward the 240 cap against a dead stream. Recovery now
            // requires ACTUAL FLOW: decodeFps > 0 OR the host's
            // measured rate > 0.
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1)   // default target 60
            let afterReg = frameRateRequestCount(s)
            // The static signature: nothing decoded (decodeFps 0),
            // empty queue, the LAST latency sample retained (40 ms).
            let stale = FrameRateMetricsSample(decodeFps: 0,
                                               queueDepth: 0,
                                               latencyMs: 40)
            for i in 1...60 {
                harness.expectEqual(
                    model.applyMetrics(windowID: w1, sample: stale),
                    FrameRateControlModel.PolicyOutcome.unchanged,
                    "static window: no recover raise at sample \(i)")
            }
            harness.expectEqual(model.targetFps(for: w1), 60,
                                "a static window (decodeFps 0) never "
                                + "ramps the target")
            harness.expectEqual(frameRateRequestCount(s), afterReg,
                                "no frame_rate_request while the "
                                + "stream is dead")
            // The host explicitly reporting 0 fps = the same dead
            // stream (hostMeasuredFps 0 is not flow either).
            _ = model.registerWindow(w2)
            model.applyStreamStatus(StreamStatus(windowID: w2,
                                                 state: .running,
                                                 actualFps: 0))
            for _ in 1...30 {
                _ = model.applyMetrics(windowID: w2, sample: stale)
            }
            harness.expectEqual(model.targetFps(for: w2), 60,
                                "hostMeasuredFps 0 + decodeFps 0 = "
                                + "no flow -> no ramp")
        },

        .case("policyRecoverClampsTargetToAchievedRateDamageLimitedHost") {
            // Issue #2: a DAMAGE-LIMITED host (~45 fps delivered —
            // stream_status.actual_fps 45, the client decodes ~45)
            // with healthy queue/latency used to walk the target to
            // 100+ (ultimately the 240 cap) — a meaningless readout
            // against a pacer that can never deliver more. Each raise
            // is now clamped to the best MEASURED rate + margin:
            // max(decodeFps, hostMeasuredFps) * 1.2 + 10 = 64 for
            // 45 fps.
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1)   // default target 60
            let afterReg = frameRateRequestCount(s)
            model.applyStreamStatus(StreamStatus(windowID: w1,
                                                 state: .running,
                                                 actualFps: 45))
            let damageLimited = FrameRateMetricsSample(decodeFps: 45,
                                                       queueDepth: 1,
                                                       latencyMs: 40)
            for i in 1...14 {
                harness.expectEqual(
                    model.applyMetrics(windowID: w1, sample: damageLimited),
                    FrameRateControlModel.PolicyOutcome.unchanged,
                    "sample \(i) of 15: no raise yet")
            }
            harness.expectEqual(
                model.applyMetrics(windowID: w1, sample: damageLimited),
                FrameRateControlModel.PolicyOutcome.raised(from: 60, to: 64),
                "the raise is clamped to the achieved-rate ceiling "
                + "(45 * 1.2 + 10 = 64)")
            for _ in 1...105 {
                harness.expectEqual(
                    model.applyMetrics(windowID: w1, sample: damageLimited),
                    FrameRateControlModel.PolicyOutcome.unchanged,
                    "the ceiling holds the target (no runaway to the "
                    + "240 cap)")
            }
            harness.expectEqual(model.targetFps(for: w1), 64,
                                "the target stays clamped near the "
                                + "achieved rate")
            harness.expectEqual(frameRateRequestCount(s), afterReg + 1,
                                "exactly ONE request: the clamped raise")
        },

        // MARK: The [floor, cap] bounds

        .case("policyRespectsFloorAndCap") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            // FLOOR: at 6, one sustained degrade step (max(1, 6/4=1))
            // lands on 5 — and then STAYS (at the bound: no-op, no
            // repeated sends).
            _ = model.registerWindow(w1)
            _ = model.setTarget(windowID: w1, fps: 6, byUser: false)
            let afterSet = frameRateRequestCount(s)
            for _ in 0..<4 { _ = model.applyMetrics(windowID: w1,
                                                    sample: bad) }
            harness.expectEqual(
                model.applyMetrics(windowID: w1, sample: bad),
                FrameRateControlModel.PolicyOutcome.lowered(from: 6, to: 5),
                "the floor is 5 (the policy never pauses)")
            for _ in 0..<10 {
                harness.expectEqual(
                    model.applyMetrics(windowID: w1, sample: bad),
                    FrameRateControlModel.PolicyOutcome.unchanged,
                    "at the floor the policy is a no-op")
            }
            harness.expectEqual(frameRateRequestCount(s), afterSet + 1,
                                "one send at the floor, none after")
            // CAP: at 240 a sustained recover does not move.
            _ = model.registerWindow(w2)
            _ = model.setTarget(windowID: w2, fps: 240, byUser: false)
            let afterSet2 = frameRateRequestCount(s)
            for _ in 0..<20 {
                harness.expectEqual(
                    model.applyMetrics(windowID: w2, sample: good),
                    FrameRateControlModel.PolicyOutcome.unchanged,
                    "at the cap the policy is a no-op")
            }
            harness.expectEqual(frameRateRequestCount(s), afterSet2,
                                "no send at the cap")
        },

        .case("policyNeverUnpausesAPausedStream") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            // (a) An EXPLICIT user pause (override): the policy never
            // acts at all; even after re-enabling, target 0 is stable.
            _ = model.registerWindow(w1)
            _ = model.setTarget(windowID: w1, fps: 0, byUser: true)
            let afterPause = frameRateRequestCount(s)
            for _ in 0..<20 { _ = model.applyMetrics(windowID: w1,
                                                     sample: bad) }
            harness.expectEqual(model.targetFps(for: w1), 0,
                                "an explicit pause is never un-paused")
            model.setAutoEnabled(windowID: w1, enabled: true)
            for _ in 0..<20 { _ = model.applyMetrics(windowID: w1,
                                                     sample: bad) }
            for _ in 0..<20 { _ = model.applyMetrics(windowID: w1,
                                                     sample: good) }
            harness.expectEqual(model.targetFps(for: w1), 0,
                                "pause is stable even with the policy "
                                + "re-enabled (it never un-pauses)")
            harness.expectEqual(frameRateRequestCount(s), afterPause)
            // (b) A global-default pause (no override, policy on):
            // still stable.
            _ = model.registerWindow(w2)
            _ = model.setGlobalDefault(0)
            for _ in 0..<20 { _ = model.applyMetrics(windowID: w2,
                                                     sample: bad) }
            harness.expectEqual(model.targetFps(for: w2), 0,
                                "a global-default pause is stable too")
        },

        // MARK: User override + manual mode

        .case("userOverridePausesPolicyUntilReenabled") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1) // 60, auto on
            // A sustained degrade lowers 60 → 45.
            for _ in 0..<4 { _ = model.applyMetrics(windowID: w1,
                                                    sample: bad) }
            _ = model.applyMetrics(windowID: w1, sample: bad)
            harness.expectEqual(model.targetFps(for: w1), 45)
            let afterLower = frameRateRequestCount(s)
            // The EXPLICIT user set pauses the auto-adjust (manual
            // override) — sustained bad metrics no longer act.
            _ = model.setTarget(windowID: w1, fps: 40, byUser: true)
            harness.expectEqual(model.readout(for: w1)?.manualOverride,
                                true as Bool?)
            for _ in 0..<20 { _ = model.applyMetrics(windowID: w1,
                                                     sample: bad) }
            harness.expectEqual(model.targetFps(for: w1), 40,
                                "the override pauses the auto-adjust")
            harness.expectEqual(frameRateRequestCount(s), afterLower + 1,
                                "only the user's own packet went out")
            // Re-enabling RESTORES the auto-adjust (the override is
            // cleared) — the condition re-sustains from scratch.
            model.setAutoEnabled(windowID: w1, enabled: true)
            harness.expectEqual(model.readout(for: w1)?.manualOverride,
                                false as Bool?)
            for _ in 0..<4 { _ = model.applyMetrics(windowID: w1,
                                                    sample: bad) }
            harness.expectEqual(
                model.applyMetrics(windowID: w1, sample: bad),
                FrameRateControlModel.PolicyOutcome.lowered(from: 40, to: 30),
                "re-enabled: 40 → 40 - max(1, 40/4 = 10) = 30")
            // Manual mode (auto disabled): no policy sends at all.
            model.setAutoEnabled(windowID: w1, enabled: false)
            let afterManual = frameRateRequestCount(s)
            for _ in 0..<20 { _ = model.applyMetrics(windowID: w1,
                                                     sample: bad) }
            for _ in 0..<20 { _ = model.applyMetrics(windowID: w1,
                                                     sample: good) }
            harness.expectEqual(model.targetFps(for: w1), 30,
                                "manual mode: the target is frozen")
            harness.expectEqual(frameRateRequestCount(s), afterManual)
        },

        // MARK: Per-window independence

        .case("perWindowIndependence") {
            let s = FakeSession.make()
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1)
            _ = model.registerWindow(w2)
            // w1 degrades (queue building); w2 is healthy (draining) —
            // the two policies run independently on their own metrics.
            for _ in 0..<4 {
                _ = model.applyMetrics(windowID: w1, sample: bad)
                _ = model.applyMetrics(windowID: w2, sample: good)
            }
            _ = model.applyMetrics(windowID: w1, sample: bad)
            harness.expectEqual(model.targetFps(for: w1), 45,
                                "w1 lowered by ITS OWN metrics")
            harness.expectEqual(model.targetFps(for: w2), 60,
                                "w2 untouched by w1's degrade")
            for _ in 0..<11 {
                _ = model.applyMetrics(windowID: w2, sample: good)
            }
            harness.expectEqual(model.targetFps(for: w2), 65,
                                "w2 raised by ITS OWN metrics")
            harness.expectEqual(model.targetFps(for: w1), 45,
                                "w1 still independent")
            // Each packet carries its OWN window id.
            for env in s.transport.sentEnvelopes
            where env.kind == .frameRateRequest {
                if case .frameRateRequest(let req) = env.payload {
                    harness.expect(req.windowID == w1
                                   || req.windowID == w2)
                }
            }
            // A user set on w1 never touches w2's target or policy.
            _ = model.setTarget(windowID: w1, fps: 20, byUser: true)
            harness.expectEqual(model.targetFps(for: w2), 65)
            harness.expectEqual(model.readout(for: w2)?.manualOverride,
                                false as Bool?,
                                "w2's policy is unaffected by w1's "
                                + "override")
            // w1 leaving removes ONLY w1's state.
            model.removeWindow(w1)
            harness.expect(model.targetFps(for: w1) == nil)
            harness.expectEqual(model.targetFps(for: w2), 65)
            // Session reset clears everything (no state survives a
            // re-pairing).
            model.reset()
            harness.expect(model.presentedWindows.isEmpty)
            harness.expect(model.targetFps(for: w2) == nil)
        },

        // MARK: stream_status routing (previously dropped) + readout

        .case("streamStatusRoutedPairedOnlyAndReadoutShowsMeasuredRate") {
            let s = FakeSession.make()
            var statuses: [StreamStatus] = []
            s.client.onStreamStatus = { statuses.append($0) }
            func deliver(_ state: RWStreamState, _ fps: Double,
                         _ error: String = "") throws {
                try s.transport.deliver(Envelope(
                    kind: .streamStatus,
                    payload: .streamStatus(StreamStatus(
                        windowID: w1, state: state, actualFps: fps,
                        errorCode: error))))
            }
            // BEFORE pairing: suppressed (control kinds are paired-only).
            s.client.connect(host: "10.0.0.9", port: 47987)
            s.transport.fireReady()
            try deliver(.running, 30)
            harness.expectEqual(statuses.count, 0,
                                "suppressed before pairing")
            // AFTER pairing: routed (regression for the old default:
            // branch that silently dropped stream_status).
            try paired(s)
            let model = FrameRateControlModel(client: s.client)
            _ = model.registerWindow(w1) // target 60 (the default)
            try deliver(.running, 30)
            harness.expectEqual(statuses.count, 1,
                                "routed to the onStreamStatus callback")
            harness.expectEqual(statuses.first?.windowID, w1)
            harness.expectEqual(statuses.first?.state, RWStreamState.running)
            harness.expectEqual(statuses.first?.actualFps, 30.0)
            harness.expectEqual(statuses.first?.errorCode, "")
            // The readout shows the MEASURED emitted rate (30), NEVER
            // the target (60) — and the client-side metrics.
            model.applyStreamStatus(statuses[0])
            let readout = model.readout(for: w1)
            harness.expectEqual(readout?.hostMeasuredFps, 30.0,
                                "the readout carries the host's measured "
                                + "rate")
            harness.expectEqual(readout?.hostState, RWStreamState.running)
            harness.expectEqual(readout?.targetFps, 60,
                                "the target is still 60")
            harness.expectEqual(
                model.statsText(windowID: w1, decodeFps: 59.5,
                                queueDepth: 2, latencyMs: 15),
                "Target 60 fps · Host 30.0 fps · Decode 59.5 fps · "
                + "Queue 2 · Latency 15 ms · auto on",
                "the stats line shows target + MEASURED host rate + "
                + "decode rate + queue + latency + auto mode")
            // A typed host error: the error code is the honest detail
            // (machine codes stay out of resources).
            try deliver(.error, 0, "not_found")
            harness.expectEqual(statuses.count, 2)
            model.applyStreamStatus(statuses[1])
            harness.expectEqual(
                model.statsText(windowID: w1, decodeFps: 0,
                                queueDepth: 0, latencyMs: nil),
                "Target 60 fps · Host Error: not_found · Decode 0.0 fps · "
                + "Queue 0 · Latency — · auto on",
                "a stream error is shown verbatim (no invented text)")
            // A status for an un-presented window is an honest no-op.
            let unknown = StreamStatus(windowID: wX, state: .running,
                                       actualFps: 99)
            model.applyStreamStatus(unknown)
            harness.expect(model.readout(for: wX) == nil)
        },

        // MARK: The frame metrics tracker (decode pipeline measurements)

        .case("frameMetricsTrackerMeasuresQueueDepthAndLatency") {
            let t = FrameMetricsTracker()
            // Fresh: everything empty (nothing invented).
            let fresh = t.snapshot(atMs: 0)
            harness.expectEqual(fresh.queueDepth, 0)
            harness.expectEqual(fresh.lastArrivalToDisplayMs, nil as Int64?)
            harness.expectEqual(fresh.decodedFps, 0.0)
            // Two frames fed (arrival), two decoded, one presented:
            // queue depth 1; the latency is arrival→display of the
            // OLDEST (feed order, FIFO).
            t.noteArrival(atMs: 0)
            t.noteArrival(atMs: 50)
            t.noteDecoded(atMs: 10)
            t.noteDecoded(atMs: 60)
            t.notePresented(atMs: 20)
            let snap1 = t.snapshot(atMs: 20)
            harness.expectEqual(snap1.queueDepth, 1,
                                "one decoded frame still buffered")
            harness.expectEqual(snap1.lastArrivalToDisplayMs, 20,
                                "latency = 20 - 0 (the oldest arrival)")
            // The second present settles the second arrival.
            t.notePresented(atMs: 70)
            let snap2 = t.snapshot(atMs: 70)
            harness.expectEqual(snap2.queueDepth, 0)
            harness.expectEqual(snap2.lastArrivalToDisplayMs, 20,
                                "70 - 50 = 20 (the second arrival)")
            // Dropped / failed frames resolve the oldest arrival
            // WITHOUT latency or queue (the counters stay honest).
            t.noteArrival(atMs: 100)
            t.noteDropped(atMs: 110)
            harness.expectEqual(t.snapshot(atMs: 120).lastArrivalToDisplayMs,
                                20,
                                "a drop does not change the latency")
            t.noteArrival(atMs: 200)
            t.noteFailed(atMs: 210)
            harness.expectEqual(t.snapshot(atMs: 220).queueDepth, 0,
                                "a failed frame does not queue")
        },

        .case("frameMetricsTrackerDecodeFpsWindowAndDesyncCap") {
            let t = FrameMetricsTracker(windowMs: 2000)
            // 41 frames decoded at 50 ms apart (20 fps), t = 100..2100.
            for i in 0..<41 {
                t.noteDecoded(atMs: 100 + Int64(i) * 50)
            }
            // At t = 2100: the rolling 2 s window holds 40 of them →
            // 40 / 2.0 = 20 fps.
            harness.expectEqual(t.snapshot(atMs: 2100).decodedFps, 20.0,
                                "40 decodes in a 2 s window = 20 fps "
                                + "(mirrors the host's 2 s measured "
                                + "window)")
            // At t = 4100: the window has fully slid past → 0 fps (the
            // rate is measured, not remembered).
            harness.expectEqual(t.snapshot(atMs: 4100).decodedFps, 0.0,
                                "a stalled stream shows 0 fps")
            // The desync defense: the arrivals FIFO is capped (the
            // OLDEST arrivals are discarded, never unbounded growth).
            let t2 = FrameMetricsTracker()
            for i in 0..<4100 { t2.noteArrival(atMs: Int64(i)) }
            t2.notePresented(atMs: 5000)
            harness.expectEqual(
                t2.snapshot(atMs: 5000).lastArrivalToDisplayMs, 4996,
                "the FIFO cap (4096) discards the oldest arrivals — "
                + "5000 - 4, not 5000 - 0")
        },

        .case("pipelineFrameMetricsPerRegisteredWindow") {
            // The pipeline's snapshot surface (what the AppController's
            // 1 Hz tick consumes): one entry per registered window,
            // sorted by windowID, honest zeros while nothing is fed.
            var now = Int64(1_000)
            let pipeline = VideoPipeline(clock: { now })
            harness.expect(pipeline.register(windowID: "b", surface: nil),
                           "register stream b (decode-only)")
            harness.expect(pipeline.register(windowID: "a", surface: nil),
                           "register stream a (decode-only)")
            let snaps = pipeline.frameMetrics()
            harness.expectEqual(snaps.map { $0.windowID }, ["a", "b"],
                                "one snapshot per window, sorted")
            for snap in snaps {
                harness.expectEqual(snap.decodedFps, 0.0)
                harness.expectEqual(snap.queueDepth, 0)
                harness.expectEqual(snap.lastArrivalToDisplayMs, nil as Int64?)
            }
            pipeline.remove(windowID: "a")
            harness.expectEqual(pipeline.frameMetrics().map { $0.windowID },
                                ["b"], "remove() drops the snapshot")
            pipeline.removeAll()
            harness.expect(pipeline.frameMetrics().isEmpty)
        },

        // MARK: L10n (centralized resources only)

        .case("l10nFpsKeysResolve") {
            harness.expectEqual(L10n.t("video.fps.title"), "Frame Rate")
            harness.expectEqual(L10n.t("video.fps.global"), "Global default")
            harness.expectEqual(L10n.t("video.fps.window"), "Window")
            harness.expectEqual(L10n.t("video.fps.auto"), "Auto-adjust")
            harness.expectEqual(L10n.t("video.fps.fpsInt"), "%d fps")
            harness.expectEqual(L10n.t("video.fps.fpsValue"), "%.1f fps")
            harness.expectEqual(L10n.t("video.fps.ms"), "%d ms")
            harness.expectEqual(L10n.t("video.fps.na"), "—")
            harness.expectEqual(L10n.t("video.fps.paused"), "paused")
            harness.expectEqual(
                L10n.t("video.fps.stats"),
                "Target %@ · Host %@ · Decode %@ · Queue %@ · Latency %@")
            harness.expectEqual(L10n.t("video.fps.error"), "Error: %@")
            harness.expectEqual(L10n.t("video.fps.autoOn"), "auto on")
            harness.expectEqual(L10n.t("video.fps.autoOff"), "auto off")
        },
    ]
}
#endif
