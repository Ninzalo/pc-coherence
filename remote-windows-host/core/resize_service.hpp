
#ifndef RWH_CORE_RESIZE_SERVICE_HPP
#define RWH_CORE_RESIZE_SERVICE_HPP

// RW-H-020 (H-WINDOWS, plan FR-04 "the Client resizes the presentation;
// the Host resizes the remote window when requested" — host half):
// portable window-resize service.
//
// Turns one protocol ResizeRequest (window_id + client_width_px +
// client_height_px) into one typed protocol ResizeAck, resizing ONLY
// the window the live window registry knows for that window_id (the
// same opaque-token resolution the input router and window-action
// service use, RW-H-018/019 — unknown -> typed not_found, NEVER a
// wild handle):
//
//   * SIZE ONLY: the window's position is NOT changed (the Win32
//     adapter uses SetWindowPos with SWP_NOMOVE; no z-order change, no
//     activation — SWP_NOZORDER | SWP_NOACTIVATE). The local user's
//     window placement is preserved; only the size follows the
//     client's presentation resize.
//   * CLAMP (the chosen documented behavior — clamp, not reject): a
//     requested size outside [min, max] is clamped to the bounds and
//     the clamp result is what gets APPLIED (the platform call).
//     Rationale: a presentation resize that exceeds the source's
//     possible range should land at the closest possible source size
//     (the client then follows the re-announced source geometry,
//     RW-H-017) rather than hard-fail. A ZERO dimension is rejected
//     (typed "invalid_size", nothing executed) — the wire validation
//     (invalid_dimensions) already drops such requests; the check is
//     defensive for direct service calls.
//   * ACK TRUTHFULNESS (P4a, D1d secondary finding): the ack does NOT
//     echo the clamped request — after the platform resize the service
//     RE-READS the window's actually-applied rect through the seam
//     (queryAppliedSize) and reports THAT in actual_width_px /
//     actual_height_px ("Actual source dimensions after the
//     operation"). The window's own state is the source of truth: a
//     WM_WINDOWPOSCHANGING veto or a platform constraint snap is
//     honestly reported (the client then follows the re-announced
//     geometry, RW-H-017). In the normal case the re-read equals the
//     clamp result; a FAILED re-read falls back to the clamped request
//     (documented in handle() — a successful resize is never turned
//     into a reported failure by an unverifiable re-read).
//   * BOUNDS: min = max(the window's minimum tracking size as the
//     platform reports it, the documented 64x64 floor); max = min(the
//     work area of the monitor containing the window as the platform
//     reports it, the documented 38400x38400 ceiling — the wire's
//     kMaxDim, "not absurd"). The platform facts come through the
//     injected seam (querySizeBounds); a failed/empty query falls back
//     to the floor/ceiling.
//   * MINIMIZED window: the resize IS applied while the window is
//     minimized (SetWindowPos succeeds on a minimized window and
//     updates its RESTORE size) and the new size takes effect when the
//     window is next restored. The host NEVER auto-restores: a remote
//     resize must not un-minimize the window for the local user. The
//     ack reports ok + the size that applies on restore.
//   * MAXIMIZED window: the explicit size takes effect immediately —
//     the window leaves the maximized state (the documented Win32
//     behavior of an explicit SetWindowPos size on a maximized
//     window).
//   * EMISSION: the registry's EXISTING geometry-change detection
//     (the WinEvent LOCATIONCHANGE hook — SetWindowPos fires it — and
//     the 2 s reconciliation-scan backstop, RW-H-017) picks up the new
//     size and the app layer emits the updated geometry to the paired
//     clients (the documented re-announce workaround — the wire
//     window_update kind stays unused; every Update is a re-sent
//     window_announce).
//
// PORTABLE: no platform headers. The platform operations are injected
// through IWindowResizeControl (Win32: win32/windows/Win32WindowResize;
// tests: a recording fake).

#include <cstdint>
#include <string>

#include "core/protocol_types.hpp"
#include "core/window_registry.hpp"

namespace remotewindows::core {

// The size bounds the platform reports for a window (physical pixels):
// the minimum tracking size (the window frame will not allow smaller)
// and the maximum size (the work area of the monitor containing the
// window). Zero = "not reported" (the portable service substitutes its
// documented floor/ceiling for that dimension).
struct ResizeBounds {
  uint32_t min_width_px = 0;
  uint32_t min_height_px = 0;
  uint32_t max_width_px = 0;
  uint32_t max_height_px = 0;
};

// The platform window-resize seam (the same seam contract as
// IWindowControl, core/window_control.hpp). `hwnd_key` is the
// registry's opaque handle token (never a raw handle; a malformed
// token must fail BEFORE any platform call — never a wild handle).
// All methods must be thread-safe (one worker thread per signaling
// connection may dispatch concurrently) and must return without
// blocking for unbounded time.
class IWindowResizeControl {
 public:
  virtual ~IWindowResizeControl() = default;

