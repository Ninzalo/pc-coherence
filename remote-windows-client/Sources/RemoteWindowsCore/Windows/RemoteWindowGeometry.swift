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
}
