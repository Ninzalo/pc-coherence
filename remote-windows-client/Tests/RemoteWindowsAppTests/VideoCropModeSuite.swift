// DEBUG-ONLY (packet P7, role C-WINDOWS): regression guards for the
// Area 8 CROP requirement (Ideal E2E: "The 'Crop' toggle works
// properly." + "Resizing the client window with 'Crop' enabled yields
// a CROPPED image of the host app's window (the host's app stays the
// SAME size as before the resize)").
//
// Feature: the macOS Client gains an explicit, user-toggled CROP
// presentation mode — the CENTERED aspect-fill crop (the frame FILLS
// the content rect; the symmetric overflow is cropped away in the
// CLIENT presentation only). Aspect-fit letterbox remains the DEFAULT
// and must stay byte-identical (the "letterbox unaffected"
// acceptance). P7 boundary: crop is CLIENT-PRESENTATION-ONLY — it
// never crops host pixels, never resizes the host window, and touches
// no protocol state (the host HWND geometry stays constant while crop
// is on; the synchronized-resize affordance remains the ONLY resize
// path and is untouched).
//
// WHY THIS SPLIT (seam-then-flip + house source-shape pins):
// - The crop GEOMETRY + the input INVERSE MAPPING live in
//   RemoteWindowsCore (importable by this runner) → GENUINE
//   BEHAVIORAL cases. The RED commit lands the minimal seam
//   (`ContentFit.sourceRect` + `VideoContentScale.aspectFill`
//   delegating to `aspectFit` = the pre-fix behavior "crop not
//   offered" + `sourceUVRect`); the crop cases fail at RUNTIME for
//   exactly that symptom while the suite COMPILES (house rule: RED in
//   a compiling configuration — a test pinning a not-yet-existing API
//   would fail to compile, which is NOT a RED). The fix commit
//   replaces the delegation with the real centered aspect-fill math +
//   wires the render/mapper/UI.
// - The App-target wiring (the "Crop to Fill" checkbox in
//   AppController + the mode-aware render/shader in VideoSurfaceView)
//   CANNOT be imported by the test runner (Package.swift: the runner
//   depends ONLY on RemoteWindowsCore) and needs a live display —
//   those contracts are pinned with the house SOURCE-SHAPE method
//   (FullScreenExitRestoreSuite / FIX-DECODE-OFF-MAIN 356a9fa): the
//   pins FAIL against the pre-fix shape (no crop control; no
//   mode-aware render; no source-UV uniform) and pass post-fix.
// - The localized strings are behavioral through the REAL L10n
//   resource loader (hard rule 3: no hardcoded visible strings).
//
// CASES:
// 1. centeredCropRemovesSymmetricSourceEdges — wide frame in square
//    content: the LEFT+RIGHT 420 px columns (and with them ALL FOUR
//    frame corners) are cropped; full height visible; margins equal.
// 2. centeredCropTallFrameRemovesTopBottomEdges — tall frame: the
//    TOP+BOTTOM bands are cropped; full width visible; margins equal.
// 3. cropFillScalesByMaxNotMinRatio — fill scales by MAX (fill), not
//    min (letterbox fit): the discriminating scale-direction proof.
// 4. matchingAspectRatioCropIsFullFrame — degenerate boundary:
//    matching aspect → nothing cropped (fill == fit).
// 5. cropDegenerateSizesReturnNil — the nil contract (mirror
//    aspectFit).
// 6. sourceUVRectNormalizesTheCropSubRect — the shader's source UV
//    rect (the render samples the CENTERED source sub-rect) + the
//    letterbox guard (nil sourceRect → FULL texture, sampling
//    bit-identical to the pre-P7 uv == corner path).
// 7. cropClickMapsToVisibleSourcePosition — the FIX-P7 acceptance
//    "a mouse click maps to the correct visible source location":
//    view points inverse-map through the crop transform INTO the
//    visible sub-rect (the cropped columns are unreachable).
// 8. cropMappingRoundTripsForwardGeometry — the explicit unit-testable
//    mapping ROUND-TRIP: source pixel → forward presentation geometry
//    → view point → production clientAreaPoint → wire logical
//    position (±1, Int32 rounding; DPI 150 exercises the logical
//    conversion).
// 9. letterboxMappingUnaffectedByCrop — the acceptance guard:
//    aspect-fit carries NO source sub-rect and the inverse mapping
//    through it is unchanged (byte-identical to the pre-P7 formula).
// 10. cropStringsAreLocalized — the toggle's visible text resolves
//    from Localizable.en.json through L10n (no hardcoded strings).
// 11. cropToggleIsWiredInAppController — source-shape pin: the
//    "Crop to Fill" checkbox exists, is wired to an action that
//    drives the surface's crop mode, and surfaces the no-target
//    outcome through centralized resources.
// 12. cropRenderPathIsModeAware — source-shape pin: the surface
//    carries the per-window crop state, the toggle re-renders the
//    RETAINED last frame (redrawLastFrame — the FIX-P7 validation),
//    the render selects the crop transform, and the shader samples
//    the source UV rect.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

