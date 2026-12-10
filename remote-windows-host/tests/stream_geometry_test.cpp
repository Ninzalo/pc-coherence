// HI-BOX-DELIVERED-FRAME-GEOMETRY (issues #6/#7): portable regression
// tests for the streamed-geometry contract (core/stream_geometry.hpp)
// and the input-mapping round-trip through the REAL (portable)
// InputRouter. These would have caught #6 (the record geometry was the
// client rect, not the WGC full-window capture region, so the frame
// pool clamp cropped the delivered frame) and #7 (the mapping origin
// offset every click by the non-client delta).
//
// The WGC live path (CreateForWindow capture + the pool clamp) is not
// portable; the geometry DECISION and the coordinate round-trip are.
// The Win32 live contract (the adapter record IS the capture region) is
// pinned by tests/win32_windows_registry_test.cpp
// (RecordGeometryIsTheWgcCaptureRegion).

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "core/input_router.hpp"
#include "core/stream_geometry.hpp"
#include "core/window_registry.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
namespace core = remotewindows::core;

namespace {

// The live E2E geometry (Character Map window, image 09e5567): window
// rect 466x438, client rect 452x401 — the non-client delta is (7,31).
constexpr int32_t kWinX = 100;
constexpr int32_t kWinY = 100;
constexpr uint32_t kWinW = 466;
constexpr uint32_t kWinH = 438;
constexpr int32_t kCliX = 107;
constexpr int32_t kCliY = 131;
constexpr uint32_t kCliW = 452;
constexpr uint32_t kCliH = 401;

core::WindowRects charmapRects() {
  core::WindowRects r;
  r.x = kWinX;
  r.y = kWinY;
  r.width_px = kWinW;
  r.height_px = kWinH;
  r.client_x = kCliX;
  r.client_y = kCliY;
  r.client_width_px = kCliW;
  r.client_height_px = kCliH;
  return r;
}

// ---------------------------------------------------- contract decision

TEST(StreamedGeometry, IsTheWindowRectNotTheClientRect) {
  const core::WindowRects r = charmapRects();
  const core::StreamedGeometry g = core::streamedGeometry(r);
  // The streamed geometry IS the window rect (the WGC capture region).
  EXPECT_EQ(g.x, kWinX);
  EXPECT_EQ(g.y, kWinY);
  EXPECT_EQ(g.width_px, kWinW);
  EXPECT_EQ(g.height_px, kWinH);
  // ... and NOT the client rect (the #6/#7 root cause).
  EXPECT_NE(g.width_px, kCliW);
  EXPECT_NE(g.height_px, kCliH);
}

TEST(StreamedGeometry, StreamedGeometryCoversTheCaptureRegion) {
  // The #6 clamp rationale: WGC clamps every delivered surface to the
  // frame pool's max dimension (the pool IS the request = the record
  // geometry). A pool sized from the CLIENT rect is SMALLER than the
  // full-window capture region, so the delivered frame is the window's
  // top-left region with the right/bottom sliced off. The streamed
  // (window-rect) geometry covers the capture region exactly.
  const core::WindowRects r = charmapRects();
  EXPECT_LT(r.client_width_px, r.width_px);   // 452 < 466
  EXPECT_LT(r.client_height_px, r.height_px);  // 401 < 438
  const core::StreamedGeometry g = core::streamedGeometry(r);
  EXPECT_GE(g.width_px, r.width_px);
  EXPECT_GE(g.height_px, r.height_px);
}

// ------------------------------------------------- input round-trip (#7)

class FakeSink : public core::ISendInputSink {
 public:
  std::vector<core::InputAction> actions;
  bool bringToFront(const std::string&) override { return true; }
  bool inject(const core::InputAction& a) override {
    actions.push_back(a);
    return true;
  }
};

core::NativeWindowInfo windowInfo(const std::string& hwnd, int32_t x,
                                  int32_t y, uint32_t w, uint32_t h,
                                  uint32_t dpi) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.pid = 42;
  i.tid = 420;
  i.has_title = true;
  i.title = "T";
  i.has_class = true;
  i.window_class = "App";
  i.has_geometry = true;
  i.x = x;
  i.y = y;
  i.width_px = w;
  i.height_px = h;
  i.dpi_scale_percent = dpi;
  i.has_visibility = true;
  i.visible = true;
  i.has_state = true;
  i.enabled = true;
  i.minimized = false;
  i.maximized = false;
  i.has_z_order = true;
  i.z_order_rank = 0;
  i.has_relationships = true;
  return i;
}

