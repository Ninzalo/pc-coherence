
#include "win32/catalog/Win32ProcessWaiter.hpp"

#ifdef _WIN32

#include "app/Win32Env.hpp"  // <windows.h> pin + SDK macro undefs
#include "core/exit_wait_access.hpp"  // portable exit-wait access mask

namespace remotewindows::win32 {

// FIX-PROCESSWAITER-SYNCHRONIZE: pin the portable exit-wait access-mask
// constants against the Win32 SDK macros (the mask lives in
// core/exit_wait_access.hpp so it is unit-testable on macOS — house
// pattern cf. win32/capture/WgcCaptureSource.cpp; the Win32 call site
// MUST use the same bits).
static_assert(PROCESS_QUERY_LIMITED_INFORMATION ==
                  core::kProcessQueryLimitedInformation,
              "PROCESS_QUERY_LIMITED_INFORMATION value drift");
static_assert(SYNCHRONIZE == core::kSynchronize, "SYNCHRONIZE value drift");

core::ProcessExitWait Win32ProcessWaiter::waitExit(uint32_t pid,
                                                   void* process_handle,
                                                   uint32_t timeout_ms) {
  HANDLE h = nullptr;
  bool opened_here = false;
  if (process_handle) {
    // Retained launch handle: authoritative — the process object stays
    // alive after termination, so WAIT_OBJECT_0 is a real exit.
    h = static_cast<HANDLE>(process_handle);
  } else if (pid != 0) {
    // Fallback by pid. The access mask MUST include SYNCHRONIZE
    // (core::kExitWaitProcessAccessMask = QLI | SYNCHRONIZE): a handle
    // opened WITHOUT SYNCHRONIZE is not waitable — WaitForSingleObjectEx
    // fails INSTANTLY (WAIT_FAILED), which maps to StillRunning below,
    // so the bounded exit-wait would drain its whole budget in ~20 ms
    // and close_app would report a false close_refused for a LIVE
    // process (PROVEN A/B on DESKTOP-PC 2026-12-13). OpenProcess failure
    // (already reaped, access denied) is indistinguishable from a
    // running process we cannot query -> StillRunning (the exit was NOT
    // observed; conservative, the same rule as Win32ProcessProbe::isAlive).
    h = OpenProcess(static_cast<DWORD>(core::kExitWaitProcessAccessMask),
                    FALSE, pid);
    opened_here = h != nullptr;
  }
  if (!h) return core::ProcessExitWait::StillRunning;

  const DWORD rc = WaitForSingleObjectEx(h, timeout_ms, FALSE);
  if (opened_here) CloseHandle(h);
  // WAIT_OBJECT_0 = exited. WAIT_TIMEOUT (still running) and
  // WAIT_FAILED (error) both report StillRunning.
  return rc == WAIT_OBJECT_0 ? core::ProcessExitWait::Exited
                             : core::ProcessExitWait::StillRunning;
}

}  // namespace remotewindows::win32

#endif  // _WIN32