enum VideoCropModeSuite {
    // MARK: source-shape helpers (house method — duplicated
    // self-contained per suite convention; see FullScreenExitRestoreSuite)

    /// Locate a production source file via #filePath (compile-time
    /// absolute path — CWD-independent). The test runner cannot import
    /// the App executable target, so the wiring sites are pinned at
    /// the source level.
    static func sourceFile(_ relativePath: String) -> String? {
        let testsDir = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
        let packageRoot = testsDir.deletingLastPathComponent()
            .deletingLastPathComponent()
        let url = packageRoot.appendingPathComponent(relativePath)
        return try? String(contentsOf: url, encoding: .utf8)
    }

    /// Extract the body of the first function whose signature contains
    /// `signature` via depth-counted braces (line comments and string
    /// literals skipped). Returns nil when the signature or the
    /// matching close is absent — callers treat that as a pin failure
    /// (the site moved and must be re-pinned, not silently skipped).
    static func funcBody(_ source: String, signature: String) -> String? {
        guard let marker = source.range(of: signature) else { return nil }
        var idx = marker.upperBound
        while idx < source.endIndex, source[idx] != "{" {
            idx = source.index(after: idx)
        }
        guard idx < source.endIndex else { return nil }
        var depth = 1
        var inString = false
        var inLineComment = false
        idx = source.index(after: idx)
        while idx < source.endIndex {
            let c = source[idx]
            if inLineComment {
                if c == "\n" { inLineComment = false }
            } else if inString {
                if c == "\\" {
                    idx = source.index(after: idx)
                } else if c == "\"" {
                    inString = false
                }
            } else {
                if c == "\"" {
                    inString = true
                } else if c == "/" {
                    let next = source.index(after: idx)
                    if next < source.endIndex && source[next] == "/" {
                        inLineComment = true
                    }
                } else if c == "{" {
                    depth += 1
                } else if c == "}" {
                    depth -= 1
                    if depth == 0 {
                        return String(source[marker.upperBound..<idx])
                    }
                }
            }
            idx = source.index(after: idx)
        }
        return nil
    }

    // MARK: Cases