std::string createWindow(core::WindowRegistry& reg, const std::string& hwnd,
                         int32_t x, int32_t y, uint32_t w, uint32_t h,
                         uint32_t dpi) {
  auto n = reg.applyEvent(
      {core::WinEventKind::Create, windowInfo(hwnd, x, y, w, h, dpi)});
  if (n.empty() || n[0].kind != core::RegistryNotificationKind::Announce)
    return {};
  return n[0].window_id;
}

// The client mapper's frame-px -> wire-logical formula (mirrors
// RemoteInputMapper.clientAreaPoint at the given DPI; the y axis is
// flipped AppKit bottom-left -> wire top-left). At dpi=100 the logical
// coordinates equal the frame physical pixels.
void framePxToWireLogical(uint32_t frame_h, uint32_t dpi, int32_t frame_x,
                          int32_t frame_y_from_bottom, int32_t* wire_x,
                          int32_t* wire_y) {
  const double dpi_ratio = dpi == 0 ? 1.0 : dpi / 100.0;
  const double logical_x = frame_x / dpi_ratio;
  const double logical_y = (frame_h - frame_y_from_bottom) / dpi_ratio;
  *wire_x = static_cast<int32_t>(std::llround(logical_x));
  *wire_y = static_cast<int32_t>(std::llround(logical_y));
}

TEST(StreamedGeometryInputRoundTrip, FramePointMapsToItsOwnScreenPosition) {
  // The delivered frame IS the WGC capture region: the window rect. The
  // record/announce origin comes from the contract seam — when the seam
  // selects the window rect, the mapping origin IS the frame's own
  // top-left, so a click at a frame pixel maps to that pixel's own
  // screen position (issue #7 fixed). When the seam selected the client
  // rect (the pre-fix behavior), the origin was offset by the non-
  // client delta and every click missed.
  const core::WindowRects r = charmapRects();
  const core::StreamedGeometry g = core::streamedGeometry(r);
  // The frame's own top-left + size (the capture region = window rect).
  const int32_t frame_x0 = kWinX;
  const int32_t frame_y0 = kWinY;
  const uint32_t frame_w = kWinW;
  const uint32_t frame_h = kWinH;

  core::WindowRegistry reg;
  const std::string wid =
      createWindow(reg, "0x2001", g.x, g.y, g.width_px, g.height_px, 100);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });

  // Frame-physical probe points: the non-client delta (7,31), the
  // center, and the right/bottom corner that #6 sliced off.
  const int probes[][2] = {{7, 31}, {233, 219}, {465, 437}};
  for (const auto& p : probes) {
    const int32_t fx = p[0];
    const int32_t fy_bottom = p[1];
    int32_t wire_x = 0;
    int32_t wire_y = 0;
    framePxToWireLogical(frame_h, 100, fx, fy_bottom, &wire_x, &wire_y);

    proto::InputEvent ev;
    ev.window_id = wid;
    proto::MouseInput m;
    m.kind = proto::MouseKind::MOVE;
    m.x = wire_x;
    m.y = wire_y;
    m.button = proto::MouseButton::LEFT;
    ev.input = m;
    ASSERT_EQ(router.route(&sink, ev), core::InputRouteResult::Injected);

    // The frame's OWN screen position for this pixel (the truth).
    const int32_t screen_x = frame_x0 + fx;
    const int32_t screen_y =
        frame_y0 + static_cast<int32_t>(frame_h) - fy_bottom;
    const int32_t exp_norm_x =
        core::toSendInputAbsolute(screen_x, vs.x, vs.width);
    const int32_t exp_norm_y =
        core::toSendInputAbsolute(screen_y, vs.y, vs.height);

    ASSERT_FALSE(sink.actions.empty());
    const core::InputAction& a = sink.actions.back();
    EXPECT_EQ(a.norm_x, exp_norm_x)
        << "frame px (" << fx << "," << fy_bottom << ") x";
    EXPECT_EQ(a.norm_y, exp_norm_y)
        << "frame px (" << fx << "," << fy_bottom << ") y";
  }
}

}  // namespace