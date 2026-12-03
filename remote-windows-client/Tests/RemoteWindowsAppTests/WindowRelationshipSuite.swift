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

// MARK: - Fixtures (task RW-C-007, role C-WINDOWS)

/// Deterministic UUID-shaped window ids (test fixtures; the model level
/// does not validate UUID shape — the codec does) + a
/// `WindowAnnounce` builder with the wire's defaults.
enum WindowFixtures {
    static let a = "11111111-1111-1111-1111-111111111111"
    static let b = "22222222-2222-2222-2222-222222222222"
    static let c = "33333333-3333-3333-3333-333333333333"
    static let d = "44444444-4444-4444-4444-444444444444"
    static let unknown = "99999999-9999-9999-9999-999999999999"

    static func announce(_ id: String,
                         parent: String? = nil, owner: String? = nil,
                         role: RWWindowRole = .main, modal: Bool = false,
                         visible: Bool = true, zOrder: Int32 = 0,
                         title: String = "", x: Int32 = 0, y: Int32 = 0,
                         widthPx: UInt32 = 800, heightPx: UInt32 = 600,
                         dpi: UInt32 = 100, state: RWWindowState = .normal)
        -> WindowAnnounce {
        WindowAnnounce(windowID: id, applicationSessionID: "sess-1",
                       parentWindowID: parent, ownerWindowID: owner,
                       role: role, modal: modal, visible: visible,
                       zOrder: zOrder, title: title, x: x, y: y,
                       widthPx: widthPx, heightPx: heightPx,
                       dpiScalePercent: dpi, state: state)
    }
}

// MARK: - Suite

