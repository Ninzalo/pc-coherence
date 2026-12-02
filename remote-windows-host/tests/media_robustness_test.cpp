// RW-H-022 (H-NET/H-SEC): media-channel malformed/oversized robustness
// suite. Portable (macOS + Windows runner). Exercises the REAL media parse
// path for "an on-LAN attacker or a buggy client can't crash/DoS the host,
// and a fresh consumer still recovers":
//  * the §9.4 header parse (media::parseHeader) rejects bad magic/version,
//    an oversize payload_len beyond the wire limit, and a truncated header;
//  * the §9.4/§9.3 AEAD open (the AES-256-GCM tag check) rejects a
//    truncated ciphertext and a bad/short tag (here with a tag-checking
//    fake; the REAL CNG tag check is exercised on the Windows runner in
//    media_aead_cng_test.cpp);
//  * the MediaServer push loop drops a NON-keyframe whose frame_seq has a
//    gap (broken frame_seq) gracefully (counted, never queued, no crash)
//    and a FRESH consumer still starts on a keyframe (the §9.5
//    latest_keyframe anchor) — the session is not corrupted.
// All waits are bounded; no real WGC/encode.

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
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

namespace {

using namespace remotewindows;

// Tag-checking fake AEAD (the channel logic under test; the real
// AES-256-GCM tag check is covered by the RW-H-007 vectors + the WIN32
// CNG test). Mirrors the real backend's contract: open() is a no-op
// failure on in_len < 16 (no room for the tag) and on a bad tag.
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

class TestKeys : public net::IMediaKeyProvider {
 public:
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

class FixedShared : public net::IMediaSharedProvider {
 public:
  static const char* kWin;
  std::vector<std::string> sharedWindowIds() const override {
    return {kWin};
  }
};
const char* FixedShared::kWin = "robust-win";

// Scripted frame provider WITH the §9.5 keyframe anchor: latest() walks the
// script once then holds the last frame (drop-obsolete); latestKeyframe()
// returns the most recent keyframe (the anchor a fresh consumer starts on).
class AnchoredFrames : public net::IMediaFrameProvider {
 public:
  explicit AnchoredFrames(std::vector<core::EncodedFrame> script)
      : script_(std::move(script)) {}
  std::optional<core::EncodedFrame> latest(
      const std::string& window_id) const override {
    if (window_id != FixedShared::kWin) return std::nullopt;
    std::lock_guard<std::mutex> lk(mu_);
    if (idx_ >= script_.size()) return script_.back();
    return script_[idx_++];
  }
  std::optional<core::EncodedFrame> latestKeyframe(
      const std::string& window_id) const override {
    if (window_id != FixedShared::kWin) return std::nullopt;
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = script_.rbegin(); it != script_.rend(); ++it)
      if (it->keyframe) return *it;
    return std::nullopt;
  }
  std::vector<std::string> knownWindowIds() const override {
    return {FixedShared::kWin};
  }

