// RW-H-023 (H-NET/H-MEDIA, host half): MULTI-WINDOW LOAD tests — portable
// (runs on macOS AND the Windows runner). Bounded: a FIXED number of
// windows + a bounded number of frames (fake capture/encode output driven
// directly — no real WGC, no unbounded stress).
//
// The host handles MULTIPLE shared windows simultaneously (a main window +
// N auxiliary windows, each with its own capture/encode/push). This file
// pins (fake-backed: deterministic frame/key/AEAD providers):
//
//  * ROUTING: with N windows shared at once, each window's AUs arrive on
//    its OWN §9.4 stream (its own stream_id = first 2 bytes of
//    sha256(window_id)) and the payload on each stream is that window's
//    content — NO cross-window corruption (window A's frame never appears
//    on window B's stream). Each window gets its own stream in the
//    registry (streamsRegistered() == N).
//
//  * PER-WINDOW PACING (RW-H-021 / FR-06 host): each window paces to its
//    OWN FPS target, independently of the others — a higher target emits
//    more AUs, a lower target drops more, and a paused window (target 0)
//    emits nothing. Setting one window's target does not change another
//    window's pacing (the pacer state is per-window).
//
// All waits are bounded; the server's stop() joins every worker
// (RW-H-013), so the test can never hang or outlive the fakes.

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "core/capture_encoder.hpp"
#include "core/frame_rate_service.hpp"
#include "core/protocol_types.hpp"
#include "core/window_registry.hpp"
#include "media/aead.hpp"
#include "media/hmac_sha256.hpp"
#include "media/media_framing.hpp"
#include "media/stream_registry.hpp"
#include "network/media_server.hpp"
#include "network/tcp_socket.hpp"

#include <gtest/gtest.h>

namespace {

using namespace remotewindows;
namespace proto = remotewindows::protocol;
namespace core = remotewindows::core;

// Tag-only fake AEAD (the channel logic under test; the real GCM backend
// is covered elsewhere).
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

// The fixed set of shared windows for the routing test (N=4: a main
// window + 3 auxiliary windows).
const int kNumWindows = 4;
const std::vector<std::string> kWinIds = {"mw-0", "mw-1", "mw-2", "mw-3"};

// Multi-window live frame provider: a SETTABLE drop-obsolete latest frame
// + retained most-recent keyframe per window (driven to model the encoder
// producing AUs for each window).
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

class MultiWindowShared : public net::IMediaSharedProvider {
 public:
  std::vector<std::string> ids = kWinIds;
  std::vector<std::string> sharedWindowIds() const override { return ids; }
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
  std::array<uint8_t, 32> out{};
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    return c - 'a' + 10;
  };
  for (size_t i = 0; i < 32; i++)
    out[i] = static_cast<uint8_t>(
        (val(TestKeys::kKey[2 * i]) << 4) | val(TestKeys::kKey[2 * i + 1]));
  return out;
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

// In-process media client (handshake under the paired key + read packets).
class MediaClient {
 public:
  bool connect(uint16_t port, std::string& err) {
    const bool ok = sock_.connectTo("127.0.0.1", port, err);
    if (ok && !sock_.setRecvTimeoutMs(1000, err)) return false;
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
    if (!readExact(hbuf, sizeof(hbuf), 1000)) return false;
    if (!media::parseHeader(hbuf, sizeof(hbuf), h)) return false;
    if (h.payload_len < media::kMediaGcmTagBytes) return false;
    std::vector<uint8_t> ct(h.payload_len);
    if (!readExact(ct.data(), ct.size(), 1000)) return false;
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

// ------------------------------------------------- registry / pacer helpers

core::NativeWindowInfo windowInfo(const std::string& hwnd, uint32_t pid) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.pid = pid;
  i.tid = pid * 10;
  i.has_title = true;
  i.title = "T";
  i.has_class = true;
  i.window_class = "App";
  i.has_geometry = true;
  i.width_px = 400;
  i.height_px = 300;
  i.dpi_scale_percent = 100;
  i.has_visibility = true;
  i.visible = true;
  i.has_state = true;
  i.enabled = true;
  i.has_z_order = true;
  i.z_order_rank = 0;
  i.has_relationships = true;
  return i;
}

std::string createWindow(core::WindowRegistry& reg, const std::string& hwnd,
                         uint32_t pid) {
  auto n = reg.applyEvent({core::WinEventKind::Create, windowInfo(hwnd, pid)});
  if (n.empty() || n[0].kind != core::RegistryNotificationKind::Announce)
    return {};
  return n[0].window_id;
}

}  // namespace

// ------------------------------------------------------------------ tests

// (b1) MULTI-WINDOW ROUTING: N=4 windows shared at once; each window's AUs
// arrive on its OWN stream (its own stream_id) with its OWN content — no
// cross-window corruption. Every window is registered (N streams).
TEST(MediaMultiWindowLoad, RoutesToCorrectStreams_NoCrossCorruption) {
  media::StreamRegistry streams;
  MultiWindowShared shared;  // all 4 windows shared
  LiveFrames frames;
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, frames, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  // Feed a keyframe (seq 0) + a non-keyframe (seq 1) for EACH window, with
  // a DISTINCT payload per window (payload[0] = 0xA0 + window_index, so the
  // content unambiguously identifies its source window). Bounded: 2 frames
  // per window.
  for (int i = 0; i < kNumWindows; i++) {
    for (uint32_t seq = 0; seq < 2; seq++) {
      core::EncodedFrame f;
      f.window_id = kWinIds[i];
      f.frame_seq = seq;
      f.keyframe = (seq == 0);  // first per-window packet is a keyframe (§9.5)
      f.payload = {static_cast<uint8_t>(0xA0 + i), static_cast<uint8_t>(seq)};
      frames.setLatest(f);
    }
  }

  // Map each window's stream_id -> its index (to verify a packet landed on
  // the correct stream for its content).
  std::map<uint16_t, int> id_to_idx;
  for (int i = 0; i < kNumWindows; i++) {
    uint16_t id = 0;
    ASSERT_TRUE(media::streamIdFor(kWinIds[i], id));
    id_to_idx[id] = i;
  }

  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);

