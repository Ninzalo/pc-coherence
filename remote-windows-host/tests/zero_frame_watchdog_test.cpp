// FIX-UWP-ZERO-FRAME-WATCHDOG (H-MEDIA, 2026-12-13): the PORTABLE
// zero-frame watchdog decision suite (core/zero_frame_watchdog.hpp).
//
// THE DEFECT (live-proven 2026-12-13, stock Win11 25H2 build 26200,
// image 877ce24): background-launched UWP/XAML windows (Calculator
// via ActivateApplication AO_NONE) deliver ZERO WGC frames despite a
// healthy capture session — share_ok, [wgc] start, the cadence thread
// ticking, yet arrived stays 0 for 90+ s. Verbatim [wgc] stop lines:
//   window 67461b5e 'err=none size=1024x800 arrived=0 wait_ok=0
//     null=0 size_skip=0 qi_fail=0 copy_fail=0 emitted=0
//     handler_err=0 frame_req=5587'
//   window 541e31af 'arrived=0 ... frame_req=7734'
//   window f0e451de 'arrived=4 ... frame_req=6713' (its 4 frames
//     arrived ~20.5 s after announce — the legitimate-stall data
//     point)
// Non-UWP controls in the same run delivered arrived=55539 /
// arrived=12965 — the WGC infra, frame pool and encoder all work; the
// failure is UWP/XAML-specific. The existing null-frame path
// (kNullFrameThreshold=30) cannot catch this class: it runs INSIDE
// FrameArrived, and a window that never delivers never fires the
// handler.
//
// This suite drives the decision with a FAKE CLOCK (every time is an
// injected fact — no real clock, no platform calls) on any host, per
// the house pattern (core/power_privilege_decision.hpp + its suite).
// The Win32 adapter (fact collection + escalation actions) is NOT RUN
// on macOS by design — the Windows runner is its compile gate.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/zero_frame_watchdog.hpp"

using namespace remotewindows::core;

namespace {

constexpr uint64_t kSec = 1000000ULL;
// Fixed anchor for the fake clock (the surface-start stamp).
constexpr uint64_t kAnchor = 1000000000ULL;

// The justified default thresholds (pinned by the config test below).
constexpr uint64_t kFirst = 15 * kSec;  // first_threshold_us
constexpr uint64_t kWindow = 15 * kSec;  // stage_window_us

// Raw facts for a zero-arrival, visible, non-iconic, cadence-active
// window — THE defect signature (frame_req advancing, arrived=0).
ZeroFrameWatchdogFacts defectFacts(uint64_t now_us) {
  ZeroFrameWatchdogFacts f;
  f.now_us = now_us;
  f.start_us = kAnchor;
  f.frames_arrived = 0;
  f.frame_requests = (now_us - kAnchor) / 33000;  // ~30 fps cadence
  f.window_visible = true;
  f.window_iconic = false;
  f.window_cloaked = false;
  f.cadence_active = true;
  return f;
}

const char* actionName(ZeroFrameWatchdogAction a) {
  switch (a) {
    case ZeroFrameWatchdogAction::kNone: return "kNone";
    case ZeroFrameWatchdogAction::kReActivate: return "kReActivate";
    case ZeroFrameWatchdogAction::kRefreshSession: return "kRefreshSession";
    case ZeroFrameWatchdogAction::kGiveUp: return "kGiveUp";
  }
  return "?";
}

}  // namespace

// (1) Zero arrivals escalate stage 1 EXACTLY at the first threshold —
// one microsecond early is still watching; at the threshold the
// re-activation fires and the stage latches.
TEST(ZeroFrameWatchdog, Stage1FiresExactlyAtTheFirstThreshold) {
  ZeroFrameWatchdogState st;
  ZeroFrameWatchdogConfig cfg;

  auto f = defectFacts(kAnchor + kFirst - 1);
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kNone)
      << "at " << actionName(ZeroFrameWatchdogAction::kNone)
      << " one us before the threshold";
  EXPECT_EQ(st.stage, kZeroFrameStageWatching);

  f.now_us = kAnchor + kFirst;
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kReActivate);
  EXPECT_EQ(st.stage, kZeroFrameStageReActivated);
  EXPECT_EQ(st.stage_fired_us, kAnchor + kFirst);
}

