import Foundation

// MARK: - FR-06 client: dynamic frame rate (task RW-C-012, role C-MEDIA)
//
// The client half of plan FR-06 "Dynamic Frame Rate" (the host half is
// RW-H-021, already on main): (1) FPS CONTROLS — a per-window AND a
// global-default TARGET FPS (bounds [0 paused .. 240] enforced
// CLIENT-SIDE to match the host's kFrameRateMinFps/kFrameRateMaxFps +
// the protocol's fps_out_of_range), sent as the fire-and-forget
// `frame_rate_request` (window_id + target_fps + reason — NO request_id;
// the result kind is `stream_status`); (2) an AUTOMATIC POLICY —
// SIMPLE + BOUNDED, per-window, user-overridable/disablable — that
// adjusts the target from the measured metrics (queue depth + latency)
// with HYSTERESIS (sustained conditions, asymmetric steps) so it never
// oscillates (a single-frame blip does not change the target); (3) the
// READOUT model — the MEASURED FPS (the host's stream_status.actual_fps
// = the actual EMITTED rate, NOT the target — plus the client's own
// decode FPS), the QUEUE DEPTH, and the ARRIVAL→DISPLAY LATENCY.
//
// AppKit-free + unit-testable (the model drives the paired-only
// `SignalingClient.sendFrameRateRequest`; the AppController renders the
// section + the 1 Hz stats tick — code-reviewed headless). No protocol
// change: the existing `FrameRateRequest` + `StreamStatus` types are
// consumed as-is.

// MARK: - Bounds + policy constants (documented heuristic)

/// The FPS bounds + the automatic-policy thresholds.
///
/// WIRE BOUNDS (must match the host, RW-H-021 + protocol validation):
/// `minFps` 0 = paused (the host emits nothing for that window; keyframe
/// preservation is the host's job), `maxFps` 240 = the protocol
/// `fps_out_of_range` ceiling (kFrameRateMaxFps). Values outside
/// 0...240 are rejected/clamped CLIENT-SIDE — nothing out-of-range is
/// ever put on the wire.
///
/// AUTOMATIC POLICY (per window — each window's policy is INDEPENDENT,
/// driven only by that window's own metrics):
/// * Inputs (one SAMPLE per metrics tick — the AppController feeds
///   `applyMetrics` at 1 Hz; the sample is the unit of hysteresis):
///   the QUEUE DEPTH (decoded frames buffered before display) + the
///   ARRIVAL→DISPLAY LATENCY (ms, the latest measured; the client's
///   decode FPS is part of the sample for the readout AND the
///   recovery flow gate — issue #2; the DEGRADE decision is queue +
///   latency).
/// * DEGRADE (lower the target — reduce load): the queue depth is at or
///   above `degradeQueueThreshold` (8 buffered frames) OR the latency is
///   at or above `degradeLatencyThresholdMs` (250 ms — roughly 8 frames
///   at 30 fps; a screen refresh at 60 fps is ≈17 ms, so 250 ms is
///   visibly stale). The condition must be SUSTAINED for
///   `degradeSustainSamples` (5) consecutive samples before the target
///   moves — a single-frame blip NEVER changes the target.
/// * RECOVER (raise the target — the queue is DRAINING and the latency
///   is LOW): the queue depth is at or below `recoverQueueThreshold`
///   (2) AND the latency is at or below `recoverLatencyThresholdMs`
///   (120 ms — the recover band is STRICTLY inside the degrade band:
///   hysteresis). The condition must be SUSTAINED for
///   `recoverSustainSamples` (15) consecutive samples — recovery is
///   3× slower than degradation, so a brief good stretch cannot undo a
///   degrade (no oscillation).
///   RECOVERY REQUIRES ACTUAL FLOW (issue #2, HI-BOX-CLIENT-INPUT-
///   FPS-FIX): the client's decode FPS or the host's measured rate
///   (stream_status.actual_fps) must be > 0 — a static/stalled window
///   RETAINS its last latency sample (stale-low), which alone would
///   look "good" forever and ramp the target against a dead stream;
///   with no flow the sample is treated as no-data (the recover streak
///   restarts). AND each raise is clamped to the best MEASURED rate +
///   margin (`recoverMeasuredMarginFactor` × `recoverMeasuredMargin-
///   Fps`) — the target stays clamped NEAR THE ACHIEVED RATE instead
///   of running away to the cap against a damage-limited pacer.
/// * STEP (bounded): a degrade lowers by `max(1, target / 4)` (a
///   quarter of the current target, minimum 1 fps — bounded per move,
///   never to zero in one step); a recover raises by a fixed
///   `raiseStepFps` (5 fps). The asymmetric steps (fast down, slow up)
///   are the second anti-oscillation layer.
/// * BOUNDS ([floor, cap]): the automatic policy moves the target
///   within [autoFloorFps, autoCapFps] = [5, 240] — the policy NEVER
///   pauses a stream (target 0 is an EXPLICIT user action only) and
///   never exceeds the protocol ceiling. At a bound the policy is a
///   no-op (no repeated sends while the condition persists at the
///   bound).
/// * USER OVERRIDE: an explicit user target set (`setTarget` with
///   `byUser: true`) PAUSES the auto-adjust for that window (manual
///   override) until the user re-enables it (`setAutoEnabled(true)`
///   clears the override); `setAutoEnabled(false)` (manual mode) stops
///   the auto-adjust entirely for the window. While off/overridden the
///   policy's sustain counters are RESET — the policy must observe the
///   condition sustained from the moment it (re)starts.
public enum FrameRateConstants {
    /// 0 = paused (the host emits nothing for the window).
    public static let minFps: UInt32 = 0
    /// The protocol/host ceiling (kFrameRateMaxFps; fps_out_of_range).
    public static let maxFps: UInt32 = 240
    /// The global default target a freshly-preserved window gets (a
    /// typical display refresh; the user changes it via the global
    /// default control).
    public static let defaultGlobalTarget: UInt32 = 60

