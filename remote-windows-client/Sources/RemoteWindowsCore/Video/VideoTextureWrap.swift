import CoreVideo
import Metal

/// The decoder-output → MTLTexture wrap (V7, task
/// HI-BOX-NO-VIDEO-FIX-V7, role C-WINDOWS).
///
/// Extracted from `VideoSurfaceView.makeTexture` (App target) so the
/// headless test suite — which links `RemoteWindowsCore` only — can
/// exercise the EXACT production wrap path with real CVPixelBuffers.
///
/// V7 FIX (primary — the BLANK root cause): the wrap passes the
/// buffer's REAL source dimensions (`CVPixelBufferGetWidth/Height` +
/// the plane index) to `CVMetalTextureCacheCreateTextureFromImage`.
/// The pre-fix (0,0,0) — per an SDK 27.2 comment claiming "use source
/// dimensions" — FAILS with `kCVReturnPixelBufferNotMetalCompatible`
/// (-6684) on the macOS 27.2 CLT SDK for IOSurface-backed decoder
/// buffers (BOTH 420v and BGRA — reproduced on this machine + pinned
/// by `VideoPresentationSuite`), so the texture was nil and
/// `VideoSurfaceView.render` silently dropped EVERY frame — the BLANK
/// video window. `Result` carries the status + the passed dims so the
/// suite and the presentation log can see them.
public enum VideoTextureWrap {
    /// One wrap attempt's outcome.
    public struct Result {
        /// The wrapped texture (nil when the wrap failed).
        public let texture: MTLTexture?
        /// The raw `CVReturn` from
        /// `CVMetalTextureCacheCreateTextureFromImage` (the
        /// presentation path logs it — a wrap failure must never be
        /// silent again).
        public let status: CVReturn
        /// The (width, height, planeIndex) ACTUALLY passed to the wrap
        /// — the buffer's real dimensions (the suite asserts these
        /// equal the buffer's dims; the pre-fix (0,0,0) pin failed).
        public let width: Int
        public let height: Int
        public let planeIndex: Int
    }

    /// Wrap plane `planeIndex` of `pixelBuffer` into an MTLTexture of
    /// `pixelFormat` through `cache`, passing the buffer's REAL source
    /// dimensions.
    public static func wrap(_ pixelBuffer: CVPixelBuffer,
                            cache: CVMetalTextureCache,
                            pixelFormat: MTLPixelFormat = .bgra8Unorm,
                            planeIndex: Int = 0) -> Result {
        let width = CVPixelBufferGetWidth(pixelBuffer)
        let height = CVPixelBufferGetHeight(pixelBuffer)
        var texture: CVMetalTexture?
        let status = CVMetalTextureCacheCreateTextureFromImage(
            nil, cache, pixelBuffer, nil,
            pixelFormat, width, height, planeIndex, &texture)
        guard status == kCVReturnSuccess, let texture else {
            return Result(texture: nil, status: status,
                          width: width, height: height, planeIndex: planeIndex)
        }
        return Result(texture: CVMetalTextureGetTexture(texture),
                      status: status,
                      width: width, height: height, planeIndex: planeIndex)
    }
}