import Foundation

/// Model-level state machine for the SYNCHRONIZED remote-window resize
/// (task RW-C-011, FR-04 client; host half RW-H-020). AppKit-free and
/// unit-tested; the AppController renders the affordance (code-reviewed
/// headless) and applies the status text.
///
/// The documented model (local scale ↔ host tracking, RW-C-007):
/// - The client's video window is USER-RESIZABLE. A local (user) resize
///   only changes the CLIENT presentation: the video scales to the new
///   content size (aspect-fit letterbox, `VideoContentScale`) — the
///   remote window is UNCHANGED.
/// - The Host's announced geometry is the window's RESTING size: on
///   every host re-announce / `window_update` the existing RW-C-007
///   path re-tracks the NSWindow to the Host's (DPI-aware) geometry.
/// - A SYNCHRONIZED resize is an explicit user action ("Resize Remote
///   Window"): ONE `resize_request` carries the window's CURRENT local
///   content size, converted to the Host's physical pixels at the
///   window's own DPI scale (the inverse of `RemoteWindowGeometry`'s
///   mapping). The Host resizes the remote window (SIZE-only, clamped
///   to sane bounds, RW-H-020) and answers with a typed `resize_ack`
///   carrying the APPLIED (post-clamp) size. The Host then
///   re-announces the new geometry as `window_update`, which re-tracks
///   the client window to the applied size (the new resting size).
///
/// Gates (the model is the backstop; the UI mirror is the gate the user
/// sees):
/// - PAIRED-ONLY (PROTOCOL §6; the same gate as input / window_action,
///   RW-C-008 — `SignalingClient.sendResizeRequest` enforces it too).
/// - CAPABILITY-GATED: the Host advertised `resize` in its HELLO
///   (RW-H-020). Without it the affordance is hidden/disabled and NO
///   packet is ever sent (capability honesty, both directions).
///
/// DEBOUNCE (one request per resize gesture, never per pixel):
/// a continuous user drag calls `noteLocalResize` for every
/// intermediate size — that records the size but SENDS NOTHING. The
/// packet goes out exactly once, on `commitResize` (the end of the
/// gesture / the explicit affordance), and only when the size changed
/// since the last committed request (a re-commit at the same size is an
/// honest no-op — no duplicate `resize_request`). One request is in
/// flight at a time (`.inFlight`); the Host's typed ack closes the
/// round trip (one request → at most one ack; no auto-retry — a failed
/// ack is reported and the user retries by re-invoking, which commits
/// again with the current size).
public final class RemoteWindowResizeController {

    public enum Phase: Equatable {
        /// Nothing in flight; a commit may be sent.
        case idle
        /// Exactly one `resize_request` is in flight; the typed ack is
        /// pending. No second request goes out while this holds.
        case inFlight
        /// The Host's typed `resize_ack` arrived and was reported.
        case reported(ResizeAck)
    }

    /// The outcome of a commit attempt (the AppController surfaces the
    /// gated/no-op cases instead of a silent no-op — plan rule 6).
    public enum CommitOutcome: Equatable {
        /// Exactly one `resize_request` was sent.
        case sent
        /// PAIRED-ONLY / CAPABILITY gate: unpaired or the Host's HELLO
        /// did not advertise `resize`. Nothing was sent.
        case gated
        /// A request is already in flight (the one-request-at-a-time
        /// gate). Nothing was sent.
        case inFlight
        /// The size equals the last committed size for the window — an
        /// unchanged re-commit is a no-op (the debounce tail). Nothing
        /// was sent.
        case unchanged
        /// The client size / DPI geometry did not convert to a valid
        /// remote-pixel size. Nothing was sent.
        case invalidSize
    }

    private let client: SignalingClient
    public private(set) var phase: Phase = .idle
    /// Latest local content size (points) noted per window during a
    /// resize gesture. Bookkeeping only — NOTE calls never send.
    private var pendingSizes: [String: CGSize] = [:]
    /// Last size (points) actually SENT per window — the "unchanged"
    /// guard of the debounce.
    private var lastCommitted: [String: CGSize] = [:]
    /// The Host's applied (post-clamp) size in physical pixels per
    /// window, from a successful ack. Cleared on a failed ack.
    private var appliedSizes: [String: (widthPx: UInt32, heightPx: UInt32)] = [:]
    /// The most recent typed ack (reported; a failed ack is the honest
    /// last state until the user re-invokes).
    public private(set) var lastAck: ResizeAck?

    public init(client: SignalingClient) {
        self.client = client
    }

