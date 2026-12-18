// RW-H-014 (H-FOUND): PROTOCOL §9 media-channel server tests —
// portable (runs on macOS AND the Windows runner).
//
// Coverage (fake-backed: deterministic frame/key/AEAD providers — the
// real AES-256-GCM is verified by the RW-H-007 test vectors + the
// WIN32 integration test):
//  * §9.2 handshake gate: unpaired -> reject; wrong-key proof ->
//    reject; paired-key proof -> accept (refcounted PairedKeyStore).
//  * §9.4 framing: 13-byte LE header, magic/version, stream_id,
//    flags bit0, frame_seq, payload_len = plaintext + 16 (tag).
//  * §9.5: the first packet on a stream (and on every (re)connect)
//    is a keyframe.
//  * FR-06: a seq gap on a non-keyframe is DROPPED (never queued);
//    the next keyframe resynchronizes; a held latest frame is never
//    resent.
//  * Stream lifecycle: a window leaves the shared set -> its stream
//    is unregistered (FR-04: only that stream).
//  * App-layer stores: LatestFrameStore drop-obsolete (one frame per
//    window) + PairedKeyStore refcounting (0->1 / 1->0 transitions).
//
// All waits are bounded; the server's stop() joins every worker
// (RW-H-013), so the test can never hang or outlive the fakes.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/LatestFrameStore.hpp"
#include "app/PairedKeyStore.hpp"
#include "core/capture_encoder.hpp"
#include "media/aead.hpp"
#include "media/hmac_sha256.hpp"
#include "media/media_framing.hpp"
#include "media/stream_registry.hpp"
#include "network/media_server.hpp"
#include "network/tcp_connection_stats.hpp"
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

// Scripted frame provider: `latest()` walks the script once (one frame
// per call) and then HOLDS the last frame (drop-obsolete semantics).
class ScriptedFrames : public net::IMediaFrameProvider {
 public:
  explicit ScriptedFrames(std::vector<core::EncodedFrame> script)
      : script_(std::move(script)) {
    if (script_.empty()) {
      core::EncodedFrame f;
      f.window_id = kWin;
      f.frame_seq = 0;
      f.keyframe = true;
      f.payload = {'x'};
      script_.push_back(std::move(f));
    }
  }
  std::optional<core::EncodedFrame> latest(
      const std::string& window_id) const override {
    if (window_id != kWin) return std::nullopt;
    std::lock_guard<std::mutex> lk(mu_);
    if (idx_ >= script_.size()) return script_.back();
    return script_[idx_++];
  }
  std::vector<std::string> knownWindowIds() const override { return {kWin}; }

  static const char* kWin;

 private:
  mutable std::mutex mu_;
  std::vector<core::EncodedFrame> script_;
  mutable size_t idx_ = 0;  // advanced by const latest() (scripted walk)
};
const char* ScriptedFrames::kWin = "test-win";

class FixedShared : public net::IMediaSharedProvider {
 public:
  std::atomic<bool> shared_{true};
  std::vector<std::string> sharedWindowIds() const override {
    return shared_.load() ? std::vector<std::string>{ScriptedFrames::kWin}
                          : std::vector<std::string>{};
  }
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

std::array<uint8_t, 32> keyBytes() {
  std::array<uint8_t, 32> kb{};
  for (size_t i = 0; i < 32; i++) {
    const char hi = TestKeys::kKey[2 * i];
    const char lo = TestKeys::kKey[2 * i + 1];
    auto v = [](char c) {
      if (c <= '9') return c - '0';
      return c - 'a' + 10;
    };
    kb[i] = static_cast<uint8_t>(v(hi) * 16 + v(lo));
  }
  return kb;
}

// In-process media client: performs the §9.2 handshake (returning the
// result byte) and can then read §9.4 packets.
class MediaClient {
 public:
  bool connect(uint16_t port, std::string& err) {
    const bool ok = sock_.connectTo("127.0.0.1", port, err);
    // A bounded receive (readExact's deadline only applies BETWEEN
    // recvSome calls; without SO_RCVTIMEO a silent server blocks the
    // first call forever — the live client sets this too).
    if (ok && !sock_.setRecvTimeoutMs(1000, err)) return false;
    return ok;
  }
  // Returns the handshake result byte (0x00 reject / 0x01 accept), or
  // 0xFF on timeout/close.
  uint8_t handshake() {
    uint8_t nonce16[16] = {0};
    if (!readExact(nonce16, sizeof(nonce16), 3000)) return 0xFF;
    uint8_t msg[29];
    std::memcpy(msg, "rwh-media-v1|", 13);
    std::memcpy(msg + 13, nonce16, 16);
    const auto mac = media::hmacSha256(keyBytes().data(), 32, msg, 29);
    std::string err;
    if (!sock_.sendAll(mac.data(), mac.size(), err)) return 0xFF;
    uint8_t r = 0xFF;
    if (!readExact(&r, 1, 3000)) return 0xFF;
    return r;
  }
  // Reads one §9.4 packet (bounded). out: header + plaintext.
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

core::EncodedFrame frame(uint32_t seq, bool keyframe, char tag) {
  core::EncodedFrame f;
  f.window_id = ScriptedFrames::kWin;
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

// 64-char lowercase hex -> 32 raw bytes; false on any malformed input.
bool hexTo32(const std::string& hex, std::array<uint8_t, 32>& out) {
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

// Performs a §9.2 handshake against `port` under `key_hex` and returns
// the result byte (0x00 reject / 0x01 accept), or 0xFF on
// timeout/close. (RW-H-016 regression harness: lets one test drive a
// handshake under an arbitrary key — e.g. a key the server does NOT
// hold, to exercise the reject path — while MediaClient is fixed to
// TestKeys::kKey for the accept path.) All waits are bounded.
uint8_t doHandshake(uint16_t port, const std::string& key_hex) {
  net::TcpSocket s;
  std::string err;
  if (!s.connectTo("127.0.0.1", port, err)) return 0xFF;
  if (!s.setRecvTimeoutMs(3000, err)) return 0xFF;
  uint8_t nonce16[16] = {0};
  size_t got = 0;
  while (got < sizeof(nonce16)) {
    const std::int64_t rc = s.recvSome(nonce16 + got, sizeof(nonce16) - got, err);
    if (rc <= 0) return 0xFF;
    got += static_cast<size_t>(rc);
  }
  uint8_t msg[29];
  std::memcpy(msg, "rwh-media-v1|", 13);
  std::memcpy(msg + 13, nonce16, 16);
  std::array<uint8_t, 32> kb{};
  if (!hexTo32(key_hex, kb)) return 0xFF;
  const auto mac = media::hmacSha256(kb.data(), 32, msg, 29);
  if (!s.sendAll(mac.data(), mac.size(), err)) return 0xFF;
  uint8_t r = 0xFF;
  const std::int64_t rc = s.recvSome(&r, 1, err);
  s.close();
  if (rc != 1) return 0xFF;
  return r;
}

}  // namespace

// ------------------------------------------------------------------ tests

TEST(MediaServerTest, UnpairedHandshakeRejected) {
  // No paired key: §9.7 — the handshake cannot succeed, no media.
  media::StreamRegistry streams;
  FixedShared shared;
  shared.shared_ = false;  // nothing shared either
  ScriptedFrames frames({frame(0, true, 'a')});
  TestKeys keys;  // the server uses these; but the PairedKeyStore model
                  // is what gates production — here we simulate "no key"
  // by a key provider that reports none:
  class EmptyKeys : public net::IMediaKeyProvider {
   public:
    std::string latestKey() const override { return ""; }
    std::vector<std::string> activeKeys() const override { return {}; }
  } empty;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, empty, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  EXPECT_EQ(c.handshake(), 0x00);
  EXPECT_EQ(server.handshakeRejects(), 1u);
  EXPECT_EQ(server.handshakeAccepts(), 0u);
  server.stop();
}

TEST(MediaServerTest, WrongKeyProofRejected) {
  media::StreamRegistry streams;
  FixedShared shared;
  ScriptedFrames frames({frame(0, true, 'a')});
  class EmptyKeys : public net::IMediaKeyProvider {
   public:
    std::string latestKey() const override { return ""; }
    std::vector<std::string> activeKeys() const override {
      // A key the client does NOT know (simulates a different pairing
      // epoch; the proof must not match).
      return {std::string(64, 'f')};
    }
  } keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));

