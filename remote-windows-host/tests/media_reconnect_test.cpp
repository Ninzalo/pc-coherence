// RW-H-023 (H-NET/H-MEDIA, host half): PROTOCOL §9 media-channel
// AUTO-RECONNECT tests — portable (runs on macOS AND the Windows runner).
//
// The host-side contract this file pins (fake-backed: deterministic
// frame/key/AEAD providers — the real AES-256-GCM is covered by the
// RW-H-007 test vectors + the WIN32 integration test):
//
//  * RE-CONNECTION after a drop: a paired client whose media channel
//    (47988) closed (a network blip / socket close) can open a FRESH
//    media connection and re-do the §9.2 handshake using the EXISTING
//    session key (verified against IMediaKeyProvider::activeKeys) —
//    NO re-pairing (the signaling channel stays up, the session stays
//    paired). The push RESUMES and the re-connected consumer's first
//    packet on each stream is a keyframe (§9.5 anchor intact).
//
//  * ONE media connection per session: a re-connection while an older
//    same-key connection is still live SUPersedes it (newest
//    accept-sequence wins, claimed atomically) — the older connection's
//    push loop stops (socket closed + superseded flag) so there is
//    NEVER a double-push.
//
//  * NO security weakening: a re-connection still performs the §9.2
//    handshake and the session key is still verified — a re-connection
//    under a key the server does NOT hold is REJECTED (0x00). The
//    source-IP allow-list (RW-H-022) is consulted at accept time for a
//    re-connection EXACTLY as for the initial one.
//
// All waits are bounded; the server's stop() joins every worker
// (RW-H-013), so the test can never hang or outlive the fakes.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "core/capture_encoder.hpp"
#include "media/aead.hpp"
#include "media/hmac_sha256.hpp"
#include "media/media_framing.hpp"
#include "media/stream_registry.hpp"
#include "network/media_server.hpp"
#include "network/tcp_socket.hpp"

#include <gtest/gtest.h>

namespace {

using namespace remotewindows;

// Tag-only fake AEAD (the channel logic under test; the real GCM
// backend is covered elsewhere).
class FakeAead : public media::IAead {
 public:
  bool seal(const uint8_t*, const uint8_t*, const uint8_t* in, size_t in_len,
            uint8_t* out, size_t& out_len) const override {
    std::memcpy(out, in, in_len);
    for (size_t i = 0; i < media::kMediaGcmTagBytes; i++)
      out[in_len + i] = 0xA5;
    out_len = in_len + media::kMediaGcmTagBytes;
    return true;
  }
  bool open(const uint8_t*, const uint8_t*, const uint8_t* in, size_t in_len,
            uint8_t* out, size_t& out_len) const override {
    if (in_len < media::kMediaGcmTagBytes) return false;
    for (size_t i = 0; i < media::kMediaGcmTagBytes; i++)
      if (in[in_len - media::kMediaGcmTagBytes + i] != 0xA5) return false;
    std::memcpy(out, in, in_len - media::kMediaGcmTagBytes);
    out_len = in_len - media::kMediaGcmTagBytes;
    return true;
  }
};

// The one window every test in this file uses.
const char* kWin = "rw023-win";

// Live frame provider: holds a SETTABLE drop-obsolete latest frame + a
// retained most-recent keyframe per window. The test drives it to push
// new frames on demand (modeling the encoder producing new AUs after a
// media-channel drop). Unlike a scripted provider this never "runs out"
// and lets the test control exactly what the push loop sees.
class LiveFrames : public net::IMediaFrameProvider {
 public:
  void setLatest(const core::EncodedFrame& f) {
    std::lock_guard<std::mutex> lk(mu_);
    latest_[f.window_id] = f;
    if (f.keyframe) keyframe_[f.window_id] = f;  // §9.5 anchor
  }
  std::optional<core::EncodedFrame> latest(const std::string& win) const override {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = latest_.find(win);
    return it == latest_.end() ? std::nullopt : std::optional<core::EncodedFrame>(it->second);
  }
  std::optional<core::EncodedFrame> latestKeyframe(const std::string& win) const override {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = keyframe_.find(win);
    return it == keyframe_.end() ? std::nullopt : std::optional<core::EncodedFrame>(it->second);
  }
  std::vector<std::string> knownWindowIds() const override {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<std::string> out;
    for (const auto& [id, _] : latest_) out.push_back(id);
    return out;
  }

