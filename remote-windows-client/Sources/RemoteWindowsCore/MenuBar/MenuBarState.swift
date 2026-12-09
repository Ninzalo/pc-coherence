import Foundation

// MARK: - Menu-bar (tray) presence state (task HI-BOX-MENUBAR-TRAY, issue #13)

/// User-reported defect (issue #13): "unable to open tray from a rwc."
/// The macOS Client had NO menu-bar presence at all — no `NSStatusItem`,
/// no `NSMenu`/`mainMenu` anywhere in the client tree (the #12 diagnosis
/// grep) — so the user had no tray to open. The fix adds an ADDITIVE
/// `NSStatusItem` (the app keeps its window + Dock icon — no LSUIElement)
/// whose menu gives tray-style access to the session:
/// - a DISABLED status line: the session/connection state, derived from
///   the client's EXISTING state (this model);
/// - "Show Window": activate the app + raise the main window (or
///   re-create it if it was closed);
/// - "Disconnect": the EXISTING client-side teardown
///   (`SignalingClient.disconnect`) — NO new wire message;
/// - "Quit": `NSApp.terminate` — the app has NO main menu, so this is
///   the tray's Quit affordance.
///
/// This model owns the TESTABLE half of the feature (house convention:
/// the headless, Core-only test harness cannot exercise AppKit): it maps
/// the client's existing session/connection state (`SignalingState` +
/// the §9 media-channel state) to the status-line key/text and the
/// per-item enablement. `AppController` is the thin AppKit layer: it
/// builds the `NSStatusItem`/`NSMenu`, refreshes from a snapshot at the
/// EXISTING state-change points (no polling), and wires the items to the
/// existing actions.
public struct MenuBarSnapshot: Equatable {
    /// The L10n key for the status-line state text (never shown raw —
    /// `statusText` is the composed, localized display string).
    public let statusKey: String
    /// The composed status-line text: "<app title> — <state>" (the main
    /// window's status-line idiom: `L10n` + an inline separator, cf.
    /// `AppController.statusText(for:)`).
    public let statusText: String
    /// "Disconnect" enablement — enabled iff a session exists to end
    /// (mirrors the main window's Disconnect button:
    /// `state != .disconnected`).
    public let disconnectEnabled: Bool
    /// "Show Window" enablement — always (raise the window, or re-create
    /// it if it was closed while video windows kept the app alive).
    public let showWindowEnabled: Bool
    /// "Quit" enablement — always (the app is quittable from the tray).
    public let quitEnabled: Bool

    public init(statusKey: String, statusText: String,
                disconnectEnabled: Bool, showWindowEnabled: Bool,
                quitEnabled: Bool) {
        self.statusKey = statusKey
        self.statusText = statusText
        self.disconnectEnabled = disconnectEnabled
        self.showWindowEnabled = showWindowEnabled
        self.quitEnabled = quitEnabled
    }
}

/// The state → tray-presentation mapping (issue #13). Pure + AppKit-free
/// so the headless test harness can pin it
/// (Tests/RemoteWindowsAppTests/MenuBarStateSuite.swift).
public enum MenuBarStateModel {

    /// Map the client's session/connection state to the tray snapshot.
    ///
    /// - Parameters:
    ///   - signaling: the `SignalingClient` state — the client's actual
    ///     session/connection state machine (no invented states).
    ///   - mediaStreaming: true iff the §9 media channel is OPEN while
    ///     paired (AppController derives it from the live
    ///     `MediaReconnectController`/`MediaChannel` state). It refines
    ///     `.paired` into "Streaming" vs "Paired" and is IGNORED in
    ///     every other state.
    public static func snapshot(signaling: SignalingState,
                                mediaStreaming: Bool) -> MenuBarSnapshot {
        let statusKey: String
        switch signaling {
        case .disconnected:
            statusKey = "menubar.status.disconnected"
        case .connecting:
            statusKey = "menubar.status.connecting"
        case .pairing:
            statusKey = "menubar.status.pairing"
        case .paired:
            // The §9 media refinement: an OPEN media channel while
            // paired is the user-visible "Streaming" state; paired
            // without an open channel (handshaking / closed / between
            // reconnect attempts) stays the honest "Paired".
            statusKey = mediaStreaming
                ? "menubar.status.streaming"
                : "menubar.status.paired"
        case .rejected:
            statusKey = "menubar.status.rejected"
        case .locked:
            statusKey = "menubar.status.locked"
        }
        return MenuBarSnapshot(
            statusKey: statusKey,
            // The main window's status-line idiom (AppController.
            // statusText(for:)): L10n strings + an inline separator.
            statusText: L10n.t("app.title") + " — " + L10n.t(statusKey),
            // Mirrors the main window's Disconnect button
            // (`disconnectButton.isEnabled = state != .disconnected`,
            // AppController.refreshUI): any live session — including a
            // connecting/pairing attempt — can be ended client-side via
            // the EXISTING teardown path (`SignalingClient.disconnect`;
            // NO new wire message).
            disconnectEnabled: signaling != .disconnected,
            // Show Window + Quit are always available (Show Window
            // raises the window or re-creates it if it was closed; the
            // app has NO main menu, so the tray is its only Quit
            // affordance).
            showWindowEnabled: true,
            quitEnabled: true)
    }
}