    static let cases: [Harness.Case] = [
        // MARK: The pure centered crop geometry (Core — behavioral)

        .case("centeredCropRemovesSymmetricSourceEdges") {
            // Wide 16:9 frame (1920×1080) into a SQUARE 1080×1080
            // content: the crop fills the height (scale = max(0.5625,
            // 1.0) = 1.0) and crops the LEFT+RIGHT 420 px columns —
            // ALL FOUR frame corners are removed, the FULL height stays
            // visible, and the cropped margins are EQUAL (centered).
            let frame: CGSize = CGSize(width: 1920, height: 1080)
            let content: CGSize = CGSize(width: 1080, height: 1080)
            guard let fit = VideoContentScale.aspectFill(
                frameSize: frame, contentSize: content) else {
                try harness.fail("aspect-fill crop of \(frame) into \(content) must exist")
            }
            harness.expectEqual(fit.scaleFactor, 1.0,
                                "crop scale = max(1080/1920, 1080/1080) = 1.0 (FILL — not the letterbox min)")
            harness.expectEqual(fit.fitRect,
                                CGRect(x: 0, y: 0, width: 1080, height: 1080),
                                "the crop quad FILLS the content rect (no letterbox bars)")
            harness.expectEqual(fit.sourceRect,
                                CGRect(x: 420, y: 0, width: 1080, height: 1080),
                                "visible source = the CENTERED 1080×1080 sub-rect; the left+right 420 px columns (and with them ALL FOUR frame corners) are cropped away")
            guard let source = fit.sourceRect else {
                try harness.fail("the crop fit must carry the visible source sub-rect (sourceRect) — pre-fix crop is not offered (aspectFill delegates to aspectFit)")
            }
            harness.expectEqual(source.minX, frame.width - source.maxX,
                                "centered: the left and right cropped margins are EQUAL")
            harness.expectEqual(source.minY, frame.height - source.maxY,
                                "centered: the top and bottom cropped margins are EQUAL (full height visible)")
        },

        .case("centeredCropTallFrameRemovesTopBottomEdges") {
            // Tall frame (1000×2000) into a SQUARE 1000×1000 content:
            // the crop fills the width (scale 1.0) and crops the
            // TOP+BOTTOM 500 px bands — ALL FOUR frame corners are
            // removed, the FULL width stays visible, margins equal.
            let frame: CGSize = CGSize(width: 1000, height: 2000)
            let content: CGSize = CGSize(width: 1000, height: 1000)
            guard let fit = VideoContentScale.aspectFill(
                frameSize: frame, contentSize: content) else {
                try harness.fail("aspect-fill crop of \(frame) into \(content) must exist")
            }
            harness.expectEqual(fit.scaleFactor, 1.0,
                                "crop scale = max(1000/1000, 1000/2000) = 1.0")
            harness.expectEqual(fit.fitRect,
                                CGRect(x: 0, y: 0, width: 1000, height: 1000),
                                "the crop quad FILLS the content rect")
            harness.expectEqual(fit.sourceRect,
                                CGRect(x: 0, y: 500, width: 1000, height: 1000),
                                "visible source = the CENTERED 1000×1000 sub-rect; the top+bottom 500 px bands (and with them ALL FOUR frame corners) are cropped away")
            guard let source = fit.sourceRect else {
                try harness.fail("the crop fit must carry the visible source sub-rect (sourceRect) — pre-fix crop is not offered")
            }
            harness.expectEqual(source.minX, frame.width - source.maxX,
                                "centered: the left and right cropped margins are EQUAL (full width visible)")
            harness.expectEqual(source.minY, frame.height - source.maxY,
                                "centered: the top and bottom cropped margins are EQUAL")
        },

        .case("cropFillScalesByMaxNotMinRatio") {
            // Wide 2:1 frame (2000×1000) into a SQUARE 1000×1000
            // content: the crop must scale by the MAX ratio (1.0 —
            // FILL), NOT the min ratio (0.5 — the letterbox fit): the
            // frame is scaled UP to fill, cropping the left+right
            // 500 px columns.
            let frame: CGSize = CGSize(width: 2000, height: 1000)
            let content: CGSize = CGSize(width: 1000, height: 1000)
            guard let fill = VideoContentScale.aspectFill(
                frameSize: frame, contentSize: content),
                  let fit = VideoContentScale.aspectFit(
                frameSize: frame, contentSize: content) else {
                try harness.fail("both transforms must exist for \(frame) into \(content)")
            }
            harness.expectEqual(fill.scaleFactor, 1.0,
                                "crop scale = max(1000/2000, 1000/1000) = 1.0")
            harness.expectEqual(fit.scaleFactor, 0.5,
                                "aspect-fit scale = min(1000/2000, 1000/1000) = 0.5 (the letterbox — unchanged)")
            harness.expect(fill.scaleFactor > fit.scaleFactor,
                           "crop (fill) scales by the MAX ratio, strictly larger than the letterbox min when the aspects differ — expected \(fill.scaleFactor) > \(fit.scaleFactor)")
            harness.expectEqual(fill.sourceRect,
                                CGRect(x: 500, y: 0, width: 1000, height: 1000),
                                "the centered visible sub-rect: the left+right 500 px columns are cropped away")
        },

        .case("matchingAspectRatioCropIsFullFrame") {
            // Degenerate boundary: frame 1024×512 (2:1) into 512×256
            // content (the SAME ratio) — the crop == the fit: the
            // WHOLE frame stays visible (nothing cropped), scale 0.5.
            let frame: CGSize = CGSize(width: 1024, height: 512)
            let content: CGSize = CGSize(width: 512, height: 256)
            guard let fit = VideoContentScale.aspectFill(
                frameSize: frame, contentSize: content) else {
                try harness.fail("aspect-fill crop of \(frame) into \(content) must exist")
            }
            harness.expectEqual(fit.scaleFactor, 0.5,
                                "scale = max(512/1024, 256/512) = 0.5")
            harness.expectEqual(fit.fitRect,
                                CGRect(x: 0, y: 0, width: 512, height: 256),
                                "the quad fills the content rect")
            harness.expectEqual(fit.sourceRect,
                                CGRect(x: 0, y: 0, width: 1024, height: 512),
                                "matching aspect → the WHOLE frame stays visible (fill == fit; nothing cropped)")
        },

        .case("cropDegenerateSizesReturnNil") {
            // The nil contract mirrors aspectFit: a non-positive frame
            // or content size is not a valid presentation (the caller
            // keeps its last fit / the black cleared state).
            harness.expect(VideoContentScale.aspectFill(
                frameSize: CGSize(width: 0, height: 100),
                contentSize: CGSize(width: 100, height: 100)) == nil,
                "zero frame width → nil")
            harness.expect(VideoContentScale.aspectFill(
                frameSize: CGSize(width: 100, height: 100),
                contentSize: CGSize(width: 0, height: 100)) == nil,
                "zero content width → nil")
            harness.expect(VideoContentScale.aspectFill(
                frameSize: CGSize(width: 100, height: 100),
                contentSize: CGSize(width: -5, height: 100)) == nil,
                "negative content → nil")
        },

        .case("sourceUVRectNormalizesTheCropSubRect") {
            // The render shader samples the SOURCE UV rect: the
            // centered visible sub-rect normalized + y-flipped into
            // Metal texture space (top-left origin). Frame 1920×1080,
            // square 1080×1080 content (case 1's crop):
            // (420/1920, 1 − 1080/1080, 1080/1920, 1080/1080) =
            // (0.21875, 0, 0.5625, 1) — all exact binary fractions.
            let frame: CGSize = CGSize(width: 1920, height: 1080)
            let content: CGSize = CGSize(width: 1080, height: 1080)
            guard let fit = VideoContentScale.aspectFill(
                frameSize: frame, contentSize: content) else {
                try harness.fail("aspect-fill crop must exist")
            }
            harness.expectEqual(
                VideoContentScale.sourceUVRect(of: fit, frameSize: frame),
                CGRect(x: 0.21875, y: 0.0, width: 0.5625, height: 1.0),
                "the shader's source UV rect = the centered visible sub-rect, y-flipped into texture space")
            // GUARD: the aspect-fit letterbox (sourceRect nil) samples
            // the FULL texture — bit-identical to the pre-P7
            // `uv = corner` path (letterbox unaffected).
            guard let letterbox = VideoContentScale.aspectFit(
                frameSize: frame, contentSize: content) else {
                try harness.fail("aspect-fit must exist")
            }
            harness.expectEqual(
                VideoContentScale.sourceUVRect(of: letterbox, frameSize: frame),
                CGRect(x: 0, y: 0, width: 1, height: 1),
                "aspect-fit (nil sourceRect) → the FULL texture (0,0,1,1): letterbox sampling unchanged")
        },

        // MARK: The crop-aware input inverse mapping (Core — behavioral)

        .case("cropClickMapsToVisibleSourcePosition") {
            // The FIX-P7 acceptance: "a mouse click maps to the correct
            // visible source location". Frame 1920×1080, square 1080×1080
            // content, DPI 100 (logical == physical): the crop shows the
            // centered 1080×1080 sub-rect (x ∈ [420, 1500], full
            // height). Every view point must inverse-map INTO that band —
            // the cropped columns are unreachable from inside the view.
            let frame: CGSize = CGSize(width: 1920, height: 1080)
            let content: CGSize = CGSize(width: 1080, height: 1080)
            guard let fit = VideoContentScale.aspectFill(
                frameSize: frame, contentSize: content) else {
                try harness.fail("aspect-fill crop must exist")
            }
            let geometry = InputRenderGeometry(contentFit: fit,
                                               frameSize: frame,
                                               dpiScalePercent: 100)
            // Left of center: source x = 420 (the crop's left margin)
            // + 100 = 520; y stays at the frame center.
            let a = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 100, y: 540), viewSize: content,
                geometry: geometry)
            harness.expectEqual(a.x, 520,
                                "view x=100 → source x=520 (the crop's left margin + 100 — NOT the letterbox 178)")
            harness.expectEqual(a.y, 540,
                                "view y=540 (center) → wire y=540 (the frame center, y-flipped)")
            // View center → frame center (both transforms agree there —
            // the discriminating points are the edges below).
            let b = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 540, y: 540), viewSize: content,
                geometry: geometry)
            harness.expectEqual(b.x, 960, "view center x → frame center x (960)")
            // View TOP-LEFT corner → the band's top-left corner: the
            // cropped left column is UNREACHABLE (the wire x starts at
            // the band's left edge 420, not 0).
            let c = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 0, y: 1080), viewSize: content,
                geometry: geometry)
            harness.expectEqual(c.x, 420,
                                "view top-left → the band's left edge (420) — NOT 0 (the cropped column is unreachable)")
            harness.expectEqual(c.y, 0,
                                "view top → wire y=0 (the frame's top edge — full height visible)")
            // View BOTTOM-RIGHT corner → the band's bottom-right.
            let d = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 1080, y: 0), viewSize: content,
                geometry: geometry)
            harness.expectEqual(d.x, 1500,
                                "view bottom-right → the band's right edge (1500)")
            harness.expectEqual(d.y, 1080,
                                "view bottom → wire y=1080 (the frame's bottom edge)")
        },

        .case("cropMappingRoundTripsForwardGeometry") {
            // The explicit unit-testable mapping ROUND-TRIP: for a grid
            // of SOURCE pixels inside the crop's visible sub-rect, the
            // forward presentation geometry maps the pixel to the view
            // point that displays it, and the PRODUCTION inverse mapping
            // (clientAreaPoint) must return that pixel's wire LOGICAL
            // position (±1 — Int32 rounding). DPI 150 exercises the
            // physical→logical conversion.
            let frame: CGSize = CGSize(width: 1920, height: 1080)
            let content: CGSize = CGSize(width: 1080, height: 1080)
            guard let fit = VideoContentScale.aspectFill(
                frameSize: frame, contentSize: content),
                  let source = fit.sourceRect else {
                try harness.fail("the crop fit must carry the visible source sub-rect (sourceRect) — pre-fix crop is not offered (aspectFill delegates to aspectFit)")
            }
            let geometry = InputRenderGeometry(contentFit: fit,
                                               frameSize: frame,
                                               dpiScalePercent: 150)
            let dpiRatio: CGFloat = 1.5
            let sampleX: [CGFloat] = [420, 700, 960, 1220, 1500]
            let sampleY: [CGFloat] = [0, 270, 540, 810, 1080]
            for sx in sampleX {
                for sy in sampleY {
                    // Forward: the source pixel (frame px, bottom-left
                    // origin) is displayed at this view point (content
                    // points, bottom-left origin).
                    let viewX = (sx - source.minX) * fit.scaleFactor
                        + fit.fitRect.minX
                    let viewY = (sy - source.minY) * fit.scaleFactor
                        + fit.fitRect.minY
                    let wire = RemoteInputMapper.clientAreaPoint(
                        CGPoint(x: viewX, y: viewY), viewSize: content,
                        geometry: geometry)
                    let expectedX = Int32((sx / dpiRatio).rounded())
                    let expectedY =
                        Int32(((frame.height - sy) / dpiRatio).rounded())
                    harness.expect(
                        abs(wire.x - expectedX) <= 1
                            && abs(wire.y - expectedY) <= 1,
                        "round-trip source (\(sx), \(sy)): wire \(wire) != expected logical (\(expectedX), \(expectedY)) (±1)")
                }
            }
        },

        .case("letterboxMappingUnaffectedByCrop") {
            // The FIX-P7 guard: the aspect-fit letterbox mode is
            // UNAFFECTED by the crop feature — (a) aspectFit carries NO
            // source sub-rect, and (b) the inverse mapping through an
            // aspect-fit fit is unchanged (the pre-P7 formula). Frame
            // 2560×1440 into 1280×800: scale 0.5, 40 pt letterbox bars
            // top/bottom; view (640, 400) → frame (1280, 720) → wire
            // (1280, 720) at DPI 100.
            let frame: CGSize = CGSize(width: 2560, height: 1440)
            let content: CGSize = CGSize(width: 1280, height: 800)
            guard let fit = VideoContentScale.aspectFit(
                frameSize: frame, contentSize: content) else {
                try harness.fail("aspect-fit must exist")
            }
            harness.expect(fit.sourceRect == nil,
                           "aspect-fit carries NO source sub-rect (the whole frame is visible)")
            harness.expectEqual(fit.scaleFactor, 0.5,
                                "letterbox scale = min(1280/2560, 800/1440) = 0.5")
            harness.expectEqual(fit.fitRect,
                                CGRect(x: 0, y: 40, width: 1280, height: 720),
                                "centered with 40 pt bars top/bottom (unchanged)")
            let geometry = InputRenderGeometry(contentFit: fit,
                                               frameSize: frame,
                                               dpiScalePercent: 100)
            let wire = RemoteInputMapper.clientAreaPoint(
                CGPoint(x: 640, y: 400), viewSize: content,
                geometry: geometry)
            harness.expectEqual(wire.x, 1280,
                                "view (640,400) → frame x 1280 (the pre-P7 letterbox inverse — unchanged)")
            harness.expectEqual(wire.y, 720,
                                "view (640,400) → frame y 720 → wire y 720 (y-flipped — unchanged)")
        },

        // MARK: Centralized localization (hard rule 3)

        .case("cropStringsAreLocalized") {
            // The Crop toggle's visible text goes through the
            // centralized resources (Localizable.en.json + L10n) — NO
            // hardcoded strings. Pre-fix the keys do not exist (L10n
            // falls back to the key itself).
            harness.expectEqual(L10n.t("video.crop.button"), "Crop to Fill",
                                "the Crop toggle's title resolves from Localizable.en.json")
            harness.expectEqual(L10n.t("video.crop.unavailable"),
                                "No remote window to crop",
                                "the no-target status resolves from Localizable.en.json")
        },

        // MARK: App-target wiring (house SOURCE-SHAPE pins — the runner
        // cannot import the App executable target; see the header)

        .case("cropToggleIsWiredInAppController") {
            guard let source = sourceFile(
                "Sources/RemoteWindowsApp/App/AppController.swift") else {
                try harness.fail("AppController.swift not found — re-pin the crop toggle (the site moved)")
            }
            harness.expect(
                source.contains("L10n.t(\"video.crop.button\")"),
                "the Crop toggle must be a real AppKit control constructed with the CENTRALIZED title string (Localizable.en.json — hard rule 3); pre-fix no crop control exists")
            harness.expect(
                source.contains("#selector(cropToggleAction)"),
                "the Crop toggle must be wired to an action selector; pre-fix no crop action exists")
            harness.expect(
                source.contains("surface.setCropMode("),
                "the crop action must drive the video surface's crop mode (the presentation transform); pre-fix no crop mode exists")
            harness.expect(
                source.contains("L10n.t(\"video.crop.unavailable\")"),
                "the no-target outcome must be surfaced through the centralized resources (never silent — rule 6)")
        },

        .case("cropRenderPathIsModeAware") {
            guard let source = sourceFile(
                "Sources/RemoteWindowsApp/Video/VideoSurfaceView.swift")
            else {
                try harness.fail("VideoSurfaceView.swift not found — re-pin the crop render path (the site moved)")
            }
            harness.expect(source.contains("var cropEnabled"),
                           "the surface must carry the per-window crop state (default false = the aspect-fit letterbox); pre-fix no crop mode exists")
            harness.expect(source.contains("func setCropMode("),
                           "the surface must expose the crop-mode toggle seam (setCropMode); pre-fix no crop mode exists")
            // The retained-last-frame redraw (the FIX-P7 validation):
            // the toggle re-renders the RETAINED frame under the new
            // transform — no new frame required, no black flash.
            guard let setCropModeBody = funcBody(
                source, signature: "func setCropMode(") else {
                try harness.fail("setCropMode not found — re-pin the crop render path (the site moved)")
            }
            harness.expect(setCropModeBody.contains("redrawLastFrame()"),
                           "setCropMode must re-render the retained last frame under the new transform (the stale-frame path, FR-04)")
            harness.expect(source.contains("VideoContentScale.aspectFill("),
                           "the render path must select the crop transform when crop mode is on (the mode-aware fit); pre-fix only aspectFit exists")
            harness.expect(source.contains("sourceUV"),
                           "the render shader must sample the SOURCE UV sub-rect for the crop (the centered aspect-fill samples the corresponding source rectangle); pre-fix the shader samples uv = corner (the full texture)")
        },
    ]
}
#endif