 private:
  mutable std::mutex mu_;
  std::map<std::string, core::EncodedFrame> latest_;
  std::map<std::string, core::EncodedFrame> keyframe_;
};

class FixedShared : public net::IMediaSharedProvider {
 public:
  std::vector<std::string> sharedWindowIds() const override { return {kWin}; }
};

class TestKeys : public net::IMediaKeyProvider {
 public:
  // 64-char lowercase hex session key (test material, not a secret).
  static const std::string kKey;
  std::string latestKey() const override { return kKey; }
  std::vector<std::string> activeKeys() const override { return {kKey}; }
};
const std::string TestKeys::kKey =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

// A key the server does NOT hold (for the reject path).
const std::string kWrongKey = std::string(64, '0');

std::array<uint8_t, 32> hexTo32(const std::string& hex) {
  std::array<uint8_t, 32> out{};
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  for (size_t i = 0; i < 32; i++)
    out[i] = static_cast<uint8_t>((val(hex[2 * i]) << 4) | val(hex[2 * i + 1]));
  return out;
}
std::array<uint8_t, 32> keyBytes() { return hexTo32(TestKeys::kKey); }

core::EncodedFrame frame(uint32_t seq, bool keyframe, char tag) {
  core::EncodedFrame f;
  f.window_id = kWin;
  f.frame_seq = seq;
  f.keyframe = keyframe;
  f.payload = {static_cast<uint8_t>(tag), static_cast<uint8_t>(tag + 1),
               static_cast<uint8_t>(tag + 2)};
  return f;
}

net::MediaServer::NonceSource testNonce() {
  std::atomic<uint64_t> ctr{0};
  return [&ctr]() -> std::array<uint8_t, 16> {
    std::array<uint8_t, 16> n{};
    const uint64_t v = ctr.fetch_add(0x9E3779B97F4A7C15);
    std::memcpy(n.data(), &v, 8);
    std::memcpy(n.data() + 8, &ctr, 8);
    return n;
  };
}

// In-process media client: performs the §9.2 handshake under a given
// key (returning the result byte) and can then read §9.4 packets.
class MediaClient {
 public:
  bool connect(uint16_t port, std::string& err) {
    const bool ok = sock_.connectTo("127.0.0.1", port, err);
    if (ok && !sock_.setRecvTimeoutMs(1000, err)) return false;
    return ok;
  }
  // Handshake under `key_hex`. Returns 0x00 reject / 0x01 accept, or
  // 0xFF on timeout/close.
  uint8_t handshake(const std::string& key_hex) {
    uint8_t nonce16[16] = {0};
    if (!readExact(nonce16, sizeof(nonce16), 3000)) return 0xFF;
    uint8_t msg[29];
    std::memcpy(msg, "rwh-media-v1|", 13);
    std::memcpy(msg + 13, nonce16, 16);
    const auto kb = hexTo32(key_hex);
    const auto mac = media::hmacSha256(kb.data(), 32, msg, 29);
    std::string err;
    if (!sock_.sendAll(mac.data(), mac.size(), err)) return 0xFF;
    uint8_t r = 0xFF;
    if (!readExact(&r, 1, 3000)) return 0xFF;
    return r;
  }
  bool readPacket(media::MediaHeader& h, std::vector<uint8_t>& pt) {
    uint8_t hbuf[media::kMediaHeaderBytes];
    if (!readExact(hbuf, sizeof(hbuf), 2000)) return false;
    if (!media::parseHeader(hbuf, sizeof(hbuf), h)) return false;
    if (h.payload_len < media::kMediaGcmTagBytes) return false;
    std::vector<uint8_t> ct(h.payload_len);
    if (!readExact(ct.data(), ct.size(), 2000)) return false;
    pt.assign(h.payload_len - media::kMediaGcmTagBytes, 0);
    size_t n = pt.size();
    return aead_.open(keyBytes().data(), keyBytes().data(), ct.data(),
                      ct.size(), pt.data(), n);
  }
  bool open() const { return sock_.isOpen(); }
  void close() { sock_.close(); }

 private:
  bool readExact(uint8_t* buf, size_t n, int timeout_ms) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    size_t got = 0;
    while (got < n) {
      if (std::chrono::steady_clock::now() >= deadline) return false;
      std::string err;
      std::int64_t rc = sock_.recvSome(buf + got, n - got, err);
      if (rc <= 0) return false;
      got += static_cast<size_t>(rc);
    }
    return true;
  }

  net::TcpSocket sock_;
  FakeAead aead_;
};

// Bounded wait for a connectionCount target (the server joins/cleans up
// a closed connection asynchronously; the wait is bounded so the test
// can never hang).
bool waitForConns(net::MediaServer& s, size_t want, int timeout_ms = 2000) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (s.connectionCount() != want &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  return s.connectionCount() == want;
}

}  // namespace

// ------------------------------------------------------------------ tests

