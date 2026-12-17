
// RW-H-020 (H-WINDOWS, plan FR-04 host half): Win32 window-resize
// adapter smoke test.
//
// SAFETY CONTRACT (this file + its CMake target): CONSTRUCT-ONLY. The
// test asserts that the SetWindowPos parameters for a resize build
// exactly as the documented SIZE-ONLY contract requires (SWP_NOMOVE |
// SWP_NOZORDER | SWP_NOACTIVATE — the position is NOT changed, no
// z-order change, no activation; width/height passthrough) and that
// malformed handle tokens fail the local parse BEFORE any Win32 call —
// no real window resize ever reaches the user's interactive session
// from the test suite (NEVER a wild handle; NEVER a valid token). The
// real execution path (SetWindowPos on a live window) is NOT RUN by
// the test suite; it is the production path of the interactive-session
// host, covered portably over the fake seam by resize_service_test,
// and its DETECTION (the registry picks up the new geometry from a
// programmatic SetWindowPos) is covered hermetically on the test
// process's OWN window by win32_windows_registry_test.

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <type_traits>

#include "win32/windows/Win32WindowResize.hpp"

using namespace remotewindows;
namespace core = remotewindows::core;
namespace win32 = remotewindows::win32;

TEST(Win32WindowResizeSmoke, AdapterImplementsThePortableSeam) {
  // Compile-time: the Win32 adapter IS the IWindowResizeControl
  // surface the portable WindowResizeService (core/resize_service.hpp)
  // executes against.
  static_assert(std::is_base_of_v<core::IWindowResizeControl,
                                  win32::Win32WindowResize>);
  SUCCEED();
}

TEST(Win32WindowResizeSmoke, BuildResizePosIsSizeOnlySwpNOMove) {
  win32::Win32WindowResize::ResizePos p{1, 2, 3, 4, 0};
  ASSERT_TRUE(win32::Win32WindowResize::buildResizePos(11, 22, 640, 480, p));
  // SIZE ONLY: the flags are exactly the documented contract — the
  // position is NOT changed (SWP_NOMOVE), no z-order change
  // (SWP_NOZORDER), no foreground steal (SWP_NOACTIVATE).
  EXPECT_EQ(p.flags, win32::Win32WindowResize::kResizeFlags);
  EXPECT_EQ(p.flags & SWP_NOMOVE, SWP_NOMOVE);
  EXPECT_EQ(p.flags & SWP_NOZORDER, SWP_NOZORDER);
  EXPECT_EQ(p.flags & SWP_NOACTIVATE, SWP_NOACTIVATE);
  EXPECT_EQ(p.flags & ~(SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE), 0u);
  // The requested size passes through unmodified...
  EXPECT_EQ(p.width, 640);
  EXPECT_EQ(p.height, 480);
  // ...and the current position is carried (ignored by SetWindowPos
  // under SWP_NOMOVE).
  EXPECT_EQ(p.x, 11);
  EXPECT_EQ(p.y, 22);
}

TEST(Win32WindowResizeSmoke, BuildResizePosRejectsZeroSize) {
  win32::Win32WindowResize::ResizePos p;
  EXPECT_FALSE(win32::Win32WindowResize::buildResizePos(0, 0, 0, 600, p));
  EXPECT_FALSE(win32::Win32WindowResize::buildResizePos(0, 0, 800, 0, p));
}

TEST(Win32WindowResizeSmoke, MalformedTokensFailBeforeAnyWin32Call) {
  // Construct-only: every token below is MALFORMED, so each call fails
  // the local handle parse and returns before ANY Win32 window API is
  // invoked — no WM_GETMINMAXINFO / MonitorFromWindow / SetWindowPos
  // ever runs against the user's session from this test. (The parser
  // is the same "0x"+hex contract the registry's HwndKeyImpl emits; a
  // valid token must NEVER be fed here — that would resize a REAL
  // window.)
  win32::Win32WindowResize c;
  core::ResizeBounds b{1, 2, 3, 4};

  // querySizeBounds (WM_GETMINMAXINFO / MonitorFromWindow surface):
  // malformed -> false
  EXPECT_FALSE(c.querySizeBounds("", b));
  EXPECT_FALSE(c.querySizeBounds("nothex", b));
  EXPECT_FALSE(c.querySizeBounds("0x", b));
  EXPECT_FALSE(c.querySizeBounds("0xZZ", b));
  EXPECT_FALSE(c.querySizeBounds("1A2B", b));        // missing "0x"
  EXPECT_FALSE(c.querySizeBounds("0x1A2Bjunk", b));  // trailing garbage
  EXPECT_FALSE(c.querySizeBounds("0x-1", b));        // signed (strtoull
  EXPECT_FALSE(c.querySizeBounds("0x+1", b));        // would wrap "-1")
  EXPECT_EQ(b.max_width_px, 3u);  // untouched by the failures

  // resizeWindow (SetWindowPos surface): malformed -> false, nothing
  // resized. (A valid token here would resize a REAL window — never
  // done from the test suite.)
  EXPECT_FALSE(c.resizeWindow("", 800, 600));
  EXPECT_FALSE(c.resizeWindow("0x", 800, 600));
  EXPECT_FALSE(c.resizeWindow("bogus", 800, 600));
  EXPECT_FALSE(c.resizeWindow("0xZZ", 800, 600));
  EXPECT_FALSE(c.resizeWindow("0x1A2Bjunk", 800, 600));
  EXPECT_FALSE(c.resizeWindow("0x-1", 800, 600));
  EXPECT_FALSE(c.resizeWindow("0x+1", 800, 600));

  // queryAppliedSize (P4a applied-rect re-read, GetWindowRect
  // surface): malformed -> false, outputs untouched, no Win32 window
  // API invoked. (A valid token would read a REAL window's rect —
  // never done from the test suite.)
  uint32_t applied_w = 7;
  uint32_t applied_h = 9;
  EXPECT_FALSE(c.queryAppliedSize("", applied_w, applied_h));
  EXPECT_FALSE(c.queryAppliedSize("nothex", applied_w, applied_h));
  EXPECT_FALSE(c.queryAppliedSize("0x", applied_w, applied_h));
  EXPECT_FALSE(c.queryAppliedSize("0xZZ", applied_w, applied_h));
  EXPECT_FALSE(c.queryAppliedSize("1A2B", applied_w, applied_h));        // missing "0x"
  EXPECT_FALSE(c.queryAppliedSize("0x1A2Bjunk", applied_w, applied_h));  // trailing garbage
  EXPECT_FALSE(c.queryAppliedSize("0x-1", applied_w, applied_h));        // signed
  EXPECT_FALSE(c.queryAppliedSize("0x+1", applied_w, applied_h));        // signed
  EXPECT_EQ(applied_w, 7u);  // untouched by the failures
  EXPECT_EQ(applied_h, 9u);
}
