#include "network/media_server.hpp"

#include <chrono>
#include <cstdio>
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

// --------------------------------------------------- TEMP DIAGNOSTICS
// T2-DEBUG-2 (REMOVE before merge): structured push-loop drop-point
// measurement for the LIVE 0-packets defect. stderr (unbuffered) so
// the .bat log captures the lines even if the process dies; values
// are structured tokens only (no payload/key material).
int64_t pushdiagMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
void pushdiag(const std::string& line) {
  std::fprintf(stderr, "[PUSHDIAG] %s %s\n",
               std::to_string(pushdiagMs()).c_str(), line.c_str());
  std::fflush(stderr);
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
      on_event_(std::move(on_event)) {}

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
size_t MediaServer::streamsRegistered() const { return streams_.size(); }

// ------------------------------------------------------------------ accept

void MediaServer::acceptLoop() {
  while (running_.load()) {
    std::string err;
    auto sock = listener_.accept(err);
    if (!running_.load()) break;
    if (!sock) continue;  // closed (stop) or transient accept error
    auto conn = std::make_shared<Conn>(std::move(*sock));
    {
      std::lock_guard<std::mutex> lk(conns_mutex_);
      conns_.push_back(conn);
      workers_.emplace_back([this, conn] { connectionLoop(conn); });
    }
  }
}

void MediaServer::connectionLoop(std::shared_ptr<Conn> conn) {
  const bool ok = handshake(conn);
  if (ok && running_.load()) {
    pushLoop(conn);
  }
  conn->socket.close();
  std::lock_guard<std::mutex> lk(conns_mutex_);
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
  //    each currently-paired session key and compares").
  const std::vector<std::string> keys = keys_.activeKeys();
  std::array<uint8_t, 32> key_bytes{};
  uint8_t msg[13 + 16];
  std::memcpy(msg, "rwh-media-v1|", 13);
  std::memcpy(msg + 13, nonce.data(), 16);
  bool accepted = false;
  for (const std::string& key_hex : keys) {
    if (!unhex32(key_hex, key_bytes)) continue;
    const auto mac =
        media::hmacSha256(key_bytes.data(), 32, msg, sizeof(msg));
    if (constantTimeEqual(mac.data(), proof, 32)) {
      accepted = true;
      break;
    }
  }
  if (!accepted) {
    // 0x00 and close (no paired key, or proof mismatch).
    const uint8_t reject = 0x00;
    conn->socket.sendAll(&reject, 1, err);
    if (on_event_) on_event_("handshake_reject",
                            keys.empty() ? "unpaired" : "proof_mismatch");
    rejects_++;
    return false;
  }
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
  accepts_++;
  return true;
}

// --------------------------------------------------------------- stream sync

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
  // TEMP (T2-DEBUG-2, remove before merge): per-connection drop-point
  // counters for the live 0-packets measurement.
  const std::string ctag =
      "c" + std::to_string(reinterpret_cast<uintptr_t>(conn.get()) & 0xFFFFu);
  uint64_t ticks = 0, latest_nullopt = 0, latest_hit_kf = 0,
           latest_hit_nonkey = 0, gate_skip_first_nonkey = 0,
           gate_skip_dup = 0, gate_skip_gap = 0, send_ok = 0,
           send_fail = 0;
  int64_t last_skip_log = -1000000, last_nullopt_log = -1000000,
          last_summary = 0;
  bool key_empty_seen = false;
  const auto diagSummary = [&]() {
    return "ticks=" + std::to_string(ticks) + " nullopt=" +
           std::to_string(latest_nullopt) + " hit_kf=" +
           std::to_string(latest_hit_kf) + " hit_nonkey=" +
           std::to_string(latest_hit_nonkey) +
           " gate_skip_first_nonkey=" + std::to_string(gate_skip_first_nonkey) +
           " gate_skip_dup=" + std::to_string(gate_skip_dup) +
           " gate_skip_gap=" + std::to_string(gate_skip_gap) +
           " send_ok=" + std::to_string(send_ok) + " send_fail=" +
           std::to_string(send_fail);
  };
  pushdiag(ctag + " pushloop_start");
  while (running_.load()) {
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(kPushTickMs));
    }
    if (!conn->socket.isOpen()) {
      pushdiag(ctag + " pushloop_exit socket_closed " + diagSummary());
      break;
    }
    ++ticks;
    const std::string key = keys_.latestKey();
    if (key.empty() != key_empty_seen) {  // TEMP: log the transition
      key_empty_seen = key.empty();
      pushdiag(ctag + " key=" + (key.empty() ? "EMPTY" : "present"));
    }
    syncStreams(key);
    if (streams_.size() == 0) continue;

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
        auto frame = frames_.latest(id);
        if (!frame) {
          // TEMP: rate-limited (1/s) — nullopt is the common state
          // before the first encode.
          ++latest_nullopt;
          const int64_t now = pushdiagMs();
          if (now - last_nullopt_log > 1000) {
            last_nullopt_log = now;
            pushdiag(ctag + " id=" + id + " latest=nullopt");
          }
          continue;
        }
        if (frame->keyframe) {
          ++latest_hit_kf;
        } else {
          ++latest_hit_nonkey;
        }
        // TEMP: every hit (bounded: one per encode on the live path).
        pushdiag(ctag + " id=" + id + " latest=hit seq=" +
                 std::to_string(frame->frame_seq) + " kf=" +
                 (frame->keyframe ? "1" : "0"));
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
        // §9.5: the first packet on this stream MUST be a keyframe.
        if (!j.frame.keyframe) {
          // TEMP: rate-limited (1/s).
          ++gate_skip_first_nonkey;
          const int64_t now = pushdiagMs();
          if (now - last_skip_log > 1000) {
            last_skip_log = now;
            pushdiag(ctag + " id=" + j.stream.window_id +
                     " gate=skip_not_keyframe_first seq=" +
                     std::to_string(j.frame.frame_seq));
          }
          continue;
        }
      } else if (j.frame.frame_seq == st.last_sent) {
        // The latest frame for this stream was already delivered on
        // the previous tick (drop-obsolete holds one frame; a static
        // window re-polls the same seq). Never resend it.
        ++gate_skip_dup;  // TEMP
        continue;
      } else if (j.frame.frame_seq != st.last_sent + 1) {
        if (!j.frame.keyframe) {
          // Gap + non-keyframe: obsolete for this connection. Drop
          // (never queue stale video, FR-06) and wait for the next
          // keyframe (resync point).
          obsolete_drops_++;
          ++gate_skip_gap;  // TEMP
          continue;
        }
        // Keyframe after a gap (incl. an encoder re-establish that
        // restarts frame_seq at 0): resynchronize here.
      }
      if (!sendPacket(*conn, j.stream, j.frame, st)) {
        // TEMP: sendPacket logged the failing step.
        ++send_fail;
        conn_ok = false;
        break;
      }
      ++send_ok;
      pushdiag(ctag + " id=" + j.stream.window_id + " send=ok seq=" +
               std::to_string(j.frame.frame_seq) + " kf=" +
               (j.frame.keyframe ? "1" : "0"));
    }
    if (!conn_ok) break;
    // TEMP: periodic summary (2s cadence).
    const int64_t now_sum = pushdiagMs();
    if (now_sum - last_summary >= 2000) {
      last_summary = now_sum;
      pushdiag(ctag + " summary " + diagSummary());
    }
  }
  // TEMP: final summary on loop exit.
  pushdiag(ctag + " pushloop_done " + diagSummary());
}

