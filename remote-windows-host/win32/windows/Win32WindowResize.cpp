
// RW-H-020 (H-WINDOWS, plan FR-04 host half): the Win32 window-resize
// adapter. See Win32WindowResize.hpp for the documented SIZE-ONLY
// contract (SetWindowPos SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE),
// the bounds queries, the scoping, and the SAFETY contract (the unit
// tests only ever feed malformed tokens / construct-only helpers —
// no real window resize ever reaches the user's interactive session
// from the test suite).

#include "win32/windows/Win32WindowResize.hpp"

#include <algorithm>  // std::min
#include <cstdlib>    // std::strtoull

#ifndef _WIN32
#error "Win32WindowResize is a Windows-only adapter (rwh_win32_windows)"
#endif

namespace remotewindows::win32 {

namespace {

// Decodes the registry's opaque handle token ("0x1A2B" — the format
// HwndKeyImpl in Win32WindowSource.cpp emits) back to an HWND. Returns
// nullptr for malformed tokens (including the empty string) — never a
// wild handle. (Same "0x"+hex format as win32/windows/Win32WindowControl.cpp's
// and win32/input/Win32SendInput.cpp's parsers, each a local copy so no
// cross-target dependency is introduced — the token format is an
// implementation detail of HwndKeyImpl, documented there. PLUS an
// explicit sign rejection here: std::strtoull ACCEPTS a leading '-'
// and would wrap "0x-1" to ULLONG_MAX — a wild handle. HwndKeyImpl
// never emits a sign, so a signed token is malformed by definition.)
HWND HwndFromKey(const std::string& hwnd_key) {
  if (hwnd_key.size() < 3 || hwnd_key[0] != '0' ||
      (hwnd_key[1] != 'x' && hwnd_key[1] != 'X'))
    return nullptr;
  const char* hex = hwnd_key.c_str() + 2;
  if (*hex == '-' || *hex == '+') return nullptr;  // signed: malformed
  char* end = nullptr;
  const unsigned long long value = std::strtoull(hex, &end, 16);
  if (end == hex || *end != '\0') return nullptr;
  return reinterpret_cast<HWND>(static_cast<ULONG_PTR>(value));
}

}  // namespace

bool Win32WindowResize::buildResizePos(int cur_x, int cur_y,
                                       uint32_t width_px, uint32_t height_px,
                                       ResizePos& out) {
  if (width_px == 0 || height_px == 0) return false;  // defensive
  out.x = cur_x;  // ignored by SetWindowPos under SWP_NOMOVE
  out.y = cur_y;  // ignored by SetWindowPos under SWP_NOMOVE
  out.width = static_cast<int>(width_px);
  out.height = static_cast<int>(height_px);
  out.flags = kResizeFlags;
  return true;
}

bool Win32WindowResize::querySizeBounds(const std::string& hwnd_key,
                                        core::ResizeBounds& out) {
  HWND target = HwndFromKey(hwnd_key);
  if (!target) return false;  // malformed token: no wild handle, ever

  out = {};

  // Minimum tracking size, queried the documented way: send the
  // window's WndProc WM_GETMINMAXINFO and read ptMinTrackSize back
  // (the default handler fills it from the window class's minimum
  // size; an app WndProc may set its own). A non-positive component
  // means "no explicit constraint" -> 0 here (the portable layer
  // then applies its documented 64x64 floor). ptMaxTrackSize is the
  // app's explicit maximum (also negative = unlimited) and further
  // tightens the ceiling below.
  MINMAXINFO mmi{};
  SendMessageW(target, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&mmi));
  if (mmi.ptMinTrackSize.x > 0)
    out.min_width_px = static_cast<uint32_t>(mmi.ptMinTrackSize.x);
  if (mmi.ptMinTrackSize.y > 0)
    out.min_height_px = static_cast<uint32_t>(mmi.ptMinTrackSize.y);

  // Maximum size: the work area of the monitor containing the window
  // (physical pixels). A window that spans monitors is bounded by the
  // monitor it is most associated with (MONITOR_DEFAULTTONEAREST).
  HMONITOR mon = MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
  if (mon) {
    MONITORINFO mi{sizeof(MONITORINFO)};
    if (GetMonitorInfoW(mon, &mi)) {
      out.max_width_px = static_cast<uint32_t>(mi.rcWork.right -
                                               mi.rcWork.left);
      out.max_height_px = static_cast<uint32_t>(mi.rcWork.bottom -
                                                mi.rcWork.top);
    }
  }
  if (mmi.ptMaxTrackSize.x > 0 && out.max_width_px > 0)
    out.max_width_px = std::min(
        out.max_width_px, static_cast<uint32_t>(mmi.ptMaxTrackSize.x));
  if (mmi.ptMaxTrackSize.y > 0 && out.max_height_px > 0)
    out.max_height_px = std::min(
        out.max_height_px, static_cast<uint32_t>(mmi.ptMaxTrackSize.y));
  return true;
}

bool Win32WindowResize::resizeWindow(const std::string& hwnd_key,
                                     uint32_t width_px, uint32_t height_px) {
  HWND target = HwndFromKey(hwnd_key);
  if (!target) return false;  // malformed token: no wild handle, ever

  // The current window position is carried through (ignored by
  // SetWindowPos under SWP_NOMOVE — the position is NOT changed).
  RECT rc{};
  if (!GetWindowRect(target, &rc)) return false;
  ResizePos pos;
  if (!buildResizePos(rc.left, rc.top, width_px, height_px, pos))
    return false;
  // SIZE ONLY: SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE (no
  // position change, no z-order change, no foreground steal). If the
  // application vetoes the size via WM_WINDOWPOSCHANGING, the window
  // keeps its own size — the registry's geometry observation (the
  // reconciliation scan / LOCATIONCHANGE, RW-H-017) is the source of
  // truth the clients follow.
  return SetWindowPos(target, nullptr, pos.x, pos.y, pos.width, pos.height,
                      pos.flags) != FALSE;
}

bool Win32WindowResize::queryAppliedSize(const std::string& hwnd_key,
                                         uint32_t& out_width_px,
                                         uint32_t& out_height_px) {
  HWND target = HwndFromKey(hwnd_key);
  if (!target) return false;  // malformed token: no wild handle, ever

  // P4a (D1d secondary finding — ack truthfulness): the rect the
  // window ACTUALLY has, re-read after SetWindowPos. Under the
  // Per-Monitor v2 manifest (FIX-HOST-DPI-AWARENESS) GetWindowRect
  // returns PHYSICAL pixels — the same space SetWindowPos applied
  // and the same space the resize_ack's actual_* fields carry. NO
  // DPI conversion is introduced here (that would re-virtualize the
  // coordinates and re-break the DPI fix). A window that kept its
  // size (a WM_WINDOWPOSCHANGING veto — see resizeWindow) reads back
  // its OWN size: the honest answer the portable service reports on
  // the ack instead of the clamped-request echo (the registry's
  // geometry observation remains the source of truth the clients
  // follow for the re-announce, RW-H-017).
  RECT rc{};
  if (!GetWindowRect(target, &rc)) return false;
  const int width = rc.right - rc.left;
  const int height = rc.bottom - rc.top;
  if (width <= 0 || height <= 0) return false;  // defensive: never 0
  out_width_px = static_cast<uint32_t>(width);
  out_height_px = static_cast<uint32_t>(height);
  return true;
}

}  // namespace remotewindows::win32
