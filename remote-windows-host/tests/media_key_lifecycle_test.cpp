// RW-H-014 (H-FOUND): regression test for the production §9.2 paired-key
// ACCEPT path — the full real wiring (SignalingSessionHandler key
// lifecycle over a real signaling exchange + MediaServer §9.2 handshake
// verification against the live PairedKeyStore).
//
// Root cause guarded here (T2-DEBUG-1): pairing state must PERSIST across
// a signaling disconnect (PROTOCOL §7.6: "On any disconnect the Host
// resets per-connection key/button state and sequence trackers; pairing
// state persists"). The media channel (§9.2/§9.7) is authenticated by the
// paired session key and is a SEPARATE long-lived connection (TCP 47988)
// from signaling (TCP 47987); the client therefore opens media after its
// signaling connection has ended. Releasing the paired key on disconnect
// would drop it out of "the currently-paired session keys" (§9.2) and
// reject a valid media handshake. The key must instead persist until a
// later pairing epoch supersedes it.
//
// This test runs the REAL handler + REAL store + REAL media server on
// 127.0.0.1 (portable: no Win32, deterministic fake AEAD). It is the
// tight feedback loop for the selftest's media stage (which is bundled
// into the Windows-only rwh-host executable).
//
// All waits are bounded; the servers' stop() joins every worker
// (RW-H-013), so the test can never hang or outlive the fakes.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "app/LatestFrameStore.hpp"
#include "app/PairedKeyStore.hpp"
#include "app/SessionAuth.hpp"
#include "core/capture_encoder.hpp"
#include "core/pairing.hpp"
#include "core/protocol_types.hpp"
#include "media/aead.hpp"
#include "media/hmac_sha256.hpp"
#include "media/media_framing.hpp"
#include "media/stream_registry.hpp"
#include "network/media_server.hpp"
#include "network/signaling_client.hpp"
#include "network/signaling_server.hpp"
#include "network/tcp_socket.hpp"

#include <gtest/gtest.h>

namespace {

using namespace remotewindows;

// Tag-only fake AEAD (channel logic under test; the real AES-256-GCM
// backend is covered by the RW-H-007 vectors + the WIN32 integration).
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

// One deterministic window ("kc-win"); frame 0 is a keyframe (§9.5).
class KcFrames : public net::IMediaFrameProvider {
 public:
  static const char* kWin;
  std::optional<core::EncodedFrame> latest(
      const std::string& window_id) const override {
    if (window_id != kWin) return std::nullopt;
    std::lock_guard<std::mutex> lk(mu_);
    core::EncodedFrame f;
    f.window_id = kWin;
    f.frame_seq = next_++;
    f.keyframe = (f.frame_seq == 0);
    f.payload = {'k', 'e', 'y'};
    return f;
  }
  std::vector<std::string> knownWindowIds() const override { return {kWin}; }

 private:
  mutable std::mutex mu_;
  mutable uint32_t next_ = 0;
};
const char* KcFrames::kWin = "kc-win";

class KcShared : public net::IMediaSharedProvider {
 public:
  std::vector<std::string> sharedWindowIds() const override {
    return {KcFrames::kWin};
  }
};

// Adapts the app-layer PairedKeyStore to the media server's key view —
// the SAME adapter the production app (AppController.cpp) and the
// selftest use.
class StoreKeys : public net::IMediaKeyProvider {
 public:
  explicit StoreKeys(const app::PairedKeyStore* store) : store_(store) {}
  std::string latestKey() const override {
    return store_ ? store_->latestKey() : std::string();
  }
  std::vector<std::string> activeKeys() const override {
    return store_ ? store_->activeKeys() : std::vector<std::string>{};
  }
 private:
  const app::PairedKeyStore* store_;
};

net::MediaServer::NonceSource kcNonce() {
  // static: the counter must outlive the returned lambda (the media
  // server holds the std::function across worker threads); a local
  // captured by reference would dangle once this function returns.
  static std::atomic<uint64_t> ctr{0};
  return []() -> std::array<uint8_t, 16> {
    std::array<uint8_t, 16> n{};
    const uint64_t v = ctr.fetch_add(0x9E3779B97F4A7C15);
    std::memcpy(n.data(), &v, 8);
    std::memcpy(n.data() + 8, &ctr, 8);
    return n;
  };
}

bool readExact(net::TcpSocket& s, uint8_t* buf, size_t n,
               std::chrono::milliseconds timeout) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  size_t got = 0;
  while (got < n) {
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::string err;
    const std::int64_t rc = s.recvSome(buf + got, n - got, err);
    if (rc <= 0) return false;
    got += static_cast<size_t>(rc);
  }
  return true;
}

