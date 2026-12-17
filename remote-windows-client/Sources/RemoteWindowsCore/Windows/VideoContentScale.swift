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
/// P7 (Area 8) adds CROP as an EXPLICIT, user-toggled presentation
/// mode — `aspectFill` (the centered aspect-fill crop; the macOS
/// Client's "Crop to Fill" checkbox). The remote desktop is never
/// SILENTLY cropped: aspect-fit remains the DEFAULT presentation,
/// and stretch (distort) remains intentionally not offered (the
/// remote desktop must never be warped). Crop is a CLIENT-
/// PRESENTATION-ONLY transform: it never crops host pixels and
/// never resizes the host window (the host HWND geometry stays
/// constant while crop is on).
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
    /// P7 (Area 8): the visible SOURCE sub-rectangle of the decoded
    /// frame — frame PHYSICAL pixels, BOTTOM-LEFT origin (the same y
    /// convention as `fitRect`). `nil` = the ENTIRE frame is visible
    /// (the aspect-fit letterbox — the pre-P7 presentation). Set ONLY
    /// by the centered aspect-fill crop (`aspectFill`): the frame
    /// fills the content rect and the symmetric overflow is cropped
    /// away; this rect is the CENTERED part that remains visible.
    /// Because the crop is CENTERED, the origin is the same offset
    /// measured from either edge (y-flip invariant). The render
    /// shader samples the corresponding normalized UV rectangle
    /// (`sourceUVRect(of:frameSize:)` — y-flipped for Metal texture
    /// coordinates); the input inverse mapping
    /// (`RemoteInputMapper.clientAreaPoint`) adds this origin, so a
    /// click maps to the correct VISIBLE source location in crop mode.
    public let sourceRect: CGRect?

    public init(fitRect: CGRect, scaleFactor: CGFloat,
                sourceRect: CGRect? = nil) {
        self.fitRect = fitRect
        self.scaleFactor = scaleFactor
        self.sourceRect = sourceRect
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

    /// Centered aspect-fill (CROP, P7 Area 8) of a `frameSize`
    /// (decoded frame, physical px) into a `contentSize` (window
    /// content, points): the frame is scaled by ONE uniform factor
    /// `scale = max(contentW / frameW, contentH / frameH)` so it FILLS
    /// the content rect (no letterbox bars, no distortion — both axes
    /// scale identically); the symmetric overflow is CROPPED AWAY
    /// (centered). The returned `ContentFit` carries `fitRect` = the
    /// content rect (the presentation quad fills it) and `sourceRect`
    /// = the CENTERED visible source sub-rectangle (frame physical px,
    /// bottom-left origin). When the frame's aspect ratio MATCHES the
    /// content's, fill == fit (the whole frame stays visible).
    ///
    /// CLIENT-PRESENTATION ONLY (P7 boundary): crop never crops host
    /// pixels, never resizes the host window, and touches no protocol
    /// state — the host window/HWND geometry stays constant while crop
    /// is on.
    ///
    /// Returns `nil` for a non-positive frame or content size (the
    /// same contract as `aspectFit`).
    public static func aspectFill(frameSize: CGSize,
                                  contentSize: CGSize) -> ContentFit? {
        guard frameSize.width > 0, frameSize.height > 0,
              contentSize.width > 0, contentSize.height > 0 else {
            return nil
        }
        let scale = max(contentSize.width / frameSize.width,
                        contentSize.height / frameSize.height)
        // The CENTERED visible source sub-rectangle (frame physical
        // px, bottom-left origin): the content rect shows this part of
        // the frame scaled by `scale`; the symmetric overflow is
        // cropped away. Because the sub-rect is centered, its origin
        // is the same offset measured from either edge (the input
        // inverse mapping's y-flip invariant).
        let visible = CGSize(width: contentSize.width / scale,
                             height: contentSize.height / scale)
        let sourceOrigin = CGPoint(
            x: (frameSize.width - visible.width) / 2.0,
            y: (frameSize.height - visible.height) / 2.0)
        // The presentation quad FILLS the content rect (no letterbox
        // bars — the crop happens in the sampled source sub-rect, not
        // in the quad).
        return ContentFit(fitRect: CGRect(origin: .zero, size: contentSize),
                          scaleFactor: scale,
                          sourceRect: CGRect(origin: sourceOrigin,
                                             size: visible))
    }

    /// The normalized SOURCE-texture rectangle (0...1, TOP-LEFT origin
    /// — the Metal texture/shader convention) that the presentation
    /// samples into the quad (P7 crop mode): `fit.sourceRect` (frame
    /// physical px, bottom-left origin) y-flipped into texture space.
    /// `fit.sourceRect == nil` (the aspect-fit letterbox — the pre-P7
    /// presentation) or a degenerate frame size → the FULL texture
    /// (0, 0, 1, 1): sampling stays bit-identical to the pre-P7
    /// `uv = corner` path (0 + corner*1 == corner exactly).
    public static func sourceUVRect(of fit: ContentFit,
                                    frameSize: CGSize) -> CGRect {
        guard let source = fit.sourceRect,
              frameSize.width > 0, frameSize.height > 0 else {
            return CGRect(x: 0, y: 0, width: 1, height: 1)
        }
        return CGRect(x: source.minX / frameSize.width,
                      y: 1.0 - source.maxY / frameSize.height,
                      width: source.width / frameSize.width,
                      height: source.height / frameSize.height)
    }
}
