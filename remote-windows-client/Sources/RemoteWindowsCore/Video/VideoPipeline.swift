import Foundation
import CoreMedia
import CoreVideo
import QuartzCore
import VideoToolbox

/// Per-stream decode-path frame metrics (FR-06 client readout; task
/// RW-C-012): the DECODE FPS (frames decoded per second over a rolling
/// window), the QUEUE DEPTH (decoded frames buffered before display —
/// produced by the decoder, not yet presented), and the ARRIVAL→DISPLAY
/// LATENCY (the access unit's feed to the pipeline → its presentation,
/// ms).
///
/// Thread safety: `noteArrival` is called on the decode FEED thread
/// (task FIX-DECODE-OFF-MAIN: the feed runs on a dedicated background
/// SERIAL queue, NOT the main thread — VT backpressure must never
/// block the main runloop), `noteDecoded` on the VideoToolbox
/// output-handler thread, `noteDropped`/`notePresented` on the main
/// thread (the presentation hop), `noteFailed` on EITHER the decode
/// feed thread (pre-decode rejections) or the main thread (resolution
/// path), and `snapshot` on any thread — every mutation takes the lock
/// (content-free: timestamps and counters only, never pixels or
/// payloads).
///
/// Accounting (in feed order — the VT session resolves fed frames in
/// order): each fed access unit `noteArrival`-pushes its arrival
/// timestamp; the frame's resolution pops the OLDEST arrival:
/// `notePresented` (presented — the latency = present − arrival),
/// `noteDropped` (decoder backpressure drop), or `noteFailed` (decode
/// error / rejected before decode). The latency is measured only for
/// PRESENTED frames (a dropped frame has no display instant). The
/// arrivals FIFO is defensively capped (a desync — e.g. a feed whose
/// resolution is never delivered — cannot grow it unboundedly).
public final class FrameMetricsTracker {
    /// One snapshot of the stream's frame metrics.
    public struct Snapshot: Equatable {
        /// The client's DECODE FPS: successful decodes (pixel buffers
        /// produced) within the rolling `windowMs`, as a rate per
        /// second (0.0 = nothing decoded in the window).
        public var decodedFps: Double
        /// The QUEUE DEPTH: decoded frames buffered before display
        /// (produced by the decoder, not yet presented).
        public var queueDepth: Int
        /// The latest ARRIVAL→DISPLAY latency in ms (a presented
        /// frame); `nil` = nothing presented yet.
        public var lastArrivalToDisplayMs: Int64?

        public init(decodedFps: Double, queueDepth: Int,
                    lastArrivalToDisplayMs: Int64?) {
            self.decodedFps = decodedFps
            self.queueDepth = queueDepth
            self.lastArrivalToDisplayMs = lastArrivalToDisplayMs
        }
    }

    /// Defensive cap on the arrivals FIFO (a desync cannot grow it
    /// unboundedly; the oldest arrivals are discarded).
    private let maxPendingArrivals = 4096

    private let windowMs: Int64
    private let lock = NSLock()
    /// Arrivals of fed-but-unresolved frames (feed order) — the basis
    /// of the latency + the desync defense.
    private var arrivals: [Int64] = []
    /// Decode-completion (present) timestamps, pruned to the rolling
    /// window — the basis of the decode FPS.
    private var presentTimes: [Int64] = []
    /// Decoded but not yet presented (the queue depth).
    private var decodedNotPresented = 0
    private var lastLatencyMs: Int64?

    /// `windowMs` = the rolling decode-FPS window (the host's measured
    /// rate uses a 2 s window — mirrored client-side).
    public init(windowMs: Int64 = 2_000) {
        self.windowMs = windowMs
    }

    /// One access unit was FED to the decoder (arrival; the decode
    /// feed thread — task FIX-DECODE-OFF-MAIN).
    public func noteArrival(atMs: Int64) {
        lock.lock(); defer { lock.unlock() }
        arrivals.append(atMs)
        if arrivals.count > maxPendingArrivals {
            arrivals.removeFirst(arrivals.count - maxPendingArrivals)
        }
    }

    /// The decoder PRODUCED a pixel buffer (decode complete; the
    /// VideoToolbox output-handler thread). The frame enters the
    /// decoded-not-presented queue + the rolling decode-FPS window.
    public func noteDecoded(atMs: Int64) {
        lock.lock(); defer { lock.unlock() }
        decodedNotPresented += 1
        presentTimes.append(atMs)
        prunePresentLocked(nowMs: atMs)
    }

    /// A produced frame was PRESENTED (main thread): it leaves the
    /// queue; its arrival (the OLDEST unresolved) yields the latency.
    public func notePresented(atMs: Int64) {
        lock.lock(); defer { lock.unlock() }
        if decodedNotPresented > 0 { decodedNotPresented -= 1 }
        if let arrival = arrivals.first {
            arrivals.removeFirst()
            lastLatencyMs = atMs - arrival
        }
    }

