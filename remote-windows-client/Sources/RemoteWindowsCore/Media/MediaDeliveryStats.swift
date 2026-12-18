import Foundation

/// P8b (packet-loss / retransmit observability, CLIENT half; design note
/// `p8_packet_loss_design.md` §2.3/§5/§6.3/§9, task RW-C-003): the
/// per-connection-epoch delivery + integrity telemetry surface — purely
/// ADDITIVE observability. No receive-path behavior, wire, protocol, or
/// counter-semantics change (design note §7: zero protocol diff; §2.3:
/// the GCM nonce driver `packetCounter` is NOT exposed here and MUST NOT
/// be repurposed as a loss counter).
///
/// Counter families — kept as DISTINCT named families (design note §3
/// anti-conflation rules; never merged into one "packet loss" number):
///
/// - `frames_received` (per stream): application-layer delivery — the
///   EXISTING `MediaStreamState.StreamEntry.frameCount`, EXPOSED (not
///   duplicated). Counts packets that passed GCM open (§9.4), per
///   stream, per connection epoch.
/// - `gaps` (per stream): `frame_seq` discontinuities — the EXISTING
///   `StreamEntry.gapCount` (a keyframe-resync jump counts as exactly
///   one gap). A producer-side drop / resync signal — NEVER packet
///   loss (§3).
/// - integrity errors (per connection epoch — the NEW counters here):
///   GCM-auth failures, malformed headers, unknown streams — the §9.6
///   typed-close family (pre-fix: typed close reasons only, UNCOUNTED).
///   Each one ENDS the epoch (the channel closes by design); reported
///   as integrity events, never as "loss". Criterion: 0 per interval
///   (design note §5, Lane C).
/// - transport retransmissions: NOT a client counter — the Host's Lane
///   B owns `tcp_retransmits` from the OS seam (P8a). Deliberately
///   absent here so the families cannot be conflated on this side.
///
/// Epoch semantics: ONE instance per `MediaChannel` (= per connection
/// epoch). A reconnect builds a FRESH channel + FRESH stats, so every
/// counter restarts at 0 and deltas align to epoch boundaries — the
/// mirror of the Host's per-epoch `media_stats` baselines (design note
/// §9 item 5; the Host's per-Conn counter reset, RW-H-023).
///
/// Content policy (MediaHandshake.swift header; RW-C-003): snapshots
/// and log details carry counters + machine-readable IDs (window_id,
/// stream_id, error counts) ONLY — never session/media keys, nonces,
/// frame payloads, or window titles.
public final class MediaDeliveryStats {

    /// Per-stream delivery counters — the EXISTING `MediaStreamState`
    /// `frameCount`/`gapCount`, exposed (read under the stream state's
    /// lock; nothing duplicated, no receive-path change).
    public struct StreamCounters: Equatable {
        public let windowID: String
        public let streamID: UInt16
        /// Packets that passed GCM open for this stream (application
        /// frames received — NEVER "packets lost").
        public let framesReceived: UInt64
        /// `frame_seq` discontinuities (producer-side drops / resyncs —
        /// NEVER packet loss).
        public let gaps: UInt32
    }

    /// Point-in-time snapshot (value type — a consistent copy for the
    /// os_log surface; the live counters keep their own locks).
    public struct Snapshot: Equatable {
        /// Per-stream delivery counters, sorted by windowID (the
        /// deterministic log surface).
        public let streams: [StreamCounters]
        /// §9.6 integrity family — COUNTED (pre-fix: typed close
        /// reasons only, uncounted). Each error ends the epoch; never
        /// "loss". Kept DISTINCT from the gap/received families.
        public let integrityGcmAuthFailures: UInt32
        public let integrityMalformedHeaders: UInt32
        public let integrityUnknownStreams: UInt32

        /// The Host's `kMaxPerStreamStats` cap (media_server.hpp) —
        /// the per-stream log surface stays BOUNDED (design note §9
        /// item 4: bounded cadence AND bounded per-event surface).
        static let maxStreamEntries = 8