// (2) Stage 2 fires only after the SECOND bounded window (measured
// from the stage-1 fire, not from the surface start).
TEST(ZeroFrameWatchdog, Stage2FiresAfterTheSecondBoundedWindow) {
  ZeroFrameWatchdogState st;
  ZeroFrameWatchdogConfig cfg;

  auto f = defectFacts(kAnchor + kFirst);
  ASSERT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kReActivate);
  const uint64_t t1 = st.stage_fired_us;

  f.now_us = t1 + kWindow - 1;
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kNone);
  EXPECT_EQ(st.stage, kZeroFrameStageReActivated);

  f.now_us = t1 + kWindow;
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kRefreshSession);
  EXPECT_EQ(st.stage, kZeroFrameStageRefreshed);
  EXPECT_EQ(st.stage_fired_us, t1 + kWindow);
}

// (3) After two failed escalations the watchdog GIVES UP — exactly
// once — and NEVER re-arms (hours/days later the action stays kNone).
// The session is kept: honest degradation, nothing is killed.
TEST(ZeroFrameWatchdog, GiveUpFiresOnceAndNeverReArms) {
  ZeroFrameWatchdogState st;
  ZeroFrameWatchdogConfig cfg;

  auto f = defectFacts(kAnchor + kFirst);
  ASSERT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kReActivate);
  f.now_us = st.stage_fired_us + kWindow;
  ASSERT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kRefreshSession);
  const uint64_t t2 = st.stage_fired_us;

  f.now_us = t2 + kWindow - 1;
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kNone);

  f.now_us = t2 + kWindow;
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kGiveUp);
  EXPECT_EQ(st.stage, kZeroFrameStageGivenUp);

  // Never re-arm: one year, one decade — the terminal state holds.
  int give_ups = 0;
  for (uint64_t jump : {60ULL * kSec, 3600ULL * kSec,
                        86400ULL * kSec, 365ULL * 86400ULL * kSec,
                        3650ULL * 86400ULL * kSec}) {
    f.now_us = t2 + kWindow + jump;
    if (decideZeroFrameWatchdog(st, f, cfg) ==
        ZeroFrameWatchdogAction::kGiveUp)
      ++give_ups;
    EXPECT_EQ(st.stage, kZeroFrameStageGivenUp);
  }
  EXPECT_EQ(give_ups, 0) << "kGiveUp must fire exactly once (terminal)";
}

// (4) A window that delivered frames is NEVER escalated — at any
// elapsed time, for any arrival count (1 = the disarm threshold;
// 55539 = the live non-UWP control count).
TEST(ZeroFrameWatchdog, ArrivedFramesNeverEscalate) {
  ZeroFrameWatchdogState st;
  ZeroFrameWatchdogConfig cfg;

  for (uint64_t arrived : {1ULL, 2ULL, 55539ULL}) {
    st = ZeroFrameWatchdogState{};
    for (uint64_t elapsed :
         {kFirst, kFirst + kWindow, kFirst + 2 * kWindow, 3600ULL * kSec}) {
      auto f = defectFacts(kAnchor + elapsed);
      f.frames_arrived = arrived;
      EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
                ZeroFrameWatchdogAction::kNone)
          << "arrived=" << arrived << " elapsed=" << elapsed;
    }
    EXPECT_EQ(st.stage, kZeroFrameStageWatching);
  }
}

// (5) An invisible window is skipped (hidden/destroyed windows belong
// to the registry Remove path, not to the watchdog).
TEST(ZeroFrameWatchdog, InvisibleWindowNeverEscalates) {
  ZeroFrameWatchdogState st;
  ZeroFrameWatchdogConfig cfg;

  for (uint64_t elapsed :
       {kFirst, kFirst + kWindow, kFirst + 2 * kWindow, 3600ULL * kSec}) {
    auto f = defectFacts(kAnchor + elapsed);
    f.window_visible = false;
    EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
              ZeroFrameWatchdogAction::kNone)
        << "elapsed=" << elapsed;
  }
  EXPECT_EQ(st.stage, kZeroFrameStageWatching);
}