    /// A fed frame was DROPPED by the decoder (backpressure; main
    /// thread): it resolves without display (no latency, no queue).
    public func noteDropped(atMs: Int64) {
        lock.lock(); defer { lock.unlock() }
        _ = atMs
        if !arrivals.isEmpty { arrivals.removeFirst() }
    }

    /// A fed frame FAILED (decode error / rejected before decode; main
    /// thread): it resolves without display (no latency, no queue).
    public func noteFailed(atMs: Int64) {
        lock.lock(); defer { lock.unlock() }
        _ = atMs
        if !arrivals.isEmpty { arrivals.removeFirst() }
    }

    /// The current snapshot (any thread; `nowMs` = the caller's clock
    /// — the decode-FPS window is pruned against it).
    public func snapshot(atMs nowMs: Int64) -> Snapshot {
        lock.lock(); defer { lock.unlock() }
        prunePresentLocked(nowMs: nowMs)
        let windowSeconds = Double(windowMs) / 1000.0
        let fps = windowSeconds > 0
            ? Double(presentTimes.count) / windowSeconds
            : 0.0
        return Snapshot(decodedFps: fps,
                        queueDepth: decodedNotPresented,
                        lastArrivalToDisplayMs: lastLatencyMs)
    }

    private func prunePresentLocked(nowMs: Int64) {
        let cutoff = nowMs - windowMs
        while let first = presentTimes.first, first <= cutoff {
            presentTimes.removeFirst()
        }
    }
}

/// Decode-side sink for decoded pixels (task RW-C-006). The GUI app's
/// `VideoSurfaceView` (App target, NSWindow + CAMetalLayer) conforms to
/// this; the headless `RemoteWindowsMediaProbe` passes `nil` — decode
/// and counter accounting run without any display (the
/// `VTDecompressionSession` is display-independent).
public protocol VideoFrameSink: AnyObject {
    /// Present one decoded pixel buffer (main thread).
    func present(pixelBuffer: CVPixelBuffer)
    /// Release the sink's resources (main thread).
    func close()
}

/// Per-stream H.264 decode (PROTOCOL §9.1/§9.5): one
/// `VTDecompressionSession` per `window_id`, fed with the decrypted
/// H.264 NAL payloads delivered by `MediaChannel`, rendered through the
/// stream's `VideoFrameSink`.
///
/// Lives in `RemoteWindowsCore` (moved from the App target by RW-C-006)
/// so the headless `RemoteWindowsMediaProbe` executable can reuse the
/// exact production decode pipeline without GUI coupling. Display-
/// independent: pixel presentation is delegated to the sink; with a
/// `nil` sink the pipeline decodes and counts only.
///
/// The wire payload is Annex-B (start-code delimited) NAL units. The
/// Host's first packet on a stream MUST be a keyframe (§9.5); the
/// SPS/PPS parameter sets travel in-band in that access unit, so the
/// pipeline extracts them from the first keyframe before creating the
/// session. The VideoToolbox session is configured as AVCC
/// (`NALUnitHeaderLength = 4`), so each access unit is converted
/// Annex-B → AVCC (4-byte big-endian length prefixes) before decoding.
///
/// A keyframe after a gap triggers a decoder reset via the
/// `resetDecoderBeforeDecoding` sample attachment (the successor of
/// `VTDecompressionSessionFlush`) so the session can restart decoding
/// cleanly (§9.4 resync).
///
/// API notes (macOS 27.2 CLT SDK): the classic C VideoToolbox/CoreMedia
/// entry points are used (macOS 10.7–10.15 availability — the package
/// deploys to macOS 13): `VTDecompressionSessionCreate` with a null
/// output-callback record + `VTDecompressionSessionDecodeFrame` with a
/// per-decode `outputHandler` block (the macOS 14+ completion-handler
/// overload and the macOS 26+ `CMMutableDataBlockBuffer` value API are
/// not used). The H.264 format description is created with the Swift
/// `CMVideoFormatDescription(h264ParameterSets:)` initializer
/// (macOS 10.15).
///
/// Content policy: frame payloads are never logged; only counters
/// (decoded/dropped/decode-error) and stream IDs are tracked.
/// Decoded pixels are delivered on the main thread.
///
/// Decoder selection (task FIX-DECODE-THROUGHPUT-P1): the DEFAULT is
/// SOFTWARE decode — `VTDecompressionSessionCreate` receives a
/// decoderSpecification setting
/// `kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder`
/// to false. The macOS AppleAVD/VTDecoderXPCService hardware path is
/// pathological on this build (0.13-19 fps, 14-21 s warmup, 40 s blocks;
/// the P0 off-main feed was a workaround for its backpressure), while
/// software decode measured 29.35 fps @1280x666, first decode 68-137 ms,
/// 0 errors, 300/300 32BGRA presented — 7.8x faster with 10-16x headroom
/// at ~6% of one core. Escape hatch: env var `REMOTEWINDOWS_FORCE_HW_DECODE`
/// = `1` restores the VT default (nil specification = hardware-preferred).
public final class VideoPipeline {
    /// One stream's decode state + counters.
    final class StreamSession {
        let windowID: String
        var session: VTDecompressionSession?
        var formatDescription: CMVideoFormatDescription?
        /// Decoded frames delivered to the render callback.
        private(set) var decodedFrameCount: UInt64 = 0
        /// Frames dropped by the decoder (backpressure).
        private(set) var droppedFrameCount: UInt64 = 0
        /// Decoder-reported errors (never a crash, FR-13).
        private(set) var decodeErrorCount: UInt64 = 0
        /// Task FIX-DECODE-THROUGHPUT-P1 (approach (b)): set by
        /// `register()` when a re-announce (DPI/surface change) RELEASES
        /// the VT session of an EXISTING stream. The release is correct —
        /// at register-time the client cannot know the new format
        /// (SPS/PPS arrive in-band with the next keyframe, §9.5) and a
        /// re-announce always carries a geometry/format change — so the
        /// pre-keyframe P-frames are genuinely undecodable; the DEFECT was
        /// only the misleading count (the 0->7->35->92 error staircase).
        /// While set, those frames hitting the §9.5 keyframe gate are
        /// reclassified as AWAITING-KEYFRAME (counted in
        /// `awaitingKeyframeCount`, still resolved via noteFailed for
        /// FR-06 FIFO hygiene) instead of `decodeErrorCount`. Cleared on
        /// successful session creation. UNSET on fresh sessions (first
        /// register / `resetDecoders`) — a mid-GOP P on a genuinely fresh
        /// session STILL counts as a decode error (MediaReconnectSuite).
        var awaitingKeyframe = false
        /// Pre-keyframe P-frames reclassified as awaiting-keyframe
        /// (see `awaitingKeyframe`).
        private(set) var awaitingKeyframeCount: UInt64 = 0
        /// `frame_seq` of the last frame FED to the decoder (nil = none).
        var lastFedFrameSeq: UInt32?
        /// FR-06 readout metrics (task RW-C-012): decode FPS + queue
        /// depth + arrival→display latency (the pipeline's clock).
        let metrics: FrameMetricsTracker

