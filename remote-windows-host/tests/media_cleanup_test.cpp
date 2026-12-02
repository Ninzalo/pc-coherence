// RW-H-023 (H-NET/H-MEDIA, host half): RESOURCE-CLEANUP tests — portable
// (runs on macOS AND the Windows runner).
//
// When a window is UNSHARED / closed, the host must release EVERY
// per-window resource — the capture surface, the per-session encoder,
// the app-layer LatestFrameStore's retained state (the drop-obsolete
// latest frame + the §9.5 keyframe anchor), and the media stream /
// push-loop state — with NO LEAKS.
//
// THE LEAK FIXED HERE: before RW-H-023 the CaptureSessionManager stopped
// the surface + encoder and dropped the session, but it NEVER told the
// app-layer encode sink (the LatestFrameStore) to free the window's
// retained frames. The store kept ONE latest frame + ONE keyframe per
// window FOREVER — a slow, unbounded memory leak as windows come and go.
// RW-H-023 adds IEncodedFrameConsumer::onWindowReleased (the store
// implements it to drop its per-window state) and the manager calls it
// at every session-release site (unshare / close / hard-fail). This test
// pins the full cleanup (and would fail without the fix: latest()/
// latestKeyframe() would still hold the unshared window's frames).
//
// Bounded: one window, a bounded number of frames, fake capture/encode
// (no real WGC). The server's stop() joins every worker (RW-H-013).

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "app/LatestFrameStore.hpp"
#include "core/capture_session_manager.hpp"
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

// ------------------------------------------------------------------ fakes

// Scripted capture source: records start/stop counts + emits frames
// through the stored consumer (fake capture — no real WGC).
class FakeSource : public core::ICaptureSurfaceSource {
 public:
  core::CaptureError startSurface(const core::CaptureSurfaceRequest& req,
                                  core::IFrameConsumer& consumer) override {
    std::lock_guard<std::mutex> lk(mu_);
    starts_[req.window_id]++;
    running_[req.window_id] = true;
    consumers_[req.window_id] = &consumer;
    return core::CaptureError::None;
  }
  core::CaptureError stopSurface(const std::string& window_id) override {
    std::lock_guard<std::mutex> lk(mu_);
    stops_[window_id]++;
    running_[window_id] = false;
    return core::CaptureError::None;
  }
  bool isRunning(const std::string& window_id) const override {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = running_.find(window_id);
    return it != running_.end() && it->second;
  }
  void emit(const core::CapturedFrame& frame) {
    core::IFrameConsumer* c = nullptr;
    {
      std::lock_guard<std::mutex> lk(mu_);
      auto it = consumers_.find(frame.window_id);
      if (it != consumers_.end()) c = it->second;
    }
    if (c) c->onCapturedFrame(frame);
  }
  int startCount(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = starts_.find(id);
    return it == starts_.end() ? 0 : it->second;
  }
  int stopCount(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = stops_.find(id);
    return it == stops_.end() ? 0 : it->second;
  }

 private:
  mutable std::mutex mu_;
  std::map<std::string, int> starts_;
  std::map<std::string, int> stops_;
  std::map<std::string, bool> running_;
  std::map<std::string, core::IFrameConsumer*> consumers_;
};

// Per-encoder counters (one stats object per encoder instance; the
// factory replaces it on every (re)start). `stopped` tracks IVideoEncoder
// stop() calls — the per-session encoder the manager releases on unshare.
struct FakeEncoderStats {
  std::atomic<int> started{0};
  std::atomic<int> stopped{0};
  std::atomic<int> encoded{0};
};

class FakeEncoder : public core::IVideoEncoder {
 public:
  FakeEncoder(std::string id, core::IEncodedFrameConsumer& sink,
              std::shared_ptr<FakeEncoderStats> st)
      : id_(std::move(id)), sink_(sink), st_(std::move(st)) {}
  bool start(uint32_t, uint32_t, uint32_t) override {
    st_->started++;
    pending_keyframe_ = false;
    return true;
  }
  bool encodeFrame(const core::CapturedFrame& frame) override {
    core::EncodedFrame ef;
    ef.window_id = id_;
    ef.source_seq = frame.seq;
    ef.frame_seq = frame_seq_++;
    ef.keyframe = pending_keyframe_;
    if (ef.keyframe) pending_keyframe_ = false;
    ef.payload = {0xAB, 0xCD};
    st_->encoded++;
    sink_.onEncodedFrame(ef);
    return true;
  }
  void requestKeyframe() override { pending_keyframe_ = true; }
  void stop() override { st_->stopped++; }

 private:
  std::string id_;
  core::IEncodedFrameConsumer& sink_;
  std::shared_ptr<FakeEncoderStats> st_;
  bool pending_keyframe_ = false;
  uint32_t frame_seq_ = 0;
};