  MediaClient c;
  ASSERT_TRUE(c.connect(server.port(err), err));
  EXPECT_EQ(c.handshake(), 0x00);  // proof under the WRONG key
  EXPECT_EQ(server.handshakeRejects(), 1u);
  server.stop();
}

TEST(MediaServerTest, PairedHandshakeAcceptsKeyframeFirstAndFraming) {
  media::StreamRegistry streams;
  FixedShared shared;
  ScriptedFrames frames({frame(0, true, 'a'), frame(1, false, 'b')});
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);
  ASSERT_EQ(server.handshakeAccepts(), 1u);

  // First packet MUST be the keyframe (§9.5) with exact §9.4 framing.
  media::MediaHeader h;
  std::vector<uint8_t> pt;
  ASSERT_TRUE(c.readPacket(h, pt));
  uint16_t want_id = 0;
  ASSERT_TRUE(media::streamIdFor(ScriptedFrames::kWin, want_id));
  EXPECT_EQ(h.stream_id, want_id);
  EXPECT_EQ(h.flags & media::kFlagKeyframe, media::kFlagKeyframe);
  EXPECT_EQ(h.frame_seq, 0u);
  EXPECT_EQ(h.payload_len,
            static_cast<uint32_t>(pt.size() + media::kMediaGcmTagBytes));
  EXPECT_EQ(pt, (std::vector<uint8_t>{'a', 'b', 'c'}));

  // Second packet: the next in-order frame (script exhausted: the
  // provider holds the last frame, so no third packet arrives — the
  // server never resends a held frame).
  ASSERT_TRUE(c.readPacket(h, pt));
  EXPECT_EQ(h.frame_seq, 1u);
  EXPECT_EQ(h.flags & media::kFlagKeyframe, 0u);
  EXPECT_EQ(pt, (std::vector<uint8_t>{'b', 'c', 'd'}));
  server.stop();
  EXPECT_EQ(server.streamsRegistered(), 0u);  // stop() tears down streams
}

TEST(MediaServerTest, GapDropsNonKeyframeAndResyncsOnKeyframe) {
  media::StreamRegistry streams;
  FixedShared shared;
  // kf0, then a GAP to non-keyframe seq 10 (dropped, FR-06), then the
  // resync keyframe seq 11, then held (never resent).
  ScriptedFrames frames({frame(0, true, 'a'), frame(10, false, 'x'),
                         frame(11, true, 'k')});
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));

  MediaClient c;
  ASSERT_TRUE(c.connect(server.port(err), err));
  ASSERT_EQ(c.handshake(), 0x01);

  media::MediaHeader h;
  std::vector<uint8_t> pt;
  ASSERT_TRUE(c.readPacket(h, pt));
  EXPECT_EQ(h.frame_seq, 0u);  // keyframe first (§9.5)
  ASSERT_TRUE(c.readPacket(h, pt));
  EXPECT_EQ(h.frame_seq, 11u);  // resync keyframe after the dropped gap
  EXPECT_EQ(h.flags & media::kFlagKeyframe, media::kFlagKeyframe);
  EXPECT_GT(server.obsoleteDrops(), 0u);  // the non-keyframe gap was dropped
  server.stop();
}

TEST(MediaServerTest, SecondConnectionGetsKeyframeFirst) {
  media::StreamRegistry streams;
  FixedShared shared;
  ScriptedFrames frames({frame(0, true, 'a'), frame(1, true, 'b')});
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  {
    MediaClient c1;
    ASSERT_TRUE(c1.connect(port, err));
    ASSERT_EQ(c1.handshake(), 0x01);
    media::MediaHeader h;
    std::vector<uint8_t> pt;
    ASSERT_TRUE(c1.readPacket(h, pt));
    EXPECT_EQ(h.frame_seq, 0u);
  }
  // A (re)connecting client must get a keyframe FIRST on its own
  // connection state (§9.5 — the per-connection counter/seq tracking).
  {
    MediaClient c2;
    ASSERT_TRUE(c2.connect(port, err));
    ASSERT_EQ(c2.handshake(), 0x01);
    media::MediaHeader h;
    std::vector<uint8_t> pt;
    ASSERT_TRUE(c2.readPacket(h, pt));
    EXPECT_EQ(h.flags & media::kFlagKeyframe, media::kFlagKeyframe);
  }
  server.stop();
}

TEST(MediaServerTest, StreamRemovedWhenNoLongerShared) {
  media::StreamRegistry streams;
  FixedShared shared;
  ScriptedFrames frames({frame(0, true, 'a')});
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));

  MediaClient c;
  ASSERT_TRUE(c.connect(server.port(err), err));
  ASSERT_EQ(c.handshake(), 0x01);
  media::MediaHeader h;
  std::vector<uint8_t> pt;
  ASSERT_TRUE(c.readPacket(h, pt));
  ASSERT_EQ(server.streamsRegistered(), 1u);

  // FR-04: the window leaves the shared set -> its stream releases.
  shared.shared_ = false;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (server.streamsRegistered() != 0 &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  EXPECT_EQ(server.streamsRegistered(), 0u);
  server.stop();
}

