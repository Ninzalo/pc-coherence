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

// MARK: - Input routing (task RW-C-008, role C-WINDOWS)

/// Model-level coverage of the FR-05 CLIENT half (host RW-H-018):
/// the captured-event → `InputEvent` translation (pure mapper), the
/// presentation plan's modality input decision (blocked ⇒ no input,
/// key window ⇒ routed), and the new public paired-only
/// `SignalingClient.sendInput` (sequence-required wire envelope).
/// The AppKit capture view (NSEvent fields → mapper calls) is
/// code-reviewed (headless CLT, no display — project convention).
enum InputRoutingSuite {

    // MARK: Mapper

    static let cases: [Harness.Case] = [
        .case("mapperKeyTranslationLettersDigitsSpecials") {
            // Character + digit keys via the baseline KeyCodeTable.
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.a),
                                WinVk.a)
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.q),
                                WinVk.q)
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.one),
                                WinVk.one)
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.zero),
                                WinVk.zero)
            // Special keys.
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.returnKey),
                                WinVk.returnKey)
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.delete),
                                WinVk.back)
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.space),
                                WinVk.space)
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.leftArrow),
                                WinVk.left)
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.f5),
                                WinVk.f5)
            // Every mapped VK stays inside the contract domain 1...0xFF.
            for code in MacKey.knownKeyCodes {
                if let vk = RemoteInputMapper.windowsVk(forKeyCode: code) {
                    harness.expect((UInt32(1)...0xFF).contains(vk),
                                   "vk in 1...0xFF for key 0x\(String(code, radix: 16))")
                }
            }
        },
        .case("mapperModifierKeysAreOwnSideSpecificVkEvents") {
            // Modifier keys are their own vk down/up events (the host
            // builds the Windows virtual-key state from them;
            // input_router.hpp) — side-specific VKs, never the shared
            // "any" VK.
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.shift),
                                RemoteInputMapper.vkLShift, "VK_LSHIFT 0xA0")
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.rightShift),
                                RemoteInputMapper.vkRShift, "VK_RSHIFT 0xA1")
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.control),
                                RemoteInputMapper.vkLControl, "VK_LCONTROL 0xA2")
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.rightControl),
                                RemoteInputMapper.vkRControl, "VK_RCONTROL 0xA3")
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.option),
                                RemoteInputMapper.vkLMenu, "VK_LMENU 0xA4")
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.rightOption),
                                RemoteInputMapper.vkRMenu, "VK_RMENU 0xA5")
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.command),
                                WinVk.leftWin, "VK_LWIN 0x5B")
            harness.expectEqual(RemoteInputMapper.windowsVk(forKeyCode: MacKey.rightCommand),
                                WinVk.rightWin, "VK_RWIN 0x5C")
        },
        .case("mapperUntranslatableKeysEmitNothing") {
            // Fn has no Windows counterpart: the caller emits no event.
            harness.expect(RemoteInputMapper.windowsVk(forKeyCode: MacKey.function) == nil,
                           "Fn (0x3F) has no Windows VK")
        },
        .case("mapperModifierBitsMapToWinModAndIgnoreNoise") {
            harness.expectEqual(RemoteInputMapper.modifierBits(MacModifier.shift),
                                WinMod.shift, "shift → 0x1")
            harness.expectEqual(RemoteInputMapper.modifierBits(MacModifier.control),
                                WinMod.control, "control → 0x2")
            harness.expectEqual(RemoteInputMapper.modifierBits(MacModifier.option),
                                WinMod.alt, "option → 0x4")
            harness.expectEqual(RemoteInputMapper.modifierBits(MacModifier.command),
                                WinMod.win, "command → 0x8")
            harness.expectEqual(
                RemoteInputMapper.modifierBits(MacModifier.shift | MacModifier.control),
                0x3, "shift+control → 0x3")
            harness.expectEqual(RemoteInputMapper.modifierBits(MacModifier.all),
                                WinMod.all, "all four → 0xF")
            // Noise bits (numeric pad etc.) are normalized away.
            let noise: UInt32 = (1 << 16) | MacModifier.shift
            harness.expectEqual(RemoteInputMapper.modifierBits(noise),
                                WinMod.shift, "noise bits ignored")
        },
        .case("mapperClientAreaPointFlipsYToTopLeftOrigin") {
            // The captured surface IS the view bounds (points); AppKit
            // is bottom-left origin, the wire is top-left.
            let viewSize = CGSize(width: 100, height: 50)
            var p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 10, y: 5), viewSize: viewSize)
            harness.expectEqual(p.x, Int32(10))
            harness.expectEqual(p.y, Int32(45))
            p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 0, y: 0), viewSize: viewSize)
            harness.expectEqual(p.x, Int32(0))
            harness.expectEqual(p.y, Int32(50))
            p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 100, y: 50), viewSize: viewSize)
            harness.expectEqual(p.x, Int32(100))
            harness.expectEqual(p.y, Int32(0))
            // Out-of-bounds (a drag may leave the window): preserved,
            // NOT clamped — the host maps it to a screen point outside
            // the client area (input_router.hpp mapPoint comment).
            p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: -5, y: 5), viewSize: viewSize)
            harness.expectEqual(p.x, Int32(-5))
            harness.expectEqual(p.y, Int32(45))
        },
        .case("mapperClientAreaPointInverseLetterboxTopBottomBars") {
            // Issues #7/#8 (HI-BOX-CLIENT-INPUT-FPS-FIX): the renderer
            // draws into a CENTERED aspectFit rect with black letterbox
            // bars; the wire coordinate must be the INVERSE fit mapping
            // of the view point (the pre-fix mapper y-flipped the FULL
            // view bounds — every coordinate was offset by the bar
            // origin and mis-scaled by the fit factor). Frame
            // 2560x1440 physical px into 1280x800 points: scale 0.5,
            // fitted 1280x720, top/bottom bars (40 pt each).
            let content = CGSize(width: 1280, height: 800)
            let frame = CGSize(width: 2560, height: 1440)
            let fit = VideoContentScale.aspectFit(frameSize: frame,
                                                  contentSize: content)!
            harness.expectEqual(fit.scaleFactor, CGFloat(0.5))
            let geo = InputRenderGeometry(contentFit: fit,
                                           frameSize: frame,
                                           dpiScalePercent: 100)
            // The fitted rect's center maps to the frame's center.
            var p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 640, y: 400), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(1280))
            harness.expectEqual(p.y, Int32(720),
                                "center of the fit rect = center of the frame")
            // A point in the TOP letterbox bar extrapolates OUTSIDE
            // the client area — preserved, NOT clamped (the host does
            // not clamp; the same no-clamp contract as the full-bounds
            // mapping).
            p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 640, y: 790), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(1280))
            harness.expectEqual(p.y, Int32(-60))
            // The fit rect's corners map to the frame's corners
            // (bottom-left → (0, frameH); top-right → (frameW, 0)).
            p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 0, y: 40), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(0))
            harness.expectEqual(p.y, Int32(1440))
            p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 1280, y: 760), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(2560))
            harness.expectEqual(p.y, Int32(0))
        },
        .case("mapperClientAreaPointInverseLetterboxLeftRightBars") {
            // Asymmetric bars (portrait frame in a landscape content):
            // frame 1440x2560 into 800x600 → scale 15/64 (0.234375),
            // fitted 337.5x600, LEFT/RIGHT bars (231.25 pt each).
            let content = CGSize(width: 800, height: 600)
            let frame = CGSize(width: 1440, height: 2560)
            let fit = VideoContentScale.aspectFit(frameSize: frame,
                                                  contentSize: content)!
            harness.expectEqual(fit.scaleFactor, CGFloat(0.234375))
            let geo = InputRenderGeometry(contentFit: fit,
                                           frameSize: frame,
                                           dpiScalePercent: 100)
            var p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 400, y: 300), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(720))
            harness.expectEqual(p.y, Int32(1280),
                                "center of the fit rect = center of the frame")
            // Inside the LEFT bar: extrapolated, not clamped.
            p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 50, y: 300), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(-773))
            harness.expectEqual(p.y, Int32(1280))
            // The fit rect's left/right edges map to the frame's edges.
            p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 231.25, y: 300), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(0))
            p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 681.25, y: 300), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(1920))
        },
        .case("mapperClientAreaPointNoBarsNativeScaleUnchanged") {
            // No bars + native scale: the inverse mapping must be
            // IDENTICAL to the legacy full-bounds y-flip (the common
            // case must not regress) — at 100% AND 200% DPI (the DPI
            // factor cancels: the content view size IS the frame's
            // logical size).
            let frame = CGSize(width: 1920, height: 1080)
            let content100 = CGSize(width: 1920, height: 1080)
            let fit100 = VideoContentScale.aspectFit(frameSize: frame,
                                                     contentSize: content100)!
            let geo100 = InputRenderGeometry(contentFit: fit100,
                                              frameSize: frame,
                                              dpiScalePercent: 100)
            for pt in [CGPoint(x: 10, y: 5), CGPoint(x: 0, y: 0),
                       CGPoint(x: 1920, y: 1080), CGPoint(x: -5, y: 5)] {
                let mapped = RemoteInputMapper.clientAreaPoint(
                    pt, viewSize: content100, geometry: geo100)
                let legacy = RemoteInputMapper.clientAreaPoint(
                    pt, viewSize: content100)
                harness.expectEqual(mapped.x, legacy.x,
                                    "x unchanged at 100% DPI for \(pt)")
                harness.expectEqual(mapped.y, legacy.y,
                                    "y unchanged at 100% DPI for \(pt)")
            }
            // 200% DPI: frame 1920x1080 physical = 960x540 logical;
            // the content view is sized to the LOGICAL size.
            let content200 = CGSize(width: 960, height: 540)
            let fit200 = VideoContentScale.aspectFit(frameSize: frame,
                                                     contentSize: content200)!
            let geo200 = InputRenderGeometry(contentFit: fit200,
                                              frameSize: frame,
                                              dpiScalePercent: 200)
            for pt in [CGPoint(x: 480, y: 270), CGPoint(x: 100, y: 50),
                       CGPoint(x: 960, y: 540), CGPoint(x: 0, y: 0)] {
                let mapped = RemoteInputMapper.clientAreaPoint(
                    pt, viewSize: content200, geometry: geo200)
                let legacy = RemoteInputMapper.clientAreaPoint(
                    pt, viewSize: content200)
                harness.expectEqual(mapped.x, legacy.x,
                                    "x unchanged at 200% DPI for \(pt)")
                harness.expectEqual(mapped.y, legacy.y,
                                    "y unchanged at 200% DPI for \(pt)")
            }
        },
        .case("mapperClientAreaPointInverseLetterboxResizedNoBars") {
            // No bars but SCALED (a local resize of the resizable video
            // window keeps the aspect but changes the content size):
            // the proportional mapping applies — the legacy full-bounds
            // mapping was wrong here too (mis-scaled by the fit factor).
            let content = CGSize(width: 960, height: 540)
            let frame = CGSize(width: 1920, height: 1080)
            let fit = VideoContentScale.aspectFit(frameSize: frame,
                                                  contentSize: content)!
            let geo = InputRenderGeometry(contentFit: fit,
                                           frameSize: frame,
                                           dpiScalePercent: 100)
            let p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 480, y: 270), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(960))
            harness.expectEqual(p.y, Int32(540),
                                "the resized view's center = the frame's center")
        },
        .case("mapperClientAreaPointInverseLetterboxHighDpiWithBars") {
            // Bars + 200% DPI: the wire carries LOGICAL client
            // coordinates (the host multiplies by dpi/100), so the
            // inverse mapping also divides by the DPI ratio — frame
            // 2560x1440 physical = 1280x720 logical at 200%.
            let content = CGSize(width: 1280, height: 800)
            let frame = CGSize(width: 2560, height: 1440)
            let fit = VideoContentScale.aspectFit(frameSize: frame,
                                                  contentSize: content)!
            let geo = InputRenderGeometry(contentFit: fit,
                                           frameSize: frame,
                                           dpiScalePercent: 200)
            let p = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 640, y: 400), viewSize: content, geometry: geo)
            harness.expectEqual(p.x, Int32(640))
            harness.expectEqual(p.y, Int32(360),
                                "center → logical frame center (1280x720 / 2)")
        },
        .case("mapperClientAreaPointWithoutRenderStateFallsBackToFullBounds") {
            // No render state yet (nothing presented): the legacy
            // full-bounds y-flip — every "empty geometry" flavor.
            let viewSize = CGSize(width: 100, height: 50)
            let pt = CGPoint(x: 10, y: 5)
            let nilGeo = RemoteInputMapper.clientAreaPoint(pt,
                                                           viewSize: viewSize)
            harness.expectEqual(nilGeo.x, Int32(10))
            harness.expectEqual(nilGeo.y, Int32(45))
            // geometry supplied but no fit (no frame rendered):
            let frame = CGSize(width: 2560, height: 1440)
            let noFit = InputRenderGeometry(contentFit: nil,
                                             frameSize: frame,
                                             dpiScalePercent: 100)
            let noFitMapped = RemoteInputMapper.clientAreaPoint(
                pt, viewSize: viewSize, geometry: noFit)
            harness.expectEqual(noFitMapped.x, Int32(10))
            harness.expectEqual(noFitMapped.y, Int32(45))
            // fit supplied but a zero frame size (not yet usable):
            let degenerate = InputRenderGeometry(
                contentFit: VideoContentScale.aspectFit(
                    frameSize: CGSize(width: 100, height: 50),
                    contentSize: viewSize),
                frameSize: .zero, dpiScalePercent: 100)
            let degenMapped = RemoteInputMapper.clientAreaPoint(
                pt, viewSize: viewSize, geometry: degenerate)
            harness.expectEqual(degenMapped.x, Int32(10))
            harness.expectEqual(degenMapped.y, Int32(45))
        },
        .case("mapperMouseInputEventCarriesInverseLetterboxedCoordinates") {
            // The WIRE event carries the inverse-letterboxed coordinate
            // (the capture view supplies the surface's render state).
            let id = WindowFixtures.a
            let content = CGSize(width: 1280, height: 800)
            let frame = CGSize(width: 2560, height: 1440)
            let fit = VideoContentScale.aspectFit(frameSize: frame,
                                                  contentSize: content)!
            let geo = InputRenderGeometry(contentFit: fit,
                                           frameSize: frame,
                                           dpiScalePercent: 100)
            let ev = RemoteInputMapper.inputEvent(
                windowID: id, mouse: .move, button: .unspecified,
                point: CGPoint(x: 640, y: 400), viewSize: content,
                geometry: geo)
            harness.expectEqual(ev.windowID, id)
            if case .mouse(let m) = ev.input {
                harness.expectEqual(m.x, Int32(1280))
                harness.expectEqual(m.y, Int32(720),
                                    "the wire coordinate is the "
                                    + "inverse-letterboxed point")
            } else {
                try harness.fail("expected a mouse payload")
            }
            // Without the render state: the legacy full-bounds mapping.
            let legacyEv = RemoteInputMapper.inputEvent(
                windowID: id, mouse: .move, button: .unspecified,
                point: CGPoint(x: 640, y: 400), viewSize: content)
            if case .mouse(let m) = legacyEv.input {
                harness.expectEqual(m.x, Int32(640))
                harness.expectEqual(m.y, Int32(400))
            } else {
                try harness.fail("expected a mouse payload")
            }
        },
        .case("mapperAssemblesWindowTargetedInputEvents") {
            let id = WindowFixtures.a
            // Mouse move (button/wheel ignored by the host for moves).
            let move = RemoteInputMapper.inputEvent(
                windowID: id, mouse: .move, button: .unspecified,
                point: CGPoint(x: 10, y: 5),
                viewSize: CGSize(width: 100, height: 50))
            harness.expectEqual(move.windowID, id, "event carries THAT window_id")
            if case .mouse(let m) = move.input {
                harness.expectEqual(m.kind, RWMouseKind.move)
                harness.expectEqual(m.button, RWMouseButton.unspecified)
                harness.expectEqual(m.x, Int32(10))
                harness.expectEqual(m.y, Int32(45), "y flipped to top-left origin")
                harness.expectEqual(m.wheelDelta, Int32(0))
            } else {
                try harness.fail("expected a mouse payload")
            }
            // Wheel (lines on the wire; the host sink scales by 120).
            let wheel = RemoteInputMapper.inputEvent(
                windowID: id, mouse: .wheel, button: .unspecified,
                point: .zero, viewSize: CGSize(width: 10, height: 10),
                wheelDelta: 3)
            if case .mouse(let m) = wheel.input {
                harness.expectEqual(m.kind, RWMouseKind.wheel)
                harness.expectEqual(m.wheelDelta, Int32(3))
            } else {
                try harness.fail("expected a wheel payload")
            }
            // Key down/up (vk + at-event-time bits + repeat flag).
            let down = RemoteInputMapper.inputEvent(
                windowID: id, key: WinVk.c, modifierBits: WinMod.control,
                keyDown: true)
            harness.expectEqual(down.windowID, id)
            if case .key(let k) = down.input {
                harness.expectEqual(k.windowsVk, WinVk.c)
                harness.expectEqual(k.modifierBits, WinMod.control)
                harness.expectEqual(k.keyDown, true)
                harness.expectEqual(k.isRepeat, false)
            } else {
                try harness.fail("expected a key payload")
            }
            let repeatUp = RemoteInputMapper.inputEvent(
                windowID: id, key: WinVk.c, modifierBits: 0,
                keyDown: false, isRepeat: true)
            if case .key(let k) = repeatUp.input {
                harness.expectEqual(k.keyDown, false)
                harness.expectEqual(k.isRepeat, true)
            }
        },

        // MARK: Plan-level modality decision

        .case("planInputDecisionBlocksModalParentAndRoutesKeyWindow") {
            // Stage 3A scenario: a main parent + a modal dialog above
            // it. The dialog IS the key window (frontmost modal) and
            // routes; the parent is blocked and emits NOTHING.
            let graph = RemoteWindowRelationshipCoordinator()
            _ = graph.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, role: .main, zOrder: 1, title: "Main"))
            _ = graph.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, parent: WindowFixtures.a, role: .dialog,
                modal: true, zOrder: 0, title: "Open"))
            let plan = ModalWindowCoordinator(
                records: graph.allRecords,
                clientScreenSize: CGSize(width: 1512, height: 982)).plan
            harness.expectEqual(plan.keyWindowID, WindowFixtures.b,
                                "the modal dialog is the key window")
            harness.expectEqual(plan.inputDecision(for: WindowFixtures.b),
                                RemoteInputDecision.route,
                                "the key window's events are routed")
            harness.expectEqual(plan.inputDecision(for: WindowFixtures.a),
                                RemoteInputDecision.blockedByModal,
                                "the blocked parent emits NO input")
            harness.expectEqual(plan.inputDecision(for: WindowFixtures.unknown),
                                RemoteInputDecision.notVisible,
                                "an unknown window is an honest drop")
        },
        .case("planInputDecisionRoutesVisibleUnblockedDropsHidden") {
            let graph = RemoteWindowRelationshipCoordinator()
            _ = graph.upsert(announce: WindowFixtures.announce(
                WindowFixtures.a, role: .main, zOrder: 1))
            _ = graph.upsert(announce: WindowFixtures.announce(
                WindowFixtures.b, role: .document, zOrder: 0))
            _ = graph.upsert(announce: WindowFixtures.announce(
                WindowFixtures.c, role: .document, visible: false, zOrder: 2))
            _ = graph.upsert(announce: WindowFixtures.announce(
                WindowFixtures.d, role: .tool, zOrder: 3, state: .minimized))
            let plan = ModalWindowCoordinator(
                records: graph.allRecords,
                clientScreenSize: CGSize(width: 1512, height: 982)).plan
            // Both visible, unblocked windows route (the key window and
            // the non-key one — the host brings the target to the
            // foreground on every routed event and re-announces the
            // result; the modality contract is enforced by the blocked
            // set, which is empty here).
            harness.expectEqual(plan.inputDecision(for: WindowFixtures.a),
                                RemoteInputDecision.route)
            harness.expectEqual(plan.inputDecision(for: WindowFixtures.b),
                                RemoteInputDecision.route,
                                "a visible, unblocked non-key window routes too")
            // Hidden / minimized: no live surface, no input.
            harness.expectEqual(plan.inputDecision(for: WindowFixtures.c),
                                RemoteInputDecision.notVisible,
                                "visible=false → ordered out → no input")
            harness.expectEqual(plan.inputDecision(for: WindowFixtures.d),
                                RemoteInputDecision.notVisible,
                                "minimized → ordered out → no input")
        },

        // MARK: SignalingClient.sendInput (paired-only wire API)

        .case("sendInputPairedOnlyCarriesStrictlyIncreasingSequence") {
            let s = FakeSession.make()
            let ev1 = RemoteInputMapper.inputEvent(
                windowID: WindowFixtures.a, mouse: .move,
                point: CGPoint(x: 1, y: 1), viewSize: CGSize(width: 10, height: 10))
            let ev2 = RemoteInputMapper.inputEvent(
                windowID: WindowFixtures.a, key: WinVk.a, modifierBits: 0,
                keyDown: true)
            // UNPAIRED: no send at all.
            harness.expect(!s.client.sendInput(ev1), "unpaired → no send")
            harness.expectEqual(s.transport.sendCount, 0, "nothing on the wire")
            try s.driveToPairing()
            // Still not paired (challenge received, code not yet sent).
            // (The client's own HELLO went out on ready — baseline the
            // send count, no NEW frame may appear for the dropped send.)
            let pairingSends = s.transport.sendCount
            harness.expect(!s.client.sendInput(ev1), "pairing ≠ paired")
            harness.expectEqual(s.transport.sendCount, pairingSends,
                                "still nothing new on the wire")
            harness.expect(s.client.submitPairingCode(FakeSession.testCode))
            try s.transport.deliver(FakeSession.pairingResult(accepted: true))
            // PAIRED: the event goes out as input_event with a fresh
            // sequence (required per PROTOCOL §3) and NO request_id
            // (input_event has no typed result in schema v0.1.0).
            harness.expect(s.client.sendInput(ev1))
            var env = s.transport.sentEnvelopes.last
            harness.expectEqual(env?.kind, RWKind.inputEvent)
            harness.expectEqual(env?.requestID, UInt32?.none,
                                "input_event carries no request_id")
            harness.expectEqual(env?.sequence, UInt64(0), "first sequence is 0")
            if case .inputEvent(let m)? = env?.payload {
                harness.expectEqual(m, ev1, "payload round-trips byte-identical")
            } else {
                try harness.fail("expected an input_event payload")
            }
            harness.expect(s.client.sendInput(ev2))
            env = s.transport.sentEnvelopes.last
            harness.expectEqual(env?.sequence, UInt64(1),
                                "strictly increasing per sender connection")
        },
        .case("sendInputSequenceResetsPerConnection") {
            let s = FakeSession.make()
            func pair() throws {
                try s.driveToPairing()
                harness.expect(s.client.submitPairingCode(FakeSession.testCode))
                try s.transport.deliver(FakeSession.pairingResult(accepted: true))
                harness.expectEqual(s.client.state, SignalingState.paired)
            }
            try pair()
            let ev = RemoteInputMapper.inputEvent(
                windowID: WindowFixtures.a, mouse: .move,
                point: .zero, viewSize: CGSize(width: 1, height: 1))
            harness.expect(s.client.sendInput(ev))
            harness.expectEqual(s.transport.sentEnvelopes.last?.sequence, UInt64(0))
            // A NEW connection is a new sender-connection counter.
            s.client.disconnect()
            try pair() // connect → ready → hello → challenge → paired
            harness.expect(s.client.sendInput(ev))
            harness.expectEqual(s.transport.sentEnvelopes.last?.sequence, UInt64(0),
                                "sequence restarts at 0 on a new connection")
        },

        // MARK: SignalingClient.sendWindowAction (paired-only wire API)

        .case("sendWindowActionPairedOnlyCarriesRequestIDAndSequence") {
            let s = FakeSession.make()
            let close = WindowAction(windowID: WindowFixtures.a, kind: .requestClose)
            let stop = WindowAction(windowID: WindowFixtures.b, kind: .stopStreaming)
            harness.expect(!s.client.sendWindowAction(close), "unpaired → no send")
            harness.expectEqual(s.transport.sendCount, 0)
            try s.driveToPairing()
            harness.expect(s.client.submitPairingCode(FakeSession.testCode))
            try s.transport.deliver(FakeSession.pairingResult(accepted: true))
            harness.expect(s.client.sendWindowAction(close))
            var env = s.transport.sentEnvelopes.last
            harness.expectEqual(env?.kind, RWKind.windowAction,
                                "window_action envelope on the wire")
            harness.expect(env?.requestID != nil,
                           "window_action carries a request_id (required)")
            harness.expectEqual(env?.sequence, UInt64(0), "sequence required")
            if case .windowAction(let m)? = env?.payload {
                harness.expectEqual(m, close, "payload round-trips")
            } else {
                try harness.fail("expected a window_action payload")
            }
            let firstRequestID = env?.requestID
            // A second action: fresh request_id, next sequence.
            harness.expect(s.client.sendWindowAction(stop))
            env = s.transport.sentEnvelopes.last
            harness.expect(env?.requestID != nil && env!.requestID != firstRequestID,
                           "fresh request_id per action")
            harness.expectEqual(env?.sequence, UInt64(1))
            // The input + action senders share ONE per-connection
            // sequence counter (strictly increasing across kinds).
            let ev = RemoteInputMapper.inputEvent(
                windowID: WindowFixtures.a, mouse: .move,
                point: .zero, viewSize: CGSize(width: 1, height: 1))
            harness.expect(s.client.sendInput(ev))
            harness.expectEqual(s.transport.sentEnvelopes.last?.sequence, UInt64(2),
                                "sequence is shared across input_event and window_action")
        },
    ]
}

