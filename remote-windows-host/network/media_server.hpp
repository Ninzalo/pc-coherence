#ifndef RWH_NETWORK_MEDIA_SERVER_HPP
#define RWH_NETWORK_MEDIA_SERVER_HPP

// RW-H-014 (H-FOUND): host-side LAN media channel server — PROTOCOL §9
// (ADR-0008). Dedicated TCP listener (product port 47988): accepts a
// media connection ONLY from a peer that completed pairing over 47987
// (§9.2 HMAC handshake against the currently-paired session keys),
// then pushes the per-window H.264 access units (the app-layer
// capture pipeline's encoded output) as §9.4-framed, AES-256-GCM
// (§9.3) packets. Video never passes through signaling.
//
// Push model (FR-06: drop obsolete, never queue stale video):
//  * the server reads the LATEST encoded frame per window from an
//    injected provider (the app layer keeps one frame per window);
//  * per connection and per stream it tracks the last sent
//    frame_seq; an in-order frame (seq == last_sent+1) is sent; a
//    gap (seq > last_sent+1) is sent ONLY when the frame is a
//    keyframe (resync point); an out-of-order non-keyframe is
//    dropped (counted) and the next keyframe is awaited;
//  * the first packet on a stream MUST be a keyframe (§9.5) — after
//    any (re)connect a keyframe goes out first;
//  * stream registration follows the capture manager's shared-window
//    set: a window is registered (key/nonce derivation, §9.3) while
//    shared, and removed when it is no longer shared — closing one
//    source releases only its stream (FR-04).
//
//  Media-channel AUTO-RECONNECT (RW-H-023, host half; PROTOCOL §9.2 /
//  §9.5 / §9.6): the §9.2 handshake is verified against EVERY
//  currently-paired session key (IMediaKeyProvider::activeKeys), so a
//  peer that completed pairing over 47987 may open a FRESH media
//  connection at any time — a re-connection after a network blip /
//  socket close does NOT require a re-pairing (the signaling channel
//  stays up, the session stays paired, the SAME derived session key
//  authenticates the re-handshake). On a successful re-handshake the
//  push loop starts fresh for that connection: the §9.5 keyframe
//  anchor (IMediaFrameProvider::latestKeyframe) is intact, so the
//  re-connected consumer's first packet on each stream is a keyframe.
//
//  ONE media connection per session: at most one LIVE media
//  connection may push for a given session key at a time. A new
//  connection that completes the §9.2 handshake SUPersedes any older
//  live connection authenticated under the same key — the older
//  connection's push loop is stopped (its socket closed + a
//  superseded flag) so there is never a double-push. Supersession is
//  resolved by accept-sequence order (the newest connection wins) and
//  is claimed atomically under the connection mutex, so two concurrent
//  same-key handshakes can never both win. The source-IP allow-list
//  (RW-H-022) is consulted at accept time for the re-connection EXACTLY
//  as for the initial one (setSourceIpAdmission) — an unauthenticated
//  or disallowed re-connection is rejected (the §9.2 gate is not
//  weakened).
//
// Portability: everything here is portable (framing/keys/AEAD from
// the RW-H-007 media core; the AES-256-GCM backend is injected —
// AeadCng on Windows, a deterministic fake in tests). The 16-byte
// host nonce source (§9.2) is injected too (CSPRNG in production).
// Threading (RW-H-013 lesson): no detached threads — the accept
// thread and every per-connection worker are tracked and joined by
// stop().

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/capture_encoder.hpp"
#include "media/aead.hpp"
#include "media/media_framing.hpp"
#include "media/stream_registry.hpp"
#include "network/tcp_connection_stats.hpp"
#include "network/tcp_socket.hpp"

