import Foundation

/// One remote window's target frame on the CLIENT (task RW-C-007,
/// role C-WINDOWS): AppKit screen-space origin (points, bottom-left
/// origin) + content size (points, DPI-adjusted). Pure value — the
/// mapping from the Host's wire geometry is fully unit-testable, the
/// NSWindow application is the thin code-reviewed layer in the App
/// target.
///
/// Coordinate contract (host → client):
/// - The wire carries the window's CLIENT-AREA geometry in PHYSICAL
///   pixels, top-left origin, relative to the top-left of the Host's
///   primary display (`x`/`y`/`width_px`/`height_px` +
///   `dpi_scale_percent`, PROTOCOL v0.1.0 `window_announce`).
/// - Logical size = physical / (dpi_scale_percent / 100): a 1920×1080
///   window at 150% DPI presents as 1280×720 pt.
/// - Screen mapping: the client anchors the window at the same distance
///   from the top-left corner of ITS primary screen as on the Host
///   (AppKit's y axis is flipped: `origin.y = screenHeight - hostY -
///   height`). No cross-display mapping is attempted (the v0.1.0 wire
///   carries no host-display enumeration) — a window whose Host
///   position exceeds the client screen may land partially off-screen;
///   that is the honest mapping, not an invented layout.
public struct RemoteWindowGeometry: Equatable {
    /// AppKit screen-space origin (bottom-left origin, points).
    public let origin: CGPoint
    /// Content size in points (DPI-adjusted).
    public let size: CGSize

    public init(origin: CGPoint, size: CGSize) {
        self.origin = origin
        self.size = size
    }

    /// Convert the record's (DPI-aware) Host geometry to client screen
    /// points. `clientScreenSize` is the client's primary-screen frame
    /// size in points (`.zero` when no screen is available — then the
    /// window is anchored at the screen origin with its logical size).
    public static func fromRecord(_ record: RemoteWindowRecord,
                                  clientScreenSize: CGSize) -> RemoteWindowGeometry {
        let scale = CGFloat(record.dpiScalePercent == 0 ? 100 : record.dpiScalePercent) / 100.0
        let width = CGFloat(record.widthPx) / scale
        let height = CGFloat(record.heightPx) / scale
        let hostX = CGFloat(record.x) / scale
        let hostY = CGFloat(record.y) / scale
        guard clientScreenSize.height > 0 else {
            return RemoteWindowGeometry(origin: .zero,
                                        size: CGSize(width: width, height: height))
        }
        let origin = CGPoint(x: hostX, y: clientScreenSize.height - hostY - height)
        return RemoteWindowGeometry(origin: origin,
                                    size: CGSize(width: width, height: height))
    }

    /// The INVERSE of `fromRecord`'s size mapping (task RW-C-011,
    /// FR-04 client — synchronized resize): a requested CLIENT content
    /// size in POINTS → the requested REMOTE client-area size in
    /// PHYSICAL PIXELS, at the window's own DPI scale (the same scale
    /// `fromRecord` divides by: `physical = points × dpi/100`, rounded
    /// to whole pixels, floored at 1). This is the DPI-aware conversion
    /// the `resize_request`'s `clientWidthPx` / `clientHeightPx` need
    /// (the host treats them as the remote window's client-area size in
    /// physical pixels, RW-H-020).
    ///
    /// Returns `nil` for a non-positive client size or an out-of-wire-
    /// bounds DPI scale (the host would reject the request anyway —
    /// the honest failure is surfaced, not a clipped value).
    public static func remotePixelSize(forClientSize clientSize: CGSize,
                                       record: RemoteWindowRecord)
        -> (widthPx: UInt32, heightPx: UInt32)? {
        guard clientSize.width > 0, clientSize.height > 0 else { return nil }
        // Mirror `fromRecord`: a 0 (absent) scale means 100 percent.
        let percent = record.dpiScalePercent == 0 ? 100 : record.dpiScalePercent
        guard percent >= 1, percent <= 1000 else { return nil }
        let scale = CGFloat(percent) / 100.0
        let width = max(1, Int((clientSize.width * scale).rounded()))
        let height = max(1, Int((clientSize.height * scale).rounded()))
        guard width < Int(UInt32.max), height < Int(UInt32.max) else { return nil }
        return (UInt32(width), UInt32(height))
    }
}
