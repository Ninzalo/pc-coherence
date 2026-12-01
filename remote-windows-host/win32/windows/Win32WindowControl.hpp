
#ifndef RWH_WIN32_WINDOWS_WIN32WINDOWCONTROL_HPP
#define RWH_WIN32_WINDOWS_WIN32WINDOWCONTROL_HPP

// WIN32 ONLY (RW-H-019, H-WINDOWS, plan Stage 3A source-side
// dismissal + FR-02/FR-03 window management). The Win32 surface of the
// portable window-action seam (core/window_control.hpp,
// IWindowControl): real SetForegroundWindow / ShowWindow / PostMessage
// WM_CLOSE. Compiles only on Windows (root CMakeLists:
// rwh_win32_windows, guarded on WIN32; NOT RUN on macOS by design).
//
// FOREGROUND APPROACH (documented, identical to the RW-H-018 input
// seam win32/input/Win32SendInput.hpp): the production host runs as a
// normal user process in the INTERACTIVE Windows session (the tray
// app), so SetForegroundWindow on a visible top-level window normally
// succeeds. activate() first checks GetForegroundWindow() (a no-op
// when the target is already foreground — the common case while the
// client is actively interacting), then tries the direct
// SetForegroundWindow call, and escalates with the documented
// AttachThreadInput pattern when the foreground-lock rules deny it.
// Residual limitation (NOT RUN context): from a session-0 /
// non-interactive desktop SetForegroundWindow cannot succeed at all —
// the production host is an interactive-session tray app, so the
// limitation does not apply to the shipped product.
//
// SAFE CLOSE (hard rule — see core/window_control.hpp): requestClose
// posts WM_CLOSE and waits a BOUNDED time for the app's decision. The
// application owns the close (its unsaved-data prompt works). The
// adapter NEVER calls DestroyWindow and never terminates the process.
// Documented edge case: Windows may REUSE an HWND value within the
// bounded wait; if that happens the poll can report "refused" for an
// already-closed window — the registry's UUID-keyed window_remove
// (RW-H-017) is the authoritative close signal and corrects the
// client's state, and the hard rule (never force-close) is preserved
// either way.
//
// SCOPING: the adapter only ever operates on the HWND the portable
// service resolved from a window_id the registry knows (the service
// rejects unknown window_ids before any seam call) — it is the paired
// client's window-management session, within the trust model (PROTOCOL
// §6). Malformed handle tokens fail the parse BEFORE any Win32 call
// (never a wild handle).

#ifdef _WIN32

#include <cstdint>
#include <string>

// The portable seam header FIRST (its include guards protect it from
// the SDK), then the Win32 environment (HWND, ShowWindow, ...).
#include "core/window_control.hpp"
#include "app/Win32Env.hpp"

namespace remotewindows::win32 {

// The ShowWindow command for a portable show action (the
// construct-only smoke test asserts these map to the documented
// SW_* commands).
enum class ShowCommand {
  Minimize,  // SW_MINIMIZE
  Restore,   // SW_RESTORE
};

class Win32WindowControl final : public core::IWindowControl {
 public:
  bool activate(const std::string& hwnd_key) override;
  bool minimize(const std::string& hwnd_key) override;
  bool restore(const std::string& hwnd_key) override;
  core::WindowCloseOutcome requestClose(const std::string& hwnd_key,
                                        uint32_t bounded_wait_ms) override;

  // Construct-only helpers (the smoke test + future diagnostics): fill
  // the Win32 call parameters WITHOUT invoking any Win32 window API.
  // buildCloseMessage fills the PostMessageW arguments for the
  // REQUEST_CLOSE post (WM_CLOSE, 0, 0); buildShowCommand returns the
  // ShowWindow command for a show action. Returns false for unknown
  // values (defensive — the portable enums are closed).
  static bool buildCloseMessage(UINT& msg, WPARAM& wparam, LPARAM& lparam);
  static int buildShowCommand(ShowCommand cmd);
};

}  // namespace remotewindows::win32

#endif  // _WIN32
#endif  // RWH_WIN32_WINDOWS_WIN32WINDOWCONTROL_HPP
