
#ifndef RWH_CORE_POWER_PRIVILEGE_HPP
#define RWH_CORE_POWER_PRIVILEGE_HPP

// FR-08 / ADR-0004: the privilege gate for power control. Before the
// Host runs a typed power action its process token must hold
// SE_SHUTDOWN_NAME. Portable interface: the Windows implementation
// (win32/power/Win32PrivilegeChecker) performs the token check and the
// documented enable step; unit tests inject a mock.
//
// The checker NEVER escalates (no UAC prompt, no runas, no service
// trick): a token that does not hold the privilege yields a typed
// denial. Enabling an already-held-but-disabled privilege on the
// process token is not escalation — it is the documented
// AdjustTokenPrivileges step (ADR-0004).

#include <string>

#include "core/power_privilege_decision.hpp"

namespace remotewindows::core {

class PrivilegeChecker {
 public:
  virtual ~PrivilegeChecker() = default;
  // True when SE_SHUTDOWN_NAME is held by the current process token and
  // is (or has just been) enabled. On false, error_code is machine
  // stable: "privilege_denied" (not held / ERROR_NOT_ALL_ASSIGNED) or
  // an internal failure "privilege_error:<win32 code>" (token API
  // failure or other enable-step error) /
  // "privilege_error:reverify" (post-call state contradicted the
  // enable-step success — fail closed). Internal failures are
  // deliberately distinct from the typed denial ("cannot determine"
  // is not "denied"); see power_privilege_decision.hpp.
  virtual bool hasShutdownPrivilege(std::string& error_code) = 0;
};

}  // namespace remotewindows::core

#endif