// MARK: - Source-side dismissal (task RW-C-008, Stage 3A client half)

/// Model-level coverage of the client half of host RW-H-019 (safe
/// close): the dismissal state machine (auxiliary → request_close,
/// main → stop_streaming, auxiliary keeps visible until the
/// authoritative window_remove, MAIN tears down on the stop_streaming
/// `ok` itself — the stop-only host contract, HI-BOX-CLIENT-FIXES —
/// with exactly-once idempotent teardown, failed close stays visible
/// + reported) and the previously-dropped
/// `window_action_result` routing through the real `SignalingClient`
/// (fake transport, the same wiring the AppController applies — its
/// NSWindow close-button interception is code-reviewed, headless).
enum WindowDismissalSuite {

    /// Wire a `SignalingClient` to a fresh graph + dismissal coordinator
    /// the same way `AppController` does (model half of the handlers).
    private static func wired()
        -> (session: FakeSession, graph: RemoteWindowRelationshipCoordinator,
            dismissal: RemoteWindowDismissalCoordinator) {
        let session = FakeSession.make()
        let graph = RemoteWindowRelationshipCoordinator()
        let dismissal = RemoteWindowDismissalCoordinator()
        session.client.onWindowAnnounce = { announce in
            _ = graph.upsert(announce: announce)
        }
        session.client.onWindowRemove = { remove in
            _ = graph.remove(windowID: remove.windowID)
            dismissal.resolve(windowID: remove.windowID)
        }
        return (session, graph, dismissal)
    }

