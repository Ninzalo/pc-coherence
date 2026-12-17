import Foundation

/// Per-window full-screen state (task RW-C-011, FR-04 client): a small
/// pure state machine mirroring the NSWindow full-screen lifecycle.
/// AppKit-free and unit-tested; the AppController (the video windows'
/// `NSWindowDelegate`) feeds it the delegate notifications and applies
/// the resulting command to the `NSWindow` (code-reviewed headless).
///
/// DOCUMENTED SCOPE: full-screen is PER VIDEO WINDOW — each remote
/// window toggles independently, and the video fills the screen
/// (still aspect-fit letterboxed — the `VideoContentScale` transform,
/// not a stretch). The MAIN application window (the control panel) is
/// never full-screened: it is not a presentation surface.
///
/// The machine is the toggle DECISION: `windowed` → `.enter`,
/// `fullScreen` → `.exit`, and a mid-transition state (entering /
/// exiting) REFUSES a new command (`.nil`) — the user must let the
/// transition settle. The AppKit layer applies the decision with
/// `NSWindow.toggleFullScreen(_:)` (the redesigned SDK 27.2 AppKit
/// exposes only the toggle — `enterFullScreen`/`exitFullScreen` were
/// removed), so the machine's enter/exit is the DECISION, and the
/// transition notifications below are the TRUTH: every transition
/// source (our affordance, the standard green button, Mission
/// Control) fires them, and the machine converges to the real window
/// state on each one (the transition setters are idempotent — a
/// duplicate notification is a no-op, not an error).
public final class WindowFullScreenState {

    public enum State: Equatable {
        /// The window is in its normal (windowed) mode.
        case windowed
        /// NSWindow `windowWillEnterFullScreen` fired; the transition
        /// to full-screen is in progress.
        case enteringFullScreen
        /// The window is full-screen (the video fills the screen).
        case fullScreen
        /// NSWindow `windowWillExitFullScreen` fired; the transition
        /// back to windowed is in progress.
        case exitingFullScreen
    }

    public enum ToggleCommand: Equatable {
        case enter
        case exit
    }

    public private(set) var state: State = .windowed

    public init() {}

    public var isFullScreen: Bool { state == .fullScreen }

    /// True while an enter/exit transition is in progress (a new
    /// toggle command is refused — see `toggleDecision`).
    public var isInTransition: Bool {
        state == .enteringFullScreen || state == .exitingFullScreen
    }

    /// The toggle decision for the full-screen affordance:
    /// `windowed` → `.enter`; `fullScreen` → `.exit`; in-transition →
    /// `nil` (no command — the NSWindow is already moving).
    public func toggleDecision() -> ToggleCommand? {
        switch state {
        case .windowed:
            return .enter
        case .fullScreen:
            return .exit
        case .enteringFullScreen, .exitingFullScreen:
            return nil
        }
    }

    // MARK: Delegate-fed transitions (the notifications are the truth;
    // setters are idempotent so a duplicate/out-of-band notification is
    // a no-op)

    public func willEnterFullScreen() {
        if state != .enteringFullScreen { state = .enteringFullScreen }
    }

    public func didEnterFullScreen() {
        state = .fullScreen
    }

    public func willExitFullScreen() {
        if state != .exitingFullScreen { state = .exitingFullScreen }
    }

    public func didExitFullScreen() {
        state = .windowed
    }

    /// Session teardown / window removal: a full-screen state never
    /// survives the window it describes.
    public func reset() {
        state = .windowed
        preFullScreenSnapshot = nil
    }

    // MARK: P5 (D1e) — exit-restore contract

    /// The captured pre-fullscreen snapshot (nil when nothing is
    /// pending); see `savePreFullScreen` / `takePreFullScreenRestore`.
    private var preFullScreenSnapshot: PreFullScreenSnapshot?

    /// Capture the window's CURRENT state on ENTER (the AppController
    /// calls this from `windowWillEnterFullScreen`, where the window
    /// is still windowed). FIRST-SAVE-WINS within an episode: a
    /// duplicate or out-of-band `windowWillEnterFullScreen` must NOT
    /// overwrite the pending snapshot with the transitioning
    /// frame — the restore target stays the genuine pre-fullscreen
    /// window.
    public func savePreFullScreen(_ snapshot: PreFullScreenSnapshot) {
        if preFullScreenSnapshot == nil {
            preFullScreenSnapshot = snapshot
        }
    }

    /// Consume + return the captured snapshot on EXIT (the AppController
    /// re-asserts the frame + style mask from it — making the exit
    /// DETERMINISTIC, independent of whether AppKit's own restore
    /// survived the transition). Nil when nothing was captured (the
    /// exit then falls back to AppKit's restore — the pre-P5 behavior).
    public func takePreFullScreenRestore() -> PreFullScreenSnapshot? {
        let snapshot = preFullScreenSnapshot
        preFullScreenSnapshot = nil
        return snapshot
    }

    /// The geometry-reframe guard (P5/D1e): the host-geometry reframe
    /// path (`VideoSurfaceView.update(frame:)` → `NSWindow.setFrame`)
    /// must NOT setFrame while the window is full-screen OR a
    /// transition is in progress. `frameRect(forContentRect:)` expands
    /// for the titlebar only while the window is titled, so a reframe
    /// landing on a borderless/full-screen window resets it to the
    /// bare content rect (titlebar loss + reposition) and can corrupt
    /// the exit transition. Reframe is allowed ONLY in the windowed
    /// state.
    public var allowsGeometryReframe: Bool {
        !(isFullScreen || isInTransition)
    }
}

/// The pre-fullscreen window state captured on ENTER and re-asserted on
/// EXIT (packet P5, D1e exit-restore contract). AppKit-free (raw
/// values; the App target maps them to/from `NSWindow`): the FRAME rect
/// (titlebar included, AppKit screen coordinates), the style mask's raw
/// value, and the titlebar visibility at capture time.
public struct PreFullScreenSnapshot: Equatable {
    /// The window FRAME rect (titlebar included) in AppKit screen
    /// coordinates (bottom-left origin, points).
    public let frame: CGRect
    /// `NSWindow.StyleMask.rawValue` at capture time (the window's
    /// chrome: .titled/.closable/.miniaturizable/.resizable).
    public let styleMaskRawValue: UInt
    /// Whether the titlebar was visible before entering full-screen.
    public let titlebarVisible: Bool

    public init(frame: CGRect,
                styleMaskRawValue: UInt,
                titlebarVisible: Bool) {
        self.frame = frame
        self.styleMaskRawValue = styleMaskRawValue
        self.titlebarVisible = titlebarVisible
    }
}
