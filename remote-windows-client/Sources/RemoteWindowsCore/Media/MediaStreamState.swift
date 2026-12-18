import Foundation

/// Per-window media stream state (PROTOCOL §9.3/§9.4/§9.5): the
/// registered windows, each with its derived `media_key` /
/// `nonce_prefix` / `stream_id`, its `MediaStreamCipher`, its
/// per-connection GCM nonce counter, and its per-stream `frame_seq`
/// tracking (gap detection only).
///
/// Thread safety: `MediaChannel` reads/writes entries on its own queue
/// (receive path); `AppController` registers/removes on the main queue.
/// All access goes through one lock.
public final class MediaStreamState {
    /// One registered window's stream state.
    public final class StreamEntry {
        public let windowID: String
        public let streamID: UInt16
        public let cipher: MediaStreamCipher
        /// Last delivered `frame_seq` on this stream (nil = none yet).
        /// Used ONLY for gap/resync detection (§9.4) — it must NOT
        /// drive the GCM nonce: the host's header `frame_seq` restarts
        /// at 0 every 8-frame encoder batch, while `packetCounter`
        /// below does not.
        public var lastFrameSeq: UInt32?
        /// Per-connection, per-stream AES-256-GCM nonce counter — the
        /// mirror of the host's `packet_counter` (media_server.cpp:
        /// starts at 0, increments once per packet, in order). It
        /// restarts at 0 ONLY on a genuinely fresh registration: a
        /// window id not yet registered on this state, a re-register
        /// after `remove()`, or a FRESH MediaStreamState (a new media
        /// connection). `register()` is an idempotent upsert that
        /// PRESERVES a live entry's counter, and `reset()` drops
        /// everything. A surface-change re-announce of a known window
        /// does NOT reset it — the Host's per-connection counter does
        /// not reset on an in-connection geometry recreate
        /// (PROTOCOL §9.4/§9.5 tie the reset to (re)connection). This
        /// value drives the receive-path nonce (§9.3/§9.4); `frame_seq`
        /// does not.
        public internal(set) var packetCounter: UInt32 = 0
        /// Frames delivered since registration.
        public var frameCount: UInt64 = 0
        /// `frame_seq` discontinuities seen (a gap is logged and the
        /// stream continues — resync happens on the next keyframe,
        /// §9.4/§9.5; a gap never closes the channel).
        public var gapCount: UInt32 = 0

        init(windowID: String, streamID: UInt16, cipher: MediaStreamCipher) {
            self.windowID = windowID
            self.streamID = streamID
            self.cipher = cipher
        }
    }

    private let sessionKeyHex: String
    private let lock = NSLock()
    private var byWindowID: [String: StreamEntry] = [:]
    private var byStreamID: [UInt16: String] = [:]

    /// `sessionKeyHex` must be a 64-char lowercase-hex session key
    /// (validated on registration, per §9.3).
    public init(sessionKeyHex: String) {
        self.sessionKeyHex = sessionKeyHex
    }

    /// Register a window announced on the control channel: derive
    /// `media_key` + `nonce_prefix` + `stream_id` for it.
    ///
    /// Re-registering a window that is ALREADY registered on this
    /// MediaStreamState is an idempotent upsert: the existing entry is
    /// returned UNCHANGED, preserving its per-connection
    /// `packetCounter` (and its cipher + frame tracking). A
    /// surface-change re-announce (width/height/DPI — the Host's
    /// capture/encoder session recreate) does NOT reset the Host's
    /// per-connection packet counter (PROTOCOL §9.4/§9.5 tie the
    /// counter reset to (re)connection only), so the client's receive
    /// counter must survive it; resetting here would desync the GCM
    /// nonce and close the channel with `authenticationFailed`
    /// (FIX-MEDIA-COUNTER-DESYNC). The cipher key and nonce_prefix are
    /// deterministic functions of (session_key, window_id), so the
    /// existing entry's cipher is identical to a freshly derived one.
    ///
    /// The counter restarts at 0 ONLY on a genuinely fresh
    /// registration: a window id not yet registered on this state, a
    /// window re-registered after `remove()`, or a FRESH
    /// MediaStreamState (a new media connection — what
    /// `buildMediaChannel` / `MediaReconnectController` create on
    /// (re)connect), matching the Host's per-connection reset.
    ///
    /// Throws `MediaKeys.MediaKeysError.invalidSessionKeyHex` if the
    /// stored session key is malformed (defensive: derived keys are
    /// always well-formed).
    @discardableResult
    public func register(windowID: String) throws -> StreamEntry {
        // Idempotent upsert (FIX-MEDIA-COUNTER-DESYNC): a same-connection
        // re-announce of a KNOWN window must preserve the live entry's
        // per-connection GCM counter. Check under the lock and return the
        // existing entry unchanged.
        lock.lock()
        if let existing = byWindowID[windowID] {
            lock.unlock()
            return existing
        }
        lock.unlock()
        let key = try MediaKeys.mediaKey(sessionKeyHex: sessionKeyHex, windowID: windowID)
        let prefix = try MediaKeys.noncePrefix(sessionKeyHex: sessionKeyHex,
                                               windowID: windowID)
        let entry = StreamEntry(windowID: windowID,
                                streamID: MediaFraming.streamID(forWindowID: windowID),
                                cipher: MediaStreamCipher(keyData: key, noncePrefix: prefix))
        lock.lock()
        // Re-check under the lock: a concurrent register (the receive
        // path runs on the channel queue) may have landed while the keys
        // were derived. Keep the FIRST entry — a same-connection
        // re-register must never replace a live entry / reset its counter.
        if let existing = byWindowID[windowID] {
            lock.unlock()
            return existing
        }
        byWindowID[windowID] = entry
        byStreamID[entry.streamID] = windowID
        lock.unlock()
        return entry
    }

