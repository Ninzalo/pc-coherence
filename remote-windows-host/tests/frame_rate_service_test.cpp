// RW-H-021 (H-MEDIA, plan FR-06 "Dynamic Frame Rate" — host half): the
// portable per-window FPS policy + push-path pacer + measured FPS.
//
// Covers the full host frame_rate_request behavior with a REAL pacer +
// REAL registry + a FAKE capture/encode (simulated AU stream at the
// display refresh rate — no real WGC, no real encode):
//   - a paired frame_rate_request sets the PER-WINDOW target FPS and the
//     push path paces to it (the AU emission rate matches the target
//     within tolerance over a simulated time)
//   - a LOWER target than the capture rate -> AUs are dropped to hit the
//     target (measured ~ the target); a target at/above the capture rate
//     -> every AU is emitted
//   - KEYFRAMES ARE RETAINED (never dropped when the target > 0) and the
//     first keyframe of a re-sync is never dropped (decode resync is
//     preserved); paused (target 0) -> nothing is emitted
//   - out-of-range target (above the wire max) -> typed invalid_fps
//     (rejected, nothing applied — the documented behavior); 0 (paused)
//     and 1..240 are valid
//   - unknown window_id -> typed not_found (nothing applied); unpaired ->
//     typed not_paired (denied, nothing applied); a missing service keeps
//     the legacy not_implemented placeholder (byte-identical)
//   - PER-WINDOW INDEPENDENCE: setting window A's FPS does not change
//     window B's pacing
//   - the MEASURED fps reflects the ACTUAL emission rate (not the target:
//     a 30 fps source with a 60 target measures 30)
//   - the encode sink (LatestFrameStore) enforcement: a dropped AU does
//     NOT advance the drop-obsolete latest() slot (the push loop emits at
//     the target rate); the §9.5 keyframe anchor advances only for
//     emitted keyframes
//   - SessionAuth request dispatch: unpaired denied with the typed
//     result; paired handled through the injected service (typed
//     stream_status with the measured fps); a missing service keeps the
//     legacy placeholder.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/SessionAuth.hpp"
#include "app/LatestFrameStore.hpp"
#include "core/capture_encoder.hpp"
#include "core/frame_rate_service.hpp"
#include "core/protocol_types.hpp"
#include "core/window_registry.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
namespace core = remotewindows::core;

namespace {

// ------------------------------------------------------------- registry help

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
  i.x = 0;
  i.y = 0;
  i.width_px = 400;
  i.height_px = 300;
  i.dpi_scale_percent = 100;
  i.has_visibility = true;
  i.visible = true;
  i.has_state = true;
  i.enabled = true;
  i.minimized = false;
  i.maximized = false;
  i.has_z_order = true;
  i.z_order_rank = 0;
  i.has_relationships = true;  // all edges nullopt
  return i;
}

// Create one window in the registry and return its durable window_id.
std::string createWindow(core::WindowRegistry& reg, const std::string& hwnd,
                         uint32_t pid) {
  auto n = reg.applyEvent(
      {core::WinEventKind::Create, windowInfo(hwnd, pid)});
  if (n.empty() || n[0].kind != core::RegistryNotificationKind::Announce)
    return {};
  return n[0].window_id;
}

const char* kUnknownUuid = "99999999-8888-7777-6666-555555555555";

// A harness with a registry (two known windows) + the real pacer.
struct PacerHarness {
  core::WindowRegistry registry;
  core::FrameRateService service;
  std::string winA;
  std::string winB;
  uint64_t t0 = 1'000'000'000ull;  // 1e6 s monotonic start (well past 0)

  PacerHarness() : service(&registry) {
    registry.registerSession("sess-1", 42);
    winA = createWindow(registry, "0x5001", 42);
    winB = createWindow(registry, "0x5002", 42);
    registry.setSessionAnchor("sess-1", winA);
  }

  proto::FrameRateRequest request(const std::string& win, uint32_t fps) const {
    proto::FrameRateRequest r;
    r.window_id = win;
    r.target_fps = fps;
    r.reason = proto::FrameRateReason::USER_CAP;
    return r;
  }
};

// ------------------------------------------------- fake capture/encode feed

