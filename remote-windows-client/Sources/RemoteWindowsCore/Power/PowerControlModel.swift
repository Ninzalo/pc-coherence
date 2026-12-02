import Foundation

// MARK: - Power confirmation (task RW-C-010, FR-08 client)

/// The confirmation presented BEFORE any power request goes on the wire
/// (FR-08: the user must explicitly confirm a destructive action).
///
/// It NAMES THE PC — the paired Host's name (from the pairing
/// challenge's `host_name`, held by the `SignalingClient`) — and warns
/// about the effect. The PC name is substituted into the localized
/// string (never hardcoded); all strings go through `L10n` (plan rule:
/// centralized resources only).
///
/// Unsaved-data honesty: the v0.1.0 `SystemPowerResult` schema (host
/// RW-H-015) carries NO unsaved-data/warning field (only action/state/
/// error_code/safe_message), so the client cannot know a host-side
/// unsaved-data state — it does not fabricate one. The SHUT DOWN
/// confirmation therefore always shows the generic "Any unsaved data
/// will be lost" warning (the shutdown effect is unknown-data-loss);
/// SLEEP warns only that the computer goes to sleep.
public struct PowerConfirmation: Equatable {
    public let action: RWPowerAction
    /// The paired PC's name, as named in the dialog (e.g. "DESKTOP-PC").
    public let hostName: String

    public init(action: RWPowerAction, hostName: String) {
        self.action = action
        self.hostName = hostName
    }

    /// Dialog title: "Put DESKTOP-PC to sleep?" / "Shut down DESKTOP-PC?"
    public var title: String {
        let key = action == .sleep ? "power.sleep.confirmTitle"
            : "power.shutdown.confirmTitle"
        return String(format: L10n.t(key), hostName)
    }

    /// Dialog message: the effect warning. SHUTDOWN: "This will shut
    /// down the Windows computer. Any unsaved data will be lost.";
    /// SLEEP: "The Windows computer will go to sleep."
    public var message: String {
        let key = action == .sleep ? "power.sleep.confirmMessage"
            : "power.shutdown.confirmMessage"
        return String(format: L10n.t(key), hostName)
    }
}

// MARK: - Power control model (FR-08 client; host RW-H-015)

/// Model-level state machine for the client's Sleep / Shut Down power
/// controls (FR-08 client half; completes the power story with the host
/// power adapter, RW-H-015). AppKit-free and unit-testable; the
/// AppController renders the confirmation dialog (code-reviewed
/// headless) and applies the status text.
///
/// Contract (mirrors the host's, so one request → one result end to
/// end):
/// - `begin(action:)` builds and returns the CONFIRMATION (naming the
///   PC + the effect warning) BEFORE any packet; NO power_request is
///   sent while the dialog is open.
/// - `cancel()` sends NOTHING — the dialog closes, the session state is
///   untouched.
/// - `confirm()` sends EXACTLY ONE `system_power_request` (the right
///   action: SLEEP or SHUTDOWN) via the paired-only
///   `SignalingClient.sendSystemPowerRequest`.
/// - NO auto-retry: when the host's typed `system_power_result`
///   arrives (`applyResult`), it is REPORTED (state + status text with
///   the host's safe message, shown verbatim). The model never resends;
///   the user retries explicitly by re-invoking the control (a fresh
///   confirmation + a fresh request).
/// - PAIRED-ONLY: unpaired, `controlsEnabled` is false, `begin` returns
///   `nil`, and nothing is ever sent (PROTOCOL §6).
/// - No parallel power requests: while one request is in flight
///   (`.awaitingResult`), `begin` returns `nil` (duplicate power
///   actions are dangerous).
public final class PowerControlModel {

    /// The user-visible lifecycle of a power action.
    public enum Phase: Equatable {
        /// Nothing in flight; the controls may be invoked.
        case idle
        /// The confirmation dialog is open; NO packet has been sent.
        case awaitingConfirmation(RWPowerAction)
        /// Confirmed: exactly one request is in flight, the typed
        /// result is pending.
        case awaitingResult(RWPowerAction)
        /// The host's typed result arrived and was reported to the user.
        /// A retry is possible (explicit user re-invocation only).
        case reported(SystemPowerResult)
    }