// (a) The core auto-reconnect: a media channel that DROPPED mid-session
// (the client's socket closed) is re-established by a FRESH media
// connection that re-does the §9.2 handshake under the EXISTING session
// key — no re-pairing. The push RESUMES and the re-connected consumer's
// first packet is a keyframe (§9.5 anchor intact).
TEST(MediaReconnectTest, ReconnectAfterDropResumesPush) {
  media::StreamRegistry streams;
  FixedShared shared;
  LiveFrames frames;
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  // The paired session is shared + producing a keyframe BEFORE the
  // client connects (as in production: shareWindow() starts the session,
  // the media handshake comes later).
  frames.setLatest(frame(0, true, 'a'));

  // First media connection: handshakes under the paired key, receives
  // the keyframe.
  {
    MediaClient c1;
    ASSERT_TRUE(c1.connect(port, err));
    ASSERT_EQ(c1.handshake(TestKeys::kKey), 0x01);
    media::MediaHeader h;
    std::vector<uint8_t> pt;
    ASSERT_TRUE(c1.readPacket(h, pt));
    EXPECT_EQ(h.flags & media::kFlagKeyframe, media::kFlagKeyframe);
    EXPECT_EQ(h.frame_seq, 0u);
    EXPECT_EQ(pt, (std::vector<uint8_t>{'a', 'b', 'c'}));
  }  // c1's socket closes here: the media channel DROPS.

  // New content after the blip (a fresh keyframe — the §9.5 resync
  // point the re-connected consumer starts on).
  frames.setLatest(frame(1, true, 'b'));

  // RE-CONNECTION: a fresh media connection re-does the §9.2 handshake
  // under the EXISTING session key (no re-pairing) and is ACCEPTED —
  // whether the dropped connection is already released or still being
  // torn down, the new (newer) connection wins the one-media-connection-
  // per-session slot (supersession, no double-push).
  MediaClient c2;
  ASSERT_TRUE(c2.connect(port, err));
  ASSERT_EQ(c2.handshake(TestKeys::kKey), 0x01)
      << "the re-connection must re-authenticate with the existing key";
  EXPECT_EQ(server.handshakeAccepts(), 2u)
      << "the re-handshake was verified (a second accept)";

  // The push RESUMES: the re-connected consumer's first packet is a
  // keyframe (§9.5 anchor intact).
  media::MediaHeader h;
  std::vector<uint8_t> pt;
  ASSERT_TRUE(c2.readPacket(h, pt))
      << "the push must resume for the re-connected consumer";
  EXPECT_EQ(h.flags & media::kFlagKeyframe, media::kFlagKeyframe)
      << "PROTOCOL §9.5: the (re)connected consumer starts on a keyframe";
  EXPECT_EQ(h.frame_seq, 1u);
  EXPECT_EQ(pt, (std::vector<uint8_t>{'b', 'c', 'd'}));

  // ONE media connection per session: after the cutover the superseded
  // old connection is torn down, so EXACTLY one live media connection
  // remains (c2) — no double-push. Bounded wait for the async cleanup.
  ASSERT_TRUE(waitForConns(server, 1, 3000))
      << "the superseded old connection must be torn down (no double-push)";
  server.stop();
}