bool MediaServer::sendPacket(Conn& conn, const media::MediaStream& ms,
                             const core::EncodedFrame& frame, ConnStream& st) {
  const uint8_t* pt = frame.payload.data();
  const size_t pt_len = frame.payload.size();
  if (pt_len + media::kMediaGcmTagBytes > media::kMediaMaxPayloadBytes) {
    // §9.6: oversize -> malformed
    // TEMP (T2-DEBUG-2): failing-step log.
    pushdiag("send=fail step=oversize pt_len=" + std::to_string(pt_len));
    return false;
  }
  std::vector<uint8_t> ct(pt_len + media::kMediaGcmTagBytes);
  const auto nonce =
      media::buildNonce(ms.nonce_prefix, st.packet_counter++);
  size_t ct_len = ct.size();
  if (!aead_.seal(ms.key.data(), nonce.data(), pt, pt_len, ct.data(), ct_len)) {
    // TEMP (T2-DEBUG-2): failing-step log.
    pushdiag("send=fail step=seal pt_len=" + std::to_string(pt_len));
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
  if (!conn.socket.sendAll(pkt.data(), pkt.size(), err)) {
    // TEMP (T2-DEBUG-2): failing-step log.
    pushdiag("send=fail step=sendall pkt_len=" + std::to_string(pkt.size()) +
             " err=" + err);
    return false;
  }
  st.last_sent = frame.frame_seq;
  st.has_sent = true;
  packets_++;
  return true;
}

}  // namespace remotewindows::net
