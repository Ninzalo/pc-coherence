
#ifndef RWH_WIN32_WINDOWS_WIN32WINDOWRESIZE_HPP
#define RWH_WIN32_WINDOWS_WIN32WINDOWRESIZE_HPP

// WIN32 ONLY (RW-H-020, H-WINDOWS, plan FR-04 "the Host resizes the
// remote window when requested" — host half). The Win32 surface of the
// portable window-resize seam (core/resize_service.hpp,
// IWindowResizeControl): real WM_GETMINMAXINFO / MonitorFromWindow
// bound queries and the real SetWindowPos SIZE-ONLY resize. Compiles
// only on Windows (root CMakeLists: rwh_win32_windows, guarded on
// WIN32; NOT RUN on macOS by design).
//
// SIZE ONLY (documented contract): the resize is SetWindowPos with
// SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE — the window's POSITION
// is NOT changed (the local user's placement is preserved), the
// z-order is not touched, and the foreground is NOT stolen. Only the
// size follows the client's presentation resize (FR-04).
//
// BOUNDS: querySizeBounds reports the platform facts the portable
// service clamps against — the window's minimum tracking size (the
// documented WM_GETMINMAXINFO query: the window's WndProc fills
// MINMAXINFO.ptMinTrackSize) and the work area of the monitor
// containing the window (MonitorFromWindow MONITOR_DEFAULTTONEAREST +
// GetMonitorInfoW rcWork, physical pixels; the app's explicit
// ptMaxTrackSize, when set, further tightens the ceiling). The
// service applies the documented sane floor/ceiling on top (see
// core/resize_service.hpp).
//
// SCOPING: the adapter only ever operates on the HWND the portable
// service resolved from a window_id the registry knows (the service
// rejects unknown window_ids BEFORE any seam call) — it is the paired
// client's resize session, within the trust model (PROTOCOL §6).
// Malformed handle tokens fail the parse BEFORE any Win32 call
// (never a wild handle).
//
// SAFETY: the unit tests never drive this adapter with a valid handle
// token (construct-only smoke: the buildResizePos helper + the
// kResizeFlags contract + malformed-token short-circuits), so no real
// window resize ever reaches the user's interactive session from the
// test suite.

#ifdef _WIN32

#include <cstdint>
#include <string>

// The portable seam header FIRST (its include guards protect it from
// the SDK), then the Win32 environment (HWND, SetWindowPos, ...).
#include "core/resize_service.hpp"
#include "app/Win32Env.hpp"

namespace remotewindows::win32 {

class Win32WindowResize final : public core::IWindowResizeControl {
 public:
  bool querySizeBounds(const std::string& hwnd_key,
                       core::ResizeBounds& out) override;
  bool resizeWindow(const std::string& hwnd_key, uint32_t width_px,
                    uint32_t height_px) override;

  // P4a (D1d secondary finding — ack truthfulness): re-read the
  // window's ACTUALLY-APPLIED size after a resize (GetWindowRect).
  // Under the Per-Monitor v2 manifest (FIX-HOST-DPI-AWARENESS) this
  // is PHYSICAL pixels — the same space SetWindowPos applied and the
  // same space the resize_ack's actual_* fields carry; NO DPI
  // conversion is introduced here (that would re-break the DPI fix).
  // A window that kept its size (a WM_WINDOWPOSCHANGING veto — see
  // resizeWindow) reads back its OWN size: the honest answer the
  // client needs instead of the clamped-request echo. Returns false
  // for a malformed token, a failed query, or a non-positive rect
  // (outputs untouched).
  bool queryAppliedSize(const std::string& hwnd_key, uint32_t& out_width_px,
                        uint32_t& out_height_px) override;

  // The SetWindowPos flags for the documented SIZE-ONLY resize
  // (position unchanged, no z-order change, no activation).
  static constexpr UINT kResizeFlags =
      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE;

  // Construct-only helper (the smoke test + future diagnostics): fill
  // the SetWindowPos parameters for a resize WITHOUT invoking any
  // Win32 call. x/y are the window's current position (documented:
  // IGNORED by SetWindowPos under SWP_NOMOVE — carried for
  // diagnostics only). Returns false for a zero size (defensive —
  // the portable service never sends one).
  struct ResizePos {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    UINT flags = 0;
  };
  static bool buildResizePos(int cur_x, int cur_y, uint32_t width_px,
                             uint32_t height_px, ResizePos& out);
};

}  // namespace remotewindows::win32

#endif  // _WIN32
#endif  // RWH_WIN32_WINDOWS_WIN32WINDOWRESIZE_HPP
