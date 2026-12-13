// FIX-UWP-INITIAL-COMPOSITE-GRAB (H-MEDIA, 2026-12-13): the PORTABLE
// one-shot initial-composite grab decision suite
// (core/initial_composite_grab.hpp).
//
// THE DEFECT (live-proven 2026-12-13, stock Win11 25H2 build 26200):
// background-launched UWP/XAML windows (Calculator via
// ActivateApplication AO_NONE) are SUSPENDED by the UWP lifecycle
// (0% CPU) and composite EXACTLY ONCE — the initial composite at
// launch. WGC (content-change-driven) delivers frames ONLY on a real
// content change (input), so the production WGC session for such a
// window delivers arrived=0 emitted=0 across the whole zero-frame
// watchdog sequence — the client's first-frame timeout fires with
// nothing ever emitted. The encoder is NOT the bottleneck (the
// low-latency sparse-flush fix is merged + deployed); the gap is
// CAPTURE-level zero delivery. Live verification: the one-time
// composite IS reachable by PrintWindow(PW_RENDERFULLCONTENT) (a
// legible Calculator from the suspended, cloaked CoreWindow), and
// interaction frames DO flow through WGC when input actually reaches
// the window — so the fix is a one-shot grab for the first frame + the
// EXISTING WGC path for interaction updates.
//
// This suite drives the decision with a FAKE CLOCK (every time is an
// injected fact — no real clock, no platform calls) on any host, per
// the house pattern (core/zero_frame_watchdog.hpp + its suite). The
// Win32 adapter (fact collection + the PrintWindow grab + frame emit)
// is NOT RUN on macOS by design — the Windows runner is its compile
// gate.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/initial_composite_grab.hpp"

using namespace remotewindows::core;

namespace {

constexpr uint64_t kSec = 1000000ULL;
// Fixed anchor for the fake clock (the surface-start stamp).
constexpr uint64_t kAnchor = 1000000000ULL;

// The justified default grace (pinned by the config test below).
constexpr uint64_t kGrace = 1500000;  // grace_us (1.5 s)

// Raw facts for a zero-arrival window — THE defect signature (the WGC
// session is healthy, the cadence is ticking, yet arrived stays 0).
InitialGrabFacts defectFacts(uint64_t now_us) {
  InitialGrabFacts f;
  f.now_us = now_us;
  f.start_us = kAnchor;
  f.frames_arrived = 0;
  return f;
}

const char* actionName(InitialGrabAction a) {
  switch (a) {
    case InitialGrabAction::kNone: return "kNone";
    case InitialGrabAction::kGrabNow: return "kGrabNow";
  }
  return "?";
}

}  // namespace

// (1) PRIMARY (the fix): a UWP-style window whose WGC delivers 0 frames
// MUST still produce a first emitted frame — the one-shot grab fires
// EXACTLY at the grace deadline (one microsecond early is still
// waiting; at the deadline the grab fires and the latch sets).
TEST(InitialCompositeGrab, GrabFiresExactlyAtTheGraceDeadline) {
  InitialGrabState st;
  InitialCompositeGrabConfig cfg;

  auto f = defectFacts(kAnchor + kGrace - 1);
  EXPECT_EQ(decideInitialCompositeGrab(st, f, cfg),
            InitialGrabAction::kNone)
      << "at " << actionName(InitialGrabAction::kNone)
      << " one us before the grace deadline";
  EXPECT_FALSE(st.grabbed);

  f.now_us = kAnchor + kGrace;
  EXPECT_EQ(decideInitialCompositeGrab(st, f, cfg),
            InitialGrabAction::kGrabNow);
  EXPECT_TRUE(st.grabbed) << "the one-shot latch must set when the grab fires";
}

// (2) REGRESSION (classic streaming unchanged): a window that IS
// delivering WGC frames is NEVER subjected to the one-shot grab — at
// any elapsed time, for any arrival count (1 = the disarm threshold;
// 42240 / 55539 = the live classic-streaming counts). This is the
// constraint-(i) guard: Notepad / charmap / any healthy window keeps
// streaming through WGC exactly as before.
TEST(InitialCompositeGrab, ArrivedFramesNeverGrab) {
  InitialGrabState st;
  InitialCompositeGrabConfig cfg;

  for (uint64_t arrived : {1ULL, 2ULL, 42240ULL, 55539ULL}) {
    st = InitialGrabState{};
    for (uint64_t elapsed :
         {kGrace, kGrace + 1, kGrace * 10, 3600ULL * kSec}) {
      auto f = defectFacts(kAnchor + elapsed);
      f.frames_arrived = arrived;
      EXPECT_EQ(decideInitialCompositeGrab(st, f, cfg),
                InitialGrabAction::kNone)
          << "arrived=" << arrived << " elapsed=" << elapsed;
    }
    EXPECT_FALSE(st.grabbed)
        << "a delivering window must never latch the grab";
  }
}

// (3) One-shot latch: after the grab fires it NEVER re-fires — hours /
// days later the action stays kNone (a stage-2 session refresh builds a
// NEW surface with a fresh state; this surface grabs at most once).
TEST(InitialCompositeGrab, GrabIsOneShotAndNeverReFires) {
  InitialGrabState st;
  InitialCompositeGrabConfig cfg;

  auto f = defectFacts(kAnchor + kGrace);
  ASSERT_EQ(decideInitialCompositeGrab(st, f, cfg),
            InitialGrabAction::kGrabNow);

  int grabs = 0;
  for (uint64_t jump : {60ULL * kSec, 3600ULL * kSec,
                        86400ULL * kSec, 365ULL * 86400ULL * kSec}) {
    f.now_us = kAnchor + kGrace + jump;
    if (decideInitialCompositeGrab(st, f, cfg) == InitialGrabAction::kGrabNow)
      ++grabs;
    EXPECT_TRUE(st.grabbed);
  }
  EXPECT_EQ(grabs, 0) << "kGrabNow must fire exactly once (one-shot latch)";
}

// (4) No spin under an instantly-returning seam: hammering the decision
// at the SAME injected time (the grace deadline) fires the grab EXACTLY
// once (the latch holds) — 100 calls at the deadline produce one grab.
TEST(InitialCompositeGrab, NoSpinUnderAnInstantlyReturningSeam) {
  InitialGrabState st;
  InitialCompositeGrabConfig cfg;

  auto f = defectFacts(kAnchor + kGrace);
  int grabs = 0;
  for (int i = 0; i < 100; ++i)
    if (decideInitialCompositeGrab(st, f, cfg) == InitialGrabAction::kGrabNow)
      ++grabs;
  EXPECT_EQ(grabs, 1);
  EXPECT_TRUE(st.grabbed);
}

// (5) The default config pins the JUSTIFIED grace value (1.5 s) — the
// data points are the probe-verified healthy first frame at 18-26 ms
// and the continuous non-UWP streaming; see the header note for the
// full justification. The grace must stay well clear of the zero-frame
// watchdog's first threshold (15 s) so the grab precedes any escalation.
TEST(InitialCompositeGrab, DefaultConfigPinsTheJustifiedGrace) {
  InitialCompositeGrabConfig cfg;
  EXPECT_EQ(cfg.grace_us, 1500000ULL);
  // The grab (1.5 s) must precede the zero-frame watchdog's first
  // escalation (15 s) so the first frame is established before any
  // re-activation / session refresh is considered.
  EXPECT_LE(cfg.grace_us, 15000000ULL);
}