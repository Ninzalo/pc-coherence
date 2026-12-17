
// RW-H-020 (H-WINDOWS, plan FR-04 host half): the portable
// window-resize service. See core/resize_service.hpp for the
// documented SIZE-ONLY / CLAMP / ack-truthfulness (P4a) / bounds /
// minimized / maximized / emission semantics.

#include "core/resize_service.hpp"

#include <algorithm>
#include <optional>

namespace remotewindows::core {

namespace {

// User-safe, machine-stable descriptions are not carried on the wire
// for resize_ack (the v0.1.0 type has ok + error_code only — no
// safe_message field); the error codes below are the stable set the
// audit log and the client branch on.

}  // namespace

WindowResizeService::WindowResizeService(const WindowRegistry* registry,
                                         IWindowResizeControl* control,
                                         Config config)
    : registry_(registry), control_(control), config_(config) {}

protocol::ResizeAck WindowResizeService::handle(
    const protocol::ResizeRequest& req, bool paired) const {
  protocol::ResizeAck r;
  r.window_id = req.window_id;

  // PROTOCOL §6: pairing IS the authorization. Unpaired requests are
  // DENIED and NOTHING is executed (no seam call at all).
  if (!paired) {
    r.ok = false;
    r.error_code = "not_paired";
    return r;
  }

  // Legacy placeholder (no seam injected — e.g. a pre-wiring harness):
  // keep the pre-RW-H-020 paired behavior byte-identical.
  if (!control_) {
    r.ok = false;
    r.error_code = "not_implemented";
    return r;
  }

  // A zero dimension is a REJECT (documented: clamp-vs-reject). The
  // wire validation (invalid_dimensions) already drops such requests;
  // this check is defensive for direct service calls. Nothing is
  // executed.
  if (req.client_width_px == 0 || req.client_height_px == 0) {
    r.ok = false;
    r.error_code = "invalid_size";
    return r;
  }

  // Target resolution: window_id (durable UUID) -> live registry
  // record (the same opaque-token source the input router and the
  // window-action service use). Unknown -> typed not_found; the
  // service NEVER acts on a wild handle — and nothing (not even a
  // bounds query) is executed for an unknown window.
  const std::optional<WindowRecord> rec =
      registry_ ? registry_->find(req.window_id) : std::nullopt;
  if (!rec.has_value()) {
    r.ok = false;
    r.error_code = "not_found";
    return r;
  }

  // Bounds: the platform's facts (minimum tracking size + the monitor
  // work area) with the documented sane floor/ceiling. A failed or
  // empty query falls back to the floor/ceiling — the resize is still
  // possible and still sane.
  ResizeBounds b;
  const bool have = control_->querySizeBounds(rec->hwnd, b);
  const uint32_t min_w =
      (have && b.min_width_px > config_.floor_min_width_px)
          ? b.min_width_px
          : config_.floor_min_width_px;
  const uint32_t min_h =
      (have && b.min_height_px > config_.floor_min_height_px)
          ? b.min_height_px
          : config_.floor_min_height_px;
  const uint32_t max_w =
      (have && b.max_width_px > 0 &&
       b.max_width_px < config_.ceiling_max_width_px)
          ? b.max_width_px
          : config_.ceiling_max_width_px;
  const uint32_t max_h =
      (have && b.max_height_px > 0 &&
       b.max_height_px < config_.ceiling_max_height_px)
          ? b.max_height_px
          : config_.ceiling_max_height_px;

  // CLAMP (the documented behavior — never reject a finite in-wire
  // size): a size outside [min, max] is applied at the boundary and
  // the ack reports the size that was actually applied. A minimized
  // window is resized too (the size takes effect on restore; the host
  // never auto-restores) and a maximized window leaves the maximized
  // state (the explicit size wins) — see the header.
  const uint32_t w = std::clamp(req.client_width_px, min_w, max_w);
  const uint32_t h = std::clamp(req.client_height_px, min_h, max_h);

  const bool ok = control_->resizeWindow(rec->hwnd, w, h);
  if (!ok) {
    r.ok = false;
    r.error_code = "resize_failed";
    return r;
  }

  // P4a (D1d secondary finding — ACK TRUTHFULNESS): report the rect
  // the window ACTUALLY has, RE-READ through the seam after the
  // platform resize — NOT a tautological echo of the clamped request.
  // The window's own state is the source of truth (the same principle
  // the registry geometry observation follows, RW-H-017): a
  // WM_WINDOWPOSCHANGING veto or a platform constraint snap makes the
  // applied rect differ from the request, and the client must be told
  // the truth (the proto contract: actual_* = "Actual source
  // dimensions after the operation"). Post-DPI-fix (Per-Monitor v2
  // manifest) the re-read is in PHYSICAL pixels — the space the wire
  // request lives in and the space the client expects on
  // actual_width_px / actual_height_px (no conversion; a conversion
  // would re-break the DPI fix).
  // A FAILED re-read (platform query failure) falls back to the
  // clamped request: the resize call itself succeeded, so the ack
  // never turns a successful resize into a failure — and the
  // re-announce remains the client's authoritative geometry source.
  uint32_t applied_w = w;
  uint32_t applied_h = h;
  if (!control_->queryAppliedSize(rec->hwnd, applied_w, applied_h)) {
    applied_w = w;  // documented fallback (outputs are untouched on
    applied_h = h;  // failure by contract — defensive re-set)
  }
  r.ok = true;
  r.actual_width_px = applied_w;
  r.actual_height_px = applied_h;
  return r;
}

}  // namespace remotewindows::core
