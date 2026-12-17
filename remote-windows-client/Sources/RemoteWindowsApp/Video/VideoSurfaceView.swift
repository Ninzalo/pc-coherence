import AppKit
import CoreVideo
import Metal
import os.log
import RemoteWindowsCore

/// One real NSWindow per host `window_id`, hosting a `CAMetalLayer` and
/// (when a Metal device exists) a `CVMetalTextureCache` for the
/// decoder's output pixel buffers (plan rule 6: no placeholder/dummy
/// surface).
///
/// Presentation is a single full-quad blit of the decoder texture into
/// the drawable. The pipeline state is compiled from an embedded MSL
/// source (`MTLDevice.makeLibrary(source:)`) so the build stays
/// Xcode/CLT-free; on machines with no Metal device (headless) the
/// surface still exists but presents nothing — pixel output is
/// environment-dependent, construction is always real.
final class VideoSurfaceView: VideoFrameSink {
    let window: NSWindow
    let layer: CAMetalLayer
    /// The capture view IS the content view (task RW-C-008): it
    /// forwards mouse/key events to `onInput` (the AppController's
    /// input router). The Metal container is its subview.
    let captureView: RemoteInputCaptureView
    /// Nil when no Metal device is available (headless) — then
    /// presentation is a no-op and `present` never renders.
    let textureCache: CVMetalTextureCache?
    private let device: MTLDevice?
    private let commandQueue: MTLCommandQueue?
    private let pipelineState: MTLRenderPipelineState?
    let windowID: String
    /// One captured mouse/key event (targeted at this window) → the
    /// AppController's input router (task RW-C-008). `nil` = capture
    /// disabled (cleared on `close`).
    var onInput: ((InputEvent) -> Void)? {
        get { captureView.onInput }
        set { captureView.onInput = newValue }
    }
    /// FR-08 8.1 (task RW-C-009): the shortcut-adaptation seam
    /// (forwards to the capture view, like `onInput`): the service
    /// (RW-C-004) + the active-input-target decision supplier, set by
    /// the AppController at surface creation. `nil` = no adaptation.
    var shortcutService: ShortcutAdaptationService? {
        get { captureView.shortcutService }
        set { captureView.shortcutService = newValue }
    }
    var shortcutInputDecision: (() -> RemoteInputDecision?)? {
        get { captureView.shortcutInputDecision }
        set { captureView.shortcutInputDecision = newValue }
    }
    /// P5 (D1e): the geometry-reframe guard, supplied by the
    /// AppController at surface creation — it returns false while this
    /// window's `WindowFullScreenState` is `.fullScreen` or a
    /// transition is in progress. Then `update(frame:)` must NOT
    /// setFrame: `frameRect(forContentRect:)` returns the bare content
    /// rect against a borderless/full-screen window (titlebar loss +
    /// reposition), which is the fullscreen-exit degradation. `nil` =
    /// no guard (reframe allowed — no state machine for this window).
    var geometryReframeGuard: (() -> Bool)?
    /// Interaction blocker over the content view while a Host-side
    /// modal dialog is open (RW-C-007); `nil` when unblocked.
    private var interactionBlocker: ModalInteractionBlockerView?

