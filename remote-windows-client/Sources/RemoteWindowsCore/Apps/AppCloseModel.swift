import Foundation

/// Per-app close lifecycle (FR-12, PROTOCOL.md §11; the client half of
/// the Host's merged `close_app` support, schema 0.2.0).
///
/// State machine (the AppKit Close column renders it):
///
///     idle ──(close click)──▶ pendingResult ──(result ok)──▶ closing
///        ▲                         │                          │
///        │                         └──(result failed)─────────┤
///        │                                                    │
///        │   failed: the app is STILL running; the host's     │
///        │   safe message is surfaced and the close is        │
///        │   RETRYABLE (one explicit click = one fresh        │
///        │   request)                                         │
///        │                                                    │
///        └──(app_status `closed` sweep)───────────────────────┘
///
/// - `pendingResult`: a `close_app` request is in flight (the Close
///   button is disabled; the host answers with ONE typed
///   `close_app_result`).
/// - `closing`: the host confirmed the close (`ok = true`). The row
///   is NOT cleared optimistically — the Host's existing `app_status`
///   `closed` sweep (heartbeat piggyback, RW-H-008) is the
///   AUTHORITATIVE "the app is gone" signal (PROTOCOL §11: the client
///   MUST NOT wait for anything else after `ok = true`, and the sweep
///   is how the client learns the app is gone). The button stays
///   disabled until the sweep flips the launch phase back to `idle`
///   (after which it is simply disabled again — the app is no longer
///   open).
/// - `failed(safeMessage:)`: the host reported a close failure
///   (§11: not_found / not_running / close_refused / close_failed;
///   unpaired requests are answered `not_paired` by the host's §6
///   authorization gate): the app is still running, the host's safe
///   message is surfaced, and the close is retryable.
///
/// PAIRED-ONLY (PROTOCOL §6): unpaired, NOTHING is ever sent (the
/// Host would answer with a typed `not_paired` anyway — the client
/// gate keeps the UI honest and the wire quiet). The Host's HELLO has
/// no `close` capability (the capability set is the fixed v0.1.0 one),
/// so pairing alone is the gate — the same gate shape as the power
/// controls (RW-C-010), which are gated on pairing + the `power`
/// capability.
///
/// ONE REQUEST, ONE RESULT, NO AUTO-RETRY (the launch / power
/// discipline, PROTOCOL §10): `close(appID:)` sends AT MOST ONE
/// `close_app` (a fresh `request_id` each click). The host's typed
/// `close_app_result` is applied via `applyCloseResult`; a failure is
/// reported — the model NEVER resends; a retry is one EXPLICIT user
/// click.
///
/// The model reads the app's "open" state from the `CatalogLaunchModel`
/// (started/running phases — the host is the source of truth) and does
/// NOT touch any window: the app's video windows close automatically
/// via the EXISTING `window_remove` path once the app exits (one
/// writer — the host-driven presentation path).
///
/// AppKit-free and unit-tested; the AppKit catalog table (the Close
/// column) reads this model on the main queue (callbacks arrive on the
/// transport queue; the UI hops to main).
public enum AppClosePhase: Equatable {
    /// No close in progress (the Close button is enabled when the app
    /// is open and the session is paired).
    case idle
    /// A `close_app` request is in flight; awaiting the host's
    /// `close_app_result` (the Close button is disabled).
    case pendingResult
    /// The host confirmed the close (`ok = true`); awaiting the
    /// authoritative `app_status` `closed` sweep (the Close button
    /// stays disabled — the row is kept as-is).
    case closing
    /// The close failed: the app is still running; the host's safe
    /// message is surfaced and the Close button is re-enabled (the
    /// user may retry).
    case failed(safeMessage: String)
}

public final class AppCloseModel {

    /// The outcome of a close attempt (the AppKit layer surfaces the
    /// gated/not-open cases instead of a silent no-op — plan rule 6).
    public enum CloseOutcome: Equatable {
        /// Exactly one `close_app` was sent (the phase is
        /// `pendingResult`).
        case sent
        /// PAIRED-ONLY gate: the session is not paired (or dropped
        /// between check and send). Nothing was sent.
        case gated
        /// The app is not open (the launch phase is not started/
        /// running). Nothing was sent (the Close control is disabled
        /// for such rows — this is the backstop).
        case notOpen
        /// A close is already in flight for this app (one request,
        /// one result — a second click changes nothing).
        case alreadyPending
    }

    private let client: SignalingClient
    private let launchModel: CatalogLaunchModel

    private var closeStates: [String: AppClosePhase] = [:]

    public init(client: SignalingClient, launchModel: CatalogLaunchModel) {
        self.client = client
        self.launchModel = launchModel
    }