 private:
  mutable std::mutex mu_;
  std::vector<core::EncodedFrame> script_;
  mutable size_t idx_ = 0;
};

core::EncodedFrame frame(uint32_t seq, bool keyframe, char tag) {
  core::EncodedFrame f;
  f.window_id = FixedShared::kWin;
  f.frame_seq = seq;
  f.keyframe = keyframe;
  f.payload = {uint8_t(tag)};
  return f;
}

// In-process media client: performs the §9.2 handshake + reads §9.4 packets.
class MediaClient {
 public:
  bool connect(uint16_t port, std::string& err) {
    const bool ok = sock_.connectTo("127.0.0.1", port, err);
    if (ok && !sock_.setRecvTimeoutMs(1500, err)) return false;
    return ok;
  }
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

}  // namespace

// The §9.4 header parse rejects bad magic / version / oversize / truncated.
TEST(MediaRobustness, FramingRejectsMalformedHeader) {
  media::MediaHeader out{};
  std::vector<uint8_t> wire = media::serializeHeader({});  // 13 valid bytes

  // Bad magic.
  wire[0] = 0x53;
  EXPECT_FALSE(media::parseHeader(wire.data(), wire.size(), out));
  // Bad version.
  wire[0] = media::kMediaMagic;
  wire[1] = 2;
  EXPECT_FALSE(media::parseHeader(wire.data(), wire.size(), out));
  // Oversize payload_len beyond the wire limit (16 MiB + 1).
  wire[1] = media::kMediaFormatVersion;
  wire[9] = 0x01;
  wire[10] = 0x00;
  wire[11] = 0x00;
  wire[12] = 0x01;  // 0x00010001 = 16 MiB + 1 (LE in bytes 9..12)
  EXPECT_FALSE(media::parseHeader(wire.data(), wire.size(), out));
  // Exactly 16 MiB is the boundary and IS allowed.
  wire[9] = 0x00;
  wire[10] = 0x00;
  wire[11] = 0x00;
  wire[12] = 0x01;  // 0x00010000 = 16 MiB
  EXPECT_TRUE(media::parseHeader(wire.data(), wire.size(), out));
  EXPECT_EQ(out.payload_len, 16u * 1024u * 1024u);
  // Truncated header (any length < 13).
  for (size_t len = 0; len < media::kMediaHeaderBytes; ++len)
    EXPECT_FALSE(media::parseHeader(wire.data(), len, out)) << "len=" << len;
}

// The AEAD open rejects a truncated ciphertext + a bad/short tag (the
// AES-256-GCM tag check), with no partial write.
TEST(MediaRobustness, AeadOpenRejectsTruncatedAndBadTag) {
  FakeAead aead;
  const auto key = keyBytes();
  const std::array<uint8_t, 12> nonce = {'a', 'b', 'c', 'd', 'e', 'f', 'g',
                                         'h', 'i', 'j', 'k', 'l'};
  const std::vector<uint8_t> pt(32, 0x5A);
  std::vector<uint8_t> blob(pt.size() + media::kMediaGcmTagBytes);
  size_t out_len = 0;
  ASSERT_TRUE(aead.seal(key.data(), nonce.data(), pt.data(), pt.size(),
                        blob.data(), out_len));
  ASSERT_EQ(out_len, pt.size() + media::kMediaGcmTagBytes);

  std::vector<uint8_t> out(32);
  // (a) Truncated: no room for the 16-byte tag.
  size_t n = 0;
  EXPECT_FALSE(aead.open(key.data(), nonce.data(), blob.data(), 10, out.data(),
                         n));
  // (b) Truncated ciphertext: more than 16 bytes but a bad tag region.
  EXPECT_FALSE(aead.open(key.data(), nonce.data(), blob.data(), 20, out.data(),
                         n));
  // (c) Bad tag: intact length, one tag byte corrupted.
  std::vector<uint8_t> badtag = blob;
  badtag[badtag.size() - 1] ^= 0xFF;
  EXPECT_FALSE(aead.open(key.data(), nonce.data(), badtag.data(), badtag.size(),
                         out.data(), n));
  // Control: the unmodified blob opens to the original plaintext.
  n = 0;
  ASSERT_TRUE(aead.open(key.data(), nonce.data(), blob.data(), blob.size(),
                        out.data(), n));
  EXPECT_EQ(n, pt.size());
  EXPECT_EQ(out, pt);
}

// A NON-keyframe whose frame_seq has a gap (broken frame_seq) is DROPPED
// gracefully (counted, never queued, no crash), and a FRESH consumer still
// starts on a keyframe (the §9.5 anchor) — the session is not corrupted.
TEST(MediaRobustness, BrokenFrameSeqDroppedAndFreshConsumerGetsKeyframe) {
  FakeAead aead;
  media::StreamRegistry streams;
  // keyframe(0) then a GAP to a non-keyframe(5): the non-keyframe is
  // obsolete for a fresh connection (seq 5 != last_sent+1) and must be
  // dropped; the live "latest" ends up a non-keyframe, so the §9.5 anchor
  // (latestKeyframe) is what a fresh consumer must start on.
  AnchoredFrames frames({frame(0, /*keyframe=*/true, 'K'),
                         frame(5, /*keyframe=*/false, 'N')});
  TestKeys keys;
  FixedShared shared;
  net::MediaServer server(aead, streams, frames, keys, shared,
                          [] { return std::array<uint8_t, 16>{}; });
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  auto port = server.port(err);

  // First consumer: the first packet on the stream MUST be a keyframe.
  {
    MediaClient c;
    ASSERT_TRUE(c.connect(port, err)) << err;
    EXPECT_EQ(c.handshake(), 0x01);
    media::MediaHeader h{};
    std::vector<uint8_t> pt;
    ASSERT_TRUE(c.readPacket(h, pt)) << "first consumer should get a packet";
    EXPECT_TRUE(h.flags & media::kFlagKeyframe)
        << "first packet on a stream must be a keyframe (§9.5)";
  }

  // Let the push loop tick a few times: the broken-seq non-keyframe(5) is
  // dropped (never queued). Bounded wait.
  for (int i = 0; i < 10 && server.obsoleteDrops() < 1; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  EXPECT_GE(server.obsoleteDrops(), 1u)
      << "a non-keyframe with a frame_seq gap must be dropped (not queued)";

  // A FRESH consumer still starts on a keyframe (the session was not
  // corrupted by the broken frame_seq): the §9.5 latest_keyframe anchor.
  {
    MediaClient c;
    ASSERT_TRUE(c.connect(port, err)) << err;
    EXPECT_EQ(c.handshake(), 0x01);
    media::MediaHeader h{};
    std::vector<uint8_t> pt;
    ASSERT_TRUE(c.readPacket(h, pt)) << "fresh consumer should get a packet";
    EXPECT_TRUE(h.flags & media::kFlagKeyframe)
        << "a fresh consumer must still start on a keyframe (§9.5 anchor)";
  }

  server.stop();
}