    /// Minimal presentation-quad shader (FR-04 + P7): the full-quad
    /// corners are mapped to the fit rect (a uniform, computed on the
    /// CPU by the pure `VideoContentScale` transform — `aspectFit`
    /// letterbox or `aspectFill` crop; the same transform fits fresh
    /// frames and the stale frame during a resize transition), and the
    /// quad samples the SOURCE UV sub-rect (`sourceUV` — the centered
    /// visible crop; (0,0,1,1) = the full frame, letterbox sampling
    /// unchanged). The fit rect is in DRAWABLE PIXELS with a TOP-LEFT
    /// origin (Metal texture coordinates).
    private static let mslSource = """
    #include <metal_stdlib>
    using namespace metal;

    struct VideoUniforms {
        // Fit rect in drawable pixels, top-left origin: x, y, width,
        // height (the pure aspect-fit letterbox transform, FR-04; for
        // the P7 crop transform this is the FULL content rect — the
        // quad fills the view).
        float4 fitRectPx;
        // Drawable size in pixels (width, height).
        float2 drawablePx;
        // P7 (Area 8) crop: the SOURCE sub-rect the quad samples,
        // normalized (u, v origin + size), top-left origin (Metal
        // texture space). (0, 0, 1, 1) = the FULL frame — the
        // aspect-fit letterbox samples bit-identically to the pre-P7
        // `uv = corner` path.
        float4 sourceUV;
    };

    struct VSOut {
        float4 position [[position]];
        float2 uv;
    };

    vertex VSOut vs_main(uint vid [[vertex_id]],
                         constant VideoUniforms& u [[buffer(0)]]) {
        VSOut out;
        float2 corner = float2(float(vid & 1), float(vid >> 1));
        // Fit-rect pixel position of this quad corner (top-left
        // origin) → clip space (NDC y up: the top row of the drawable
        // is +1).
        float2 px = float2(u.fitRectPx.x + corner.x * u.fitRectPx.z,
                           u.fitRectPx.y + corner.y * u.fitRectPx.w);
        out.position = float4(px.x * (2.0 / u.drawablePx.x) - 1.0,
                              1.0 - px.y * (2.0 / u.drawablePx.y),
                              0.0, 1.0);
        // P7 crop: sample the centered SOURCE sub-rect; for the
        // letterbox fit sourceUV == (0,0,1,1) → uv == corner exactly.
        out.uv = float2(u.sourceUV.x + corner.x * u.sourceUV.z,
                        u.sourceUV.y + corner.y * u.sourceUV.w);
        return out;
    }

    fragment float4 fs_main(VSOut in [[stage_in]],
                            texture2d<float> tex [[texture(0)]]) {
        constexpr sampler s(coord::normalized, filter::linear);
        return tex.sample(s, in.uv);
    }
    """

    /// CPU mirror of the shader's `VideoUniforms` (40 valid bytes:
    /// float4 + float2 + float4 — `sourceUV` sits at offset 32 because
    /// of the float4's 16-byte alignment; stride 48 — written into a
    /// fresh `MTLBuffer` per frame via `makeBuffer(bytes:length:
    /// options:)`; the redesigned SDK 27.2 Metal overlay has no
    /// `setBytes`, so the buffer is bound with
    /// `setVertexBuffers(_:offsets:range:)`). The MSL struct has the
    /// SAME layout (float4 @0, float2 @16, float4 @32 — C alignment
    /// rules), so the byte-for-byte mirror holds.
    private struct VideoUniforms {
        var fitRectPx: SIMD4<Float>
        var drawablePx: SIMD2<Float>
        /// P7 (Area 8): the sampled source sub-rect (u0, v0, du, dv),
        /// normalized, top-left origin; (0,0,1,1) = the full frame.
        var sourceUV: SIMD4<Float>
    }

