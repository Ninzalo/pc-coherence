#ifndef RWH_CORE_ZERO_FRAME_WATCHDOG_HPP
#define RWH_CORE_ZERO_FRAME_WATCHDOG_HPP

// FIX-UWP-ZERO-FRAME-WATCHDOG (H-MEDIA, 2026-12-13): the PORTABLE
// decision component behind the WGC zero-frame watchdog. The Win32
// adapter (win32/capture/WgcCaptureSource.cpp) collects RAW facts only
// (the WGC-level arrived counter, the cadence frame_requests counter,
// IsWindowVisible / IsIconic / DWMWA_CLOAKED, and an injected
// monotonic clock); this component interprets them into the bounded
// two-stage escalation decision.
//
// Why the decision lives here and not in the adapter (house pattern
// cf. core/power_privilege_decision.hpp): the decision is pure
// arithmetic over INJECTED times — no platform calls, no clock reads —
// so it is deterministically fake-clock testable on any host, while
// the Win32 fact collection (and the escalation actions) are not
// runnable by the portable suite. The adapter stays a thin raw-fact
// collector + actor.
//
// THE DEFECT (live-proven 2026-12-13, stock Win11 25H2 build 26200):
// background-launched UWP/XAML windows (Calculator via
// ActivateApplication AO_NONE) deliver ZERO WGC frames despite a
// healthy capture session — share_ok, [wgc] start, the cadence thread
// ticking (~30-60 frame_req/s), yet arrived stays 0 for 90+ s. The
// existing null-frame path (kNullFrameThreshold=30) canNOT catch this
// class: it only runs INSIDE the FrameArrived handler, and a window
// that never delivers never fires the handler. The production
// un-cloak worker executed correctly for all three live windows and
// DWMWA_CLOAKED does NOT predict delivery on this build (evidence
// inverted: the still-cloaked window delivered 4 frames; the
// un-cloaked ones delivered 0) — so the fix is a class-immune
// watchdog + census instrumentation, NOT a guess at one trigger.
//
// Decision rules (bounded, idempotent-ish, never spin):
//   - stage >= kGivenUp: kNone FOREVER (never re-arm after give-up;
//     honest degradation — the session is kept, nothing is killed).
//   - frames_arrived >= 1: kNone (a window that delivered frames is
//     NEVER escalated — zero work, the counter is monotonic).
//   - !window_visible: kNone (skip — hidden/destroyed windows belong
//     to the registry Remove path, not to the watchdog).
//   - window_iconic: kNone (skip — a minimized window legitimately
//     produces no composite; the manager's minimize policy owns that
//     state, and re-foregrounding a minimized window would steal the
//     user's focus for an expected zero).
//   - !cadence_active: kNone (skip — fps==0 is an explicit client
//     pause: zero frames is the CONFIGURED state, not a defect).
//   - stage 0 + elapsed >= first_threshold: kReActivate (stage 1 —
//     the adapter re-activates the window through the stronger
//     AttachThreadInput+SetForegroundWindow escalation, the in-repo
//     un-cloak precedent).
//   - stage 1 + (now - stage_fired) >= stage_window: kRefreshSession
//     (stage 2 — the adapter refreshes the capture session through
//     the EXISTING bounded recycle path: IFrameConsumer::onSourceError
//     with SourceClosed -> the manager's coalesced recreate bounded by
//     max_recreate_attempts; no hand-rolled teardown).
//   - stage 2 + (now - stage_fired) >= stage_window: kGiveUp (the
//     adapter logs the final census and keeps the session).
// The stage transitions LATCH inside the state (the caller applies
// them by passing the state by reference): a tick that fired a stage
// can never re-fire it, so an instantly-returning seam cannot spin.
//
// window_cloaked is CENSUS-ONLY: the decision NEVER reads it (the
// 2026-12-13 live evidence inverted the cloak/delivery correlation —
// the cloak state is logged so the next live run settles the re-cloak
// question, it is not allowed to gate the decision).
//
// Threshold justification (first_threshold, default 15 s):
//   - Healthy delivery starts within ~one frame interval (30 fps
//     cadence = 33 ms; probe-verified first frame at 26 ms; the
//     2026-12-13 non-UWP controls streamed 55539 / 12965 frames with
//     no stall) — 15 s is ~450x the healthy first-frame time.
//   - The only observed legitimate stall is the ~20.5 s first-frame
//     delay (run 1, coincident with a 21 s startup stall). At 15 s
//     that window receives exactly ONE harmless stage-1 re-activation
//     (which may even accelerate its render), and its 20.5 s arrival
//     DISARMS the watchdog (arrived >= 1) before the 30 s stage-2
//     deadline — a healthy-but-slow window never reaches a session
//     refresh.
//   - True zero (run 2: 90+ s) completes the full sequence by 45 s
//     (stage 1 @15 s, stage 2 @30 s, final census @45 s) — well
//     inside any reasonable observation window, and the census lines
//     answer the re-cloak question on the next live run.
//   - The lower end of the sanctioned 8-15 s range (e.g. 8 s) would
//     increase false-positive pressure on the 20.5 s legitimate stall
//     (stage 2 would fire at 16 s, refreshing a surface that was
//     about to deliver); the upper end would push detection toward
//     the 90 s observation. 15 s (top of the range) maximizes the
//     margin over the healthy first frame while keeping the defect
//     class fully escalated within 45 s. House family: the manager's
//     encoder_stall_watchdog_ms default is 10 s.

#include <cstdint>