// Simulate the capture/encode path producing AUs at `capture_fps` (the
// display refresh rate — WGC event-driven, the cadence is NOT changed by
// the FPS policy), with a keyframe (IDR) every `keyframe_every` frames
// (the encoder's batch-boundary IDR cadence). Drive the pacer (the push-
// path gate) over `n_frames` AUs starting at `start_us`, and count
// emitted vs dropped.
struct FeedResult {
  uint64_t emitted = 0;
  uint64_t dropped = 0;
  double measured_fps = 0.0;
};

FeedResult feed(core::FrameRateService& s, const std::string& win,
                uint64_t capture_fps, uint32_t keyframe_every,
                uint32_t n_frames, uint64_t start_us) {
  FeedResult r;
  const double period_us = 1e6 / static_cast<double>(capture_fps);
  uint64_t end_us = start_us;
  for (uint32_t i = 0; i < n_frames; ++i) {
    core::EncodedFrame f;
    f.window_id = win;
    f.source_seq = i;
    f.frame_seq = i;
    f.keyframe = (i % keyframe_every == 0);
    f.payload = {0x00};
    // Per-frame capture timestamp (frame i at start + i/capture_fps s),
    // the real event-driven WGC cadence (NOT changed by the FPS policy).
    end_us =
        start_us + static_cast<uint64_t>(std::llround(i * period_us));
    if (s.push(f, end_us)) ++r.emitted;
    else ++r.dropped;
  }
  r.measured_fps = s.measuredFps(win, end_us);
  return r;
}

}  // namespace

// ------------------------------------------------------------------ pacing

TEST(FrameRatePolicy, PairedRequestPacesToLowerTargetViaFrameDrop) {
  PacerHarness h;
  // Lower target (30) than the capture rate (60): AUs are dropped to hit
  // the target. Over 10 s of capture, the emission rate ~= the target.
  auto out = h.service.handle(h.request(h.winA, 30), /*paired=*/true, h.t0);
  EXPECT_EQ(out.state, proto::StreamState::RUNNING);
  EXPECT_TRUE(out.error_code.empty());
  EXPECT_EQ(out.window_id, h.winA);

  const FeedResult r = feed(h.service, h.winA, /*capture_fps=*/60,
                            /*keyframe_every=*/8, /*n_frames=*/600, h.t0);
  // Roughly half the AUs are dropped to hit 30 fps (target < capture).
  EXPECT_EQ(r.dropped, 600u - r.emitted);
  EXPECT_GT(r.dropped, 0u);
  // The emission rate matches the target within tolerance.
  EXPECT_NEAR(r.measured_fps, 30.0, 3.0);
}

TEST(FrameRatePolicy, TargetAboveCaptureEmitsEveryAU) {
  // Target strictly ABOVE the capture rate (120 and 240 at 60 capture):
  // every AU is due, so EVERY AU is emitted (nothing to drop).
  for (uint32_t target : {120u, 240u}) {
    SCOPED_TRACE(std::to_string(target));
    PacerHarness h;
    auto out =
        h.service.handle(h.request(h.winA, target), /*paired=*/true, h.t0);
    EXPECT_EQ(out.state, proto::StreamState::RUNNING);
    const FeedResult r =
        feed(h.service, h.winA, /*capture_fps=*/60, 8, 300, h.t0);
    EXPECT_EQ(r.emitted, 300u);
    EXPECT_EQ(r.dropped, 0u);
    EXPECT_NEAR(r.measured_fps, 60.0, 3.0);  // the capture rate (all AUs)
  }
}

TEST(FrameRatePolicy, TargetEqualsCaptureIsANoOpNearCaptureRate) {
  // Target == capture (60 at 60): a no-op — the stream is already at the
  // target, so the rate stays near the capture rate (integer-microsecond
  // rounding makes it a knife-edge that may drop a few frames, but the
  // measured rate is close to the capture rate, never throttled down).
  PacerHarness h;
  h.service.handle(h.request(h.winA, 60), /*paired=*/true, h.t0);
  const FeedResult r = feed(h.service, h.winA, /*capture_fps=*/60, 8, 600, h.t0);
  EXPECT_NEAR(r.measured_fps, 60.0, 6.0);
}