namespace remotewindows::net {

// Latest encoded frame per window (drop-obsolete provider).
class IMediaFrameProvider {
 public:
  virtual ~IMediaFrameProvider() = default;
  virtual std::optional<core::EncodedFrame> latest(const std::string& window_id) const = 0;
  // Most recent KEYFRAME (access unit containing an IDR) per window,
  // retained separately from the drop-obsolete latest() slot — the
  // §9.5 anchor. The encoder emits keyframes only at batch boundaries
  // (PacedMfH264Encoder re-establish), so between boundaries the
  // latest() slot holds a NON-keyframe; a fresh (re)connecting media
  // consumer must still be able to start on a keyframe (§9.5: the
  // first packet on a stream MUST be a keyframe). nullopt when the
  // window has produced no keyframe yet. Default: no separate
  // retention (providers fall back to latest() only).
  virtual std::optional<core::EncodedFrame> latestKeyframe(
      const std::string& window_id) const {
    return std::nullopt;
  }
  virtual std::vector<std::string> knownWindowIds() const = 0;
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 1): the event-driven wake seam. The
  // media push loop blocks in waitForFrame() instead of sleeping a
  // fixed tick, so a frame stored by the producer wakes it IMMEDIATELY
  // (no polling miss). Pre-fix the loop slept kPushTickMs (20 ms) per
  // tick and polled latest() once per tick; with no timeBeginPeriod in
  // the repo, Windows' default timer resolution stretches that sleep
  // to ~31 ms while the pacer emits every ~21.7 ms (~46 AU/s) — frames
  // were overwritten in the drop-obsolete slot between ticks, every
  // skipped P-frame hit the gap-drop, and the stream starved to
  // keyframe-only delivery (measured 2026-12-08: ~0.5 keyframes/s on
  // the wire, client 0.5 fps, blank window).
  // frameGeneration(): a monotonic per-store counter (LatestFrameStore:
  // == the stored-AU count; default 0 = "no events ever").
  // waitForFrame(): blocks until the generation DIFFERS from
  // `since_generation` OR `timeout` elapses — the timeout is the
  // bounded-safety fallback (stream re-sync + stop() latency stay
  // bounded with a silent producer). DEFAULT: plain sleep = the
  // pre-V6 polling cadence, so providers that do not override (all
  // test fakes) are unaffected.
  virtual uint64_t frameGeneration() const { return 0; }
  virtual void waitForFrame(uint64_t since_generation,
                            std::chrono::milliseconds timeout) const {
    (void)since_generation;
    std::this_thread::sleep_for(timeout);
  }
};

// Currently-paired session keys (§9.2/§9.3).
class IMediaKeyProvider {
 public:
  virtual ~IMediaKeyProvider() = default;
  // Most recently paired 64-hex session key ("" when unpaired).
  virtual std::string latestKey() const = 0;
  // All keys held by live paired sessions (the §9.2 handshake is
  // verified against every one of them).
  virtual std::vector<std::string> activeKeys() const = 0;
};

// Shared (captured) windows — the stream lifecycle source (§9.5
// follows window_announce/window_remove; on the host the capture
// manager's shared set is that lifecycle).
class IMediaSharedProvider {
 public:
  virtual ~IMediaSharedProvider() = default;
  virtual std::vector<std::string> sharedWindowIds() const = 0;
};