    private static func paired(_ session: FakeSession) throws {
        try session.driveToPairing()
        harness.expect(session.client.submitPairingCode(FakeSession.testCode),
                       "test pairing code must be accepted")
        try session.transport.deliver(FakeSession.pairingResult(accepted: true))
        harness.expectEqual(session.client.state, SignalingState.paired)
    }

    private static func announce(_ a: WindowAnnounce) -> Envelope {
        Envelope(kind: .windowAnnounce, payload: .windowAnnounce(a))
    }

    private static func actionResult(_ windowID: String,
                                     _ kind: RWWindowActionKind,
                                     _ state: RWWindowActionResultState,
                                     requestID: UInt32 = 1,
                                     errorCode: String = "",
                                     safeMessage: String = "") -> Envelope {
        Envelope(kind: .windowActionResult, requestID: requestID,
                 payload: .windowActionResult(WindowActionResult(
                     windowID: windowID, kind: kind, state: state,
                     errorCode: errorCode, safeMessage: safeMessage)))
    }

    /// The model half of the AppController's close-button interception
    /// (windowShouldClose): decide the remote action, register it
    /// pending, send it. Returns the action that was sent (nil when a
    /// close was already pending — the button stays disabled).
    private static func userCloses(_ session: FakeSession,
                                   _ dismissal: RemoteWindowDismissalCoordinator,
                                   _ graph: RemoteWindowRelationshipCoordinator,
                                   windowID: String) -> WindowAction? {
        guard let record = graph.record(for: windowID),
              let action = dismissal.beginClose(windowID: windowID,
                                                role: record.role) else {
            return nil
        }
        _ = session.client.sendWindowAction(action)
        return action
    }