TEST(FrameRatePolicy, MeasuredFpsIsActualRateNotTarget) {
  PacerHarness h;
  // A 30 fps source with a 60 fps target: the pacer has nothing to drop
  // (target >= capture) so every AU is emitted, and the MEASURED rate is
  // the real 30 (NOT the requested 60).
  auto out = h.service.handle(h.request(h.winA, 60), /*paired=*/true, h.t0);
  EXPECT_EQ(out.state, proto::StreamState::RUNNING);
  const FeedResult r = feed(h.service, h.winA, /*capture_fps=*/30, 8, 300,
                            h.t0);
  EXPECT_EQ(r.emitted, 300u);
  EXPECT_EQ(r.dropped, 0u);
  EXPECT_NEAR(r.measured_fps, 30.0, 3.0);  // 30, not the target 60
}

TEST(FrameRatePolicy, KeyframesAreRetainedAndFirstResyncKeyframeNeverDropped) {
  PacerHarness h;
  // A keyframe every 2 frames with a 30 target at 60 capture: the pacer
  // would normally drop the odd frames, but KEYFRAMES (every 2nd) are
  // retained — none of them is dropped.
  h.service.handle(h.request(h.winA, 30), /*paired=*/true, h.t0);
  const FeedResult r = feed(h.service, h.winA, 60, /*keyframe_every=*/2, 200,
                            h.t0);
  // 100 keyframes, 100 non-keyframes. Every keyframe emitted; the
  // non-keyframes are paced (some dropped).
  EXPECT_EQ(h.service.keyframesEmitted(h.winA), 100u);
  EXPECT_EQ(h.service.dropped(h.winA), 100u);  // the 100 non-keyframes
  EXPECT_EQ(r.emitted, 100u + (200u - 100u - 100u));  // 100 KF + 0 paced NKF

  // Never drop the FIRST keyframe of a re-sync: after a resync marker, a
  // non-keyframe is dropped (undecodable) until the re-sync keyframe,
  // which is emitted.
  PacerHarness h2;
  h2.service.handle(h2.request(h2.winA, 30), /*paired=*/true, h2.t0);
  h2.service.markResync(h2.winA, h2.t0);
  core::EncodedFrame pkf;
  pkf.window_id = h2.winA;
  pkf.keyframe = false;
  pkf.payload = {0};
  EXPECT_FALSE(h2.service.push(pkf, h2.t0));  // dropped (awaiting KF)
  core::EncodedFrame idr;
  idr.window_id = h2.winA;
  idr.keyframe = true;
  idr.payload = {0};
  EXPECT_TRUE(h2.service.push(idr, h2.t0 + 16666));  // the re-sync KF emitted
}

TEST(FrameRatePolicy, PausedTargetEmitsNothing) {
  PacerHarness h;
  auto out = h.service.handle(h.request(h.winA, 0), /*paired=*/true, h.t0);
  EXPECT_EQ(out.state, proto::StreamState::RUNNING);
  EXPECT_EQ(h.service.targetFps(h.winA), 0u);
  const FeedResult r = feed(h.service, h.winA, 60, 8, 100, h.t0);
  EXPECT_EQ(r.emitted, 0u);
  EXPECT_EQ(r.dropped, 100u);
  EXPECT_EQ(h.service.measuredFps(h.winA, h.t0 + 100 * 16666), 0.0);
  // Resume: a new target + a fresh IDR emits again.
  h.service.handle(h.request(h.winA, 30), /*paired=*/true, h.t0);
  h.service.markResync(h.winA, h.t0);
  core::EncodedFrame idr;
  idr.window_id = h.winA;
  idr.keyframe = true;
  idr.payload = {0};
  EXPECT_TRUE(h.service.push(idr, h.t0 + 1'000'000));
}

TEST(FrameRatePolicy, PerWindowIndependence) {
  PacerHarness h;
  // Window A paces to 30; window B paces to 120 (ABOVE capture -> every
  // AU at 60 capture). Setting A's target does not change B's policy.
  h.service.handle(h.request(h.winA, 30), /*paired=*/true, h.t0);
  h.service.handle(h.request(h.winB, 120), /*paired=*/true, h.t0);
  EXPECT_EQ(h.service.targetFps(h.winA), 30u);
  EXPECT_EQ(h.service.targetFps(h.winB), 120u);

  const FeedResult ra = feed(h.service, h.winA, 60, 8, 300, h.t0);
  const FeedResult rb = feed(h.service, h.winB, 60, 8, 300, h.t0);
  // A drops AUs (30 < 60); B emits every AU (120 > 60).
  EXPECT_GT(ra.dropped, 0u);
  EXPECT_EQ(rb.dropped, 0u);
  EXPECT_EQ(rb.emitted, 300u);
  EXPECT_NEAR(ra.measured_fps, 30.0, 3.0);
  EXPECT_NEAR(rb.measured_fps, 60.0, 3.0);  // the capture rate (all AUs)
}