// RW-H-016 regression: the §9.2 diagnostic counters (handshakeAccepts /
// handshakeRejects) must reflect the decision BEFORE the result byte
// becomes observable to the peer. A peer that has just read the result
// byte must be able to read a counter that already counts that decision
// (happens-before via the socket: counter++ -> sendAll(result) -> the
// peer's recv). The pre-fix ordering (sendAll(result) THEN counter++)
// left a window in which the peer had already observed the byte but the
// counter still read 0 — the async loopback timing flake:
// handshakeAccepts()/handshakeRejects()==0, ~1/3 of Windows-runner full
// suite runs (reproduced 3/10 targeted runs on base 1348998). This tight
// loop hammers the window: on the old code it fails within a few
// iterations; with the fix it is deterministic. No assertion is weakened
// — the observed result byte is still asserted first, then the counter.
TEST(MediaServerTest, CountersReflectDecisionBeforePeerObserves) {
  media::StreamRegistry streams;
  FixedShared shared;
  ScriptedFrames frames({frame(0, true, 'a')});
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  const std::string wrong_key(64, '0');  // a key the server does NOT hold
  const int N = 25;
  for (int i = 1; i <= N; ++i) {
    // Accept handshake under the paired key: the peer observes 0x01.
    MediaClient c_ok;
    ASSERT_TRUE(c_ok.connect(port, err)) << "iteration " << i;
    ASSERT_EQ(c_ok.handshake(), 0x01) << "iteration " << i;
    // The peer just observed 0x01: the accept counter MUST already count
    // it (no counter lag behind the observable result).
    EXPECT_EQ(server.handshakeAccepts(), static_cast<uint64_t>(i))
        << "accept counter lagged the observed result at iteration " << i;
    // Reject handshake under a key the server does not hold: the peer
    // observes 0x00.
    ASSERT_EQ(doHandshake(port, wrong_key), 0x00) << "iteration " << i;
    EXPECT_EQ(server.handshakeRejects(), static_cast<uint64_t>(i))
        << "reject counter lagged the observed result at iteration " << i;
  }
  EXPECT_EQ(server.handshakeAccepts(), static_cast<uint64_t>(N));
  EXPECT_EQ(server.handshakeRejects(), static_cast<uint64_t>(N));
  server.stop();
}

// ------------------------------------------------------- app-layer stores

TEST(LatestFrameStoreTest, DropObsoleteKeepsOneFramePerWindow) {
  app::LatestFrameStore store;
  const core::EncodedFrame f1 = frame(1, true, 'a');
  const core::EncodedFrame f2 = frame(2, false, 'b');
  core::EncodedFrame other = frame(1, true, 'z');
  other.window_id = "other-win";

  store.onEncodedFrame(f1);
  store.onEncodedFrame(f2);  // obsoletes f1 (drop-obsolete, FR-06)
  store.onEncodedFrame(other);

  const auto a = store.latest(ScriptedFrames::kWin);
  ASSERT_TRUE(a.has_value());
  EXPECT_EQ(a->frame_seq, 2u);
  const auto b = store.latest("other-win");
  ASSERT_TRUE(b.has_value());
  EXPECT_EQ(b->frame_seq, 1u);
  EXPECT_EQ(store.latest("missing"), std::nullopt);
  EXPECT_EQ(store.encodedTotal(), 3u);

  store.onEncoderError(ScriptedFrames::kWin, "test_reason");
  EXPECT_EQ(store.errorTotal(), 1u);
  EXPECT_EQ(store.firstError(), "test_reason");
}

// T2-DEBUG-2 (RW-H-014): the §9.5 anchor — the store retains the most
// recent KEYFRAME separately from the drop-obsolete latest() slot, so
// a fresh media consumer can always start on a keyframe even while the
// latest slot holds a non-keyframe (keyframes arrive only at encoder
// batch boundaries; between boundaries the latest slot is a
// non-keyframe and the §9.5 first-packet gate would otherwise starve —
// the measured LIVE 0-packets mode).
TEST(LatestFrameStoreTest, RetainsMostRecentKeyframe) {
  app::LatestFrameStore store;
  store.onEncodedFrame(frame(0, true, 'a'));   // kf: retained
  store.onEncodedFrame(frame(1, false, 'a'));  // latest: n
  store.onEncodedFrame(frame(2, false, 'a'));  // latest: n (kf retained)

  const auto latest = store.latest(ScriptedFrames::kWin);
  ASSERT_TRUE(latest.has_value());
  EXPECT_EQ(latest->frame_seq, 2u);
  EXPECT_FALSE(latest->keyframe);
  const auto kf = store.latestKeyframe(ScriptedFrames::kWin);
  ASSERT_TRUE(kf.has_value());
  EXPECT_EQ(kf->frame_seq, 0u);
  EXPECT_TRUE(kf->keyframe);
  EXPECT_EQ(kf->payload, (std::vector<uint8_t>{'a', 'b', 'c'}));

  // A newer keyframe (the next batch boundary) overwrites the retained
  // one (bounded: exactly one retained keyframe per window).
  store.onEncodedFrame(frame(0, true, 'b'));
  const auto kf2 = store.latestKeyframe(ScriptedFrames::kWin);
  ASSERT_TRUE(kf2.has_value());
  EXPECT_EQ(kf2->payload, (std::vector<uint8_t>{'b', 'c', 'd'}));
  // latest() still drop-obsolete: the newest frame.
  EXPECT_EQ(store.latest(ScriptedFrames::kWin)->frame_seq, 0u);

  // No keyframe yet for a window that only produced non-keyframes...
  core::EncodedFrame only_n = frame(1, false, 'z');
  only_n.window_id = "other-win";
  store.onEncodedFrame(only_n);
  EXPECT_EQ(store.latestKeyframe("other-win"), std::nullopt);
  EXPECT_EQ(store.latest("missing"), std::nullopt);
  EXPECT_EQ(store.latestKeyframe("missing"), std::nullopt);
}