    static let cases: [Harness.Case] = [
        // MARK: The dismissal state machine

        .case("auxiliaryCloseSendsRequestCloseNeverDuplicate") {
            let d = RemoteWindowDismissalCoordinator()
            let action = d.beginClose(windowID: WindowFixtures.b, role: .dialog)
            harness.expectEqual(action?.kind, RWWindowActionKind.requestClose,
                                "auxiliary close → request_close (the host posts WM_CLOSE)")
            harness.expectEqual(action?.windowID, WindowFixtures.b)
            harness.expect(d.isPending(WindowFixtures.b),
                           "the presentation must stay visible")
            // A second click while pending: no duplicate remote request.
            harness.expect(d.beginClose(windowID: WindowFixtures.b, role: .dialog) == nil,
                           "already pending → no duplicate request_close")
            // Other roles are auxiliary too.
            for role in [RWWindowRole.document, .filePicker, .popup, .tool] {
                let a = d.beginClose(windowID: WindowFixtures.c, role: role)
                harness.expectEqual(a?.kind, RWWindowActionKind.requestClose,
                                    "\(role) is auxiliary → request_close")
                d.resolve(windowID: WindowFixtures.c)
            }
        },
        .case("mainWindowCloseSendsStopStreamingNeverTerminate") {
            let d = RemoteWindowDismissalCoordinator()
            let action = d.beginClose(windowID: WindowFixtures.a, role: .main)
            harness.expectEqual(action?.kind, RWWindowActionKind.stopStreaming,
                                "main close → stop_streaming (unshare ONLY — the host maps a main request_close to stop_streaming; the app keeps running, never a terminate)")
            harness.expect(action?.kind != .requestClose,
                           "a main window is NEVER request_close'd by the client")
        },
        .case("failedCloseKeepsWindowVisibleAndReports") {
            let d = RemoteWindowDismissalCoordinator()
            _ = d.beginClose(windowID: WindowFixtures.b, role: .dialog)
            let failure = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.b, kind: .requestClose,
                state: .failed, errorCode: "close_refused",
                safeMessage: "The application refused to close"))
            harness.expect(failure != nil, "the failure is reported")
            harness.expectEqual(failure?.errorCode, "close_refused")
            harness.expectEqual(failure?.safeMessage,
                                "The application refused to close")
            harness.expectEqual(failure?.kind, RWWindowActionKind.requestClose)
            // The host never force-closes (RW-H-019): the remote window
            // is still there — the presentation stays visible and the
            // affordance works again (the pending marker is cleared).
            harness.expect(!d.isPending(WindowFixtures.b),
                           "failed close clears the pending request")
            let retry = d.beginClose(windowID: WindowFixtures.b, role: .dialog)
            harness.expectEqual(retry?.kind, RWWindowActionKind.requestClose,
                                "the user can retry the close")
        },
        .case("deniedCloseAlsoKeepsVisibleAndReports") {
            let d = RemoteWindowDismissalCoordinator()
            _ = d.beginClose(windowID: WindowFixtures.b, role: .dialog)
            let failure = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.b, kind: .requestClose,
                state: .denied, errorCode: "not_allowed",
                safeMessage: "Action not allowed"))
            harness.expect(failure != nil, "denied is reported")
            harness.expectEqual(failure?.errorCode, "not_allowed")
            harness.expect(!d.isPending(WindowFixtures.b))
        },
        .case("okResultKeepsPendingUntilAuthoritativeWindowRemove") {
            let d = RemoteWindowDismissalCoordinator()
            _ = d.beginClose(windowID: WindowFixtures.b, role: .dialog)
            // ok: the host accepted — but the AUTHORITATIVE teardown is
            // the window_remove (the registry emits it when the window
            // actually closes). The pending marker (and the visible
            // presentation + disabled button) survives the ok.
            let noFailure = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.b, kind: .requestClose, state: .ok))
            harness.expect(noFailure == nil, "ok reports no failure")
            harness.expect(d.isPending(WindowFixtures.b),
                           "still pending after ok — visible until window_remove")
            // window_remove arrives → teardown (idempotent resolve).
            d.resolve(windowID: WindowFixtures.b)
            harness.expect(!d.isPending(WindowFixtures.b))
            d.resolve(windowID: WindowFixtures.b) // idempotent
            harness.expect(!d.isPending(WindowFixtures.b))
        },
        .case("resultForUnpendingWindowOrWrongKindIsNoOp") {
            let d = RemoteWindowDismissalCoordinator()
            // No pending action at all.
            let none = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.b, kind: .requestClose, state: .ok))
            harness.expect(none == nil, "result for an unpending window is a no-op")
            harness.expect(!d.isPending(WindowFixtures.b))
            // A pending request_close does not match a stop_streaming
            // result (and vice versa): the result is not applied.
            _ = d.beginClose(windowID: WindowFixtures.b, role: .dialog)
            let wrong = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.b, kind: .stopStreaming, state: .failed,
                errorCode: "stream_stop_failed"))
            harness.expect(wrong == nil, "wrong-kind result is a no-op")
            harness.expect(d.isPending(WindowFixtures.b),
                           "the pending request_close survives an unrelated result")
            // A pending stop_streaming (main) matches its own result.
            let main = d.beginClose(windowID: WindowFixtures.a, role: .main)
            harness.expectEqual(main?.kind, RWWindowActionKind.stopStreaming)
            let ok = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.a, kind: .stopStreaming, state: .ok))
            harness.expect(ok == nil)
            // MAIN: the ok IS the teardown signal (stop-only host
            // contract — no window_remove will follow): the pending
            // marker is cleared and exactly one teardown is queued.
            harness.expect(!d.isPending(WindowFixtures.a))
            harness.expectEqual(d.takeTeardownWindowIDs(), [WindowFixtures.a])
        },
        .case("resetDropsAllPendingState") {
            let d = RemoteWindowDismissalCoordinator()
            _ = d.beginClose(windowID: WindowFixtures.a, role: .main)
            _ = d.beginClose(windowID: WindowFixtures.b, role: .dialog)
            d.reset()
            harness.expect(!d.isPending(WindowFixtures.a))
            harness.expect(!d.isPending(WindowFixtures.b))
        },
        .case("resetDropsQueuedMainTeardownsToo") {
            let d = RemoteWindowDismissalCoordinator()
            _ = d.beginClose(windowID: WindowFixtures.a, role: .main)
            _ = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.a, kind: .stopStreaming, state: .ok))
            harness.expectEqual(d.takeTeardownWindowIDs(), [WindowFixtures.a])
            _ = d.beginClose(windowID: WindowFixtures.a, role: .main)
            _ = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.a, kind: .stopStreaming, state: .ok))
            // A disconnect / re-pairing drops the queued teardown with
            // all pending state (the surfaces go with the media
            // channel anyway — nothing may leak across the session).
            d.reset()
            harness.expect(!d.isPending(WindowFixtures.a))
            harness.expectEqual(d.takeTeardownWindowIDs(), [String]())
        },

        // MARK: MAIN-window teardown on ok (HI-BOX-CLIENT-FIXES,
        // user E2E defect 1: the host's main-window close contract is
        // stop-streaming-only — the PC window stays on the desktop, so
        // the authoritative window_remove never comes; the ok is the
        // teardown signal)

        .case("okOnMainStopStreamingIsTheTeardownSignalExactlyOnce") {
            let d = RemoteWindowDismissalCoordinator()
            _ = d.beginClose(windowID: WindowFixtures.a, role: .main)
            let noFailure = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.a, kind: .stopStreaming, state: .ok))
            harness.expect(noFailure == nil, "ok reports no failure")
            harness.expect(!d.isPending(WindowFixtures.a),
                           "pending cleared on ok (the affordance goes with the teardown)")
            let torn = d.takeTeardownWindowIDs()
            harness.expectEqual(torn, [WindowFixtures.a],
                                "the teardown is signaled exactly once")
            harness.expectEqual(d.takeTeardownWindowIDs(), [String](),
                                "drained — no second delivery")
        },
        .case("okOnMainThenWindowRemoveIsIdempotentNoOp") {
            let d = RemoteWindowDismissalCoordinator()
            _ = d.beginClose(windowID: WindowFixtures.a, role: .main)
            _ = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.a, kind: .stopStreaming, state: .ok))
            harness.expectEqual(d.takeTeardownWindowIDs(), [WindowFixtures.a])
            // The PC app was ALSO closed (the catalog Close column,
            // FR-12) → the host emits window_remove for an already
            // torn-down window: resolve() is a clean no-op (no crash,
            // no double teardown signal).
            d.resolve(windowID: WindowFixtures.a)
            harness.expect(!d.isPending(WindowFixtures.a))
            harness.expectEqual(d.takeTeardownWindowIDs(), [String](),
                                "a late window_remove after the ok-triggered teardown is a no-op")
            d.resolve(windowID: WindowFixtures.a) // repeat remove: still clean
            harness.expect(!d.isPending(WindowFixtures.a))
            harness.expectEqual(d.takeTeardownWindowIDs(), [String]())
            // A stray result for the already-resolved window is an
            // honest no-op (no pending → no re-teardown).
            let stray = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.a, kind: .stopStreaming, state: .ok))
            harness.expect(stray == nil)
            harness.expectEqual(d.takeTeardownWindowIDs(), [String](),
                                "no re-teardown for a stray result")
        },
        .case("okOnAuxiliaryStillWaitsForWindowRemoveUnchanged") {
            let d = RemoteWindowDismissalCoordinator()
            _ = d.beginClose(windowID: WindowFixtures.b, role: .dialog)
            _ = d.applyResult(WindowActionResult(
                windowID: WindowFixtures.b, kind: .requestClose, state: .ok))
            harness.expectEqual(d.takeTeardownWindowIDs(), [String](),
                                "an auxiliary ok alone does NOT tear down (behavior unchanged)")
            harness.expect(d.isPending(WindowFixtures.b),
                           "still pending after ok — visible until window_remove")
            d.resolve(windowID: WindowFixtures.b) // the authoritative window_remove
            harness.expect(!d.isPending(WindowFixtures.b))
        },
        .case("windowRemoveWithoutPriorCloseIsACleanNoOpAtTheModel") {
            let d = RemoteWindowDismissalCoordinator()
            // The PC window dies on its own: NO pending close. The
            // resolve() (the window_remove path) must be clean and must
            // not fabricate a teardown signal — the AppController tears
            // the presentation down from the window_remove handler
            // itself, not from the coordinator.
            d.resolve(windowID: WindowFixtures.a)
            harness.expect(!d.isPending(WindowFixtures.a))
            harness.expectEqual(d.takeTeardownWindowIDs(), [String](),
                                "no spurious teardown signal for a remove without a close")
        },
        .case("errorOnMainStopStreamingClearsPendingNoTeardown") {
            let d = RemoteWindowDismissalCoordinator()
            for state in [RWWindowActionResultState.failed,
                          RWWindowActionResultState.denied] {
                _ = d.beginClose(windowID: WindowFixtures.a, role: .main)
                let failure = d.applyResult(WindowActionResult(
                    windowID: WindowFixtures.a, kind: .stopStreaming,
                    state: state, errorCode: "stream_stop_failed",
                    safeMessage: "Stopping the stream failed"))
                harness.expect(failure != nil, "\(state) is reported")
                harness.expectEqual(failure?.kind, RWWindowActionKind.stopStreaming)
                harness.expectEqual(failure?.errorCode, "stream_stop_failed")
                harness.expect(!d.isPending(WindowFixtures.a),
                               "\(state) clears the pending request (retry allowed)")
                harness.expectEqual(d.takeTeardownWindowIDs(), [String](),
                                    "\(state): the stream is untouched — NO teardown")
            }
        },

        // MARK: window_action_result routing (previously dropped)

        .case("windowActionResultRoutedPairedOnlyNotDropped") {
            let s = FakeSession.make()
            var results: [WindowActionResult] = []
            s.client.onWindowActionResult = { results.append($0) }
            // BEFORE pairing: suppressed (window kinds are paired-only).
            s.client.connect(host: "10.0.0.7", port: 47987)
            try s.transport.deliver(actionResult(
                WindowFixtures.a, .requestClose, .failed,
                errorCode: "not_paired", safeMessage: "Not paired"))
            harness.expectEqual(results.count, 0, "suppressed before pairing")
            try paired(s)
            // AFTER pairing: routed (regression for the old
            // default:break that silently dropped this envelope).
            try s.transport.deliver(actionResult(
                WindowFixtures.a, .requestClose, .failed, requestID: 7,
                errorCode: "close_refused", safeMessage: "Refused"))
            harness.expectEqual(results.count, 1, "routed to the callback")
            harness.expectEqual(results.first?.windowID, WindowFixtures.a)
            harness.expectEqual(results.first?.kind, RWWindowActionKind.requestClose)
            harness.expectEqual(results.first?.state, RWWindowActionResultState.failed)
            harness.expectEqual(results.first?.errorCode, "close_refused")
            harness.expectEqual(results.first?.safeMessage, "Refused")
        },

        // MARK: Full lifecycle over the real callback path

        .case("lifecycleAuxiliaryCloseRequestCloseOkThenWindowRemove") {
            let (s, graph, dismissal) = wired()
            try paired(s)
            try s.transport.deliver(announce(WindowFixtures.announce(
                WindowFixtures.a, role: .main, zOrder: 1, title: "Explorer")))
            try s.transport.deliver(announce(WindowFixtures.announce(
                WindowFixtures.b, parent: WindowFixtures.a, role: .dialog,
                modal: false, zOrder: 0, title: "About")))
            harness.expectEqual(graph.windowCount, 2)
            // (1) The user closes the auxiliary window (the model half
            //     of the intercepted close button): request_close goes
            //     out targeting THAT window_id.
            let action = userCloses(s, dismissal, graph, windowID: WindowFixtures.b)
            harness.expectEqual(action?.kind, RWWindowActionKind.requestClose)
            if case .windowAction(let m)? = s.transport.sentEnvelopes.last?.payload {
                harness.expectEqual(m.windowID, WindowFixtures.b,
                                    "request_close targets the closed window_id")
                harness.expectEqual(m.kind, RWWindowActionKind.requestClose)
            } else {
                try harness.fail("expected the request_close on the wire")
            }
            harness.expect(dismissal.isPending(WindowFixtures.b),
                           "the presentation stays visible while pending")
            // (2) The host confirms (ok) — the presentation is STILL
            //     visible: window_remove is the authoritative teardown.
            try s.transport.deliver(actionResult(
                WindowFixtures.b, .requestClose, .ok,
                requestID: s.transport.sentEnvelopes.last?.requestID ?? 1))
            harness.expect(dismissal.isPending(WindowFixtures.b),
                           "ok keeps it visible until window_remove")
            harness.expectEqual(graph.windowCount, 2,
                                "the window is not hidden on ok alone")
            // (3) The app closes the window → the host's registry emits
            //     window_remove → the presentation tears down.
            try s.transport.deliver(Envelope(
                kind: .windowRemove,
                payload: .windowRemove(WindowRemove(
                    windowID: WindowFixtures.b, reason: .closed))))
            harness.expectEqual(graph.windowCount, 1,
                                "window_remove tears the presentation down")
            harness.expect(!dismissal.isPending(WindowFixtures.b),
                           "the pending marker is resolved")
        },
        .case("lifecycleFailedCloseStaysVisibleAndIsRetryable") {
            let (s, graph, dismissal) = wired()
            try paired(s)
            try s.transport.deliver(announce(WindowFixtures.announce(
                WindowFixtures.b, role: .dialog, zOrder: 0, title: "Save As")))
            // (1) Close → request_close.
            let action = userCloses(s, dismissal, graph, windowID: WindowFixtures.b)
            harness.expectEqual(action?.kind, RWWindowActionKind.requestClose)
            // (2) The app refuses (the host never force-closes):
            //     close_refused → the presentation STAYS visible and
            //     the failure is reported (model: the failure surfaces;
            //     the AppController shows the host safe message).
            var reported: RemoteWindowDismissalCoordinator.Failure?
            try s.transport.deliver(actionResult(
                WindowFixtures.b, .requestClose, .failed,
                requestID: s.transport.sentEnvelopes.last?.requestID ?? 1,
                errorCode: "close_refused",
                safeMessage: "The application refused to close"))
            // The AppController's handler applies the result:
            reported = dismissal.applyResult(WindowActionResult(
                windowID: WindowFixtures.b, kind: .requestClose, state: .failed,
                errorCode: "close_refused",
                safeMessage: "The application refused to close"))
            harness.expect(reported != nil, "the failure is reported")
            harness.expectEqual(graph.windowCount, 1,
                                "a failed close does NOT hide the presentation")
            harness.expect(!dismissal.isPending(WindowFixtures.b),
                           "the pending marker is cleared (retry allowed)")
            // (3) The user retries: a FRESH request_close goes out.
            let retry = userCloses(s, dismissal, graph, windowID: WindowFixtures.b)
            harness.expectEqual(retry?.kind, RWWindowActionKind.requestClose,
                                "the retry sends a new request_close")
            harness.expect(s.transport.sentEnvelopes.filter {
                if case .windowAction(let m) = $0.payload {
                    return m.kind == .requestClose
                }
                return false
            }.count == 2, "two request_close envelopes on the wire")
            // (4) This time the app closes → ok → window_remove.
            try s.transport.deliver(actionResult(
                WindowFixtures.b, .requestClose, .ok,
                requestID: s.transport.sentEnvelopes.last?.requestID ?? 2))
            try s.transport.deliver(Envelope(
                kind: .windowRemove,
                payload: .windowRemove(WindowRemove(
                    windowID: WindowFixtures.b, reason: .closed))))
            harness.expectEqual(graph.windowCount, 0,
                                "the retry closes the presentation")
        },
        .case("lifecycleMainWindowCloseStopsStreamingWithoutTerminate") {
            let (s, graph, dismissal) = wired()
            try paired(s)
            try s.transport.deliver(announce(WindowFixtures.announce(
                WindowFixtures.a, role: .main, zOrder: 0, title: "Main App")))
            // (1) The user closes the MAIN window's presentation:
            //     stop_streaming goes out (NOT request_close, and the
            //     client app keeps running — never a silent terminate).
            let action = userCloses(s, dismissal, graph, windowID: WindowFixtures.a)
            harness.expectEqual(action?.kind, RWWindowActionKind.stopStreaming,
                                "main close → stop_streaming")
            harness.expectEqual(s.client.state, SignalingState.paired,
                                "the client session is unaffected (no terminate)")
            // (2) The host stops the share. The ok on the MAIN
            //     stop_streaming IS the teardown signal (stop-only
            //     host contract — the window stays on the desktop, so
            //     the authoritative window_remove never follows): the
            //     coordinator queues exactly one teardown; the
            //     AppController runs the SAME teardown it runs for
            //     window_remove (AppKit, code-reviewed headless).
            try s.transport.deliver(actionResult(
                WindowFixtures.a, .stopStreaming, .ok,
                requestID: s.transport.sentEnvelopes.last?.requestID ?? 1))
            // The AppController's model half for this result (its
            // AppKit teardown — teardownPresentation — is
            // code-reviewed headless, like the failed-close lifecycle
            // above applies its result manually):
            _ = dismissal.applyResult(WindowActionResult(
                windowID: WindowFixtures.a, kind: .stopStreaming, state: .ok))
            harness.expectEqual(dismissal.takeTeardownWindowIDs(),
                                [WindowFixtures.a],
                                "the ok queues the MAIN teardown (exactly once)")
            // (3) Regression: if a window_remove STILL arrives (the PC
            //     app was also closed on its own / via the catalog
            //     Close column, FR-12), the resolve is a clean no-op
            //     (idempotent — no double teardown).
            try s.transport.deliver(Envelope(
                kind: .windowRemove,
                payload: .windowRemove(WindowRemove(
                    windowID: WindowFixtures.a, reason: .closed))))
            harness.expectEqual(graph.windowCount, 0)
            harness.expect(!dismissal.isPending(WindowFixtures.a))
            harness.expectEqual(dismissal.takeTeardownWindowIDs(), [String](),
                                "the late window_remove re-signals nothing")
            harness.expectEqual(s.client.state, SignalingState.paired,
                                "still paired after the stream stops")
        },
        .case("pendingCloseSendsNothingWhileUnpaired") {
            // Defensive: the close affordance is only reachable while
            // paired (the surfaces exist only while paired), but the
            // SEND itself is paired-only — unpaired sends nothing and
            // the pending state is cleared (no stuck affordance).
            let s = FakeSession.make()
            let dismissal = RemoteWindowDismissalCoordinator()
            let action = dismissal.beginClose(windowID: WindowFixtures.b,
                                              role: .dialog)
            harness.expect(action != nil)
            harness.expect(!s.client.sendWindowAction(action!),
                           "unpaired → the send is a no-op")
            harness.expectEqual(s.transport.sendCount, 0)
            dismissal.resolve(windowID: WindowFixtures.b)
            harness.expect(!dismissal.isPending(WindowFixtures.b))
        },
    ]
}
#endif