class MediaServer {
 public:
  // 16 random bytes per handshake (§9.2 host nonce).
  using NonceSource = std::function<std::array<uint8_t, 16>()>;
  // Structured, secret-free event hook (nullptr = silent). Values are
  // stable tokens (e.g. "handshake_accept") + a short detail string —
  // never keys, nonces, or payload bytes.
  using EventSink = std::function<void(const std::string& event,
                                       const std::string& detail)>;
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): keyframe-request hook (nullptr =
  // no-op). Called with the window_id the FIRST time a frame_seq gap
  // forces a non-keyframe drop on a connection, so the host can request
  // an immediate IDR (production: CaptureSessionManager::requestKeyframe,
  // deferred to the session worker) instead of waiting for the next
  // SCHEDULED keyframe (~2s GOP). Edge-triggered per gap episode (the
  // server does not re-request until a keyframe is actually sent), so a
  // persistent gap cannot flood the encoder.
  using KeyframeRequestHook = std::function<void(const std::string& window_id)>;

  // All providers/registry/aead must outlive the server (or the last
  // stop()).
  MediaServer(const media::IAead& aead, media::StreamRegistry& streams,
              const IMediaFrameProvider& frames,
              const IMediaKeyProvider& keys,
              const IMediaSharedProvider& shared, NonceSource nonce_source,
              EventSink on_event = nullptr);
  ~MediaServer();
  MediaServer(const MediaServer&) = delete;
  MediaServer& operator=(const MediaServer&) = delete;

  // addr: "" or "0.0.0.0" = all interfaces (FR-10 LAN); port 0 =
  // ephemeral (tests). Returns false with `err` on bind failure.
  bool start(const std::string& addr, uint16_t port, std::string& err);
  // RW-H-022 (H-NET/H-SEC): optional LAN source-IP admission predicate,
  // consulted in the accept loop BEFORE a per-connection worker/handshake
  // is spawned. A peer whose IP the predicate rejects has its accepted
  // socket closed immediately (counted in ipRejects(); no worker, no DoS).
  // Set BEFORE start(); a null predicate (default) accepts every peer.
  void setSourceIpAdmission(std::function<bool(const std::string&)> fn) {
    admission_ = std::move(fn);
  }
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): set the keyframe-request hook
  // BEFORE start() (same contract as setSourceIpAdmission). Invoked
  // from a per-connection worker thread on gap-drop; the hook must not
  // block (production defers to the capture session worker).
  void setKeyframeRequestHook(KeyframeRequestHook fn) {
    keyframe_hook_ = std::move(fn);
  }
  // P8a (H-NET, design note §4/§5 Lane B): set the transport-stats
  // seam BEFORE start() (same contract as setSourceIpAdmission). The
  // media_stats event carries the seam's per-connection retransmit
  // counters (tcp_retransmits / tcp_segments_sent + interval deltas)
  // as a DISTINCT family from obsolete_drops (anti-conflation rule 2:
  // never one merged "packet loss" number). Default: unavailable on
  // EVERY platform — the T4 probe verdict (2026-12-18, Win11 build
  // 26300.10253) shows GetPerTcpConnectionEStats returns unrelated
  // memory unless per-connection eStats collection was enabled first
  // via SetPerTcpConnectionEStats, which is DENIED
  // (ERROR_ACCESS_DENIED) for the non-elevated session-1 process the
  // host runs as -> Lane B is NOT OBSERVABLE on the production host;
  // the event then carries the honest tcp_retransmits=NA marker
  // (never a fabricated zero). A null argument keeps the current seam.
  void setTcpConnectionStats(std::shared_ptr<ITcpConnectionStats> stats) {
    if (stats) tcp_stats_ = std::move(stats);
  }
  uint16_t port(std::string& err);
  // Stops the listener, closes every connection and JOINS the accept
  // thread and all per-connection workers (RW-H-013: no worker may
  // outlive stop()). Safe to call twice or without start().
  void stop();
  bool isRunning() const;

  // Diagnostics (counters only — never payload/key material).
  size_t connectionCount() const;
  uint64_t handshakeAccepts() const;
  uint64_t handshakeRejects() const;
  uint64_t packetsSent() const;
  uint64_t obsoleteDrops() const;  // gap/non-keyframe frames dropped (FR-06)
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 3): keyframes actually sent on the wire
  // (a delivery-observability counter — the starvation signature is
  // "keyframes_sent tracking the ~2s GOP while packets_sent stalls").
  uint64_t keyframesSent() const;
  size_t streamsRegistered() const;
  // RW-H-022: connections rejected at accept time by the source-IP
  // admission predicate (counters only, secret-free).
  uint64_t ipRejects() const;

 private:
  struct ConnStream {
    uint32_t packet_counter = 0;  // §9.4 nonce counter, per connection
    // P8a (H-NET, design note §5 Lane A): per-connection, per-stream
    // count of §9.4 packets actually handed to TCP (sendPacket
    // success) — the multi-stream E2E attribution counter (packets_ is
    // server-global). NEVER confused with packet_counter above (the
    // §9.4 GCM nonce driver — never repurposed as a delivery counter)
    // or with the obsolete-drop family. Emitted in media_stats as
    // stream_sent.<window_id>=<n> (cumulative per connection epoch).
    uint64_t sent = 0;
    uint32_t last_sent = 0;
    bool has_sent = false;
    // HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): edge-trigger for the
    // keyframe-request hook — true while a keyframe has been requested
    // for this stream's current gap episode and not yet satisfied (a
    // keyframe sent). Prevents re-requesting on every gap-drop tick.
    bool keyframe_requested = false;
  };
  struct Conn {
    Conn(TcpSocket s, uint64_t id) : socket(std::move(s)), id(id) {}
    net::TcpSocket socket;
    // Accept-sequence number (monotonic per server instance): the
    // connection accepted LATER has the HIGHER id and wins a
    // same-session supersession (RW-H-023).
    uint64_t id = 0;
    // The §9.2 session key (64-hex) this connection authenticated
    // under; "" until the handshake completes (a rejected handshake
    // never claims a media slot). One live media connection per key.
    std::string session_key;
    // A newer same-key connection has taken over: the push loop stops
    // on its next tick and the connection closes its own socket (the
    // old connection never double-pushes past the handoff).
    std::atomic<bool> superseded{false};
    // Per-connection per-stream state (keyed by window_id).
    std::map<std::string, ConnStream> streams;
  };

  void acceptLoop();
  void connectionLoop(std::shared_ptr<Conn> conn);
  // §9.2 handshake. On success the connection is marked and handed to
  // the push loop; on any failure (timeout, malformed proof, no
  // paired key, mismatch) the connection is closed. Records the
  // matched session key on the connection (RW-H-023: the one-media-
  // connection-per-session supersession is keyed by it).
  bool handshake(std::shared_ptr<Conn> conn);
  // RW-H-023: claim the one-media-connection-per-session slot for the
  // connection's §9.2 session key. Resolves supersession by accept
  // order (the newest connection wins) and marks every older same-key
  // live connection superseded (its socket is closed so its push loop
  // stops immediately — no double-push). Returns true iff this
  // connection wins the slot (and may push). Claimed atomically under
  // conns_mutex_ so concurrent same-key handshakes cannot both win.
  bool claimMedia(std::shared_ptr<Conn> conn);
  // RW-H-023: release the media slot when a connection exits — only if
  // this connection still holds it (a successor has already taken it
  // otherwise). Called with the connection about to be torn down.
  void releaseMedia(std::shared_ptr<Conn> conn);
  // Push-loop body: bounded ticks; syncs stream registration against
  // the shared set + paired key, then pushes latest frames.
  void pushLoop(std::shared_ptr<Conn> conn);
  // Register/unregister streams for the currently shared windows
  // under `key` ("" = unpaired: nothing registered). Returns the key
  // the registry entries currently carry.
  void syncStreams(const std::string& key);
  // Serialize + seal + send one frame for one stream. Returns false on
  // any send/encrypt failure (the caller closes the connection).
  bool sendPacket(Conn& conn, const media::MediaStream& ms,
                  const core::EncodedFrame& frame, ConnStream& st);

  const media::IAead& aead_;
  media::StreamRegistry& streams_;
  const IMediaFrameProvider& frames_;
  const IMediaKeyProvider& keys_;
  const IMediaSharedProvider& shared_;
  NonceSource nonce_;
  EventSink on_event_;
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): keyframe-request hook (null = no-op).
  KeyframeRequestHook keyframe_hook_;
  // P8a (H-NET): transport-stats seam (default: unavailable on every
  // platform — see setTcpConnectionStats + the T4 probe verdict in
  // network/tcp_connection_stats.hpp).
  std::shared_ptr<ITcpConnectionStats> tcp_stats_;

  std::atomic<bool> running_{false};
  std::thread accept_thread_;
  TcpSocket listener_;
  mutable std::mutex conns_mutex_;
  std::vector<std::shared_ptr<Conn>> conns_;
  std::vector<std::thread> workers_;  // tracked (never detached)
  // RW-H-023: one-media-connection-per-session slot (session_key -> the
  // live connection currently allowed to push). Guarded by conns_mutex_
  // (the same mutex that guards conns_): a claim and the removal of a
  // superseded connection happen atomically under it.
  std::map<std::string, std::shared_ptr<Conn>> active_media_;
  // RW-H-023: monotonic accept-sequence source (newest connection =
  // highest id wins a same-key supersession).
  std::atomic<uint64_t> accept_seq_{0};

  // Server-side registry bookkeeping (which shared windows are
  // registered under which key) — keeps add() idempotency explicit.
  mutable std::mutex reg_mutex_;
  std::set<std::string> registered_;
  std::string registry_key_;

  std::atomic<uint64_t> accepts_{0};
  std::atomic<uint64_t> rejects_{0};
  std::atomic<uint64_t> packets_{0};
  std::atomic<uint64_t> obsolete_drops_{0};
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 3): keyframes sent on the wire (delivery
  // observability; see keyframesSent()).
  std::atomic<uint64_t> keyframes_sent_{0};
  // RW-H-022: source-IP admission (null = accept all, pre-RW-H-022).
  std::function<bool(const std::string&)> admission_;
  std::atomic<uint64_t> ip_rejects_{0};

  static constexpr int kHandshakeTimeoutMs = 5000;
  static constexpr int kSendTimeoutMs = 2000;
  static constexpr uint32_t kPushTickMs = 20;
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 3): periodic media_stats delivery-
  // observability cadence (counters/rates only). ~2s resolves the
  // ~2s GOP starvation window; the host Logger is append-only with no
  // rotation, so this cadence is deliberately conservative (~8 MB/day
  // only while a media connection is up) — tune here if it grows.
  static constexpr uint32_t kStatsIntervalMs = 2000;
  // P8a (H-NET, design note §9): bounded per-stream entries in the
  // media_stats event — the stats buffer must FIT the new fields
  // (bounded, structured, no secrets). Production shared sets are 1-4
  // windows; the cap + stream_sent_capped marker keep a pathological
  // shared set from overflowing the buffer.
  static constexpr int kMaxPerStreamStats = 8;
};

}  // namespace remotewindows::net

#endif  // RWH_NETWORK_MEDIA_SERVER_HPP
