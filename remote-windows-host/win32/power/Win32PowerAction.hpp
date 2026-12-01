
#ifndef RWH_WIN32_POWER_ACTION_HPP
#define RWH_WIN32_POWER_ACTION_HPP

// FR-08 / ADR-0004: the documented Win32 power path, behind the portable
// core::PowerExecutor seam:
//   SLEEP    -> SetSuspendState(FALSE, FALSE, FALSE)
//   SHUTDOWN -> InitiateSystemShutdownExW (no force-close, no reboot,
//               planned reason, 10 s grace)
//
// Windows-only. The privilege gate (Win32PrivilegeChecker) MUST have
// passed before this action runs — the adapter (core::PowerController)
// enforces that order, and the gate's AdjustTokenPrivileges step already
// enabled SE_SHUTDOWN_NAME on the process token for
// InitiateSystemShutdownExW.
//
// NO internal retry: each method performs exactly one OS call and
// reports the result (duplicate power actions are dangerous; PROTOCOL
// §10).
//
// SAFETY: NEVER constructed/called from unit tests. Every test uses the
// mock executor — a real call would sleep/shut down the machine that is
// running it, including the build/test runner.

#include <string>

#include "core/power_policy.hpp"

namespace remotewindows::win32 {

struct PowerCallResult {
  bool ok = false;           // the OS call was accepted
  std::string error_code;  // machine stable, e.g. "api_failed:<win32 code>"
};

class Win32PowerAction {
 public:
  // One OS call; no retry. The result code is machine stable.
  PowerCallResult sleep();
  PowerCallResult shutdown();
  // Adapter to the portable seam (core::PowerExecutor). Bind to a
  // Win32PowerAction that outlives the executor.
  core::PowerExecutor executor();
};

}  // namespace remotewindows::win32

#endif
