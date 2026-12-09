// HI-BOX-GEOMETRY-AND-TRAY-FIX (#6, H-WINDOWS/H-FOUND capture path):
// portable unit tests for the client-area crop decision
// (core/capture_crop.hpp) behind win32/capture/WgcCaptureSource.cpp.
// The Win32 crop path itself is NOT RUN on macOS by design (AGENTS.md);
// these tests pin the DECISION (house pattern cf. cadence_redraw_test /
// encoder_geometry_test). The live DIAG defect (2026-12-09, charmap):
// CreateForWindow captures the FULL window (466x438, title bar
// included) while the request geometry is the CLIENT area (452x401);
// the pool max was the client size, so WGC clamped every surface to
// 452x401 anchored at the window's TOP-LEFT — the delivered frame
// carried the title bar + the top of the client area, and the client's
// bottom (grid bottom + Copy/Close buttons) and right ~14px were
// cropped out. size_skip=0 across 117k+ frames — the clamped surface
// never exceeds the pool max (a static geometry mismatch, not a resize
// race). If the delivery ever regresses to the top-left clamp, these
// tests fail here.
#include <gtest/gtest.h>

#include "core/capture_crop.hpp"

namespace remotewindows::core {
namespace {

// THE REGRESSION (charmap geometry @ 100% DPI: query space == surface
// space): the delivered frame MUST be the client sub-rect at the client
// origin — NOT the pre-fix top-left clamp.
TEST(CaptureCrop, CharmapGeometryDeliversClientSubRect) {
  // Window 466x438; client 452x401; client origin (7, 31) within the
  // window (left border 7 px; title bar + top 31 px).
  const uint32_t pool_w = computeCapturePoolMax(/*query=*/466, /*client=*/452, /*dpi=*/96);
  const uint32_t pool_h = computeCapturePoolMax(/*query=*/438, /*client=*/401, /*dpi=*/96);
  // The pool max MUST cover the capture extent (the full window) so
  // WGC cannot clamp the surface (pre-fix: 452x401 < 466x438).
  EXPECT_GE(pool_w, 466u);
  EXPECT_GE(pool_h, 438u);

  const ClientCrop crop = computeClientCrop(
      /*sw=*/466, /*sh=*/438, /*cw=*/452, /*ch=*/401,
      scaleAnchorToSurface(/*query_delta=*/7, /*surface_dim=*/466, /*query_dim=*/466),
      scaleAnchorToSurface(/*query_delta=*/31, /*surface_dim=*/438, /*query_dim=*/438));
  EXPECT_EQ(crop.x, 7u);
  EXPECT_EQ(crop.y, 31u);
  EXPECT_EQ(crop.width, 452u);  // delivered == announced client geometry
  EXPECT_EQ(crop.height, 401u);
  EXPECT_LE(crop.x + crop.width, 466u);
  EXPECT_LE(crop.y + crop.height, 438u);
  // THE REGRESSION PIN: NOT the pre-fix top-left clamp (0,0).
  EXPECT_GT(crop.x + crop.y, 0u);
}

// Robustness across window sizes (not just charmap's 466x438).
TEST(CaptureCrop, SecondWindowSizeDeliversClientSubRect) {
  const uint32_t pool_w = computeCapturePoolMax(1936, 1920, 96);
  const uint32_t pool_h = computeCapturePoolMax(1056, 1000, 96);
  EXPECT_GE(pool_w, 1936u);
  EXPECT_GE(pool_h, 1056u);
  const ClientCrop crop = computeClientCrop(
      1936, 1056, 1920, 1000,
      scaleAnchorToSurface(8, 1936, 1936), scaleAnchorToSurface(40, 1056, 1056));
  EXPECT_EQ(crop.x, 8u);
  EXPECT_EQ(crop.y, 40u);
  EXPECT_EQ(crop.width, 1920u);
  EXPECT_EQ(crop.height, 1000u);
  EXPECT_LE(crop.x + crop.width, 1936u);
  EXPECT_LE(crop.y + crop.height, 1056u);
}

// Robustness across DPI — 150% display, DPI-UNAWARE process (the host
// ships no manifest and no SetProcessDpiAwareness* call): the Win32
// rect queries are VIRTUALIZED (window 466x438, origin (7,31)) while
// the WGC surface is PHYSICAL (699x657). The anchor scales by the
// MEASURED surface/window-rect ratio (self-calibrating across DPI
// awareness — no awareness API needed); the pool max covers the worst
// case (query x dpi/96).
TEST(CaptureCrop, Dpi150UnawareSelfCalibratesAnchorAndPool) {
  const uint32_t pool_w = computeCapturePoolMax(466, 452, 144);
  const uint32_t pool_h = computeCapturePoolMax(438, 401, 144);
  EXPECT_GE(pool_w, 699u);  // 466 x 144/96 = 699
  EXPECT_GE(pool_h, 657u);  // 438 x 144/96 = 657
  const ClientCrop crop = computeClientCrop(
      699, 657, 452, 401,
      scaleAnchorToSurface(7, 699, 466), scaleAnchorToSurface(31, 657, 438));
  EXPECT_EQ(crop.x, 10);  // 7 x 699/466 = 10.5 -> 10
  EXPECT_EQ(crop.y, 46);  // 31 x 657/438 = 46.5 -> 46
  // The delivered frame stays at the announced (record) size — the MF
  // encoder DROPS frames larger than declared.
  EXPECT_EQ(crop.width, 452u);
  EXPECT_EQ(crop.height, 401u);
  EXPECT_LE(crop.x + crop.width, 699u);
  EXPECT_LE(crop.y + crop.height, 657u);
}

// Robustness across DPI — a DPI-AWARE process (or a future manifest):
// the queries are PHYSICAL, the measured ratio is 1, the anchor passes
// through unchanged.
TEST(CaptureCrop, Dpi150AwareQueriesAreAlreadyPhysical) {
  const ClientCrop crop = computeClientCrop(
      699, 657, 678, 601,
      scaleAnchorToSurface(10, 699, 699), scaleAnchorToSurface(46, 657, 657));
  EXPECT_EQ(crop.x, 10);
  EXPECT_EQ(crop.y, 46);
  EXPECT_EQ(crop.width, 678u);
  EXPECT_EQ(crop.height, 601u);
  // The pool max still covers the surface (the worst-case estimate may
  // over-shoot — the pool max is only a bound).
  EXPECT_GE(computeCapturePoolMax(699, 678, 144), 699u);
}

// Borderless window: zero anchor, surface == client -> no-op crop.
TEST(CaptureCrop, BorderlessWindowCropIsNoOp) {
  const ClientCrop crop = computeClientCrop(
      800, 600, 800, 600,
      scaleAnchorToSurface(0, 800, 800), scaleAnchorToSurface(0, 600, 600));
  EXPECT_EQ(crop.x, 0u);
  EXPECT_EQ(crop.y, 0u);
  EXPECT_EQ(crop.width, 800u);
  EXPECT_EQ(crop.height, 600u);
}

// Resize race: the crop clamps INSIDE the surface and never exceeds
// the declared size (the encoder pads smaller frames; it only DROPS
// oversized ones). The registry's geometry update recreates the
// session with fresh geometry.
TEST(CaptureCrop, ResizeRaceClampsInsideSurfaceNeverOversize) {
  // Full shrink: the surface (400x300) is smaller than the client
  // (452x401) — the crop fills the surface.
  ClientCrop crop = computeClientCrop(400, 300, 452, 401, 7, 31);
  EXPECT_LE(crop.width, 400u);
  EXPECT_LE(crop.height, 300u);
  EXPECT_LE(crop.x + crop.width, 400u);
  EXPECT_LE(crop.y + crop.height, 300u);
  // Partial shrink (height only): the x anchor survives, y slides to
  // keep the crop inside the surface.
  crop = computeClientCrop(500, 350, 452, 401, 7, 31);
  EXPECT_EQ(crop.width, 452u);
  EXPECT_EQ(crop.height, 350u);
  EXPECT_LE(crop.x + crop.width, 500u);
  EXPECT_LE(crop.y + crop.height, 350u);
}

// Degenerate inputs are guards, never crashes.
TEST(CaptureCrop, DegenerateInputsAreGuards) {
  // Zero client geometry -> zero-size crop (the handler skips the
  // frame; the manager never shares a zero-geometry window).
  const ClientCrop crop = computeClientCrop(466, 438, 0, 0, 7, 31);
  EXPECT_EQ(crop.width, 0u);
  EXPECT_EQ(crop.height, 0u);
  // A failed window-rect query (zero denominator) -> the anchor passes
  // through unscaled (no division by zero).
  EXPECT_EQ(scaleAnchorToSurface(7, 466, 0), 7);
  EXPECT_EQ(scaleAnchorToSurface(7, 0, 466), 7);
  // dpi == 0 -> treated as 96 (unscaled).
  EXPECT_EQ(computeCapturePoolMax(466, 452, 0),
            computeCapturePoolMax(466, 452, 96));
  // A negative anchor (pathological) clamps to 0 — never underflows.
  const ClientCrop neg = computeClientCrop(466, 438, 452, 401, -5, -5);
  EXPECT_EQ(neg.x, 0u);
  EXPECT_EQ(neg.y, 0u);
  // A failed window-rect query -> the pool still covers the client.
  EXPECT_GE(computeCapturePoolMax(0, 452, 96), 452u);
}

}  // namespace
}  // namespace remotewindows::core