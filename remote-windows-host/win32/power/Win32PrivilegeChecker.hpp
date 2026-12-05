
#ifndef RWH_WIN32_PRIVILEGE_CHECKER_HPP
#define RWH_WIN32_PRIVILEGE_CHECKER_HPP

// FR-08 / ADR-0004: the Windows implementation of the portable
// core::PrivilegeChecker gate. Checks whether the current process token
// holds SE_SHUTDOWN_NAME (OpenProcessToken + LookupPrivilegeValueW),
// enables it when held-but-disabled (AdjustTokenPrivileges — the
// documented enable step, not an escalation), and reports
// ERROR_NOT_ALL_ASSIGNED as a typed denial ("privilege_denied").
//
// Structure (post-2026-12-04 first-request denial fix): this adapter
// collects RAW facts only (call results, GetLastError, and the
// post-call token state via GetTokenInformation AFTER the enable
// step); the interpretation — PASS / typed denial / internal failure —
// is the portable core::decidePrivilegeCheck (core/
// power_privilege_decision.hpp), deterministically testable on every
// host. The pPreviousPrivileges output of AdjustTokenPrivileges is
// deliberately unused: it carries the PRE-call state, and reading it
// as the result is exactly what wrongly denied the first power
// request per process.
//
// NEVER escalates: no UAC prompt, no runas, no service trick. A token
// without the privilege simply cannot run a typed power action.

#include <string>

#include "core/power_privilege.hpp"

namespace remotewindows::win32 {

class Win32PrivilegeChecker : public core::PrivilegeChecker {
 public:
  bool hasShutdownPrivilege(std::string& error_code) override;
};

}  // namespace remotewindows::win32

#endif
