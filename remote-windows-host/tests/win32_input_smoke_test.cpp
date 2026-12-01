
// RW-H-018 (H-INPUT, FR-05 host): Win32 SendInput adapter smoke test.
//
// SAFETY CONTRACT (this file + its CMake target): CONSTRUCT-ONLY. The
// test asserts that Win32SendInput::buildInput fills the windows.h
// INPUT struct exactly as the portable router mapped the action
// (flags, coordinates, wheel scaling, extended-key handling) and that
// HwndFromKey parses the registry's opaque handle tokens. It NEVER
// calls SendInput — no live input is injected into the user's
// interactive session — and it never brings a real window to the
// foreground (only malformed tokens are fed to bringToFront, which
// fail the parse BEFORE any Win32 call). The real injection path
// (bringToFront + SendInput on a live window) is NOT RUN by the test
// suite; it is the production path of the interactive-session host.

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "win32/input/Win32SendInput.hpp"

using namespace remotewindows;
namespace core = remotewindows::core;
namespace win32 = remotewindows::win32;

namespace {

core::InputAction action(core::InputActionKind kind, int32_t x = 0,
                         int32_t y = 0, int32_t wheel = 0, uint16_t vk = 0) {
  core::InputAction a{};
  a.kind = kind;
  a.norm_x = x;
  a.norm_y = y;
  a.wheel_delta = wheel;
  a.vk = vk;
  return a;
}

}  // namespace

TEST(Win32InputSmoke, HwndFromKeyParsesRegistryTokens) {
  EXPECT_EQ(win32::HwndFromKey("0x1A2B"),
            reinterpret_cast<HWND>(0x1A2B));
  EXPECT_EQ(win32::HwndFromKey("0x0"), reinterpret_cast<HWND>(0));
  EXPECT_EQ(win32::HwndFromKey("0xFFFFFFFF"),
            reinterpret_cast<HWND>(0xFFFFFFFFull));
  // Malformed tokens: nullptr (never a wild handle).
  EXPECT_EQ(win32::HwndFromKey(""), nullptr);
  EXPECT_EQ(win32::HwndFromKey("0x"), nullptr);
  EXPECT_EQ(win32::HwndFromKey("nothex"), nullptr);
  EXPECT_EQ(win32::HwndFromKey("0xZZ"), nullptr);
  EXPECT_EQ(win32::HwndFromKey("1A2B"), nullptr);
  EXPECT_EQ(win32::HwndFromKey("0x1A2Bjunk"), nullptr);
}

TEST(Win32InputSmoke, BuildInputMouseActionsCarryAbsoluteFlags) {
  INPUT in{};
  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::MouseMove, 1234, 5678), in));
  EXPECT_EQ(in.type, INPUT_MOUSE);
  EXPECT_EQ(in.mi.dx, 1234);
  EXPECT_EQ(in.mi.dy, 5678);
  EXPECT_EQ(in.mi.dwFlags, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE);
  EXPECT_EQ(in.mi.mouseData, 0);

  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::MouseLeftDown, 100, 200), in));
  EXPECT_EQ(in.mi.dx, 100);
  EXPECT_EQ(in.mi.dy, 200);
  EXPECT_EQ(in.mi.dwFlags, MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_ABSOLUTE);

  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::MouseLeftUp, 100, 200), in));
  EXPECT_EQ(in.mi.dwFlags, MOUSEEVENTF_LEFTUP | MOUSEEVENTF_ABSOLUTE);

  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::MouseRightDown, 300, 400), in));
  EXPECT_EQ(in.mi.dwFlags, MOUSEEVENTF_RIGHTDOWN | MOUSEEVENTF_ABSOLUTE);

  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::MouseRightUp, 300, 400), in));
  EXPECT_EQ(in.mi.dwFlags, MOUSEEVENTF_RIGHTUP | MOUSEEVENTF_ABSOLUTE);
}