// (6) A minimized (iconic) window is skipped: a minimized window
// legitimately produces no composite, and re-foregrounding it would
// steal the user's focus for an expected zero.
TEST(ZeroFrameWatchdog, IconicWindowNeverEscalates) {
  ZeroFrameWatchdogState st;
  ZeroFrameWatchdogConfig cfg;

  for (uint64_t elapsed : {kFirst, kFirst + kWindow, 3600ULL * kSec}) {
    auto f = defectFacts(kAnchor + elapsed);
    f.window_iconic = true;  // IsWindowVisible stays TRUE for iconic
    EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
              ZeroFrameWatchdogAction::kNone)
        << "elapsed=" << elapsed;
  }
  EXPECT_EQ(st.stage, kZeroFrameStageWatching);
}

// (7) A paused cadence (fps==0 = an explicit client pause) is skipped:
// zero frames is the CONFIGURED state, not a defect.
TEST(ZeroFrameWatchdog, PausedCadenceNeverEscalates) {
  ZeroFrameWatchdogState st;
  ZeroFrameWatchdogConfig cfg;

  for (uint64_t elapsed : {kFirst, kFirst + kWindow, 3600ULL * kSec}) {
    auto f = defectFacts(kAnchor + elapsed);
    f.cadence_active = false;
    EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
              ZeroFrameWatchdogAction::kNone)
        << "elapsed=" << elapsed;
  }
  EXPECT_EQ(st.stage, kZeroFrameStageWatching);
}

// (8) The cloak state is CENSUS-ONLY: the 2026-12-13 live evidence
// INVERTED the cloak/delivery correlation (the still-cloaked window
// delivered 4 frames; the un-cloaked ones delivered 0), so the
// decision must never read it — cloaked and un-cloaked runs produce
// byte-identical action sequences.
TEST(ZeroFrameWatchdog, CloakedStateIsCensusOnlyNeverGates) {
  ZeroFrameWatchdogConfig cfg;
  std::vector<ZeroFrameWatchdogAction> uncloaked;
  std::vector<ZeroFrameWatchdogAction> cloaked;

  for (bool is_cloaked : {false, true}) {
    ZeroFrameWatchdogState st;
    std::vector<ZeroFrameWatchdogAction>& out =
        is_cloaked ? cloaked : uncloaked;
    // Walk the full sequence: every threshold + every window boundary.
    for (uint64_t now : {kAnchor + kFirst - 1, kAnchor + kFirst,
                         kAnchor + kFirst + 1,
                         kAnchor + kFirst + kWindow - 1,
                         kAnchor + kFirst + kWindow,
                         kAnchor + kFirst + kWindow + 1,
                         kAnchor + kFirst + 2 * kWindow - 1,
                         kAnchor + kFirst + 2 * kWindow,
                         kAnchor + kFirst + 2 * kWindow + 1,
                         kAnchor + 3600ULL * kSec}) {
      auto f = defectFacts(now);
      f.window_cloaked = is_cloaked;
      out.push_back(decideZeroFrameWatchdog(st, f, cfg));
    }
  }
  EXPECT_EQ(cloaked.size(), uncloaked.size());
  for (size_t i = 0; i < uncloaked.size(); ++i) {
    EXPECT_EQ(static_cast<int>(cloaked[i]),
              static_cast<int>(uncloaked[i]))
        << "tick " << i << ": the cloak state changed the decision";
  }
  // And the un-cloaked run is the expected bounded sequence.
  ASSERT_EQ(uncloaked.size(), 10u);
  EXPECT_EQ(static_cast<int>(uncloaked[1]),
            static_cast<int>(ZeroFrameWatchdogAction::kReActivate));
  EXPECT_EQ(static_cast<int>(uncloaked[4]),
            static_cast<int>(ZeroFrameWatchdogAction::kRefreshSession));
  EXPECT_EQ(static_cast<int>(uncloaked[7]),
            static_cast<int>(ZeroFrameWatchdogAction::kGiveUp));
}

