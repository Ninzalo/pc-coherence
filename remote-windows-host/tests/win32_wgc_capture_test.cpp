// RW-H-011 Stage 2 (H-MEDIA, plan FR-03): hermetic Windows.Graphics
// Capture integration test.
//
// The test process creates its OWN top-level window (known client
// size, painted content — plain Win32, no user apps, no leftover
// processes) and drives the REAL WGC adapter through the portable
// CaptureSessionManager:
//   * consent gate: RequestAccessAsync(Programmatic) with a bounded
//     wait. IF consent is not granted, the typed ConsentRequired path
//     is asserted and the live-capture assertions GTEST_SKIP with a
//     clear reason (granting consent is a USER ACTION — a human at the
//     PC; the test must never hang on the OS prompt).
//   * IF consent is granted: a session is started via the manager and
//     >=5 frames with the EXACT expected pixel dimensions and the
//     correct window_id routing are asserted; then unshare releases
//     the resources (adapter surface count back to 0).
//
// SESSION CONTEXT: WGC requires a real desktop. In a headless session
// (session 0, sshd) a top-level window never becomes visible and WGC
// delivers no frames — the frame assertions then GTEST_SKIP ("no
// frames in the headless session; run interactive via schtasks").
// The consent-gate assertion (typed error vs granted) runs in BOTH
// contexts. All waits are bounded; the test can never hang on UI.
//
// WINDOWS ONLY: exercises real WGC + windows — meaningless (and
// uncompilable) on macOS. Recorded as NOT RUN on macOS by design
// (AGENTS.md: Win32 targets do not compile there).

#include "win32/capture/WgcCaptureSource.hpp"
#include "win32/windows/Win32WindowSource.hpp"  // win32::HwndKey
#include "win32/video/h264_encoder_mf.hpp"

// RW-H-014 live media-channel test (enabled via --wgc-media):
#include "app/LatestFrameStore.hpp"
#include "app/PacedMfH264Encoder.hpp"
#include "app/PairedKeyStore.hpp"
#include "media/aead_cng.hpp"
#include "media/hmac_sha256.hpp"
#include "media/media_framing.hpp"
#include "media/stream_registry.hpp"
#include "network/media_server.hpp"

#include "app/Win32Env.hpp"

#include <gtest/gtest.h>

#include <core/capture_encoder.hpp>
#include <core/capture_session_manager.hpp>

#include <winrt/base.h>

#include <atomic>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace remotewindows;

namespace {

// RW-H-011b diagnostic mode: `--wgc-diag` (parsed in main before
// gtest) makes the test print the full per-stage frame-path counter
// table (adapter stage counters + manager metrics + fake encoder +
// sink) at the end of the bounded frame wait, in BOTH the
// no-frames and the frames paths. Structured values only:
// counts / sizes / ids — never pixels.
bool g_diag = false;

// RW-H-012 live mode: `--wgc-h264` (parsed in main before gtest)
// enables the live WGC -> REAL Media Foundation H.264 backend test
// (WgcCaptureH264.LiveWgcEncodeToH264). Without the flag that test
// GTEST_SKIPs, so the default hermetic run is unchanged.
bool g_h264 = false;
// RW-H-014 live mode: `--wgc-media` enables the full production
// pipeline test (WgcCaptureH264.LiveWgcEncodeToMediaChannel): real
// WGC -> paced real MF H.264 (<=8-frame batch envelope) ->
// LatestFrameStore (drop-obsolete) -> PROTOCOL §9 media channel
// (TCP, §9.2 handshake, §9.4 framing, real AES-256-GCM) -> in-process
// client. The binary already holds WGC consent (RW-H-011/012), so
// this is the consent-gated test path for host-side media evidence.
bool g_media = false;

constexpr int kClientW = 320;
constexpr int kClientH = 200;
constexpr uint64_t kFrameTimeoutMs = 15000;  // bounded: never hangs
const char kTestId[] = "6f9c3a2e-1b4d-4c7a-9e2f-8a3d5b7c9e01";  // v4-style
const char kTestId2[] = "6f9c3a2e-1b4d-4c7a-9e2f-8a3d5b7c9e02";  // RW-H-012
const char kTestId4[] = "6f9c3a2e-1b4d-4c7a-9e2f-8a3d5b7c9e04";  // V4 cadence
const wchar_t kTestClass[] = L"RWH_WGC_TEST_WINDOW";  // WNDCLASSEXW form

// ------------------------------------------------------ test window

// The window must CHANGE content over time: WGC emits frames on
// content changes, so a static window would deliver only the initial
// frame and the >=5-frame wait below could never succeed.
std::atomic<uint32_t> s_paint_count{0};

LRESULT CALLBACK TestWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_PAINT) {
    // Paint deterministic content (no pixel content is ever logged —
    // structured-logs-only rule: counts/dimensions only). The inner
    // rectangle cycles through 5 shades per paint so consecutive
    // repaints are pixel-different.
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc{};
    ::GetClientRect(hwnd, &rc);
    HBRUSH bg = ::CreateSolidBrush(RGB(30, 90, 160));
    ::FillRect(dc, &rc, bg);
    ::DeleteObject(bg);
    RECT inner{rc.left + 20, rc.top + 20, rc.right - 20, rc.bottom - 20};
    const uint32_t shade = s_paint_count.fetch_add(1) % 5u;
    HBRUSH fg = ::CreateSolidBrush(RGB(220u - 30u * shade, 180u, 60u));
    ::FillRect(dc, &inner, fg);
    ::DeleteObject(fg);
    EndPaint(hwnd, &ps);
    return 0;
  }
  return ::DefWindowProcW(hwnd, msg, wp, lp);
}

