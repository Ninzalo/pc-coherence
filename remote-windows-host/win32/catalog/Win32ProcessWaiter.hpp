
#ifndef RWH_WIN32_CATALOG_WIN32PROCESSWAITER_HPP
#define RWH_WIN32_CATALOG_WIN32PROCESSWAITER_HPP

// FR-12 (H-APPS): the Win32 process-exit wait seam for the portable
// core::IProcessWaiter (core/app_close_service.hpp). Bounded
// WaitForSingleObjectEx on the retained launch handle (preferred — the
// ShellExecuteExW SEE_MASK_NOCLOSEPROCESS handle keeps the process
// object queryable after termination, so a natural exit is observed
// reliably), or an OpenProcess(QLI | SYNCHRONIZE —
// core::kExitWaitProcessAccessMask, core/exit_wait_access.hpp) fallback
// by pid (SYNCHRONIZE is required for the handle to be waitable —
// FIX-PROCESSWAITER-SYNCHRONIZE). NEVER terminates the process — there
// is no TerminateProcess surface at all (FR-12 v1 is graceful-only).

#ifdef _WIN32

#include <cstdint>

#include "core/app_close_service.hpp"

namespace remotewindows::win32 {

// waitExit(pid, handle, timeout_ms):
//   - retained handle present: WaitForSingleObjectEx(handle,
//     timeout_ms). WAIT_OBJECT_0 -> Exited; WAIT_TIMEOUT (still
//     running) or WAIT_FAILED (error) -> StillRunning.
//   - no handle, pid != 0: OpenProcess(core::kExitWaitProcessAccessMask
//     = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE) then the same
//     wait. SYNCHRONIZE is load-bearing: without it the handle is not
//     waitable and every slice fails instantly (WAIT_FAILED ->
//     StillRunning -> the bounded budget drains in ~20 ms -> false
//     close_refused for a live process). OpenProcess failure (already
//     reaped, access denied) is indistinguishable from a running
//     process we cannot query -> StillRunning (the exit was NOT
//     observed — the same conservative rule as Win32ProcessProbe::isAlive).
//   - nothing to wait on (pid == 0, no handle): StillRunning.
class Win32ProcessWaiter : public core::IProcessWaiter {
 public:
  core::ProcessExitWait waitExit(uint32_t pid, void* process_handle,
                                 uint32_t timeout_ms) override;
};

}  // namespace remotewindows::win32

#endif  // _WIN32

#endif  // RWH_WIN32_CATALOG_WIN32PROCESSWAITER_HPP
