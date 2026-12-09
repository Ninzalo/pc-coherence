
#ifndef RWH_WIN32_CATALOG_WIN32LAUNCHER_HPP
#define RWH_WIN32_CATALOG_WIN32LAUNCHER_HPP

// RW-H-009 (H-CATALOG): allow-list-validated application launcher (FR-02,
// plan rule 9). WIN32-only: ShellExecuteExW. Implements core::AppLauncher;
// unit-tested only on the Windows runner (NOT RUN on macOS).

#ifdef _WIN32

#include <string>
#include <vector>

#include "core/catalog_service.hpp"

namespace remotewindows::win32 {

// Launches ONLY catalog-resolved targets: Start Menu shortcuts (.lnk)
// and — since HI-BOX-CATALOG-PACKAGED-APPS (#9) — packaged (AppX) apps
// by AUMID. The client never sends paths or commands (FR-02); the
// launcher is an allow-list GATE, not an executor: every validation
// failure returns before ShellExecuteExW / ActivateApplication is
// touched. No arguments, no working-directory overrides, no elevation —
// the catalog record is the unit of launch.
//
// The gate DECISION is portable + unit-tested (core/launch_gate.hpp /
// tests/launch_gate_test.cpp); this adapter enforces the platform
// checks the decision defers to.
//
// Validation order (launch()):
//   0. core::decideLaunchTarget(req) — the portable decision:
//        PACKAGED + well-formed AUMID -> launchPackaged (activation)
//        ".lnk" target               -> the shortcut path below
//        anything else               -> unauthorized, BEFORE any OS
//             call (type<->target consistency: an AUMID under
//             WIN32_SHORTCUT and a path under PACKAGED are refused)
//   1. target ends with ".lnk" (case-insensitive)
//        -> else unauthorized "Launch target is not an allow-listed shortcut"
//   2. path exists as a file (GetFileAttributesW)
//        -> else launch_failed "The launch target no longer exists"
//   3. path is under one of the allowed roots (case-insensitive prefix
//        match on the normalized wide path)
//        -> else the same unauthorized outcome.
// Shortcut success: SHELLEXECUTEINFOW with SEE_MASK_NOCLOSEPROCESS +
// SW_SHOWNORMAL; pid = GetProcessId(hProcess) (0 is possible for some
// launches — pid 0 means unknown, still ok=true); we own and CloseHandle
// the process handle. Packaged success: IApplicationActivationManager::
// ActivateApplication(aumid, NULL, AO_NONE, &pid) — no arguments, no
// options, no process handle (liveness falls back to pid in
// LaunchService::sweep). Failure: launch_failed with a stable generic
// safe_message — never the raw OS error, never the path, never the AUMID.
class Win32Launcher : public core::AppLauncher {
 public:
  // allowed_roots: the allow-list IS the Start Menu. Empty -> per-user
  // %APPDATA%\Microsoft\Windows\Start Menu\Programs + all-users
  // C:\ProgramData\Microsoft\Windows\Start Menu\Programs (same defaults
  // as StartMenuSource).
  explicit Win32Launcher(std::vector<std::wstring> allowed_roots = {});

  core::LaunchOutcome launch(const core::LaunchRequest& req) override;

 private:
  // HI-BOX-CATALOG-PACKAGED-APPS (#9): the PACKAGED activation branch —
  // reached ONLY via decideLaunchTarget == kAllowPackagedActivation
  // (a well-formed AUMID from a host-built catalog record; the wire
  // never carries a target — AGENTS rule 5).
  core::LaunchOutcome launchPackaged(const core::LaunchRequest& req);

  std::vector<std::wstring> allowed_roots_;
};

}  // namespace remotewindows::win32

#endif  // _WIN32

#endif  // RWH_WIN32_CATALOG_WIN32LAUNCHER_HPP