// 64-char lowercase hex -> 32 raw bytes.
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

// Performs the real §9.2 handshake against `port` under `key_hex`;
// returns the result byte (0x00/0x01) or 0xFF on timeout/close.
uint8_t doHandshake(uint16_t port, const std::string& key_hex) {
  net::TcpSocket s;
  std::string err;
  if (!s.connectTo("127.0.0.1", port, err)) return 0xFF;
  uint8_t nonce16[16] = {0};
  if (!readExact(s, nonce16, sizeof(nonce16),
                 std::chrono::milliseconds(3000)))
    return 0xFF;
  uint8_t msg[29];
  std::memcpy(msg, "rwh-media-v1|", 13);
  std::memcpy(msg + 13, nonce16, 16);
  std::array<uint8_t, 32> kb{};
  if (!hexTo32(key_hex, kb)) return 0xFF;
  const auto mac = media::hmacSha256(kb.data(), 32, msg, 29);
  if (!s.sendAll(mac.data(), mac.size(), err)) return 0xFF;
  uint8_t r = 0xFF;
  if (!readExact(s, &r, 1, std::chrono::milliseconds(3000))) return 0xFF;
  s.close();
  return r;
}

}  // namespace

// The paired key must survive the signaling disconnect and still accept
// the §9.2 media handshake (PROTOCOL §7.6 pairing-persists + §9.2).
TEST(MediaKeyLifecycle, PairedKeyPersistsAcrossSignalingDisconnect) {
  app::PairedKeyStore key_store;
  app::Logger* log = nullptr;  // handler accepts nullptr log
  app::SignalingSessionHandler handler("kc-host", log, nullptr, &key_store);
  net::SignalingServer server(&handler);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t sport = server.port(err);

  std::string code, host;
  {
    net::SignalingClient client;
    ASSERT_TRUE(client.connectTo("127.0.0.1", sport, err));
    auto read = [&client, &err]() -> std::optional<protocol::Envelope> {
      std::string ec;
      return client.readEnvelope(5000, err, ec);
    };

    // 1. Client HELLO (product_name must be the canonical client id for
    //    validation; see core/protocol_validation.cpp).
    protocol::Envelope hello;
    hello.kind = "hello";
    protocol::Hello h;
    h.product_name = "macos-client";
    h.app_version = "0.1.0";
    h.capabilities = {protocol::Capability::APP_CATALOG,
                      protocol::Capability::INPUT};
    hello.payload = h;
    ASSERT_TRUE(client.sendEnvelope(hello, err));

    // 2. Host HELLO.
    const auto r1 = read();
    ASSERT_TRUE(r1 && r1->kind == "hello") << err;

    // 3. Host PAIRING_CHALLENGE (nonce + host name).
    const auto r2 = read();
    ASSERT_TRUE(r2 && r2->kind == "pairing_challenge") << err;
    std::string nonce;
    if (const auto* pc =
            std::get_if<protocol::PairingChallenge>(&r2->payload)) {
      nonce = pc->challenge_nonce.value_or("");
      host = pc->host_name.value_or("");
    }
    ASSERT_FALSE(nonce.empty()) << "challenge without nonce";

    // 4. Client pairing attempt (in-process code, simulating the user).
    code = handler.currentPairingCode();
    ASSERT_FALSE(code.empty());
    protocol::Envelope attempt;
    attempt.kind = "pairing_challenge";
    protocol::PairingChallenge pc;
    pc.one_time_code = code;
    pc.challenge_nonce = nonce;
    pc.host_name = host;
    attempt.payload = pc;
    ASSERT_TRUE(client.sendEnvelope(attempt, err));

    // 5. Host PAIRING_RESULT(accepted).
    const auto r3 = read();
    ASSERT_TRUE(r3 && r3->kind == "pairing_result") << err;
    const auto* pr = std::get_if<protocol::PairingResult>(&r3->payload);
    ASSERT_NE(pr, nullptr);
    ASSERT_TRUE(pr->accepted) << "pairing rejected: " << pr->error_code;
    client.close();
  }

  // The signaling session is gone. Wait (bounded) for the server to
  // process the disconnection so the accept path is exercised in the
  // post-disconnect state — exactly the selftest's ordering.
  {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (server.connectionCount() != 0 &&
           std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  // The derived session key is what the client presents for §9.2.
  const std::string session_key =
      core::PairingManager::deriveSessionKey(code, host);
  ASSERT_EQ(session_key.size(), 64u);

  media::StreamRegistry streams;
  FakeAead aead;
  KcFrames frames;
  KcShared shared;
  StoreKeys keys(&key_store);
  net::MediaServer media_server(aead, streams, frames, keys, shared,
                                kcNonce(), nullptr);
  ASSERT_TRUE(media_server.start("127.0.0.1", 0, err));
  const uint16_t mport = media_server.port(err);

  // §9.2: the handshake under the real paired key must be ACCEPTED even
  // though the signaling connection is closed (pairing state persists,
  // §7.6). A wrong key must still be rejected (the §9.2 gate holds).
  EXPECT_EQ(doHandshake(mport, std::string(64, '0')), 0x00)
      << "wrong-key proof must be rejected (the §9.2 gate)";
  EXPECT_EQ(doHandshake(mport, session_key), 0x01)
      << "paired key must be accepted after the signaling disconnect";
  EXPECT_EQ(media_server.handshakeAccepts(), 1u);
  EXPECT_EQ(media_server.handshakeRejects(), 1u);
  media_server.stop();
  server.stop();
}

// A later pairing epoch supersedes the previous key: after re-pairing
// with a fresh code, the OLD key is no longer accepted and the NEW key
// is. (Bounds the store so it never accumulates stale keys.)
TEST(MediaKeyLifecycle, NewPairingSupersedesPreviousKey) {
  app::PairedKeyStore key_store;
  app::Logger* log = nullptr;
  app::SignalingSessionHandler handler("kc-host", log, nullptr, &key_store);
  net::SignalingServer server(&handler);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t sport = server.port(err);

  auto pairOnce = [&](std::string& out_key) {
    net::SignalingClient client;
    ASSERT_TRUE(client.connectTo("127.0.0.1", sport, err));
    auto read = [&client, &err]() -> std::optional<protocol::Envelope> {
      std::string ec;
      return client.readEnvelope(5000, err, ec);
    };
    protocol::Envelope hello;
    hello.kind = "hello";
    protocol::Hello h;
    h.product_name = "macos-client";
    h.app_version = "0.1.0";
    h.capabilities = {protocol::Capability::APP_CATALOG,
                      protocol::Capability::INPUT};
    hello.payload = h;
    ASSERT_TRUE(client.sendEnvelope(hello, err));
    const auto r1 = read();
    ASSERT_TRUE(r1 && r1->kind == "hello");
    const auto r2 = read();
    ASSERT_TRUE(r2 && r2->kind == "pairing_challenge");
    std::string nonce, host;
    if (const auto* pc =
            std::get_if<protocol::PairingChallenge>(&r2->payload)) {
      nonce = pc->challenge_nonce.value_or("");
      host = pc->host_name.value_or("");
    }
    const std::string code = handler.currentPairingCode();
    protocol::Envelope attempt;
    attempt.kind = "pairing_challenge";
    protocol::PairingChallenge pc;
    pc.one_time_code = code;
    pc.challenge_nonce = nonce;
    pc.host_name = host;
    attempt.payload = pc;
    ASSERT_TRUE(client.sendEnvelope(attempt, err));
    const auto r3 = read();
    ASSERT_TRUE(r3 && r3->kind == "pairing_result");
    const auto* pr = std::get_if<protocol::PairingResult>(&r3->payload);
    ASSERT_TRUE(pr && pr->accepted)
        << "pairing rejected: " << (pr ? pr->error_code : std::string("null"));
    client.close();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (server.connectionCount() != 0 &&
           std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    out_key = core::PairingManager::deriveSessionKey(code, host);
  };

  std::string key1, key2;
  pairOnce(key1);
  // The one-time code is consumed by the first pairing; generate a fresh
  // epoch (new code) so the second pairing can derive a new key that
  // supersedes the first.
  handler.rotateOrCurrentCode();
  pairOnce(key2);  // fresh code -> new epoch
  ASSERT_NE(key1, key2) << "two epochs must derive different keys";

  media::StreamRegistry streams;
  FakeAead aead;
  KcFrames frames;
  KcShared shared;
  StoreKeys keys(&key_store);
  net::MediaServer media_server(aead, streams, frames, keys, shared,
                                kcNonce(), nullptr);
  ASSERT_TRUE(media_server.start("127.0.0.1", 0, err));
  const uint16_t mport = media_server.port(err);

  EXPECT_EQ(doHandshake(mport, key1), 0x00)
      << "superseded key must be rejected";
  EXPECT_EQ(doHandshake(mport, key2), 0x01) << "current key must be accepted";
  media_server.stop();
  server.stop();
}