    // Automatic-policy bounds [floor, cap].
    /// The auto policy never lowers below 5 fps (it never pauses —
    /// pause is an explicit user action).
    public static let autoFloorFps: UInt32 = 5
    /// The auto policy never raises above the protocol ceiling.
    public static let autoCapFps: UInt32 = maxFps
    // Automatic-policy thresholds (documented above).
    public static let degradeQueueThreshold = 8
    public static let degradeLatencyThresholdMs: Int64 = 250
    public static let recoverQueueThreshold = 2
    public static let recoverLatencyThresholdMs: Int64 = 120
    public static let degradeSustainSamples = 5
    public static let recoverSustainSamples = 15
    /// The fixed raise step (fps) — slower than the bounded degrade
    /// step (asymmetric anti-oscillation).
    public static let raiseStepFps: UInt32 = 5
    // Achieved-rate recovery clamp (issue #2, HI-BOX-CLIENT-INPUT-
    // FPS-FIX): a recover raise never lifts the target above the best
    // MEASURED rate (the client's decode FPS or the host's
    // stream_status.actual_fps) times `recoverMeasuredMarginFactor`,
    // plus `recoverMeasuredMarginFps` — the target stays clamped NEAR
    // THE ACHIEVED RATE instead of running away to the cap against a
    // damage-limited pacer.
    public static let recoverMeasuredMarginFactor: Double = 1.2
    public static let recoverMeasuredMarginFps: Double = 10
}

// MARK: - Metrics sample (policy input)

/// One per-window metrics SAMPLE (the unit of the policy's hysteresis —
/// the AppController feeds one per 1 Hz tick, measured from the decode
/// pipeline's `VideoPipeline.frameMetrics()`).
public struct FrameRateMetricsSample: Equatable {
    /// The client's own decode FPS (frames decoded per second, rolling
    /// window) — readout data AND the recovery flow gate (issue #2:
    /// recovery requires actual flow; 0 = nothing decoded in the
    /// rolling window = the latency sample is stale).
    public var decodeFps: Double
    /// The QUEUE DEPTH: decoded frames buffered before display.
    public var queueDepth: Int
    /// The latest ARRIVAL→DISPLAY latency in ms (frame arrival at the
    /// pipeline → presentation); `nil` = no frame presented yet.
    public var latencyMs: Int64?

