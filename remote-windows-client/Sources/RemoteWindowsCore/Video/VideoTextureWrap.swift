import CoreVideo
import Metal

/// The decoder-output → MTLTexture wrap (V7, task
/// HI-BOX-NO-VIDEO-FIX-V7, role C-WINDOWS).
///
/// Extracted from `VideoSurfaceView.makeTexture` (App target) so the
/// headless test suite — which links `RemoteWindowsCore` only — can
/// exercise the EXACT production wrap path with real CVPixelBuffers.
///
/// V7 NOTE (this extraction PRESERVES the pre-fix behavior ON
/// PURPOSE — the RED test pins it first): the wrap passes
/// (width, height, planeIndex) = (0,0,0), per an SDK 27.2 comment that
/// claimed this means "use source dimensions". On the macOS 27.2 CLT
/// SDK that call FAILS with `kCVReturnPixelBufferNotMetalCompatible`
/// (-6684) for IOSurface-backed decoder buffers (BOTH 420v and BGRA —
/// reproduced on this machine), so the texture is nil and
/// `VideoSurfaceView.render` silently drops EVERY frame — the BLANK
/// video window. The dims fix (real `CVPixelBufferGetWidth/Height`)
/// lands with the V7 fix commit. `Result` carries the status + the
/// passed dims so the suite and the presentation log can see them.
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
        /// (pre-fix: (0,0,0) — the V7 bug; post-fix: the buffer's real
        /// dimensions).
        public let width: Int
        public let height: Int
        public let planeIndex: Int
    }

    /// Wrap plane `planeIndex` of `pixelBuffer` into an MTLTexture of
    /// `pixelFormat` through `cache`.
    public static func wrap(_ pixelBuffer: CVPixelBuffer,
                            cache: CVMetalTextureCache,
                            pixelFormat: MTLPixelFormat = .bgra8Unorm,
                            planeIndex: Int = 0) -> Result {
        var texture: CVMetalTexture?
        let status = CVMetalTextureCacheCreateTextureFromImage(
            nil, cache, pixelBuffer, nil,
            pixelFormat, 0, 0, planeIndex, &texture)
        guard status == kCVReturnSuccess, let texture else {
            return Result(texture: nil, status: status,
                          width: 0, height: 0, planeIndex: planeIndex)
        }
        return Result(texture: CVMetalTextureGetTexture(texture),
                      status: status,
                      width: 0, height: 0, planeIndex: planeIndex)
    }
}