// T2-DEBUG-2 (RW-H-014): portable store+gate harness for the LIVE
// push-loop 0-packets defect. Drives the REAL LatestFrameStore + the
// REAL MediaServer push loop with a synthetic feed that models the
// production encoder's MEASURED behavior (PacedMfH264Encoder: keyframes
// only at batch boundaries, frame_seq restarts at 0 on every batch
// re-establish) and the live timing (the capture/encoder pipeline runs
// BEFORE the media client connects — in production shareWindow() starts
// the session, the media handshake comes later).
//
// MEASURED (2026-12-01, macOS, T2-DEBUG-2 instrumentation): with the
// store's latest() slot holding a non-keyframe at connect time, the
// §9.5 gate starves (skips every tick) until a keyframe BECOMES the
// latest frame — permanent 0-packets when no further keyframe arrives
// (a static window stops WGC from emitting). The production fix: the
// store retains the most recent KEYFRAME alongside the drop-obsolete
// latest slot (the §9.5 anchor), and the push loop starts a fresh
// stream state on that retained keyframe. This test pins that: with
// batch 2 gated until after the first packet, the FIRST packet MUST
// be batch 1's retained keyframe ('a'), not a later batch boundary.
// Bounded waits throughout (the client socket has a bounded receive,
// mirroring the live client).
TEST(MediaServerTest, RealStoreEncoderLikeFeedFirstPacketKeyframe) {
  media::StreamRegistry streams;
  FixedShared shared;
  app::LatestFrameStore store;  // the REAL drop-obsolete store
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, store, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  // Batch 1 (BEFORE the client connects, as in production): kf(0)
  // then non-keyframes, ~30ms apart (the live encoder's measured
  // 1-2 fps order). By the time the client connects, the drop-
  // obsolete latest() slot holds a NON-keyframe — batch 1's IDR was
  // overwritten between ticks (the measured 0-packets starvation mode).
  {
    std::thread feed_thread([&] {
      store.onEncodedFrame(frame(0, true, 'a'));
      store.onEncodedFrame(frame(1, false, 'a'));
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      store.onEncodedFrame(frame(2, false, 'a'));
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      store.onEncodedFrame(frame(3, false, 'a'));
    });
    feed_thread.join();
  }

  // Connect AFTER batch 1 (the live ordering).
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);

  // Collect a few packets (bounded): the first MUST be a keyframe
  // (§9.5) and MUST be batch 1's retained keyframe (payload tag 'a')
  // — batch 2 is fed only after the first packet is in hand, so with
  // the §9.5 anchor the only keyframe available at the first tick is
  // the retained one.
  std::atomic<bool> got_first{false};
  std::thread feed2([&] {
    // Bounded wait for the first packet, then batch 2 (MFT
    // re-establish: frame_seq restarts at 0, fresh IDR with in-band
    // SPS/PPS — the next §9.5 resync point).
    const auto d2 =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!got_first && std::chrono::steady_clock::now() < d2) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!got_first) return;
    store.onEncodedFrame(frame(0, true, 'b'));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    store.onEncodedFrame(frame(1, false, 'b'));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    store.onEncodedFrame(frame(2, false, 'b'));
  });
  media::MediaHeader h;
  std::vector<uint8_t> pt;
  bool first = true;
  bool first_was_keyframe = false;
  std::vector<uint8_t> first_payload;
  int au = 0;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (au < 3 && std::chrono::steady_clock::now() < deadline) {
    if (!c.readPacket(h, pt)) break;
    au++;
    if (first) {
      first = false;
      first_was_keyframe = (h.flags & media::kFlagKeyframe) != 0;
      first_payload = pt;
      got_first = true;
    }
  }
  feed2.join();
  EXPECT_GE(au, 1)
      << "no packet on the media channel: the drop-obsolete store + "
         "§9.5 gate starved (live 0-packets mode)";
  EXPECT_TRUE(first_was_keyframe)
      << "PROTOCOL §9.5: the first packet MUST be a keyframe even when "
         "the encoder started before the client connected";
  EXPECT_EQ(first_payload, (std::vector<uint8_t>{'a', 'b', 'c'}))
      << "the first packet must be the retained most-recent keyframe "
         "(batch 1's IDR, the §9.5 anchor), not a later frame";
  server.stop();
}

// HI-BOX-NO-VIDEO-FIX-V5 (2026-12-08): the DELIVERY fix, pinned at
// the MediaServer level. The continuous software feed keeps frame_seq
// MONOTONIC for the stream's lifetime (one MFT instance; every
// re-establish is seeded with the stream's high-water by
// app::PacedMfH264Encoder). Delivery consequence, pinned here with
// the REAL store + REAL push loop: every frame reaches the wire IN
// ORDER and ZERO obsolete_drops fire. The pre-fix per-batch frame_seq
// reset made every post-boundary non-keyframe a "gap" drop (measured
// 2026-12-07: 56 encoded -> packets_sent=1, obsolete_drops=1621,
// client 0 fps — the no-video signature).
TEST(MediaServerTest, ContinuousFeedMonotonicSeqDeliversEveryFrame) {
  media::StreamRegistry streams;
  FixedShared shared;
  app::LatestFrameStore store;  // the REAL drop-obsolete store
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, store, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  // Connect FIRST (fresh stream state), then feed one frame at a
  // time, waiting for each packet — the continuous-feed cadence (the
  // drop-obsolete slot is never overwritten before its frame is
  // delivered, exactly as in the V5 production path).
  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));  // register

  std::vector<uint32_t> wire_seqs;
  bool first_was_keyframe = false;
  for (uint32_t seq = 0; seq < 10; seq++) {
    store.onEncodedFrame(frame(seq, seq == 0, static_cast<char>('a' + seq)));
    media::MediaHeader h;
    std::vector<uint8_t> pt;
    ASSERT_TRUE(c.readPacket(h, pt))
        << "frame seq=" << seq << " never reached the wire — the "
           "monotonic feed starved (the V5 delivery fix regressed)";
    if (wire_seqs.empty()) {
      first_was_keyframe = (h.flags & media::kFlagKeyframe) != 0;
      EXPECT_TRUE(first_was_keyframe)
          << "PROTOCOL §9.5: the first packet MUST be a keyframe";
    }
    EXPECT_EQ(h.frame_seq, seq) << "wire frame_seq mismatch";
    wire_seqs.push_back(h.frame_seq);
  }
  // Strictly increasing for the whole run (the monotonicity gate).
  for (size_t i = 1; i < wire_seqs.size(); i++) {
    EXPECT_EQ(wire_seqs[i], wire_seqs[i - 1] + 1)
        << "frame_seq not monotonic/in-order on the wire";
  }
  EXPECT_EQ(server.packetsSent(), 10u);
  EXPECT_EQ(server.obsoleteDrops(), 0u)
      << "the monotonic continuous feed must NOT trigger the gap-drop";
  server.stop();
}