    public init(decodeFps: Double, queueDepth: Int, latencyMs: Int64?) {
        self.decodeFps = decodeFps
        self.queueDepth = queueDepth
        self.latencyMs = latencyMs
    }
}

// MARK: - Readout (measured FPS + queue + latency, per window)

/// The per-window readout the UI displays (FR-06: "The measured FPS,
/// queue depth, and latency are shown"): the TARGET (what the client
/// asked for), the MEASURED host rate (stream_status.actual_fps — the
/// ACTUAL emitted AU rate, not the target), the client's decode rate,
/// the queue depth, the latency, the stream state/error, and the
/// auto-policy mode.
public struct FrameRateReadout: Equatable {
    public var windowID: String
    /// The client's current TARGET fps for the window (0 = paused).
    public var targetFps: UInt32
    /// The host's MEASURED actual fps (stream_status.actual_fps), once
    /// reported; `nil` = the host has not reported yet.
    public var hostMeasuredFps: Double?
    /// The host's stream state, once reported.
    public var hostState: RWStreamState?
    /// The host's error code ("" = none), once reported.
    public var hostErrorCode: String
    /// The automatic policy is enabled for the window.
    public var autoEnabled: Bool
    /// A user target override is active (auto-adjust paused for the
    /// window until re-enabled).
    public var manualOverride: Bool

    public init(windowID: String, targetFps: UInt32,
                hostMeasuredFps: Double?, hostState: RWStreamState?,
                hostErrorCode: String, autoEnabled: Bool,
                manualOverride: Bool) {
        self.windowID = windowID
        self.targetFps = targetFps
        self.hostMeasuredFps = hostMeasuredFps
        self.hostState = hostState
        self.hostErrorCode = hostErrorCode
        self.autoEnabled = autoEnabled
        self.manualOverride = manualOverride
    }
}

// MARK: - The control model

/// Model-level state machine for the FR-06 CLIENT frame-rate controls:
/// the per-window + global-default target FPS, the fire-and-forget
/// `frame_rate_request` sends (paired-only), the simple + bounded
/// automatic policy (see `FrameRateConstants` for the documented
/// heuristic), and the per-window readout (host measured FPS + stream
/// state/error + auto mode).
///
/// Contract:
/// - PAIRED-ONLY: unpaired, `controlsEnabled` is false and NO
///   `frame_rate_request` is ever sent (the model AND the
///   `SignalingClient.sendFrameRateRequest` gate both enforce it —
///   the client is authoritative).
/// - BOUNDS [0, 240] enforced CLIENT-SIDE: user input is CLAMPED to
///   the range (the applied value is returned); the transport rejects
///   out-of-range values defensively (nothing out-of-range is ever on
///   the wire — the host would answer `invalid_fps` regardless).
/// - GLOBAL DEFAULT: applies to every currently-preserved window
///   (setting it sends one `frame_rate_request` per presented window)
///   AND to every window presented afterwards (registration sends the
///   default for the new window).
/// - PER-WINDOW INDEPENDENCE: each window has its own target, its own
///   auto-policy state (sustain counters, override), and its own
///   readout; one window's metrics/target never touch another's.
/// - THE READOUT SHOWS THE MEASURED RATE, NOT THE TARGET:
///   `hostMeasuredFps` is the host's stream_status.actual_fps (the
///   actual emitted rate — if the source produces 30 and the target is
///   60, the readout says 30, never 60).
public final class FrameRateControlModel {

    /// The automatic policy's outcome for one metrics sample.
    public enum PolicyOutcome: Equatable {
        /// The policy did not act (condition not sustained / at a
        /// bound / auto off or overridden / no data yet).
        case unchanged
        /// The target was lowered (bounded step) + sent.
        case lowered(from: UInt32, to: UInt32)
        /// The target was raised (bounded step) + sent.
        case raised(from: UInt32, to: UInt32)
    }

    // MARK: Public state (read-only; mutated on the model's own thread)

