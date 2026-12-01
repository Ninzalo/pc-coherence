
#ifndef RWH_WIN32_INPUT_WIN32SENDINPUT_HPP
#define RWH_WIN32_INPUT_WIN32SENDINPUT_HPP

// WIN32 ONLY (RW-H-018, H-INPUT, FR-05 host). The Win32 surface of the
// portable input-injection seam (core/input_sink.hpp): real
// SetForegroundWindow + SendInput calls. Compiles only on Windows
// (root CMakeLists: rwh_win32_input, guarded on WIN32; NOT RUN on
// macOS by design).
//
// FOREGROUND APPROACH (documented per the FR-05 host task): the
// production host runs as a normal user process in the INTERACTIVE
// Windows session (the tray app), so SetForegroundWindow on a visible
// top-level window normally succeeds. bringToFront() first checks
// GetForegroundWindow() (a no-op when the target is already
// foreground — the common case while the client is actively
// interacting), then tries the direct SetForegroundWindow call. If the
// foreground-lock rules deny it (no recent user input, another
// process holds the lock), it escalates with the documented
// AttachThreadInput pattern: attach this thread's input to the current
// foreground window's thread, set the foreground, detach. Residual
// limitation (NOT RUN context): from a session-0 / non-interactive
// desktop (service context, RDP disconnected) SetForegroundWindow
// cannot succeed at all — injected input then lands on whatever window
// is foreground. The production host is an interactive-session tray
// app, so this limitation does not apply to the shipped product.
//
// SCOPING: injection is scoped to the window the router resolved from
// the client's window_id (the registry only announces
// session-associated windows to the paired client) — it is the paired
// client's KVM session, within the trust model (a paired client is
// trusted to control the desktop; PROTOCOL §6). The sink never
// injects for a window_id the registry does not know (the router
// rejects those before any sink call).

#ifdef _WIN32

#include <string>

// The portable seam header FIRST (its include guards protect it from
// the SDK), then the Win32 environment (HWND, SendInput, ...).
#include "core/input_sink.hpp"
#include "app/Win32Env.hpp"

// The Windows documentation references KEYEVENTF_KEYDOWN (the "key
// down" bit of KEYBDINPUT.dwFlags) but the installed SDK does not
// define the macro — verified byte-level against
// 10.0.26100.0\um\WinUser.h (only KEYEVENTF_EXTENDEDKEY / KEYUP /
// UNICODE / SCANCODE are #defined). Documented value: 0x4000. Guarded
// so the adapter and the smoke test share one source of truth.
#ifndef KEYEVENTF_KEYDOWN
#define KEYEVENTF_KEYDOWN 0x4000
#endif

namespace remotewindows::win32 {

// Decodes the registry's opaque handle token ("0x1A2B" — the format
// Win32WindowSource::HwndKey emits) back to an HWND. Returns nullptr
// for malformed tokens (including the empty string).
HWND HwndFromKey(const std::string& hwnd_key);

class Win32SendInput final : public core::ISendInputSink {
 public:
  bool bringToFront(const std::string& hwnd_key) override;
  bool inject(const core::InputAction& action) override;

  // Construct-only helper (the smoke test + future diagnostics):
  // fills `out` from a mapped action WITHOUT calling SendInput.
  // `out` is zeroed first. Returns false for an unknown action kind
  // (the portable enum is closed, so this is defensive).
  static bool buildInput(const core::InputAction& action, INPUT& out);
};

}  // namespace remotewindows::win32

#endif  // _WIN32
#endif  // RWH_WIN32_INPUT_WIN32SENDINPUT_HPP