// (9) No spin under an instantly-returning seam: hammering the
// decision at the SAME injected time fires each stage EXACTLY once
// (the latch holds) — 100 calls at a threshold produce one action.
TEST(ZeroFrameWatchdog, NoSpinUnderAnInstantlyReturningSeam) {
  ZeroFrameWatchdogState st;
  ZeroFrameWatchdogConfig cfg;

  auto f = defectFacts(kAnchor + kFirst);
  int reactivates = 0;
  for (int i = 0; i < 100; ++i)
    if (decideZeroFrameWatchdog(st, f, cfg) ==
        ZeroFrameWatchdogAction::kReActivate)
      ++reactivates;
  EXPECT_EQ(reactivates, 1);
  EXPECT_EQ(st.stage, kZeroFrameStageReActivated);

  const uint64_t t1 = st.stage_fired_us;
  f.now_us = t1 + kWindow;
  int refreshes = 0;
  for (int i = 0; i < 100; ++i)
    if (decideZeroFrameWatchdog(st, f, cfg) ==
        ZeroFrameWatchdogAction::kRefreshSession)
      ++refreshes;
  EXPECT_EQ(refreshes, 1);

  const uint64_t t2 = st.stage_fired_us;
  f.now_us = t2 + kWindow;
  int give_ups = 0;
  for (int i = 0; i < 100; ++i)
    if (decideZeroFrameWatchdog(st, f, cfg) ==
        ZeroFrameWatchdogAction::kGiveUp)
      ++give_ups;
  EXPECT_EQ(give_ups, 1);
  EXPECT_EQ(st.stage, kZeroFrameStageGivenUp);
}

// (10) A stalled clock cannot CASCADE stages: one tick 50 s after the
// anchor (past the 45 s total of the full sequence) still fires only
// stage 1 — every later stage needs its OWN window measured from its
// fire time. A wedged/delayed cadence thread degrades gracefully.
TEST(ZeroFrameWatchdog, StalledClockCannotCascadeStages) {
  ZeroFrameWatchdogState st;
  ZeroFrameWatchdogConfig cfg;

  auto f = defectFacts(kAnchor + 50 * kSec);
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kReActivate);
  EXPECT_EQ(st.stage, kZeroFrameStageReActivated);

  // Same (stalled) time again: nothing re-fires.
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kNone);

  // Stage 2 needs its own window from the stage-1 fire (50+15=65 s).
  f.now_us = kAnchor + 64 * kSec;
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kNone);
  f.now_us = kAnchor + 65 * kSec;
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kRefreshSession);

  // Give-up needs ITS window from the stage-2 fire (65+15=80 s).
  f.now_us = kAnchor + 79 * kSec;
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kNone);
  f.now_us = kAnchor + 80 * kSec;
  EXPECT_EQ(decideZeroFrameWatchdog(st, f, cfg),
            ZeroFrameWatchdogAction::kGiveUp);
}

// (11) The default config pins the JUSTIFIED threshold values (15 s +
// 15 s) — the data points are the ~20.5 s legitimate first-frame
// stall (run 1) and 90+ s of true zero (run 2); see the header note
// for the full justification.
TEST(ZeroFrameWatchdog, DefaultConfigPinsTheJustifiedThresholds) {
  ZeroFrameWatchdogConfig cfg;
  EXPECT_EQ(cfg.first_threshold_us, 15000000ULL);
  EXPECT_EQ(cfg.stage_window_us, 15000000ULL);
  // The full escalation sequence completes within 45 s of the surface
  // start (stage 1 @15, stage 2 @30, final census @45).
  EXPECT_LE(cfg.first_threshold_us + 2 * cfg.stage_window_us, 45000000ULL);
}