    // MARK: State

    public func closeState(for appID: String) -> AppClosePhase {
        closeStates[appID] ?? .idle
    }

    /// The CLOSE control gate: PAIRED-ONLY (PROTOCOL §6). The Host's
    /// HELLO has no `close` capability — close_app is a gated control
    /// kind (like power), so pairing alone is the client gate; the
    /// host's own authorization gate is the backstop (`not_paired`).
    public var closeControlsEnabled: Bool {
        client.state == .paired
    }

    /// The app is "open": the host reported it `started` or `running`
    /// (the launch model's phase — the host is the source of truth;
    /// `launching` is not open yet, `failed` never started).
    public func isOpen(_ phase: CatalogLaunchPhase) -> Bool {
        switch phase {
        case .started, .running:
            return true
        case .idle, .launching, .failed:
            return false
        }
    }

    public func isOpen(appID: String) -> Bool {
        isOpen(launchModel.launchState(for: appID))
    }

    /// The per-row Close button: enabled IFF the session is paired AND
    /// the app is open AND no close is in flight (a `failed` close is
    /// retryable — the app is still running).
    public func closeEnabled(appID: String) -> Bool {
        guard closeControlsEnabled, isOpen(appID: appID) else { return false }
        switch closeState(for: appID) {
        case .idle, .failed:
            return true
        case .pendingResult, .closing:
            return false
        }
    }

    // MARK: Close control

    /// Ask the Host to gracefully close one open app by its stable
    /// `app_id` (FR-12; PROTOCOL §11). Sends AT MOST ONE `close_app`
    /// (`app_id` + the tracked `application_session_id` when the launch
    /// model knows it — the stale-session guard; ABSENT when unknown —
    /// never a path, command, PID, or window handle; PROTOCOL §4/§10).
    /// The host answers with ONE typed `close_app_result` (routed to
    /// `onCloseAppResult` → `applyCloseResult`). NO auto-retry: a
    /// failed close is reported; the user retries by clicking Close
    /// again (one more fresh request).
    @discardableResult
    public func close(appID: String) -> CloseOutcome {
        guard closeControlsEnabled else { return .gated }
        let phase = launchModel.launchState(for: appID)
        guard isOpen(phase) else { return .notOpen }
        switch closeState(for: appID) {
        case .pendingResult, .closing:
            return .alreadyPending
        case .idle, .failed:
            break
        }
        let sessionID: String?
        switch phase {
        case .started(let s):
            sessionID = s
        case .running(let s):
            sessionID = s
        default:
            sessionID = nil
        }
        guard client.closeApp(appID: appID, sessionID: sessionID) else {
            // The paired-only send is the authoritative gate (the
            // session dropped between check and send): nothing went
            // out; report it as gated, not sent.
            return .gated
        }
        closeStates[appID] = .pendingResult
        return .sent
    }

    /// Host `close_app_result` (the typed reply to our `close_app` —
    /// one request → one result, routed to `onCloseAppResult`).
    /// `ok = true`: `closing` — the row is NOT cleared; the Host's
    /// `app_status` `closed` sweep (applied via `applyAppStatus`) is
    /// the authoritative "gone" signal. `ok = false`: `failed` with
    /// the host's safe message (falling back to the machine error
    /// code, which is safe to show) — the app is still running and
    /// the close is retryable. A result for an app with NO pending
    /// close (e.g. the sweep already arrived, or the session was
    /// reset) is a LATE/duplicate reply: it is ignored — one request
    /// → one result, and a stale reply never re-enters state.
    public func applyCloseResult(_ result: CloseAppResult) {
        guard closeStates[result.appID] == .pendingResult else { return }
        if result.ok {
            closeStates[result.appID] = .closing
        } else {
            let message = result.safeMessage.isEmpty ? result.errorCode : result.safeMessage
            closeStates[result.appID] = .failed(safeMessage: message)
        }
    }

    /// Host `app_status` (heartbeat-piggybacked liveness): the
    /// `closed` sweep is the AUTHORITATIVE "the app is gone" signal —
    /// it clears the close state (the launch model's own sweep flips
    /// the phase to `idle`, after which the Close button is simply
    /// disabled because the app is no longer open). `running` keeps
    /// any in-flight close state as-is (the host is only confirming
    /// liveness — the close RESULT decides; §11).
    public func applyAppStatus(_ status: AppStatus) {
        if status.state == .closed {
            closeStates[status.appID] = nil
        }
    }

    /// Drop all close state (session teardown — the same hygiene as
    /// the launch model's `reset`: no in-flight close survives a
    /// re-pairing).
    public func reset() {
        closeStates = [:]
    }
}
