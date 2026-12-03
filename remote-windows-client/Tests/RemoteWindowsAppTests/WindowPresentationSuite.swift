// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
import CoreGraphics
@testable import RemoteWindowsCore

/// Client-level multi-window presentation tests (task RW-C-007, role
/// C-WINDOWS): the REAL `SignalingClient` callback path (fake
/// transport, in-memory — no socket) wired to the relationship graph
/// exactly as `AppController` wires it (the NSWindow application of the
/// plan is the code-reviewed AppKit layer). Covers: announce
/// delivery, the idempotent re-announce upsert, the previously-dropped
/// `window_update` routing, and the Stage 3A presentation lifecycle
/// (dialog above its parent, parent blocked while modal, parent
/// restored on the dialog's `window_remove`).
enum WindowPresentationSuite {
    /// Wire a `SignalingClient` to a fresh relationship graph the same
    /// way `AppController` does (model half of the handlers).
    private static func wired()
        -> (session: FakeSession, graph: RemoteWindowRelationshipCoordinator) {
        let session = FakeSession.make()
        let graph = RemoteWindowRelationshipCoordinator()
        session.client.onWindowAnnounce = { announce in
            // AppController.handleWindowAnnounce (model half):
            // idempotent upsert by window_id.
            _ = graph.upsert(announce: announce)
        }
        session.client.onWindowUpdate = { update in
            // AppController.handleWindowUpdate (model half): partial
            // apply to a known window.
            _ = graph.apply(update)
        }
        session.client.onWindowRemove = { remove in
            // AppController.handleWindowRemove (model half): erase.
            _ = graph.remove(windowID: remove.windowID)
        }
        return (session, graph)
    }

    private static func announce(_ a: WindowAnnounce) -> Envelope {
        Envelope(kind: .windowAnnounce, payload: .windowAnnounce(a))
    }

    private static func paired(_ session: FakeSession) throws {
        try session.driveToPairing()
        harness.expect(session.client.submitPairingCode(FakeSession.testCode),
                       "test pairing code must be accepted")
        try session.transport.deliver(FakeSession.pairingResult(accepted: true))
        harness.expectEqual(session.client.state, SignalingState.paired)
    }

