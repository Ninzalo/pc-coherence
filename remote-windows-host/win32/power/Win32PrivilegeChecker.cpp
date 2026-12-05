
#include "win32/power/Win32PrivilegeChecker.hpp"

#ifndef _WIN32
#error "Win32PrivilegeChecker is a Windows-only adapter (rwh_win32_power)"
#endif

// Portable core headers must precede the Win32 environment include so
// their guards protect them from win*.h macro collisions (Win32Env.hpp
// list). Win32PrivilegeChecker.hpp already includes the core header;
// keep that order stable.
#include "app/Win32Env.hpp"

#include <vector>

namespace remotewindows::win32 {

bool Win32PrivilegeChecker::hasShutdownPrivilege(std::string& error_code) {
  // RAW-FACT COLLECTION ONLY. This adapter records what the OS
  // reports (call results + GetLastError + the post-call token
  // state) and defers ALL interpretation to the portable decision
  // component core::decidePrivilegeCheck (core/
  // power_privilege_decision.hpp) — that is where the 2026-12-04
  // first-request denial bug lived, and it is now deterministically
  // testable on every host.
  core::PrivilegeCheckFacts f;
  HANDLE token = nullptr;
  struct TokenCloser {
    HANDLE h;
    ~TokenCloser() {
      if (h) CloseHandle(h);
    }
  };
  if (!OpenProcessToken(GetCurrentProcess(),
                        TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &token)) {
    f.token_api_ok = false;
    f.token_api_error = ::GetLastError();
  } else {
    TokenCloser closer{token};
    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege", &luid)) {
      f.token_api_ok = false;
      f.token_api_error = ::GetLastError();
    } else {
      // Enable SE_SHUTDOWN_NAME on the process token. For a token that
      // already has it enabled this is a no-op; for a held-but-disabled
      // token it is the documented enable step (ADR-0004) — it is NOT
      // escalation, because the privilege is already granted to this
      // token.
      //
      // The pPreviousPrivileges / ReturnLength outputs are
      // intentionally NOT read (nullptr/0). On success they carry the
      // PRE-call state of the adjusted privilege — the old code read
      // them as "the updated privilege list" and so denied the first
      // power request of every host process (2026-12-04 E2E: sleep
      // denied 09:14:43Z / 09:15:44Z, shutdown accepted 09:18:01Z on
      // the second request). The CURRENT state is read separately
      // below, AFTER the call.
      TOKEN_PRIVILEGES priv{};
      priv.PrivilegeCount = 1;
      priv.Privileges[0].Luid = luid;
      priv.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
      const BOOL ok = AdjustTokenPrivileges(
          token, FALSE, &priv, sizeof(TOKEN_PRIVILEGES), nullptr, nullptr);
      if (ok == TRUE) {
        f.adjust_succeeded = true;
        // Re-verification read (defense in depth): the CURRENT
        // (post-call) privilege list via GetTokenInformation. If it
        // contradicts the success above, the decision fails closed
        // (see core/power_privilege_decision.hpp); a read failure
        // leaves the primary decision untouched.
        DWORD needed = 0;
        // First call sizes the buffer (fails with
        // ERROR_INSUFFICIENT_BUFFER and sets `needed`).
        if (GetTokenInformation(token, TokenPrivileges, nullptr, 0, &needed) &&
            needed > 0) {
          std::vector<BYTE> buf(needed);
          DWORD got = 0;
          if (GetTokenInformation(token, TokenPrivileges, buf.data(), needed,
                                  &got)) {
            f.reverify_ok = true;
            const auto* tp =
                reinterpret_cast<const TOKEN_PRIVILEGES*>(buf.data());
            for (DWORD i = 0; i < tp->PrivilegeCount; ++i) {
              if (tp->Privileges[i].Luid.LowPart == luid.LowPart &&
                  tp->Privileges[i].Luid.HighPart == luid.HighPart) {
                f.reverify_present = true;
                f.reverify_enabled =
                    (tp->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) != 0;
                break;
              }
            }
          }
        }
      } else {
        f.adjust_error = ::GetLastError();
      }
      // The token handle is closed by the TokenCloser above.
    }
  }

  // The portable decision interprets the raw facts; the resulting
  // machine-stable code (empty / "privilege_denied" /
  // "privilege_error:<...>") flows unchanged into the session.power
  // audit line (app/SessionAuth.cpp) — its field format is untouched.
  std::string code;
  const core::PrivilegeCheckVerdict v = core::decidePrivilegeCheck(f, code);
  error_code = code;
  return v == core::PrivilegeCheckVerdict::kPass;
}

}  // namespace remotewindows::win32
