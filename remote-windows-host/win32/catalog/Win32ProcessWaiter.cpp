
#include "win32/catalog/Win32ProcessWaiter.hpp"

#ifdef _WIN32

#include "app/Win32Env.hpp"  // <windows.h> pin + SDK macro undefs

namespace remotewindows::win32 {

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
    // Fallback by pid. OpenProcess failure (already reaped, access
    // denied) is indistinguishable from a running process we cannot
    // query -> StillRunning (the exit was NOT observed; conservative,
    // the same rule as Win32ProcessProbe::isAlive).
    h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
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