    static let cases: [Harness.Case] = [
        .case("windowAnnounceDeliveredOnlyWhilePaired") {
            let (session, graph) = wired()
            var delivered: [WindowAnnounce] = []
            session.client.onWindowAnnounce = { delivered.append($0) }
            session.client.connect(host: "10.0.0.7", port: 47987)
            try session.transport.deliver(
                announce(WindowFixtures.announce(WindowFixtures.a)))
            harness.expectEqual(delivered.count, 0,
                                "suppressed while connecting")
            harness.expect(graph.record(for: WindowFixtures.a) == nil)
            try paired(session)
            try session.transport.deliver(
                announce(WindowFixtures.announce(WindowFixtures.a)))
            harness.expectEqual(delivered.count, 1,
                                "delivered while paired")
            harness.expectEqual(delivered.first?.windowID,
                                WindowFixtures.a)
        },

        .case("reAnnounceDeliveredAgainAndUpsertsWithoutDuplicate") {
            let (session, graph) = wired()
            try paired(session)
            try session.transport.deliver(announce(
                WindowFixtures.announce(WindowFixtures.a,
                                        zOrder: 1, title: "Main")))
            // The Host's live-update mechanism: a RE-SENT announce.
            try session.transport.deliver(announce(
                WindowFixtures.announce(WindowFixtures.a,
                                        zOrder: 1, title: "Main v2")))
            harness.expectEqual(graph.windowCount, 1,
                                "re-announce upserts — no duplicate window")
            harness.expectEqual(graph.record(for: WindowFixtures.a)?.title,
                                "Main v2", "the existing record is updated")
        },

        .case("windowUpdateRoutedToCallbackAndApplied") {
            // Regression for the silently-dropped .windowUpdate (the
            // SignalingClient `default:` branch before RW-C-007).
            let (session, graph) = wired()
            try paired(session)
            try session.transport.deliver(announce(
                WindowFixtures.announce(WindowFixtures.a,
                                        title: "Main", x: 10, y: 20)))
            var u = WindowUpdate(windowID: WindowFixtures.a)
            u.title = "Renamed"
            u.active = true
            try session.transport.deliver(
                Envelope(kind: .windowUpdate, payload: .windowUpdate(u)))
            harness.expectEqual(graph.record(for: WindowFixtures.a)?.title,
                                "Renamed",
                                "window_update is routed (previously dropped)")
            harness.expectEqual(graph.record(for: WindowFixtures.a)?.active,
                                true, "active flag applied")
            harness.expectEqual(graph.record(for: WindowFixtures.a)?.x,
                                Int32(10), "absent fields unchanged")
        },

        .case("windowUpdateSuppressedBeforePairing") {
            let (session, graph) = wired()
            session.client.connect(host: "10.0.0.7", port: 47987)
            try session.transport.deliver(
                announce(WindowFixtures.announce(WindowFixtures.a)))
            var u = WindowUpdate(windowID: WindowFixtures.a)
            u.title = "X"
            try session.transport.deliver(
                Envelope(kind: .windowUpdate, payload: .windowUpdate(u)))
            harness.expect(graph.windowCount == 0,
                           "window kinds are paired-only")
        },

        .case("multiWindowPresentationLifecycle") {
            // Stage 3A scenario at the client level: 2 windows (a
            // parent + a modal child) over the real callback path →
            // the dialog presents above its parent, the parent is
            // blocked while the dialog is modal, the parent is restored
            // when the dialog's window_remove arrives.
            let (session, graph) = wired()
            try paired(session)
            let screen = CGSize(width: 1512, height: 982)
            func plan() -> RemoteWindowPresentationPlan {
                ModalWindowCoordinator(records: graph.allRecords,
                                       clientScreenSize: screen).plan
            }

            // (1) Announce the parent (a main window).
            try session.transport.deliver(announce(
                WindowFixtures.announce(
                    WindowFixtures.a, role: .main, zOrder: 1,
                    title: "File Explorer", x: 100, y: 100,
                    widthPx: 1280, heightPx: 720)))
            harness.expectEqual(graph.windowCount, 1)

            // (2) Announce the modal child dialog (above the parent).
            try session.transport.deliver(announce(
                WindowFixtures.announce(
                    WindowFixtures.b, parent: WindowFixtures.a,
                    role: .dialog, modal: true, zOrder: 0, title: "Open",
                    x: 450, y: 300, widthPx: 600, heightPx: 300, dpi: 150)))
            harness.expectEqual(graph.windowCount, 2)
            var p = plan()
            harness.expectEqual(p.entries.first?.windowID,
                                WindowFixtures.b,
                                "the dialog is presented ABOVE its parent")
            harness.expectEqual(p.entry(for: WindowFixtures.a)?.zIndex, 1)
            harness.expectEqual(p.blockedWindowIDs,
                                Set([WindowFixtures.a]),
                                "the parent is blocked while the dialog is modal")
            harness.expect(p.entry(for: WindowFixtures.b)?.isInteractionBlocked == false)
            harness.expectEqual(p.keyWindowID, WindowFixtures.b,
                                "the modal dialog is the key/front window")
            // DPI-aware geometry: 600x300 px @150% → 400x200 pt;
            // host (450, 300) px → logical (300, 200) → AppKit
            // origin (300, 982 - 200 - 200 = 582).
            harness.expectEqual(
                p.entry(for: WindowFixtures.b)?.geometry.size,
                CGSize(width: 400, height: 200),
                "dialog size is DPI-scaled, not center-stacked")
            harness.expectEqual(
                p.entry(for: WindowFixtures.b)?.geometry.origin,
                CGPoint(x: 300, y: 582),
                "dialog position from the host geometry")
            // The parent's own geometry: 1280x720 @100%, (100,100) →
            // AppKit origin (100, 982 - 100 - 720 = 162).
            harness.expectEqual(
                p.entry(for: WindowFixtures.a)?.geometry.origin,
                CGPoint(x: 100, y: 162))

            // (3) Live update via re-announce (the documented
            // workaround): the dialog's title changes — the existing
            // window is updated in place (no duplicate).
            try session.transport.deliver(announce(
                WindowFixtures.announce(
                    WindowFixtures.b, parent: WindowFixtures.a,
                    role: .dialog, modal: true, zOrder: 0,
                    title: "Open — Document",
                    x: 450, y: 300, widthPx: 600, heightPx: 300, dpi: 150)))
            harness.expectEqual(graph.windowCount, 2,
                                "re-announce does not duplicate the window")
            harness.expectEqual(graph.record(for: WindowFixtures.b)?.title,
                                "Open — Document")
            p = plan()
            harness.expectEqual(p.blockedWindowIDs,
                                Set([WindowFixtures.a]),
                                "parent stays blocked across the update")
            harness.expectEqual(p.keyWindowID, WindowFixtures.b)

            // (4) A native window_update: the parent becomes active —
            // routed (previously dropped) and applied; the modal
            // dialog REMAINS the key window.
            var u = WindowUpdate(windowID: WindowFixtures.a)
            u.active = true
            try session.transport.deliver(
                Envelope(kind: .windowUpdate, payload: .windowUpdate(u)))
            harness.expectEqual(graph.record(for: WindowFixtures.a)?.active,
                                true, "window_update applied")
            p = plan()
            harness.expectEqual(p.keyWindowID, WindowFixtures.b,
                                "modality beats mere activity")
            harness.expectEqual(p.blockedWindowIDs,
                                Set([WindowFixtures.a]))

            // (5) The dialog closes on the Host → window_remove → the
            // parent is restored (unblocked, key, visible).
            try session.transport.deliver(Envelope(
                kind: .windowRemove,
                payload: .windowRemove(WindowRemove(
                    windowID: WindowFixtures.b, reason: .closed))))
            harness.expectEqual(graph.windowCount, 1)
            p = plan()
            harness.expectEqual(p.entries.count, 1)
            harness.expectEqual(p.blockedWindowIDs, Set<String>(),
                                "the parent's blocking is released")
            harness.expectEqual(p.keyWindowID, WindowFixtures.a,
                                "the parent is restored as key")
            harness.expect(p.entry(for: WindowFixtures.a)?.isVisible == true)
            harness.expectEqual(p.entry(for: WindowFixtures.a)?.zIndex, 0)
        },
    ]
}
#endif