// ------------------------------------------------------------------ typed

TEST(FrameRatePolicy, OutOfRangeTargetIsTypedInvalid) {
  PacerHarness h;
  // Above the wire max (240) -> typed invalid_fps; NOTHING is applied
  // (no pacer entry is created for the window).
  auto out = h.service.handle(h.request(h.winA, 500), /*paired=*/true, h.t0);
  EXPECT_EQ(out.state, proto::StreamState::ERROR);
  EXPECT_EQ(out.error_code, "invalid_fps");
  EXPECT_EQ(h.service.windowCount(), 0u);  // nothing applied
  // The window still paces to the default (every AU) on first use — the
  // invalid request did not set a target.
  const FeedResult r = feed(h.service, h.winA, 60, 8, 60, h.t0);
  EXPECT_EQ(r.dropped, 0u);
  EXPECT_EQ(h.service.targetFps(h.winA), core::kFrameRateDefaultFps);
  // 0 (paused) and 240 (the wire max) are VALID.
  EXPECT_EQ(h.service.handle(h.request(h.winA, 0), true, h.t0).error_code, "");
  EXPECT_EQ(h.service.handle(h.request(h.winA, 240), true, h.t0).error_code, "");
}

TEST(FrameRatePolicy, UnknownWindowIsTypedNotFound) {
  PacerHarness h;
  auto out =
      h.service.handle(h.request(kUnknownUuid, 30), /*paired=*/true, h.t0);
  EXPECT_EQ(out.state, proto::StreamState::ERROR);
  EXPECT_EQ(out.error_code, "not_found");
  // Nothing is applied: no pacer entry is created for the unknown window.
  EXPECT_FALSE(h.service.isKnown(kUnknownUuid));
  EXPECT_EQ(h.service.windowCount(), 0u);
}

TEST(FrameRatePolicy, UnpairedRequestIsDeniedAndAppliesNothing) {
  PacerHarness h;
  auto out =
      h.service.handle(h.request(h.winA, 30), /*paired=*/false, h.t0);
  EXPECT_EQ(out.state, proto::StreamState::ERROR);
  EXPECT_EQ(out.error_code, "not_paired");
  // Nothing applied: no pacer entry is created (the target is not set to
  // 30). targetFps is 0 for an unregistered window (no policy).
  EXPECT_EQ(h.service.windowCount(), 0u);
  EXPECT_EQ(h.service.targetFps(h.winA), 0u);
}

// ------------------------------------------- encode-sink enforcement (real)

namespace {

// Drive the REAL encode sink (LatestFrameStore) with the pacer attached,
// feeding a simulated AU stream (fake capture/encode). Returns the number
// of DISTINCT latest() frame_seqs observed (== the emitted rate: a dropped
// AU does not advance latest()).
struct StoreHarness {
  core::WindowRegistry registry;
  core::FrameRateService service;
  app::LatestFrameStore store;
  std::string win;
  uint64_t t0 = 1'000'000'000ull;
  uint64_t clock = 0;

  StoreHarness() : service(&registry) {
    registry.registerSession("sess-1", 42);
    win = createWindow(registry, "0x5001", 42);
    store.setFpsPacer(&service);
    store.setNowUs([this] { return clock; });
  }

  proto::FrameRateRequest request(const std::string& win, uint32_t fps) const {
    proto::FrameRateRequest r;
    r.window_id = win;
    r.target_fps = fps;
    r.reason = proto::FrameRateReason::USER_CAP;
    return r;
  }

  void pushFrame(uint64_t frame_seq, bool keyframe) {
    core::EncodedFrame f;
    f.window_id = win;
    f.source_seq = frame_seq;
    f.frame_seq = static_cast<uint32_t>(frame_seq);
    f.keyframe = keyframe;
    f.payload = {0};
    store.onEncodedFrame(f);
  }
};

}  // namespace

