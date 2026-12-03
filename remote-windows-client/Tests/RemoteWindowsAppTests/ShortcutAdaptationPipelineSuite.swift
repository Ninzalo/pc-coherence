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

/// RW-C-009 (C-INPUT): FR-08 8.1 input-pipeline integration — the
/// `ShortcutAdaptationService` (RW-C-004) applied at the
/// `InputEvent`-assembly point (the RW-C-008 pipeline), gated on the
/// presentation plan's `inputDecision(for:) == .route` (a remote
/// window being the ACTIVE input target), and emitting through the
/// EXISTING `SignalingClient.sendInput` path (fake transport — the
/// same harness as RW-C-008's `InputRoutingSuite`).
///
/// The AppKit capture view (NSEvent fields → pipeline call →
/// `onInput`) is code-reviewed (headless CLT, no display — project
/// convention); everything else here is the real model + wire level.
enum ShortcutAdaptationPipelineSuite {

    // MARK: Helpers

    /// The key frames of assembled events (asserts no mouse payload
    /// sneaked in).
    private static func keyFrames(_ events: [InputEvent], _ label: String) -> [KeyInput] {
        let frames = events.compactMap { ev -> KeyInput? in
            if case .key(let k) = ev.input { return k }
            return nil
        }
        harness.expectEqual(frames.count, events.count,
                            "\(label): every event is a key frame")
        return frames
    }

    /// Assert an assembled sequence equals the pinned chord frames
    /// (vk + at-event-time bits + direction), each targeted at
    /// `windowID`.
    private static func expectChord(
        _ events: [InputEvent], windowID: String,
        _ expected: [(vk: UInt32, bits: UInt32, down: Bool)],
        _ label: String) {
        let frames = keyFrames(events, label)
        harness.expectEqual(frames.count, expected.count,
                            "\(label): frame count")
        for (i, exp) in expected.enumerated() {
            guard i < frames.count else { break }
            harness.expectEqual(events[i].windowID, windowID,
                                "\(label): frame \(i) targets the window")
            harness.expectEqual(frames[i].windowsVk, exp.vk,
                                "\(label): frame \(i) vk")
            harness.expectEqual(frames[i].modifierBits, exp.bits,
                                "\(label): frame \(i) modifier bits")
            harness.expectEqual(frames[i].keyDown, exp.down,
                                "\(label): frame \(i) direction")
        }
    }

    /// The 4-frame Ctrl+X chord shape (Ctrl-down, key-down, key-up,
    /// Ctrl-up, with at-event-time modifier bits — the
    /// `KeyboardEventTranslator` emission order).
    private static func ctrlChord(_ keyVk: UInt32)
        -> [(vk: UInt32, bits: UInt32, down: Bool)] {
        [(WinVk.control, WinMod.control, true),
         (keyVk, WinMod.control, true),
         (keyVk, WinMod.control, false),
         (WinVk.control, 0, false)]
    }

    // MARK: Cases

