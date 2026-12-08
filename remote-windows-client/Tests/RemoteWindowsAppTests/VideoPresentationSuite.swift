// DEBUG-ONLY (task HI-BOX-NO-VIDEO-FIX-V7, role C-WINDOWS): this suite
// belongs to the dev-only assertion-harness runner (it uses the
// runner's `harness` global + `Harness.Case`, both compiled out of
// release — see main.swift), so it is excluded from release builds;
// main.swift compiles an honest stub instead and the FULL
// `swift build -c release` (all targets) passes.
#if DEBUG
import CoreVideo
import Foundation
import Metal
@testable import RemoteWindowsCore

/// V7 blank-window pins (task HI-BOX-NO-VIDEO-FIX-V7): the CLIENT
/// video-presentation defect — the host stream flows and the client
/// DECODES (~45.5 fps, V6-proven) but the video window is BLANK
/// because the Metal presentation never presents a drawable.
///
/// These tests exercise the PRODUCTION paths with REAL objects:
///
/// 1. The decoder-output → MTLTexture wrap (`VideoTextureWrap` — the
///    exact code `VideoSurfaceView.makeTexture` calls) with real
///    IOSurface-backed CVPixelBuffers (BGRA + YUV 420v). Pre-fix the
///    (0,0,0) (width,height,planeIndex) fails
///    kCVReturnPixelBufferNotMetalCompatible (-6684) on the macOS
///    27.2 CLT SDK → nil → render() silently drops EVERY frame — the
///    BLANK window (meanLum 39.00, 1 distinct color, E2E-measured).
/// 2. The SDK mechanism itself (the focused wrap-repro pin, like the
///    E2E child's harness): (0,0,0) FAILS / explicit dims SUCCEED on
///    this SDK — deterministic regardless of the production path.
/// 3. The VideoToolbox decode OUTPUT format (`VideoPipeline` — the
///    production decode path, same pattern MediaReconnectSuite uses):
///    the presentation samples a SINGLE bgra8Unorm texture, so the
///    decoder MUST emit 32BGRA. Pre-fix `imageBufferAttributes: nil`
///    → the HW decoder emits its native YUV 420v → the bgra8Unorm
///    wrap misreads the Y luma plane as BGRA → garbled/gray image
///    even when the wrap works (the COLOR defect).
enum VideoPresentationSuite {
    /// A real IOSurface-backed CVPixelBuffer — the same backing the
    /// VideoToolbox decoder output uses (verified: CVPixelBufferCreate
    /// with the IOSurface properties key succeeds headlessly on this
    /// machine).
    static func makeBuffer(width: Int, height: Int,
                           format: OSType) -> CVPixelBuffer? {
        let attrs: CFDictionary = [
            kCVPixelBufferIOSurfacePropertiesKey as String: [String: Any](),
        ] as CFDictionary
        var pb: CVPixelBuffer?
        let st = CVPixelBufferCreate(kCFAllocatorDefault, width, height,
                                     format, attrs, &pb)
        guard st == kCVReturnSuccess else { return nil }
        return pb
    }

    /// The production texture-cache setup (the same
    /// CVMetalTextureCacheCreate VideoSurfaceView.init performs;
    /// succeeds headlessly on this machine — verified).
    static func makeTextureCache() -> CVMetalTextureCache? {
        guard let device = MTLCreateSystemDefaultDevice() else { return nil }
        var cacheRef: CVMetalTextureCache?
        let st = CVMetalTextureCacheCreate(kCFAllocatorDefault, nil,
                                           device, nil, &cacheRef)
        guard st == kCVReturnSuccess, let cacheRef else { return nil }
        return cacheRef
    }

    /// A sink that captures the decoded buffer's FORMAT metadata only
    /// (never its pixel content — the content policy, VideoPipeline:
    /// counters/stream-IDs only).
    final class FormatCapturingSink: VideoFrameSink {
        var capturedFormat: OSType?
        var capturedWidth = 0
        var capturedHeight = 0
        func present(pixelBuffer: CVPixelBuffer) {
            capturedFormat = CVPixelBufferGetPixelFormatType(pixelBuffer)
            capturedWidth = CVPixelBufferGetWidth(pixelBuffer)
            capturedHeight = CVPixelBufferGetHeight(pixelBuffer)
        }
        func close() {}
    }

