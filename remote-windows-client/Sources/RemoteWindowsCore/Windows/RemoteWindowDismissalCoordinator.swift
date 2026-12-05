import Foundation

/// Source-side dismissal state (task RW-C-008, role C-WINDOWS — the
/// client half of Stage 3A dismissal; the host counterpart is RW-H-019
/// "allow-listed safe close"). The per-window answer to "what does the
/// client do when the user closes a remote window's presentation, and
/// when is it safe to tear down?"
///
/// Contract (mirrors the Host's safe-close — the host NEVER
/// force-closes):
/// - AUXILIARY window (role != `.main`): close → `window_action
///   request_close` (the Host posts WM_CLOSE; the APP decides whether
///   to close — no force-kill, RW-H-019).
/// - MAIN window: close → `window_action stop_streaming` (UNSHARE
///   ONLY). The Host maps a main `request_close` to `stop_streaming`,
///   so the client sends that directly: the remote app keeps running,
///   the streaming stops — the client NEVER silently terminates the
///   app (and never sends a request_close for a main window).
/// - KEEP VISIBLE UNTIL CONFIRMED:
///   - AUXILIARY: the presentation stays visible while a close is
///     pending. A `window_action_result` with state `ok` only
///     confirms the Host accepted; the AUTHORITATIVE teardown is the
///     host's `window_remove` (the registry emits it when the window
///     actually closes, RW-H-017). The caller keeps the NSWindow up
///     until `window_remove` arrives and then calls
///     `resolve(windowID:)`.
///   - MAIN (HI-BOX-CLIENT-FIXES, user E2E defect 1): `ok` IS the
///     teardown signal. The Host's contract for a main window's
///     close is STOP-STREAMING-ONLY — the PC window stays on the
///     desktop and only its stream stops, so the registry's
///     `window_remove` NEVER comes for it; per that contract the
///     CLIENT tears down its presentation. An `ok` on a pending
///     `stop_streaming` therefore clears the pending marker and
///     queues the window for `takeTeardownWindowIDs()` (the caller
///     runs the SAME teardown it runs for `window_remove`). Delivery
///     is EXACTLY ONCE: a later `window_remove` (e.g. the PC app was
///     also closed via the catalog Close column, FR-12) is removed
///     by `resolve(windowID:)` — a clean no-op, never a double
///     teardown.
/// - FAILED close (`denied`/`failed`, e.g. `close_refused` /
///   `close_failed`): the pending request is cleared (the close
///   affordance works again) and the failure (host error code +
///   safe_message) is returned for the caller to report. The
///   presentation STAYS visible — the remote window is still there
///   (the Host never force-closes), so the client must not hide it.
///
/// Pure state machine (Foundation-only, unit-tested headless); the
/// AppKit layer (close-button interception, pending button state,
/// status label) applies its decisions.
public final class RemoteWindowDismissalCoordinator {

    /// A failed close/stop to surface to the user (the host's error
    /// code + safe message — user-facing text per plan rule 3 is shown
    /// verbatim, machine codes stay out of resources).
    public struct Failure: Equatable {
        public let windowID: String
        public let kind: RWWindowActionKind
        public let errorCode: String
        public let safeMessage: String
        public init(windowID: String, kind: RWWindowActionKind,
                    errorCode: String, safeMessage: String) {
            self.windowID = windowID
            self.kind = kind
            self.errorCode = errorCode
            self.safeMessage = safeMessage
        }
    }

    private var pending: [String: RWWindowActionKind] = [:]
    /// MAIN windows whose `stop_streaming` was confirmed `ok` and
    /// whose teardown the caller has not yet drained
    /// (`takeTeardownWindowIDs`). Delivered exactly once:
    /// `resolve(windowID:)` (a later `window_remove`) and `reset()`
    /// remove the entries.
    private var teardowns: [String] = []

    public init() {}

    /// A close/stop is in flight for the window: the presentation must
    /// stay visible and the close affordance stays disabled.
    public func isPending(_ windowID: String) -> Bool {
        pending[windowID] != nil
    }

    /// The window's close affordance: decide the remote action and
    /// register it as pending. Main → `stop_streaming` (never a
    /// request_close, never a terminate); auxiliary → `request_close`.
    /// Returns `nil` when a close is ALREADY pending (no duplicate
    /// remote request — the affordance should be disabled meanwhile).
    @discardableResult
    public func beginClose(windowID: String, role: RWWindowRole) -> WindowAction? {
        guard pending[windowID] == nil else { return nil }
        let kind: RWWindowActionKind = (role == .main) ? .stopStreaming : .requestClose
        pending[windowID] = kind
        return WindowAction(windowID: windowID, kind: kind)
    }

    /// Apply a host `window_action_result` for a pending action.
    /// - `ok` on a pending `request_close` (AUXILIARY): the Host
    ///   accepted — the pending marker STAYS (the presentation keeps
    ///   waiting for the authoritative `window_remove`; the
    ///   affordance stays disabled across the ok→remove gap).
    ///   Returns `nil`.
    /// - `ok` on a pending `stop_streaming` (MAIN): the Host's
    ///   contract is stop-streaming-only — the PC window stays on the
    ///   desktop, so `window_remove` never follows. The `ok` IS the
    ///   teardown signal: the pending marker is cleared and the
    ///   window is queued for `takeTeardownWindowIDs()` (exactly
    ///   once — a later `window_remove` is a clean no-op, removed by
    ///   `resolve(windowID:)`). Returns `nil`.
    /// - `denied`/`failed`: clears the pending request (the
    ///   affordance works again) and returns the failure for the
    ///   caller to report — the presentation stays visible.
    /// - A result for a window with NO pending action, or for a
    ///   different action kind, is an honest no-op (`nil`).
    @discardableResult
    public func applyResult(_ result: WindowActionResult) -> Failure? {
        guard let expected = pending[result.windowID],
              expected == result.kind else { return nil }
        if result.state == .ok {
            if expected == .stopStreaming {
                // MAIN window: the ok is the teardown signal
                // (stop-only host contract — the window stays on the
                // desktop, so no window_remove will ever come).
                pending[result.windowID] = nil
                teardowns.append(result.windowID)
            }
            // AUXILIARY: the pending marker stays — the
            // window_remove is the authoritative teardown.
            return nil
        }
        pending[result.windowID] = nil
        return Failure(windowID: result.windowID, kind: result.kind,
                       errorCode: result.errorCode,
                       safeMessage: result.safeMessage)
    }

    /// The authoritative teardown (`window_remove`, or a channel
    /// reset): clear the pending marker (idempotent) and drop any
    /// queued MAIN-window teardown for the window — a
    /// `window_remove` arriving AFTER an ok-triggered teardown (the
    /// PC app was also closed, FR-12) is a clean no-op, never a
    /// double teardown signal.
    public func resolve(windowID: String) {
        pending[windowID] = nil
        teardowns.removeAll { $0 == windowID }
    }

    /// Drain the MAIN windows whose `stop_streaming` was confirmed
    /// `ok` and not yet drained: the caller must run the SAME
    /// teardown it runs for `window_remove` (close the presentation).
    /// Delivery is exactly once.
    public func takeTeardownWindowIDs() -> [String] {
        defer { teardowns.removeAll() }
        return teardowns
    }

    /// Disconnect / re-pairing: drop all pending state (the surfaces
    /// are torn down with the media channel anyway).
    public func reset() {
        pending.removeAll()
        teardowns.removeAll()
    }
}