// HI-BOX-NO-VIDEO-FIX-V5: the PRE-FIX starvation MECHANISM, pinned so
// it can never silently regress (and so the fix stays on the encoder
// side — monotonic frame_seq — instead of in the MediaServer gap
// logic). Models the measured 2026-12-07 no-video signature: batch
// bursts land in the drop-obsolete store faster than the 20 ms push
// tick can deliver them, and the per-batch frame_seq reset (the
// pre-fix per-MFT-instance out_frame_seq_ = 0) makes every
// post-boundary non-keyframe a "gap" drop — while the reset keyframe
// (seq 0) is skipped as a DUPLICATE of the already-sent seq 0, so the
// stream can NEVER resync: 1 packet, unbounded obsolete_drops, client
// 0 fps. Bounded waits throughout.
TEST(MediaServerTest, SeqResetBurstStarvesStreamMechanism) {
  media::StreamRegistry streams;
  FixedShared shared;
  app::LatestFrameStore store;
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, store, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  // Batch 1 (pre-client, as in production): an 8-frame burst landing
  // faster than the push tick — the drop-obsolete slot ends on a
  // NON-keyframe; only the §9.5 anchor (the retained keyframe) can
  // start the stream.
  for (uint32_t seq = 0; seq < 8; seq++) {
    store.onEncodedFrame(frame(seq, seq == 0, 'a'));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(120));

  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);

  // The first packet MUST be the retained anchor keyframe (§9.5).
  media::MediaHeader h;
  std::vector<uint8_t> pt;
  ASSERT_TRUE(c.readPacket(h, pt))
      << "the §9.5 anchor never reached the wire";
  EXPECT_TRUE((h.flags & media::kFlagKeyframe) != 0);
  EXPECT_EQ(pt, (std::vector<uint8_t>{'a', 'b', 'c'}));

  // Batch 2 (the pre-fix re-establish): frame_seq RESTARTS at 0 and
  // the burst again outruns the tick. The reset keyframe (seq 0) never
  // reaches the wire — it is either duplicate-skipped (0 == last_sent,
  // the branch that fires when a tick polls it) or overwritten in the
  // drop-obsolete slot before any tick sees it (this trajectory) — so
  // the stream has no resync point, and every other frame is a
  // gap+non-keyframe drop. The stream starves.
  for (uint32_t seq = 0; seq < 8; seq++) {
    store.onEncodedFrame(frame(seq, seq == 0, 'b'));
  }
  // The push loop grinds the static drop state at its own effective
  // rate (measured ~20 drops/s on the 2026-12-08 host — the same rate
  // that produced the production 1621-drop signature over ~80s), so
  // wait BOUNDED for the mechanism to fire instead of assuming a tick
  // count. The mechanism — not the rate — is what this test pins.
  uint64_t drops = 0;
  for (int i = 0; i < 60 && drops < 3; i++) {  // up to 3s
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    drops = server.obsoleteDrops();
  }

  // Mechanism pinned: the gap-drop is active (drops accumulate), but
  // the reset did NOT recover the stream (at most one unlucky
  // mid-burst tick delivered an in-order frame; the reset keyframe
  // never reaches the wire — duplicate-skip or overwritten before a
  // tick polls it). This is the 1-packet starvation.
  EXPECT_GE(drops, 3u)
      << "the gap-drop mechanism did not fire — the starvation model "
         "changed; re-derive the delivery fix";
  EXPECT_LE(server.packetsSent(), 2u)
      << "the seq-reset burst recovered the stream — the delivery "
         "mechanism changed; re-derive the V5 fix";
  server.stop();
}

// HI-BOX-NO-VIDEO-FIX-V6 (Fix 1): the DELIVERY STARVATION under a
// producer that outruns the push loop — the residual no-video blocker
// the V5 in-process sustained test MISSED (its sendAll never jittered,
// so the 20ms poll kept up: 2684 encoded -> 2645 packets, 29.6 fps
// GREEN while the real wire starved at ~0.5 keyframes/s).
//
// Mechanism (confirmed by code reading + this test): the push loop
// slept a FIXED kPushTickMs (20ms, media_server.hpp) FIRST and polled
// latest() once per tick; with no timeBeginPeriod in the repo,
// Windows' default timer resolution stretches that sleep to ~31ms
// while the pacer emits every ~21.7ms (~46 AU/s) — frames were
// overwritten in the drop-obsolete slot between ticks, every skipped
// P-frame hit the gap-drop (wait for the next SCHEDULED keyframe,
// ~2s GOP), and the stream collapsed to keyframe-only delivery
// (measured 2026-12-08: ~0.5 keyframes/s on the wire, client 0.5 fps,
// blank window; the pre-V5 signature was packets_sent=1 /
// obsolete_drops=1621).
//
// This test reproduces the condition in-process: a producer thread
// feeds the REAL LatestFrameStore with a small pacing sleep between
// frames (5ms nominal — simulating the pacer's steady ~46 AU/s feed),
// keyframe every 12 frames (the MFT GOP stand-in), monotonic frame_seq
// (the V5 continuous-feed contract — this test isolates the DELIVERY
// layer). The EXACT achieved producer rate is NOT the point and is not
// asserted: it varies with the host scheduler and with the push-loop
// implementation under test (the event-driven wake adds per-store
// overhead that paces the producer slower than the nominal sleep —
// measured ~29 AU/s on this macOS host post-fix; the pre-fix blind-poll
// path had no such wake overhead and fed faster still). What the test
// asserts is the DELIVERY OUTCOME, which differs decisively between the
// two implementations at ANY steady feed rate:
//   * packets_sent >= 90% of frames fed (delivery keeps up)
//   * obsolete_drops <= 5% of frames fed (the overwrite->gap->drop
//     cascade is gone)
//   * the first packet is still a keyframe (§9.5 preserved)
//   * wire frame_seq strictly increasing (in-order delivery; +1
//     contiguity is pinned by ContinuousFeedMonotonicSeqDeliversEvery
//     Frame at the human-rate cadence)
// PRE-FIX this test is RED (measured on this host, commit 519603f):
// packets_sent=2 of 120 fed, obsolete_drops=33 — the blind 20ms poll
// samples the drop-obsolete slot late, almost every sample is a seq gap
// on a non-keyframe -> dropped; only the rare tick that samples a
// keyframe resyncs. POST-FIX (event-driven): packets_sent=120, drops=0.
TEST(MediaServerTest, FastProducerFeedDeliversEveryFrameNoStarvation) {
  media::StreamRegistry streams;
  FixedShared shared;
  app::LatestFrameStore store;  // the REAL drop-obsolete store
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, store, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));  // register

  // The producer: 120 frames with a small pacing sleep between them
  // (5ms nominal — simulating the pacer's steady feed), keyframe every
  // 12 frames. The client does NOT read during the feed (the socket
  // buffers the loopback traffic) — the feed rate vs the push-loop
  // drain rate is the only variable under test.
  constexpr uint32_t kFrames = 120;
  constexpr uint32_t kKeyframeEvery = 12;
  std::thread producer([&] {
    for (uint32_t seq = 0; seq < kFrames; seq++) {
      store.onEncodedFrame(frame(seq, seq % kKeyframeEvery == 0, 'a'));
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  });
  producer.join();

  // Drain what reached the wire (bounded): the §9.5 first-packet gate
  // and the in-order delivery are checked on the CLIENT side (wire
  // truth, not just server counters). The final readPacket times out
  // (~1s SO_RCVTIMEO) once the channel drained — bounded.
  std::vector<uint32_t> wire_seqs;
  bool first_kf = false;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(4);
  while (std::chrono::steady_clock::now() < deadline) {
    media::MediaHeader h;
    std::vector<uint8_t> pt;
    if (!c.readPacket(h, pt)) break;  // channel drained (or starved)
    if (wire_seqs.empty())
      first_kf = (h.flags & media::kFlagKeyframe) != 0;
    wire_seqs.push_back(h.frame_seq);
  }
  // Let any straggler sends land, then read the server counters.
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  const uint64_t sent = server.packetsSent();
  const uint64_t drops = server.obsoleteDrops();

  EXPECT_TRUE(first_kf)
      << "PROTOCOL §9.5: the first packet on a stream MUST be a keyframe";
  for (size_t i = 1; i < wire_seqs.size(); i++) {
    EXPECT_GT(wire_seqs[i], wire_seqs[i - 1])
        << "wire frame_seq not strictly increasing/in-order";
  }
  EXPECT_GE(sent, kFrames * 9 / 10)
      << "delivery starved under producer load: packets_sent=" << sent
      << " of " << kFrames << " fed, obsolete_drops=" << drops
      << " — the push loop is still polling, not event-driven "
         "(HI-BOX-NO-VIDEO-FIX-V6 Fix 1 regressed: the 20ms poll "
         "misses frames the drop-obsolete slot then overwrites)";
  EXPECT_LE(drops, kFrames / 20)
      << "obsolete_drops=" << drops << " of " << kFrames
      << " fed — the overwrite->gap->drop cascade is active "
         "(HI-BOX-NO-VIDEO-FIX-V6 Fix 1 regressed)";
  server.stop();
}