HWND CreateTestWindow() {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = TestWndProc;
  wc.hInstance = ::GetModuleHandleW(nullptr);
  wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  wc.lpszClassName = kTestClass;
  if (::RegisterClassExW(&wc) == 0) {
    if (::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
  }
  RECT rc{0, 0, kClientW, kClientH};
  DWORD style = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME;  // no resize frame
  if (!::AdjustWindowRectEx(&rc, style, FALSE, 0)) return nullptr;
  const int w = rc.right - rc.left;
  const int h = rc.bottom - rc.top;
  HWND hwnd = ::CreateWindowExW(0, kTestClass, L"RWH WGC hermetic test",
                                style, 100, 100, w, h, nullptr, nullptr,
                                ::GetModuleHandleW(nullptr), nullptr);
  if (!hwnd) return nullptr;
  ::ShowWindow(hwnd, SW_SHOWNORMAL);
  ::RedrawWindow(hwnd, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  return hwnd;
}

// ------------------------------------------------------- test fakes

// Test double for the IVideoEncoder seam. MUST honor the contract
// (core/capture_encoder.hpp: "Encode one source frame; 0..N encoded
// frames are pushed to the sink given at construction") — the pipeline
// counts delivered frames at the sink (noteEncoded), so a fake that
// only counts internally makes the delivery metric structurally zero
// no matter how many live frames the adapter delivers (the RW-H-011b
// stage table showed exactly that: emitted=58, delivered=0).
class FakeEncoder final : public core::IVideoEncoder {
 public:
  FakeEncoder(std::string id, core::IEncodedFrameConsumer& sink)
      : id_(std::move(id)), sink_(sink) {}
  bool start(uint32_t, uint32_t, uint32_t) override {
    std::lock_guard<std::mutex> lk(mu);
    pending_keyframe_ = false;
    return true;
  }
  void stop() override {}
  bool encodeFrame(const core::CapturedFrame& frame) override {
    core::EncodedFrame ef;
    {
      std::lock_guard<std::mutex> lk(mu);
      ef.window_id = id_;
      ef.source_seq = frame.seq;
      ef.frame_seq = frame_seq_++;
      ef.keyframe = pending_keyframe_;
      pending_keyframe_ = false;
      ef.payload = {0xAB, 0xCD};  // stub access unit: size/shape only
      encoded++;
    }
    sink_.onEncodedFrame(ef);  // outside the lock (the sink takes the
                               // manager lock; no cycle back here)
    return true;
  }
  void requestKeyframe() override {
    std::lock_guard<std::mutex> lk(mu);
    keyframes++;
    pending_keyframe_ = true;
  }
  size_t encodedCount() const {
    std::lock_guard<std::mutex> lk(mu);
    return encoded;
  }
  size_t keyframeCount() const {
    std::lock_guard<std::mutex> lk(mu);
    return keyframes;
  }

 private:
  std::string id_;
  core::IEncodedFrameConsumer& sink_;
  mutable std::mutex mu;
  size_t encoded = 0;
  size_t keyframes = 0;
  uint32_t frame_seq_ = 0;
  bool pending_keyframe_ = false;
};

class FakeEncoderFactory final : public core::IVideoEncoderFactory {
 public:
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id, core::IEncodedFrameConsumer& sink) override {
    auto enc = std::make_unique<FakeEncoder>(window_id, sink);
    current = enc.get();
    return enc;
  }
  FakeEncoder* current = nullptr;
};

class EncodedSink final : public core::IEncodedFrameConsumer {
 public:
  void onEncodedFrame(const core::EncodedFrame& frame) override {
    std::lock_guard<std::mutex> lk(mu);
    per_window[frame.window_id]++;
  }
  void onEncoderError(const std::string&, const std::string&) override {}
  size_t countFor(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu);
    auto it = per_window.find(window_id);
    return it == per_window.end() ? 0 : it->second;
  }

 private:
  mutable std::mutex mu;
  std::map<std::string, size_t> per_window;
};

