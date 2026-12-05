
#ifndef RWH_CORE_POWER_PRIVILEGE_DECISION_HPP
#define RWH_CORE_POWER_PRIVILEGE_DECISION_HPP

// FR-08 / ADR-0004: the PORTABLE decision component behind the
// SE_SHUTDOWN_NAME gate. The Windows adapter (win32/power/
// Win32PrivilegeChecker) collects RAW facts only — the
// AdjustTokenPrivileges return + GetLastError, and the CURRENT
// (post-call) privilege state read via GetTokenInformation
// (TOKEN_PRIVILEGES) AFTER the enable step; this component
// interprets them into the typed decision.
//
// Why the decision lives here and not in the adapter: the 2026-12-04
// first-request denial (user E2E — 'sleep' denied, 'shutdown' accepted)
// was exactly an adapter-side state misread: the old code read the
// pPreviousPrivileges/ReturnLength outputs of AdjustTokenPrivileges —
// the PRE-call state — as "the updated privilege list", so a token
// that HOLDS the privilege but has it disabled (the normal state of
// SeShutdownPrivilege before first use) was reported privilege_denied
// on the FIRST power request of every host process, while the first
// call's enable side effect made the SECOND request pass. That bug
// lives in Win32 adapter code, which the portable test suite cannot
// execute — so the decision is portable and deterministically testable
// from raw facts, and the adapter is reduced to raw-fact collection.
//
// Decision rules (machine-stable error codes, see core/
// power_privilege.hpp):
//   - token API failure before the enable step (OpenProcessToken /
//     LookupPrivilegeValueW): INTERNAL, "privilege_error:<win32 code>"
//   - AdjustTokenPrivileges TRUE: PASS — the privilege is present on
//     this token and the enable step (or finding it already enabled)
//     is authoritative. Defense in depth: if the post-call
//     GetTokenInformation read SUCCEEDED and shows the privilege not
//     enabled, FAIL CLOSED with INTERNAL "privilege_error:reverify" —
//     a contradiction is never treated as a pass. A post-call read
//     FAILURE is not a contradiction; the primary decision (the
//     AdjustTokenPrivileges result) stands.
//   - AdjustTokenPrivileges FALSE + ERROR_NOT_ALL_ASSIGNED (1300):
//     DENIED, "privilege_denied" — the privilege is genuinely absent
//     from this token (the typed denial the client can act on).
//   - AdjustTokenPrivileges FALSE + any other error: INTERNAL,
//     "privilege_error:<win32 code>" — "cannot determine" is a
//     distinct outcome and is NOT conflated with "denied".
//
// No escalation anywhere (no UAC prompt, no runas, no service trick).

#include <cstdint>
#include <string>

namespace remotewindows::core {

// ERROR_NOT_ALL_ASSIGNED (winerror.h) as a portable constant so the
// decision never needs the Win32 headers.
inline constexpr uint32_t kErrorNotAllAssigned = 1300;

// RAW facts collected by the platform adapter, in call order. The
// adapter records what the OS reported; it does not interpret it.
struct PrivilegeCheckFacts {
  bool token_api_ok = true;      // OpenProcessToken + LookupPrivilegeValueW
  uint32_t token_api_error = 0;  // GetLastError when !token_api_ok
  bool adjust_succeeded = false; // AdjustTokenPrivileges returned TRUE
  uint32_t adjust_error = 0;     // GetLastError when !adjust_succeeded
  bool reverify_ok = false;      // post-call GetTokenInformation
                                 // (TokenPrivileges) succeeded
  bool reverify_present = false; // the LUID appears in the post-call
                                 // snapshot
  bool reverify_enabled = false; // ...and with SE_PRIVILEGE_ENABLED set
};

enum class PrivilegeCheckVerdict {
  kPass = 1,      // proceed: SE_SHUTDOWN_NAME held and enabled
  kDenied = 2,    // typed denial: the token lacks the privilege
  kInternal = 3,  // cannot determine / contradiction: stable internal code
};

// Pure decision: raw facts in, typed verdict + machine-stable
// error_code out (error_code empty on kPass). Deterministic — no
// platform calls, no time dependence.
inline PrivilegeCheckVerdict decidePrivilegeCheck(
    const PrivilegeCheckFacts& f, std::string& error_code) {
  if (!f.token_api_ok) {
    // The token could not even be opened/queried: an internal
    // failure, never a "denied" (the token state is simply unknown).
    error_code = "privilege_error:" + std::to_string(f.token_api_error);
    return PrivilegeCheckVerdict::kInternal;
  }
  if (f.adjust_succeeded) {
    if (f.reverify_ok && !f.reverify_enabled) {
      // Fail closed: the enable step reported success but the
      // post-call token state contradicts it. Distinct from
      // "privilege_denied" — this is "cannot determine", and the
      // error code surfaces in the session.power audit line.
      error_code = "privilege_error:reverify";
      return PrivilegeCheckVerdict::kInternal;
    }
    // Primary decision: the AdjustTokenPrivileges result is
    // authoritative. A failed post-call re-read (reverify_ok ==
    // false) does not override it.
    return PrivilegeCheckVerdict::kPass;
  }
  if (f.adjust_error == kErrorNotAllAssigned) {
    // The privilege is genuinely absent from this token: the typed
    // denial (ERROR_NOT_ALL_ASSIGNED). No escalation of any kind
    // (PROTOCOL §10 / ADR-0004).
    error_code = "privilege_denied";
    return PrivilegeCheckVerdict::kDenied;
  }
  // Any other failure of the enable step: internal failure with the
  // OS error, NOT a denial.
  error_code = "privilege_error:" + std::to_string(f.adjust_error);
  return PrivilegeCheckVerdict::kInternal;
}

}  // namespace remotewindows::core

#endif