        init(windowID: String) {
            self.windowID = windowID
            self.metrics = FrameMetricsTracker()
        }

        func noteDecoded() { decodedFrameCount += 1 }
        func noteDropped() { droppedFrameCount += 1 }
        func noteDecodeError() { decodeErrorCount += 1 }
        /// Task FIX-DECODE-THROUGHPUT-P1: a pre-keyframe P-frame on a
        /// re-announce-released session (see `awaitingKeyframe`).
        func noteAwaitingKeyframe() { awaitingKeyframeCount += 1 }
        func noteDecodedOrNothing(dropped: Bool, isError: Bool) {
            if dropped { noteDropped() }
            if isError { noteDecodeError() }
            if !dropped && !isError { noteDecoded() }
        }
    }

    /// Snapshot of one stream's decode counters (RW-C-006: exposed so
    /// the headless probe can report them; content-free by design —
    /// counters only, no pixels, no payloads).
    public struct StreamMetrics: Equatable {
        public let windowID: String
        public var decodedFrameCount: UInt64
        public var droppedFrameCount: UInt64
        public var decodeErrorCount: UInt64
        /// Task FIX-DECODE-THROUGHPUT-P1 (approach (b)): pre-keyframe
        /// P-frames reclassified as AWAITING-KEYFRAME after a re-announce
        /// released the VT session — NOT decode errors (content-free counter).
        public var awaitingKeyframeCount: UInt64

        public init(windowID: String, decodedFrameCount: UInt64,
                    droppedFrameCount: UInt64, decodeErrorCount: UInt64,
                    awaitingKeyframeCount: UInt64 = 0) {
            self.windowID = windowID
            self.decodedFrameCount = decodedFrameCount
            self.droppedFrameCount = droppedFrameCount
            self.decodeErrorCount = decodeErrorCount
            self.awaitingKeyframeCount = awaitingKeyframeCount
        }
    }

    /// One stream's FR-06 frame metrics snapshot (task RW-C-012) —
    /// the decode pipeline's measured decode rate, queue depth, and
    /// arrival→display latency for the readout / automatic policy.
    public struct FrameMetricsSnapshot: Equatable {
        public let windowID: String
        /// The client's decode FPS (rolling 2 s window).
        public var decodedFps: Double
        /// The queue depth (decoded frames buffered before display).
        public var queueDepth: Int
        /// The latest arrival→display latency in ms (nil = none yet).
        public var lastArrivalToDisplayMs: Int64?

        public init(windowID: String, decodedFps: Double, queueDepth: Int,
                    lastArrivalToDisplayMs: Int64?) {
            self.windowID = windowID
            self.decodedFps = decodedFps
            self.queueDepth = queueDepth
            self.lastArrivalToDisplayMs = lastArrivalToDisplayMs
        }
    }

