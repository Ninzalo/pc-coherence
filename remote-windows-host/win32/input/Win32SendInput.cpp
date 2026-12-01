
// RW-H-018 (H-INPUT, FR-05 host): the Win32 SendInput adapter.
// See Win32SendInput.hpp for the documented foreground approach and
// scoping. SAFETY: the unit tests never call inject() (construct-only
// smoke via buildInput), so no live input is ever injected into the
// user's interactive session by the test suite.

#include "win32/input/Win32SendInput.hpp"

#include <cstdlib>

#ifdef _WIN32

namespace remotewindows::win32 {
namespace {

// Virtual keys that the input system only handles correctly when the
// KEYEVENTF_EXTENDEDKEY flag is set (the arrow cluster, Home/End/Page
// Up/Page Down, Insert/Delete, the context menu key, the right-hand
// modifiers, and the Windows keys).
bool isExtendedVk(WORD vk) {
  switch (vk) {
    case 0x21:  // VK_PRIOR (Page Up)
    case 0x22:  // VK_NEXT (Page Down)
    case 0x23:  // VK_END
    case 0x24:  // VK_HOME
    case 0x25:  // VK_LEFT
    case 0x26:  // VK_UP
    case 0x27:  // VK_RIGHT
    case 0x28:  // VK_DOWN
    case 0x2D:  // VK_INSERT
    case 0x2E:  // VK_DELETE
    case 0x5B:  // VK_LWIN
    case 0x5C:  // VK_RWIN
    case 0x5D:  // VK_APPS
    case 0xA1:  // VK_RSHIFT
    case 0xA3:  // VK_RCONTROL
    case 0xA4:  // VK_LMENU
    case 0xA5:  // VK_RMENU
      return true;
    default:
      return false;
  }
}

}  // namespace

HWND HwndFromKey(const std::string& hwnd_key) {
  // The token format is an implementation detail of HwndKeyImpl
  // (win32/windows/Win32WindowSource.cpp): "0x" + uppercase hex of the
  // handle value. Malformed tokens yield nullptr (never a wild handle).
  if (hwnd_key.size() < 3 || hwnd_key[0] != '0' ||
      (hwnd_key[1] != 'x' && hwnd_key[1] != 'X'))
    return nullptr;
  char* end = nullptr;
  const unsigned long long value =
      std::strtoull(hwnd_key.c_str() + 2, &end, 16);
  if (end == hwnd_key.c_str() + 2 || *end != '\0') return nullptr;
  return reinterpret_cast<HWND>(static_cast<ULONG_PTR>(value));
}

bool Win32SendInput::buildInput(const core::InputAction& action, INPUT& out) {
  out = INPUT{};  // zero EVERYTHING first (incl. union padding)
  switch (action.kind) {
    case core::InputActionKind::MouseMove:
      out.type = INPUT_MOUSE;
      out.mi.dx = action.norm_x;
      out.mi.dy = action.norm_y;
      out.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
      return true;
    case core::InputActionKind::MouseLeftDown:
      out.type = INPUT_MOUSE;
      out.mi.dx = action.norm_x;
      out.mi.dy = action.norm_y;
      out.mi.dwFlags = MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_ABSOLUTE;
      return true;
    case core::InputActionKind::MouseLeftUp:
      out.type = INPUT_MOUSE;
      out.mi.dx = action.norm_x;
      out.mi.dy = action.norm_y;
      out.mi.dwFlags = MOUSEEVENTF_LEFTUP | MOUSEEVENTF_ABSOLUTE;
      return true;
    case core::InputActionKind::MouseRightDown:
      out.type = INPUT_MOUSE;
      out.mi.dx = action.norm_x;
      out.mi.dy = action.norm_y;
      out.mi.dwFlags = MOUSEEVENTF_RIGHTDOWN | MOUSEEVENTF_ABSOLUTE;
      return true;
    case core::InputActionKind::MouseRightUp:
      out.type = INPUT_MOUSE;
      out.mi.dx = action.norm_x;
      out.mi.dy = action.norm_y;
      out.mi.dwFlags = MOUSEEVENTF_RIGHTUP | MOUSEEVENTF_ABSOLUTE;
      return true;
    case core::InputActionKind::MouseWheel:
      out.type = INPUT_MOUSE;
      out.mi.dx = 0;
      out.mi.dy = 0;  // wheel position is irrelevant (no ABSOLUTE)
      // Protocol wheel_delta is in LINES (positive = up); SendInput
      // wheel mouseData is in units of WHEEL_DELTA (120 per line).
      out.mi.mouseData = static_cast<LONG>(action.wheel_delta) * WHEEL_DELTA;
      out.mi.dwFlags = MOUSEEVENTF_WHEEL;
      return true;
    case core::InputActionKind::KeyDown:
      out.type = INPUT_KEYBOARD;
      out.ki.wVk = action.vk;
      out.ki.dwFlags = KEYEVENTF_KEYDOWN;
      if (isExtendedVk(action.vk)) out.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
      return true;
    case core::InputActionKind::KeyUp:
      out.type = INPUT_KEYBOARD;
      out.ki.wVk = action.vk;
      out.ki.dwFlags = KEYEVENTF_KEYUP;
      if (isExtendedVk(action.vk)) out.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
      return true;
  }
  return false;  // defensive: the portable enum is closed
}

bool Win32SendInput::inject(const core::InputAction& action) {
  INPUT in{};
  if (!buildInput(action, in)) return false;
  return SendInput(1, &in, sizeof(INPUT)) == 1;
}

bool Win32SendInput::bringToFront(const std::string& hwnd_key) {
  HWND target = HwndFromKey(hwnd_key);
  if (!target) return false;  // malformed token: no wild handle, ever
  HWND fg = GetForegroundWindow();
  if (fg == target) return true;  // already foreground: no-op, cheap
  if (SetForegroundWindow(target)) return true;
  // Foreground-lock escalation (documented pattern): attach this
  // thread's input to the current foreground window's thread, set the
  // foreground, detach. In the production interactive-session context
  // the direct call above already succeeds; this covers the case where
  // another process holds the foreground lock.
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

}  // namespace remotewindows::win32

#endif  // _WIN32