    private let client: SignalingClient
    public private(set) var phase: Phase = .idle

    public init(client: SignalingClient) {
        self.client = client
    }

    /// PAIRED-ONLY gate (PROTOCOL §6; the same gate
    /// `sendSystemPowerRequest` enforces — the model's check keeps the
    /// UI honest: the controls are disabled while unpaired).
    public var controlsEnabled: Bool {
        client.state == .paired
    }

    /// The PC the confirmation will name (the paired host's name from
    /// the pairing challenge; `nil` before pairing).
    public var hostName: String? {
        client.hostName
    }

    /// Invoke a power control (Sleep or Shut Down): present the
    /// confirmation. Returns the confirmation (the dialog content) and
    /// moves to `.awaitingConfirmation` — or `nil` (state unchanged,
    /// NOTHING sent) when the session is unpaired / the host name is
    /// unknown / a request is already in flight.
    @discardableResult
    public func begin(action: RWPowerAction) -> PowerConfirmation? {
        guard controlsEnabled,
              let name = hostName, !name.isEmpty else {
            return nil
        }
        if case .awaitingResult = phase {
            // One request → one result: no second power request while
            // the first's result is still pending (duplicate power
            // actions are dangerous — the host's no-auto-retry contract
            // is mirrored client-side).
            return nil
        }
        phase = .awaitingConfirmation(action)
        return PowerConfirmation(action: action, hostName: name)
    }

    /// CANCEL: close the confirmation dialog. NO packet is sent — the
    /// session is untouched and the controls return to idle.
    public func cancel() {
        if case .awaitingConfirmation = phase {
            phase = .idle
        }
    }

    /// CONFIRM: send EXACTLY ONE `system_power_request` for the pending
    /// action. Returns `false` (sends nothing, state unchanged) when
    /// there is no pending confirmation or the paired-only send fails
    /// (the session dropped between begin and confirm).
    @discardableResult
    public func confirm() -> Bool {
        guard case .awaitingConfirmation(let action) = phase,
              client.sendSystemPowerRequest(action) else {
            if case .awaitingConfirmation = phase {
                // The send failed (unpaired): clear the stale
                // confirmation so the user can retry cleanly.
                phase = .idle
            }
            return false
        }
        phase = .awaitingResult(action)
        return true
    }

    /// The host's typed result (AppController routes the
    /// `onSystemPowerResult` callback here): REPORT it. The model never
    /// resends — no auto-retry; the failure/acceptance is shown in the
    /// status text (`statusText(for:)`) and the user may retry by
    /// re-invoking the control (fresh confirmation + fresh request).
    public func applyResult(_ result: SystemPowerResult) {
        phase = .reported(result)
    }

    /// Session teardown (disconnect / re-pairing): no pending power
    /// request survives a re-pairing (same hygiene as the dismissal and
    /// catalog state).
    public func reset() {
        phase = .idle
    }

    /// The user-facing status line for a reported result. The host's
    /// `safe_message` is host-side user-facing text and is shown
    /// VERBATIM (machine error codes / kinds stay out of resources —
    /// the same convention as the pairing and window-action results);
    /// the error code is the honest fallback when the host sent none.
    /// Accepted: "Power request accepted: Windows is entering sleep";
    /// denied (e.g. `privilege_denied`): "Power request denied: The
    /// host does not have shutdown privilege"; failed likewise.
    public func statusText(for result: SystemPowerResult) -> String {
        let detail = result.safeMessage.isEmpty ? result.errorCode
            : result.safeMessage
        let key: String
        switch result.state {
        case .accepted:
            key = "power.result.accepted"
        case .denied:
            key = "power.result.denied"
        case .failed, .unspecified:
            key = "power.result.failed"
        }
        return String(format: L10n.t(key), detail)
    }
}