    static let cases: [Harness.Case] = [
        .case("decoderBGRABufferWrapsToValidMTLTexture") {
            // V7 BLANK root cause (primary): the PRODUCTION wrap must
            // yield a valid texture for a real IOSurface-backed BGRA
            // decoder buffer. Pre-fix: (0,0,0) dims → -6684 → nil →
            // render() silently early-returns EVERY frame = BLANK.
            guard let cache = makeTextureCache() else {
                try harness.fail("no Metal device / texture cache on this machine")
            }
            guard let pb = makeBuffer(width: 64, height: 48,
                                      format: kCVPixelFormatType_32BGRA) else {
                try harness.fail("CVPixelBufferCreate(32BGRA, IOSurface) failed")
            }
            let result = VideoTextureWrap.wrap(pb, cache: cache)
            harness.expectEqual(result.status, kCVReturnSuccess,
                "wrap CVReturn (pre-fix: -6684 kCVReturnPixelBufferNotMetalCompatible = the BLANK root cause)")
            harness.expectEqual(result.width, CVPixelBufferGetWidth(pb),
                "the wrap must pass the buffer's REAL width (pre-fix: 0)")
            harness.expectEqual(result.height, CVPixelBufferGetHeight(pb),
                "the wrap must pass the buffer's REAL height (pre-fix: 0)")
            guard let texture = result.texture else {
                try harness.fail("wrap returned nil — NO texture = render() drops the frame = BLANK window")
            }
            harness.expectEqual(texture.width, 64, "texture width")
            harness.expectEqual(texture.height, 48, "texture height")
            harness.expectEqual(texture.pixelFormat, MTLPixelFormat.bgra8Unorm,
                "texture pixel format (the shader's format)")
        },
        .case("decoderYUV420vBufferWrapsToValidMTLTexture") {
            // Same for the decoder's NATIVE format (420v, two planes):
            // pre-fix the (0,0,0) wrap fails identically. (The color
            // mismatch this buffer represents is pinned separately by
            // the VT-decode-output case below.)
            guard let cache = makeTextureCache() else {
                try harness.fail("no Metal device / texture cache on this machine")
            }
            guard let pb = makeBuffer(width: 64, height: 48,
                                      format: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) else {
                try harness.fail("CVPixelBufferCreate(420v, IOSurface) failed")
            }
            let result = VideoTextureWrap.wrap(pb, cache: cache)
            harness.expectEqual(result.status, kCVReturnSuccess,
                "420v wrap CVReturn (pre-fix: -6684)")
            guard let texture = result.texture else {
                try harness.fail("420v wrap returned nil — the decoder's native output must wrap")
            }
            harness.expectEqual(texture.width, 64, "420v texture width (plane 0)")
            harness.expectEqual(texture.height, 48, "420v texture height (plane 0)")
        },
        .case("zeroDimsWrapFailsExplicitDimsSucceedsOnThisSDK") {
            // FOCUSED MECHANISM PIN (the E2E child's wrap-repro
            // harness, in the suite): deterministically shows the SDK
            // behavior the V7 fix relies on — (0,0,0) FAILS
            // kCVReturnPixelBufferNotMetalCompatible (-6684) /
            // explicit dims SUCCEED — on the macOS 27.2 CLT SDK. If a
            // future SDK changes this, this pin fails and the V7
            // premise must be re-verified (the production path passing
            // explicit dims stays correct either way).
            guard let cache = makeTextureCache() else {
                try harness.fail("no Metal device / texture cache on this machine")
            }
            guard let pb = makeBuffer(width: 64, height: 48,
                                      format: kCVPixelFormatType_32BGRA) else {
                try harness.fail("buffer create failed")
            }
            var tex: CVMetalTexture?
            let zeroStatus = CVMetalTextureCacheCreateTextureFromImage(
                nil, cache, pb, nil, MTLPixelFormat.bgra8Unorm, 0, 0, 0, &tex)
            harness.expectEqual(zeroStatus, kCVReturnPixelBufferNotMetalCompatible,
                "(0,0,0) must fail -6684 on this SDK (the BLANK root cause)")
            harness.expect(tex == nil, "(0,0,0) must yield no texture")
            var tex2: CVMetalTexture?
            let okStatus = CVMetalTextureCacheCreateTextureFromImage(
                nil, cache, pb, nil, MTLPixelFormat.bgra8Unorm, 64, 48, 0, &tex2)
            harness.expectEqual(okStatus, kCVReturnSuccess,
                "explicit dims must succeed on this SDK")
            harness.expect(tex2 != nil && CVMetalTextureGetTexture(tex2!) != nil,
                "explicit dims must yield a texture")
        },
        .case("vtDecodeOutputIsBGRAMatchingThePresentationShader") {
            // V7 COLOR root cause (secondary): the presentation samples
            // a SINGLE bgra8Unorm texture (VideoSurfaceView), so the
            // decoder MUST emit 32BGRA. Pre-fix: imageBufferAttributes
            // nil → the HW decoder emits its native YUV 420v → the
            // bgra8Unorm wrap reads the Y luma plane as BGRA →
            // garbled/gray "video". This drives the PRODUCTION
            // VideoPipeline with the repo's real H.264 fixture (the
            // same pattern MediaReconnectSuite uses) and asserts the
            // output FORMAT — never pixel content.
            let pipeline = VideoPipeline()
            let sink = FormatCapturingSink()
            pipeline.register(windowID: "v7-color-pin", surface: sink)
            let unit = MediaProbeFixture.accessUnits[0]
            harness.expect(unit.isKeyframe, "fixture AU0 must be a keyframe (§9.5)")
            pipeline.feed(windowID: "v7-color-pin", payload: unit.payload,
                          isKeyframe: true, frameSeq: 0)
            let delivered = waitUntil(timeout: 30, "VT decode delivers a frame") {
                sink.capturedFormat != nil
            }
            guard delivered, let format = sink.capturedFormat else {
                pipeline.removeAll()
                try harness.fail("no decoded frame within 30 s — cannot pin the VT output format")
            }
            harness.expectEqual(format, kCVPixelFormatType_32BGRA,
                "VT output must be 32BGRA (approach A); pre-fix it is 420v (0x34323076) = the COLOR defect")
            harness.expectEqual(sink.capturedWidth, 160, "decoded width = fixture width")
            harness.expectEqual(sink.capturedHeight, 120, "decoded height = fixture height")
            pipeline.removeAll()
        },
    ]
}
#endif