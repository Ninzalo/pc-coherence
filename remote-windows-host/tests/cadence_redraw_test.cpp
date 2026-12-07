// HI-BOX-NO-VIDEO-FIX-V4 (Fix 1): portable unit tests for the WGC
// cadence redraw-flag policy (core/cadence_redraw.hpp) — the decision
// behind win32/capture/WgcCaptureSource.cpp's cadence thread. The
// Win32 cadence path itself is NOT RUN on macOS by design (AGENTS.md);
// these tests pin the DECISION (the house pattern, cf.
// encoder_geometry_test.cpp): the live DIAG defect was a policy
// missing RDW_INVALIDATE — 47,003 cadence ticks yielded 1 frame. If
// the policy ever loses RDW_INVALIDATE again, this test fails here.
#include <gtest/gtest.h>

#include "core/cadence_redraw.hpp"

namespace remotewindows::core {
namespace {

// THE REGRESSION (V4): the policy MUST include RDW_INVALIDATE —
// without it RDW_UPDATENOW processes an EMPTY update region on a
// freshly painted window: no WM_PAINT, no content change, WGC emits
// nothing but the initial composite (47,003 ticks -> 1 frame).
TEST(CadenceRedraw, PolicyIncludesInvalidate) {
  EXPECT_NE(kCadenceRedrawFlags & kRdwInvalidate, 0u);
}

// Child coverage: real apps own child controls; WGC needs the
// composite (including children) to change.
TEST(CadenceRedraw, PolicyCoversChildren) {
  EXPECT_NE(kCadenceRedrawFlags & kRdwAllChildren, 0u);
}

// Async by design: RDW_UPDATENOW must be ABSENT — the sync
// cross-thread block (avg 5.8 ms / max 14.7 ms per call, unbounded on
// a non-pumping owner) is a teardown hazard for the cadence join.
TEST(CadenceRedraw, PolicyIsAsyncNoUpdateNow) {
  EXPECT_EQ(kCadenceRedrawFlags & kRdwUpdateNow, 0u);
}

// The exact policy (pins the whole decision — a future change to the
// flag set must be deliberate and update this test).
TEST(CadenceRedraw, PolicyIsExactlyInvalidateOrAllChildren) {
  EXPECT_EQ(kCadenceRedrawFlags, kRdwInvalidate | kRdwAllChildren);
}

// The flag values match the Win32 SDK macros (the Win32 call site
// static_asserts the same; this pins the portable side).
TEST(CadenceRedraw, FlagValuesMatchWin32Abi) {
  EXPECT_EQ(kRdwInvalidate, 0x00000001u);
  EXPECT_EQ(kRdwErase, 0x00000004u);
  EXPECT_EQ(kRdwAllChildren, 0x00000080u);
  EXPECT_EQ(kRdwUpdateNow, 0x00000100u);
}

}  // namespace
}  // namespace remotewindows::core
