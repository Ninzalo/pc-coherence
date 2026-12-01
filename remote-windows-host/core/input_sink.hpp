
#ifndef RWH_CORE_INPUT_SINK_HPP
#define RWH_CORE_INPUT_SINK_HPP

// RW-H-018 (H-INPUT, FR-05 host): the portable input-injection seam.
//
// The paired-client KVM control path (plan FR-05) ends in exactly two
// platform operations: bring the target window to the foreground, and
// inject one mapped input action. This header defines the seam the
// portable router (core/input_router.hpp) calls, so the ENTIRE
// routing/mapping/state logic is unit-testable on any host with a
// recording fake — the Win32 implementation (win32/input/
// Win32SendInput) is the only translation unit that touches the real
// desktop (SetForegroundWindow + SendInput).
//
// PORTABLE: no platform headers.

#include <cstdint>
#include <string>

namespace remotewindows::core {

// One injected input action. The Win32 sink maps these 1:1 onto
// SendInput INPUT structs (MOUSEEVENTF_*/KEYEVENTF_*); the mapping is
// construct-only in the smoke test (no live input).
enum class InputActionKind {
  MouseMove,
  MouseLeftDown,
  MouseLeftUp,
  MouseRightDown,
  MouseRightUp,
  MouseWheel,
  KeyDown,
  KeyUp,
};

// A mapped input action, ready for injection. Mouse coordinates are
// ALREADY in the SendInput absolute normalized space (0..65535 over the
// virtual screen): the router does all coordinate/DPI mapping (portable
// + unit-tested), and a sink MUST NOT re-map them.
struct InputAction {
  InputActionKind kind = InputActionKind::MouseMove;
  // Mouse: normalized absolute coordinates, 0..65535 (virtual screen).
  int32_t norm_x = 0;
  int32_t norm_y = 0;
  // Wheel: signed delta in LINES (positive = up), per the protocol
  // wheel_delta field (PROTOCOL §5.1); the Win32 sink multiplies by
  // WHEEL_DELTA (120). Coordinates are irrelevant for wheel actions.
  int32_t wheel_delta = 0;
  // Keys: the Windows virtual-key code (VK_*), as sent by the client
  // (protocol KeyInput.windows_vk).
  uint16_t vk = 0;
};

// Bounding box of all monitors (the VIRTUAL screen) in physical pixels.
// SendInput MOUSEEVENTF_ABSOLUTE coordinates span this box, not the
// primary monitor — the production provider reads the live system
// metrics; tests supply a fixed box.
struct VirtualScreen {
  int32_t x = 0;
  int32_t y = 0;
  int32_t width = 1;
  int32_t height = 1;
};

// The platform seam for injecting input into the host desktop.
class ISendInputSink {
 public:
  virtual ~ISendInputSink() = default;

  // Bring the window (the registry's opaque handle string) to the
  // foreground if it is not already the foreground window. Returns
  // false when the token is malformed or foregrounding failed (input is
  // still routed — the injected events land on whatever is foreground);
  // see the Win32SendInput header for the documented foreground
  // approach + foreground-lock limitation.
  virtual bool bringToFront(const std::string& hwnd) = 0;

  // Inject one mapped action. Returns false when the platform call
  // failed.
  virtual bool inject(const InputAction& action) = 0;
};

}  // namespace remotewindows::core

#endif  // RWH_CORE_INPUT_SINK_HPP