// HI-BOX-NO-VIDEO-FIX-V6 (Fix 3): delivery observability. The
// packetsSent()/obsoleteDrops() counters existed since RW-H-014 but
// were NEVER logged — the 2026-12-08 delivery starvation could not be
// read live (the diagnosis needed NIC wire sampling). The push loop
// now emits a structured "media_stats" event periodically while a
// media connection is pushing: counters/rates ONLY (never frame
// content, keys, nonces, or window titles — house log rules). This
// test pins the event's existence, its counter fields, and its
// secret-freeness. PRE-FIX this test is RED: no media_stats event is
// ever emitted (the bounded wait below expires).
TEST(MediaServerTest, MediaStatsEventReportsDeliveryCounters) {
  media::StreamRegistry streams;
  FixedShared shared;
  app::LatestFrameStore store;
  TestKeys keys;
  FakeAead aead;
  std::mutex ev_mu;
  std::vector<std::pair<std::string, std::string>> events;
  net::MediaServer server(aead, streams, store, keys, shared, testNonce(),
                          [&](const std::string& event,
                              const std::string& detail) {
                            std::lock_guard<std::mutex> lk(ev_mu);
                            events.push_back({event, detail});
                          });
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));  // register

  // Feed a few frames so packets flow (the stats ride the push loop).
  for (uint32_t seq = 0; seq < 5; seq++) {
    store.onEncodedFrame(frame(seq, seq == 0, 'a'));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  // Bounded wait for the media_stats event (periodic ~2s).
  bool found = false;
  std::string detail;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(8);
  while (!found && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::lock_guard<std::mutex> lk(ev_mu);
    for (const auto& ev : events) {
      if (ev.first == "media_stats") {
        found = true;
        detail = ev.second;
        break;
      }
    }
  }
  ASSERT_TRUE(found)
      << "no media_stats event within 8s — the delivery counters "
         "(packetsSent/obsoleteDrops) are still invisible live "
         "(HI-BOX-NO-VIDEO-FIX-V6 Fix 3 regressed)";
  // Counter fields present (counters/rates only).
  EXPECT_NE(detail.find("frames_stored="), std::string::npos);
  EXPECT_NE(detail.find("packets_sent="), std::string::npos);
  EXPECT_NE(detail.find("obsolete_drops="), std::string::npos);
  EXPECT_NE(detail.find("keyframes_sent="), std::string::npos);
  EXPECT_NE(detail.find("delivered_fps="), std::string::npos);
  // P8a (design note §6.1 T3): the new per-stream (Lane A) + transport
  // (Lane B) families are present ALONGSIDE the Fix-3 fields (the
  // assertions above are the regression guard — old fields intact).
  // With the default (unavailable) seam the transport family is the
  // honest NOT-OBSERVABLE marker (T1 pins the exact NA semantics).
  EXPECT_NE(detail.find("stream_sent."), std::string::npos);
  EXPECT_NE(detail.find("tcp_retransmits="), std::string::npos);
  // Secret-free: the session key must NEVER appear (house log rules).
  EXPECT_EQ(detail.find(TestKeys::kKey), std::string::npos);
  // The existing handshake_accept event still fires (EventSink intact).
  bool saw_accept = false;
  {
    std::lock_guard<std::mutex> lk(ev_mu);
    for (const auto& ev : events)
      if (ev.first == "handshake_accept") saw_accept = true;
  }
  EXPECT_TRUE(saw_accept) << "the existing handshake_accept event regressed";
  server.stop();
}

// HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): COLLAPSE THE STARVATION WINDOW. When
// the push loop detects a frame_seq gap and drops a non-keyframe, the
// pre-fix code waited for the next SCHEDULED keyframe (~2s GOP) to
// resync — every P-frame in between was dropped (the gap-drop cascade
// that, combined with Fix 1's polling miss, produced the ~0.5
// keyframes/s wire starvation). Fix 2: a gap-drop IMMEDIATELY requests
// a keyframe through a hook (production-wired to the existing
// CaptureSessionManager keyframe_requests mechanism), so the encoder
// resyncs within ~1 frame instead of ~2s.
//
// This test forces a seq gap (feeds a non-keyframe with a seq jump) and
// asserts (a) a keyframe is requested IMMEDIATELY, (b) the request is
// edge-triggered (not spammed while the gap persists), and (c) the
// stream resyncs on the wire within ~1 frame when the request is
// honored. PRE-Fix-2 this test is RED: setKeyframeRequestHook does not
// exist (compile failure) and the hook would never fire on a gap.
TEST(MediaServerTest, GapDropRequestsKeyframeAndResyncsImmediately) {
  media::StreamRegistry streams;
  FixedShared shared;
  app::LatestFrameStore store;  // the REAL drop-obsolete store
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, store, keys, shared, testNonce());

  // The keyframe-request hook records the request (production wires it
  // to CaptureSessionManager::requestKeyframe, deferred to the session
  // worker — HI-BOX-ENCODE-CRASH-FIX H3).
  std::atomic<int> keyframe_requests{0};
  // Heap-allocate the mutex+string the hook writes: the hook runs on the
  // MediaServer push-loop WORKER thread, and a test-body stack-local
  // std::mutex proved unreliable to lock from that thread on this
  // toolchain (EINVAL), while heap/static storage works. The atomic
  // counter is fine stack-local (lock-free — no pthread_mutex involved).
  // Production is unaffected: the wired hook locks only long-lived heap
  // mutexes (CaptureSessionManager impl/Session).
  struct ReqState {
    std::mutex mu;
    std::string last_window;
  };
  auto req_state = std::make_unique<ReqState>();
  server.setKeyframeRequestHook(
      [&keyframe_requests, state = req_state.get()](
          const std::string& window_id) {
        keyframe_requests++;
        std::lock_guard<std::mutex> lk(state->mu);
        state->last_window = window_id;
      });

  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);
  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));  // register

  media::MediaHeader h;
  std::vector<uint8_t> pt;

  // Establish the stream on a keyframe (seq 0) — §9.5.
  store.onEncodedFrame(frame(0, true, 'a'));
  ASSERT_TRUE(c.readPacket(h, pt));
  EXPECT_EQ(h.frame_seq, 0u);
  EXPECT_TRUE(h.flags & media::kFlagKeyframe);
  EXPECT_EQ(keyframe_requests.load(), 0)
      << "no gap yet — the hook must not fire on a healthy stream";

  // Force a GAP: feed a non-keyframe at seq 5 (skipping 1-4). The push
  // loop must drop it (gap, FR-06) AND request a keyframe IMMEDIATELY
  // (Fix 2) — not wait for the next scheduled IDR.
  store.onEncodedFrame(frame(5, false, 'b'));
  const auto req_deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (keyframe_requests.load() < 1 &&
         std::chrono::steady_clock::now() < req_deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_GE(keyframe_requests.load(), 1)
      << "the seq-gap drop did not request a keyframe — the starvation "
         "window is still ~2s (waiting for the next SCHEDULED IDR); "
         "HI-BOX-NO-VIDEO-FIX-V6 Fix 2 regressed";
  {
    std::lock_guard<std::mutex> lk(req_state->mu);
    EXPECT_EQ(req_state->last_window, std::string(ScriptedFrames::kWin));
  }

  // Edge-triggered per gap episode: while the gap persists (the slot
  // still holds the gapped non-keyframe) the loop drops it again each
  // tick, but must NOT re-request (no spam — production would flood
  // the encoder with keyframe requests).
  const int calls_after_first = keyframe_requests.load();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));  // ~15 ticks
  EXPECT_EQ(keyframe_requests.load(), calls_after_first)
      << "the keyframe request spammed every gap-drop tick (edge "
         "trigger regressed)";

  // The encoder honors the request: a resync keyframe (seq 6 — the next
  // monotonic seq after the gap at last_sent=0) reaches the wire within
  // ~1 frame (bounded), collapsing the starvation window.
  store.onEncodedFrame(frame(6, true, 'c'));
  bool resynced = false;
  const auto resync_deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!resynced && std::chrono::steady_clock::now() < resync_deadline) {
    if (c.readPacket(h, pt)) {
      resynced = (h.frame_seq == 6u) && (h.flags & media::kFlagKeyframe);
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  EXPECT_TRUE(resynced)
      << "the resync keyframe did not reach the wire within ~1 frame — "
         "the stream waited for the next SCHEDULED IDR (Fix 2 regressed)";
  server.stop();
}

TEST(PairedKeyStoreTest, RefcountsAndTransitions) {
  app::PairedKeyStore store;
  std::vector<std::string> new_keys;
  store.setOnNewKey([&](const std::string& k) { new_keys.push_back(k); });

  const std::string k1 = std::string(64, '1');
  const std::string k2 = std::string(64, '2');

  EXPECT_TRUE(store.empty());
  store.acquire(k1);
  EXPECT_EQ(store.size(), 1u);
  EXPECT_EQ(store.latestKey(), k1);
  store.acquire(k1);  // two live sessions, one key
  EXPECT_EQ(store.size(), 1u);
  EXPECT_EQ(store.activeKeys().size(), 1u);
  store.acquire(k2);  // second key (a re-pairing epoch)
  EXPECT_EQ(store.size(), 2u);
  EXPECT_EQ(store.latestKey(), k2);

  store.release(k1);
  EXPECT_EQ(store.size(), 2u);  // still one holder
  store.release(k1);
  EXPECT_EQ(store.size(), 1u);  // 0 holders -> removed
  store.release(k1);            // unknown key: no-op, never negative
  EXPECT_EQ(store.size(), 1u);
  store.release(k2);
  EXPECT_TRUE(store.empty());

  EXPECT_EQ(new_keys, (std::vector<std::string>{k1, k2}));  // only 0->1
}

// ------------------------------------------------------------------ P8a

// P8a (H-NET, design note §6.1 T1): the media_stats event must carry
// the NEW Lane-A per-stream sent counters and the Lane-B transport
// retransmit fields as DISTINCT named families (anti-conflation rule
// 2: never one merged "packet loss" number). With the DEFAULT seam
// (unavailable on every platform — the T4 probe verdict: the Win32
// eStats path is unusable for the non-elevated session-1 host
// process), Lane B is honestly NOT OBSERVABLE: the event carries
// tcp_retransmits=NA, NEVER a fabricated zero.
//
// STRING-ONLY assertions (design §6.1): this test has NO compile
// dependency on the new APIs — it compiles against current production
// and FAILS AT RUNTIME pre-fix because the fields do not exist (the
// sharp RED for P8a).
TEST(MediaServerTest, MediaStatsEventCarriesTransportAndPerStreamCounters) {
  media::StreamRegistry streams;
  FixedShared shared;
  app::LatestFrameStore store;
  TestKeys keys;
  FakeAead aead;
  std::mutex ev_mu;
  std::vector<std::pair<std::string, std::string>> events;
  net::MediaServer server(aead, streams, store, keys, shared, testNonce(),
                          [&](const std::string& event,
                              const std::string& detail) {
                            std::lock_guard<std::mutex> lk(ev_mu);
                            events.push_back({event, detail});
                          });
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));  // register

  // Feed a few frames so the per-stream sent counters advance.
  for (uint32_t seq = 0; seq < 5; seq++) {
    store.onEncodedFrame(frame(seq, seq == 0, 'a'));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  // Bounded wait for the media_stats event (periodic ~2s).
  bool found = false;
  std::string detail;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(8);
  while (!found && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::lock_guard<std::mutex> lk(ev_mu);
    for (const auto& ev : events) {
      if (ev.first == "media_stats") {
        found = true;
        detail = ev.second;
        break;
      }
    }
  }
  ASSERT_TRUE(found)
      << "no media_stats event within 8s (the Fix-3 event regressed)";

  // Lane A (design §5): the per-stream §9.4 sent counter family is
  // present — the multi-stream E2E attribution Lane A requires
  // (packets_sent alone is server-global).
  EXPECT_NE(detail.find("stream_sent."), std::string::npos)
      << "the per-stream sent counter family is missing from "
         "media_stats (P8a Lane A regressed)";
  EXPECT_NE(detail.find("stream_sent.test-win="), std::string::npos)
      << "the per-stream counter for the shared window is missing "
         "(P8a Lane A regressed)";

  // Lane B (design §5): the transport family is present as a DISTINCT
  // name. With the default (unavailable) seam it is the honest
  // NOT-OBSERVABLE marker NA — never a fabricated zero (T4 verdict).
  EXPECT_NE(detail.find("tcp_retransmits="), std::string::npos)
      << "the transport retransmit family is missing from media_stats "
         "(P8a Lane B regressed)";
  EXPECT_NE(detail.find("tcp_retransmits=NA"), std::string::npos)
      << "with the default (unavailable) seam the transport family "
         "must be the honest NOT-OBSERVABLE marker NA, never a "
         "fabricated zero (P8a T4 verdict)";

  // The Fix-3 fields are intact (regression guard).
  EXPECT_NE(detail.find("frames_stored="), std::string::npos);
  EXPECT_NE(detail.find("packets_sent="), std::string::npos);
  EXPECT_NE(detail.find("obsolete_drops="), std::string::npos);
  EXPECT_NE(detail.find("keyframes_sent="), std::string::npos);
  EXPECT_NE(detail.find("delivered_fps="), std::string::npos);

  // Secret-free (house log rules): the session key must NEVER appear,
  // and no payload/tag bytes may leak. FakeAead's 0xA5 tag bytes are
  // non-printable — any payload leak into the detail string fails the
  // printability check below.
  EXPECT_EQ(detail.find(TestKeys::kKey), std::string::npos);
  for (char ch : detail) {
    EXPECT_TRUE(ch == ' ' || (ch >= 0x21 && ch <= 0x7E))
        << "media_stats detail contains a non-printable byte — "
           "payload leak (house log rules)";
  }
  server.stop();
}

