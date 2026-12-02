import Foundation

/// One window's presentation decision (task RW-C-007, role C-WINDOWS):
/// the model-level answer to "what must the NSWindow layer do to this
/// window?" — computed by `ModalWindowCoordinator` from the
/// relationship graph. Pure and headless (fully unit-tested); the
/// AppKit mapping in the App target is the code-reviewed application of
/// the plan (project convention: NSWindow behavior is code-reviewed,
/// no live display in this CLT-only environment).
public struct RemoteWindowPresentationPlan: Equatable {
    public struct WindowEntry: Equatable {
        public let windowID: String
        /// 0 = topmost of the presented client windows. The host's
        /// z-order rank 0 = frontmost; ties are broken by `windowID`.
        public let zIndex: Int
        /// The NSWindow must be visible: the host `visible` flag AND
        /// the state is neither `hidden` nor `minimized` (both hide the
        /// local window — Stage 3A "minimized/hidden → NSWindow hidden").
        public let isVisible: Bool
        /// This window must be the key window. At most ONE entry in a
        /// plan is `true` (the plan's `keyWindowID`).
        public let isActive: Bool
        /// Interaction with this window is blocked by an open
        /// Host-side modal dialog (parent-group modality). The AppKit
        /// layer maps this to a hit-test-swallowing overlay over the
        /// window's content view.
        public let isInteractionBlocked: Bool
        /// Target frame (DPI-aware, client screen points).
        public let geometry: RemoteWindowGeometry
    }

    /// Entries topmost-first (`zIndex` ascending).
    public let entries: [WindowEntry]
    /// The window that should be key (`nil` = nothing visible at all).
    public let keyWindowID: String?

    public init(entries: [WindowEntry], keyWindowID: String?) {
        self.entries = entries
        self.keyWindowID = keyWindowID
    }

    public func entry(for windowID: String) -> WindowEntry? {
        entries.first { $0.windowID == windowID }
    }

    /// Every window the plan blocks for interaction (modal parents).
    public var blockedWindowIDs: Set<String> {
        Set(entries.filter { $0.isInteractionBlocked }.map { $0.windowID })
    }

    /// Visible windows, topmost-first.
    public var visibleEntries: [WindowEntry] {
        entries.filter { $0.isVisible }
    }

    /// The input-routing decision for one window (task RW-C-008,
    /// FR-05 client half): route only from a visible, unblocked
    /// window — a blocked (modal-parent) or non-visible window emits
    /// NO input, and the plan's key window (frontmost modal →
    /// frontmost active → frontmost visible) always routes.
    public func inputDecision(for windowID: String) -> RemoteInputDecision {
        guard let entry = entry(for: windowID) else { return .notVisible }
        if !entry.isVisible { return .notVisible }
        if entry.isInteractionBlocked { return .blockedByModal }
        return .route
    }
}

/// Whether events captured on a client video NSWindow may be routed to
/// the Host (task RW-C-008, FR-05 client half — the modality contract):
/// - `.route`: the window is visible and not interaction-blocked. This
///   includes the plan's key window (the frontmost modal dialog while
///   modal — the user can type into the dialog, not the blocked parent
///   behind it). A visible, unblocked, NON-key window routes as well:
///   the Host brings the target window to the foreground on every
///   routed event (host `InputRouter::route`), and re-announces the
///   resulting z-order/active change, which the client then re-plans.
/// - `.blockedByModal`: an open Host-side modal dialog blocks the
///   window. The AppKit layer already swallows the window's hits
///   (`ModalInteractionBlockerView`, RW-C-007); this is the model-level
///   backstop — a blocked window NEVER emits input.
/// - `.notVisible`: hidden/minimized/`visible=false` (the window has
///   its NSWindow ordered out — no live surface can capture events) or
///   unknown to the plan (honest drop — the Host only routes events
///   for announced windows anyway).
public enum RemoteInputDecision: Equatable {
    case route
    case blockedByModal
    case notVisible
}

/// The plan's C-WINDOWS `ModalWindowCoordinator` (Stage 3A, client
/// half): given the relationship graph, compute for EVERY window
/// (a) its z-order (host rank 0 = frontmost → client index 0 = top),
/// (b) visibility from the host `visible` flag + state,
/// (c) which windows are blocked by an open Host-side modal dialog,
/// and (d) the single key window.
///
/// Modality rules (mirroring Win32 owner/modality as the Host reports
/// it — `modal=true` covers both WindowModal and AppModal, the Host's
/// documented serialization):
/// - A modal window M blocks its WINDOW GROUP — the connected component
///   through the parent/owner edges (edges to unannounced windows are
///   not traversable; they have no local window to block) — EXCEPT M
///   itself and M's own descendants (a dialog may present its own child
///   dialogs; nested confirmations stay interactive, Stage 3A).
/// - A modal window with NO resolvable parent/owner (an unattached
///   app-modal dialog, or one whose parent is not streamed) blocks
///   EVERY other client window: it is front and nothing behind it may
///   be interactive (the Host-side app is modal, and the client has no
///   finer information).
/// - Key window precedence: the FRONTMOST modal (the dialog is the
///   key/front window while modal) → the frontmost host-ACTIVE window
///   (`window_update.active`) → the frontmost visible window.
public struct ModalWindowCoordinator {
    public let plan: RemoteWindowPresentationPlan