class FakeEncoderFactory : public core::IVideoEncoderFactory {
 public:
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id,
      core::IEncodedFrameConsumer& sink) override {
    auto st = std::make_shared<FakeEncoderStats>();
    {
      std::lock_guard<std::mutex> lk(mu_);
      stats_[window_id] = st;
    }
    return std::make_unique<FakeEncoder>(window_id, sink, std::move(st));
  }
  std::shared_ptr<FakeEncoderStats> current(const std::string& window_id) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = stats_.find(window_id);
    return it == stats_.end() ? nullptr : it->second;
  }

 private:
  std::mutex mu_;
  std::map<std::string, std::shared_ptr<FakeEncoderStats>> stats_;
};

// Tag-only fake AEAD (the real GCM backend is covered elsewhere).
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

// In-process media client (handshake + read one packet).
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

// A shared-window provider backed by the CaptureSessionManager's shared
// set (the app-layer seam: the manager's shared set IS the stream
// lifecycle source — a window leaves it on unshare/close).
class MgrShared : public net::IMediaSharedProvider {
 public:
  explicit MgrShared(core::CaptureSessionManager& m) : mgr(m) {}
  core::CaptureSessionManager& mgr;
  std::vector<std::string> sharedWindowIds() const override {
    return mgr.sharedWindowIds();
  }
};

core::CapturedFrame frame(const std::string& wid, uint64_t seq,
                          uint64_t ts_us, uint32_t w = 8, uint32_t h = 8) {
  core::CapturedFrame f;
  f.window_id = wid;
  f.seq = seq;
  f.timestamp_us = ts_us;
  f.width = w;
  f.height = h;
  f.format = core::CaptureFrameFormat::Bgra8;
  f.pixels.assign(w * h * 4, 0x11);
  return f;
}

template <typename Pred>
bool waitFor(Pred pred, int timeout_ms = 5000) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    if (pred()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return pred();
}

core::NativeWindowInfo makeInfo(const std::string& hwnd, uint32_t pid,
                                uint32_t w = 100, uint32_t h = 50) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.pid = pid;
  i.tid = pid * 10;
  i.has_title = true;
  i.title = "T" + hwnd;
  i.has_class = true;
  i.window_class = "App";
  i.has_geometry = true;
  i.width_px = w;
  i.height_px = h;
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

std::string createWin(core::WindowRegistry& reg,
                      core::CaptureSessionManager& mgr, const std::string& hwnd,
                      uint32_t pid) {
  auto notifs = reg.applyEvent(core::WindowEvent{core::WinEventKind::Create,
                                                 makeInfo(hwnd, pid)});
  mgr.onRegistryNotifications(notifs);
  auto rec = reg.findByHwnd(hwnd);
  return rec ? rec->window_id : std::string();
}

}  // namespace

// ------------------------------------------------------------------ tests

