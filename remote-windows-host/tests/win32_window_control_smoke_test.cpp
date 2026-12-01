
// RW-H-019 (H-WINDOWS, plan Stage 3A source-side dismissal): Win32
// window-action adapter smoke test.
//
// SAFETY CONTRACT (this file + its CMake target): CONSTRUCT-ONLY. The
// test asserts that the PostMessage parameters for REQUEST_CLOSE build
// exactly as the SAFE CLOSE contract requires (WM_CLOSE, 0, 0 — the
// application's window procedure decides; the host never
// DestroyWindows) and that the ShowWindow commands map to the
// documented SW_MINIMIZE / SW_RESTORE values. It also feeds ONLY
// malformed handle tokens to activate/minimize/restore/requestClose,
// which fail the local parse BEFORE any Win32 call — no real window
// control ever reaches the user's interactive session from the test
// suite (NEVER a wild handle; NEVER a valid token). The real
// execution path (SetForegroundWindow / ShowWindow / PostMessage on a
// live window) is NOT RUN by the test suite; it is the production
// path of the interactive-session host, covered portably over the
// fake seam by window_action_test.

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <type_traits>

#include "win32/windows/Win32WindowControl.hpp"

using namespace remotewindows;
namespace core = remotewindows::core;
namespace win32 = remotewindows::win32;

TEST(Win32WindowControlSmoke, AdapterImplementsThePortableSeam) {
  // Compile-time: the Win32 adapter IS the IWindowControl surface the
  // portable WindowActionService (core/window_control.hpp) executes
  // against — and that surface has NO destroy/terminate method (the
  // never-force-kill rule is structural).
  static_assert(std::is_base_of_v<core::IWindowControl,
                                  win32::Win32WindowControl>);
  SUCCEED();
}

TEST(Win32WindowControlSmoke, BuildCloseMessageIsWmCloseZeroParams) {
  UINT msg = 0;
  WPARAM wparam = 1;
  LPARAM lparam = 2;
  ASSERT_TRUE(win32::Win32WindowControl::buildCloseMessage(msg, wparam,
                                                           lparam));
  // The REQUEST_CLOSE post is exactly WM_CLOSE with zero parameters:
  // the application owns the close decision (its unsaved-data prompt,
  // if any, is the app's own UI visible in the mirrored stream).
  EXPECT_EQ(msg, WM_CLOSE);
  EXPECT_EQ(wparam, 0);
  EXPECT_EQ(lparam, 0);
}

TEST(Win32WindowControlSmoke, BuildShowCommandMapsToSwCommands) {
  EXPECT_EQ(win32::Win32WindowControl::buildShowCommand(
                win32::ShowCommand::Minimize),
            SW_MINIMIZE);
  EXPECT_EQ(win32::Win32WindowControl::buildShowCommand(
                win32::ShowCommand::Restore),
            SW_RESTORE);
}

TEST(Win32WindowControlSmoke, MalformedTokensFailBeforeAnyWin32Call) {
  // Construct-only: every token below is MALFORMED, so each call fails
  // the local handle parse and returns before ANY Win32 window API is
  // invoked — no SetForegroundWindow / ShowWindow / PostMessage ever
  // runs against the user's session from this test. (The parser is the
  // same "0x"+hex contract the registry's HwndKeyImpl emits; a valid
  // token must NEVER be fed here — that would drive a real window.)
  win32::Win32WindowControl c;

  // activate (SetForegroundWindow surface): malformed -> false
  EXPECT_FALSE(c.activate(""));
  EXPECT_FALSE(c.activate("nothex"));
  EXPECT_FALSE(c.activate("0x"));
  EXPECT_FALSE(c.activate("0xZZ"));
  EXPECT_FALSE(c.activate("1A2B"));        // missing "0x" prefix
  EXPECT_FALSE(c.activate("0x1A2Bjunk"));  // trailing garbage
  EXPECT_FALSE(c.activate("0x-1"));        // negative

  // minimize / restore (ShowWindow surface): malformed -> false
  EXPECT_FALSE(c.minimize(""));
  EXPECT_FALSE(c.minimize("0x"));
  EXPECT_FALSE(c.minimize("bogus"));
  EXPECT_FALSE(c.restore(""));
  EXPECT_FALSE(c.restore("0xZZ"));
  EXPECT_FALSE(c.restore("0x1A2Bjunk"));

  // requestClose (PostMessage WM_CLOSE surface): malformed -> Failed,
  // nothing posted. (A valid token here would post a REAL WM_CLOSE to
  // a live window — never done from the test suite.)
  EXPECT_EQ(c.requestClose("", 1), core::WindowCloseOutcome::Failed);
  EXPECT_EQ(c.requestClose("0x", 1), core::WindowCloseOutcome::Failed);
  EXPECT_EQ(c.requestClose("nothex", 1), core::WindowCloseOutcome::Failed);
  EXPECT_EQ(c.requestClose("0xZZ", 1), core::WindowCloseOutcome::Failed);
}
