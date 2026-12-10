#ifndef RWH_CORE_STREAM_GEOMETRY_HPP
#define RWH_CORE_STREAM_GEOMETRY_HPP

// HI-BOX-DELIVERED-FRAME-GEOMETRY (issues #6/#7 root cause): the
// STREAMED-GEOMETRY contract — ONE window-state read decides the
// geometry the whole capture pipeline agrees on.
//
// THE BUG (live E2E verification, image 09e5567, Character Map window):
// the WGC capture item is created with IGraphicsCaptureItemInterop::
// CreateForWindow(hwnd), which captures the FULL window (the window
// rect, title bar + borders included — measured 466x438). The window
// record (the announce) carried the CLIENT rect instead (GetClientRect
// + ClientToScreen — measured 452x401 at the client origin), and the
// capture frame pool is sized from the record (WgcCaptureSource
// startOnThread: the pool maxDim IS the request geometry). WGC clamps
// every delivered surface to the pool max dimension, anchored at the
// window TOP-LEFT — so the delivered frame was the window's top-left
// region (title bar + top of the client) with the client's right
// (~14px) and bottom (~37px) SLICED off (issue #6: glyphs cut
// mid-character, the bottom "Characters to copy" / Copy / Close
// controls absent). The size-skip gate never fired (the clamped
// surface never EXCEEDS the pool), so the stream "flowed" carrying the
// wrong region.
//
// THE SECOND EFFECT (issue #7): the input-mapping origin is the record
// x/y (core/input_router.cpp mapPoint: screen = origin + logical*dpi/
// 100), but the DELIVERED frame's (0,0) is the WINDOW's top-left (the
// client mapper inverse-maps through the frame — RemoteInputMapper
// clientAreaPoint). A client-rect origin therefore offsets every
// mapped click by the non-client delta (window rect - client rect), so
// clicks in the streamed window land at the wrong remote point. #7
// SHARES the #6 root cause: one inconsistent geometry (the record said
// client, the capture/frame said window).
//
// THE DECISION (house pattern, cf. core/encoder_geometry.hpp: factored
// out of the Win32-only window-source adapter so it is unit-testable on
// macOS): the streamed geometry IS the WINDOW rect — the WGC
// CreateForWindow capture region. The window record (announce), the
// capture frame pool, the encoder declaration, and the input-mapping
// origin all derive from this ONE window-state read, so they agree by
// construction: the pool covers the full-window capture region (no
// clamp crop) and the mapping origin is the frame's own top-left (no
// click offset).
//
// ANNOUNCE-VS-CAPTURE CONSISTENCY: the record geometry and the
// capture-region geometry must come from the SAME window-state read
// (one GetWindowRect). The reverted ba1fbbb crop attempt read the
// announce geometry at window CREATION and the capture geometry ~20 s
// LATER at capture START — a window resize in between mismatched the
// two and wedged the MF encoder (REVERT6, commit 9d9c0e9). This seam
// takes the window's rects as read together and selects ONE; the client
// rect is NOT the streamed geometry (that mismatch WAS the #6/#7 root
// cause). ba1fbbb's crop shape is NOT re-landed: no per-frame crop, the
// pool stays the request geometry, the frame handler is untouched — the
// fix is a consistent geometry, not a crop.

#include <cstdint>

namespace remotewindows::core {

// A window's rects as read together at ONE window-state update (the
// announce-vs-capture consistency requirement: reading the announce
// geometry and the capture geometry at different instants is the race
// that wedged the encoder in the reverted ba1fbbb attempt).
struct WindowRects {
  // The WINDOW rect — the WGC CreateForWindow capture region. Screen
  // physical pixels.
  int32_t x = 0;
  int32_t y = 0;
  uint32_t width_px = 0;
  uint32_t height_px = 0;
  // The CLIENT rect (GetClientRect + its screen origin). Read alongside
  // the window rect so the contract decision below is made from one
  // window-state update; NOT the streamed geometry.
  int32_t client_x = 0;
  int32_t client_y = 0;
  uint32_t client_width_px = 0;
  uint32_t client_height_px = 0;
};

// The geometry the pipeline streams for a window.
struct StreamedGeometry {
  int32_t x = 0;  // top-left, screen physical pixels
  int32_t y = 0;
  uint32_t width_px = 0;
  uint32_t height_px = 0;
};

// THE STREAMED-GEOMETRY DECISION: which rect the record/announce/pool/
// encoder/mapping all use.
//
// THE WINDOW rect — the WGC CreateForWindow capture region. Every
// downstream stage (the window record/announce, the capture frame pool,
// the encoder declaration, the input-mapping origin) derives from this
// ONE window-state read, so they agree by construction: the pool covers
// the full-window capture region (no clamp crop, #6 fixed) and the
// mapping origin is the frame's own top-left (no click offset, #7
// fixed). The client rect is deliberately NOT used: it is smaller than
// the capture region (the pool clamp cropped the frame) and its origin
// is offset from the frame's top-left by the non-client delta (the
// mapping missed) — that mismatch WAS the #6/#7 root cause.
inline StreamedGeometry streamedGeometry(const WindowRects& r) {
  return StreamedGeometry{r.x, r.y, r.width_px, r.height_px};
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_STREAM_GEOMETRY_HPP