    /// The LAST decoded frame (task RW-C-011, FR-04 stale-frame
    /// scaling): retained so a resize transition can re-fit it to the
    /// NEW content size (`redrawLastFrame`) — the window never shows a
    /// black flash or the old-size frame stretched. Nil until the
    /// first frame arrives / on `close`.
    private var lastPixelBuffer: CVPixelBuffer?
    /// The last decoded frame's size (physical px).
    private var lastFrameSize: CGSize = .zero
    /// Test/inspection surface for the stale-frame path.
    var hasLastFrame: Bool { lastPixelBuffer != nil }
    var lastDecodedFrameSize: CGSize { lastFrameSize }
    /// The renderer's CURRENT fit (issues #7/#8, HI-BOX-CLIENT-INPUT-
    /// FPS-FIX; P7 Area 8: the aspect-fit letterbox, or the centered
    /// CROP transform carrying the visible source sub-rect when crop
    /// mode is on): set by every successful `render` — the input path
    /// inverse-maps captured coordinates through the SAME rect the
    /// frame is drawn into. Nil until the first frame (the mapper
    /// falls back to the full-bounds mapping).
    private(set) var lastContentFit: ContentFit?
    /// The window's effective DPI in percent (the host window record's
    /// `dpiScalePercent`; the AppController sets it at creation and on
    /// `window_update`): the input inverse-mapping scales physical
    /// frame px → logical wire coordinates with it (issues #7/#8).
    /// 0 = unknown → treated as 100.
    var dpiScalePercent: UInt32 = 0
    /// The render state the input path inverse-maps through (issues
    /// #7/#8): the CURRENT fit rect + the frame it was computed for +
    /// the window DPI.
    var currentInputGeometry: InputRenderGeometry {
        InputRenderGeometry(contentFit: lastContentFit,
                            frameSize: lastFrameSize,
                            dpiScalePercent: dpiScalePercent)
    }
    /// P7 (Area 8) crop mode: the per-window presentation-transform
    /// selector. `false` (DEFAULT) = the aspect-fit letterbox (FR-04 —
    /// the pre-P7 presentation, unchanged); `true` = the CENTERED
    /// aspect-fill CROP — the frame FILLS the content rect and the
    /// symmetric overflow is cropped in the CLIENT presentation only
    /// (the shader samples the centered source sub-rect via
    /// `ContentFit.sourceRect`; the input inverse-mapping follows the
    /// SAME transform). CLIENT-PRESENTATION ONLY: the crop never crops
    /// host pixels, never resizes the host window, and sends NO
    /// protocol packet — the host window/HWND geometry stays constant
    /// while crop is on (the synchronized-resize affordance remains
    /// the only resize path). Toggled by the AppController's "Crop to
    /// Fill" checkbox (`setCropMode`).
    var cropEnabled = false

    /// Toggle the crop presentation and re-render the RETAINED last
    /// frame under the new transform (the stale-frame path, FR-04) —
    /// the toggle takes effect immediately, no new frame required, no
    /// black flash. Idempotent (a no-op when the mode is unchanged).
    /// Presentation-only: NOTHING is sent to the Windows Host.
    func setCropMode(_ enabled: Bool) {
        guard cropEnabled != enabled else { return }
        cropEnabled = enabled
        redrawLastFrame()
    }
    /// The window's current content size (points) — the fit transform's
    /// content input (the capture view IS the content view).
    var contentPointSize: CGSize { captureView.bounds.size }

