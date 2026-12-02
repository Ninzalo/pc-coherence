import AppKit
import CoreVideo
import Metal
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
    /// Interaction blocker over the content view while a Host-side
    /// modal dialog is open (RW-C-007); `nil` when unblocked.
    private var interactionBlocker: ModalInteractionBlockerView?

    /// Minimal fullscreen-quad shader (vertex ID → corner + UV).
    private static let mslSource = """
    #include <metal_stdlib>
    using namespace metal;

    struct VSOut {
        float4 position [[position]];
        float2 uv;
    };

    vertex VSOut vs_main(uint vid [[vertex_id]]) {
        VSOut out;
        float2 uv = float2(float(vid & 1), float(vid >> 1));
        out.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
        out.position.y = -out.position.y;
        out.uv = uv;
        return out;
    }

    fragment float4 fs_main(VSOut in [[stage_in]],
                            texture2d<float> tex [[texture(0)]]) {
        constexpr sampler s(coord::normalized, filter::linear);
        return tex.sample(s, in.uv);
    }
    """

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
        win.makeKeyAndOrderFront(nil)
    }

    /// Blit one decoded pixel buffer into the window (main thread).
    func present(pixelBuffer: CVPixelBuffer) {
        guard let commandQueue, let pipelineState,
              let drawable = layer.nextDrawable() else { return }
        guard let texture = makeTexture(from: pixelBuffer) else { return }

        let commandBuffer = commandQueue.makeCommandBuffer()
        guard let commandBuffer else { return }
        let passDescriptor = MTLRenderPassDescriptor()
        passDescriptor.colorAttachments[0].loadAction = .dontCare
        passDescriptor.colorAttachments[0].storeAction = .store
        passDescriptor.colorAttachments[0].texture = drawable.texture
        guard let encoder = commandBuffer.makeRenderCommandEncoder(descriptor: passDescriptor)
        else { return }
        encoder.setRenderPipelineState(pipelineState)
        encoder.setFragmentTexture(texture, index: 0)
        encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        encoder.endEncoding()
        commandBuffer.present(drawable)
        commandBuffer.commit()
    }

    /// Decode a pixel buffer into a Metal texture through the
    /// `CVMetalTextureCache` (the §9 decoder-output surface).
    /// SDK 27.2: the texture out-type is imported as `CVMetalTexture`
    /// (a `CVPixelBuffer` alias) and `CreateTextureFromImage` takes
    /// (width, height, planeIndex) = (0,0,0) to use source dimensions.
    private func makeTexture(from pixelBuffer: CVPixelBuffer) -> MTLTexture? {
        guard let textureCache else { return nil }
        var texture: CVMetalTexture?
        let attrs: CFDictionary? = nil
        let allocator: CFAllocator? = nil
        let status = CVMetalTextureCacheCreateTextureFromImage(
            allocator, textureCache, pixelBuffer, attrs,
            MTLPixelFormat.bgra8Unorm, 0, 0, 0, &texture)
        guard status == kCVReturnSuccess, let texture else { return nil }
        return CVMetalTextureGetTexture(texture)
    }

    func close() {
        // Capture is disabled before the window goes away (task
        // RW-C-008): no event can outlive the surface.
        onInput = nil
        window.close()
    }

    /// Update the window IN PLACE (idempotent upsert from a re-announce
    /// or `window_update`, RW-C-007): set the title and/or move/resize
    /// the CONTENT to the target screen-space rect. Never recreates the
    /// window — a re-announce must not produce a duplicate.
    func update(title: String? = nil, frame: NSRect? = nil) {
        if let title { window.title = title }
        if let frame {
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
