import AppKit
import RemoteWindowsCore

/// The content view of a video NSWindow (task RW-C-008, role C-WINDOWS):
/// captures mouse + keyboard events and emits ONE `InputEvent` per
/// event, targeted at THIS window's `window_id` (the `onInput` closure;
/// the AppController routes it through the presentation plan's modality
/// decision + the paired-only `SignalingClient.sendInput`).
///
/// Bounded AppKit approach (code-reviewed — headless CLT, no live
/// display, per project convention): a content-view event forwarder —
/// no NSEvent monitors, no global hooks, no custom NSWindow subclass.
/// The translation rules (coordinate flip, physical-key → Windows VK,
/// modifier bits) live in `RemoteInputMapper` (Core, unit-tested); this
/// view only READS the `NSEvent`'s fields and calls those functions.
///
/// Mapping (wire kinds the host injects, RW-H-018 — LEFT/RIGHT only,
/// MIDDLE/UNSPECIFIED rejected host-side):
/// - mouse move (incl. drag) → `move`; left/right press → `down`;
///   release → `up`; a left DOUBLE-click → `double_click` (the host
///   expands it to down-up-down-up and its expansion ends in an up, so
///   the corresponding mouseUp is NOT sent); scroll wheel → `wheel`
///   (LINES on the wire — the host sink scales by 120).
/// - key down/up → `key` with the physical-key Windows VK + the
///   at-event-time modifier bits (FR-08 8.1: physical code, never a
///   localized character). Modifier keys are their own VK down/up
///   events (the host builds the Windows virtual-key state from them).
/// - Keyboard shortcut adaptation (FR-08 8.1, task RW-C-009): BEFORE
///   the baseline mapping, the key event goes through
///   `ShortcutAdaptationPipeline.inputEvents` — while a remote window
///   is the ACTIVE input target (the plan's `inputDecision(for:)`
///   is `.route`, supplied by the AppController only while paired),
///   a matched Mac shortcut (⌘C → Ctrl+C, ...) is translated to its
///   Windows chord and the chord's ordered key frames are emitted;
///   plain keys + untranslatable combos pass through the baseline
///   unchanged (no dropped input), and no adaptation happens when
///   this window is not the active input target. Mouse events are
///   unaffected.
/// - Keys without a Windows counterpart (Fn, dead keys, untranslatable)
///   emit nothing.
///
/// Modality (Stage 3A): while this window is interaction-blocked (an
/// open Host-side modal dialog, RW-C-007), the
/// `ModalInteractionBlockerView` overlay sits on top of this view and
/// swallows every hit test — a blocked window therefore receives NO
/// events at all. (The AppController's plan-level `inputDecision` is
/// the model-level backstop: blocked ⇒ no input is ever sent.)
final class RemoteInputCaptureView: NSView {
    let windowID: String
    /// One captured event (already targeted at this window) → the
    /// AppController's input router. `nil` = capture disabled (events
    /// are dropped — set when the surface is closed).
    var onInput: ((InputEvent) -> Void)?
    /// FR-08 8.1 (task RW-C-009): the shortcut-adaptation service
    /// (RW-C-004) and the active-input-target decision supplier. Both
    /// are set by the AppController at surface creation; `nil` = no
    /// adaptation (the baseline path is unchanged). The supplier
    /// returns the plan's `inputDecision(for:)` for THIS window only
    /// while the session is paired — the SAME gate as the routing —
    /// so adaptation applies only while a remote window is the active
    /// input target (local Mac shortcuts behave normally otherwise).
    var shortcutService: ShortcutAdaptationService?
    var shortcutInputDecision: (() -> RemoteInputDecision?)?
    /// The video surface's CURRENT render geometry (issues #7/#8,
    /// HI-BOX-CLIENT-INPUT-FPS-FIX): the aspect-fit letterbox fit
    /// rect + frame size + DPI the mouse coordinates are
    /// inverse-mapped through (`RemoteInputMapper.clientAreaPoint`).
    /// Set by `VideoSurfaceView` at init; `nil` = no render state
    /// known (the mapper falls back to the full-bounds y-flip).
    var inputGeometryProvider: (() -> InputRenderGeometry)?
    /// A left double-click is emitted as ONE `double_click` whose host
    /// expansion ends in an up — the matching mouseUp is not sent.
    private var suppressNextLeftMouseUp = false
    private var trackingArea: NSTrackingArea?

    init(windowID: String) {
        self.windowID = windowID
        super.init(frame: .zero)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("not supported")
    }

    override var acceptsFirstResponder: Bool { true }