bool WaitFor(const std::function<bool()>& pred, uint64_t timeout_ms) {
  const auto deadline =
      std::chrono::steady_clock::now() +
      std::chrono::milliseconds(static_cast<int64_t>(timeout_ms));
  for (;;) {
    if (pred()) return true;
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

// RW-H-011b: print the full frame-path stage table (diagnostic mode).
// Reads the LIVE surface's per-stage adapter counters (the surface must
// still be running — call this before unshareWindow), then the
// manager metrics (frames_received at the gate, frames_delivered at
// the sink, queue depth, drops) and the fake encoder / sink counts.
// The first zero-count stage in this order locates where live frame
// flow stopped:
//   frames_arrived → frames_wait_returned → (size_skips / qi_failures /
//   copy_failures) → emitted → manager.frames_received →
//   fake.encoded → manager.frames_delivered → sink.count
void PrintDiagTable(win32::WgcCaptureSource& source,
                    core::CaptureSessionManager& mgr, FakeEncoderFactory& factory,
                    EncodedSink& sink, const std::string& window_id) {
  win32::WgcCaptureSource::FrameStats fs{};
  const bool have_surface = source.frameStats(window_id, fs);
  const core::CaptureSessionMetrics m = mgr.metrics(window_id);
  const size_t encoded = factory.current ? factory.current->encodedCount() : 0;
  const size_t keyframes = factory.current ? factory.current->keyframeCount() : 0;
  std::fprintf(stderr,
               "[wgc-diag] table window_id=%s adapter_surface=%d "
               "manager_state=%d\n",
               window_id.c_str(), have_surface ? 1 : 0,
               static_cast<int>(m.state));
  std::fprintf(stderr, "[wgc-diag] stage=frames_arrived n=%llu\n",
               static_cast<unsigned long long>(fs.frames_arrived));
  std::fprintf(stderr, "[wgc-diag] stage=frames_wait_returned n=%llu\n",
               static_cast<unsigned long long>(fs.frames_wait_returned));
  std::fprintf(stderr, "[wgc-diag] stage=null_frames n=%llu\n",
               static_cast<unsigned long long>(fs.null_frames));
  std::fprintf(stderr, "[wgc-diag] stage=size_skips n=%llu\n",
               static_cast<unsigned long long>(fs.size_skips));
  std::fprintf(stderr, "[wgc-diag] stage=qi_failures n=%llu\n",
               static_cast<unsigned long long>(fs.qi_failures));
  std::fprintf(stderr, "[wgc-diag] stage=copy_failures n=%llu\n",
               static_cast<unsigned long long>(fs.copy_failures));
  std::fprintf(stderr, "[wgc-diag] stage=emitted n=%llu\n",
               static_cast<unsigned long long>(fs.emitted));
  std::fprintf(stderr, "[wgc-diag] stage=handler_errors n=%llu\n",
               static_cast<unsigned long long>(fs.handler_errors));
  std::fprintf(stderr, "[wgc-diag] manager frames_received=%llu "
               "frames_delivered=%llu frames_dropped=%llu queue_depth=%llu "
               "queue_max_depth=%llu error_count=%llu surface_starts=%llu "
               "keyframe_requests=%llu last_frame_ts_us=%llu\n",
               static_cast<unsigned long long>(m.frames_received),
               static_cast<unsigned long long>(m.frames_delivered),
               static_cast<unsigned long long>(m.frames_dropped),
               static_cast<unsigned long long>(m.queue_depth),
               static_cast<unsigned long long>(m.queue_max_depth),
               static_cast<unsigned long long>(m.error_count),
               static_cast<unsigned long long>(m.surface_starts),
               static_cast<unsigned long long>(m.keyframe_requests),
               static_cast<unsigned long long>(m.last_frame_ts_us));
  std::fprintf(stderr, "[wgc-diag] fake_encoder encoded=%llu keyframes=%llu "
               "sink_count=%llu\n",
               static_cast<unsigned long long>(encoded),
               static_cast<unsigned long long>(keyframes),
               static_cast<unsigned long long>(sink.countFor(window_id)));
  std::fflush(stderr);
}

}  // namespace

// ------------------------------------------------------------- suite

TEST(WgcCapture, HermeticConsentGatedPipeline) {
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  HWND hwnd = CreateTestWindow();
  ASSERT_TRUE(hwnd != nullptr) << "test window creation failed";

  // DPI: physical pixels at the window's actual scale (the frame size
  // WGC delivers must equal the client area in PHYSICAL pixels).
  // GetDpiForWindow returns a DPI value (96 = 100%), NOT a percent:
  // scale = dpi/96 (rounded up for the physical size; percent for the
  // WindowRecord, also rounded up: 96→100, 120→125, 144→150).
  UINT dpi = ::GetDpiForWindow(hwnd);
  if (dpi == 0) dpi = 96;  // fallback: unscaled
  const uint32_t dpi_u = static_cast<uint32_t>(dpi);
  const uint32_t dpi_pct = (dpi_u * 100 + 95) / 96;
  const uint32_t phys_w =
      static_cast<uint32_t>((static_cast<int64_t>(kClientW) * dpi_u + 95) / 96);
  const uint32_t phys_h =
      static_cast<uint32_t>((static_cast<int64_t>(kClientH) * dpi_u + 95) / 96);

  FakeEncoderFactory factory;
  EncodedSink sink;
  win32::WgcCaptureSource source;
  core::CaptureSessionManager mgr(source, factory, sink);

  core::WindowRecord rec;
  rec.window_id = kTestId;
  rec.hwnd = win32::HwndKey(hwnd);
  rec.width_px = phys_w;
  rec.height_px = phys_h;
  rec.dpi_scale_percent = dpi_pct;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "rwh-wgc-test";

  const core::CaptureError err = mgr.shareWindow(rec);
  if (err == core::CaptureError::ConsentRequired) {
    if (g_diag) PrintDiagTable(source, mgr, factory, sink, kTestId);
    mgr.unshareWindow(kTestId);
    EXPECT_FALSE(mgr.isShared(kTestId));
    EXPECT_EQ(source.surfaceCount(), 0u);
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "capture consent not granted — typed ConsentRequired "
                    "path verified; granting consent is a USER ACTION "
                    "(human at the PC). Re-run after consent to verify "
                    "the live-capture assertions.";
  }
  ASSERT_EQ(err, core::CaptureError::None)
      << "shareWindow failed with a non-consent error";
  ASSERT_EQ(mgr.stateOf(kTestId), core::CaptureSessionState::Running);
  ASSERT_EQ(source.surfaceCount(), 1u);

  // Bounded wait for live frames. The test window repaints with a
  // changing pattern every ~250 ms (RDW_UPDATENOW = synchronous
  // paint, no message pump needed in this process): WGC emits frames
  // on content changes, so a static window would deliver only the
  // initial frame and this wait could never reach the >=5 threshold.
  // In a headless session (session 0, no desktop) WGC delivers none.
  bool got_frames = false;
  const auto frame_deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(kFrameTimeoutMs);
  auto last_repaint = std::chrono::steady_clock::now();
  while (!got_frames) {
    got_frames = sink.countFor(kTestId) >= 5;
    const auto now = std::chrono::steady_clock::now();
    if (got_frames || now >= frame_deadline) break;
    if (now - last_repaint >= std::chrono::milliseconds(250)) {
      last_repaint = now;
      ::RedrawWindow(hwnd, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  // RW-H-011b: in diagnostic mode, print the full stage table while the
  // surface is still live (before any unshare), in both outcomes.
  if (g_diag) PrintDiagTable(source, mgr, factory, sink, kTestId);
  if (!got_frames) {
    mgr.unshareWindow(kTestId);
    EXPECT_EQ(source.surfaceCount(), 0u);
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "fewer than 5 WGC frames within " << kFrameTimeoutMs
                 << " ms — headless session (no desktop) or the capture "
                    "is not delivering; live-capture assertions NOT RUN "
                    "in this context. Run interactive (schtasks) to "
                    "verify.";
  }

  // Frame routing + dimensions: the exact physical client size at the
  // window's DPI, and every delivered frame carries the test window_id.
  // frames_received is counted at the gate (adapter level) — it proves
  // live frames flowed from WGC, independent of the encoder fake.
  const auto m = mgr.metrics(kTestId);
  EXPECT_GE(m.frames_received, 5u);
  EXPECT_GE(m.frames_delivered, 5u);
  EXPECT_EQ(m.width_px, phys_w);
  EXPECT_EQ(m.height_px, phys_h);
  EXPECT_GT(m.keyframe_requests, 0u);  // IDR at session start
  if (factory.current) {
    EXPECT_GE(factory.current->encodedCount(), 5u);
    EXPECT_GE(factory.current->keyframeCount(), 1u);
  }
  EXPECT_EQ(sink.countFor(kTestId), m.frames_delivered);
  EXPECT_GE(m.last_frame_ts_us, 1u);  // timestamps are populated

  // Stop: resources released (adapter surface gone, session ended).
  const core::CaptureError ue = mgr.unshareWindow(kTestId);
  EXPECT_EQ(ue, core::CaptureError::None);
  EXPECT_EQ(mgr.stateOf(kTestId), core::CaptureSessionState::Inactive);
  ASSERT_TRUE(
      WaitFor([&source] { return source.surfaceCount() == 0u; }, 5000));
  EXPECT_EQ(source.surfaceCount(), 0u);
  EXPECT_FALSE(mgr.isShared(kTestId));

  ::DestroyWindow(hwnd);
}

// ------------------------------------------------- HI-BOX-NO-VIDEO-FIX-V4
//
// THE REAL production cadence path — the gap every other test in this
// file leaves open. HermeticConsentGatedPipeline / LiveWgcEncodeToH264 /
// LiveWgcEncodeToMediaChannel all repaint the window from the OWNING
// thread (synchronous RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN), so
// the adapter's own cadence thread never runs (frame_requests stays 0 —
// the DIAG logs of all three show frame_req=0) and the PRODUCTION redraw
// flags are never exercised. The V4 defect (cadence flags missing
// RDW_INVALIDATE: RDW_UPDATENOW over an EMPTY update region paints
// nothing; live DIAG 2026-12-07: 47,003 cadence ticks -> exactly 1
// frame) therefore passed every test in this file.
//
// This test wires the cadence EXACTLY like production (the manager's
// fps_target_resolver -> CaptureSurfaceRequest::frame_request_fps_live
// -> the adapter's cadence thread) and then NEVER repaints the window
// itself: the ONLY redraw source is the adapter's cadence thread. The
// test thread runs a message pump (what every real application's message
// loop does) so the cadence's invalidations are painted by the window
// owner — the production contract (the owner paints on ITS pump).
//
// Proves the cadence end to end in TWO PHASES (the PC RED run of
// 2026-12-07 showed why a plain arrived>=N check is NOT enough: window
// creation itself produces several WGC frames — the creation
// InvalidateRect, ShowWindow and MoveWindow each trigger a WM_PAINT and
// TestWndProc cycles its shade per paint — so the arrival count clears a
// plain threshold even with a DEAD cadence: measured with the PRE-FIX
// flags, arrived=5 over frame_req=2 ticks in 290 ms, ALL of it creation
// churn):
//   * Phase 1 (settle): pump until the first frame arrives, then keep
//     pumping so the creation churn ends; the arrival count at the end
//     of settle is the BASELINE.
//   * Phase 2 (measure): pump until arrived grows >= 10 beyond the
//     baseline (a working 30 Hz cadence reaches that in ~0.4 s; a dead
//     one never grows) or the measurement window expires.
//   * frame_requests delta > 0 over the window — the cadence ticked.
//   * the pipeline carried the frames (manager metrics + encoder fake
//     + sink agree).
//
// Pre-fix (flags without RDW_INVALIDATE) this test FAILS in Phase 2:
// frame_req grows but arrived stays frozen at the churn baseline (the
// DIAG signature: 47,003 ticks -> 1 frame). Headless session (session
// 0): WGC delivers no frames at all — the test GTEST_SKIPs exactly like
// the hermetic test above (run
// interactive via schtasks to verify). Consent gate: same typed skip.
TEST(WgcCaptureCadence, ProductionCadenceDrivesFrames) {
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  HWND hwnd = CreateTestWindow();
  ASSERT_TRUE(hwnd != nullptr) << "test window creation failed";

  // DPI: physical pixels at the window's actual scale (same as the
  // hermetic test — the frame size WGC delivers must equal the client
  // area in PHYSICAL pixels). GetDpiForWindow returns a DPI value
  // (96 = 100%), NOT a percent: scale = dpi/96.
  UINT dpi = ::GetDpiForWindow(hwnd);
  if (dpi == 0) dpi = 96;  // fallback: unscaled
  const uint32_t dpi_u = static_cast<uint32_t>(dpi);
  const uint32_t dpi_pct = (dpi_u * 100 + 95) / 96;
  const uint32_t phys_w =
      static_cast<uint32_t>((static_cast<int64_t>(kClientW) * dpi_u + 95) / 96);
  const uint32_t phys_h =
      static_cast<uint32_t>((static_cast<int64_t>(kClientH) * dpi_u + 95) / 96);

  FakeEncoderFactory factory;
  EncodedSink sink;
  win32::WgcCaptureSource source;
  // PRODUCTION cadence wiring: the resolver is what
  // applyFrameRequestPolicy turns into frame_request_fps +
  // frame_request_fps_live (the adapter re-queries it every tick).
  // 30 Hz: a real cadence rate, inside the adapter's <=60 clamp.
  core::CaptureManagerConfig cfg;
  cfg.fps_target_resolver = [](const std::string&) { return 30u; };
  core::CaptureSessionManager mgr(source, factory, sink, cfg);

  core::WindowRecord rec;
  rec.window_id = kTestId4;
  rec.hwnd = win32::HwndKey(hwnd);
  rec.width_px = phys_w;
  rec.height_px = phys_h;
  rec.dpi_scale_percent = dpi_pct;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "rwh-wgc-test";

  const core::CaptureError err = mgr.shareWindow(rec);
  if (err == core::CaptureError::ConsentRequired) {
    if (g_diag) PrintDiagTable(source, mgr, factory, sink, kTestId4);
    mgr.unshareWindow(kTestId4);
    EXPECT_FALSE(mgr.isShared(kTestId4));
    EXPECT_EQ(source.surfaceCount(), 0u);
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "capture consent not granted — typed ConsentRequired "
                    "path verified; granting consent is a USER ACTION "
                    "(human at the PC). Re-run after consent to verify "
                    "the live-capture assertions.";
  }
  ASSERT_EQ(err, core::CaptureError::None)
      << "shareWindow failed with a non-consent error";
  ASSERT_EQ(mgr.stateOf(kTestId4), core::CaptureSessionState::Running);
  ASSERT_EQ(source.surfaceCount(), 1u);

  // ---- Phase 1: settle ------------------------------------------------
  // Pump (the owner-paints-on-pump contract: the async invalidation
  // posts WM_PAINT to THIS thread's queue; TestWndProc paints the
  // cycling shade) until the first WGC frame arrives, then keep pumping
  // for kSettleMs so window-creation churn (creation InvalidateRect,
  // ShowWindow, MoveWindow) ends. The arrival count at the end of
  // settle is the BASELINE: everything past it can only come from the
  // cadence thread — the test NEVER repaints the window itself.
  constexpr int64_t kFirstFrameMs = 5000;     // first composite: ~25 ms measured
  constexpr int64_t kSettleMs = 1500;         // creation-churn tail
  constexpr int64_t kMeasureMs = 6000;        // Phase 2 window
  constexpr uint64_t kCadenceMinGrowth = 10;  // 30 Hz -> ~0.4 s to reach

  const auto pump_once = [] {
    MSG msg;
    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message != WM_QUIT) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
      }
    }
  };

  win32::WgcCaptureSource::FrameStats fs{};
  bool have_stats = false;
  const auto first_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(kFirstFrameMs);
  while (true) {
    pump_once();
    have_stats = source.frameStats(kTestId4, fs);
    if (have_stats && fs.frames_arrived >= 1) break;
    if (std::chrono::steady_clock::now() >= first_deadline) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const auto settle_end =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(kSettleMs);
  while (std::chrono::steady_clock::now() < settle_end) {
    pump_once();
    source.frameStats(kTestId4, fs);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const uint64_t baseline_arrived = have_stats ? fs.frames_arrived : 0;
  const uint64_t baseline_req = have_stats ? fs.frame_requests : 0;

  // No-delivery discriminator (typed skip, the hermetic test's
  // contract): session 0 (headless) delivers NO WGC frames at all —
  // arrived stays 0. An interactive session with zero arrivals is
  // "capture not delivering in this context" — also a skip. But an
  // interactive session whose cadence NEVER TICKED (frame_req=0) is a
  // wiring defect and MUST FAIL.
  DWORD sid = 0;
  ::ProcessIdToSessionId(::GetCurrentProcessId(), &sid);
  const bool interactive = (sid != 0);
  if (!have_stats || fs.frames_arrived == 0) {
    if (g_diag) PrintDiagTable(source, mgr, factory, sink, kTestId4);
    mgr.unshareWindow(kTestId4);
    EXPECT_EQ(source.surfaceCount(), 0u);
    ::DestroyWindow(hwnd);
    if (interactive && have_stats && fs.frame_requests == 0) {
      FAIL() << "cadence thread never started (frame_requests=0 after "
             << kFirstFrameMs << " ms, interactive session " << sid
             << ") — the fps resolver / surface-request wiring is broken.";
    }
    GTEST_SKIP() << "no WGC frames arrived at all (frame_req="
                 << (have_stats ? fs.frame_requests : 0) << ", session "
                 << sid << ") — headless session (no desktop; WGC delivers "
                    "none) or the capture is not delivering; "
                    "live-cadence assertions NOT RUN in this context. "
                    "Run interactive (schtasks) to verify.";
  }

  // ---- Phase 2: measure -----------------------------------------------
  // Pump until arrived grows >= kCadenceMinGrowth beyond the settle
  // baseline or the measurement window expires. The ONLY redraw source
  // is the cadence thread (the test never repaints), so growth is
  // cadence-driven delivery — creation churn cannot fake it (it ended
  // in Phase 1).
  const auto measure_deadline = std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(kMeasureMs);
  while (true) {
    pump_once();
    source.frameStats(kTestId4, fs);
    if (fs.frames_arrived >= baseline_arrived + kCadenceMinGrowth) break;
    if (std::chrono::steady_clock::now() >= measure_deadline) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  // RW-H-011b: in diagnostic mode, print the full stage table while the
  // surface is still live (before any unshare), in both outcomes.
  if (g_diag) PrintDiagTable(source, mgr, factory, sink, kTestId4);

  const uint64_t growth = fs.frames_arrived - baseline_arrived;
  const uint64_t req_delta = fs.frame_requests - baseline_req;
  if (interactive && growth < kCadenceMinGrowth) {
    // THE V4 SIGNATURE, measured: the cadence ticks (frame_req grows)
    // but WGC delivers nothing beyond creation churn — the redraw flags
    // never invalidate the captured window. MUST FAIL (a skip would
    // hide exactly the regression this test exists to catch: every
    // other test repaints from the owner thread, so the cadence flags
    // were never exercised — the gap that let V4 ship).
    mgr.unshareWindow(kTestId4);
    EXPECT_EQ(source.surfaceCount(), 0u);
    ::DestroyWindow(hwnd);
    FAIL() << "PRODUCTION CADENCE DEFECT (HI-BOX-NO-VIDEO-FIX-V4): "
           << "interactive session " << sid << ", cadence ticked "
           << fs.frame_requests << " times (delta " << req_delta
           << " over the " << kMeasureMs << " ms measurement window) but "
           << "WGC delivered only " << growth
           << " frame(s) beyond the settle baseline of " << baseline_arrived
           << " (need >=" << kCadenceMinGrowth
           << ") — the redraw flags never invalidate the captured window "
              "(pre-fix signature: arrived frozen after creation churn; "
              "DIAG: 47,003 ticks -> 1 frame).";
  }
  if (!interactive && growth < kCadenceMinGrowth) {
    mgr.unshareWindow(kTestId4);
    EXPECT_EQ(source.surfaceCount(), 0u);
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "fewer than " << kCadenceMinGrowth
                 << " frames beyond the settle baseline (baseline="
                 << baseline_arrived << " growth=" << growth
                 << " frame_req=" << fs.frame_requests << ", session " << sid
                 << ") — headless session or the capture is not delivering; "
                    "live-cadence assertions NOT RUN in this context. Run "
                    "interactive (schtasks) to verify.";
  }

  // THE V4 ASSERTIONS: the cadence ran AND WGC delivered cadence-driven
  // frames (growth beyond the settle baseline — creation churn cannot
  // fake it; it ended in Phase 1). Pre-fix (flags without
  // RDW_INVALIDATE) the test never reaches here: Phase 2 FAILs with the
  // V4 signature (DIAG: 47,003 ticks -> 1 frame).
  EXPECT_GE(growth, kCadenceMinGrowth);  // cadence-driven delivery
  EXPECT_GT(req_delta, 0u);              // the cadence ticked in the window
  EXPECT_GT(fs.frame_requests, 0u);      // the cadence thread ran
  EXPECT_GT(fs.frames_arrived, 1u);      // > the initial composite
  EXPECT_GT(fs.emitted, 1u);             // frames reached the manager
  EXPECT_EQ(fs.handler_errors, 0u);

  // The pipeline carried them: manager metrics + the encoder fake +
  // the sink agree (delivery, not just arrival).
  const auto m = mgr.metrics(kTestId4);
  EXPECT_GE(m.frames_received, 3u);
  EXPECT_GE(m.frames_delivered, 3u);
  EXPECT_EQ(m.width_px, phys_w);
  EXPECT_EQ(m.height_px, phys_h);
  if (factory.current) {
    EXPECT_GE(factory.current->encodedCount(), 3u);
  }
  EXPECT_EQ(sink.countFor(kTestId4), m.frames_delivered);
  EXPECT_GE(m.last_frame_ts_us, 1u);  // timestamps are populated

  // Stop: resources released. The cadence thread is joined inside
  // unshareWindow (surface teardown) — the async invalidation keeps the
  // join prompt (the cadence never blocks inside RedrawWindow).
  const core::CaptureError ue = mgr.unshareWindow(kTestId4);
  EXPECT_EQ(ue, core::CaptureError::None);
  EXPECT_EQ(mgr.stateOf(kTestId4), core::CaptureSessionState::Inactive);
  ASSERT_TRUE(
      WaitFor([&source] { return source.surfaceCount() == 0u; }, 5000));
  EXPECT_EQ(source.surfaceCount(), 0u);
  EXPECT_FALSE(mgr.isShared(kTestId4));

  ::DestroyWindow(hwnd);
}

// ------------------------------------------------------- RW-H-012: live
// WGC -> REAL Media Foundation H.264 backend (enabled via
// `--wgc-h264`, interactive session). Same hermetic model as the test
// above (own window, consent gate, bounded waits) but the encoder
// factory is the real win32::MfH264EncoderFactory: the full seam path
// (WGC pixels -> IVideoEncoder -> annex-B access units) is exercised
// with the production backend. Prints the measured encoder type,
// per-frame size/fps/timing and NAL facts (structured values only).

namespace {

struct LiveFrameFact {
  uint32_t frame_seq = 0;
  bool keyframe = false;
  size_t bytes = 0;
  bool annex_b_valid = false;
  bool has_sps = false, has_pps = false, has_idr = false;
  uint64_t arrived_ms = 0;  // steady_clock, for inter-frame timing
};

class LiveH264Sink final : public core::IEncodedFrameConsumer {
 public:
  void onEncodedFrame(const core::EncodedFrame& frame) override {
    LiveFrameFact f;
    f.frame_seq = frame.frame_seq;
    f.keyframe = frame.keyframe;
    f.bytes = frame.payload.size();
    f.arrived_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    const auto& p = frame.payload;
    const uint8_t* d = p.data();
    const size_t n = p.size();
    for (size_t i = 0; i + 3 < n; i++) {
      size_t sc = 0;
      if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) sc = 3;
      if (i + 4 < n && d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 0 &&
          d[i + 3] == 1) sc = 4;
      if (sc == 0) continue;
      if (i + sc < n) {
        const uint32_t t = d[i + sc] & 0x1F;
        if (t == 1 || t == 5 || t == 6 || t == 7 || t == 8 || t == 9) {
          f.annex_b_valid = true;
          if (t == 7) f.has_sps = true;
          if (t == 8) f.has_pps = true;
          if (t == 5) f.has_idr = true;
        }
      }
      i += sc;
    }
    std::lock_guard<std::mutex> lk(mu_);
    frames_.push_back(f);
  }
  void onEncoderError(const std::string&, const std::string& reason) override {
    std::lock_guard<std::mutex> lk(mu_);
    if (first_error_.empty()) first_error_ = reason;
  }
  size_t count() {
    std::lock_guard<std::mutex> lk(mu_);
    return frames_.size();
  }
  LiveFrameFact at(size_t i) {
    std::lock_guard<std::mutex> lk(mu_);
    return frames_[i];
  }
  std::string firstError() {
    std::lock_guard<std::mutex> lk(mu_);
    return first_error_;
  }

 private:
  mutable std::mutex mu_;
  std::vector<LiveFrameFact> frames_;
  std::string first_error_;
};

class LiveMfFactory final : public core::IVideoEncoderFactory {
 public:
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id, core::IEncodedFrameConsumer& sink) override {
    auto e = std::make_unique<win32::MfH264Encoder>(window_id, sink);
    last = e.get();  // raw: valid while the manager owns the encoder
    return e;
  }
  win32::MfH264Encoder* last = nullptr;
};

}  // namespace

TEST(WgcCaptureH264, LiveWgcEncodeToH264) {
  if (!g_h264) {
    GTEST_SKIP() << "live H.264 mode not requested (run with "
                    "--wgc-h264, interactive session via schtasks)";
  }
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  HWND hwnd = CreateTestWindow();
  ASSERT_TRUE(hwnd != nullptr) << "test window creation failed";

  UINT dpi = ::GetDpiForWindow(hwnd);
  if (dpi == 0) dpi = 96;
  const uint32_t dpi_u = static_cast<uint32_t>(dpi);
  const uint32_t dpi_pct = (dpi_u * 100 + 95) / 96;
  const uint32_t phys_w =
      static_cast<uint32_t>((static_cast<int64_t>(kClientW) * dpi_u + 95) / 96);
  const uint32_t phys_h =
      static_cast<uint32_t>((static_cast<int64_t>(kClientH) * dpi_u + 95) / 96);

  LiveMfFactory factory;
  LiveH264Sink sink;
  win32::WgcCaptureSource source;
  core::CaptureSessionManager mgr(source, factory, sink);

  core::WindowRecord rec;
  rec.window_id = kTestId2;
  rec.hwnd = win32::HwndKey(hwnd);
  rec.width_px = phys_w;
  rec.height_px = phys_h;
  rec.dpi_scale_percent = dpi_pct;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "rwh-h264-live";

  const core::CaptureError err = mgr.shareWindow(rec);
  if (err == core::CaptureError::ConsentRequired) {
    mgr.unshareWindow(kTestId2);
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "capture consent not granted (USER ACTION required)";
  }
  if (err == core::CaptureError::InternalError) {
    // The manager's only InternalError on the share path is a
    // failed enc->start() (no H.264 candidate produced output in
    // this session context; it reports "start_failed" through the
    // sink). Honest skip, same policy as the 5 hermetic encoder
    // tests — in this environment that is the expected outcome
    // (measured: the NVIDIA MFT needs D3D11-texture input and
    // D3D11 device creation is dead on the dev PC; see
    // win32/video/h264_encoder_mf.cpp comments).
    mgr.unshareWindow(kTestId2);
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "no working H.264 encoder in this session "
                    "context (shareWindow InternalError; detail: "
                 << sink.firstError() << ")";
  }
  ASSERT_EQ(err, core::CaptureError::None)
      << "shareWindow failed; encoder detail: " << sink.firstError();
  ASSERT_EQ(mgr.stateOf(kTestId2), core::CaptureSessionState::Running);

  // The manager drives start() (real MFT probe + throwaway smoke, ~15-25 s)
  // and requestKeyframe() per the seam contract. Bounded wait, PUMPING
  // via the manager's encodeFrame pre-pump (the backend owns no thread —
  // that pre-pump is the only delivery path) for up to 8 REAL encoded
  // frames (the measured clean-release state, probe7e); the
  // live-verification floor stays >=5. The window repaints every ~250 ms,
  // so WGC feeds the encoder at that rate and the pre-pump delivers
  // outputs as the MFT produces them.
  constexpr size_t kTargetFrames = 8;
  constexpr size_t kFloorFrames = 5;
  const auto frame_deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(60000);
  auto last_repaint = std::chrono::steady_clock::now();
  while (sink.count() < kTargetFrames) {
    const auto now = std::chrono::steady_clock::now();
    if (sink.count() >= kTargetFrames || now >= frame_deadline) break;
    if (now - last_repaint >= std::chrono::milliseconds(250)) {
      last_repaint = now;
      ::RedrawWindow(hwnd, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  if (sink.count() < kFloorFrames) {
    mgr.unshareWindow(kTestId2);
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "fewer than " << kFloorFrames
                 << " encoded frames within 60 s (no working in-box H.264 "
                    "encoder in this session context, or capture not "
                    "delivering); encoder detail: "
                 << sink.firstError();
  }

  // NAL assertions on the REAL frames (pinned layout: annex-B, SPS+PPS
  // in-band in the first keyframe).
  ASSERT_GE(sink.count(), 5u);
  const auto f0 = sink.at(0);
  EXPECT_TRUE(f0.keyframe) << "first encoded frame must be a keyframe";
  EXPECT_TRUE(f0.annex_b_valid) << "first frame not valid annex-B";
  EXPECT_TRUE(f0.has_sps) << "first keyframe lacks in-band SPS";
  EXPECT_TRUE(f0.has_pps) << "first keyframe lacks in-band PPS";
  EXPECT_TRUE(f0.has_idr) << "first keyframe lacks an IDR slice";
  std::fprintf(stderr,
               "[wgc-h264] window_id=%s window=%ux%u phys=%ux%u dpi_pct=%u "
               "frames=%llu\n",
               kTestId2, kClientW, kClientH, phys_w, phys_h, dpi_pct,
               static_cast<unsigned long long>(sink.count()));
  for (size_t i = 0; i < sink.count(); i++) {
    const auto f = sink.at(i);
    const uint64_t dt =
        (i == 0) ? 0 : (f.arrived_ms - sink.at(i - 1).arrived_ms);
    std::fprintf(stderr,
                 "[wgc-h264] frame=%u keyframe=%d bytes=%zu "
                 "annex_b=%d sps=%d pps=%d idr=%d dt_ms=%llu\n",
                 f.frame_seq, f.keyframe ? 1 : 0, f.bytes,
                 f.annex_b_valid ? 1 : 0, f.has_sps ? 1 : 0,
                 f.has_pps ? 1 : 0, f.has_idr ? 1 : 0,
                 static_cast<unsigned long long>(dt));
    EXPECT_TRUE(f.annex_b_valid) << "frame " << i << " not annex-B";
    EXPECT_GT(f.bytes, 0u);
  }
  // Measured encoder type (structured: the friendly name of the MFT the
  // backend actually selected — read BEFORE unshare destroys it).
  const auto m = mgr.metrics(kTestId2);
  const std::string measured =
      factory.last ? factory.last->selectedEncoder() : "(none)";
  std::fprintf(stderr,
               "[wgc-h264] measured encoder=%s window_id=%s "
               "frames_received=%llu frames_delivered=%llu "
               "keyframe_requests=%llu\n",
               measured.c_str(), kTestId2,
               static_cast<unsigned long long>(m.frames_received),
               static_cast<unsigned long long>(m.frames_delivered),
               static_cast<unsigned long long>(m.keyframe_requests));

  // Stop: clean release (the manager stops the encoder; the backend's
  // destructor path is exercised by unshare).
  const core::CaptureError ue = mgr.unshareWindow(kTestId2);
  EXPECT_EQ(ue, core::CaptureError::None);
  EXPECT_EQ(mgr.stateOf(kTestId2), core::CaptureSessionState::Inactive);
  ASSERT_TRUE(
      WaitFor([&source] { return source.surfaceCount() == 0u; }, 5000));
  ::DestroyWindow(hwnd);
}

// ------------------------------------------------------- RW-H-014: live
// WGC -> PRODUCTION media pipeline (enabled via `--wgc-media`,
// interactive session). This binary already holds WGC consent
// (RW-H-011/012), so it is the consent-gated host-side evidence path
// for the full production wiring: real WGC -> PacedMfH264Encoder
// (<=8-frame MFT batch envelope) -> LatestFrameStore (FR-06
// drop-obsolete) -> PROTOCOL §9 media channel (TCP §9.2 handshake,
// §9.4 framing, real AES-256-GCM via AeadCng) -> in-process client.
// Asserts: >=1 access unit on the channel, the FIRST one a valid
// H.264 stream-start keyframe (annex-B, in-band SPS + IDR, §9.5),
// and records the measured counts. Same hermetic model as the tests
// above (own window, consent gate, bounded waits — never hangs).

namespace {

const char kTestId3[] = "6f9c3a2e-1b4d-4c7a-9e2f-8a3d5b7c9e03";  // RW-H-014
// Test session key (64-char lowercase hex; test material, never
// secret — the same fixed value as the portable media tests).
const char kMediaTestKeyHex[] =
    "deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef";

uint8_t hexNibble(char c) {
  if (c <= '9') return static_cast<uint8_t>(c - '0');
  return static_cast<uint8_t>(c - 'a' + 10);
}

// Scans one annex-B access unit; returns the NAL types (byte & 0x1F)
// in order. Empty when no start code is found.
std::vector<uint8_t> nalTypes(const std::vector<uint8_t>& au) {
  std::vector<uint8_t> types;
  size_t i = 0;
  while (i + 3 < au.size()) {
    if (au[i] == 0 && au[i + 1] == 0) {
      if (au[i + 2] == 0) {
        if (i + 3 < au.size() && au[i + 3] == 1) {
          i += 4;
        } else {
          i += 2;
          continue;
        }
      } else if (au[i + 2] == 1) {
        i += 3;
      } else {
        i += 2;
        continue;
      }
      if (i < au.size()) types.push_back(au[i] & 0x1F);
    } else {
      i++;
    }
  }
  return types;
}

}  // namespace

TEST(WgcCaptureH264, LiveWgcEncodeToMediaChannel) {
  if (!g_media) {
    GTEST_SKIP() << "live media-channel mode not requested (run with "
                    "--wgc-media, interactive session via schtasks)";
  }
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  HWND hwnd = CreateTestWindow();
  ASSERT_TRUE(hwnd != nullptr) << "test window creation failed";

  UINT dpi = ::GetDpiForWindow(hwnd);
  if (dpi == 0) dpi = 96;
  const uint32_t dpi_u = static_cast<uint32_t>(dpi);
  const uint32_t dpi_pct = (dpi_u * 100 + 95) / 96;
  const uint32_t phys_w =
      static_cast<uint32_t>((static_cast<int64_t>(kClientW) * dpi_u + 95) / 96);
  const uint32_t phys_h =
      static_cast<uint32_t>((static_cast<int64_t>(kClientH) * dpi_u + 95) / 96);

  // ----------------------------------------- PRODUCTION pipeline (app)
  win32::WgcCaptureSource source;
  // The PRODUCTION encoder (PacedMfH264Encoder = the real MF H.264
  // behind the <=8-frame batch envelope), created through the same
  // seam call the production factory makes, tracked so the test can
  // read its session/encoder diagnostics.
  struct TrackedPacedFactory : core::IVideoEncoderFactory {
    std::unique_ptr<core::IVideoEncoder> create(
        const std::string& window_id,
        core::IEncodedFrameConsumer& sink) override {
      auto e =
          std::make_unique<app::PacedMfH264Encoder>(window_id, sink);
      last = e.get();  // raw: valid while the manager owns the encoder
      return e;
    }
    app::PacedMfH264Encoder* last = nullptr;
  } encoder_factory;
  app::LatestFrameStore frames;                    // FR-06 drop-obsolete
  core::CaptureSessionManager mgr(source, encoder_factory, frames);

  core::WindowRecord rec;
  rec.window_id = kTestId3;
  rec.hwnd = win32::HwndKey(hwnd);
  rec.width_px = phys_w;
  rec.height_px = phys_h;
  rec.dpi_scale_percent = dpi_pct;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "rwh-media-live";

  // -------------------------------------- media channel (same wiring
  // as AppController::runGui — production objects, not fakes)
  app::PairedKeyStore key_store;
  key_store.acquire(kMediaTestKeyHex);  // test pairing epoch (not a secret)
  media::StreamRegistry streams;
  media::AeadCng aead;
  struct SharedProvider : net::IMediaSharedProvider {
    core::CaptureSessionManager* m;
    explicit SharedProvider(core::CaptureSessionManager* mgr) : m(mgr) {}
    std::vector<std::string> sharedWindowIds() const override {
      return m ? m->sharedWindowIds() : std::vector<std::string>{};
    }
  } shared{&mgr};
  struct KeyProvider : net::IMediaKeyProvider {
    app::PairedKeyStore* s;
    explicit KeyProvider(app::PairedKeyStore* store) : s(store) {}
    std::string latestKey() const override {
      return s ? s->latestKey() : std::string();
    }
    std::vector<std::string> activeKeys() const override {
      return s ? s->activeKeys() : std::vector<std::string>{};
    }
  } keys{&key_store};
  std::atomic<uint64_t> nonce_ctr{0};
  net::MediaServer::NonceSource nonce = [&nonce_ctr]() {
    std::array<uint8_t, 16> n{};
    const uint64_t v = nonce_ctr.fetch_add(1) * 0x9E3779B97F4A7C15u;
    std::memcpy(n.data(), &v, 8);
    std::memcpy(n.data() + 8, &nonce_ctr, 8);
    return n;
  };
  net::MediaServer server(aead, streams, frames, keys, shared, nonce);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  const uint16_t mport = server.port(err);

  // ---------------------------------------------------------------- share
  const core::CaptureError ce = mgr.shareWindow(rec);
  if (ce == core::CaptureError::ConsentRequired) {
    server.stop();
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "WGC capture consent is a USER ACTION: grant it once "
                    "for this binary at the PC, then re-run.";
  }
  if (ce == core::CaptureError::InternalError) {
    server.stop();
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "no working H.264 encoder in this session context "
                    "(shareWindow InternalError; detail: "
                 << frames.firstError() << ")";
  }
  ASSERT_EQ(ce, core::CaptureError::None)
      << "shareWindow failed; encoder detail: " << frames.firstError();
  ASSERT_EQ(mgr.stateOf(kTestId3), core::CaptureSessionState::Running);

  // ---------------------------------------------- in-process media client
  // §9.2: read the 16-byte host nonce, answer with
  // HMAC-SHA256(session_key, "rwh-media-v1|" || nonce), expect 0x01.
  net::TcpSocket sock;
  ASSERT_TRUE(sock.connectTo("127.0.0.1", mport, err)) << err;
  ASSERT_TRUE(sock.setRecvTimeoutMs(1000, err)) << err;
  uint8_t nonce16[16] = {0};
  {
    size_t got = 0;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
    while (got < 16 && std::chrono::steady_clock::now() < deadline) {
      const std::int64_t n = sock.recvSome(nonce16 + got, 16 - got, err);
      if (n <= 0) break;
      got += static_cast<size_t>(n);
    }
    ASSERT_EQ(got, 16u) << "host nonce not received: " << err;
  }
  {
    std::array<uint8_t, 32> kb{};
    for (size_t i = 0; i < 32; i++) {
      kb[i] = static_cast<uint8_t>(hexNibble(kMediaTestKeyHex[2 * i]) * 16 +
                                   hexNibble(kMediaTestKeyHex[2 * i + 1]));
    }
    uint8_t msg[29];
    std::memcpy(msg, "rwh-media-v1|", 13);
    std::memcpy(msg + 13, nonce16, 16);
    const auto mac = media::hmacSha256(kb.data(), 32, msg, 29);
    ASSERT_TRUE(sock.sendAll(mac.data(), mac.size(), err)) << err;
    uint8_t accept = 0;
    const auto d2 = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(5000);
    bool got_accept = false;
    while (std::chrono::steady_clock::now() < d2 && !got_accept) {
      const std::int64_t n = sock.recvSome(&accept, 1, err);
      if (n <= 0) break;
      got_accept = true;
    }
    ASSERT_TRUE(got_accept) << "no handshake reply: " << err;
    ASSERT_EQ(accept, 0x01) << "media handshake rejected";
  }

  // The push loop registers the stream on the first tick after the
  // handshake (shared set + paired key). Bounded wait with repaints
  // (WGC emits frames only on content change).
  const bool registered =
      [&] {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
        auto last_repaint = std::chrono::steady_clock::now();
        for (;;) {
          if (streams.size() == 1u) return true;
          const auto now = std::chrono::steady_clock::now();
          if (now >= deadline) return false;
          if (now - last_repaint >= std::chrono::milliseconds(250)) {
            last_repaint = now;
            ::RedrawWindow(hwnd, nullptr, nullptr,
                           RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
      }();
  ASSERT_TRUE(registered)
      << "stream not registered (shared=" << mgr.sharedCount()
      << ", key_store=" << key_store.size() << ")";
  const media::MediaStream* ms = streams.find(kTestId3);
  ASSERT_NE(ms, nullptr);

  // ------------------------------------------------- collect + verify AUs
  // WGC emits frames only on CONTENT CHANGE. Paint from THIS thread
  // (the window's OWNING thread): RDW_UPDATENOW then processes
  // WM_PAINT synchronously inline — no message pump needed (the
  // RW-H-011 pattern). A separate repaint thread would DEADLOCK:
  // cross-thread RDW_UPDATENOW waits for the owning thread to handle
  // WM_PAINT, and this thread never pumps while it collects (measured
  // 2026-12-01: repaint thread stuck in RedrawWindow, the test hung
  // forever in repaint.join()).
  uint32_t packet_counter = 0;  // §9.4 per-connection nonce counter
  size_t access_units = 0;
  size_t keyframes = 0;
  bool first_was_keyframe = false;
  bool first_valid_h264 = false;
  const auto collect_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(60000);
  auto last_repaint = std::chrono::steady_clock::now();
  while (std::chrono::steady_clock::now() < collect_deadline) {
    if (access_units >= 8) break;  // also covers a full batch envelope
    uint8_t hbuf[media::kMediaHeaderBytes];
    size_t got = 0;
    bool have_header = false;
    while (got < sizeof(hbuf)) {
      const auto now = std::chrono::steady_clock::now();
      if (now >= collect_deadline) break;
      if (now - last_repaint >= std::chrono::milliseconds(200)) {
        last_repaint = now;
        ::RedrawWindow(hwnd, nullptr, nullptr,
                       RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
      }
      const std::int64_t n = sock.recvSome(hbuf + got, sizeof(hbuf) - got, err);
      if (n < 0) continue;  // recv TIMEOUT (idle channel): keep collecting
                            // (deadline-bounded) — a timeout is NOT a close
      if (n == 0) break;  // peer closed: stop collecting
      got += static_cast<size_t>(n);
      if (got == sizeof(hbuf)) have_header = true;
    }
    if (!have_header) break;
    media::MediaHeader h;
    if (!media::parseHeader(hbuf, sizeof(hbuf), h) ||
        h.stream_id != ms->stream_id)
      break;
    if (h.payload_len < media::kMediaGcmTagBytes) break;
    std::vector<uint8_t> ct(h.payload_len);
    got = 0;
    bool have_ct = false;
    while (got < h.payload_len) {
      if (std::chrono::steady_clock::now() >= collect_deadline) break;
      const std::int64_t n =
          sock.recvSome(ct.data() + got, h.payload_len - got, err);
      if (n < 0) continue;  // recv timeout: keep collecting (bounded)
      if (n == 0) break;  // peer closed
      got += static_cast<size_t>(n);
      if (got == h.payload_len) have_ct = true;
    }
    if (!have_ct) break;
    std::vector<uint8_t> pt(h.payload_len - media::kMediaGcmTagBytes);
    size_t pt_len = pt.size();
    const auto nonce12 = media::buildNonce(ms->nonce_prefix, packet_counter++);
    if (!aead.open(ms->key.data(), nonce12.data(), ct.data(), ct.size(),
                   pt.data(), pt_len) ||
        pt_len == 0)
      break;  // auth failure: stop (and report below)

    const bool is_kf = (h.flags & media::kFlagKeyframe) != 0;
    access_units++;
    if (is_kf) keyframes++;
    if (access_units == 1) {
      first_was_keyframe = is_kf;
      // Real H.264 validation: annex-B start code + NAL types. The MFT's
      // first output is a stream-start IDR with in-band SPS/PPS (7/8/5).
      const auto types = nalTypes(pt);
      bool has_idr = false, has_sps = false;
      for (uint8_t t : types) {
        if (t == 5) has_idr = true;
        if (t == 7) has_sps = true;
      }
      first_valid_h264 = !types.empty() && has_idr && has_sps;
    }
  }
  sock.close();

  // ---------------------------------------------------------------- verify
  const auto metrics = mgr.metrics(kTestId3);
  if (access_units == 0) {
    server.stop();
    mgr.unshareWindow(kTestId3);
    ::DestroyWindow(hwnd);
    const uint64_t encoded = frames.encodedTotal();
    if (encoded == 0) {
      GTEST_SKIP() << "no H.264 output produced in this session context "
                   << "(encoded=" << encoded
                   << ", encoder_error=\"" << frames.firstError()
                   << "\", manager_errors=" << metrics.error_count
                   << "). Measured: WGC live capture needs a visible window "
                      "(interactive session); run via schtasks in the user "
                      "session. The non-gated path (wiring, handshake, "
                      "framing) is covered by media_server_test + the "
                      "selftest.";
    }
    FAIL() << "frames were encoded (" << encoded
           << ") but NONE arrived on the media channel — production wiring "
              "defect (packets=" << server.packetsSent()
           << "). encoder_error=\"" << frames.firstError()
           << "\" manager_errors=" << metrics.error_count;
  }

  EXPECT_TRUE(first_was_keyframe)
      << "PROTOCOL §9.5: the first packet on a (re)start MUST be a keyframe; "
         "got "
      << access_units << " packets, " << keyframes << " keyframes";
  EXPECT_TRUE(first_valid_h264)
      << "first access unit is not a valid H.264 stream-start (want annex-B "
         "NALs incl. SPS + IDR; this is the real MFT output)";

  // Measurable result (stable token in the test log; structured values
  // only — never payload content).
  const auto enc_last = encoder_factory.last;
  std::fprintf(stdout, "RWH-E2E media_channel_au=%zu keyframes=%zu "
               "encoded_total=%llu packets_sent=%llu obsolete_drops=%llu "
               "encoder_sessions=%zu encoder=%s\n",
               access_units, keyframes,
               static_cast<unsigned long long>(frames.encodedTotal()),
               static_cast<unsigned long long>(server.packetsSent()),
               static_cast<unsigned long long>(server.obsoleteDrops()),
               enc_last ? enc_last->encoderSessions() : 0u,
               enc_last ? enc_last->selectedEncoder().c_str() : "(none)");
  std::fflush(stdout);

  // ------------------------------------------------------------ teardown
  // unshareWindow is synchronous: it stops the session (encoder teardown:
  // best-effort drain + EOS — bounded), joins the worker, and only then
  // releases the adapter surface.
  server.stop();
  const core::CaptureError ue = mgr.unshareWindow(kTestId3);
  EXPECT_EQ(ue, core::CaptureError::None);
  ASSERT_TRUE(WaitFor([&source] { return source.surfaceCount() == 0u; }, 5000))
      << "surface still open: " << source.surfaceCount();
  EXPECT_FALSE(mgr.isShared(kTestId3));
  ::DestroyWindow(hwnd);
}

int main(int argc, char** argv) {
  // RW-H-011b: strip --wgc-diag BEFORE gtest parses argv (gtest would
  // reject the unknown flag). RW-H-012: same for --wgc-h264. RW-H-014:
  // same for --wgc-media.
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--wgc-diag" || arg == "--wgc-h264" || arg == "--wgc-media") {
      if (arg == "--wgc-diag") g_diag = true;
      if (arg == "--wgc-h264") g_h264 = true;
      if (arg == "--wgc-media") g_media = true;
      for (int j = i; j < argc - 1; ++j) argv[j] = argv[j + 1];
      --argc;
      --i;
    }
  }
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