    private let lock = NSLock()
    private var sessions: [String: StreamSession] = [:]
    private var sinks: [String: VideoFrameSink] = [:]
    /// Monotonic ms clock for the FR-06 frame metrics (task RW-C-012;
    /// `CACurrentMediaTime` — immune to wall-clock steps). Injectable
    /// for tests; the default is the production clock.
    private let clock: () -> Int64

    public init(clock: @escaping () -> Int64 = {
        Int64(CACurrentMediaTime() * 1000)
    }) {
        self.clock = clock
    }

    // MARK: Public counters (RW-C-006)

    /// Number of registered streams.
    public var registeredStreamCount: Int {
        lock.lock(); defer { lock.unlock() }
        return sessions.count
    }

    /// One metrics snapshot per registered window, sorted by windowID.
    /// Safe to call from any thread (snapshot under the pipeline lock).
    public func metrics() -> [StreamMetrics] {
        lock.lock(); defer { lock.unlock() }
        return sessions.values
            .sorted { $0.windowID < $1.windowID }
            .map { StreamMetrics(windowID: $0.windowID,
                                 decodedFrameCount: $0.decodedFrameCount,
                                 droppedFrameCount: $0.droppedFrameCount,
                                 decodeErrorCount: $0.decodeErrorCount,
                                 awaitingKeyframeCount: $0.awaitingKeyframeCount) }
    }

    /// FR-06 readout (task RW-C-012): one frame-metrics snapshot per
    /// registered window (decode FPS + queue depth + latest
    /// arrival→display latency), sorted by windowID. The AppController
    /// feeds these to the `FrameRateControlModel` (automatic policy +
    /// the stats line) at 1 Hz; the headless probe reports them.
    /// Safe to call from any thread (snapshot under the pipeline lock).
    public func frameMetrics() -> [FrameMetricsSnapshot] {
        lock.lock(); defer { lock.unlock() }
        let now = clock()
        return sessions.values
            .sorted { $0.windowID < $1.windowID }
            .map { session in
                let snap = session.metrics.snapshot(atMs: now)
                return FrameMetricsSnapshot(
                    windowID: session.windowID,
                    decodedFps: snap.decodedFps,
                    queueDepth: snap.queueDepth,
                    lastArrivalToDisplayMs: snap.lastArrivalToDisplayMs)
            }
    }

    // MARK: Stream lifecycle

    /// Register (or re-register) a stream: frees any previous session
    /// for the window (re-registration = fresh decode state, §9.5) and
    /// installs the presentation sink. `nil` sink = decode-only (the
    /// headless probe): counters still update, nothing is presented.
    /// A re-announce (e.g. window resize) replaces the sink — the old
    /// one is closed, never leaked.
    @discardableResult
    public func register(windowID: String, surface: VideoFrameSink? = nil) -> Bool {
        lock.lock()
        let existing = sessions[windowID]
        let session = existing ?? StreamSession(windowID: windowID)
        if existing == nil { sessions[windowID] = session }
        if let existing {
            // Task FIX-DECODE-THROUGHPUT-P1: a re-announce releases the
            // VT session below — mark the stream AWAITING-KEYFRAME so the
            // pre-keyframe P-frames are reclassified instead of counted as
            // decode errors (the error staircase was a misleading count,
            // not a decoder fault).
            existing.awaitingKeyframe = true
        }
        let oldSink = sinks[windowID]
        sinks[windowID] = surface
        lock.unlock()
        if let existing { releaseSession(existing) }
        if let oldSink, oldSink !== surface { oldSink.close() }
        return true
    }

    /// Remove a stream: release the `VTDecompressionSession` and the
    /// sink (idempotent).
    public func remove(windowID: String) {
        lock.lock()
        let session = sessions.removeValue(forKey: windowID)
        let sink = sinks.removeValue(forKey: windowID)
        lock.unlock()
        releaseSession(session)
        sink?.close()
    }

    /// Release every stream (signaling disconnect/reset).
    public func removeAll() {
        lock.lock()
        let toRelease = Array(sessions.values)
        sessions.removeAll()
        let sinkList = Array(sinks.values)
        sinks.removeAll()
        lock.unlock()
        for session in toRelease { releaseSession(session) }
        for sink in sinkList { sink.close() }
    }

    /// Release one stream's VideoToolbox objects (takes the lock).
    private func releaseSession(_ session: StreamSession?) {
        guard let session else { return }
        lock.lock()
        session.session = nil
        session.formatDescription = nil
        lock.unlock()
    }

