
#include "win32/power/Win32PrivilegeChecker.hpp"

#ifndef _WIN32
#error "Win32PrivilegeChecker is a Windows-only adapter (rwh_win32_power)"
#endif

// Portable core headers must precede the Win32 environment include so
// their guards protect them from win*.h macro collisions (Win32Env.hpp
// list). Win32PrivilegeChecker.hpp already includes the core header;
// keep that order stable.
#include "app/Win32Env.hpp"

namespace remotewindows::win32 {

bool Win32PrivilegeChecker::hasShutdownPrivilege(std::string& error_code) {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(),
                        TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &token)) {
    error_code = "privilege_error:" + std::to_string(::GetLastError());
    return false;
  }
  LUID luid{};
  if (!LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege", &luid)) {
    const DWORD e = ::GetLastError();
    CloseHandle(token);
    error_code = "privilege_error:" + std::to_string(e);
    return false;
  }
  // Enable SE_SHUTDOWN_NAME on the process token. For a token that
  // already has it enabled this is a no-op; for a held-but-disabled
  // token it is the documented enable step (ADR-0004) — it is NOT
  // escalation, because the privilege is already granted to this token.
  TOKEN_PRIVILEGES priv{};
  priv.PrivilegeCount = 1;
  priv.Privileges[0].Luid = luid;
  priv.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  TOKEN_PRIVILEGES ret{};
  DWORD ret_len = sizeof(TOKEN_PRIVILEGES);
  if (!AdjustTokenPrivileges(token, FALSE, &priv, sizeof(TOKEN_PRIVILEGES),
                             &ret, &ret_len)) {
    const DWORD e = ::GetLastError();
    CloseHandle(token);
    if (e == ERROR_NOT_ALL_ASSIGNED) {
      // Insufficient privilege: typed denial. No escalation of any kind
      // is attempted (PROTOCOL §10 / ADR-0004).
      error_code = "privilege_denied";
      return false;
    }
    error_code = "privilege_error:" + std::to_string(e);
    return false;
  }
  // On Vista and later the function returns the updated privilege list:
  // verify the enable actually took effect for our LUID.
  if (ret.PrivilegeCount >= 1 &&
      ret.Privileges[0].Luid.LowPart == luid.LowPart &&
      ret.Privileges[0].Luid.HighPart == luid.HighPart) {
    CloseHandle(token);
    if (ret.Privileges[0].Attributes & SE_PRIVILEGE_ENABLED) return true;
    error_code = "privilege_denied";
    return false;
  }
  // No usable return buffer (legacy semantics): success means enabled.
  CloseHandle(token);
  return true;
}

}  // namespace remotewindows::win32