    /// A click on a NON-key video window is routed too: the Host brings
    /// the target window to the foreground on every routed event (host
    /// `InputRouter::route`), so the first click both focuses and acts.
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    /// Mouse-MOVED events need a tracking area; `.activeAlways` also
    /// delivers events while the window is not key (paired with
    /// `acceptsFirstMouse`).
    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let old = trackingArea {
            removeTrackingArea(old)
            trackingArea = nil
        }
        let area = NSTrackingArea(
            rect: bounds,
            options: [.activeAlways, .mouseMoved, .inVisibleRect],
            owner: self, userInfo: nil)
        addTrackingArea(area)
        trackingArea = area
    }

    // MARK: Mouse → InputEvent

    private func emitMouse(_ kind: RWMouseKind,
                           button: RWMouseButton,
                           _ event: NSEvent,
                           wheelDelta: Int32 = 0) {
        let point = convert(event.locationInWindow, from: nil)
        // Issues #7/#8 (HI-BOX-CLIENT-INPUT-FPS-FIX): the coordinate
        // is inverse-mapped through the render's CURRENT letterbox fit
        // rect (the surface's render state, supplied per event).
        // P3c DIAGNOSTIC: the geometry snapshot is read ONCE into a
        // local (identical to the previous inline provider call — the
        // mapper still sees exactly the same geometry) so the trace
        // can log the SAME snapshot IN USE next to the wire payload.
        let geometry = inputGeometryProvider?()
        let input = RemoteInputMapper.inputEvent(
            windowID: windowID, mouse: kind, button: button,
            point: point, viewSize: bounds.size,
            geometry: geometry, wheelDelta: wheelDelta)
        InputTrace.logMouse(windowID: windowID, kind: kind, button: button,
                            viewPoint: point, viewSize: bounds.size,
                            geometry: geometry, input: input)
        onInput?(input)
    }

    override func mouseMoved(with event: NSEvent) {
        emitMouse(.move, button: .unspecified, event)
    }

    override func mouseDragged(with event: NSEvent) {
        // A drag is a move (the host tracks the pressed button from the
        // `down` event; move events do not change button state).
        emitMouse(.move, button: .unspecified, event)
    }

    override func mouseDown(with event: NSEvent) {
        if event.clickCount >= 2 {
            // A left double-click: ONE double_click event (the host
            // expands it to down-up-down-up); its mouseUp is suppressed
            // (the expansion already ends in an up).
            emitMouse(.doubleClick, button: .left, event)
            suppressNextLeftMouseUp = true
        } else {
            emitMouse(.down, button: .left, event)
        }
    }

    override func mouseUp(with event: NSEvent) {
        if suppressNextLeftMouseUp {
            suppressNextLeftMouseUp = false
            return
        }
        emitMouse(.up, button: .left, event)
    }

    override func rightMouseDown(with event: NSEvent) {
        emitMouse(.down, button: .right, event)
    }

    override func rightMouseUp(with event: NSEvent) {
        emitMouse(.up, button: .right, event)
    }

    /// Wheel: LINES on the wire (the host sink scales by 120). A coarse
    /// wheel reports lines directly; a trackpad's precise deltas are in
    /// points (10 points ≈ one line).
    override func scrollWheel(with event: NSEvent) {
        let lines: Double = event.hasPreciseScrollingDeltas
            ? event.scrollingDeltaY / 10.0
            : event.scrollingDeltaY
        emitMouse(.wheel, button: .unspecified, event,
                  wheelDelta: Int32(lines.rounded()))
    }

    // MARK: Keyboard → InputEvent (physical key codes only, FR-08 8.1)

    /// Assemble the wire `InputEvent`(s) for one captured key event
    /// through the FR-08 8.1 pipeline seam (task RW-C-009): shortcut
    /// adaptation (gated on the plan's decision for THIS window) at
    /// the assembly point, falling back to the unchanged baseline
    /// kVK→WinVK mapping. The view only READS the `NSEvent` fields;
    /// all translation rules live in Core (unit-tested).
    private func emitKey(_ event: NSEvent, down: Bool) {
        for ev in ShortcutAdaptationPipeline.inputEvents(
            forKey: event.keyCode,
            macFlagsRaw: UInt32(truncatingIfNeeded: event.modifierFlags.rawValue),
            keyDown: down,
            isRepeat: event.isARepeat,
            windowID: windowID,
            inputDecision: shortcutInputDecision?(),
            shortcutService: shortcutService) {
            onInput?(ev)
        }
    }

    override func keyDown(with event: NSEvent) {
        emitKey(event, down: true)
    }

    override func keyUp(with event: NSEvent) {
        // Key-UPs matter too: the host tracks the pressed keys and a
        // missing up would leave the remote key logically pressed.
        emitKey(event, down: false)
    }
}
