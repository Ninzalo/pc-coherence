import Foundation

/// Disclosure state of the **Keyboard Shortcuts** settings section
/// (HI-BOX-KEYBOARD-SHORTCUTS, issue #12).
///
/// User-reported defect: "unable to add keyboard shortcuts." The whole
/// section — including the "Add…" affordance — was hidden by default
/// behind a single toggle button (`shortcutsSection.isHidden = true` in
/// `AppController.showMainWindow`), placed below the fold of the
/// scrollable settings column with no menu-bar or other entry point and
/// no toggle-state feedback. The add-shortcut UI was therefore not
/// discoverable.
///
/// This state lives in `RemoteWindowsCore` (not the AppKit view) so the
/// discoverability contract is unit-testable in the headless,
/// Core-only test harness — the AppKit renderer itself is not
/// (Tests/RemoteWindowsAppTests depends on RemoteWindowsCore only).
/// `AppController` reads `initial.isSectionHidden` to set the section's
/// initial `NSView.isHidden`.
public enum KeyboardShortcutsSectionDisclosure: Equatable {
    /// The section is collapsed; the add affordance is not visible.
    case collapsed
    /// The section is expanded; the add affordance is present.
    case revealed

    /// The state the section starts in.
    ///
    /// HI-BOX-KEYBOARD-SHORTCUTS (issue #12) fix: the section starts
    /// REVEALED so the add-shortcut affordance is discoverable by
    /// default. Previously it was hardcoded `.collapsed`
    /// (`shortcutsSection.isHidden = true`), which hid the whole
    /// add/edit UI behind a single below-the-fold toggle and produced
    /// the user-reported "unable to add keyboard shortcuts". The
    /// toggle button still collapses/expands the section at runtime.
    public static let initial: KeyboardShortcutsSectionDisclosure = .revealed

    /// The value `NSView.isHidden` should take for the section.
    public var isSectionHidden: Bool { self == .collapsed }
}