        /// Bounded, machine-readable os_log detail — mirrors the
        /// Host's `media_stats` key=value style (the tokens the E2E
        /// evidence harness greps):
        /// `frames_received=<total> gaps=<total> streams=<n>
        ///  stream_frames.<window_id>=<n> stream_gaps.<window_id>=<n>
        ///  [stream_stats_capped=<n>]
        ///  integrity_gcm_auth_failures=<n> integrity_malformed_headers=<n>
        ///  integrity_unknown_streams=<n>`
        ///
        /// <= 8 per-stream entries + a `stream_stats_capped` marker
        /// when truncated (the Host's cap mirrored); counters +
        /// machine IDs ONLY (content policy — never keys/nonces/
        /// payloads/window titles). The totals count EVERY stream,
        /// including any truncated from the per-stream fields.
        public var logDetail: String {
            var parts: [String] = []
            let totalFrames = streams.reduce(UInt64(0)) { $0 &+ $1.framesReceived }
            let totalGaps = streams.reduce(UInt32(0)) { $0 &+ $1.gaps }
            parts.append("frames_received=\(totalFrames)")
            parts.append("gaps=\(totalGaps)")
            parts.append("streams=\(streams.count)")
            var emitted = 0
            for entry in streams {
                if emitted == Self.maxStreamEntries {
                    parts.append("stream_stats_capped=\(streams.count)")
                    break
                }
                parts.append("stream_frames.\(entry.windowID)=\(entry.framesReceived)")
                parts.append("stream_gaps.\(entry.windowID)=\(entry.gaps)")
                emitted += 1
            }
            parts.append("integrity_gcm_auth_failures=\(integrityGcmAuthFailures)")
            parts.append("integrity_malformed_headers=\(integrityMalformedHeaders)")
            parts.append("integrity_unknown_streams=\(integrityUnknownStreams)")
            return parts.joined(separator: " ")
        }
    }

    private let lock = NSLock()
    private var gcmAuthFailures: UInt32 = 0
    private var malformedHeaders: UInt32 = 0
    private var unknownStreams: UInt32 = 0

    public init() {}

    // MARK: Integrity counting (the §9.6 close sites in MediaChannel)

    /// A GCM tag failure (§9.6 `.authenticationFailed`): the packet is
    /// discarded and the channel closes. Counted HERE, distinct from
    /// the gap/received families — never merged into a "loss" number.
    func noteGcmAuthFailure() {
        lock.lock(); gcmAuthFailures &+= 1; lock.unlock()
    }

    /// A malformed §9.4 header (`MediaFrameReader.malformed` — bad
    /// magic / version / oversized payload; §9.6 `.malformedHeader`).
    func noteMalformedHeader() {
        lock.lock(); malformedHeaders &+= 1; lock.unlock()
    }

    /// A packet for an unregistered stream (`MediaUnknownStream`;
    /// §9.6 `.unknownStream`): the epoch ends, the counter records
    /// the integrity family.
    func noteUnknownStream() {
        lock.lock(); unknownStreams &+= 1; lock.unlock()
    }

    // MARK: Snapshot

    /// This epoch's snapshot: the per-stream delivery counters (the
    /// EXISTING `frameCount`/`gapCount`, read under the stream state's
    /// lock via `deliveryCounters()`) + the integrity counters above.
    ///
    /// P8b SEAM (RED — the house seam-then-flip): the pre-fix behavior
    /// is that the per-stream delivery counters are NEVER EXPOSED
    /// (`streams` is empty) and the integrity counters are NEVER FED
    /// (`MediaChannel` does not yet count the §9.6 integrity errors —
    /// the typed reasons close the channel uncounted). The API surface
    /// exists so the suite COMPILES (house rule: RED in a compiling
    /// configuration — a test pinning a not-yet-existing API would
    /// fail to compile, which is NOT a valid RED); the T5/T6 cases
    /// fail at RUNTIME for exactly that symptom. The GREEN commit
    /// wires both.
    public func snapshot(streamState: MediaStreamState) -> Snapshot {
        lock.lock()
        let g = gcmAuthFailures
        let m = malformedHeaders
        let u = unknownStreams
        lock.unlock()
        return Snapshot(streams: [],
                        integrityGcmAuthFailures: g,
                        integrityMalformedHeaders: m,
                        integrityUnknownStreams: u)
    }
}