    public init(records: [RemoteWindowRecord], clientScreenSize: CGSize) {
        plan = Self.makePlan(records: records, clientScreenSize: clientScreenSize)
    }

    // MARK: Computation

    private static func makePlan(records: [RemoteWindowRecord],
                                 clientScreenSize: CGSize)
        -> RemoteWindowPresentationPlan {
        let byID = Dictionary(uniqueKeysWithValues: records.map { ($0.windowID, $0) })
        // Deterministic order: host z-rank ascending (0 = frontmost),
        // ties by windowID. `first` below always means "frontmost".
        let ordered = records.sorted {
            $0.zOrder != $1.zOrder ? $0.zOrder < $1.zOrder
                                   : $0.windowID < $1.windowID
        }

        func isVisible(_ r: RemoteWindowRecord) -> Bool {
            r.visible && r.state != .hidden && r.state != .minimized
        }

        /// Windows whose parent/owner chain reaches `start` (through
        /// known edges only).
        func descendants(of start: String) -> Set<String> {
            var found: Set<String> = []
            var stack = ordered
                .filter { $0.parentWindowID == start || $0.ownerWindowID == start }
                .map { $0.windowID }
            while let id = stack.popLast() {
                guard found.insert(id).inserted else { continue }
                for r in ordered
                where (r.parentWindowID == id || r.ownerWindowID == id)
                    && !found.contains(r.windowID) {
                    stack.append(r.windowID)
                }
            }
            return found
        }

        /// Connected component through parent/owner edges (both
        /// directions; edges to unannounced windows are not traversed).
        func component(of start: String) -> Set<String> {
            var group: Set<String> = [start]
            var changed = true
            while changed {
                changed = false
                for r in records {
                    if group.contains(r.windowID) {
                        // Grow upward: r's known parent/owner joins.
                        for up in [r.parentWindowID, r.ownerWindowID]
                        where up != nil && byID[up!] != nil && !group.contains(up!) {
                            group.insert(up!)
                            changed = true
                        }
                    } else if let p = r.parentWindowID, group.contains(p) {
                        group.insert(r.windowID)
                        changed = true
                    } else if let o = r.ownerWindowID, group.contains(o) {
                        group.insert(r.windowID)
                        changed = true
                    }
                }
            }
            return group
        }

        // Blocked set: the union over every modal window M of
        // group(M) − {M} − descendants(M); an unattached modal blocks
        // everything else.
        var blocked: Set<String> = []
        for m in records where m.modal {
            let desc = descendants(of: m.windowID)
            let hasUpwardEdge = (m.parentWindowID.map { byID[$0] != nil } ?? false)
                || (m.ownerWindowID.map { byID[$0] != nil } ?? false)
            let group: Set<String>
            if hasUpwardEdge {
                group = component(of: m.windowID)
            } else {
                group = Set(records.map { $0.windowID })
            }
            blocked.formUnion(group.subtracting([m.windowID]).subtracting(desc))
        }

        // Key window: frontmost modal → frontmost active → frontmost
        // visible → none.
        let keyWindowID: String?
        if let topModal = ordered.first(where: { $0.modal && isVisible($0) }) {
            keyWindowID = topModal.windowID
        } else if let active = ordered.first(where: { $0.active && isVisible($0) }) {
            keyWindowID = active.windowID
        } else if let frontmost = ordered.first(where: { isVisible($0) }) {
            keyWindowID = frontmost.windowID
        } else {
            keyWindowID = nil
        }

        let entries = ordered.enumerated().map { (index, r) in
            RemoteWindowPresentationPlan.WindowEntry(
                windowID: r.windowID,
                zIndex: index,
                isVisible: isVisible(r),
                isActive: r.windowID == keyWindowID,
                isInteractionBlocked: blocked.contains(r.windowID),
                geometry: RemoteWindowGeometry.fromRecord(r,
                                                          clientScreenSize: clientScreenSize))
        }
        return RemoteWindowPresentationPlan(entries: entries,
                                            keyWindowID: keyWindowID)
    }
}