    /// The global default target (applied to new windows; [0, 240]).
    public private(set) var globalDefaultFps: UInt32
    /// The presented window ids, in presentation order (deterministic
    /// iteration for the global-default sends + the UI target).
    public private(set) var presentedWindows: [String] = []
    /// The current target for a window (0 = paused), once presented.
    public func targetFps(for windowID: String) -> UInt32? {
        lock.lock(); defer { lock.unlock() }
        return windows[windowID]?.targetFps
    }
    /// The window's readout (nil = the window is not presented).
    public func readout(for windowID: String) -> FrameRateReadout? {
        lock.lock(); defer { lock.unlock() }
        guard let w = windows[windowID] else { return nil }
        return FrameRateReadout(
            windowID: windowID,
            targetFps: w.targetFps,
            hostMeasuredFps: w.hostMeasuredFps,
            hostState: w.hostState,
            hostErrorCode: w.hostErrorCode,
            autoEnabled: w.autoEnabled,
            manualOverride: w.manualOverride)
    }

    // MARK: Internals

    private let client: SignalingClient
    private let lock = NSLock()
    private var windows: [String: WindowState] = [:]

    /// One window's frame-rate state (independent of every other
    /// window's).
    private final class WindowState {
        var targetFps: UInt32
        var autoEnabled: Bool
        var manualOverride: Bool
        // Hysteresis: sustained-condition streaks (sample counts).
        var degradeStreak = 0
        var recoverStreak = 0
        // The host's last stream_status (the measured rate + state).
        var hostMeasuredFps: Double?
        var hostState: RWStreamState?
        var hostErrorCode = ""

        init(targetFps: UInt32, autoEnabled: Bool) {
            self.targetFps = targetFps
            self.autoEnabled = autoEnabled
            self.manualOverride = false
        }
    }

    public init(client: SignalingClient,
                defaultTargetFps: UInt32 = FrameRateConstants.defaultGlobalTarget) {
        self.client = client
        // The initial global default is clamped like any user input.
        self.globalDefaultFps = Self.clamp(Int(defaultTargetFps))
    }

    /// PAIRED-ONLY gate (the same gate `sendFrameRateRequest`
    /// enforces — the model's check keeps the UI honest: the controls
    /// are disabled while unpaired).
    public var controlsEnabled: Bool {
        client.state == .paired
    }

    // MARK: Bounds (client-side enforcement, matches the host)

    /// Clamp a user-supplied fps to the wire bounds [0, 240]
    /// (negative → 0; > 240 → 240). Out-of-range input is ADJUSTED,
    /// never put on the wire.
    public static func clamp(_ fps: Int) -> UInt32 {
        if fps <= 0 { return 0 }
        if fps > Int(FrameRateConstants.maxFps) {
            return FrameRateConstants.maxFps
        }
        return UInt32(fps)
    }

    // MARK: Window lifecycle (per-window independence)

    /// A window is presented (`window_announce`): give it its own
    /// state (independent policy, fresh readout) with the CURRENT
    /// global default as its initial target — and, while paired, send
    /// the default for it (fire-and-forget). Idempotent per window
    /// (a re-announce does not re-send — the window keeps its state;
    /// the upsert semantics mirror the presentation path). The
    /// registration is PAIRED-ONLY (the announce path is already
    /// paired-only; the backstop keeps "unpaired → nothing registered,
    /// nothing sent" honest). Returns the window's initial/current
    /// target (nil if unpaired).
    @discardableResult
    public func registerWindow(_ windowID: String) -> UInt32? {
        guard client.state == .paired else { return nil }
        lock.lock()
        let fresh = windows[windowID] == nil
        let initial: UInt32
        if let w = windows[windowID] {
            initial = w.targetFps
        } else {
            initial = globalDefaultFps
            windows[windowID] = WindowState(
                targetFps: initial, autoEnabled: true)
            presentedWindows.append(windowID)
        }
        lock.unlock()
        guard fresh else { return initial }
        client.sendFrameRateRequest(windowID: windowID, targetFps: initial,
                                    reason: .userCap)
        return initial
    }

    /// A window is gone (`window_remove`): its target, policy state,
    /// and readout go with the window (idempotent).
    public func removeWindow(_ windowID: String) {
        lock.lock()
        windows.removeValue(forKey: windowID)
        presentedWindows.removeAll { $0 == windowID }
        lock.unlock()
    }

    /// Session teardown (unpairing): NO frame-rate state survives a
    /// re-pairing (the same hygiene as the power / resize / dismissal
    /// state) — the host's per-window targets go with the connection.
    public func reset() {
        lock.lock()
        windows.removeAll()
        presentedWindows.removeAll()
        lock.unlock()
    }