    /// True while exactly one request is in flight (its ack pending).
    public var isInFlight: Bool {
        if case .inFlight = phase { return true }
        return false
    }

    /// The AFFORDANCE gate: PAIRED-ONLY + the Host advertised the
    /// `resize` capability in its HELLO (RW-H-020). Unpaired (or no
    /// HELLO yet, or a HELLO without `resize`) ⇒ the affordance is
    /// hidden/disabled and nothing is ever sent.
    public var controlsEnabled: Bool {
        client.state == .paired
            && (client.hostHello?.capabilities.contains(.resize) ?? false)
    }

    /// DEBOUNCE: note the window's latest LOCAL content size (points)
    /// as the user drags a resize. This SENDS NOTHING — the packet goes
    /// out once, on `commitResize` (the end of the gesture).
    public func noteLocalResize(_ size: CGSize, for windowID: String) {
        pendingSizes[windowID] = size
    }

    /// The size noted for a window by the last `noteLocalResize`
    /// (points; `nil` when nothing was noted this gesture).
    public func pendingSize(for windowID: String) -> CGSize? {
        pendingSizes[windowID]
    }

    /// COMMIT the resize gesture: send AT MOST ONE `resize_request`
    /// (window_id + the requested REMOTE client-area size in physical
    /// pixels — `clientSize` converted at the window's own DPI scale
    /// via `RemoteWindowGeometry.remotePixelSize`, the inverse of the
    /// RW-C-007 host→client mapping). Gated per the class contract;
    /// one request in flight at a time; unchanged size = no-op.
    @discardableResult
    public func commitResize(for windowID: String,
                             record: RemoteWindowRecord,
                             size: CGSize) -> CommitOutcome {
        guard controlsEnabled else { return .gated }
        if isInFlight { return .inFlight }
        if let last = lastCommitted[windowID], last == size {
            return .unchanged
        }
        guard let px = RemoteWindowGeometry.remotePixelSize(
            forClientSize: size, record: record) else {
            return .invalidSize
        }
        let request = ResizeRequest(windowID: windowID,
                                    clientWidthPx: px.widthPx,
                                    clientHeightPx: px.heightPx)
        guard client.sendResizeRequest(request) else {
            // The paired-only send is the authoritative gate (the
            // session dropped between check and send): nothing went
            // out; report it as gated, not sent.
            return .gated
        }
        lastCommitted[windowID] = size
        pendingSizes[windowID] = size
        phase = .inFlight
        return .sent
    }

    /// The Host's typed `resize_ack` (the `SignalingClient` routes it
    /// paired-only; the AppController applies it here): one request →
    /// one ack. A successful ack records the APPLIED (post-clamp) size
    /// — the size the Host actually set (a clamp-down is the honest
    /// result, surfaced via `statusText`). A failed ack records the
    /// error (the host's machine code; the v0.1.0 ack carries no safe
    /// message). NO auto-retry — the user retries by re-invoking the
    /// affordance (a fresh commit with the current size).
    public func applyAck(_ ack: ResizeAck) {
        lastAck = ack
        if ack.ok {
            appliedSizes[ack.windowID] = (ack.actualWidthPx,
                                          ack.actualHeightPx)
        } else {
            appliedSizes[ack.windowID] = nil
        }
        phase = .reported(ack)
    }

    /// The Host's applied (post-clamp) size in physical pixels for a
    /// window, from the last successful ack (`nil` otherwise).
    public func appliedSize(for windowID: String)
        -> (widthPx: UInt32, heightPx: UInt32)? {
        appliedSizes[windowID]
    }

    /// The user-facing status line for the current phase (L10n; the
    /// applied pixel size is substituted, the failed ack's error code
    /// is the honest verbatim detail — the v0.1.0 `resize_ack` carries
    /// no safe_message, machine-code-as-fallback per the power /
    /// window-action convention).
    public func statusText() -> String {
        switch phase {
        case .idle:
            return ""
        case .inFlight:
            return L10n.t("video.resize.pending")
        case .reported(let ack):
            if ack.ok {
                return String(format: L10n.t("video.resize.applied"),
                              ack.actualWidthPx, ack.actualHeightPx)
            }
            return String(format: L10n.t("video.resize.failed"),
                          ack.errorCode)
        }
    }

    /// Session teardown (disconnect / re-pairing): no pending resize
    /// request or applied size survives a re-pairing (the same hygiene
    /// as the power and dismissal state).
    public func reset() {
        phase = .idle
        pendingSizes.removeAll()
        lastCommitted.removeAll()
        appliedSizes.removeAll()
        lastAck = nil
    }
}