    /// Reset EVERY stream's decode state WITHOUT touching the sinks
    /// (the video NSWindows + their held last frame stay up — the
    /// media auto-reconnect, task RW-C-015): each stream gets a FRESH
    /// `StreamSession` (fresh decode counters + fresh FR-06 metrics,
    /// `session = nil` — ready for the re-connection's FIRST packet,
    /// which MUST be a keyframe, §9.5; no mid-GOP resume). The old
    /// `VTDecompressionSession`s are released; the sinks are NOT
    /// closed (unlike `remove`, which tears the window down).
    ///
    /// Thread contract (task FIX-DECODE-OFF-MAIN): `resetDecoders`
    /// takes the pipeline lock and releases the OLD sessions OUTSIDE
    /// it, so it is safe to call while a feed is in flight on the
    /// decode queue — a decode completion that lands after the reset
    /// settles on the OLD (released) session it was fed against (the
    /// output handler captures the fed `StreamSession`, never
    /// re-looks-up by windowID). Called from the main thread (the
    /// media reconnect path); unlike `feed`, it touches no VT session
    /// beyond releasing it.
    public func resetDecoders() {
        lock.lock()
        let old = sessions
        for (windowID, _) in old {
            sessions[windowID] = StreamSession(windowID: windowID)
        }
        lock.unlock()
        for session in old.values { releaseSession(session) }
    }

    // MARK: Feed (called on the decode feed thread — a dedicated
    // background SERIAL queue owned by the caller, task
    // FIX-DECODE-OFF-MAIN; NOT the main thread)

    /// Feed one decrypted H.264 Annex-B access unit to the stream.
    ///
    /// Thread contract (task FIX-DECODE-OFF-MAIN): `feed` is designed
    /// to be called from a SINGLE dedicated background serial queue
    /// (AppController's `decodeQueue`), NOT from the main thread —
    /// `VTDecompressionSessionDecodeFrame` applies synchronous
    /// backpressure (it blocked the feeding thread 7-24 s per frame
    /// under the slow AppleAVD HW decoder), so a main-thread feed
    /// freezes the main runloop. All pipeline state is guarded by the
    /// pipeline lock + the per-tracker metrics locks (no lock is held
    /// across the DecodeFrame call), so an off-main feed is safe;
    /// frame ORDERING is the caller's responsibility — the serial
    /// queue preserves it. Presentation stays on the main thread (the
    /// output handler's `noteDecode` hop).
    public func feed(windowID: String, payload: Data, isKeyframe: Bool,
                     frameSeq: UInt32) {
        lock.lock()
        guard let session = sessions[windowID] else {
            lock.unlock()
            return
        }
        // FR-06 (task RW-C-012): the arrival instant of this access
        // unit — the latency/queue accounting starts here (every fed
        // frame is resolved exactly once downstream: presented,
        // dropped, or failed).
        session.metrics.noteArrival(atMs: clock())
        if session.session == nil {
            // Waiting for the first keyframe (MUST be the first packet,
            // §9.5): extract the in-band SPS/PPS and start the session.
            lock.unlock()
            startIfPossible(session, firstKeyframePayload: payload,
                            isKeyframe: isKeyframe, frameSeq: frameSeq)
            return
        }
        let resetNeeded = isKeyframe
            && session.lastFedFrameSeq.map { frameSeq != $0 &+ 1 } ?? true
        lock.unlock()
        feedFrame(session, payload: payload, frameSeq: frameSeq,
                  resetDecoder: resetNeeded)
    }

    // MARK: VideoToolbox plumbing

    /// The `VTDecompressionSessionCreate` decoderSpecification for a new
    /// session (task FIX-DECODE-THROUGHPUT-P1).
    ///
    /// Default (env var unset): SOFTWARE decode — the specification sets
    /// `kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder`
    /// to false. The macOS AppleAVD/VTDecoderXPCService hardware path is
    /// pathological on this build (0.13-19 fps, 14-21 s warmup, 40 s
    /// blocks — the P0 off-main feed was a workaround for its
    /// backpressure); software decode measured 29.35 fps @1280x666, first
    /// decode 68-137 ms, 0 errors, 300/300 32BGRA presented (7.8x faster,
    /// 10-16x headroom, ~6% of one core).
    ///
    /// Escape hatch: `REMOTEWINDOWS_FORCE_HW_DECODE` = `1` restores the VT
    /// default (nil specification = hardware-preferred) for A/B
    /// measurement of the hardware path. The environment is injectable so
    /// the contract is unit-pinnable.
    static func decoderSpecification(environment: [String: String] = ProcessInfo.processInfo.environment) -> CFDictionary? {
        guard environment["REMOTEWINDOWS_FORCE_HW_DECODE"] != "1" else {
            return nil  // VT default = hardware-preferred (escape hatch)
        }
        return [
            kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder:
                kCFBooleanFalse as Any,
        ] as CFDictionary
    }