    // MARK: Target FPS controls (per-window + global default)

    /// Set the global default target (UI: the "Global default"
    /// control). Clamped to [0, 240] (out-of-range input is adjusted —
    /// the applied value is returned). While paired, the new default
    /// is sent for EVERY presented window (one fire-and-forget
    /// `frame_rate_request` each — per-window, so each window's
    /// target/policy is updated independently). Unpaired: nothing is
    /// stored-changed and nothing is sent (the control is disabled —
    /// returns nil). Returns the applied default or nil (unpaired).
    @discardableResult
    public func setGlobalDefault(_ fps: Int) -> UInt32? {
        guard controlsEnabled else { return nil }
        let applied = Self.clamp(fps)
        lock.lock()
        let ids = presentedWindows
        globalDefaultFps = applied
        lock.unlock()
        // Fan out to every presented window. The fan-out is a
        // NON-USER set (`byUser: false`): it does NOT pause the
        // auto-adjust (the global default is the BASELINE — auto keeps
        // managing each window unless the user explicitly sets THAT
        // window), and a window already at the value is an honest
        // no-op (no duplicate request — the same-value check inside
        // `setTarget` skips the send).
        for windowID in ids {
            setTarget(windowID: windowID, fps: Int(applied), byUser: false)
        }
        return applied
    }

    /// Set ONE window's target (UI: the per-window control). Clamped
    /// to [0, 240] (the applied value is returned). While paired, one
    /// fire-and-forget `frame_rate_request` (reason `.userCap` — the
    /// v0.1.0 enum has no dedicated "automatic policy" reason; both
    /// user and policy caps are user-side caps) is sent. An EXPLICIT
    /// user set (`byUser: true`) pauses the auto-adjust for the window
    /// (manual override — until `setAutoEnabled(true)` re-enables
    /// it); a non-user set (the global-default fan-out) does NOT
    /// override. Unpaired / unknown window: nothing sent (nil).
    /// A non-user set to an UNCHANGED value is an honest no-op (no
    /// duplicate request); a user set re-asserts (one packet —
    /// explicit intent).
    @discardableResult
    public func setTarget(windowID: String, fps: Int, byUser: Bool) -> UInt32? {
        guard controlsEnabled else { return nil }
        let applied = Self.clamp(fps)
        lock.lock()
        guard let w = windows[windowID] else {
            lock.unlock()
            return nil
        }
        if byUser {
            w.manualOverride = true
            // A manual override stops the auto-adjust mid-streak.
            w.degradeStreak = 0
            w.recoverStreak = 0
        }
        let unchanged = w.targetFps == applied
        w.targetFps = applied
        lock.unlock()
        if unchanged && !byUser { return applied }
        client.sendFrameRateRequest(windowID: windowID, targetFps: applied,
                                    reason: .userCap)
        return applied
    }

    /// Enable/disable the automatic policy for ONE window (UI: the
    /// "Auto-adjust" toggle). Enabling ALSO clears a manual override —
    /// re-enabling restores the auto-adjust (the override is the
    /// "paused until re-enabled" state). Disabling is manual mode: no
    /// auto-adjust sends for the window. Neither sends a
    /// `frame_rate_request` (it only changes the policy's authority).
    public func setAutoEnabled(windowID: String, enabled: Bool) {
        lock.lock()
        defer { lock.unlock() }
        guard let w = windows[windowID] else { return }
        w.autoEnabled = enabled
        if enabled {
            w.manualOverride = false
        }
        // The policy must observe its condition sustained from the
        // moment it (re)starts — no half-accumulated streak.
        w.degradeStreak = 0
        w.recoverStreak = 0
    }

    // MARK: Host stream_status (the measured-rate source)

    /// The host's `stream_status` (AppController routes the
    /// `onStreamStatus` callback here, paired-only): store the
    /// MEASURED actual fps + state + error code for the window's
    /// readout (the host reports the ACTUAL emitted AU rate — the
    /// readout shows that, not the target). A status for a window that
    /// is not presented is an honest no-op (the host only streams
    /// announced windows).
    public func applyStreamStatus(_ status: StreamStatus) {
        lock.lock()
        defer { lock.unlock() }
        guard let w = windows[status.windowID] else { return }
        w.hostMeasuredFps = status.actualFps
        w.hostState = status.state
        w.hostErrorCode = status.errorCode
    }

