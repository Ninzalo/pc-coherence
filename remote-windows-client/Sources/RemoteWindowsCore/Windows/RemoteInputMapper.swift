import Foundation
import CoreGraphics

/// Pure (AppKit-free) translation of a CAPTURED event description into
/// the pinned contract's `InputEvent` (task RW-C-008, role C-WINDOWS —
/// the FR-05 client half of host RW-H-018 input routing).
///
/// The AppKit capture view (`RemoteInputCaptureView`, App target) is a
/// thin forwarder: it reads the `NSEvent`'s fields (physical key code,
/// modifier flags, location, click count, scroll delta) and calls these
/// functions. The translation rules live HERE — deterministic and
/// unit-tested (headless; NSWindow/AppKit behavior is code-reviewed per
/// project convention):
///
/// - Mouse coordinates are in the window's CLIENT space (the captured
///   surface), TOP-LEFT origin, in CLIENT POINTS. The host multiplies
///   them by the window's `dpi_scale_percent` to get physical client
///   pixels (host `input_router.cpp` `mapPoint`: "The client sends
///   logical coordinates in the window's CLIENT space"). The captured
///   surface IS the NSView's bounds (points), so `clientAreaPoint`
///   only flips the y axis (AppKit bottom-left → top-left) and rounds.
///   Coordinates outside the client area are NOT clamped (a drag may
///   leave the window — the host maps them to a screen point outside
///   it and only the SendInput absolute space is clamped).
/// - Keys: the PHYSICAL macOS key code → Windows VK (FR-08 8.1: never
///   localized characters). Modifier keys map to their own
///   side-specific VK down/up events (host `input_router.hpp`: "The
///   client's own modifier keys arrive as their own vk down/up events,
///   which is what the virtual-key state on Windows is built from");
///   character/special keys go through the baseline `KeyCodeTable`.
///   `modifier_bits` is the at-event-time state (audit context — the
///   host never re-injects it).
/// - `nil` VK = no Windows counterpart (Fn, dead keys, untranslatable)
///   — the caller sends nothing for that event.
public enum RemoteInputMapper {

    // MARK: Side-specific modifier VKs (WINUSER.H)

    /// VK_LSHIFT 0xA0. Side-specific so the host's virtual-key state
    /// matches the physical key (WINUSER.H; inside the contract domain
    /// windows_vk 1...0xFF).
    public static let vkLShift: UInt32 = 0xA0
    /// VK_RSHIFT 0xA1 (WINUSER.H).
    public static let vkRShift: UInt32 = 0xA1
    /// VK_LCONTROL 0xA2 (WINUSER.H).
    public static let vkLControl: UInt32 = 0xA2
    /// VK_RCONTROL 0xA3 (WINUSER.H).
    public static let vkRControl: UInt32 = 0xA3
    /// VK_LMENU 0xA4 (WINUSER.H).
    public static let vkLMenu: UInt32 = 0xA4
    /// VK_RMENU 0xA5 (WINUSER.H).
    public static let vkRMenu: UInt32 = 0xA5

    /// Windows VK for a captured macOS key event (PHYSICAL key code,
    /// FR-08 8.1). Modifier keys map to their side-specific VKs (the
    /// host builds the Windows virtual-key state from these events);
    /// the Win key reuses `WinVk.leftWin`/`rightWin`; every other key
    /// goes through the baseline `KeyCodeTable` mapping. Returns `nil`
    /// when the key has no Windows counterpart (Fn, dead keys,
    /// untranslatable) — the caller emits no wire event for it.
    public static func windowsVk(forKeyCode keyCode: UInt16) -> UInt32? {
        switch keyCode {
        case MacKey.shift: return vkLShift
        case MacKey.rightShift: return vkRShift
        case MacKey.control: return vkLControl
        case MacKey.rightControl: return vkRControl
        case MacKey.option: return vkLMenu
        case MacKey.rightOption: return vkRMenu
        case MacKey.command: return WinVk.leftWin
        case MacKey.rightCommand: return WinVk.rightWin
        default: return KeyCodeTable.windowsVk(for: keyCode)
        }
    }

    /// At-event-time Windows modifier bits (the contract's
    /// `modifier_bits`, 0...0xF — WIN_MOD_SHIFT 0x1, WIN_MOD_CONTROL
    /// 0x2, WIN_MOD_ALT 0x4, WIN_MOD_WIN 0x8 per the `KeyInput`
    /// comment): shift→0x1, control→0x2, option→0x4, command→0x8.
    /// Takes the raw `NSEvent.ModifierFlags` bits; `MacModifier.normalize`
    /// drops the noise bits (numeric pad, function, caps lock, ...).
    public static func modifierBits(_ macFlagsRaw: UInt32) -> UInt32 {
        let flags = MacModifier.normalize(macFlagsRaw)
        var bits: UInt32 = 0
        if flags & MacModifier.shift != 0 { bits |= WinMod.shift }
        if flags & MacModifier.control != 0 { bits |= WinMod.control }
        if flags & MacModifier.option != 0 { bits |= WinMod.alt }
        if flags & MacModifier.command != 0 { bits |= WinMod.win }
        return bits
    }

    /// A captured point in the view's coordinate system (NOT flipped:
    /// bottom-left origin, points) → integer CLIENT-area coordinates
    /// with TOP-LEFT origin for the wire. Only the y axis is flipped
    /// (the view bounds ARE the captured surface); the point is
    /// rounded, and out-of-bounds values are preserved (drag may leave
    /// the window — the host does not clamp to the client area).
    public static func clientAreaPoint(_ point: CGPoint,
                                       viewSize: CGSize) -> (x: Int32, y: Int32) {
        (Int32(point.x.rounded()),
         Int32((viewSize.height - point.y).rounded()))
    }

    // MARK: InputEvent assembly

    /// Assemble the wire `InputEvent` for a captured mouse event.
    /// `point` is in the capture view's coordinates (bottom-left
    /// origin); `button`/`wheelDelta` are ignored by the host for
    /// kinds that do not use them (move/wheel carry `.unspecified` /
    /// line delta respectively).
    public static func inputEvent(windowID: String,
                                  mouse kind: RWMouseKind,
                                  button: RWMouseButton = .unspecified,
                                  point: CGPoint,
                                  viewSize: CGSize,
                                  wheelDelta: Int32 = 0) -> InputEvent {
        let p = clientAreaPoint(point, viewSize: viewSize)
        return InputEvent(windowID: windowID, input: .mouse(
            MouseInput(kind: kind, button: button, x: p.x, y: p.y,
                       wheelDelta: wheelDelta)))
    }

    /// Assemble the wire `InputEvent` for a captured key event (the
    /// caller resolved `windowsVk` via `windowsVk(forKeyCode:)` and the
    /// bits via `modifierBits(_:)`).
    public static func inputEvent(windowID: String,
                                  key windowsVk: UInt32,
                                  modifierBits: UInt32,
                                  keyDown: Bool,
                                  isRepeat: Bool = false) -> InputEvent {
        InputEvent(windowID: windowID, input: .key(
            KeyInput(windowsVk: windowsVk, modifierBits: modifierBits,
                     keyDown: keyDown, isRepeat: isRepeat)))
    }
}