TEST(ResourceCleanup, UnshareReleasesAllPerWindowResources) {
  core::WindowRegistry reg;
  FakeSource source;
  FakeEncoderFactory factory;
  app::LatestFrameStore store;  // the REAL app-layer encode sink
  core::CaptureSessionManager mgr(source, factory, store);

  // A media server backed by the store (frame provider) + the manager's
  // shared set (shared provider) so the stream-registry lifecycle
  // (register on share / deregister on unshare) is exercised.
  media::StreamRegistry streams;
  MgrShared shared{mgr};
  TestKeys keys;
  FakeAead aead;
  net::MediaServer server(aead, streams, store, keys, shared, testNonce());
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err));
  const uint16_t port = server.port(err);

  // A media client (so the push loop runs + syncStreams updates the
  // stream registry).
  MediaClient c;
  ASSERT_TRUE(c.connect(port, err));
  ASSERT_EQ(c.handshake(), 0x01);

  // Share a window (the app-layer anchor path).
  reg.registerSession("sess", 100);
  const std::string id = createWin(reg, mgr, "0x1", 100);
  ASSERT_FALSE(id.empty());
  ASSERT_EQ(mgr.shareWindow(reg.find(id).value()), core::CaptureError::None);
  ASSERT_EQ(mgr.stateOf(id), core::CaptureSessionState::Running);

  // Frames flow: the store retains the window's latest frame + the §9.5
  // keyframe anchor (the encoder requests an IDR at start, so the first
  // access unit is a keyframe).
  source.emit(frame(id, 1, 100));
  ASSERT_TRUE(waitFor([&] { return mgr.metrics(id).frames_delivered >= 1; }));
  ASSERT_TRUE(store.latest(id).has_value());
  ASSERT_TRUE(store.latestKeyframe(id).has_value());

  // The media stream for the window is registered + being pushed (the
  // client receives the keyframe — proof the push is live).
  ASSERT_TRUE(waitFor([&] { return server.streamsRegistered() == 1u; }));
  media::MediaHeader h;
  std::vector<uint8_t> pt;
  ASSERT_TRUE(c.readPacket(h, pt)) << "the shared window must be pushed";

  // ... THEN the window is UNSHARED (the user stops sharing, or the
  // window closes).
  ASSERT_EQ(mgr.unshareWindow(id), core::CaptureError::None);

  // 1. The capture surface is stopped.
  EXPECT_EQ(source.stopCount(id), 1);
  // 2. The session is gone from the manager (no longer shared; no running
  //    surface; Inactive state).
  EXPECT_FALSE(mgr.isShared(id));
  EXPECT_EQ(mgr.sharedCount(), 0u);
  EXPECT_EQ(mgr.runningSurfaceCount(), 0u);
  EXPECT_EQ(mgr.stateOf(id), core::CaptureSessionState::Inactive);
  // 3. THE LEAK FIX: the LatestFrameStore freed its per-window state (the
  //    drop-obsolete latest frame + the §9.5 keyframe anchor). WITHOUT the
  //    fix these would remain — a slow, unbounded leak per window.
  EXPECT_EQ(store.latest(id), std::nullopt)
      << "the unshared window's latest frame must be freed (no leak)";
  EXPECT_EQ(store.latestKeyframe(id), std::nullopt)
      << "the unshared window's §9.5 keyframe anchor must be freed (no leak)";
  EXPECT_EQ(store.knownWindowIds().size(), 0u)
      << "no per-window state may remain after unshare";
  // 4. The per-session encoder was stopped + released by the manager
  //    (joinAndRelease calls IVideoEncoder::stop() then destroys it).
  auto st = factory.current(id);
  ASSERT_TRUE(st != nullptr);
  EXPECT_EQ(st->stopped.load(), 1)
      << "the per-session encoder must be stopped on unshare";
  // 5. The media stream is deregistered (the push stops for that window;
  //    the shared set is empty so syncStreams releases the stream).
  ASSERT_TRUE(waitFor([&] { return server.streamsRegistered() == 0u; }));
  server.stop();
}

// The cleanup is idempotent + isolated: unsharing a second window releases
// only that window's resources (FR-04 isolation — one window's close must
// not leak or free another window's state), and a double-unshare is a
// safe no-op (no negative counts, no double free).
TEST(ResourceCleanup, UnshareIsIsolatedAndIdempotent) {
  core::WindowRegistry reg;
  FakeSource source;
  FakeEncoderFactory factory;
  app::LatestFrameStore store;
  core::CaptureSessionManager mgr(source, factory, store);

  reg.registerSession("sessA", 100);
  reg.registerSession("sessB", 200);
  const std::string idA = createWin(reg, mgr, "0xA", 100);
  const std::string idB = createWin(reg, mgr, "0xB", 200);
  ASSERT_EQ(mgr.shareWindow(reg.find(idA).value()), core::CaptureError::None);
  ASSERT_EQ(mgr.shareWindow(reg.find(idB).value()), core::CaptureError::None);
  source.emit(frame(idA, 1, 100));
  source.emit(frame(idB, 1, 100));
  ASSERT_TRUE(waitFor([&] {
    return mgr.metrics(idA).frames_delivered >= 1 &&
           mgr.metrics(idB).frames_delivered >= 1;
  }));
  ASSERT_TRUE(store.latest(idA).has_value());
  ASSERT_TRUE(store.latest(idB).has_value());

  // Unshare A ONLY: A's resources are freed; B's are untouched.
  ASSERT_EQ(mgr.unshareWindow(idA), core::CaptureError::None);
  EXPECT_EQ(store.latest(idA), std::nullopt) << "A's state freed";
  EXPECT_TRUE(store.latest(idB).has_value()) << "B's state NOT freed";
  EXPECT_FALSE(mgr.isShared(idA));
  EXPECT_TRUE(mgr.isShared(idB));
  EXPECT_EQ(source.stopCount(idA), 1);
  EXPECT_EQ(source.stopCount(idB), 0);

  // A double-unshare of A is a safe no-op (no crash, no double free, no
  // negative surface count).
  ASSERT_EQ(mgr.unshareWindow(idA), core::CaptureError::None);
  EXPECT_EQ(mgr.sharedCount(), 1u);  // only B remains
  EXPECT_EQ(mgr.runningSurfaceCount(), 1u);
  EXPECT_TRUE(store.latest(idB).has_value());  // B still intact
  // Clean up B (the manager's destructor would, but be explicit).
  ASSERT_EQ(mgr.unshareWindow(idB), core::CaptureError::None);
  EXPECT_EQ(store.latest(idB), std::nullopt);
  EXPECT_EQ(store.knownWindowIds().size(), 0u);
}