TEST(Win32InputSmoke, BuildInputWheelScalesByWheelDelta) {
  INPUT in{};
  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::MouseWheel, 0, 0, /*wheel=*/2), in));
  EXPECT_EQ(in.type, INPUT_MOUSE);
  // Protocol wheel_delta is in LINES (positive = up); SendInput wheel
  // units are WHEEL_DELTA (120) per line.
  EXPECT_EQ(in.mi.mouseData, static_cast<LONG>(2 * WHEEL_DELTA));
  EXPECT_EQ(in.mi.dwFlags, MOUSEEVENTF_WHEEL);  // no ABSOLUTE for wheel
  EXPECT_EQ(in.mi.dx, 0);
  EXPECT_EQ(in.mi.dy, 0);

  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::MouseWheel, 0, 0, /*wheel=*/-1), in));
  EXPECT_EQ(in.mi.mouseData, static_cast<LONG>(-WHEEL_DELTA));
}

TEST(Win32InputSmoke, BuildInputKeyActionsUseVirtualKeyCode) {
  INPUT in{};
  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::KeyDown, 0, 0, 0, 0x41), in));  // 'A'
  EXPECT_EQ(in.type, INPUT_KEYBOARD);
  EXPECT_EQ(in.ki.wVk, 0x41);
  EXPECT_EQ(in.ki.dwFlags, KEYEVENTF_KEYDOWN);

  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::KeyUp, 0, 0, 0, 0x41), in));
  EXPECT_EQ(in.ki.wVk, 0x41);
  EXPECT_EQ(in.ki.dwFlags, KEYEVENTF_KEYUP);
}

TEST(Win32InputSmoke, BuildInputSetsExtendedKeyFlag) {
  INPUT in{};
  // Arrow cluster: extended keys need KEYEVENTF_EXTENDEDKEY.
  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::KeyDown, 0, 0, 0, 0x25 /*VK_LEFT*/), in));
  EXPECT_EQ(in.ki.wVk, 0x25);
  EXPECT_EQ(in.ki.dwFlags, KEYEVENTF_KEYDOWN | KEYEVENTF_EXTENDEDKEY);

  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::KeyUp, 0, 0, 0, 0x5B /*VK_LWIN*/), in));
  EXPECT_EQ(in.ki.wVk, 0x5B);
  EXPECT_EQ(in.ki.dwFlags, KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY);

  // A plain letter: no extended flag.
  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::KeyDown, 0, 0, 0, 0x5A /*VK_Z*/), in));
  EXPECT_EQ(in.ki.dwFlags, KEYEVENTF_KEYDOWN);
}

TEST(Win32InputSmoke, BuildInputZeroesTheStructFirst) {
  // A prior (stale) struct must not leak into a wheel action: buildInput
  // zero-initializes before filling.
  INPUT in{};
  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::KeyDown, 0, 0, 0, 0x41), in));
  ASSERT_TRUE(win32::Win32SendInput::buildInput(
      action(core::InputActionKind::MouseWheel, 0, 0, 1), in));
  EXPECT_EQ(in.mi.dx, 0);
  EXPECT_EQ(in.mi.dy, 0);
  EXPECT_EQ(in.mi.mouseData, static_cast<LONG>(WHEEL_DELTA));
  EXPECT_EQ(in.mi.dwExtraInfo, 0);
  EXPECT_EQ(in.mi.time, 0);
}

TEST(Win32InputSmoke, BringToFrontRejectsMalformedTokenBeforeAnyWin32Call) {
  // SAFETY: malformed tokens fail the parse before GetForegroundWindow /
  // SetForegroundWindow are ever reached, so this cannot disturb the
  // user's session.
  win32::Win32SendInput sink;
  EXPECT_FALSE(sink.bringToFront(""));
  EXPECT_FALSE(sink.bringToFront("nothex"));
  EXPECT_FALSE(sink.bringToFront("0xZZ"));
  // inject() is deliberately NOT exercised: it would call SendInput and
  // inject live input into the user's interactive session.
}
