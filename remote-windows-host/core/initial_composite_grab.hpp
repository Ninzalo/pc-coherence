#ifndef RWH_CORE_INITIAL_COMPOSITE_GRAB_HPP
#define RWH_CORE_INITIAL_COMPOSITE_GRAB_HPP

// FIX-UWP-INITIAL-COMPOSITE-GRAB (H-MEDIA, 2026-12-13): the PORTABLE
// decision component behind the one-shot initial-composite grab. The
// Win32 adapter (win32/capture/WgcCaptureSource.cpp) collects RAW facts
// only (the WGC-level arrived counter, the surface-start stamp, an
// injected monotonic clock); this component interprets them into the
// bounded one-shot grab decision.
//
// Why the decision lives here and not in the adapter (house pattern cf.
// core/zero_frame_watchdog.hpp + core/power_privilege_decision.hpp):
// the decision is pure arithmetic over INJECTED times — no platform
// calls, no clock reads — so it is deterministically fake-clock
// testable on any host, while the Win32 fact collection and the grab
// action (PrintWindow) are not runnable by the portable suite. The
// adapter stays a thin raw-fact collector + actor.
//
// THE DEFECT (live-proven 2026-12-13, stock Win11 25H2 build 26200):
// background-launched UWP/XAML windows (Calculator via
// ActivateApplication AO_NONE) are SUSPENDED by the UWP lifecycle
// (0% CPU) and composite EXACTLY ONCE — the initial composite at
// launch. XAML/DirectComposition does NOT repaint on host cadence
// invalidation, and WGC (content-change-driven) delivers frames ONLY on
// a real content change (input), so the production WGC session for such
// a window delivers arrived=0 emitted=0 across the whole zero-frame
// watchdog sequence (re-activate, session refresh, give-up) — the
// client's first-frame timeout fires with nothing ever emitted. The
// encoder is NOT the bottleneck (the low-latency sparse-flush fix is
// already merged + deployed and emits any arriving frame immediately);
// the gap is CAPTURE-level zero delivery.
//
// Live verification (2026-12-13, session-1 probe):
//   - The one-time composite IS reachable by a one-shot composition
//     grab: PrintWindow(PW_RENDERFULLCONTENT) on the suspended,
//     cloaked CoreWindow captures a legible Calculator (flags=0 is
//     blank; a screen BitBlt captures the wrong content; GetWindowDC
//     fails). The ApplicationFrameHost shell window captures only the
//     placeholder — the CoreWindow is the capture target.
//   - WGC delivery is STATE-DEPENDENT, not a simple "session created
//     after the composite" timing gap: a fresh WGC session is primed
//     with the current composition only when the window is cloaked
//     (arrived=1) or during a cloak transition (+ input frames); it
//     delivers 0 when foreground+uncloaked-steady, and the production
//     (background+uncloaked-at-share) session delivered 0 across two
//     session generations. The cloak state FLAPS spontaneously. A
//     deterministic one-shot grab is therefore REQUIRED — it is the
//     only state-independent way to guarantee the first frame.
//   - Interaction frames DO flow through WGC when input actually
//     reaches the window (foreground + injected input: arrived 1->3).
//     The production gap was that injected input never landed (the
//     window was not foreground), NOT a WGC miss — so the post-grab
//     UX is "static image + interaction-driven updates" via the
//     EXISTING WGC path (no redundant re-grab machinery).
//
// Decision rules (bounded, one-shot, never spin):
//   - grabbed (latched): kNone FOREVER (the grab fired once for this
//     surface generation; a stage-2 session refresh builds a NEW
//     surface, whose fresh state may grab once more — bounded by the
//     manager's max_recreate_attempts).
//   - frames_arrived >= 1: kNone (a window that IS delivering frames is
//     NEVER grabbed — the WGC path carries the first frame; this is
//     the classic-continuous-streaming regression guard: Notepad /
//     charmap / any healthy window is never subjected to the grab).
//   - elapsed < grace: kNone (wait — a healthy window's first frame
//     normally arrives within ~one frame interval; the grace lets it).
//   - otherwise: LATCH grabbed, return kGrabNow (the adapter performs
//     the one-shot PrintWindow composition grab and feeds the result
//     into the existing capture->encode->stream path as the first
//     frame — NO protocol change; the frame flows through the existing
//     keyframe path).
//
// The latch LATCHES inside the state (the caller applies it by passing
// the state by reference): a tick that fired the grab can never re-fire
// it, so an instantly-returning seam cannot spin.
//
// Window-state gating (IsWindowVisible / IsIconic) is NOT part of this
// portable decision — those are Win32 facts the ADAPTER re-checks at
// grab time (mirroring the watchdog's skip rules, but the grab's
// one-shot semantics make an adapter-side abort the simpler, bounded
// shape). The grace period (default 1.5 s) is ~45x the healthy
// first-frame time (probe-verified first frame at 18-26 ms; the
// 2026-12-13 non-UWP controls streamed 55539 / 12965 frames with no
// stall), so a healthy-but-slow window's first frame DISARMS the grab
// (arrived >= 1) long before the grace expires.