    // MARK: The automatic policy (simple + bounded + hysteresis)

    /// Feed ONE metrics sample for a window (the AppController calls
    /// this at 1 Hz from the pipeline's `frameMetrics()`). Evaluates
    /// the documented heuristic (see `FrameRateConstants`): a
    /// SUSTAINED degrade condition lowers the target by the bounded
    /// step `max(1, target/4)`; a SUSTAINED (longer) recover condition
    /// raises it by the fixed `raiseStepFps` — recovery additionally
    /// requires ACTUAL FLOW (decode FPS or the host's measured rate >
    /// 0; issue #2) and each raise is clamped to the achieved rate +
    /// margin; the target is confined to [autoFloorFps, autoCapFps]
    /// (the policy never pauses). Each adjustment sends ONE
    /// fire-and-forget `frame_rate_request`. Returns the outcome (the
    /// UI/tests observe it; the send is a side effect only when the
    /// target actually moved).
    @discardableResult
    public func applyMetrics(windowID: String,
                             sample: FrameRateMetricsSample) -> PolicyOutcome {
        lock.lock()
        guard let w = windows[windowID],
              w.autoEnabled, !w.manualOverride else {
            lock.unlock()
            return .unchanged
        }
        let target = w.targetFps
        // PAUSE IS STABLE: target 0 is an explicit user action (or the
        // global default) — the automatic policy NEVER un-pauses a
        // paused stream (the symmetric invariant to "never pauses").
        guard target != 0 else {
            lock.unlock()
            return .unchanged
        }

        // The documented condition test (nil latency = no data yet →
        // only the queue can degrade; good ALWAYS requires latency
        // data — "latency is low" must be observed, not assumed).
        let bad = sample.queueDepth >= FrameRateConstants.degradeQueueThreshold
            || (sample.latencyMs.map {
                $0 >= FrameRateConstants.degradeLatencyThresholdMs } ?? false)
        let good = sample.queueDepth <= FrameRateConstants.recoverQueueThreshold
            && (sample.latencyMs.map {
                $0 <= FrameRateConstants.recoverLatencyThresholdMs } ?? false)

        // ACTUAL-FLOW GATE (issue #2, HI-BOX-CLIENT-INPUT-FPS-FIX):
        // recovery additionally requires ACTUAL FLOW — the client's
        // decode rate or the host's measured rate > 0. decodeFps == 0
        // means nothing was decoded in the rolling window, so the
        // sample's latency is STALE (the pipeline retains the last
        // presented frame's latency): a static/stalled window would
        // otherwise look "good" forever (empty queue + stale-low
        // latency) and ramp the target against a dead stream. No flow
        // → the sample is no-data for recovery (the streak restarts).
        let hostMeasured = w.hostMeasuredFps ?? 0
        let hasFlow = sample.decodeFps > 0 || hostMeasured > 0

        var outcome: PolicyOutcome = .unchanged
        var newTarget: UInt32?

        if bad {
            // Sustain the degrade (a single-frame blip never acts).
            w.recoverStreak = 0
            w.degradeStreak += 1
            if w.degradeStreak >= FrameRateConstants.degradeSustainSamples,
               target > FrameRateConstants.autoFloorFps {
                // Bounded step: a quarter of the current target, min 1.
                let step = max(1, target / 4)
                newTarget = max(FrameRateConstants.autoFloorFps,
                                target - step)
                outcome = .lowered(from: target, to: newTarget!)
                // Cooldown: the condition must re-sustain from scratch
                // after any move (no machine-gun sends).
                w.degradeStreak = 0
                w.recoverStreak = 0
            }
        } else if good, hasFlow {
            // Sustain the recover (3× longer than the degrade —
            // asymmetric anti-oscillation).
            w.degradeStreak = 0
            w.recoverStreak += 1
            if w.recoverStreak >= FrameRateConstants.recoverSustainSamples,
               target < FrameRateConstants.autoCapFps {
                // ACHIEVED-RATE CLAMP (issue #2): a raise never lifts
                // the target above the best MEASURED rate (the client's
                // decode rate or the host's measured rate) + margin —
                // the target stays clamped NEAR THE ACHIEVED RATE
                // instead of running away to the cap against a
                // damage-limited pacer. At/below the clamp the raise is
                // a no-op (the same bound semantics as the cap: no
                // repeated sends, the streak persists).
                let measured = max(sample.decodeFps, hostMeasured)
                let ceiling = measured
                    * FrameRateConstants.recoverMeasuredMarginFactor
                    + FrameRateConstants.recoverMeasuredMarginFps
                let stepped = Double(target)
                    + Double(FrameRateConstants.raiseStepFps)
                let capped = min(min(Double(FrameRateConstants.autoCapFps),
                                      stepped), ceiling)
                if capped > Double(target) {
                    newTarget = UInt32(capped.rounded(.down))
                    outcome = .raised(from: target, to: newTarget!)
                    w.degradeStreak = 0
                    w.recoverStreak = 0
                }
            }
        } else {
            // Neither band (or good metrics with NO flow — issue #2:
            // a static/stalled window whose latency sample is stale):
            // the condition is not sustainably good — both streaks
            // restart.
            w.degradeStreak = 0
            w.recoverStreak = 0
        }

        if let applied = newTarget {
            w.targetFps = applied
            lock.unlock()
            // One adjustment → ONE fire-and-forget request (paired
            // only — the tick runs while paired; the send gate is the
            // backstop).
            client.sendFrameRateRequest(windowID: windowID,
                                        targetFps: applied,
                                        reason: .userCap)
            return outcome
        }
        lock.unlock()
        return outcome
    }

