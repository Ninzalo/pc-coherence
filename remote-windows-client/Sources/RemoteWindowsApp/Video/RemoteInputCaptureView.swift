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
        onInput?(RemoteInputMapper.inputEvent(
            windowID: windowID, mouse: kind, button: button,
            point: point, viewSize: bounds.size, wheelDelta: wheelDelta))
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

    private func emitKey(_ event: NSEvent, down: Bool) {
        guard let vk = RemoteInputMapper.windowsVk(forKeyCode: event.keyCode) else {
            return // Fn / dead keys / untranslatable: no wire event
        }
        onInput?(RemoteInputMapper.inputEvent(
            windowID: windowID,
            key: vk,
            modifierBits: RemoteInputMapper.modifierBits(
                UInt32(truncatingIfNeeded: event.modifierFlags.rawValue)),
            keyDown: down,
            isRepeat: event.isARepeat))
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