    private func startIfPossible(_ session: StreamSession,
                                 firstKeyframePayload: Data,
                                 isKeyframe: Bool, frameSeq: UInt32) {
        guard isKeyframe else {
            // Protocol violation (the first packet MUST be a keyframe,
            // §9.5): count it, keep waiting — never a crash (FR-13).
            //
            // Task FIX-DECODE-THROUGHPUT-P1 (approach (b)): when the
            // session was RELEASED by a re-announce (register-on-existing,
            // `awaitingKeyframe` set), the frame is reclassified as
            // AWAITING-KEYFRAME — NOT a decode error: the release is
            // correct (the new format's SPS/PPS arrive in-band with the
            // next keyframe), so these P-frames are genuinely
            // undecodable; only the old count was the defect. Fresh
            // sessions (first register / resetDecoders) leave the flag
            // UNSET — a mid-GOP P there STILL counts as a decode error
            // (the MediaReconnectSuite contract). Either way the frame
            // is resolved exactly once (FR-06 FIFO).
            lock.lock()
            if session.awaitingKeyframe {
                session.noteAwaitingKeyframe()
            } else {
                session.noteDecodeError()
            }
            session.metrics.noteFailed(atMs: clock()) // FR-06 FIFO
            lock.unlock()
            return
        }
        // The SPS/PPS travel in-band in the first access unit.
        let nal = Self.parseNalUnits(firstKeyframePayload)
        guard let sps = nal.sps, let pps = nal.pps else {
            lock.lock()
            session.noteDecodeError()
            session.metrics.noteFailed(atMs: clock()) // FR-06 FIFO
            lock.unlock()
            return
        }
        guard let formatDescription = Self.makeFormatDescription(sps: sps, pps: pps)
        else {
            lock.lock()
            session.noteDecodeError()
            session.metrics.noteFailed(atMs: clock()) // FR-06 FIFO
            lock.unlock()
            return
        }
        var vtSession: VTDecompressionSession?
        // Classic C create (macOS 10.8): null output-callback record —
        // frames are emitted through the per-decode `outputHandler`
        // block below.
        // V7 COLOR FIX (HI-BOX-NO-VIDEO-FIX-V7, approach A): request
        // 32BGRA output so the decoder emits a SINGLE-PLANE BGRA
        // buffer that the presentation path's single bgra8Unorm
        // texture + shader samples correctly. With nil attributes the
        // HW decoder emits its native YUV 420v (two planes) and the
        // bgra8Unorm wrap misreads the Y luma plane as BGRA (garbled/
        // gray "video" even when the wrap succeeds). Verified on this
        // machine (macOS 27.2 CLT): with these attributes the session
        // creates (noErr) and the decode output IS 32BGRA
        // (0x42475241); with nil it is 420v (0x34323076) — pinned by
        // VideoPresentationSuite.vtDecodeOutputIsBGRAMatching...
        let imageBufferAttributes: CFDictionary = [
            kCVPixelBufferPixelFormatTypeKey as String:
                NSNumber(value: Int(kCVPixelFormatType_32BGRA)),
        ] as CFDictionary
        // Task FIX-DECODE-THROUGHPUT-P1: software decode by default
        // (decoderSpecification sets EnableHardwareAcceleratedVideoDecoder
        // = false; nil spec = the pathological AppleAVD HW path — see
        // `decoderSpecification(environment:)`).
        let status = VTDecompressionSessionCreate(
            allocator: nil, formatDescription: formatDescription,
            decoderSpecification: VideoPipeline.decoderSpecification(),
            imageBufferAttributes: imageBufferAttributes,
            outputCallback: nil,
            decompressionSessionOut: &vtSession)
        guard status == noErr, let vtSession else {
            lock.lock()
            session.noteDecodeError()
            session.metrics.noteFailed(atMs: clock()) // FR-06 FIFO
            lock.unlock()
            return
        }
        lock.lock()
        session.session = vtSession
        session.formatDescription = formatDescription
        // Task FIX-DECODE-THROUGHPUT-P1: the next keyframe arrived —
        // the awaiting-keyframe state is over.
        session.awaitingKeyframe = false
        lock.unlock()
        // The same payload starts the stream: feed it now.
        feedFrame(session, payload: firstKeyframePayload, frameSeq: frameSeq,
                  resetDecoder: true)
    }

    private static func makeFormatDescription(sps: Data, pps: Data)
        -> CMVideoFormatDescription? {
        // NALUnitHeaderLength 4 = AVCC (4-byte length prefixes). The
        // Annex-B → AVCC conversion happens per access unit in
        // `annexBToAVCC`; 0 (raw) is not accepted by the macOS 27
        // overlay's initializer.
        do {
            return try CMVideoFormatDescription(
                h264ParameterSets: [sps, pps], nalUnitHeaderLength: 4)
        } catch {
            return nil
        }
    }

