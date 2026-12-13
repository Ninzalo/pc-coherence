import Foundation

/// One remote window's presentation state on the client (task RW-C-007,
/// role C-WINDOWS): the per-window relationship record. Populated from
/// `window_announce` (upsert) and refined by `window_update` fields.
///
/// The fields mirror the wire's `WindowAnnounce` 1:1 plus `active` —
/// the wire's `window_update` carries the host focus flag but
/// `window_announce` does not (the Host's documented update-as-re-
/// announce workaround cannot express it), so the record defaults it to
/// `false` and only `window_update.active` sets it.
public struct RemoteWindowRecord: Equatable {
    public var windowID: String
    public var applicationSessionID: String
    /// REMOTE `window_id`s (the Host resolves native HWNDs before
    /// sending; RW-H-017) — never native identifiers.
    public var parentWindowID: String?
    public var ownerWindowID: String?
    public var role: RWWindowRole
    /// Host-side modality: `WindowModal` and `AppModal` both serialize
    /// as `modal=true` (the host's documented mapping; the finer state
    /// is host-internal).
    public var modal: Bool
    public var visible: Bool
    /// Host z-order rank: **0 = frontmost** (the host enumerates visible
    /// top-level windows top-to-bottom), larger = further back. An
    /// invisible window may carry `-1` (the host's `ZOrderRank`).
    public var zOrder: Int32
    /// Host data (rendered as-is; never localized).
    public var title: String
    /// Host CLIENT-AREA geometry in PHYSICAL pixels, top-left origin,
    /// relative to the top-left of the Host's primary display.
    public var x: Int32
    public var y: Int32
    public var widthPx: UInt32
    public var heightPx: UInt32
    /// Host per-window DPI scale (25...400 percent per the wire bounds).
    public var dpiScalePercent: UInt32
    public var state: RWWindowState
    /// Host foreground-window flag (`window_update.active` only).
    public var active: Bool

    public init(announce: WindowAnnounce) {
        self.windowID = announce.windowID
        self.applicationSessionID = announce.applicationSessionID
        self.parentWindowID = announce.parentWindowID
        self.ownerWindowID = announce.ownerWindowID
        self.role = announce.role
        self.modal = announce.modal
        self.visible = announce.visible
        self.zOrder = announce.zOrder
        self.title = announce.title
        self.x = announce.x
        self.y = announce.y
        self.widthPx = announce.widthPx
        self.heightPx = announce.heightPx
        self.dpiScalePercent = announce.dpiScalePercent
        self.state = announce.state
        self.active = false
    }

    /// Apply the fields PRESENT in `update` (nil = unchanged). The wire
    /// `window_update` is partial by design (v0.1.0).
    public mutating func apply(_ update: WindowUpdate) {
        if let title = update.title { self.title = title }
        if let x = update.x { self.x = x }
        if let y = update.y { self.y = y }
        if let widthPx = update.widthPx { self.widthPx = widthPx }
        if let heightPx = update.heightPx { self.heightPx = heightPx }
        if let state = update.state { self.state = state }
        if let modal = update.modal { self.modal = modal }
        if let visible = update.visible { self.visible = visible }
        if let active = update.active { self.active = active }
        if let dpiScalePercent = update.dpiScalePercent {
            self.dpiScalePercent = dpiScalePercent
        }
    }

    /// True when the Host's capture surface changes between two records:
    /// width/height/DPI scale — mirroring the Host's `geometryChanged`
    /// (capture_session_manager.hpp: "size or dpi scale — position is
    /// not part of the capture surface"). On such a change the Host
    /// recreates its capture/encoder session and emits a new in-band
    /// keyframe (§9.5) — but the Host's per-connection
    /// `packet_counter` does NOT reset on an in-connection geometry
    /// recreate (PROTOCOL §9.4/§9.5 tie the counter reset to
    /// (re)connection only). The client uses this to decide whether a
    /// re-announce must refresh the decode pipeline; the stream-cipher
    /// re-registration is a counter-preserving idempotent upsert
    /// (`MediaStreamState.register`, FIX-MEDIA-COUNTER-DESYNC), so a
    /// surface change never desyncs the GCM nonce. A position-only or
    /// metadata re-announce keeps the Host stream running and touches
    /// neither.
    public func captureSurfaceChanged(from previous: RemoteWindowRecord) -> Bool {
        widthPx != previous.widthPx
            || heightPx != previous.heightPx
            || dpiScalePercent != previous.dpiScalePercent
    }
}

/// Per-window relationship graph (the plan's C-WINDOWS
/// `RemoteWindowRelationshipCoordinator`): the client-side store of
/// {parent, owner, role, modality, z-order, state, title, geometry} per
/// streamed `window_id`.
///
/// Wire mapping:
/// - `window_announce` → `upsert` (idempotent by `window_id` — the
///   Host sends updates as a RE-SENT `window_announce`, the documented
///   workaround for the wire `window_update` gap; a re-announce of a
///   known window replaces the record in place, never duplicates it).
/// - `window_update` → `apply` (partial field update; unknown windows
///   are an honest no-op — the Host only updates announced windows).
/// - `window_remove` → `remove` (idempotent).
///
/// Single-threaded by contract: mutate and read on the main thread
/// (the AppController hops the signaling callbacks there, like all its
/// state).
public final class RemoteWindowRelationshipCoordinator {
    private var records: [String: RemoteWindowRecord] = [:]

    public init() {}

    /// Number of tracked (announced, not yet removed) windows.
    public var windowCount: Int { records.count }

    public func record(for windowID: String) -> RemoteWindowRecord? {
        records[windowID]
    }

    /// All records in deterministic order: host z-order rank ascending
    /// (0 = frontmost first), ties broken by `windowID`.
    public var allRecords: [RemoteWindowRecord] {
        records.values.sorted {
            $0.zOrder != $1.zOrder ? $0.zOrder < $1.zOrder
                                   : $0.windowID < $1.windowID
        }
    }

    /// Idempotent upsert by `window_id`: inserts a new record or
    /// replaces the existing one in place. Returns `true` when the
    /// window is new, `false` when an existing record was replaced.
    @discardableResult
    public func upsert(_ record: RemoteWindowRecord) -> Bool {
        let isNew = records[record.windowID] == nil
        records[record.windowID] = record
        return isNew
    }

    /// Convenience upsert straight from a wire announce.
    @discardableResult
    public func upsert(announce: WindowAnnounce) -> Bool {
        upsert(RemoteWindowRecord(announce: announce))
    }

    /// Apply a partial `window_update` to a KNOWN window. Returns
    /// `false` (no change) when the window was never announced.
    @discardableResult
    public func apply(_ update: WindowUpdate) -> Bool {
        guard var record = records[update.windowID] else { return false }
        record.apply(update)
        records[update.windowID] = record
        return true
    }

    /// Erase a window (`window_remove`). Idempotent; returns the
    /// removed record, if any.
    public func remove(windowID: String) -> RemoteWindowRecord? {
        records.removeValue(forKey: windowID)
    }

    /// Drop the entire graph (disconnect / re-pairing).
    public func reset() {
        records.removeAll()
    }
}