  // Report the platform size bounds for the window (see
  // ResizeBounds). Returns false for a malformed token or a failed
  // platform query (the service then uses its documented
  // floor/ceiling).
  virtual bool querySizeBounds(const std::string& hwnd_key,
                               ResizeBounds& out) = 0;

  // Resize the window to (width_px, height_px) — SIZE ONLY (the
  // position is unchanged; no z-order change, no activation; see the
  // header for the SWP_* contract). Returns false for a malformed
  // token or a failed platform call.
  virtual bool resizeWindow(const std::string& hwnd_key, uint32_t width_px,
                            uint32_t height_px) = 0;

  // P4a (D1d secondary finding — ACK TRUTHFULNESS): re-read the
  // window's ACTUALLY-APPLIED size AFTER a resizeWindow call and
  // report it in PHYSICAL pixels — the same space the wire request
  // lives in post-DPI-fix and the space the resize_ack's
  // actual_width_px / actual_height_px fields carry (the Win32
  // adapter reads GetWindowRect, which is physical under the
  // Per-Monitor v2 manifest; NO conversion may be introduced here —
  // that would re-break the DPI fix). The service reports THIS rect
  // on the ack instead of echoing the clamped request, so a
  // WM_WINDOWPOSCHANGING veto or a platform constraint snap is
  // honestly reported: the window's own state is the source of truth
  // (the same principle the registry geometry observation follows,
  // RW-H-017). Returns false for a malformed token or a failed
  // platform query (outputs untouched — the service then falls back
  // to the clamped request, documented in handle()). Must be
  // thread-safe like the rest of the seam.
  virtual bool queryAppliedSize(const std::string& hwnd_key,
                                uint32_t& out_width_px,
                                uint32_t& out_height_px) = 0;
};

// The window-resize service (the host half of FR-04). Stateless and
// thread-safe: every public method may be called from any thread (the
// per-connection signaling workers). `registry` and `control` must
// outlive the service (a null `control` reports "not_implemented" —
// the legacy placeholder behavior).
class WindowResizeService {
 public:
  struct Config {
    // Documented sane FLOOR: no window smaller than this (physical
    // pixels), even when the platform reports a smaller (or no)
    // minimum tracking size. 64x64 keeps any window usable (it can
    // still be moved/closed and its content re-sized by the app).
    uint32_t floor_min_width_px;
    uint32_t floor_min_height_px;
    // Documented sane CEILING: no window larger than this (physical
    // pixels) — the wire's kMaxDim (protocol v0.1.0 validation bound).
    uint32_t ceiling_max_width_px;
    uint32_t ceiling_max_height_px;
    // Defaults live in the constructor, not in member initializers:
    // an in-class default argument (Config config = {} below) cannot
    // see NSDMIs of a nested type (complete-class context — the same
    // trap WindowActionService::Config documents).
    Config()
        : floor_min_width_px(64), floor_min_height_px(64),
          ceiling_max_width_px(38400), ceiling_max_height_px(38400) {}
  };

  WindowResizeService(const WindowRegistry* registry,
                      IWindowResizeControl* control, Config config = {});

  // Handle one client resize_request. `paired` mirrors the caller
  // session's pairing state (PROTOCOL §6: pairing IS the
  // authorization — unpaired requests are DENIED and NOTHING is
  // executed). Returns the typed ResizeAck to send back (window_id
  // echoed). Result semantics:
  //   ok          -> ok=true, error_code empty, actual_width_px /
  //                  actual_height_px = the ACTUALLY-APPLIED size
  //                  (re-read through the seam after the platform
  //                  resize — P4a ack truthfulness; normally the
  //                  post-clamp size, the real rect when the window
  //                  kept a different one; the clamped request only
  //                  as the documented fallback when the re-read
  //                  fails)
  //   not_paired  -> ok=false, error_code "not_paired"
  //   invalid     -> ok=false, error_code "invalid_size" (a zero
  //                  dimension — defensive; the wire validation
  //                  rejects it first)
  //   not_found   -> ok=false, error_code "not_found" (the window_id
  //                  is unknown to the registry — nothing is
  //                  executed, never a wild handle)
  //   failed      -> ok=false, error_code "resize_failed" (the
  //                  platform resize call failed)
  //   not_impl    -> ok=false, error_code "not_implemented" (no seam
  //                  injected — legacy placeholder)
  protocol::ResizeAck handle(const protocol::ResizeRequest& req,
                             bool paired) const;

 private:
  const WindowRegistry* registry_;
  IWindowResizeControl* control_;
  Config config_;
};

}  // namespace remotewindows::core

#endif  // RWH_CORE_RESIZE_SERVICE_HPP