    /// Feed one access unit to the VT session. Builds the sample
    /// buffer (AVCC payload + one timing entry) and starts the decode;
    /// the output handler routes the result (frame or error counters +
    /// main-thread presentation).
    private func feedFrame(_ session: StreamSession, payload: Data,
                           frameSeq: UInt32, resetDecoder: Bool) {
        lock.lock()
        guard let vtSession = session.session,
              let formatDescription = session.formatDescription else {
            lock.unlock()
            // Defensive: the session was released concurrently (the
            // stream is being torn down) — the fed frame will never
            // be resolved; settle the FR-06 FIFO hygiene.
            session.metrics.noteFailed(atMs: clock())
            return
        }
        lock.unlock()

        let avcc = Self.annexBToAVCC(payload)
        guard !avcc.isEmpty else {
            lock.lock()
            session.noteDecodeError()
            session.metrics.noteFailed(atMs: clock()) // FR-06 FIFO
            lock.unlock()
            return
        }

        // Own the AVCC bytes in a malloc'd block; the block buffer takes
        // ownership and frees it via the default allocator on release
        // (classic CMBlockBufferCreateWithMemoryBlock semantics).
        let memory = UnsafeMutableRawPointer.allocate(
            byteCount: avcc.count, alignment: 16)
        avcc.withUnsafeBytes {
            memory.copyMemory(from: $0.baseAddress!, byteCount: avcc.count)
        }
        var blockBuffer: CMBlockBuffer?
        let bufferStatus = CMBlockBufferCreateWithMemoryBlock(
            allocator: nil, memoryBlock: memory, blockLength: avcc.count,
            blockAllocator: kCFAllocatorDefault, customBlockSource: nil,
            offsetToData: 0, dataLength: avcc.count, flags: 0,
            blockBufferOut: &blockBuffer)
        guard bufferStatus == noErr, let blockBuffer else {
            memory.deallocate()
            lock.lock()
            session.noteDecodeError()
            session.metrics.noteFailed(atMs: clock()) // FR-06 FIFO
            lock.unlock()
            return
        }

        var timing = CMSampleTimingInfo()
        timing.duration = CMTime(value: 1, timescale: 30)
        timing.presentationTimeStamp =
            CMTime(value: Int64(frameSeq), timescale: 30)
        timing.decodeTimeStamp = .invalid
        var sampleSizes = [avcc.count]
        var sampleBuffer: CMSampleBuffer?
        let sampleStatus = CMSampleBufferCreate(
            allocator: nil, dataBuffer: blockBuffer, dataReady: true,
            makeDataReadyCallback: nil, refcon: nil,
            formatDescription: formatDescription,
            sampleCount: 1, sampleTimingEntryCount: 1,
            sampleTimingArray: &timing,
            sampleSizeEntryCount: 1, sampleSizeArray: &sampleSizes,
            sampleBufferOut: &sampleBuffer)
        guard sampleStatus == noErr, let sampleBuffer else {
            lock.lock()
            session.noteDecodeError()
            session.metrics.noteFailed(atMs: clock()) // FR-06 FIFO
            lock.unlock()
            return
        }
        if resetDecoder {
            // Successor of VTDecompressionSessionFlush: reset before
            // decoding this sample (gap resync, §9.4).
            sampleBuffer.attachments[.resetDecoderBeforeDecoding] =
                .shouldPropagate(kCFBooleanTrue as Any)
        }

        lock.lock()
        session.lastFedFrameSeq = frameSeq
        lock.unlock()

        var infoFlags: VTDecodeInfoFlags = []
        let status = VTDecompressionSessionDecodeFrame(
            vtSession, sampleBuffer: sampleBuffer, flags: VTDecodeFrameFlags(),
            infoFlagsOut: &infoFlags,
            outputHandler: { [weak self, session] status, flags, imageBuffer, _, _ in
                let dropped = flags.contains(.frameDropped)
                let isError = status != noErr
                if imageBuffer != nil, !dropped, !isError {
                    // FR-06 (task RW-C-012): DECODE COMPLETION (the
                    // VideoToolbox output-handler thread) — the frame
                    // enters the decoded-not-presented queue + the
                    // decode-FPS window. The queue grows while the
                    // main thread is behind (the backlog of the
                    // main-thread hop below) — the backpressure
                    // signal the automatic policy consumes.
                    session.metrics.noteDecoded(atMs: self?.nowMs ?? 0)
                }
                guard let self else { return }
                if imageBuffer != nil || dropped || isError {
                    // Attribute the resolution to the SESSION THAT WAS
                    // FED (captured), never a by-windowID re-lookup:
                    // a decode completion that lands AFTER a
                    // `resetDecoders()` (media auto-reconnect,
                    // RW-C-015) must settle on the OLD (released)
                    // session, not pollute the fresh session's
                    // counters (the re-connection starts on a
                    // keyframe, §9.5).
                    DispatchQueue.main.async {
                        self.noteDecode(session: session,
                                        pixelBuffer: imageBuffer,
                                        dropped: dropped, isError: isError)
                    }
                }
            })
        if status != noErr {
            lock.lock()
            session.noteDecodeError()
            // A synchronous DecodeFrame failure is resolved here — the
            // outputHandler is NOT called (FR-06 FIFO hygiene).
            session.metrics.noteFailed(atMs: clock())
            lock.unlock()
        }
    }

    // MARK: Result routing (main thread)