namespace remotewindows::core {

// Watchdog configuration (all times monotonic microseconds).
struct ZeroFrameWatchdogConfig {
  // Surface start -> first escalation (stage 1 re-activation).
  uint64_t first_threshold_us = 15000000;  // 15 s — see the header note
  // Stage 1 -> stage 2, and stage 2 -> give-up (the bounded windows).
  uint64_t stage_window_us = 15000000;  // 15 s
};

// The typed action the adapter must take (kNone = nothing).
enum class ZeroFrameWatchdogAction {
  kNone = 0,
  kReActivate = 1,     // stage 1: stronger re-activation of the window
  kRefreshSession = 2,  // stage 2: capture-session refresh via the
                       // existing bounded recycle path
  kGiveUp = 3,         // terminal: log the final census, keep the
                       // session (honest degradation)
};

// Stage constants for the state machine (also the census log's
// stage= field): 0 = watching, 1 = stage 1 fired, 2 = stage 2 fired,
// 3 = given up (terminal — never re-arm).
inline constexpr uint8_t kZeroFrameStageWatching = 0;
inline constexpr uint8_t kZeroFrameStageReActivated = 1;
inline constexpr uint8_t kZeroFrameStageRefreshed = 2;
inline constexpr uint8_t kZeroFrameStageGivenUp = 3;

// RAW facts collected by the platform adapter (and by the fake clock
// in tests). The adapter records what the OS / the WGC counters
// reported; it does not interpret it.
struct ZeroFrameWatchdogFacts {
  uint64_t now_us = 0;           // injected monotonic clock (this tick)
  uint64_t start_us = 0;         // surface start (the watchdog anchor)
  uint64_t frames_arrived = 0;   // WGC-level FrameArrived count
  uint64_t frame_requests = 0;   // cadence ticks fired (census context)
  bool window_visible = false;   // IsWindowVisible
  bool window_iconic = false;    // IsIconic (minimized)
  bool window_cloaked = false;   // DWMWA_CLOAKED — CENSUS ONLY; the
                                 // decision never reads it
  bool cadence_active = false;   // the cadence tick this loop has
                                 // fps > 0 (false = explicit pause)
};

// Per-window state machine. Owned by the adapter (one per shared
// window, keyed by the registry UUID window_id); it SURVIVES a stage-2
// capture-session refresh (the escalation sequence must not re-arm
// itself through the refresh it triggered) and is dropped when the
// window's capture session is publicly stopped (a future re-share is
// a NEW session: re-arm).
struct ZeroFrameWatchdogState {
  uint8_t stage = kZeroFrameStageWatching;
  uint64_t stage_fired_us = 0;  // monotonic stamp of the last stage fire
};

// Pure decision: raw facts in, typed action out. The stage transition
// LATCHES in `st` when an action is returned (the caller applies it by
// reference — a fired stage can never re-fire, so an instantly-
// returning seam cannot spin). Deterministic — no platform calls, no
// internal clock (all times are injected).
inline ZeroFrameWatchdogAction decideZeroFrameWatchdog(
    ZeroFrameWatchdogState& st, const ZeroFrameWatchdogFacts& f,
    const ZeroFrameWatchdogConfig& cfg) {
  // Terminal state: never re-arm after give-up (honest degradation —
  // the session is kept, nothing is killed).
  if (st.stage >= kZeroFrameStageGivenUp)
    return ZeroFrameWatchdogAction::kNone;

  // A window that delivered frames is NEVER escalated. The arrival
  // counter is monotonic (a WGC-level FrameArrived count), so this
  // disarms permanently for the surface's lifetime — a healthy or
  // previously-healthy window does zero watchdog work from here on.
  if (f.frames_arrived >= 1) return ZeroFrameWatchdogAction::kNone;

  // Skip rules (no state change — the window is in a state where
  // zero frames is expected or owned by another mechanism):
  //   - invisible: hidden/destroyed windows belong to the registry
  //     Remove path, not to the watchdog;
  //   - iconic (minimized): a minimized window legitimately produces
  //     no composite, and re-foregrounding it would steal the user's
  //     focus for an expected zero;
  //   - paused cadence (fps==0 = an explicit client pause): zero
  //     frames is the CONFIGURED state, not a defect.
  if (!f.window_visible || f.window_iconic || !f.cadence_active)
    return ZeroFrameWatchdogAction::kNone;

  // Note: window_cloaked is deliberately NOT read here — the
  // 2026-12-13 live evidence inverted the cloak/delivery correlation
  // (census-only; see the header note).

  if (st.stage == kZeroFrameStageWatching) {
    if (f.now_us >= f.start_us + cfg.first_threshold_us) {
      st.stage = kZeroFrameStageReActivated;
      st.stage_fired_us = f.now_us;
      return ZeroFrameWatchdogAction::kReActivate;
    }
    return ZeroFrameWatchdogAction::kNone;
  }

  if (st.stage == kZeroFrameStageReActivated) {
    // The second bounded window is measured from the STAGE-1 FIRE
    // (not from the surface start): a stalled clock cannot cascade
    // stages — every stage gets its own full window.
    if (f.now_us >= st.stage_fired_us + cfg.stage_window_us) {
      st.stage = kZeroFrameStageRefreshed;
      st.stage_fired_us = f.now_us;
      return ZeroFrameWatchdogAction::kRefreshSession;
    }
    return ZeroFrameWatchdogAction::kNone;
  }

  // st.stage == kZeroFrameStageRefreshed: the give-up window is
  // measured from the STAGE-2 FIRE (it spans the refresh: the fresh
  // surface gets its own bounded window to deliver before the final
  // census).
  if (f.now_us >= st.stage_fired_us + cfg.stage_window_us) {
    st.stage = kZeroFrameStageGivenUp;
    st.stage_fired_us = f.now_us;
    return ZeroFrameWatchdogAction::kGiveUp;
  }
  return ZeroFrameWatchdogAction::kNone;
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_ZERO_FRAME_WATCHDOG_HPP