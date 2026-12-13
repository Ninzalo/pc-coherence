// FIX-PROCESSWAITER-SYNCHRONIZE (2026-12-13, H-CATALOG): portable unit
// tests for the close_app bounded exit-wait process access mask
// (core/exit_wait_access.hpp) — the mask the REAL pid-fallback
// OpenProcess in win32/catalog/Win32ProcessWaiter.cpp must use. The
// Win32 seam itself is NOT RUN on macOS by design (AGENTS.md); these
// tests pin the MASK (the house pattern, cf. cadence_redraw_test.cpp).
//
// THE REGRESSION (PROVEN A/B on DESKTOP-PC session 1, 2026-12-13): the
// pid-fallback opened the handle with PROCESS_QUERY_LIMITED_INFORMATION
// (0x1000) ONLY — NO SYNCHRONIZE (0x00100000). A process handle opened
// without SYNCHRONIZE cannot be waited on: WaitForSingleObjectEx fails
// INSTANTLY (WAIT_FAILED), the seam maps WAIT_FAILED -> StillRunning,
// and the bounded exit-wait drains its whole budget in ~20 ms ->
// close_app returns a false-negative close_refused @~320 ms even though
// the pid is correct and the process is alive (the packaged app exits
// ~3 s later). The portable close_app suite could NOT catch this — it
// injects a FAKE IProcessWaiter, which cannot observe the real seam's
// access mask (the suite passed 505/505 with the bug present). If the
// mask ever loses SYNCHRONIZE again, these tests fail HERE on the Mac
// suite.
#include <gtest/gtest.h>

#include "core/exit_wait_access.hpp"

namespace remotewindows::core {
namespace {

// THE REGRESSION: the exit-wait pid-fallback mask MUST include
// SYNCHRONIZE — without it the process handle is not waitable and every
// WaitForSingleObjectEx slice fails instantly (WAIT_FAILED ->
// StillRunning -> close_refused @~320 ms for a live process).
TEST(ExitWaitAccess, MaskIncludesSynchronize) {
  EXPECT_NE(kExitWaitProcessAccessMask & kSynchronize, 0u);
}

// The query bit must REMAIN: the seam still needs to query the process;
// the fix ADDS SYNCHRONIZE, it never replaces the query access.
TEST(ExitWaitAccess, MaskIncludesQueryLimitedInformation) {
  EXPECT_NE(kExitWaitProcessAccessMask & kProcessQueryLimitedInformation,
            0u);
}

// The exact mask (pins the whole decision — a future change to the mask
// must be deliberate and update this test).
TEST(ExitWaitAccess, MaskIsExactlyQueryLimitedOrSynchronize) {
  EXPECT_EQ(kExitWaitProcessAccessMask,
            kProcessQueryLimitedInformation | kSynchronize);
}

// The bit values match the Win32 SDK macros (the Win32 call site
// static_asserts the same; this pins the portable side).
TEST(ExitWaitAccess, BitValuesMatchWin32Abi) {
  EXPECT_EQ(kProcessQueryLimitedInformation, 0x001000u);
  EXPECT_EQ(kSynchronize, 0x00100000u);
}

}  // namespace
}  // namespace remotewindows::core