TEST(FrameRateStore, DroppedAUsDoNotAdvanceLatestSlot) {
  StoreHarness h;
  h.service.handle(h.request(h.win, 30), /*paired=*/true, h.t0);
  const double period = 1e6 / 60.0;  // 60 fps capture
  uint64_t distinct_latest = 0;
  uint64_t last_latest_seq = 0;
  for (uint64_t i = 0; i < 600; ++i) {
    h.clock = h.t0 + static_cast<uint64_t>(std::llround(i * period));
    h.pushFrame(i, /*keyframe=*/i % 8 == 0);
    auto latest = h.store.latest(h.win);
    if (latest && latest->frame_seq != last_latest_seq) {
      ++distinct_latest;
      last_latest_seq = latest->frame_seq;
    }
  }
  // The latest() slot advances only when an AU is EMITTED (paced to 30).
  // ~300 distinct advances over 600 AUs (half dropped), NOT 600.
  EXPECT_GT(distinct_latest, 250u);
  EXPECT_LT(distinct_latest, 350u);
  // The §9.5 keyframe anchor advances only for EMITTED keyframes and is
  // always a keyframe (decode resync preserved).
  auto kf = h.store.latestKeyframe(h.win);
  ASSERT_TRUE(kf.has_value());
  EXPECT_TRUE(kf->keyframe);
  // Every keyframe the pacer emitted reached the anchor (never dropped).
  EXPECT_EQ(h.service.keyframesEmitted(h.win), 75u);  // 600 / 8
}

TEST(FrameRateStore, PausedFreezesLatestSlot) {
  StoreHarness h;
  // Start NOT paused: emit one frame (the latest slot is set).
  h.service.handle(h.request(h.win, 30), /*paired=*/true, h.t0);
  h.clock = h.t0;
  h.pushFrame(0, /*keyframe=*/true);  // emitted (not paused)
  ASSERT_TRUE(h.store.latest(h.win).has_value());
  const uint32_t frozen_seq = h.store.latest(h.win)->frame_seq;
  // Now pause: nothing more is emitted (latest() does not advance).
  h.service.handle(h.request(h.win, 0), /*paired=*/true, h.t0);
  for (uint64_t i = 1; i < 100; ++i) {
    h.clock = h.t0 + i * 16666;
    h.pushFrame(i, /*keyframe=*/i % 8 == 0);
  }
  // While paused, latest() does not advance (nothing emitted).
  EXPECT_EQ(h.store.latest(h.win)->frame_seq, frozen_seq);
}

// --------------------------------------------- SessionAuth request dispatch

namespace {

struct DispatchHarness {
  uint64_t now = 1'000'000'000ull;
  core::WindowRegistry registry;
  core::FrameRateService service;
  app::PairingHost host;
  app::ControlServices services{};
  std::shared_ptr<app::SessionAuth> session;
  std::string code;
  std::string win_id;

  DispatchHarness() : service(&registry) {
    registry.registerSession("sess-1", 42);
    win_id = createWindow(registry, "0x5001", 42);
    registry.setSessionAnchor("sess-1", win_id);
    host.beginEpoch(now);
    code = host.currentCode();
    services.frame_rate = &service;
    session = std::make_shared<app::SessionAuth>(
        &host, "DESKTOP-PC", [this] { return now; }, &services);
  }

  proto::Envelope hello() const {
    proto::Envelope e;
    e.kind = "hello";
    proto::Hello h;
    h.product_name = "macos-client";
    h.app_version = "0.1.0";
    e.payload = h;
    return e;
  }

  bool pairUp() {
    auto o1 = session->handle(hello());
    std::string nonce;
    for (const auto& e : o1) {
      if (e.kind != "pairing_challenge") continue;
      if (const auto* pc = std::get_if<proto::PairingChallenge>(&e.payload))
        if (pc->challenge_nonce.has_value()) nonce = *pc->challenge_nonce;
    }
    proto::Envelope attempt;
    attempt.kind = "pairing_challenge";
    proto::PairingChallenge pc;
    pc.one_time_code = code;
    pc.challenge_nonce = nonce;
    pc.host_name = "DESKTOP-PC";
    attempt.payload = pc;
    auto o2 = session->handle(attempt);
    if (o2.empty() || o2[0].kind != "pairing_result") return false;
    const auto* pr = std::get_if<proto::PairingResult>(&o2[0].payload);
    return pr && pr->accepted;
  }