/// Model-level coverage of the relationship graph + presentation plan
/// (headless; the NSWindow mapping is code-reviewed per project
/// convention — no live display in this CLT-only environment).
enum WindowRelationshipSuite {
    static let cases: [Harness.Case] = [
        .case("upsertIsIdempotentByWindowID") {
            let g = RemoteWindowRelationshipCoordinator()
            harness.expect(
                g.upsert(announce: WindowFixtures.announce(WindowFixtures.a,
                                                           zOrder: 1,
                                                           title: "Main")))
            harness.expect(
                g.upsert(announce: WindowFixtures.announce(
                    WindowFixtures.b, parent: WindowFixtures.a,
                    role: .dialog, modal: true, zOrder: 0)))
            harness.expectEqual(g.windowCount, 2)
            // Re-announce of a known window: replace in place, not
            // duplicate (the Host's documented update-as-re-announce).
            harness.expect(
                !g.upsert(announce: WindowFixtures.announce(
                    WindowFixtures.a, zOrder: 1, title: "Main v2")),
                "re-announce of a known window is not new")
            harness.expectEqual(g.windowCount, 2, "no duplicate window")
            harness.expectEqual(g.record(for: WindowFixtures.a)?.title,
                                "Main v2", "record updated in place")
            harness.expectEqual(g.record(for: WindowFixtures.b)?.parentWindowID,
                                WindowFixtures.a, "other records untouched")
        },

        .case("windowUpdateAppliesOnlyPresentFields") {
            let g = RemoteWindowRelationshipCoordinator()
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, title: "A", x: 10, y: 20,
                widthPx: 800, heightPx: 600))
            var u = WindowUpdate(windowID: WindowFixtures.a)
            u.state = .minimized
            u.active = true
            harness.expect(g.apply(u), "update of a known window applies")
            let r = g.record(for: WindowFixtures.a)!
            harness.expectEqual(r.state, RWWindowState.minimized)
            harness.expectEqual(r.active, true)
            // Absent fields are unchanged (partial update, v0.1.0).
            harness.expectEqual(r.title, "A")
            harness.expectEqual(r.widthPx, UInt32(800))
            harness.expectEqual(r.x, Int32(10))
            harness.expectEqual(r.modal, false)
        },

        .case("windowUpdateForUnknownWindowIsNoop") {
            let g = RemoteWindowRelationshipCoordinator()
            var u = WindowUpdate(windowID: WindowFixtures.unknown)
            u.title = "x"
            harness.expect(!g.apply(u),
                           "unknown window is an honest no-op")
            harness.expect(g.record(for: WindowFixtures.unknown) == nil,
                           "no record is fabricated")
        },

        .case("removeErasesRecordIdempotently") {
            let g = RemoteWindowRelationshipCoordinator()
            g.upsert(announce: WindowFixtures.announce(WindowFixtures.a))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, parent: WindowFixtures.a))
            harness.expect(g.remove(windowID: WindowFixtures.b) != nil)
            harness.expect(g.record(for: WindowFixtures.b) == nil)
            harness.expect(g.record(for: WindowFixtures.a) != nil,
                           "parent survives the child's removal")
            harness.expect(g.remove(windowID: WindowFixtures.b) == nil,
                           "second remove is a no-op")
        },

        .case("allRecordsSortedByHostZOrderThenWindowID") {
            let g = RemoteWindowRelationshipCoordinator()
            g.upsert(announce: WindowFixtures.announce(WindowFixtures.c, zOrder: 2))
            g.upsert(announce: WindowFixtures.announce(WindowFixtures.a, zOrder: 0))
            g.upsert(announce: WindowFixtures.announce(WindowFixtures.b, zOrder: 1))
            harness.expectEqual(
                g.allRecords.map { $0.windowID },
                [WindowFixtures.a, WindowFixtures.b, WindowFixtures.c],
                "host z-rank 0 = frontmost first")
        },

        .case("geometryScalesByDpiAndAnchorsToScreenTopLeft") {
            // 150% DPI: 1920x1080 px → 1280x720 pt; host (300, 225) px
            // → logical (200, 150); client screen 1512x982 pt →
            // AppKit origin y = 982 - 150 - 720 = 112.
            let rec = RemoteWindowRecord(announce: WindowFixtures.announce(
                WindowFixtures.a, x: 300, y: 225,
                widthPx: 1920, heightPx: 1080, dpi: 150))
            let geo = RemoteWindowGeometry.fromRecord(
                rec, clientScreenSize: CGSize(width: 1512, height: 982))
            harness.expectEqual(geo.size, CGSize(width: 1280, height: 720),
                                "DPI-aware size (150%)")
            harness.expectEqual(geo.origin, CGPoint(x: 200, y: 112),
                                "top-left anchored, y flipped for AppKit")
            // 100% DPI: straight mapping.
            let rec2 = RemoteWindowRecord(announce: WindowFixtures.announce(
                WindowFixtures.a, x: 100, y: 100,
                widthPx: 1280, heightPx: 720))
            let geo2 = RemoteWindowGeometry.fromRecord(
                rec2, clientScreenSize: CGSize(width: 1512, height: 982))
            harness.expectEqual(geo2.size, CGSize(width: 1280, height: 720))
            harness.expectEqual(geo2.origin, CGPoint(x: 100, y: 162))
            // No client screen available (headless): anchor at origin.
            let geo3 = RemoteWindowGeometry.fromRecord(rec,
                                                       clientScreenSize: .zero)
            harness.expectEqual(geo3.origin, CGPoint.zero)
            harness.expectEqual(geo3.size, CGSize(width: 1280, height: 720))
        },

        .case("planHidesMinimizedHiddenAndInvisibleWindows") {
            let g = RemoteWindowRelationshipCoordinator()
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, zOrder: 0))                       // normal
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, zOrder: 1, state: .minimized))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.c, zOrder: 2, state: .hidden))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.d, visible: false, zOrder: 3))
            let plan = ModalWindowCoordinator(
                records: g.allRecords, clientScreenSize: .zero).plan
            harness.expect(plan.entry(for: WindowFixtures.a)?.isVisible == true,
                                       "normal + visible → shown")
            harness.expect(plan.entry(for: WindowFixtures.b)?.isVisible == false,
                           "minimized → NSWindow hidden")
            harness.expect(plan.entry(for: WindowFixtures.c)?.isVisible == false,
                           "hidden state → NSWindow hidden")
            harness.expect(plan.entry(for: WindowFixtures.d)?.isVisible == false,
                           "visible=false → NSWindow hidden")
        },

        .case("modalDialogBlocksParentGroup") {
            // A (main, back), B (modal dialog, front, parent A),
            // C (document, parent A): B blocks A AND C (app-group
            // modality); B is the key window.
            let g = RemoteWindowRelationshipCoordinator()
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, zOrder: 2, title: "Main"))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, parent: WindowFixtures.a,
                role: .dialog, modal: true, zOrder: 0))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.c, parent: WindowFixtures.a,
                role: .document, zOrder: 1))
            let plan = ModalWindowCoordinator(
                records: g.allRecords, clientScreenSize: .zero).plan
            harness.expectEqual(plan.blockedWindowIDs,
                                Set([WindowFixtures.a, WindowFixtures.c]),
                                "modal dialog blocks the parent group")
            harness.expect(
                plan.entry(for: WindowFixtures.b)?.isInteractionBlocked == false,
                "the dialog itself stays interactive")
            harness.expectEqual(plan.entry(for: WindowFixtures.b)?.zIndex, 0,
                                "the dialog is presented above its parent")
            harness.expectEqual(plan.entry(for: WindowFixtures.a)?.zIndex, 2)
            harness.expectEqual(plan.keyWindowID, WindowFixtures.b,
                                "the modal dialog is the key window")
        },

        .case("nestedModalBlocksAllAncestorsButNotItself") {
            // A → B (modal) → C (modal on B): C blocks A and B; the
            // nested dialog itself stays interactive (Stage 3A: a
            // second nested confirmation).
            let g = RemoteWindowRelationshipCoordinator()
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, zOrder: 3))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, parent: WindowFixtures.a,
                role: .dialog, modal: true, zOrder: 2))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.c, parent: WindowFixtures.b,
                role: .dialog, modal: true, zOrder: 0))
            let plan = ModalWindowCoordinator(
                records: g.allRecords, clientScreenSize: .zero).plan
            harness.expectEqual(plan.blockedWindowIDs,
                                Set([WindowFixtures.a, WindowFixtures.b]),
                                "both modals block the ancestors")
            harness.expectEqual(plan.keyWindowID, WindowFixtures.c,
                                "the frontmost (nested) modal is key")
        },

        .case("ownerEdgeParticipatesInModalityGroup") {
            // Owner (not parent) edges drive the modality group too.
            let g = RemoteWindowRelationshipCoordinator()
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, zOrder: 1))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, owner: WindowFixtures.a,
                role: .dialog, modal: true, zOrder: 0))
            let plan = ModalWindowCoordinator(
                records: g.allRecords, clientScreenSize: .zero).plan
            harness.expectEqual(plan.blockedWindowIDs,
                                Set([WindowFixtures.a]))
            harness.expectEqual(plan.keyWindowID, WindowFixtures.b)
        },

        .case("ownerlessModalBlocksEveryOtherWindow") {
            // An unattached modal (no parent/owner — app-modal dialog
            // whose owner is not streamed) blocks every other window.
            let g = RemoteWindowRelationshipCoordinator()
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, role: .dialog, modal: true, zOrder: 0))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, zOrder: 1))
            let plan = ModalWindowCoordinator(
                records: g.allRecords, clientScreenSize: .zero).plan
            harness.expectEqual(plan.blockedWindowIDs,
                                Set([WindowFixtures.b]),
                                "unattached modal blocks the rest of the desktop")
            harness.expectEqual(plan.keyWindowID, WindowFixtures.a)
            // Same when the parent id is present but unannounced:
            let g2 = RemoteWindowRelationshipCoordinator()
            g2.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, parent: WindowFixtures.unknown,
                role: .dialog, modal: true, zOrder: 0))
            g2.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, zOrder: 1))
            let plan2 = ModalWindowCoordinator(
                records: g2.allRecords, clientScreenSize: .zero).plan
            harness.expectEqual(plan2.blockedWindowIDs,
                                Set([WindowFixtures.b]),
                                "unresolvable parent → blocks the rest")
        },

        .case("keyWindowPrefersTopmostModalThenActiveThenFrontmost") {
            // (a) Host-active window wins over the frontmost
            // non-modal one (active/focus → key, per the plan).
            let g = RemoteWindowRelationshipCoordinator()
            var recA = RemoteWindowRecord(
                announce: WindowFixtures.announce(WindowFixtures.a, zOrder: 1))
            recA.active = true
            g.upsert(recA)
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, zOrder: 0))
            var plan = ModalWindowCoordinator(
                records: g.allRecords, clientScreenSize: .zero).plan
            harness.expectEqual(plan.keyWindowID, WindowFixtures.a,
                                "the host-active window is key")
            harness.expect(plan.entry(for: WindowFixtures.a)?.isActive == true)
            // (b) No modal, no active → the frontmost visible window.
            let g2 = RemoteWindowRelationshipCoordinator()
            g2.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, zOrder: 1))
            g2.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, zOrder: 0))
            plan = ModalWindowCoordinator(
                records: g2.allRecords, clientScreenSize: .zero).plan
            harness.expectEqual(plan.keyWindowID, WindowFixtures.b,
                                "frontmost visible window is key")
            // (c) Nothing visible → no key window.
            let g3 = RemoteWindowRelationshipCoordinator()
            g3.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, zOrder: 0, state: .minimized))
            plan = ModalWindowCoordinator(
                records: g3.allRecords, clientScreenSize: .zero).plan
            harness.expect(plan.keyWindowID == nil,
                           "all-minimized graph has no key window")
        },

        .case("dialogRemovalRestoresParentPresentation") {
            // Full lifecycle at the graph+plan level: parent announced,
            // modal dialog opened (parent blocked), dialog removed
            // (parent restored: unblocked, key, visible).
            let g = RemoteWindowRelationshipCoordinator()
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, zOrder: 1, title: "File Explorer",
                x: 100, y: 100, widthPx: 1280, heightPx: 720))
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, parent: WindowFixtures.a,
                role: .dialog, modal: true, zOrder: 0, title: "Open",
                x: 450, y: 300, widthPx: 600, heightPx: 300, dpi: 150))
            let screen = CGSize(width: 1512, height: 982)
            var plan = ModalWindowCoordinator(
                records: g.allRecords, clientScreenSize: screen).plan
            harness.expectEqual(plan.entries.count, 2)
            harness.expect(plan.entry(for: WindowFixtures.a)?.isInteractionBlocked == true, "parent blocked while modal")
            harness.expectEqual(plan.keyWindowID, WindowFixtures.b)
            // Live update via re-announce (the documented workaround):
            // title change, same window — upserted in place.
            g.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, parent: WindowFixtures.a,
                role: .dialog, modal: true, zOrder: 0,
                title: "Open — Document",
                x: 450, y: 300, widthPx: 600, heightPx: 300, dpi: 150))
            harness.expectEqual(g.windowCount, 2, "re-announce: no duplicate")
            harness.expectEqual(g.record(for: WindowFixtures.b)?.title,
                                "Open — Document")
            plan = ModalWindowCoordinator(
                records: g.allRecords, clientScreenSize: screen).plan
            harness.expectEqual(plan.blockedWindowIDs,
                                Set([WindowFixtures.a]),
                                "parent still blocked after the update")
            // Dialog closes on the Host → removed; the parent is
            // restored.
            g.remove(windowID: WindowFixtures.b)
            plan = ModalWindowCoordinator(
                records: g.allRecords, clientScreenSize: screen).plan
            harness.expectEqual(plan.entries.count, 1)
            harness.expectEqual(plan.blockedWindowIDs, Set<String>(),
                                "blocking released on dialog removal")
            harness.expectEqual(plan.keyWindowID, WindowFixtures.a,
                                "the restored parent is key")
            harness.expect(plan.entry(for: WindowFixtures.a)?.isVisible == true)
        },

        .case("captureSurfaceChangeDetectsSizeDpiNotPosition") {
            // Mirrors the Host's geometryChanged: size or DPI triggers
            // a stream recreation (the client must re-register the
            // cipher); position-only re-announces must NOT.
            let base = RemoteWindowRecord(
                announce: WindowFixtures.announce(WindowFixtures.a,
                                                  x: 10, y: 20,
                                                  widthPx: 800,
                                                  heightPx: 600))
            func varied(_ transform: (inout RemoteWindowRecord) -> Void)
                -> RemoteWindowRecord {
                var r = base
                transform(&r)
                return r
            }
            harness.expect(!base.captureSurfaceChanged(from: base),
                           "identical record: no change")
            harness.expect(!varied { $0.x = 300; $0.y = 400 }
                .captureSurfaceChanged(from: base),
                           "position-only move: no stream restart")
            harness.expect(varied { $0.widthPx = 900 }
                .captureSurfaceChanged(from: base),
                           "width change: stream restart")
            harness.expect(varied { $0.heightPx = 700 }
                .captureSurfaceChanged(from: base),
                           "height change: stream restart")
            harness.expect(varied { $0.dpiScalePercent = 150 }
                .captureSurfaceChanged(from: base),
                           "DPI change: stream restart")
            harness.expect(!varied { $0.title = "x"; $0.zOrder = 5 }
                .captureSurfaceChanged(from: base),
                           "metadata-only: no stream restart")
        },
    ]
}
#endif
