
#ifndef RWH_CORE_POWER_SERVICE_HPP
#define RWH_CORE_POWER_SERVICE_HPP

// FR-08: the SYSTEM_POWER_REQUEST adapter. Turns one protocol
// SystemPowerRequest into one typed SystemPowerResult.
//
// Platform-independent: the OS power layer (PowerExecutor) and the
// privilege gate (PrivilegeChecker) are injected. Production wiring on
// Windows provides the real Win32 implementations (win32/power/); unit
// tests provide mocks — NO test path can reach a real
// SetSuspendState/InitiateSystemShutdownExW.
//
// Contract (ADR-0004 / PROTOCOL §10):
//   - only SLEEP or SHUTDOWN reach the executor (any other value ->
//     DENIED "invalid_enum", no side effects);
//   - the privilege gate runs BEFORE the executor (insufficient
//     SE_SHUTDOWN_NAME -> DENIED "privilege_denied", the executor is
//     NOT invoked and nothing escalates);
//   - NO auto-retry: one request = at most one executor invocation
//     (duplicate power actions are dangerous);
//   - ACCEPTED means the OS call was accepted — never that the system
//     is already off/asleep.

#include <cstdint>

#include "core/power_privilege.hpp"
#include "core/power_policy.hpp"
#include "core/protocol_types.hpp"

namespace remotewindows::core {

class PowerService {
 public:
  struct Config {
    PowerExecutor executor;                // OS layer (mock in tests)
    PrivilegeChecker* privilege = nullptr;  // nullptr = no gate (legacy)
  };
  explicit PowerService(Config cfg);
  // `paired` mirrors the caller session's pairing state. In protocol
  // v0.1.0 pairing IS the power authorization (PROTOCOL §6), so it
  // feeds both the paired and the authorized gate.
  protocol::SystemPowerResult handleRequest(protocol::PowerAction action,
                                            bool paired);
  // Count of requests handled (each counted once, exactly like the
  // underlying controller; a failed request is not retried internally).
  uint32_t requestCount() const;

 private:
  PowerController controller_;
};

}  // namespace remotewindows::core

#endif