    static let cases: [Harness.Case] = [
        // MARK: (a) The mapping (gate open: decision == .route)

        .case("cmdChordsTranslateToWindowsCtrlChords") {
            // The plan's normative 16-rule table (FR-08 8.2,
            // `BuiltInShortcutCatalog`): Cmd+letter → Ctrl+letter for
            // the enabled built-ins, each through the pipeline seam
            // with the active-target gate open.
            let id = WindowFixtures.a
            func translate(_ keyCode: UInt16, _ mods: UInt32) -> [InputEvent] {
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: keyCode, macFlagsRaw: mods, keyDown: true,
                    windowID: id, inputDecision: .route,
                    shortcutService: ShortcutAdaptationService())
            }
            expectChord(translate(MacKey.c, MacModifier.command), windowID: id,
                        ctrlChord(WinVk.c), "Cmd+C → Ctrl+C")
            expectChord(translate(MacKey.v, MacModifier.command), windowID: id,
                        ctrlChord(WinVk.v), "Cmd+V → Ctrl+V")
            expectChord(translate(MacKey.x, MacModifier.command), windowID: id,
                        ctrlChord(WinVk.x), "Cmd+X → Ctrl+X")
            expectChord(translate(MacKey.a, MacModifier.command), windowID: id,
                        ctrlChord(WinVk.a), "Cmd+A → Ctrl+A")
            expectChord(translate(MacKey.z, MacModifier.command), windowID: id,
                        ctrlChord(WinVk.z), "Cmd+Z → Ctrl+Z (undo)")
            expectChord(translate(MacKey.n, MacModifier.command), windowID: id,
                        ctrlChord(WinVk.n), "Cmd+N → Ctrl+N")
            expectChord(translate(MacKey.w, MacModifier.command), windowID: id,
                        ctrlChord(WinVk.w), "Cmd+W → Ctrl+W")
            expectChord(translate(MacKey.f, MacModifier.command), windowID: id,
                        ctrlChord(WinVk.f), "Cmd+F → Ctrl+F")
        },
        .case("cmdShiftZMapsToCatalogRedoTarget") {
            // The plan's normative table maps ⌘⇧Z (redo) to the
            // WINDOWS redo convention Ctrl+Y (not the generic
            // Ctrl+Shift+Z) — the reused service implements the
            // catalog (FR-08 8.2: the plan table is normative).
            let id = WindowFixtures.a
            let events = ShortcutAdaptationPipeline.inputEvents(
                forKey: MacKey.z,
                macFlagsRaw: MacModifier.command | MacModifier.shift,
                keyDown: true, windowID: id, inputDecision: .route,
                shortcutService: ShortcutAdaptationService())
            expectChord(events, windowID: id, ctrlChord(WinVk.y),
                        "Cmd+Shift+Z → Ctrl+Y (the catalog's redo target)")
        },
        .case("plainAndShiftOnlyKeysPassThroughUnchanged") {
            let svc = ShortcutAdaptationService()
            let id = WindowFixtures.a
            // Plain 'a' (no modifier): one baseline frame, vk A,
            // bits 0 — passes through, nothing translated.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.a, macFlagsRaw: 0, keyDown: true,
                    windowID: id, inputDecision: .route, shortcutService: svc),
                windowID: id, [(WinVk.a, 0, true)], "plain 'a' down")
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.a, macFlagsRaw: 0, keyDown: false,
                    windowID: id, inputDecision: .route, shortcutService: svc),
                windowID: id, [(WinVk.a, 0, false)], "plain 'a' up")
            // Shift-only 'A': no rule is Shift-alone → passthrough
            // baseline carrying the at-event-time shift bit.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.a, macFlagsRaw: MacModifier.shift,
                    keyDown: true, windowID: id, inputDecision: .route,
                    shortcutService: svc),
                windowID: id, [(WinVk.a, WinMod.shift, true)],
                "Shift+A passes through (no Shift-alone rule)")
            // The Shift key-up itself: baseline side-specific VK.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.shift, macFlagsRaw: 0, keyDown: false,
                    windowID: id, inputDecision: .route, shortcutService: svc),
                windowID: id, [(RemoteInputMapper.vkLShift, 0, false)],
                "Shift up is the baseline VK_LSHIFT event")
        },
        .case("unmatchedCombosPassThroughBaselineNothingDropped") {
            let svc = ShortcutAdaptationService()
            let id = WindowFixtures.a
            // Cmd+B: no rule (built-in or custom) → passthrough
            // baseline: ONE frame, vk B with the at-event-time Win
            // bit — untranslatable combos pass through unchanged.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.b, macFlagsRaw: MacModifier.command,
                    keyDown: true, windowID: id, inputDecision: .route,
                    shortcutService: svc),
                windowID: id, [(WinVk.b, WinMod.win, true)],
                "Cmd+B passes through (no matching rule)")
            // A rare Mac combo (Ctrl+Cmd+D): no rule → baseline with
            // the at-event-time bits (control 0x2 | win 0x8).
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.d,
                    macFlagsRaw: MacModifier.control | MacModifier.command,
                    keyDown: true, windowID: id, inputDecision: .route,
                    shortcutService: svc),
                windowID: id,
                [(WinVk.d, WinMod.control | WinMod.win, true)],
                "Ctrl+Cmd+D passes through")
            // A key with no Windows counterpart (Fn): no wire event —
            // exactly the RW-C-008 baseline (nothing invented).
            let fn = ShortcutAdaptationPipeline.inputEvents(
                forKey: MacKey.function, macFlagsRaw: 0, keyDown: true,
                windowID: id, inputDecision: .route, shortcutService: svc)
            harness.expectEqual(fn.count, 0,
                                "Fn has no wire event (baseline unchanged)")
        },
        .case("masterDisabledPassesThroughBaseline") {
            let svc = ShortcutAdaptationService(masterEnabled: false)
            let id = WindowFixtures.a
            // Master off → the service returns .passthrough for
            // everything (even a matching chord) → baseline: ONE
            // frame, vk C with the at-event-time Win bit. Nothing
            // dropped.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                    keyDown: true, windowID: id, inputDecision: .route,
                    shortcutService: svc),
                windowID: id, [(WinVk.c, WinMod.win, true)],
                "master off → baseline")
        },

        // MARK: (b) Active-target gating

        .case("translationOnlyWhileRemoteWindowIsActiveInputTarget") {
            let svc = ShortcutAdaptationService()
            let id = WindowFixtures.a
            // The key window is a remote window (decision .route):
            // translated.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                    keyDown: true, windowID: id, inputDecision: .route,
                    shortcutService: svc),
                windowID: id, ctrlChord(WinVk.c),
                "decision .route (key window is a remote window) → translated")
            // No remote window is the active input target for these
            // events (blocked by a modal / not visible — e.g. the
            // front window is not a remote window): NOT translated —
            // the baseline Win+C goes through (no dropped input).
            for decision in [RemoteInputDecision.blockedByModal,
                             RemoteInputDecision.notVisible] {
                expectChord(
                    ShortcutAdaptationPipeline.inputEvents(
                        forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                        keyDown: true, windowID: id, inputDecision: decision,
                        shortcutService: svc),
                    windowID: id, [(WinVk.c, WinMod.win, true)],
                    "decision \(decision) → no translation (baseline)")
            }
            // No plan at all (nil decision — the session is not
            // paired or nothing was announced): no translation.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                    keyDown: true, windowID: id, inputDecision: nil,
                    shortcutService: svc),
                windowID: id, [(WinVk.c, WinMod.win, true)],
                "nil decision → no translation (baseline)")
            // No service supplied: baseline.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                    keyDown: true, windowID: id, inputDecision: .route,
                    shortcutService: nil),
                windowID: id, [(WinVk.c, WinMod.win, true)],
                "no service → baseline")
            // The gated-out events did not start a chord (the
            // service was never consulted): the next .route Cmd+C
            // still translates.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                    keyDown: true, windowID: id, inputDecision: .route,
                    shortcutService: svc),
                windowID: id, ctrlChord(WinVk.c),
                "service untouched by gated-out events")
        },

        // MARK: Adapted-chord lifecycle through the pipeline seam

        .case("adaptedChordLifecycleSourceKeyUpsConsumedThenFresh") {
            let svc = ShortcutAdaptationService()
            let id = WindowFixtures.a
            // (1) Physical Cmd down (no rule on a modifier alone) →
            //     baseline Win-down, bits 0 (RW-C-008 behavior).
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.command, macFlagsRaw: 0, keyDown: true,
                    windowID: id, inputDecision: .route, shortcutService: svc),
                windowID: id, [(WinVk.leftWin, 0, true)],
                "Cmd down is its own baseline event")
            // (2) Cmd+C down → the translated 4-frame chord; the
            //     source keys (C + both Cmd variants) are tracked
            //     in-flight.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                    keyDown: true, windowID: id, inputDecision: .route,
                    shortcutService: svc),
                windowID: id, ctrlChord(WinVk.c), "Cmd+C → adapted chord")
            harness.expect(
                [MacKey.c, MacKey.command].allSatisfy {
                    svc.inFlightSourceKeys.contains($0)
                }, "the chord's source keys are tracked in-flight")
            // (3) The source key-ups (C while Cmd is still held, then
            //     Cmd): CONSUMED — nothing emitted (their Windows
            //     counterparts already went out inside the chord; no
            //     stray key-ups, FR-07).
            let cUp = ShortcutAdaptationPipeline.inputEvents(
                forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                keyDown: false, windowID: id, inputDecision: .route,
                shortcutService: svc)
            harness.expectEqual(cUp.count, 0,
                                "C up of the adapted chord is consumed")
            let cmdUp = ShortcutAdaptationPipeline.inputEvents(
                forKey: MacKey.command, macFlagsRaw: 0, keyDown: false,
                windowID: id, inputDecision: .route, shortcutService: svc)
            harness.expectEqual(cmdUp.count, 0,
                                "Cmd up is consumed (no stray Win-up)")
            // (4) The service is fresh again: plain typing resumes.
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.c, macFlagsRaw: 0, keyDown: true,
                    windowID: id, inputDecision: .route, shortcutService: svc),
                windowID: id, [(WinVk.c, 0, true)],
                "plain C after the chord completes")
        },
        .case("resetOnFocusLossClearsInFlightChord") {
            let svc = ShortcutAdaptationService()
            let id = WindowFixtures.a
            _ = ShortcutAdaptationPipeline.inputEvents(
                forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                keyDown: true, windowID: id, inputDecision: .route,
                shortcutService: svc)
            harness.expect(!svc.inFlightSourceKeys.isEmpty,
                           "the chord is in flight")
            svc.reset() // focus loss / disconnect (FR-07)
            harness.expect(svc.inFlightSourceKeys.isEmpty,
                           "reset clears the tracked key state")
            // Afterwards the pipeline is fresh: the same Cmd+C
            // translates again (a new chord).
            expectChord(
                ShortcutAdaptationPipeline.inputEvents(
                    forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                    keyDown: true, windowID: id, inputDecision: .route,
                    shortcutService: svc),
                windowID: id, ctrlChord(WinVk.c),
                "post-reset Cmd+C translates again")
        },

        // MARK: (c) Emission through the EXISTING sendInput path

        .case("adaptedSequenceEmittedAsInputEventFramesViaSendInput") {
            // The model-level pipeline, wired exactly like the
            // AppController (RW-C-008 + RW-C-009): FakeSession
            // (paired) → window_announce → relationship graph →
            // ModalWindowCoordinator plan → the inputDecision gate →
            // ShortcutAdaptationPipeline → the EXISTING
            // SignalingClient.sendInput (no duplicate send path).
            let s = FakeSession.make()
            let graph = RemoteWindowRelationshipCoordinator()
            s.client.onWindowAnnounce = { announce in
                _ = graph.upsert(announce: announce)
            }
            try s.driveToPairing()
            harness.expect(s.client.submitPairingCode(FakeSession.testCode),
                           "test pairing code must be accepted")
            try s.transport.deliver(FakeSession.pairingResult(accepted: true))
            harness.expectEqual(s.client.state, SignalingState.paired)
            // The remote window is announced → it becomes the plan's
            // key window (the active input target).
            try s.transport.deliver(Envelope(
                kind: .windowAnnounce,
                payload: .windowAnnounce(WindowFixtures.announce(
                    WindowFixtures.a, role: .main, zOrder: 0,
                    title: "Notepad"))))
            let plan = ModalWindowCoordinator(
                records: graph.allRecords,
                clientScreenSize: CGSize(width: 1512, height: 982)).plan
            harness.expectEqual(plan.keyWindowID, WindowFixtures.a,
                                "the announced remote window is the key window")
            harness.expectEqual(plan.inputDecision(for: WindowFixtures.a),
                                RemoteInputDecision.route,
                                "the key window is the active input target")

            let svc = ShortcutAdaptationService()
            // The AppController's capture + route model (the AppKit
            // view is a thin forwarder — code-reviewed): gate on
            // paired + inputDecision == .route, then emit every
            // assembled event through the existing sendInput.
            func routeCaptured(_ press: KeyPressEvent, windowID: String) {
                guard s.client.state == .paired,
                      plan.inputDecision(for: windowID) == .route else {
                    return
                }
                for ev in ShortcutAdaptationPipeline.inputEvents(
                    forKey: press.keyCode, macFlagsRaw: press.macModifiers,
                    keyDown: press.isDown, isRepeat: press.isRepeat,
                    windowID: windowID, inputDecision: .route,
                    shortcutService: svc) {
                    harness.expect(s.client.sendInput(ev),
                                   "sendInput accepts while paired")
                }
            }

            // The physical chord: Cmd down, Cmd+C down, C up, Cmd up.
            routeCaptured(KeyPressEvent.down(MacKey.command, 0),
                          windowID: WindowFixtures.a)
            routeCaptured(KeyPressEvent.down(MacKey.c, MacModifier.command),
                          windowID: WindowFixtures.a)
            routeCaptured(KeyPressEvent.up(MacKey.c, MacModifier.command),
                          windowID: WindowFixtures.a)
            routeCaptured(KeyPressEvent.up(MacKey.command, 0),
                          windowID: WindowFixtures.a)

            // The wire (fake transport): input_event key frames in
            // the translated order — the Win-down baseline event,
            // then the Ctrl+C chord (Ctrl↓, C↓, C↑, Ctrl↑); the
            // source key-ups were consumed and are NOT on the wire.
            let keyFrames: [KeyInput] = s.transport.sentEnvelopes.compactMap {
                env in
                guard env.kind == RWKind.inputEvent else { return nil }
                if case .inputEvent(let m) = env.payload,
                   case .key(let k) = m.input { return k }
                return nil
            }
            harness.expectEqual(keyFrames.count, 5,
                                "5 wire frames: Win-down + the 4-frame " +
                                "Ctrl+C chord (no stray key-ups)")
            harness.expectEqual(
                keyFrames[0],
                KeyInput(windowsVk: WinVk.leftWin, modifierBits: 0,
                         keyDown: true),
                "frame 0: the baseline Win-down")
            harness.expectEqual(
                keyFrames[1],
                KeyInput(windowsVk: WinVk.control,
                         modifierBits: WinMod.control, keyDown: true),
                "frame 1: Ctrl down (translated, not Win)")
            harness.expectEqual(
                keyFrames[2],
                KeyInput(windowsVk: WinVk.c, modifierBits: WinMod.control,
                         keyDown: true),
                "frame 2: C down with Ctrl at event time")
            harness.expectEqual(
                keyFrames[3],
                KeyInput(windowsVk: WinVk.c, modifierBits: WinMod.control,
                         keyDown: false),
                "frame 3: C up with Ctrl at event time")
            harness.expectEqual(
                keyFrames[4],
                KeyInput(windowsVk: WinVk.control, modifierBits: 0,
                         keyDown: false),
                "frame 4: Ctrl up (bits released)")
            // Every frame is an input_event targeting the SOURCE
            // window, with no request_id (input_event has no typed
            // result in schema v0.1.0) — the existing send path.
            for env in s.transport.sentEnvelopes
            where env.kind == RWKind.inputEvent {
                harness.expectEqual(env.requestID, UInt32?.none,
                                    "input_event carries no request_id")
                if case .inputEvent(let m) = env.payload {
                    harness.expectEqual(m.windowID, WindowFixtures.a,
                                        "every frame targets the " +
                                        "source window_id")
                }
            }
            // A window the plan does NOT know (no remote window is
            // the active input target for it): NOT routed by the
            // gate and NOT translated by the pipeline — the baseline
            // Win+C (no dropped input).
            let unknownFrames = ShortcutAdaptationPipeline.inputEvents(
                forKey: MacKey.c, macFlagsRaw: MacModifier.command,
                keyDown: true, windowID: WindowFixtures.unknown,
                inputDecision: plan.inputDecision(for: WindowFixtures.unknown),
                shortcutService: svc)
            expectChord(unknownFrames, windowID: WindowFixtures.unknown,
                        [(WinVk.c, WinMod.win, true)],
                        "unknown window (no active remote target) → " +
                        "baseline, not translated")
        },
    ]
}
#endif