    /// Remove a window (control-channel `window_remove`): frees its
    /// stream state. Idempotent.
    public func remove(windowID: String) {
        lock.lock()
        if let entry = byWindowID.removeValue(forKey: windowID) {
            byStreamID.removeValue(forKey: entry.streamID)
        }
        lock.unlock()
    }

    /// Drop every registered stream (channel close / disconnect),
    /// including their per-connection GCM nonce counters (a reconnect
    /// re-registers and restarts the counters at 0, matching the host).
    public func reset() {
        lock.lock()
        byWindowID.removeAll()
        byStreamID.removeAll()
        lock.unlock()
    }

    public func entry(forWindowID windowID: String) -> StreamEntry? {
        lock.lock(); defer { lock.unlock() }
        return byWindowID[windowID]
    }

    public func entry(forStreamID streamID: UInt16) -> StreamEntry? {
        lock.lock(); defer { lock.unlock() }
        guard let windowID = byStreamID[streamID] else { return nil }
        return byWindowID[windowID]
    }

    public var registeredWindowIDs: [String] {
        lock.lock(); defer { lock.unlock() }
        return byWindowID.keys.sorted()
    }

    /// P8b (design note §2.3/§5/§9 — CLIENT delivery telemetry): the
    /// per-stream delivery counters snapshot — the EXISTING
    /// `frameCount`/`gapCount` EXPOSED (additive observability: no
    /// receive-path change; `packetCounter` — the GCM nonce driver —
    /// is deliberately NOT exposed here and MUST NOT be repurposed as
    /// a loss counter). Read under the same lock as the receive path
    /// (a consistent point-in-time copy); sorted by windowID for the
    /// deterministic log surface.
    public func deliveryCounters() -> [MediaDeliveryStats.StreamCounters] {
        lock.lock(); defer { lock.unlock() }
        return byWindowID.values
            .map { MediaDeliveryStats.StreamCounters(windowID: $0.windowID,
                                                     streamID: $0.streamID,
                                                     framesReceived: $0.frameCount,
                                                     gaps: $0.gapCount) }
            .sorted { $0.windowID < $1.windowID }
    }

    /// Receive-path frame handling under the lock: decrypt the payload
    /// with the stream's cipher (counter = the stream's per-connection
    /// `packetCounter`, NOT the header `frameSeq`), increment that
    /// counter once per received packet in order, update the
    /// `frame_seq` tracking (gap detection only), and return the
    /// plaintext. Throws `MediaAeadError` on a bad GCM tag (§9.6: close
    /// the channel) and `MediaUnknownStream` for an unregistered
    /// `stream_id` (§9.6: close).
    public func processFrame(streamID: UInt16, frameSeq: UInt32, isKeyframe: Bool,
                             ciphertext: Data) throws -> (windowID: String,
                                                          isKeyframe: Bool,
                                                          plaintext: Data) {
        lock.lock(); defer { lock.unlock() }
        guard let windowID = byStreamID[streamID],
              let entry = byWindowID[windowID] else {
            // Unregistered stream: not a GCM error — the channel maps
            // this to its own typed close reason.
            throw MediaUnknownStream(streamID: streamID)
        }
        // §9.4: the nonce is prefix || packet_counter (u32 LE), where
        // the host's packet_counter is per-connection, per-stream,
        // starts at 0, and increments once per packet in order — it is
        // NOT the header frame_seq, which the encoder restarts at 0
        // every 8-frame batch. Driving the nonce from the header seq
        // fails GCM auth at the first batch boundary (RW-C-005).
        let counter = entry.packetCounter
        let plaintext = try entry.cipher.open(ciphertext, counter: counter)
        entry.packetCounter = counter &+ 1   // once per packet, in order
        if let last = entry.lastFrameSeq, frameSeq != last &+ 1 {
            entry.gapCount += 1   // gap: counted, stream continues (§9.4)
        }
        entry.lastFrameSeq = frameSeq
        entry.frameCount += 1
        return (windowID, isKeyframe, plaintext)
    }
}

/// A packet arrived for a `stream_id` with no registered window
/// (protocol violation — §9.6 close).
public struct MediaUnknownStream: Error, Equatable {
    public let streamID: UInt16
    public init(streamID: UInt16) { self.streamID = streamID }
}
