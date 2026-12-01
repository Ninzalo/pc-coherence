
#ifndef RWH_WIN32_PRIVILEGE_CHECKER_HPP
#define RWH_WIN32_PRIVILEGE_CHECKER_HPP

// FR-08 / ADR-0004: the Windows implementation of the portable
// core::PrivilegeChecker gate. Checks whether the current process token
// holds SE_SHUTDOWN_NAME (OpenProcessToken + LookupPrivilegeValueW),
// enables it when held-but-disabled (AdjustTokenPrivileges — the
// documented enable step, not an escalation), and reports
// ERROR_NOT_ALL_ASSIGNED as a typed denial ("privilege_denied").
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
