import Foundation

/// Per-app launch lifecycle phase (task RW-C-002, FR-02; the launch
/// control added by task RW-C-013, FR-09 client).
///
/// `idle` → (launch clicked) → `launching` → `started` | `failed`;
/// host `app_status` events refine or reset the phase:
/// - `running` → `running` (host-observed liveness, heartbeat-piggybacked);
/// - `closed` → back to `idle` (the app can be relaunched) — except a
///   `failed` phase keeps its safe message so the user still sees why the
///   last attempt failed.
/// The client shows exactly what the host reports: `started` stays
/// `started` until the host says more, and `window_detected` is never
/// invented by the client.
public enum CatalogLaunchPhase: Equatable {
    case idle
    case launching
    /// Host reported the process started (launch_result `started`).
    case started(sessionID: String?)
    /// Host reported the app is running (app_status `running`).
    case running(sessionID: String)
    case failed(safeMessage: String)
}

/// In-memory catalog + per-app launch state + the launch control
/// (task RW-C-002, extended by task RW-C-013 for FR-09 "named-app
/// launch", client half; the host half is RW-H-019).
///
/// The Windows Host is the source of truth: the catalog is replaced
/// wholesale on every `app_catalog`, launch state follows the host's
/// `launch_result`/`app_status`, and everything resets on disconnect —
/// nothing is persisted.
///
/// HOST CONTRACT (assessed for RW-C-013; the canonical
/// `remote_windows.proto` + the host's SessionAuth / LaunchService —
/// consumed as-is, NO protocol change):
/// - CATALOG DELIVERY is REQUEST-DRIVEN: the client sends
///   `app_catalog_request` (request_id; force_rescan) after pairing —
///   the `SignalingClient` does this exactly once per pairing, and
///   again on the host's `app_catalog_changed` notice (which the host
///   piggybacks on its heartbeat reply when the catalog revision
///   changed). The host answers PAIRED sessions with `app_catalog`
///   (catalog_revision + entries[app_id, display_name, type, icon_ref,
///   available]); unpaired requests are dropped (the catalog kind has
///   no error field). The client stores the snapshot wholesale
///   (`applyCatalog`).
/// - LAUNCH is REQUEST/RESPONSE: the client sends `launch_app`
///   (request_id, `app_id` ONLY — never paths or commands; FR-02) and
///   receives ONE typed `launch_result` (request_id echoed;
///   app_id + state + error_code + safe_message +
///   application_session_id). Host dispatch: paired + known
///   allow-listed app_id → the app is launched and `started` is
///   reported with a fresh `application_session_id`; unknown app_id →
///   `failed`/`unknown_app_id`; host-side failure → `failed` + the
///   launcher's code/safe message; unpaired → `failed`/`not_paired`.
///
/// Gates (the model is the backstop; the AppKit UI mirror is the gate
/// the user sees — the same pattern as the RW-C-011 RESIZE gate):
/// - PAIRED-ONLY (PROTOCOL §6): unpaired, `launchControlsEnabled` is
///   false and NOTHING is ever sent (the host would answer with a
///   typed `not_paired` anyway — the client gate keeps the UI honest
///   and the wire quiet).
/// - CAPABILITY-GATED: the Host advertised `launch` in its HELLO
///   (RW-H-019 added the capability to the host's HELLO when the
///   launch path landed). Without it the Launch control is disabled
///   and NO packet is ever sent (capability honesty, both
///   directions).
///
/// ONE REQUEST, ONE RESULT, NO AUTO-RETRY: `launch(appID:)` sends
/// exactly one `launch_app` (a fresh `request_id` each click). The
/// host's typed `launch_result` is applied via `applyLaunchResult`:
/// - SUCCESS (`accepted`/`starting` stay `launching`; `started`
///   records the session id): the launched app's WINDOWS arrive via
///   the Host's EXISTING window-lifecycle emission
///   (`window_announce` / `window_update` → the client's existing
///   presentation path). This model does NOT create, track, or touch
///   any window (one writer: the host-driven presentation path — the
///   same discipline as resize and full-screen, RW-C-011).
/// - FAILURE (`failed` + `error_code` + `safe_message`, e.g.
///   `unknown_app_id`): the host's safe message is kept VERBATIM for
///   display (the machine error code is the safe fallback when the
///   host sent none). The model NEVER resends — a retry is one
///   EXPLICIT user re-launch (one more `launch_app`).
///
/// AppKit-free and unit-tested; the AppKit catalog section (search,
/// table, Launch button) reads this model on the main queue (callbacks
/// arrive on the transport queue; the UI hops to main).
public final class CatalogLaunchModel {

    /// The outcome of a launch attempt (the AppKit layer surfaces the
    /// gated/unavailable cases instead of a silent no-op — plan rule 6).
    public enum LaunchOutcome: Equatable {
        /// Exactly one `launch_app` was sent (the phase is `launching`).
        case sent
        /// PAIRED-ONLY / CAPABILITY gate: unpaired, or the Host's HELLO
        /// did not advertise `launch`. Nothing was sent.
        case gated
        /// The app is unknown to the current catalog or the Host marked
        /// it unavailable. Nothing was sent (the Launch control is
        /// disabled for such entries — this is the backstop).
        case unavailable
    }

    private let client: SignalingClient

    /// The current catalog entries, as delivered by the host.
    public private(set) var entries: [AppEntry] = []
    public private(set) var catalogRevision: UInt32 = 0
    /// Case-insensitive substring filter on `display_name` (empty = all).
    public var searchText: String = ""

    private var launchStates: [String: CatalogLaunchPhase] = [:]

