
// RW-H-019 (H-WINDOWS, plan Stage 3A source-side dismissal +
// FR-02/FR-03 window management): the Win32 window-action adapter.
// See Win32WindowControl.hpp for the documented foreground approach,
// the SAFE CLOSE contract (PostMessage WM_CLOSE + bounded decision
// wait; NEVER DestroyWindow, never terminate), and the scoping.
// SAFETY: the unit tests never drive this adapter with a valid handle
// token (construct-only smoke: the build* helpers + malformed-token
// short-circuits), so no real window control ever reaches the user's
// interactive session from the test suite.

#include "win32/windows/Win32WindowControl.hpp"

// HI-BOX-WGC-CLOAK-FIX: the DWM cloak-state query (DWMWA_CLOAKED).
#include "win32/windows/Win32DwmCloak.hpp"

#include <chrono>
#include <thread>

#ifndef _WIN32
#error "Win32WindowControl is a Windows-only adapter (rwh_win32_windows)"
#endif

namespace remotewindows::win32 {

namespace {

// Decodes the registry's opaque handle token ("0x1A2B" — the format
// HwndKeyImpl in Win32WindowSource.cpp emits) back to an HWND. Returns
// nullptr for malformed tokens (including the empty string) — never a
// wild handle. (Same parser as win32/input/Win32SendInput.cpp's; each
// Win32 target keeps a local copy so no cross-target dependency is
// introduced — the token format is an implementation detail of
// HwndKeyImpl, documented there.)
HWND HwndFromKey(const std::string& hwnd_key) {
  if (hwnd_key.size() < 3 || hwnd_key[0] != '0' ||
      (hwnd_key[1] != 'x' && hwnd_key[1] != 'X'))
    return nullptr;
  char* end = nullptr;
  const unsigned long long value =
      std::strtoull(hwnd_key.c_str() + 2, &end, 16);
  if (end == hwnd_key.c_str() + 2 || *end != '\0') return nullptr;
  return reinterpret_cast<HWND>(static_cast<ULONG_PTR>(value));
}

// The documented foreground approach (identical to the RW-H-018 input
// seam): no-op when already foreground, direct SetForegroundWindow,
// then the AttachThreadInput foreground-lock escalation.
bool setForeground(HWND target) {
  HWND fg = GetForegroundWindow();
  if (fg == target) return true;  // already foreground: no-op, cheap
  if (SetForegroundWindow(target)) return true;
  // Foreground-lock escalation: attach this thread's input to the
  // current foreground window's thread, set the foreground, detach.
  // In the production interactive-session context the direct call
  // above already succeeds; this covers the case where another process
  // holds the foreground lock.
  const DWORD fg_tid =
      fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
  const DWORD self_tid = GetCurrentThreadId();
  if (fg_tid && fg_tid != self_tid && AttachThreadInput(fg_tid, self_tid, TRUE)) {
    const BOOL ok = SetForegroundWindow(target);
    AttachThreadInput(fg_tid, self_tid, FALSE);
    if (ok) return true;
  }
  return false;
}

}  // namespace

bool Win32WindowControl::buildCloseMessage(UINT& msg, WPARAM& wparam,
                                           LPARAM& lparam) {
  // REQUEST_CLOSE posts exactly one message: WM_CLOSE with zero
  // parameters. The application's window procedure decides what
  // happens (its unsaved-data prompt, if any, is the app's own UI).
  msg = WM_CLOSE;
  wparam = 0;
  lparam = 0;
  return true;
}

int Win32WindowControl::buildShowCommand(ShowCommand cmd) {
  switch (cmd) {
    case ShowCommand::Minimize:
      return SW_MINIMIZE;
    case ShowCommand::Restore:
      return SW_RESTORE;
  }
  return -1;  // defensive: the portable enum is closed
}

bool Win32WindowControl::activate(const std::string& hwnd_key) {
  HWND target = HwndFromKey(hwnd_key);
  if (!target) return false;  // malformed token: no wild handle, ever
  return setForeground(target);
}

bool Win32WindowControl::minimize(const std::string& hwnd_key) {
  HWND target = HwndFromKey(hwnd_key);
  if (!target) return false;  // malformed token: no wild handle, ever
  return ShowWindow(target, buildShowCommand(ShowCommand::Minimize)) !=
         FALSE;
}

bool Win32WindowControl::restore(const std::string& hwnd_key) {
  HWND target = HwndFromKey(hwnd_key);
  if (!target) return false;  // malformed token: no wild handle, ever
  return ShowWindow(target, buildShowCommand(ShowCommand::Restore)) != FALSE;
}

// HI-BOX-WGC-CLOAK-FIX: un-cloak a DWM-cloaked share target. A cloaked
// window is IsWindowVisible=TRUE but NOT composited — WGC delivers 0
// frames against it (the arrived=0 defect). Sequence per attempt:
// restore-if-minimized (SW_RESTORE on a MAXIMIZED window would
// un-maximize it — the user's layout is not ours to change; IsIconic
// gates it) + the documented foreground escalation (setForeground:
// SetForegroundWindow -> AttachThreadInput retry); DWM composites a
// foregrounded window and the cloak lifts. Bounded: 3 attempts, 200 ms
// apart (foreground-lock races settle when the foreground changes);
// the cloak is re-checked between attempts and after the last one.
// Called ONLY from the app layer's dedicated un-cloak worker — never
// the dispatch worker (ShowWindow/SetForegroundWindow cross threads and
// can block on a hung owner: the wedge class).
UncloakOutcome Win32WindowControl::uncloak(const std::string& hwnd_key) {
  HWND target = HwndFromKey(hwnd_key);
  if (!target) return UncloakOutcome::InvalidToken;  // no wild handle
  if (!DwmWindowIsCloaked(target))
    return UncloakOutcome::AlreadyComposited;  // no-op, no state change
  for (int attempt = 0; attempt < 3; ++attempt) {
    if (IsIconic(target)) ShowWindow(target, SW_RESTORE);
    setForeground(target);
    if (!DwmWindowIsCloaked(target)) return UncloakOutcome::Uncloaked;
    if (attempt < 2)
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  return DwmWindowIsCloaked(target) ? UncloakOutcome::StillCloaked
                                    : UncloakOutcome::Uncloaked;
}

core::WindowCloseOutcome Win32WindowControl::requestClose(
    const std::string& hwnd_key, uint32_t bounded_wait_ms) {
  HWND target = HwndFromKey(hwnd_key);
  if (!target) return core::WindowCloseOutcome::Failed;

  UINT msg;
  WPARAM wparam;
  LPARAM lparam;
  if (!buildCloseMessage(msg, wparam, lparam))
    return core::WindowCloseOutcome::Failed;
  // SAFE CLOSE: post WM_CLOSE — the application decides (its own
  // unsaved-data prompt works; the remote user answers it in the
  // mirrored stream). NEVER DestroyWindow, NEVER terminate.
  if (!PostMessageW(target, msg, wparam, lparam))
    return core::WindowCloseOutcome::Failed;

  // Bounded wait for the app's decision (window destruction). An app
  // showing a modal unsaved-data dialog is deliberately NOT blocked:
  // the wait elapses and the result reports "refused" while the window
  // stays visible — the registry's window_remove is the authoritative
  // close signal whenever the app eventually closes (the client keeps
  // its presentation until then, per plan Stage 3A).
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(bounded_wait_ms);
  while (IsWindow(target) && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  return IsWindow(target) ? core::WindowCloseOutcome::Refused
                          : core::WindowCloseOutcome::Closed;
}

}  // namespace remotewindows::win32