  // All N windows are registered (one stream each).
  const auto reg_deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (server.streamsRegistered() != static_cast<size_t>(kNumWindows) &&
         std::chrono::steady_clock::now() < reg_deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_EQ(server.streamsRegistered(), static_cast<size_t>(kNumWindows));

  // Read packets until we have seen every window (2 frames each = 8
  // packets), with a bounded deadline. Verify each packet: the stream_id
  // maps to exactly one window, and the payload is THAT window's content
  // (no cross-corruption).
  const int kExpected = kNumWindows * 2;  // 8 packets
  media::MediaHeader h;
  std::vector<uint8_t> pt;
  int packets = 0;
  bool cross_corruption = false;
  std::vector<bool> seen(kNumWindows, false);
  int per_window[kNumWindows] = {0, 0, 0, 0};
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (packets < kExpected && std::chrono::steady_clock::now() < deadline) {
    if (!c.readPacket(h, pt)) {
      if (packets == 0) continue;  // bounded retry; the deadline caps it
      break;
    }
    packets++;
    auto it = id_to_idx.find(h.stream_id);
    if (it == id_to_idx.end()) {
      FAIL() << "a packet arrived on an UNKNOWN stream_id " << h.stream_id;
      break;
    }
    const int idx = it->second;
    // The payload MUST be this stream's window's content (no
    // cross-corruption): window idx's content has payload[0] == 0xA0+idx.
    if (pt.empty() || pt[0] != static_cast<uint8_t>(0xA0 + idx)) {
      cross_corruption = true;
      FAIL() << "CROSS-WINDOW CORRUPTION: stream for window " << idx
             << " carried a frame whose content belongs to a different "
             << "window (payload[0]=0x" << std::hex
             << (pt.empty() ? 0 : pt[0]) << ")";
      break;
    }
    seen[idx] = true;
    per_window[idx]++;
  }
  for (int i = 0; i < kNumWindows; i++) {
    EXPECT_TRUE(seen[i]) << "window " << i << " produced NO packets";
    EXPECT_EQ(per_window[i], 2)
        << "window " << i << " should have delivered exactly 2 AUs";
  }
  EXPECT_FALSE(cross_corruption);
  server.stop();
}

// (b2) PER-WINDOW PACING (RW-H-021): each of the N windows paces to its
// OWN FPS target independently of the others. A higher target emits more
// AUs, a lower target drops more, a paused window (target 0) emits
// nothing. The pacer state is per-window — setting one window's target
// does not change another window's pacing.
TEST(MediaMultiWindowLoad, PerWindowPacingIsIndependent) {
  core::WindowRegistry registry;
  core::FrameRateService fps(&registry);
  registry.registerSession("sess-mw", 7);
  const std::vector<std::string> wins = {
      createWindow(registry, "0x6001", 7),
      createWindow(registry, "0x6002", 7),
      createWindow(registry, "0x6003", 7),
      createWindow(registry, "0x6004", 7)};
  ASSERT_EQ(wins.size(), 4u);
  for (const auto& w : wins) ASSERT_FALSE(w.empty());

  // Per-window targets (distinct, well-separated): high / mid / low /
  // paused. A capture rate of 120 fps is above every non-paused target so
  // each window has AUs to drop (pacing is observable).
  const uint32_t targets[kNumWindows] = {60, 30, 10, 0};
  for (int i = 0; i < kNumWindows; i++) {
    proto::FrameRateRequest r;
    r.window_id = wins[i];
    r.target_fps = targets[i];
    r.reason = proto::FrameRateReason::USER_CAP;
    auto out = fps.handle(r, /*paired=*/true, /*now_us=*/1'000'000'000ull);
    EXPECT_EQ(out.state, proto::StreamState::RUNNING);
  }
  EXPECT_EQ(fps.windowCount(), 4u);  // one independent pacer entry per window
  for (int i = 0; i < kNumWindows; i++)
    EXPECT_EQ(fps.targetFps(wins[i]), targets[i]);

  // Drive a bounded AU stream for EACH window (120 AUs at a 120 fps
  // capture, a keyframe every 16 frames — the encoder's IDR cadence),
  // INTERLEAVED round-robin to model concurrent multi-window production.
  // First frame per window is a keyframe (clears the pacer's re-sync
  // await so subsequent non-keyframes are paced, not dropped-for-resync).
  const uint64_t t0 = 1'000'000'000ull;
  const double period_us = 1e6 / 120.0;  // 120 fps capture
  const uint32_t n_frames = 120;
  for (uint32_t k = 0; k < n_frames; k++) {
    for (int i = 0; i < kNumWindows; i++) {
      core::EncodedFrame f;
      f.window_id = wins[i];
      f.source_seq = k;
      f.frame_seq = k;
      f.keyframe = (k % 16 == 0);
      f.payload = {static_cast<uint8_t>(i)};
      fps.push(f, t0 + static_cast<uint64_t>(std::llround(k * period_us)));
    }
  }

  // Per-window pacing is INDEPENDENT: the emitted count tracks the window's
  // OWN target (higher target -> more emitted), and every non-paused window
  // dropped AUs (target < capture). The ordering is robust to the exact
  // phase-accumulator rounding.
  const uint64_t e_hi = fps.emitted(wins[0]);  // 60 fps
  const uint64_t e_mid = fps.emitted(wins[1]);  // 30 fps
  const uint64_t e_lo = fps.emitted(wins[2]);   // 10 fps
  const uint64_t e_paused = fps.emitted(wins[3]);  // 0 fps (paused)
  EXPECT_GT(e_hi, 0u);
  EXPECT_GT(e_hi, e_mid) << "60 fps must emit more than 30 fps";
  EXPECT_GT(e_mid, e_lo) << "30 fps must emit more than 10 fps";
  EXPECT_EQ(e_paused, 0u) << "a paused window (target 0) emits NOTHING";
  EXPECT_EQ(fps.dropped(wins[3]), n_frames) << "paused drops every AU";
  EXPECT_GT(fps.dropped(wins[0]), 0u) << "60 < 120 capture: some dropped";
  EXPECT_GT(fps.dropped(wins[1]), 0u);
  EXPECT_GT(fps.dropped(wins[2]), 0u);
  // Each window's emitted+dropped accounts for all its AUs.
  for (int i = 0; i < kNumWindows; i++)
    EXPECT_EQ(fps.emitted(wins[i]) + fps.dropped(wins[i]),
              static_cast<uint64_t>(n_frames));
}
