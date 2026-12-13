#ifndef RWH_CORE_EXIT_WAIT_ACCESS_HPP
#define RWH_CORE_EXIT_WAIT_ACCESS_HPP

// FIX-PROCESSWAITER-SYNCHRONIZE (2026-12-13, H-CATALOG): the process
// access mask the close_app bounded exit-wait seam opens its
// pid-FALLBACK process handle with. Portable raw-bit constants (house
// pattern, cf. core/cadence_redraw.hpp) so the mask is unit-testable on
// macOS: the Win32 call site (win32/catalog/Win32ProcessWaiter.cpp)
// static_asserts these against the SDK macros and consumes
// kExitWaitProcessAccessMask; the portable regression guard is
// tests/exit_wait_access_test.cpp.
//
// THE BUG (PROVEN A/B on DESKTOP-PC session 1, 2026-12-13 —
// LIVE-GATE-BATCH-2026-12-13 Part 4, Gate 2): the pid-fallback
// OpenProcess used PROCESS_QUERY_LIMITED_INFORMATION (0x1000) ONLY —
// NO SYNCHRONIZE (0x00100000). A process handle opened WITHOUT
// SYNCHRONIZE CANNOT be waited on: WaitForSingleObjectEx fails
// INSTANTLY (WAIT_FAILED rc=0xFFFFFFFF within 0-5 ms of each call),
// and the seam maps WAIT_FAILED -> StillRunning. The bounded exit-wait
// loop (200 ms poll / 4000 ms budget / <=20 calls) therefore burned
// its ENTIRE budget in ~20 ms and close_app returned a false-negative
// close_refused @~320 ms EVEN THOUGH the pid was correct and the
// process was ALIVE (the packaged app actually exits ~3 s later — the
// exact UWP late-close the wait exists to observe).
//
// A/B evidence (identical live packaged pid, session-1 context):
//   OpenProcess(0x1000)     -> handle OK, WaitForSingleObject(200)
//                              -> WAIT_FAILED @0-5 ms x3
//   OpenProcess(0x00101000) -> WAIT_TIMEOUT (258) @~200 ms x3 (a
//                              proper blocking wait)
//   control: the host's OWN pid with 0x1000 -> the same instant
//   WAIT_FAILED (proving it is the ACCESS MASK, not anything
//   packaged-specific).
// With SYNCHRONIZE present, the app's ~3 s exit sits INSIDE the 4 s
// budget -> close_app observes the real exit and returns ok.
//
// SCOPE: this is the pid-FALLBACK mask ONLY. The retained-handle path
// (classic apps) is unaffected — that handle comes from the launch
// (ShellExecuteExW SEE_MASK_NOCLOSEPROCESS) with adequate access and
// stays authoritative. Win32ProcessProbe::isAlive also uses
// PROCESS_QUERY_LIMITED_INFORMATION, but for GetExitCodeProcess (a
// point-in-time query, NOT a wait) — correctly unchanged. The bounded
// budget/semantics (300 ms decision + <=4000 ms exit-wait in 200 ms
// slices, first-observed-exit, stuck refuses) are unchanged.
//
// TEST-GAP CLOSURE: the portable close_app suite injects a FAKE
// IProcessWaiter (PackagedBlindWaiter), which cannot observe the real
// seam's access mask — the suite passed 505/505 with this bug present.
// These constants + tests/exit_wait_access_test.cpp close that gap on
// the Mac suite.

#include <cstdint>

namespace remotewindows::core {

// Win32 process access-right values (stable ABI constants — winbase.h;
// the Win32 call site static_asserts them against the SDK macros).
constexpr uint32_t kProcessQueryLimitedInformation =
    0x001000;  // PROCESS_QUERY_LIMITED_INFORMATION
constexpr uint32_t kSynchronize = 0x00100000;  // SYNCHRONIZE

// The access mask the exit-wait pid-fallback OpenProcess MUST use.
// SYNCHRONIZE is the load-bearing bit: without it the handle is not
// waitable and every WaitForSingleObjectEx slice fails instantly
// (the close_refused @~320 ms defect). Pre-fix value here is QLI ONLY
// (the defect); the fix adds kSynchronize — the guard test below fails
// until then.
constexpr uint32_t kExitWaitProcessAccessMask =
    kProcessQueryLimitedInformation;  // 0x001000 — PRE-FIX (defective)

}  // namespace remotewindows::core

#endif  // RWH_CORE_EXIT_WAIT_ACCESS_HPP