    /// One access unit's DECODE RESOLUTION (main thread): update the
    /// counters + the FR-06 metrics (the fed frame is settled —
    /// presented, dropped, or failed) and present the pixels.
    ///
    /// Takes the FED `StreamSession` (captured at feed time) rather
    /// than re-looking up by `windowID`: after a `resetDecoders()`
    /// (media auto-reconnect, RW-C-015) the window maps to a FRESH
    /// session, so a late completion must settle on the OLD session
    /// that was actually fed (RW-C-015: the re-connection's counters
    /// must count only the re-connection's frames — the first of
    /// which is the keyframe, §9.5). The sink is still resolved by
    /// window (sinks are NOT replaced by `resetDecoders`).
    private func noteDecode(session: StreamSession, pixelBuffer: CVPixelBuffer?,
                            dropped: Bool, isError: Bool) {
        let windowID = session.windowID
        lock.lock()
        let sink = sinks[windowID]
        session.noteDecodedOrNothing(dropped: dropped, isError: isError)
        // FR-06 (task RW-C-012): settle the frame's arrival (the
        // OLDEST unresolved, feed order). The present timestamp is
        // taken just before the actual present call — same main-thread
        // tick (the latency is measured arrival → display).
        let now = clock()
        if dropped {
            session.metrics.noteDropped(atMs: now)
        } else if isError {
            session.metrics.noteFailed(atMs: now)
        } else {
            session.metrics.notePresented(atMs: now)
        }
        lock.unlock()
        guard !dropped, !isError, let pixelBuffer else { return }
        sink?.present(pixelBuffer: pixelBuffer)
    }

    /// The FR-06 metrics clock (monotonic ms).
    private var nowMs: Int64 { clock() }

    // MARK: NAL parsing (test surface)

    struct ParsedNAL {
        var sps: Data?
        var pps: Data?
        var hasIDR: Bool
    }

    /// Split an Annex-B access unit into NAL units; returns the SPS
    /// (type 7) and PPS (type 8) payloads, and whether an IDR (type 5)
    /// or non-IDR (type 1) slice is present.
    static func parseNalUnits(_ payload: Data) -> ParsedNAL {
        var result = ParsedNAL(hasIDR: false)
        var bytes = [UInt8](payload)
        // Normalize EVERY 4-byte start code (0x00000001) to 3-byte
        // (0x000001): the 3-byte scan below matches the LAST 3 bytes of
        // a 4-byte code, which would otherwise leave the code's leading
        // zero inside the preceding NAL — corrupting the SPS/PPS the
        // format description is built from (the host's encoder emits
        // 4-byte start codes; RW-C-006). Emulation prevention makes an
        // in-band 0x00000001 impossible, so every occurrence is a
        // genuine start code.
        var scan = 0
        while scan + 3 < bytes.count {
            if bytes[scan] == 0 && bytes[scan + 1] == 0
                && bytes[scan + 2] == 0 && bytes[scan + 3] == 1 {
                bytes.remove(at: scan + 2)
            }
            scan += 1
        }
        var current: [UInt8]?
        var type: UInt8 = 0
        func commit() {
            guard let nal = current else { return }
            switch type {
            case 7: result.sps = Data(nal)
            case 8: result.pps = Data(nal)
            case 1, 5: result.hasIDR = true
            default: break
            }
            current = nil
        }
        var i = 0
        while i < bytes.count {
            if i + 2 < bytes.count && bytes[i] == 0 && bytes[i + 1] == 0
                && bytes[i + 2] == 1 {
                commit()
                i += 3
                if i < bytes.count {
                    type = bytes[i] & 0x1F
                    current = [UInt8]()
                }
            } else if var nal = current {
                nal.append(bytes[i])
                current = nal
                i += 1
            } else {
                i += 1
            }
        }
        commit()
        return result
    }

    /// Annex-B → AVCC: strip start codes, prefix each NAL unit with a
    /// 4-byte big-endian length (matches the session's
    /// `NALUnitHeaderLength = 4`).
    static func annexBToAVCC(_ annexB: Data) -> Data {
        var out = Data()
        annexB.withUnsafeBytes { (raw: UnsafeRawBufferPointer) in
            let bytes = raw.bindMemory(to: UInt8.self)
            let count = bytes.count
            var i = 0
            func isStartCode(_ j: Int) -> Bool {
                guard j + 2 < count else { return false }
                if bytes[j] == 0 && bytes[j + 1] == 0 && bytes[j + 2] == 1 { return true }
                return j + 3 < count && bytes[j] == 0 && bytes[j + 1] == 0
                    && bytes[j + 2] == 0 && bytes[j + 3] == 1
            }
            while i < count {
                if isStartCode(i) {
                    let start = bytes[i + 2] == 1 ? i + 3 : i + 4
                    var nal = Data()
                    var j = start
                    while j < count {
                        if isStartCode(j) { break }
                        nal.append(bytes[j])
                        j += 1
                    }
                    guard !nal.isEmpty else { i = j; continue }
                    var len = UInt32(nal.count).bigEndian
                    withUnsafeBytes(of: &len) { out.append(contentsOf: $0) }
                    out.append(nal)
                    i = j
                } else {
                    i += 1
                }
            }
        }
        return out
    }
}