  proto::Envelope frameRateRequest(const std::string& win, uint32_t fps,
                                   uint32_t request_id) const {
    proto::Envelope e;
    e.kind = "frame_rate_request";
    e.request_id = request_id;
    proto::FrameRateRequest fr;
    fr.window_id = win;
    fr.target_fps = fps;
    fr.reason = proto::FrameRateReason::USER_CAP;
    e.payload = fr;
    return e;
  }

  proto::FrameRateRequest request(const std::string& win, uint32_t fps) const {
    proto::FrameRateRequest fr;
    fr.window_id = win;
    fr.target_fps = fps;
    fr.reason = proto::FrameRateReason::USER_CAP;
    return fr;
  }
};

}  // namespace

TEST(FrameRateDispatch, PairedRequestIsHandledWithTypedStreamStatus) {
  DispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  // Emit frames at 60 fps (paced to 30) so the measured fps is non-zero.
  // The pacer works in microseconds; the SessionAuth clock (nowMs) is in
  // milliseconds, so the frame timestamps are base = now * 1000.
  h.service.handle(h.request(h.win_id, 30), /*paired=*/true, h.now * 1000);
  const uint64_t base_us = h.now * 1000;
  for (uint32_t i = 0; i < 120; ++i) {  // 2 s at 60 fps
    core::EncodedFrame f;
    f.window_id = h.win_id;
    f.frame_seq = i;
    f.keyframe = i % 8 == 0;
    f.payload = {0};
    h.service.push(f, base_us + i * 16666);
  }
  // Advance the clock to the end of the frames (the 2 s measured window
  // then covers them).
  h.now += (120 * 16666) / 1000 + 1;
  auto out = h.session->handle(h.frameRateRequest(h.win_id, 24, 77));
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].kind, "stream_status");
  const auto* ss = std::get_if<proto::StreamStatus>(&out[0].payload);
  ASSERT_NE(ss, nullptr);
  EXPECT_EQ(ss->state, proto::StreamState::RUNNING);
  EXPECT_TRUE(ss->error_code.empty());
  EXPECT_EQ(ss->window_id, h.win_id);
  // The measured (actual) fps is reported — not the requested target.
  EXPECT_GT(ss->actual_fps, 0.0);
  // The per-window target is applied.
  EXPECT_EQ(h.service.targetFps(h.win_id), 24u);
}

TEST(FrameRateDispatch, UnpairedRequestIsDenied) {
  DispatchHarness h;
  // NOT paired: the request is denied with the typed result.
  auto out = h.session->handle(h.frameRateRequest(h.win_id, 30, 1));
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].kind, "stream_status");
  const auto* ss = std::get_if<proto::StreamStatus>(&out[0].payload);
  ASSERT_NE(ss, nullptr);
  EXPECT_EQ(ss->state, proto::StreamState::ERROR);
  EXPECT_EQ(ss->error_code, "not_paired");
  // Nothing applied (no pacer entry; targetFps is 0 for an unregistered
  // window).
  EXPECT_EQ(h.service.targetFps(h.win_id), 0u);
}

TEST(FrameRateDispatch, MissingServiceKeepsLegacyPlaceholder) {
  DispatchHarness h;
  h.services.frame_rate = nullptr;  // no service injected
  ASSERT_TRUE(h.pairUp());
  auto out = h.session->handle(h.frameRateRequest(h.win_id, 30, 1));
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].kind, "stream_status");
  const auto* ss = std::get_if<proto::StreamStatus>(&out[0].payload);
  ASSERT_NE(ss, nullptr);
  EXPECT_EQ(ss->state, proto::StreamState::ERROR);
  EXPECT_EQ(ss->error_code, "not_implemented");  // byte-identical legacy
}

TEST(FrameRateDispatch, PairedUnknownWindowIsTypedNotFound) {
  DispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  auto out = h.session->handle(h.frameRateRequest(kUnknownUuid, 30, 1));
  ASSERT_EQ(out.size(), 1u);
  const auto* ss = std::get_if<proto::StreamStatus>(&out[0].payload);
  ASSERT_NE(ss, nullptr);
  EXPECT_EQ(ss->state, proto::StreamState::ERROR);
  EXPECT_EQ(ss->error_code, "not_found");
}