    // MARK: Readout text (L10n — centralized resources only)

    /// The stats line for the UI (FR-06 readout): the target, the
    /// MEASURED host rate (stream_status.actual_fps — the actual
    /// emitted rate, NOT the target), the client's decode rate, the
    /// queue depth, and the latency. Missing values show the honest
    /// "—" placeholder (nothing is invented). All user-facing strings
    /// go through `L10n`.
    public func statsText(windowID: String,
                          decodeFps: Double?,
                          queueDepth: Int?,
                          latencyMs: Int64?) -> String {
        guard let r = readout(for: windowID) else { return "" }
        let targetPart = r.targetFps == 0
            ? L10n.t("video.fps.paused")
            : String(format: L10n.t("video.fps.fpsInt"), r.targetFps)
        let hostPart: String
        if r.hostState == .error {
            // A typed host error: the error code is the honest detail
            // (machine codes stay out of resources — the same
            // convention as the power / window-action results).
            hostPart = r.hostErrorCode.isEmpty
                ? L10n.t("video.fps.errorNoCode")
                : String(format: L10n.t("video.fps.error"),
                         r.hostErrorCode)
        } else if let fps = r.hostMeasuredFps {
            hostPart = String(format: L10n.t("video.fps.fpsValue"), fps)
        } else {
            hostPart = L10n.t("video.fps.na")
        }
        let decodePart: String
        if let d = decodeFps {
            decodePart = String(format: L10n.t("video.fps.fpsValue"), d)
        } else {
            decodePart = L10n.t("video.fps.na")
        }
        let queuePart: String
        if let q = queueDepth {
            queuePart = String(q)
        } else {
            queuePart = L10n.t("video.fps.na")
        }
        let latencyPart: String
        if let ms = latencyMs {
            latencyPart = String(format: L10n.t("video.fps.ms"), ms)
        } else {
            latencyPart = L10n.t("video.fps.na")
        }
        var text = String(format: L10n.t("video.fps.stats"),
                          targetPart, hostPart, decodePart, queuePart,
                          latencyPart)
        // The auto-policy mode (the user must see when the target is
        // moving on its own — and when it is paused by an override).
        if r.autoEnabled && r.manualOverride {
            text += " · " + L10n.t("video.fps.autoPaused")
        } else if r.autoEnabled {
            text += " · " + L10n.t("video.fps.autoOn")
        } else {
            text += " · " + L10n.t("video.fps.autoOff")
        }
        return text
    }
}
