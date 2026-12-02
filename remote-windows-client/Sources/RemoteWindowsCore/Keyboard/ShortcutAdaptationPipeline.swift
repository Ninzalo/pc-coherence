import Foundation

/// FR-08 8.1 input-pipeline integration (task RW-C-009, role C-INPUT):
/// applies the `ShortcutAdaptationService` (the RW-C-004 seam) at the
/// `InputEvent`-assembly point of the RW-C-008 input pipeline
/// (capture view → mapper → `SignalingClient.sendInput`).
///
/// Pure and unit-tested (AppKit-free); the AppKit capture view
/// (`RemoteInputCaptureView`) is a thin forwarder: it supplies the
/// `NSEvent` fields (physical key code, modifier flags, down/repeat)
/// plus the plan's decision, and emits whatever this function returns
/// through the EXISTING `onInput` → `routeInput` → `sendInput` path
/// (no duplicate send path).
///
/// Behavior (deterministic):
///
/// - WHILE a remote window is the ACTIVE input target
///   (`inputDecision == .route` — the same gate the AppController's
///   routing applies; the AppController supplies the decision only
///   while the session is paired, so the service sees exactly the
///   events that reach the remote app):
///   - `.adapted` → the matched Mac shortcut's ordered Windows chord
///     (modifier-downs Shift/Ctrl/Alt/Win, key-down, key-up,
///     modifier-ups in reverse — `KeyboardEventTranslator`) is
///     returned IN ORDER as key `InputEvent`s, each ready to be
///     emitted as an `input_event` key frame; nothing else is
///     emitted for the source event;
///   - `.passthrough` → the baseline below (no rule matched, master
///     off, rule disabled, or an ordinary key);
///   - `.consumed` → NOTHING: the key belongs to an in-flight adapted
///     chord whose target-side events already went out inside the
///     `.adapted` sequence (no stray Windows key-ups, FR-07
///     input-state hygiene; nothing is dropped).
/// - When NO remote window is the active input target (decision is
///   not `.route`, or there is no decision at all — the front window
///   is not a remote window / the user is in a local macOS app), or
///   no service is supplied: the UNCHANGED RW-C-008 baseline applies
///   — kVK_* → Windows VK + at-event-time WIN_MOD bits. Plain keys
///   (no modifier or only Shift) and every unmatched/untranslatable
///   combo pass through unchanged; Mac shortcuts behave normally
///   locally. Nothing is ever dropped.
/// - Keys without a Windows counterpart (Fn, dead keys) return `[]`
///   — exactly what the RW-C-008 baseline emitted (no wire event,
///   nothing invented).
///
/// Mouse events are unaffected (they use the mapper's
/// `inputEvent(mouse:...)` assembly paths).
public enum ShortcutAdaptationPipeline {

    /// The wire `InputEvent`s for one captured KEY event — zero or
    /// more (a matched shortcut expands to its ordered chord). See the
    /// type documentation for the gate and pass-through rules.
    public static func inputEvents(
        forKey keyCode: UInt16,
        macFlagsRaw: UInt32,
        keyDown: Bool,
        isRepeat: Bool = false,
        windowID: String,
        inputDecision: RemoteInputDecision?,
        shortcutService: ShortcutAdaptationService?) -> [InputEvent] {

        // FR-08 8.1 gate: adaptation applies ONLY while a remote
        // window is the active input target (the plan's decision is
        // `.route`).
        if let service = shortcutService, inputDecision == .route {
            let press = KeyPressEvent(keyCode: keyCode,
                                      macModifiers: macFlagsRaw,
                                      isDown: keyDown, isRepeat: isRepeat)
            switch service.translate(press) {
            case .adapted(let frames):
                // The translated chord, in order, as input_event key
                // frames (the existing sendInput path carries each
                // one — no duplicate send path).
                return frames.map {
                    RemoteInputMapper.inputEvent(
                        windowID: windowID, key: $0.windowsVk,
                        modifierBits: $0.modifierBits,
                        keyDown: $0.keyDown, isRepeat: $0.isRepeat)
                }
            case .passthrough:
                break // baseline below — nothing is dropped
            case .consumed:
                return [] // in-flight chord key: its Windows
                           // counterpart already went out
            }
        }

        // Baseline (RW-C-008, unchanged): kVK → Windows VK +
        // at-event-time WIN_MOD bits; a key without a Windows
        // counterpart emits nothing.
        guard let vk = RemoteInputMapper.windowsVk(forKeyCode: keyCode) else {
            return []
        }
        return [RemoteInputMapper.inputEvent(
            windowID: windowID, key: vk,
            modifierBits: RemoteInputMapper.modifierBits(macFlagsRaw),
            keyDown: keyDown, isRepeat: isRepeat)]
    }
}
