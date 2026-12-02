import Foundation

/// Video presentation fit mode (task RW-C-011, FR-04 client — the
/// DOCUMENTED choice): **ASPECT-FIT LETTERBOX**.
///
/// The decoded frame is scaled by ONE uniform factor
/// `scale = min(contentW / frameW, contentH / frameH)` and centered in
/// the window's content rect; the leftover area (letterbox bars) is
/// cleared to black. This is the standard video fit mode:
/// - NO DISTORTION: width and height scale by the same factor, so the
///   frame's aspect ratio is preserved exactly;
/// - NO CROPPING: the whole frame is always visible;
/// - up- and down-scaling are both supported (the factor is not capped
///   at 1 — a small remote window in a large client window is scaled
///   up, still undistorted).
/// Aspect-fill (crop) and stretch (distort) are intentionally not
/// offered: the remote desktop must never be silently cropped or
/// warped.
///
/// The transform is a PURE function of (decoded frame size, window
/// content size). The SAME function fits a freshly decoded frame AND
/// the LAST decoded frame during a resize transition (stale-frame
/// scaling, FR-04): a resize only changes the content size, and the
/// stale frame re-fits to the new size with the same undistorted
/// transform — it is never dropped, blacked out, or stretched.
///
/// AppKit-free and unit-tested (`WindowResizeSuite`); the NSWindow /
/// CAMetalLayer application is the thin code-reviewed layer in the App
/// target (`VideoSurfaceView`).
public struct ContentFit: Equatable {
    /// Where the frame is drawn, in content coordinates (AppKit points,
    /// bottom-left origin — the same coordinate system the App target
    /// uses for the window's content view).
    public let fitRect: CGRect
    /// The uniform scale factor applied to the decoded frame. Aspect
    /// preservation is the invariant
    /// `fitRect.size.width / frameSize.width ==
    ///  fitRect.size.height / frameSize.height` (== `scaleFactor`).
    public let scaleFactor: CGFloat

    public init(fitRect: CGRect, scaleFactor: CGFloat) {
        self.fitRect = fitRect
        self.scaleFactor = scaleFactor
    }

    /// The size (points) at which the frame is drawn.
    public var fittedSize: CGSize { fitRect.size }
}

/// The pure video-content fit transforms (FR-04 client).
public enum VideoContentScale {

    /// Aspect-fit (letterbox) of a `frameSize` (decoded frame, physical
    /// pixels) into a `contentSize` (window content, points).
    ///
    /// Returns `nil` for a non-positive frame or content size — a
    /// zero-sized target is not a valid presentation, and the caller
    /// keeps its last known fit (or shows the black cleared drawable)
    /// rather than an invalid transform.
    public static func aspectFit(frameSize: CGSize,
                                 contentSize: CGSize) -> ContentFit? {
        guard frameSize.width > 0, frameSize.height > 0,
              contentSize.width > 0, contentSize.height > 0 else {
            return nil
        }
        let scale = min(contentSize.width / frameSize.width,
                        contentSize.height / frameSize.height)
        let fitted = CGSize(width: frameSize.width * scale,
                            height: frameSize.height * scale)
        let origin = CGPoint(x: (contentSize.width - fitted.width) / 2.0,
                             y: (contentSize.height - fitted.height) / 2.0)
        return ContentFit(fitRect: CGRect(origin: origin, size: fitted),
                          scaleFactor: scale)
    }
}