    /// `title` is the announced window title (host data, rendered as-is;
    /// the caller passes the L10n fallback when the title is empty).
    /// `frame` is the target CONTENT rect in AppKit screen coordinates
    /// (bottom-left origin, points), computed by the caller from the
    /// Host's (DPI-aware) geometry (`RemoteWindowGeometry`, RW-C-007).
    /// The window is NOT center-stacked: the origin preserves the
    /// Host-side position on the client screen.
    init(windowID: String, title: String, frame: NSRect) {
        self.windowID = windowID
        let device = MTLCreateSystemDefaultDevice()
        self.device = device

        // Defensive minimum size (a tiny host window would be unusable);
        // the origin is preserved from the Host geometry.
        let contentRect = NSRect(origin: frame.origin,
                                 size: NSSize(width: max(frame.width, 320),
                                              height: max(frame.height, 240)))
        let win = NSWindow(
            contentRect: contentRect,
            styleMask: [.titled, .closable, .miniaturizable, .resizable],
            backing: .buffered,
            defer: false)
        win.title = title
        win.isReleasedWhenClosed = false
        // FR-04 (task RW-C-011): the window is full-screenable — the
        // standard green-button full-screen AND the main window's
        // "Full Screen" affordance (the AppController applies the
        // NSWindow enter/exit; the per-window state machine is
        // `WindowFullScreenState`).
        win.collectionBehavior.insert(.fullScreenPrimary)
        // No win.center() (RW-C-007): the origin comes from the Host's
        // (DPI-aware) geometry — windows present at their Host-side
        // position, not stacked at the screen center.
        // The content view is the input capture view (task RW-C-008):
        // mouse/key events on this NSWindow become InputEvents targeted
        // at this window_id (code-reviewed — headless CLT, no display).
        let captureView = RemoteInputCaptureView(windowID: windowID)
        captureView.frame = contentRect
        win.contentView = captureView
        self.captureView = captureView

        let metalLayer = CAMetalLayer()
        metalLayer.framebufferOnly = true
        if let device {
            metalLayer.device = device
            metalLayer.pixelFormat = .bgra8Unorm
        }
        // CAMetalLayer is a CALayer, not a view: host it in a layer-backed
        // NSView and fill the content view with that container.
        let container = NSView()
        container.wantsLayer = true
        container.layer = metalLayer
        captureView.addSubview(container)
        container.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            container.leadingAnchor.constraint(equalTo: captureView.leadingAnchor),
            container.trailingAnchor.constraint(equalTo: captureView.trailingAnchor),
            container.topAnchor.constraint(equalTo: captureView.topAnchor),
            container.bottomAnchor.constraint(equalTo: captureView.bottomAnchor),
        ])

        var cache: CVMetalTextureCache?
        if let device {
            let attrs: CFDictionary? = nil
            let allocator: CFAllocator? = nil
            CVMetalTextureCacheCreate(allocator, attrs, device, attrs, &cache)
        }
        self.textureCache = cache

        var pipelineState: MTLRenderPipelineState?
        if let device, let commandQueue = device.makeCommandQueue() {
            self.commandQueue = commandQueue
            // SDK 27.2: makeLibrary returns MTLLibrary and throws (no
            // error-string tuple like older Metal overlays).
            if let library = try? device.makeLibrary(source: Self.mslSource,
                                                      options: nil),
               let vertex = library.makeFunction(name: "vs_main"),
               let fragment = library.makeFunction(name: "fs_main") {
                let descriptor = MTLRenderPipelineDescriptor()
                descriptor.vertexFunction = vertex
                descriptor.fragmentFunction = fragment
                descriptor.colorAttachments[0].pixelFormat = .bgra8Unorm
                pipelineState = try? device.makeRenderPipelineState(descriptor: descriptor)
            }
        } else {
            self.commandQueue = nil
        }

        self.window = win
        self.layer = metalLayer
        self.pipelineState = pipelineState
        // Issues #7/#8 (HI-BOX-CLIENT-INPUT-FPS-FIX): the capture view
        // inverse-maps captured mouse coordinates through the render's
        // CURRENT aspect-fit letterbox fit rect — supplied per event
        // (the fit changes with every frame and every resize).
        captureView.inputGeometryProvider = { [weak self] in
            self?.currentInputGeometry ?? .empty
        }
        win.makeKeyAndOrderFront(nil)
    }

    /// Blit one decoded pixel buffer into the window (main thread).
    /// FR-04 (task RW-C-011): the buffer is FIRST retained as the
    /// stale-frame source (the resize transition re-fits it via
    /// `redrawLastFrame` — no black flash), then rendered with the
    /// pure aspect-fit letterbox transform into the CURRENT content
    /// size.
    func present(pixelBuffer: CVPixelBuffer) {
        lastPixelBuffer = pixelBuffer
        lastFrameSize = CGSize(width: CVPixelBufferGetWidth(pixelBuffer),
                               height: CVPixelBufferGetHeight(pixelBuffer))
        render(pixelBuffer)
    }

    /// STALE-FRAME SCALING (task RW-C-011, FR-04): re-render the LAST
    /// decoded frame into the CURRENT content size. The AppController
    /// calls this on EVERY window resize (`windowDidResize`) — the
    /// user's local resize AND the host-driven re-track after a
    /// synchronized resize (the `window_update` path) — so a resize
    /// transition shows the last frame scaled to the new size
    /// (aspect-fit, the same pure transform as fresh frames) instead
    /// of a black flash or the old-size frame. No-op until the first
    /// frame has arrived (the cleared-black drawable is the honest
    /// "no frame yet" state).
    func redrawLastFrame() {
        if let last = lastPixelBuffer {
            render(last)
        }
    }

    /// V7 observability (HI-BOX-NO-VIDEO-FIX-V7): the presentation
    /// logger. The blank-video defect was INVISIBLE because every
    /// early return in `render` was a silent `else { return }` — a
    /// failing texture wrap dropped EVERY frame and nothing was ever
    /// logged (the window showed its dark-gray background while the
    /// client decoded 45.5 fps). Every early return below now logs the
    /// GUARD REASON + state (which object is nil, the buffer dims/
    /// pixel format, the wrap CVReturn, the dims actually passed).
    /// STATE ONLY — NEVER pixel content or frame data (the content
    /// policy, VideoPipeline).
    private static let log = Logger(
        subsystem: "com.pc-coherence.remotewindows",
        category: "VideoPresentation")

    /// Render `pixelBuffer` into the drawable with the aspect-fit
    /// letterbox transform (FR-04): the pure `VideoContentScale`
    /// transform maps (decoded frame size, content size) → fit rect in
    /// content POINTS; here it is converted to drawable PIXELS with a
    /// TOP-LEFT origin (Metal texture coordinates — AppKit's bottom-
    /// left points are y-flipped at the drawable edge). The drawable
    /// is cleared to BLACK so the letterbox bars (and the no-frame
    /// state) are black, never garbage.
    ///
    /// V7 (HI-BOX-NO-VIDEO-FIX-V7): every early return logs WHY (the
    /// pre-fix silent guards made the presentation failure invisible).
    /// Behavior is otherwise unchanged — the same guards in the same
    /// order, just individually instrumented.
    private func render(_ pixelBuffer: CVPixelBuffer) {
        guard let commandQueue else {
            Self.log.error("render: frame dropped — commandQueue nil (window=\(self.windowID, privacy: .public))")
            return
        }
        guard let pipelineState else {
            Self.log.error("render: frame dropped — pipelineState nil, render pipeline unavailable (window=\(self.windowID, privacy: .public))")
            return
        }
        guard let drawable = layer.nextDrawable() else {
            Self.log.error("render: frame dropped — CAMetalLayer produced no drawable (window=\(self.windowID, privacy: .public))")
            return
        }
        guard let textureCache else {
            Self.log.error("render: frame dropped — textureCache nil, no Metal device (window=\(self.windowID, privacy: .public))")
            return
        }
        // V7: the wrap now carries the CVReturn + the dims actually
        // passed, so this guard can log WHY a frame was dropped — the
        // pre-fix silent `else { return }` here is exactly what made
        // the blank window invisible (-6684 on every frame).
        let wrapped = VideoTextureWrap.wrap(pixelBuffer, cache: textureCache)
        guard let texture = wrapped.texture else {
            Self.log.error("render: frame dropped — texture wrap failed status=\(wrapped.status, privacy: .public) passedDims=\(wrapped.width, privacy: .public)x\(wrapped.height, privacy: .public) plane=\(wrapped.planeIndex, privacy: .public) bufferDims=\(CVPixelBufferGetWidth(pixelBuffer), privacy: .public)x\(CVPixelBufferGetHeight(pixelBuffer), privacy: .public) bufferFmt=0x\(String(CVPixelBufferGetPixelFormatType(pixelBuffer), radix: 16), privacy: .public) (window=\(self.windowID, privacy: .public))")
            return
        }

        let frameSize = CGSize(width: CVPixelBufferGetWidth(pixelBuffer),
                               height: CVPixelBufferGetHeight(pixelBuffer))
        let contentPt = contentPointSize
        // P7 (Area 8): the presentation transform — the aspect-fit
        // letterbox by DEFAULT (FR-04, unchanged), or the CENTERED
        // aspect-fill CROP when the window's crop mode is on. Crop is
        // CLIENT-PRESENTATION ONLY: no host pixels are cropped, the
        // host window is never resized, and no packet is sent.
        let fit = cropEnabled
            ? VideoContentScale.aspectFill(frameSize: frameSize,
                                           contentSize: contentPt)
            : VideoContentScale.aspectFit(frameSize: frameSize,
                                          contentSize: contentPt)
        guard let fit else {
            // The content is not laid out (zero-sized) yet: nothing to
            // fit. The next frame or redraw presents it — never a
            // distorted one. (V7: logged at debug — a benign transient
            // during window layout, unlike the failure paths above.)
            Self.log.debug("render: frame skipped — content not laid out (zero-sized), frame=\(Int(frameSize.width), privacy: .public)x\(Int(frameSize.height), privacy: .public) content=\(Int(contentPt.width), privacy: .public)x\(Int(contentPt.height), privacy: .public) (window=\(self.windowID, privacy: .public))")
            return
        }
        // Issues #7/#8 (HI-BOX-CLIENT-INPUT-FPS-FIX): retain the fit
        // the frame is ACTUALLY drawn into — the input path
        // inverse-maps captured coordinates through it.
        lastContentFit = fit
        // Content points → drawable pixels (per-axis ratios keep the
        // rect exact when the drawable size does not divide evenly).
        let drawablePx = layer.drawableSize
        let rx = contentPt.width > 0 ? drawablePx.width / contentPt.width : 1
        let ry = contentPt.height > 0 ? drawablePx.height / contentPt.height : 1
        // P7 (Area 8): the SOURCE UV rect the quad samples — the
        // centered visible sub-rect of the crop transform, normalized
        // + y-flipped into Metal texture space (top-left origin).
        // `sourceRect == nil` (aspect-fit letterbox) = the FULL
        // texture (0,0,1,1): sampling stays bit-identical to the
        // pre-P7 `uv = corner` path.
        let uvRect = VideoContentScale.sourceUVRect(of: fit,
                                                    frameSize: frameSize)
        var uniforms = VideoUniforms(
            fitRectPx: SIMD4(Float(fit.fitRect.minX * rx),
                             Float((contentPt.height - fit.fitRect.maxY) * ry),
                             Float(fit.fitRect.width * rx),
                             Float(fit.fitRect.height * ry)),
            drawablePx: SIMD2(Float(drawablePx.width),
                              Float(drawablePx.height)),
            sourceUV: SIMD4(Float(uvRect.minX), Float(uvRect.minY),
                            Float(uvRect.width), Float(uvRect.height)))
        guard let device else {
            Self.log.error("render: frame dropped — device nil (window=\(self.windowID, privacy: .public))")
            return
        }
        let uniformBuffer: (any MTLBuffer)? = withUnsafeBytes(of: &uniforms) {
            device.makeBuffer(bytes: $0.baseAddress!,
                              length: MemoryLayout<VideoUniforms>.stride,
                              options: [])
        }
        guard let uniformBuffer else {
            Self.log.error("render: frame dropped — uniform buffer allocation failed (window=\(self.windowID, privacy: .public))")
            return
        }

        let commandBuffer = commandQueue.makeCommandBuffer()
        guard let commandBuffer else {
            Self.log.error("render: frame dropped — command buffer allocation failed (window=\(self.windowID, privacy: .public))")
            return
        }
        let passDescriptor = MTLRenderPassDescriptor()
        // Black clear: the letterbox bars (and the region outside the
        // fit rect) are black — the documented fit mode, FR-04.
        passDescriptor.colorAttachments[0].loadAction = .clear
        passDescriptor.colorAttachments[0].clearColor = MTLClearColor(
            red: 0, green: 0, blue: 0, alpha: 1)
        passDescriptor.colorAttachments[0].storeAction = .store
        passDescriptor.colorAttachments[0].texture = drawable.texture
        guard let encoder = commandBuffer.makeRenderCommandEncoder(descriptor: passDescriptor)
        else {
            Self.log.error("render: frame dropped — render command encoder creation failed (window=\(self.windowID, privacy: .public))")
            return
        }
        encoder.setRenderPipelineState(pipelineState)
        encoder.setFragmentTexture(texture, index: 0)
        // The fit-rect uniform (vertex buffer 0 — the redesigned SDK
        // 27.2 Metal overlay exposes the batched
        // `setVertexBuffers(_:offsets:range:)`, not `setBytes`).
        encoder.setVertexBuffers([uniformBuffer], offsets: [0], range: 0..<1)
        // Keep the per-frame uniform buffer alive until the GPU is done
        // with it (the buffer is a Swift local — the completion handler
        // is the lifetime bridge).
        commandBuffer.addCompletedHandler { _ in _ = uniformBuffer }
        encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        encoder.endEncoding()
        commandBuffer.present(drawable)
        commandBuffer.commit()
    }

    // V7 (HI-BOX-NO-VIDEO-FIX-V7): the former private
    // `makeTexture(from:)` is gone — render() now calls
    // `VideoTextureWrap.wrap` directly (the same production path the
    // headless suite exercises) so the wrap's CVReturn + passed dims
    // are available for the drop logging above. The wrap lives in
    // RemoteWindowsCore/Video/VideoTextureWrap.swift and passes the
    // buffer's REAL source dimensions (the pre-fix (0,0,0) failed
    // -6684 on this SDK — the BLANK root cause).

    func close() {
        // Capture is disabled before the window goes away (task
        // RW-C-008): no event can outlive the surface.
        onInput = nil
        // The stale frame goes with the surface (FR-04): release the
        // retained last decoded pixel buffer.
        lastPixelBuffer = nil
        lastFrameSize = .zero
        // Issues #7/#8: the input geometry goes with it (no render
        // state outlives the surface).
        lastContentFit = nil
        window.close()
    }

    /// Update the window IN PLACE (idempotent upsert from a re-announce
    /// or `window_update`, RW-C-007): set the title and/or move/resize
    /// the CONTENT to the target screen-space rect. Never recreates the
    /// window — a re-announce must not produce a duplicate.
    func update(title: String? = nil, frame: NSRect? = nil) {
        if let title { window.title = title }
        if let frame {
            // P5 (D1e) reframe guard: never reframe while the window
            // is full-screen or mid-transition — frameRect(
            // forContentRect:) returns the bare content rect against a
            // borderless/full-screen window, resetting it (titlebar
            // loss + reposition) and corrupting the exit transition.
            // The title above is geometry-free and still applies.
            if let geometryReframeGuard, !geometryReframeGuard() {
                return
            }
            let contentRect = NSRect(origin: frame.origin,
                                     size: NSSize(width: max(frame.width, 320),
                                                  height: max(frame.height, 240)))
            // frameRect(forContentRect:) expands the rect to include
            // the title bar so the CONTENT (the captured surface) keeps
            // the Host-side size.
            window.setFrame(window.frameRect(forContentRect: contentRect),
                            display: true)
        }
    }

    /// Interaction block (Host-side modal dialog, Stage 3A): while
    /// blocked, a transparent hit-test-swallowing overlay covers the
    /// content view — the window stays visible but non-interactive.
    /// The overlay does NOT forward events to the Host (input routing
    /// is a separate, later task); it only BLOCKS. Idempotent.
    func setInteractionBlocked(_ blocked: Bool) {
        if blocked {
            guard interactionBlocker == nil,
                  let content = window.contentView else { return }
            let blocker = ModalInteractionBlockerView(frame: content.bounds)
            blocker.translatesAutoresizingMaskIntoConstraints = false
            // Added AFTER the Metal container → on top of it.
            content.addSubview(blocker)
            NSLayoutConstraint.activate([
                blocker.leadingAnchor.constraint(equalTo: content.leadingAnchor),
                blocker.trailingAnchor.constraint(equalTo: content.trailingAnchor),
                blocker.topAnchor.constraint(equalTo: content.topAnchor),
                blocker.bottomAnchor.constraint(equalTo: content.bottomAnchor),
            ])
            interactionBlocker = blocker
        } else {
            interactionBlocker?.removeFromSuperview()
            interactionBlocker = nil
        }
    }
}

/// Transparent content overlay that swallows every hit test (RW-C-007):
/// while a Host-side modal dialog is open, the blocked parent window
/// stays visible but non-interactive (Stage 3A: "prevent interaction
/// with a blocked modal parent").
final class ModalInteractionBlockerView: NSView {
    override func hitTest(_ point: NSPoint) -> NSView? {
        // `point` arrives in THIS view's coordinate system (the
        // framework converts before invoking a child's hitTest):
        // swallow every hit inside the bounds — nothing reaches the
        // video content view beneath.
        bounds.contains(point) ? self : nil
    }
}
