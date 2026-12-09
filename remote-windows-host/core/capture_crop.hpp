#ifndef RWH_CORE_CAPTURE_CROP_HPP
#define RWH_CORE_CAPTURE_CROP_HPP

// HI-BOX-GEOMETRY-AND-TRAY-FIX (#6, 2026-12-09, H-WINDOWS/H-FOUND
// capture path): the client-area crop decision for the WGC capture
// adapter (win32/capture/WgcCaptureSource.cpp), extracted portable so
// the geometry arithmetic is unit-testable on any host (house pattern:
// core/cadence_redraw.hpp, core/encoder_geometry.hpp; tests/
// capture_crop_test.cpp pins the decision).
//
// THE DEFECT (2026-12-09 live restoration, charmap window):
// Windows.Graphics.Capture's CreateForWindow captures the FULL window
// (title bar included — measured 466x438), while the pipeline's
// geometry contract is the CLIENT area (measured 452x401): the
// registry record (win32/windows/Win32WindowSource.cpp MakeFullInfo —
// GetClientRect + ClientToScreen) announces the client rect, the
// manager declares the encoder at the client size (core/
// capture_session_manager.cpp — enc->start(record.width_px,
// record.height_px)), the client-space input mapping starts at the
// client origin (core/input_router.cpp mapPoint), and PROTOCOL §
// window_announce documents "Source client-area geometry in Windows
// pixels". Pre-fix the WGC adapter sized its frame pool with the
// request (client) geometry (WgcCaptureSource.cpp — SizeInt32
// maxDim{max_w, max_h} = request geometry) and delivered the surface
// as-is: WGC clamps every surface to the pool max, anchored at the
// window's TOP-LEFT, so the delivered frame was the top-left
// client-rect-sized crop of the FULL window — title bar + the top of
// the client area — and the client's bottom (grid bottom + Copy/Close
// buttons) and right ~14px were cropped out (size_skip=0 across 117k+
// frames: the clamped surface never exceeds the pool max — a static
// geometry mismatch, not a resize race).
//
// THE FIX (three aligned decisions, all pinned here):
//  1. computeCapturePoolMax — the pool max must COVER the capture
//     extent (the full window), worst-case DPI-de-virtualized, so WGC
//     cannot clamp the surface.
//  2. scaleAnchorToSurface — the client-origin anchor scales by the
//     MEASURED surface/window-rect ratio: self-calibrating across DPI
//     awareness without any awareness API (the host ships no manifest
//     and no SetProcessDpiAwareness* call — verified 2026-12-09 — so
//     on a scaled display the Win32 rect queries are VIRTUALIZED while
//     WGC surfaces are PHYSICAL; a DPI-aware process measures ratio 1).
//  3. computeClientCrop — each delivered frame is the CLIENT
//     sub-rectangle at the announced client size, clamped inside the
//     surface across a resize race. The delivered frame stays <= the
//     encoder's declared size: win32/video/h264_encoder_mf.cpp
//     encodeFrame DROPS frames larger than declared and pads smaller
//     ones — an oversized delivery would kill video entirely.
//
// The title-bar-inclusive capture is preserved at the SOURCE (the WGC
// item captures the full window); the DELIVERY is the client area —
// the protocol's contract.

#include <cstdint>

namespace remotewindows::core {

// The client-area sub-rectangle of a captured frame, in surface
// coordinates. width/height are the DELIVERED frame dimensions.
struct ClientCrop {
  uint32_t x = 0;
  uint32_t y = 0;
  uint32_t width = 0;
  uint32_t height = 0;
};

// Pool-max margin added on top of the estimated capture extent: the
// integer de-virtualization rounds, and the pool max only BOUNDS
// surface allocation (a value above the capture extent costs nothing —
// WGC allocates surfaces at their natural size).
constexpr uint32_t kCapturePoolMaxMargin = 8;

// Scale a query-space anchor (GetWindowRect/ClientToScreen coordinates)
// into surface space by the MEASURED surface/window-rect ratio:
// self-calibrating across DPI awareness without any awareness API. The
// host ships no manifest and no SetProcessDpiAwareness* call (verified
// 2026-12-09), so on a scaled display the Win32 rect queries are
// VIRTUALIZED while WGC surfaces are PHYSICAL (ratio = dpi/96); a
// DPI-aware process (or 100% DPI) measures ratio 1. A zero denominator
// or surface (a failed query) passes the delta through unscaled — no
// division by zero.
inline int32_t scaleAnchorToSurface(int32_t query_delta,
                                    uint32_t surface_dim,
                                    uint32_t query_dim) {
  if (query_dim == 0 || surface_dim == 0) return query_delta;
  return static_cast<int32_t>(
      static_cast<int64_t>(query_delta) * static_cast<int64_t>(surface_dim) /
      static_cast<int64_t>(query_dim));
}

// The pool max dimension: MUST cover the capture extent (the full
// window — a pool max below it makes WGC clamp every surface to it,
// anchored at the window's TOP-LEFT: the 2026-12-09 cropped-image
// defect). Worst case de-virtualization (query x dpi/96, the DPI-
// unaware process reading): an over-shoot only bounds allocation —
// WGC allocates surfaces at their natural size. dpi == 0 -> 96.
inline uint32_t computeCapturePoolMax(uint32_t query_dim, uint32_t client_dim,
                                      uint32_t dpi) {
  const uint64_t scale_num = dpi ? dpi : 96;
  uint64_t phys =
      static_cast<uint64_t>(query_dim) * scale_num / 96;
  if (phys < client_dim) phys = client_dim;
  return static_cast<uint32_t>(phys + kCapturePoolMaxMargin);
}

// The per-frame crop: the client sub-rectangle of a captured surface.
// Normal case (surface = full window): (offset, client_w, client_h) —
// the delivered frame equals the announced client-area geometry and
// the encoder's declared size. Resize race (the crop rectangle no
// longer fits): dimensions clamp to the surface and the origin slides
// to keep the rectangle inside it — the delivered frame is then <= the
// encoder's declared size (win32/video/h264_encoder_mf.cpp pads
// smaller frames; it only DROPS frames larger than declared) and the
// registry's geometry update recreates the session with fresh
// geometry. A negative anchor clamps to 0 (never underflows); a zero
// client dimension yields a zero-size crop (the handler skips the
// frame; the manager never shares a zero-geometry window). Borderless
// windows (zero anchor, surface == client) crop to a no-op.
inline ClientCrop computeClientCrop(uint32_t surface_w, uint32_t surface_h,
                                    uint32_t client_w, uint32_t client_h,
                                    int32_t offset_x, int32_t offset_y) {
  ClientCrop crop;
  crop.width = client_w < surface_w ? client_w : surface_w;
  crop.height = client_h < surface_h ? client_h : surface_h;
  const int32_t max_x =
      static_cast<int32_t>(surface_w) - static_cast<int32_t>(crop.width);
  const int32_t max_y =
      static_cast<int32_t>(surface_h) - static_cast<int32_t>(crop.height);
  crop.x = offset_x < 0
              ? 0
              : (offset_x > max_x ? static_cast<uint32_t>(max_x)
                                  : static_cast<uint32_t>(offset_x));
  crop.y = offset_y < 0
              ? 0
              : (offset_y > max_y ? static_cast<uint32_t>(max_y)
                                  : static_cast<uint32_t>(offset_y));
  return crop;
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_CAPTURE_CROP_HPP