// (b) ONE media connection per session: a re-connection while an older
// same-key connection is still LIVE supersedes it. The older connection
// stops receiving (no double-push); the newer one takes over the push
// (keyframe first). Supersession is by accept-sequence (newest wins).
TEST(MediaReconnectTest, ReconnectionSupersedesOldConnection_NoDoublePush) {
  media::StreamRegistry streams;
  FixedShared shared;
  LiveFrames frames;
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  frames.setLatest(frame(0, true, 'a'));
  MediaClient c1;
  ASSERT_TRUE(c1.connect(port, err));
  ASSERT_EQ(c1.handshake(TestKeys::kKey), 0x01);
  media::MediaHeader h;
  std::vector<uint8_t> pt;
  // c1 receives the first keyframe ...
  ASSERT_TRUE(c1.readPacket(h, pt));
  EXPECT_EQ(h.frame_seq, 0u);
  // ... and the next keyframe (c1 is actively pushing).
  frames.setLatest(frame(1, true, 'b'));
  ASSERT_TRUE(c1.readPacket(h, pt));
  EXPECT_EQ(h.frame_seq, 1u);

  // A RE-CONNECTION while c1 is still live: supersedes c1 (newest
  // accept-sequence wins). The re-handshake is verified (second accept).
  MediaClient c2;
  ASSERT_TRUE(c2.connect(port, err));
  ASSERT_EQ(c2.handshake(TestKeys::kKey), 0x01);
  EXPECT_EQ(server.handshakeAccepts(), 2u);

  // Give the handoff a beat: c1 is superseded (socket closed), c2's
  // push loop takes over.
  std::this_thread::sleep_for(std::chrono::milliseconds(80));

  // New content: only c2 (the winner) must receive it — c1 (superseded)
  // must NOT (no double-push).
  frames.setLatest(frame(2, true, 'c'));
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
  bool c2_got = false;
  media::MediaHeader h2;
  std::vector<uint8_t> pt2;
  while (!c2_got && std::chrono::steady_clock::now() < deadline) {
    if (c2.readPacket(h2, pt2)) {
      c2_got = true;
      // c2's FIRST packet after supersession must be a keyframe (§9.5).
      EXPECT_EQ(h2.flags & media::kFlagKeyframe, media::kFlagKeyframe);
      // ... and it must be FRESH (frame 1 or 2 — the latest keyframe),
      // proving c2 resumed the push (not a stale re-delivery of frame 0).
      EXPECT_GE(h2.frame_seq, 1u);
    }
  }
  ASSERT_TRUE(c2_got) << "the winning re-connection must resume the push";

  // c1 was superseded: its socket is closed and it must NOT receive any
  // further packets (no double-push). The read returns false quickly
  // (the server closed c1's socket), well within the bound.
  const auto c1_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
  bool c1_got_more = false;
  media::MediaHeader h1;
  std::vector<uint8_t> pt1;
  while (std::chrono::steady_clock::now() < c1_deadline) {
    if (c1.readPacket(h1, pt1)) { c1_got_more = true; break; }
    // readPacket returned false: either a bounded timeout (no data yet)
    // or the socket was closed (the supersede). Either way c1 is NOT
    // receiving frame 2 — if a later read produced a packet it would be
    // a double-push and the test fails below.
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_FALSE(c1_got_more)
      << "the superseded connection must not keep receiving (no double-push)";
  server.stop();
}

// (c) NO security weakening: a re-connection still performs the §9.2
// handshake and the session key is verified. A re-connection under a key
// the server does NOT hold is REJECTED (0x00) — the §9.2 gate is not
// relaxed just because re-connections are allowed.
TEST(MediaReconnectTest, ReconnectionVerifiesSessionKey_NotWeakened) {
  media::StreamRegistry streams;
  FixedShared shared;
  LiveFrames frames;
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);
  frames.setLatest(frame(0, true, 'a'));

  // A paired re-connection under the existing key is ACCEPTED.
  MediaClient good;
  ASSERT_TRUE(good.connect(port, err));
  ASSERT_EQ(good.handshake(TestKeys::kKey), 0x01);

  // An UNAUTHENTICATED re-connection (a key the server does NOT hold)
  // is REJECTED — the §9.2 handshake is not skipped for re-connections.
  MediaClient bad;
  ASSERT_TRUE(bad.connect(port, err));
  EXPECT_EQ(bad.handshake(kWrongKey), 0x00)
      << "an unauthenticated re-connection must be rejected";
  EXPECT_EQ(server.handshakeRejects(), 1u);
  // Only the good re-connection claimed a media slot (1 live connection).
  // The rejected connection is added to the connection set at ACCEPT time
  // and removed by its (async) connection-loop teardown after the
  // rejection — a bounded wait for that teardown (portable across the
  // slower Windows scheduler; on the faster macOS loop it is often already
  // gone by this point).
  ASSERT_TRUE(waitForConns(server, 1))
      << "only the good re-connection must remain live (the rejected one "
         "is torn down)";
  server.stop();
}

// (d) The source-IP allow-list (RW-H-022) applies to a re-connection
// EXACTLY as to the initial connection: it is consulted at accept time,
// BEFORE the §9.2 handshake worker is spawned, so a disallowed peer
// never handshakes (no worker, no DoS). Here the LAN-only allow-list
// rejects the loopback test peer.
TEST(MediaReconnectTest, ReconnectionRespectsSourceIpAllowlist) {
  media::StreamRegistry streams;
  FixedShared shared;
  LiveFrames frames;
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  // LAN-only admission (RW-H-022): only 192.168.* is trusted. The
  // loopback test peer (127.0.0.1 / ::1) is NOT trusted -> rejected at
  // accept time for EVERY connection, initial or re-connection.
  server.setSourceIpAdmission([](const std::string& ip) {
    return ip.rfind("192.168.", 0) == 0;
  });
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);
  frames.setLatest(frame(0, true, 'a'));

  // A (re-)connection from the untrusted loopback peer is rejected at
  // accept time: the handshake is never reached, no media slot is
  // claimed, and the reject is counted.
  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  EXPECT_NE(c.handshake(TestKeys::kKey), 0x01)
      << "a disallowed peer must not complete the §9.2 handshake";
  EXPECT_EQ(server.ipRejects(), 1u)
      << "the allow-list must reject the re-connection at accept time";
  EXPECT_EQ(server.handshakeAccepts(), 0u);
  EXPECT_EQ(server.handshakeRejects(), 0u);  // the §9.2 gate was never run
  EXPECT_EQ(server.connectionCount(), 0u);
  server.stop();
}