    public init(client: SignalingClient) {
        self.client = client
    }

    // MARK: Catalog

    /// Replace the catalog wholesale (host `app_catalog`). Launch state
    /// for apps the catalog no longer lists is dropped; surviving apps
    /// keep their lifecycle state (the host keeps tracking their
    /// sessions across catalog revisions).
    public func applyCatalog(_ catalog: AppCatalog) {
        entries = catalog.entries
        catalogRevision = catalog.catalogRevision
        let known = Set(entries.map { $0.appID })
        launchStates = launchStates.filter { known.contains($0.key) }
    }

    /// Drop all catalog + launch state (session disconnected: no stale
    /// "Running" after the socket dies). The AppKit layer calls this on
    /// every exit from paired (the same hygiene as the power / resize /
    /// frame-rate state) — no stale apps survive a re-pairing.
    public func reset() {
        entries = []
        catalogRevision = 0
        launchStates = [:]
    }

    public func entry(for appID: String) -> AppEntry? {
        entries.first { $0.appID == appID }
    }

    // MARK: Launch lifecycle

    public func launchState(for appID: String) -> CatalogLaunchPhase {
        launchStates[appID] ?? .idle
    }

    /// A new `launch_app` for the app: from any phase → `launching`.
    /// (Called by `launch` on a successful send; public so the display
    /// state machine stays unit-testable on its own.)
    public func beginLaunch(appID: String) {
        launchStates[appID] = .launching
    }

    /// Host `launch_result` (the typed reply to our `launch_app` — one
    /// request → one result, routed to `onLaunchResult`).
    /// `accepted`/`starting` stay `launching` until the host says
    /// `started` (process start is one reported event — no
    /// client-side invention). `started` records the host's session id
    /// (the app's windows then arrive via the Host's window lifecycle
    /// emission — this model does nothing to them, one writer).
    /// `failed` keeps the host's safe message (falling back to the
    /// machine error code, which is safe to show). NO auto-retry — the
    /// model never resends; a retry is one explicit user re-launch.
    public func applyLaunchResult(_ result: LaunchResult) {
        switch result.state {
        case .accepted, .starting:
            launchStates[result.appID] = .launching
        case .started, .windowDetected:
            launchStates[result.appID] = .started(sessionID: result.applicationSessionID)
        case .failed:
            let message = result.safeMessage.isEmpty ? result.errorCode : result.safeMessage
            launchStates[result.appID] = .failed(safeMessage: message)
        default:
            break
        }
    }

    /// Host `app_status` (heartbeat-piggybacked liveness). `running` is
    /// host-observed and supersedes `started` for display; `closed`
    /// returns the app to `idle` — except a `failed` launch keeps its
    /// message.
    public func applyAppStatus(_ status: AppStatus) {
        switch status.state {
        case .running:
            launchStates[status.appID] = .running(sessionID: status.applicationSessionID)
        case .closed:
            if case .failed = launchStates[status.appID] ?? .idle {
                break // failed keeps its message
            }
            launchStates[status.appID] = .idle
        default:
            break
        }
    }

    // MARK: Launch control (task RW-C-013, FR-09)

    /// The LAUNCH control gate: PAIRED-ONLY + the Host advertised the
    /// `launch` capability in its HELLO (RW-H-019). Unpaired (or no
    /// HELLO yet, or a HELLO without `launch`) ⇒ the Launch control is
    /// disabled and nothing is ever sent (the same gate shape as the
    /// RW-C-011 RESIZE affordance gate:
    /// `state == .paired && hostHello.capabilities.contains(...)`).
    public var launchControlsEnabled: Bool {
        client.state == .paired
            && (client.hostHello?.capabilities.contains(.launch) ?? false)
    }

    /// Launch one catalog entry by its stable `app_id` (FR-09: the
    /// client shows the catalog; the user selects an app and launches
    /// it by name/app_id). Sends AT MOST ONE `launch_app` (app_id only
    /// — never paths or commands; the Host resolves the id through its
    /// catalog allow-list and answers with ONE typed `launch_result`,
    /// routed to `onLaunchResult` → `applyLaunchResult`). Gated per the
    /// class contract: the PAIRED-ONLY / CAPABILITY gate is checked
    /// FIRST (the gate decides whether anything may be launched at all;
    /// without a paired session the catalog is empty anyway, so a
    /// gated attempt is never masked as `unavailable`), then the entry
    /// must be known and available. NO auto-retry: a failed result is
    /// reported; the user retries by launching again (one more
    /// explicit `launch_app`).
    @discardableResult
    public func launch(appID: String) -> LaunchOutcome {
        guard launchControlsEnabled else { return .gated }
        guard !appID.isEmpty,
              let entry = entry(for: appID), entry.available else {
            return .unavailable
        }
        guard client.launchApp(appID: appID) else {
            // The paired-only send is the authoritative gate (the
            // session dropped between check and send): nothing went
            // out; report it as gated, not sent.
            return .gated
        }
        beginLaunch(appID: appID)
        return .sent
    }

    // MARK: Display helpers

    /// Entries matching `searchText` (case-insensitive substring on
    /// `display_name`), sorted by `display_name` (localized compare).
    public var visibleEntries: [AppEntry] {
        let query = searchText.trimmingCharacters(in: .whitespaces).lowercased()
        let sorted = entries.sorted {
            $0.displayName.localizedCompare($1.displayName) == .orderedAscending
        }
        guard !query.isEmpty else { return sorted }
        return sorted.filter { $0.displayName.lowercased().contains(query) }
    }
}
