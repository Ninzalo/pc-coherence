
#include "win32/power/Win32PowerAction.hpp"

#ifndef _WIN32
#error "Win32PowerAction is a Windows-only adapter (rwh_win32_power)"
#endif

// Portable core headers must precede the Win32 environment include so
// their guards protect them from win*.h macro collisions (Win32Env.hpp
// list). Win32PowerAction.hpp already includes the core header; keep
// that order stable.
#include "app/Win32Env.hpp"

// SDK 10.0.26100 note (plan rule 2, verified on the runner 2026-12-01):
// <power.h> (the documented home of SetSuspendState in older SDKs) was
// REMOVED — SetSuspendState is now declared in <powrprof.h> (checked
// against the installed SDK: um\powrprof.h). powrprof.h is guarded and
// safe to include on both old and new SDKs.
#include <powrprof.h>

// SDK 10.0.26100 note (plan rule 2, verified on the runner 2026-12-01):
// the documented SHTDN_REASON_* shutdown-reason constants (winnt.h per
// MSDN) are ABSENT from this SDK (searched um\ and shared\ — not found).
// Define the three documented values locally, guarded so a future SDK
// that declares them wins (same pattern as the SLGP_* defines in
// win32/catalog/Win32Launcher.cpp).
#ifndef SHTDN_REASON_PLANNED
#define SHTDN_REASON_PLANNED 0x80000000L
#endif
#ifndef SHTDN_REASON_MAJOR_OTHER
#define SHTDN_REASON_MAJOR_OTHER 0x00000400L
#endif
#ifndef SHTDN_REASON_MINOR_MAINTENANCE
#define SHTDN_REASON_MINOR_MAINTENANCE 0x00000007L
#endif

namespace remotewindows::win32 {

namespace {

std::string apiFailedCode() {
  return "api_failed:" + std::to_string(::GetLastError());
}

// SLEEP: the documented API. hibernate=FALSE, forceCritical=FALSE,
// wakeWhenSuspended=FALSE (PROTOCOL: typed sleep, no extra semantics).
// Documented quirk (SetSuspendState, MSDN): the call may return FALSE
// while the state transition is still being initiated; a FALSE with
// GetLastError()==ERROR_SUCCESS is therefore treated as accepted.
PowerCallResult sleepCall() {
  PowerCallResult r;
  const BOOL ok = SetSuspendState(FALSE, FALSE, FALSE);
  const DWORD e = ::GetLastError();
  r.ok = (ok == TRUE) || (ok == FALSE && e == ERROR_SUCCESS);
  if (!r.ok) r.error_code = apiFailedCode();
  return r;
}

// SHUTDOWN: the documented API (InitiateSystemShutdownExW):
//   - lpMachineName  = nullptr (this machine)
//   - lpMessage      = fixed, static, secret-free
//   - uTimeout       = 10 s grace
//   - bForceApps     = FALSE  (shutdown never force-closes apps by
//                           default — PROTOCOL §10; a future force flag
//                           would require a protocol change, ADR-0004)
//   - bReboot        = FALSE
//   - dwReason       = planned (shutdown-event-tracker logging)
//
// SDK 10.0.26100 note (plan rule 2, verified on the runner 2026-12-01):
// this SDK declares lpMessage as NON-CONST LPWSTR (winreg.h:1505, unlike
// the documented const-correct signature), so a string literal does not
// compile under /Zc:strictStrings. Pass a mutable buffer instead; the
// buffer outlives the call.
PowerCallResult shutdownCall() {
  PowerCallResult r;
  // Non-const array (not a string literal): this SDK's lpMessage is a
  // non-const LPWSTR (see the note above).
  wchar_t msg[] = L"RemoteWindows Host: shutdown requested by a paired client";
  const BOOL ok = InitiateSystemShutdownExW(
      nullptr,
      msg,
      10, FALSE, FALSE,
      SHTDN_REASON_PLANNED | SHTDN_REASON_MAJOR_OTHER |
          SHTDN_REASON_MINOR_MAINTENANCE);
  r.ok = (ok == TRUE);
  if (!r.ok) r.error_code = apiFailedCode();
  return r;
}

}  // namespace

PowerCallResult Win32PowerAction::sleep() { return sleepCall(); }

PowerCallResult Win32PowerAction::shutdown() { return shutdownCall(); }

core::PowerExecutor Win32PowerAction::executor() {
  Win32PowerAction* self = this;
  core::PowerExecutor ex;
  ex.execute = [self](core::PowerAction action, std::string& error_code) {
    // Exactly one OS call per request — the adapter never retries
    // (duplicate power actions are dangerous; ADR-0004).
    const PowerCallResult r =
        (action == core::PowerAction::SLEEP) ? self->sleep() : self->shutdown();
    error_code = r.error_code;
    return r.ok;
  };
  return ex;
}

}  // namespace remotewindows::win32
