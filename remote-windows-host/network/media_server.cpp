#include "network/media_server.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "media/hmac_sha256.hpp"
#include "media/stream_keys.hpp"

namespace remotewindows::net {

namespace {

// 64-char lowercase hex -> 32 raw bytes; false on any malformed input.
bool unhex32(const std::string& hex, std::array<uint8_t, 32>& out) {
  if (hex.size() != 64) return false;
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  for (size_t i = 0; i < 32; i++) {
    const int hi = val(hex[2 * i]);
    const int lo = val(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  return true;
}

// Constant-time comparison (handshake proofs: do not time-leak which
// key or which byte matched).
bool constantTimeEqual(const uint8_t* a, const uint8_t* b, size_t n) {
  uint8_t diff = 0;
  for (size_t i = 0; i < n; i++) diff = static_cast<uint8_t>(diff | (a[i] ^ b[i]));
  return diff == 0;
}

}  // namespace

MediaServer::MediaServer(const media::IAead& aead, media::StreamRegistry& streams,
                         const IMediaFrameProvider& frames,
                         const IMediaKeyProvider& keys,
                         const IMediaSharedProvider& shared,
                         NonceSource nonce_source, EventSink on_event)
    : aead_(aead),
      streams_(streams),
      frames_(frames),
      keys_(keys),
      shared_(shared),
      nonce_(std::move(nonce_source)),
      on_event_(std::move(on_event)),
      // P8a (H-NET): the default transport-stats seam (unavailable on
      // every platform — T4 probe verdict; see tcp_connection_stats.hpp).
      tcp_stats_(makeDefaultTcpConnectionStats()) {}

MediaServer::~MediaServer() { stop(); }

bool MediaServer::start(const std::string& addr, uint16_t port, std::string& err) {
  if (running_.load()) return true;
  if (nonce_ == nullptr) {
    err = "missing nonce source";
    return false;
  }
  if (!listener_.bindAndListen(addr, port, err)) return false;
  running_.store(true);
  accept_thread_ = std::thread([this] { acceptLoop(); });
  return true;
}

uint16_t MediaServer::port(std::string& err) { return listener_.localPort(err); }

void MediaServer::stop() {
  if (!running_.exchange(false)) return;
  listener_.close();
  {
    std::lock_guard<std::mutex> lk(conns_mutex_);
    for (auto& c : conns_) c->socket.close();
    // The accept thread may still be blocked in accept(); closing the
    // listener wakes it (portable: accept returns an error on a closed
    // listener on both POSIX and Winsock).
  }
  if (accept_thread_.joinable()) accept_thread_.join();
  // Join every per-connection worker: when this returns, no worker can
  // still call into the providers/registry (RW-H-013).
  std::vector<std::thread> workers;
  {
    std::lock_guard<std::mutex> lk(conns_mutex_);
    workers = std::move(workers_);
    conns_.clear();
  }
  for (auto& w : workers)
    if (w.joinable()) w.join();
  // RW-H-023: every worker has exited and released its media slot; clear
  // any residue so a later start() begins with a clean one-connection-
  // per-session table (defensive — releaseMedia already erased each).
  {
    std::lock_guard<std::mutex> lk(conns_mutex_);
    active_media_.clear();
  }
  // No orphaned state (scope 4): with no worker left, release every
  // registered stream (the registry is app-owned; a future start()
  // re-registers from the shared set on its first push tick).
  syncStreams(std::string());
}

bool MediaServer::isRunning() const { return running_.load(); }

size_t MediaServer::connectionCount() const {
  std::lock_guard<std::mutex> lk(conns_mutex_);
  return conns_.size();
}

uint64_t MediaServer::handshakeAccepts() const { return accepts_.load(); }
uint64_t MediaServer::handshakeRejects() const { return rejects_.load(); }
uint64_t MediaServer::packetsSent() const { return packets_.load(); }
uint64_t MediaServer::obsoleteDrops() const { return obsolete_drops_.load(); }
uint64_t MediaServer::keyframesSent() const { return keyframes_sent_.load(); }
size_t MediaServer::streamsRegistered() const { return streams_.size(); }
uint64_t MediaServer::ipRejects() const { return ip_rejects_.load(); }

// ------------------------------------------------------------------ accept

void MediaServer::acceptLoop() {
  while (running_.load()) {
    std::string err;
    auto sock = listener_.accept(err);
    if (!running_.load()) break;
    if (!sock) continue;  // closed (stop) or transient accept error
    // RW-H-022: LAN source-IP admission (shared policy with signaling),
    // consulted BEFORE the §9.2 handshake worker is spawned. A rejected
    // peer's accepted socket is closed immediately (bounded: no worker,
    // no handshake, no DoS). Default (null predicate) accepts every peer.
    if (admission_ && !admission_(sock->peerIp())) {
      std::lock_guard<std::mutex> lk(conns_mutex_);
      ip_rejects_++;
      sock->close();
      continue;
    }
    auto conn = std::make_shared<Conn>(std::move(*sock),
                                       accept_seq_.fetch_add(1));
    {
      std::lock_guard<std::mutex> lk(conns_mutex_);
      conns_.push_back(conn);
      workers_.emplace_back([this, conn] { connectionLoop(conn); });
    }
  }
}

void MediaServer::connectionLoop(std::shared_ptr<Conn> conn) {
  const bool ok = handshake(conn);
  // RW-H-023: only a connection that WON the one-media-connection-per-
  // session slot (claimMedia) may push. A rejected handshake never
  // claims; a same-key connection superseded by a newer one does not.
  bool claimed = false;
  if (ok) claimed = claimMedia(conn);
  if (ok && claimed && running_.load()) {
    pushLoop(conn);
  }
  conn->socket.close();
  std::lock_guard<std::mutex> lk(conns_mutex_);
  releaseMedia(conn);
  for (auto it = conns_.begin(); it != conns_.end(); ++it)
    if (*it == conn) {
      conns_.erase(it);
      break;
    }
}

// ---------------------------------------------------------------- handshake

bool MediaServer::handshake(std::shared_ptr<Conn> conn) {
  // 1. Host sends 16 random bytes (host nonce, §9.2).
  std::array<uint8_t, 16> nonce{};
  if (nonce_) nonce = nonce_();
  std::string err;
  if (!conn->socket.sendAll(nonce.data(), nonce.size(), err)) {
    if (on_event_) on_event_("handshake_failed", "nonce_send");
    return false;
  }
  // 2. Client replies with 32 bytes = HMAC-SHA256(session_key_bytes,
  //    "rwh-media-v1|" || host_nonce).
  if (!conn->socket.setRecvTimeoutMs(kHandshakeTimeoutMs, err)) {
    if (on_event_) on_event_("handshake_failed", "recv_timeout_set");
    return false;
  }
  uint8_t proof[32] = {0};
  size_t got = 0;
  while (got < sizeof(proof)) {
    std::int64_t n = conn->socket.recvSome(proof + got, sizeof(proof) - got, err);
    if (n <= 0) {
      if (on_event_) on_event_("handshake_reject", "timeout_or_close");
      rejects_++;
      return false;
    }
    got += static_cast<size_t>(n);
  }
  // 3. Verify against EVERY currently-paired session key (§9.2: "for
  //    each currently-paired session key and compares"). RW-H-023: the
  //    matched key is recorded on the connection (one-media-connection-
  //    per-session supersession is keyed by it). A re-connection from
  //    an already-paired client presents the SAME derived key and is
  //    authenticated exactly as the initial connection — no re-pairing.
  const std::vector<std::string> keys = keys_.activeKeys();
  std::array<uint8_t, 32> key_bytes{};
  uint8_t msg[13 + 16];
  std::memcpy(msg, "rwh-media-v1|", 13);
  std::memcpy(msg + 13, nonce.data(), 16);
  bool accepted = false;
  std::string matched_key;
  for (const std::string& key_hex : keys) {
    if (!unhex32(key_hex, key_bytes)) continue;
    const auto mac =
        media::hmacSha256(key_bytes.data(), 32, msg, sizeof(msg));
    if (constantTimeEqual(mac.data(), proof, 32)) {
      accepted = true;
      matched_key = key_hex;
      break;
    }
  }
  if (!accepted) {
    // 0x00 and close (no paired key, or proof mismatch).
    // Record the decision BEFORE the result byte is sent (RW-H-016):
    // the peer observes 0x00 as soon as sendAll delivers it, so the
    // counter must already count the decision at that moment
    // (happens-before via the socket: rejects_++ -> sendAll -> the
    // peer's recv). The previous ordering (sendAll then rejects_++)
    // left a window where the peer had already received the reject but
    // the counter still read 0 (the async loopback timing flake:
    // handshakeRejects()==0 in ~1/3 Windows-runner runs).
    rejects_++;
    const uint8_t reject = 0x00;
    conn->socket.sendAll(&reject, 1, err);
    if (on_event_) on_event_("handshake_reject",
                            keys.empty() ? "unpaired" : "proof_mismatch");
    return false;
  }
  // The accept decision is final: record it BEFORE the result byte is
  // sent (RW-H-016, same reasoning as the reject path) so a peer that
  // has observed 0x01 can read a counter that already counts it. A
  // later send/timeout failure is a delivery fault (tracked by the
  // "handshake_failed" event), not a different decision.
  accepts_++;
  // RW-H-023: record the §9.2 session key this connection authenticated
  // under (before the result byte is observable), so claimMedia() can
  // resolve the one-media-connection-per-session slot by it.
  conn->session_key=matched_key;
  const uint8_t accept = 0x01;
  if (!conn->socket.sendAll(&accept, 1, err)) {
    if (on_event_) on_event_("handshake_failed", "accept_send");
    return false;
  }
  // Bounded send side for the push loop (a stalled client must not
  // hang the worker forever).
  if (!conn->socket.setSendTimeoutMs(kSendTimeoutMs, err)) {
    if (on_event_) on_event_("handshake_failed", "send_timeout_set");
    return false;
  }
  if (on_event_) on_event_("handshake_accept", "");
  return true;
}

// --------------------------------------------------------------- stream sync

bool MediaServer::claimMedia(std::shared_ptr<Conn> conn) {
  std::lock_guard<std::mutex> lk(conns_mutex_);
  const std::string& key = conn->session_key;
  if (key.empty()) return false;  // rejected handshake: never claims
  auto it = active_media_.find(key);
  if (it == active_media_.end()) {
    // No live media connection for this session key: we claim the slot.
    active_media_[key] = conn;
    return true;
  }
  const std::shared_ptr<Conn>& cur = it->second;
  if (cur == conn) return true;  // idempotent (should not happen)
  if (cur->id < conn->id) {
    // We are the NEWER connection: supersede the older one. Copy the old
    // pointer BEFORE reassigning the slot (a reference to it->second would
    // dangle to the NEW value after the assignment). Close the OLD
    // connection's socket so its push loop stops immediately (its worker
    // also checks `superseded` and closes its own socket on exit — the
    // close is idempotent). No double-push: only one connection pushes.
    const std::shared_ptr<Conn> old = cur;
    it->second = conn;
    old->superseded.store(true);
    old->socket.close();
    if (on_event_) on_event_("media_supersede", "");
    return true;
  }
  // We are the OLDER (or concurrent-losing) connection: a newer one has
  // taken the slot. Mark ourselves superseded; connectionLoop will NOT
  // push for us and will close our socket.
  conn->superseded.store(true);
  if (on_event_) on_event_("media_superseded", "");
  return false;
}

void MediaServer::releaseMedia(std::shared_ptr<Conn> conn) {
  // Caller holds conns_mutex_ (see connectionLoop / stop()). Release the
  // slot only if THIS connection still holds it — a successor that has
  // already claimed it must not be erased.
  const std::string& key = conn->session_key;
  if (key.empty()) return;
  auto it = active_media_.find(key);
  if (it != active_media_.end() && it->second == conn) active_media_.erase(it);
}

void MediaServer::syncStreams(const std::string& key) {
  std::vector<std::string> shared;
  try {
    shared = shared_.sharedWindowIds();
  } catch (...) {
    return;  // provider hiccup: keep the previous registration
  }
  std::lock_guard<std::mutex> lk(reg_mutex_);
  if (key.empty()) {
    // Unpaired: no media possible (§9.7) — release every stream.
    for (const std::string& id : registered_) streams_.remove(id);
    registered_.clear();
    registry_key_.clear();
    return;
  }
  if (key != registry_key_) {
    // New pairing epoch: re-derive every stream under the new key
    // (add() is idempotent and re-derives key/nonce + resets §9.5
    // state; after a (re)connect a keyframe goes out first anyway).
    for (const std::string& id : registered_) streams_.add(id, key);
    registry_key_ = key;
  }
  for (const std::string& id : shared) {
    if (registered_.count(id) == 0) {
      if (streams_.add(id, key)) registered_.insert(id);
    }
  }
  // FR-04: a source closing releases only its own stream.
  for (auto it = registered_.begin(); it != registered_.end();) {
    bool still_shared = false;
    for (const std::string& s : shared) {
      if (s == *it) {
        still_shared = true;
        break;
      }
    }
    if (!still_shared) {
      streams_.remove(*it);
      it = registered_.erase(it);
    } else {
      ++it;
    }
  }
}

// --------------------------------------------------------------- push loop

void MediaServer::pushLoop(std::shared_ptr<Conn> conn) {
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 3): periodic delivery-observability
  // state. The push loop emits a structured "media_stats" event every
  // kStatsIntervalMs while this connection is alive — the already-
  // present packetsSent()/obsoleteDrops() counters (plus a new
  // keyframes_sent_ counter and a delivered-fps rate) were NEVER logged
  // before, so the 2026-12-08 delivery starvation could not be read
  // live (the diagnosis needed NIC wire sampling). Counters/rates ONLY
  // — never frame content, keys, nonces, or window titles (house log
  // rules; the production wiring maps this to a Logger event). The
  // baseline is per-connection (reset when a connection supersedes).
  auto stats_time = std::chrono::steady_clock::now();
  uint64_t stats_packets = packets_.load();
  uint64_t stats_drops = obsolete_drops_.load();
  // P8a (H-NET, Lane B): transport-counter epoch baselines (==
  // pushLoop start, the same pattern as stats_packets/stats_drops —
  // the first emission deltas from the connection-epoch start; later
  // emissions delta from the previous one).
  uint64_t tcp_prev_retrans = 0;
  uint64_t tcp_prev_segs = 0;
  while (running_.load()) {
    // HI-BOX-NO-VIDEO-FIX-V6 (Fix 1): capture the store generation
    // BEFORE reading frames; the iteration ends in waitForFrame(gen),
    // which returns IMMEDIATELY when a frame is stored during the
    // iteration (event-driven) or after the bounded kPushTickMs
    // fallback (silent producer: stream re-sync + stop() latency stay
    // bounded). Pre-fix the loop slept a FIXED 20ms FIRST and polled
    // latest() once per tick: with no timeBeginPeriod in the repo,
    // Windows' default timer resolution stretches that sleep to ~31ms
    // while the pacer emits every ~21.7ms (~46 AU/s) — frames were
    // overwritten in the drop-obsolete slot between ticks, every
    // skipped P-frame hit the gap-drop below, and the stream starved
    // to keyframe-only delivery (measured 2026-12-08: ~0.5
    // keyframes/s on the wire, client 0.5 fps, blank window; pinned
    // pre-fix by FastProducerFeedDeliversEveryFrameNoStarvation:
    // packets_sent=2 of 120 fed, obsolete_drops=33). The generation
    // is captured before latest() is read, so any frame stored after
    // the capture wakes the next iteration: no polling miss is
    // possible while frames are arriving.
    const uint64_t gen = frames_.frameGeneration();
    // RW-H-023: a newer same-key connection has superseded us (or the
    // server is stopping) — stop pushing immediately; the connection
    // closes its own socket on exit.
    if (conn->superseded.load() || !conn->socket.isOpen()) break;
    // HI-BOX-NO-VIDEO-FIX-V6 (Fix 3): periodic media_stats emission
    // (time-gated; runs every iteration but emits only when the interval
    // elapsed). Counters/rates ONLY — no frame content, keys, nonces,
    // or window titles. delivered_fps is the packets-sent rate over the
    // stats interval (the live starvation tell: ~0.5 fps + keyframes
    // tracking the GOP == the 2026-12-08 no-video signature).
    if (on_event_) {
      const auto now = std::chrono::steady_clock::now();
      const auto elapsed_ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              now - stats_time)
              .count();
      if (elapsed_ms >= static_cast<int64_t>(kStatsIntervalMs)) {
        const uint64_t pk = packets_.load();
        const uint64_t dr = obsolete_drops_.load();
        const uint64_t kf = keyframes_sent_.load();
        const uint64_t pk_d = pk - stats_packets;
        const uint64_t dr_d = dr - stats_drops;
        const double fps = static_cast<double>(pk_d) * 1000.0 /
                           static_cast<double>(elapsed_ms);
        // P8a (H-NET, design note §9): the stats buffer is sized for
        // the new per-stream (Lane A) + transport (Lane B) fields —
        // BOUNDED: <= kMaxPerStreamStats per-stream entries (sorted
        // window_id order) + a cap marker + the transport fields; the
        // worst case fits 1536 with margin (the pre-P8a 384 fit the
        // Fix-3 fields only). Counters/rates ONLY — never frame
        // content, keys, nonces, or window titles (house log rules).
        char buf[1536];
        std::snprintf(buf, sizeof(buf),
                      "frames_stored=%llu packets_sent=%llu "
                      "packets_delta=%llu obsolete_drops=%llu "
                      "drops_delta=%llu keyframes_sent=%llu "
                      "delivered_fps=%.1f streams=%llu",
                      static_cast<unsigned long long>(
                          frames_.frameGeneration()),
                      static_cast<unsigned long long>(pk),
                      static_cast<unsigned long long>(pk_d),
                      static_cast<unsigned long long>(dr),
                      static_cast<unsigned long long>(dr_d),
                      static_cast<unsigned long long>(kf), fps,
                      static_cast<unsigned long long>(streamsRegistered()));
        size_t used = std::strlen(buf);
        // P8a Lane A (design note §5): per-stream §9.4 sent counters —
        // the multi-stream E2E attribution Lane A needs (packets_sent
        // is server-global). Cumulative per connection epoch
        // (ConnStream::sent starts at 0 on every connection; the
        // harness diffs across events). BOUNDED: at most
        // kMaxPerStreamStats entries + a cap marker — a pathological
        // shared set can never overflow the buffer. conn->streams is
        // push-loop-worker-local (no lock: the same thread performs
        // the sends that mutate it).
        int stream_entries = 0;
        for (const auto& kv : conn->streams) {
          if (stream_entries >= kMaxPerStreamStats) break;
          if (kv.first.size() > 64) continue;  // pathological id: the streams= count still covers it
          char entry[128];
          std::snprintf(entry, sizeof(entry), " stream_sent.%s=%llu",
                        kv.first.c_str(),
                        static_cast<unsigned long long>(kv.second.sent));
          const size_t elen = std::strlen(entry);
          if (used + elen + 1 >= sizeof(buf)) break;
          std::memcpy(buf + used, entry, elen + 1);
          used += elen;
          stream_entries++;
        }
        if (conn->streams.size() > static_cast<size_t>(stream_entries)) {
          char cap[64];
          std::snprintf(cap, sizeof(cap), " stream_sent_capped=%zu",
                        conn->streams.size());
          const size_t clen = std::strlen(cap);
          if (used + clen + 1 < sizeof(buf)) {
            std::memcpy(buf + used, cap, clen + 1);
            used += clen;
          }
        }
        // P8a Lane B (design note §5): transport retransmit counters
        // from the seam — a DISTINCT family from obsolete_drops (anti-
        // conflation rule 2: never merged into one "packet loss"
        // number). The seam reports available=false when the platform
        // cannot read per-connection transport counters (T4 probe
        // verdict 2026-12-18: unusable for the non-elevated session-1
        // host process -> NOT OBSERVABLE); the honest NA marker is
        // emitted then — NEVER a fabricated zero.
        uint64_t tcp_retrans = 0;
        uint64_t tcp_segs = 0;
        bool tcp_ok = false;
        {
          // peerName() is "ip:port" for the IPv4 LAN channel; split at
          // the LAST colon (the dotted-quad address contains none).
          const std::string peer = conn->socket.peerName();
          const size_t colon = peer.rfind(':');
          std::string qerr;
          if (colon != std::string::npos && tcp_stats_) {
            const TcpConnectionStats ts = tcp_stats_->query(
                listener_.localPort(qerr), peer.substr(0, colon),
                static_cast<uint16_t>(std::strtoul(
                    peer.c_str() + colon + 1, nullptr, 10)));
            tcp_ok = ts.available;
            tcp_retrans = ts.retransmit_count;
            tcp_segs = ts.segments_sent;
          }
        }
        char tf[256];
        if (tcp_ok) {
          const uint64_t d_retrans = tcp_retrans >= tcp_prev_retrans
                                         ? tcp_retrans - tcp_prev_retrans
                                         : 0;
          const uint64_t d_segs =
              tcp_segs >= tcp_prev_segs ? tcp_segs - tcp_prev_segs : 0;
          tcp_prev_retrans = tcp_retrans;
          tcp_prev_segs = tcp_segs;
          std::snprintf(tf, sizeof(tf),
                        " tcp_retransmits=%llu tcp_retransmits_delta=%llu "
                        "tcp_segments_sent=%llu tcp_segments_sent_delta=%llu",
                        static_cast<unsigned long long>(tcp_retrans),
                        static_cast<unsigned long long>(d_retrans),
                        static_cast<unsigned long long>(tcp_segs),
                        static_cast<unsigned long long>(d_segs));
        } else {
          std::snprintf(tf, sizeof(tf),
                        " tcp_retransmits=NA tcp_segments_sent=NA");
        }
        {
          const size_t tlen = std::strlen(tf);
          if (used + tlen + 1 < sizeof(buf)) {
            std::memcpy(buf + used, tf, tlen + 1);
          }
        }
        on_event_("media_stats", buf);
        stats_time = now;
        stats_packets = pk;
        stats_drops = dr;
      }
    }
    syncStreams(keys_.latestKey());
    if (streams_.size() == 0) {
      // Bounded wait (Fix 1): never busy-loop while no stream is
      // registered; the timeout keeps stream re-sync + stop() bounded.
      frames_.waitForFrame(gen, std::chrono::milliseconds(kPushTickMs));
      continue;
    }

    // Snapshot the registered streams (the registry is thread-safe;
    // pointers stay valid until remove/re-add, so copy the state we
    // need instead of holding the pointer across the send).
    struct FrameJob {
      media::MediaStream stream;
      core::EncodedFrame frame;
    };
    std::vector<FrameJob> jobs;
    {
      // Registry snapshot: we only have find() by window_id; the
      // server-side bookkeeping knows the registered set.
      std::vector<std::string> ids;
      {
        std::lock_guard<std::mutex> lk(reg_mutex_);
        ids.assign(registered_.begin(), registered_.end());
      }
      for (const std::string& id : ids) {
        const media::MediaStream* ms = streams_.find(id);
        if (!ms) continue;
        auto& st = conn->streams[id];
        auto frame = frames_.latest(id);
        if (!st.has_sent) {
          // §9.5: the first packet on this stream MUST be a keyframe.
          // The encoder emits keyframes only at batch boundaries
          // (PacedMfH264Encoder re-establish) — or, under the V5
          // continuous software feed, at the MFT's GOP cadence — so
          // between boundaries the drop-obsolete latest() slot holds
          // a NON-keyframe and a fresh connection would starve on the
          // gate (measured T2-DEBUG-2: the gate skipped every tick
          // while the live latest was a non-keyframe). The provider's
          // retained most-recent keyframe is the §9.5 anchor: when
          // the live latest is absent or not a keyframe, start on it
          // instead.
          if (!frame || !frame->keyframe) {
            frame = frames_.latestKeyframe(id);
          }
        }
        if (!frame) continue;
        FrameJob j;
        j.stream = *ms;
        j.frame = std::move(*frame);
        jobs.push_back(std::move(j));
      }
    }
    bool conn_ok = true;
    for (auto& j : jobs) {
      auto& st = conn->streams[j.stream.window_id];
      if (!st.has_sent) {
        // §9.5: the first packet on this stream MUST be a keyframe
        // (fresh state: job selection already prefers the provider's
        // retained keyframe; the gate is the authoritative check).
        if (!j.frame.keyframe) continue;
      } else if (j.frame.frame_seq == st.last_sent) {
        // The latest frame for this stream was already delivered on
        // the previous tick (drop-obsolete holds one frame; a static
        // window re-polls the same seq). Never resend it.
        continue;
      } else if (j.frame.frame_seq != st.last_sent + 1) {
        if (!j.frame.keyframe) {
          // Gap + non-keyframe: obsolete for this connection. Drop
          // (never queue stale video, FR-06) and wait for the next
          // keyframe (resync point).
          //
          // HI-BOX-NO-VIDEO-FIX-V5: with the continuous software feed
          // frame_seq is MONOTONIC for the stream's lifetime (the
          // wrapper seeds every re-established MFT with the stream's
          // high-water), so this branch does not fire for a healthy
          // stream — the pre-fix per-batch frame_seq reset made every
          // post-boundary non-keyframe land here (measured 2026-12-07:
          // 1621 obsolete_drops, 1 packet, and the re-establish
          // keyframe skipped as a "duplicate" of the sent seq 0 —
          // the stream could never resync).
          obsolete_drops_++;
          // HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): COLLAPSE THE STARVATION
          // WINDOW — request an immediate keyframe (edge-triggered per
          // gap episode via st.keyframe_requested) instead of waiting
          // for the next SCHEDULED IDR (~2s GOP). Production wires this
          // to CaptureSessionManager::requestKeyframe (deferred to the
          // session worker); the hook must not block the push loop.
          if (keyframe_hook_ && !st.keyframe_requested) {
            st.keyframe_requested = true;
            keyframe_hook_(j.stream.window_id);
          }
          continue;
        }
        // Keyframe after a gap (incl. an encoder re-establish that
        // restarts frame_seq at 0): resynchronize here.
      }
      if (!sendPacket(*conn, j.stream, j.frame, st)) {
        conn_ok = false;
        break;
      }
    }
    if (!conn_ok) break;
    // HI-BOX-NO-VIDEO-FIX-V6 (Fix 1): EVENT-DRIVEN WAIT — the push
    // loop parks here until a frame is stored (wakes IMMEDIATELY) or
    // the bounded kPushTickMs fallback elapses. This replaces the
    // pre-fix blind 20ms poll-at-the-top: with the generation captured
    // before latest() was read, any frame stored DURING this iteration
    // (the blocking sendAll window) wakes the next iteration, so a
    // producer faster than the wire can drain no longer has frames
    // silently overwritten between blind polls. The timeout is the
    // bounded-safety fallback: a silent producer still re-syncs streams
    // and MediaServer::stop() latency stays <= kPushTickMs (the cv is
    // NOT notified by stop(), so the bounded wait is what keeps
    // worker joins from hanging).
    frames_.waitForFrame(gen, std::chrono::milliseconds(kPushTickMs));
  }
}

bool MediaServer::sendPacket(Conn& conn, const media::MediaStream& ms,
                             const core::EncodedFrame& frame, ConnStream& st) {
  const uint8_t* pt = frame.payload.data();
  const size_t pt_len = frame.payload.size();
  if (pt_len + media::kMediaGcmTagBytes > media::kMediaMaxPayloadBytes) {
    return false;  // §9.6: oversize -> malformed
  }
  std::vector<uint8_t> ct(pt_len + media::kMediaGcmTagBytes);
  const auto nonce =
      media::buildNonce(ms.nonce_prefix, st.packet_counter++);
  size_t ct_len = ct.size();
  if (!aead_.seal(ms.key.data(), nonce.data(), pt, pt_len, ct.data(), ct_len)) {
    return false;
  }
  media::MediaHeader h;
  h.stream_id = ms.stream_id;
  h.flags = frame.keyframe ? media::kFlagKeyframe : 0;
  h.frame_seq = frame.frame_seq;
  h.payload_len = static_cast<uint32_t>(ct_len);
  const std::vector<uint8_t> header = media::serializeHeader(h);
  std::vector<uint8_t> pkt(header.size() + ct_len);
  std::memcpy(pkt.data(), header.data(), header.size());
  std::memcpy(pkt.data() + header.size(), ct.data(), ct_len);
  std::string err;
  if (!conn.socket.sendAll(pkt.data(), pkt.size(), err)) return false;
  st.last_sent = frame.frame_seq;
  st.has_sent = true;
  packets_++;
  // P8a (H-NET, design note §5 Lane A): per-stream §9.4 sent counter —
  // the multi-stream E2E attribution counter (packets_ is
  // server-global). NEVER confused with st.packet_counter (the §9.4
  // GCM nonce driver — never repurposed as a delivery counter).
  st.sent++;
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 3): delivery-observability counter
  // (the starvation signature is keyframes_sent tracking the ~2s GOP
  // while packets_sent stalls).
  if (frame.keyframe) {
    keyframes_sent_++;
    // HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): the gap episode is satisfied —
    // clear the edge-trigger so a FUTURE gap can request again.
    st.keyframe_requested = false;
  }
  return true;
}

}  // namespace remotewindows::net

