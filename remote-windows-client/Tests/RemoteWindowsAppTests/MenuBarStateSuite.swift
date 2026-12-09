// DEBUG-ONLY (task HI-BOX-MENUBAR-TRAY, issue #13, role C-FOUND): this
// file belongs to the dev-only assertion-harness runner, which uses
// `@testable import RemoteWindowsCore`; SwiftPM passes -enable-testing
// only in the debug configuration, so this file is compiled out of
// release builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

/// The menu-bar (tray) presence state model (task HI-BOX-MENUBAR-TRAY,
/// issue #13 "unable to open tray from a rwc"). The client had NO
/// menu-bar presence at all — no `NSStatusItem`/`NSMenu`/`mainMenu`
/// anywhere in the tree (the #12 diagnosis grep) — so the user had no
/// tray to open. The testable half of the fix lives in
/// `RemoteWindowsCore` (`MenuBarStateModel` — the headless harness
/// cannot exercise AppKit); this suite pins the state → status-line/
/// enablement mapping that drives the `NSStatusItem` menu.
enum MenuBarStateSuite {

    private static func snap(_ state: SignalingState,
                             _ streaming: Bool = false) -> MenuBarSnapshot {
        MenuBarStateModel.snapshot(signaling: state, mediaStreaming: streaming)
    }

    static let cases: [Harness.Case] = [
        // Every session/connection state the client already models
        // (`SignalingState` — no invented states) maps to its own
        // status-line key; the composed text follows the main window's
        // status-line idiom (L10n + inline separator).
        .case("disconnectedMapsToDisconnectedStatusAndDisablesDisconnect") {
            let s = snap(.disconnected)
            harness.expectEqual(s.statusKey, "menubar.status.disconnected")
            harness.expectEqual(s.statusText,
                                "Remote Windows Client — Disconnected")
            // No session exists → nothing to disconnect (mirrors the
            // main window's Disconnect button: `state != .disconnected`).
            harness.expect(!s.disconnectEnabled,
                           "no session → Disconnect disabled")
            // Show Window + Quit are always available (the app is
            // quittable from the tray — it has NO main menu).
            harness.expect(s.showWindowEnabled, "Show Window always enabled")
            harness.expect(s.quitEnabled, "Quit always enabled")
        },
        .case("connectingMapsToConnectingStatus") {
            let s = snap(.connecting)
            harness.expectEqual(s.statusKey, "menubar.status.connecting")
            harness.expectEqual(s.statusText,
                                "Remote Windows Client — Connecting…")
            // A connection attempt in flight CAN be torn down client-
            // side (the existing `SignalingClient.disconnect` path).
            harness.expect(s.disconnectEnabled,
                           "connecting → Disconnect enabled")
        },
        .case("pairingMapsToPairingStatus") {
            let s = snap(.pairing)
            harness.expectEqual(s.statusKey, "menubar.status.pairing")
            harness.expectEqual(s.statusText,
                                "Remote Windows Client — Pairing…")
            harness.expect(s.disconnectEnabled,
                           "pairing → Disconnect enabled")
        },
        .case("pairedMapsToPairedStatus") {
            let s = snap(.paired)
            harness.expectEqual(s.statusKey, "menubar.status.paired")
            harness.expectEqual(s.statusText,
                                "Remote Windows Client — Paired")
            harness.expect(s.disconnectEnabled,
                           "paired → Disconnect enabled")
        },
        .case("pairedWithOpenMediaChannelMapsToStreaming") {
            // The §9 media refinement: an OPEN media channel while
            // paired is the user-visible "Streaming" state (the same
            // source `refreshMediaLabel` reads:
            // `mediaReconnect.currentChannel?.state == .open`).
            let s = snap(.paired, true)
            harness.expectEqual(s.statusKey, "menubar.status.streaming")
            harness.expectEqual(s.statusText,
                                "Remote Windows Client — Streaming")
            harness.expect(s.disconnectEnabled,
                           "streaming → Disconnect enabled")
        },
        .case("rejectedAndLockedMapToTheirStatuses") {
            let rejected = snap(.rejected)
            harness.expectEqual(rejected.statusKey, "menubar.status.rejected")
            harness.expectEqual(rejected.statusText,
                                "Remote Windows Client — Rejected")
            harness.expect(rejected.disconnectEnabled,
                           "rejected → Disconnect enabled (the signaling "
                           + "session may still be live)")
            let locked = snap(.locked)
            harness.expectEqual(locked.statusKey, "menubar.status.locked")
            harness.expectEqual(locked.statusText,
                                "Remote Windows Client — Locked")
            harness.expect(locked.disconnectEnabled,
                           "locked → Disconnect enabled")
        },
        .case("mediaStreamingRefinesOnlyThePairedState") {
            // `mediaStreaming` is IGNORED outside `.paired` (no other
            // state can have an open media channel).
            for state in [SignalingState.disconnected, .connecting,
                          .pairing, .rejected, .locked] {
                harness.expectEqual(
                    snap(state, true).statusKey,
                    snap(state, false).statusKey,
                    "\(state) must ignore mediaStreaming")
            }
        },
        .case("showWindowAndQuitEnabledInEveryState") {
            // Show Window: raise the window, or re-create it if it was
            // closed (video windows can keep the app alive). Quit:
            // always — the tray is the app's only Quit affordance (no
            // main menu exists).
            for state in SignalingState.allCases {
                let s = snap(state)
                harness.expect(s.showWindowEnabled,
                               "Show Window enabled in \(state)")
                harness.expect(s.quitEnabled, "Quit enabled in \(state)")
            }
        },
        .case("snapshotIsEquatablePerInputs") {
            let a = snap(.paired, true)
            let b = snap(.paired, true)
            let c = snap(.paired, false)
            harness.expect(a == b, "same inputs → equal snapshots")
            harness.expect(a != c, "different media state → different "
                           + "snapshots (the Streaming refinement)")
        },
        .case("everyEmittedStatusKeyResolvesInResources") {
            // Rule 3 (AGENTS.md): every user-facing string goes through
            // the centralized resources — a status key that falls back
            // to itself means the key is MISSING from
            // Localizable.en.json.
            for state in SignalingState.allCases {
                for streaming in [false, true] {
                    let key = snap(state, streaming).statusKey
                    harness.expect(L10n.t(key) != key,
                                   "status key \(key) must resolve in "
                                   + "Localizable.en.json")
                }
            }
        },
        .case("menuActionKeysResolve") {
            harness.expectEqual(L10n.t("menubar.showWindow"), "Show Window")
            harness.expectEqual(L10n.t("menubar.quitFormat"), "Quit %@")
            // The tray's Disconnect item REUSES the existing label key
            // (same action, same words — no duplicate resource).
            harness.expectEqual(L10n.t("disconnect.button"), "Disconnect")
        },
    ]
}
#endif