// P8a (H-NET, design note §6.1 T2): the deliberate obsolete-drop
// family and the transport retransmit family are DISTINCT counters —
// app-layer FR-06 drops are counted as obsolete_drops, the transport
// reports its own counters (zero on clean loopback — §6.4: loopback
// genuinely cannot induce loss), and the E2E wire balance holds (what
// the host handed to TCP, the test client read off the wire).
//
// Fault: the proven batch-burst overwrite mechanism
// (SeqResetBurstStarvesStreamMechanism): a seq-reset burst lands in
// the REAL drop-obsolete store faster than the push loop drains it ->
// genuine FR-06 gap drops (obsolete_drops > 0) while the injected
// FAKE transport seam reports zero retransmits. This test needs the
// P8a seam scaffolding to compile; its RED is RUNTIME (the new event
// fields are missing pre-fix — the T1 mechanism) plus the per-stream
// balance assertion.
TEST(MediaServerTest,
     DeliberateObsoleteDropsCountedSeparatelyFromTransport) {
  media::StreamRegistry streams;
  FixedShared shared;
  app::LatestFrameStore store;  // the REAL drop-obsolete store
  TestKeys keys;
  FakeAead aead;

  // The fake transport seam: clean loopback TCP (no retransmits —
  // design §6.4: the fake pins the counter SEMANTICS + seam plumbing;
  // real retransmission behavior is evidenced by the runner probe +
  // the live LAN run only).
  auto tcp_stats = std::make_shared<net::FakeTcpConnectionStats>();
  tcp_stats->next.available = true;
  tcp_stats->next.retransmit_count = 0;
  tcp_stats->next.segments_sent = 0;

  std::mutex ev_mu;
  std::vector<std::pair<std::string, std::string>> events;
  net::MediaServer server(aead, streams, store, keys, shared, testNonce(),
                          [&](const std::string& event,
                              const std::string& detail) {
                            std::lock_guard<std::mutex> lk(ev_mu);
                            events.push_back({event, detail});
                          });
  server.setTcpConnectionStats(tcp_stats);

  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  // Batch 1 (pre-client, as in production): an 8-frame burst; the
  // stream starts on the retained §9.5 anchor keyframe.
  for (uint32_t seq = 0; seq < 8; seq++) {
    store.onEncodedFrame(frame(seq, seq == 0, 'a'));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(120));

  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);

  // The anchor keyframe reaches the wire (the stream is established;
  // wire packet #1).
  media::MediaHeader h;
  std::vector<uint8_t> pt;
  ASSERT_TRUE(c.readPacket(h, pt))
      << "the §9.5 anchor never reached the wire";
  EXPECT_TRUE((h.flags & media::kFlagKeyframe) != 0);

  // Batch 2 (the proven overwrite fault): frame_seq RESTARTS and the
  // burst outruns the push loop -> the drop-obsolete slot ends on a
  // non-keyframe with a seq gap -> genuine FR-06 gap drops accumulate
  // (obsolete_drops > 0) while the transport reports zero.
  for (uint32_t seq = 0; seq < 8; seq++) {
    store.onEncodedFrame(frame(seq, seq == 0, 'b'));
  }
  uint64_t drops = 0;
  for (int i = 0; i < 60 && drops == 0; i++) {  // up to 3s
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    drops = server.obsoleteDrops();
  }
  EXPECT_GT(drops, 0u)
      << "the deliberate obsolete-drop fault did not fire — the "
         "separation test proves nothing (P8a T2)";

  // Drain the wire (bounded): what the host handed to TCP must ALL
  // reach the test client (the E2E balance; loopback TCP neither
  // drops nor reorders — design §6.4).
  uint64_t wire_packets = 1;  // the anchor read above
  const auto drain_deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (std::chrono::steady_clock::now() < drain_deadline) {
    media::MediaHeader hh;
    std::vector<uint8_t> ptt;
    if (!c.readPacket(hh, ptt)) break;  // channel drained
    wire_packets++;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(200));  // stragglers
  const uint64_t sent = server.packetsSent();
  EXPECT_EQ(wire_packets, sent)
      << "E2E wire balance broken: the client read " << wire_packets
      << " packets but the host counted " << sent
      << " — obsolete drops must never corrupt the wire accounting "
         "(P8a T2)";

  // The separation: the media_stats event carries BOTH families with
  // distinct names — the app-layer drop family (obsolete_drops, counted
  // > 0 above) AND the transport family reporting its OWN counters
  // (zero on clean loopback). Capture the LAST event (post-fault).
  bool found = false;
  std::string detail;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(8);
  while (!found && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::lock_guard<std::mutex> lk(ev_mu);
    for (const auto& ev : events) {
      if (ev.first == "media_stats") {
        found = true;
        detail = ev.second;  // keep scanning: the LAST event wins
      }
    }
  }
  ASSERT_TRUE(found) << "no media_stats event within 8s";
  EXPECT_NE(detail.find("obsolete_drops="), std::string::npos)
      << "the app-layer drop family is missing from media_stats";
  EXPECT_NE(detail.find("stream_sent.test-win="), std::string::npos)
      << "the per-stream sent counter family is missing (P8a Lane A)";
  EXPECT_NE(detail.find("tcp_retransmits=0"), std::string::npos)
      << "the transport family must report its OWN counter (zero on "
         "clean loopback) — distinct from obsolete_drops (P8a T2 "
         "separation; anti-conflation rule 2)";
  EXPECT_NE(detail.find("tcp_retransmits_delta=0"), std::string::npos)
      << "the transport interval delta must be zero on clean loopback";

  // The seam was actually consulted (plumbing pin) and saw the real
  // media-connection identity (the query is per-connection, not
  // global).
  EXPECT_GT(tcp_stats->queryCount(), 0u)
      << "the media_stats event never queried the transport seam";
  EXPECT_EQ(tcp_stats->lastPeerIp(), std::string("127.0.0.1"));
  EXPECT_GT(tcp_stats->lastPeerPort(), 0);
  EXPECT_GT(tcp_stats->lastLocalPort(), 0);

  server.stop();
}
