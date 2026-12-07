#ifndef RWH_CORE_CADENCE_REDRAW_HPP
#define RWH_CORE_CADENCE_REDRAW_HPP

// HI-BOX-NO-VIDEO-FIX-V4 (Fix 1, H-FOUND, 2026-12-07): the WGC
// frame-request cadence's redraw-flag policy — the portable,
// unit-testable decision behind win32/capture/WgcCaptureSource.cpp's
// cadence thread (house pattern, cf. core/encoder_geometry.hpp).
//
// THE BUG (live DIAG 2026-12-07, image aae58b3): the cadence called
// RedrawWindow(hwnd, NULL, NULL, RDW_UPDATENOW|RDW_ERASE) — NO
// RDW_INVALIDATE. RDW_UPDATENOW only processes the window's EXISTING
// update region; a freshly painted window has an EMPTY region, so no
// WM_PAINT followed, no content changed, and WGC (content-change-
// driven) emitted nothing but the initial composite: 47,003 cadence
// ticks yielded exactly 1 frame (arrived=1 over frame_req=47003 — the
// production signature). Probe (C:\rwh\diag\wgc_probe.cpp, charmap,
// one WGC session): production flags -> 0 frames/10 s over 204 calls,
// ALL returning TRUE — a RedrawWindow/InvalidateRect return value is
// NOT paint evidence; RDW_INVALIDATE variants -> 337-352 frames/10 s.
//
// THE DECISION: RDW_INVALIDATE | RDW_ALLCHILDREN, ASYNC (no
// RDW_UPDATENOW):
//  * RDW_INVALIDATE is the load-bearing bit — it marks the update
//    region so the owner's next pump dispatches WM_PAINT (the defect
//    above was exactly its absence; tests/cadence_redraw_test.cpp
//    pins it as a regression).
//  * ASYNC (no RDW_UPDATENOW): the invalidate marks + posts and
//    RETURNS (probe self-mode 2026-12-07: 39 us avg / 355 us max per
//    call) — the dedicated cadence thread never blocks on the captured
//    app's thread. The sync variant (RDW_UPDATENOW cross-thread)
//    blocked avg 5.8 ms / max 14.7 ms per call (probe P2) and can
//    block INDEFINITELY on a non-pumping owner — the cadence join in
//    surface teardown would hang (HI-BOX-WGC-THREAD-FIX class). The
//    owner paints on its own message pump — what every real
//    application does (and what the repo's own tests already do).
//  * RDW_ALLCHILDREN: explicit child-window coverage — real apps
//    (UGREEN NAS, Edge) own child controls and WGC needs the
//    COMPOSITE to change. Measured cost: none (probe self-mode:
//    async+children 203 frames/10 s vs parent-only 204, 39 us vs
//    44 us avg — 2026-12-07).
// Probe evidence (2026-12-07, wgc_probe.cpp self mode — a parent whose
// WM_PAINT paints NOTHING and a child whose WM_PAINT cycles color,
// one WGC session, 30 Hz cadence on a SEPARATE thread invalidating
// cross-thread while the owner thread pumps: the exact production
// pattern, live session-1 desktop):
//   S0 baseline (no invalidation):         0 frames/5 s
//   S1 parent-only async (InvalidateRect): 204 frames/10 s (the child
//      also repainted 1:1 in this simple WS_CHILD tree — the
//      child-coverage argument rests on the documented RDW_ALLCHILDREN
//      guarantee, not on this measurement)
//   S2 parent+children async (ADOPTED):    203 frames/10 s, first
//      frame 26 ms, 39 us avg / 355 us max per call.
// The Win32 call site static_asserts these constants against the SDK
// macros (win32/capture/WgcCaptureSource.cpp).

#include <cstdint>

namespace remotewindows::core {

// Win32 RedrawWindow flag values (stable ABI constants — winuser.h;
// the Win32 call site static_asserts them against the SDK macros).
constexpr uint32_t kRdwInvalidate = 0x00000001;   // RDW_INVALIDATE
constexpr uint32_t kRdwErase = 0x00000004;        // RDW_ERASE
constexpr uint32_t kRdwAllChildren = 0x00000080;  // RDW_ALLCHILDREN
constexpr uint32_t kRdwUpdateNow = 0x00000100;    // RDW_UPDATENOW

// The cadence redraw flag policy (see the header comment): async
// invalidation WITH child coverage. RDW_INVALIDATE is the
// load-bearing bit (its absence WAS the V4 defect); RDW_UPDATENOW is
// deliberately ABSENT (the sync cross-thread block is a teardown
// hazard).
constexpr uint32_t kCadenceRedrawFlags = kRdwInvalidate | kRdwAllChildren;

}  // namespace remotewindows::core

#endif  // RWH_CORE_CADENCE_REDRAW_HPP