#include <cstdint>

namespace remotewindows::core {

// Grab configuration (all times monotonic microseconds).
struct InitialCompositeGrabConfig {
  // Surface start -> one-shot grab (only while arrived==0).
  uint64_t grace_us = 1500000;  // 1.5 s — see the header note
};

// The typed action the adapter must take (kNone = nothing).
enum class InitialGrabAction {
  kNone = 0,
  kGrabNow = 1,  // perform the one-shot PrintWindow composition grab
};

// RAW facts collected by the platform adapter (and by the fake clock in
// tests). The adapter records what the OS / the WGC counters reported;
// it does not interpret it.
struct InitialGrabFacts {
  uint64_t now_us = 0;         // injected monotonic clock (this tick)
  uint64_t start_us = 0;       // surface start (the grab anchor)
  uint64_t frames_arrived = 0;  // WGC-level FrameArrived count
};

// Per-surface state machine. Owned by the adapter (one per shared
// window); the single-shot latch disarms it permanently after the grab
// fires. A stage-2 capture-session refresh builds a NEW surface (fresh
// state) — bounded by the manager's max_recreate_attempts.
struct InitialGrabState {
  bool grabbed = false;  // the one-shot latch (set when kGrabNow fires)
};

// Pure decision: raw facts in, typed action out. The latch SETS in `st`
// when kGrabNow is returned (the caller applies it by reference — the
// grab can fire at most once, so an instantly-returning seam cannot
// spin). Deterministic — no platform calls, no internal clock (all
// times are injected).
inline InitialGrabAction decideInitialCompositeGrab(
    InitialGrabState& st, const InitialGrabFacts& f,
    const InitialCompositeGrabConfig& cfg) {
  // One-shot latch: after the grab fires it NEVER re-fires (a stage-2
  // session refresh builds a NEW surface with a fresh state — bounded
  // by the manager's max_recreate_attempts).
  if (st.grabbed) return InitialGrabAction::kNone;

  // A window that IS delivering WGC frames is NEVER grabbed — the WGC
  // path carries the first frame. This is the classic-continuous-
  // streaming regression guard (constraint i): Notepad / charmap / any
  // healthy window is never subjected to the grab.
  if (f.frames_arrived >= 1) return InitialGrabAction::kNone;

  // Wait for the grace: a healthy window's first frame normally
  // arrives within ~one frame interval (probe-verified 18-26 ms; the
  // 2026-12-13 non-UWP controls streamed 55539 / 12965 frames with no
  // stall), so a healthy-but-slow window DISARMS the grab (arrived >= 1)
  // before the deadline.
  if (f.now_us < f.start_us + cfg.grace_us) return InitialGrabAction::kNone;

  // Zero arrivals after the grace: fire the one-shot grab + LATCH (the
  // caller applies it by reference — the grab fires at most once, so an
  // instantly-returning seam cannot spin).
  st.grabbed = true;
  return InitialGrabAction::kGrabNow;
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_INITIAL_COMPOSITE_GRAB_HPP