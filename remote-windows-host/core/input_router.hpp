
#ifndef RWH_CORE_INPUT_ROUTER_HPP
#define RWH_CORE_INPUT_ROUTER_HPP

// RW-H-018 (H-INPUT, FR-05 host): portable routing of a paired client's
// input_event (protocol v0.1.0 InputEvent) to the target window.
//
//   window_id --(WindowRegistry)--> WindowRecord (hwnd + client-area
//   geometry in physical pixels + dpi_scale_percent)
//   logical client coords --(DPI)--> physical screen pixels
//   --(virtual-screen box)--> SendInput 0..65535 absolute pair
//   --> ISendInputSink (Win32: SetForegroundWindow + SendInput).
//
// The router is THREAD-SAFE (one worker thread per signaling connection
// may route concurrently) and owns the per-session key/button state:
// FR-05 requires "disconnect/reset clears key state", so on a
// disconnect the signaling handler calls resetSession(), which releases
// every key and mouse button the session is still holding.
//
// PORTABLE: no platform headers — the seam is ISendInputSink (a
// recording fake in tests, Win32SendInput in production).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/input.hpp"          // KeyStateTracker
#include "core/input_sink.hpp"
#include "core/protocol_types.hpp"
#include "core/window_registry.hpp"

namespace remotewindows::core {

// ---------------------------------------------------- pure mapping helpers

// Logical (client-announced, DPI-scaled) client-space offset -> physical
// pixels at the window's effective DPI (registry dpi_scale_percent, e.g.
// 150 at 150% scaling). Half away from zero.
int32_t logicalToPhysical(int32_t logical, uint32_t dpi_percent);

// Absolute physical screen pixel -> SendInput 0..65535 normalized
// coordinate for one axis. `vscreen_origin_px`/`vscreen_extent_px` are
// the virtual-screen bounding box (all monitors, physical pixels);
// MOUSEEVENTF_ABSOLUTE spans that box, not the primary monitor.
// Clamped to 0..65535; a degenerate extent (<= 1 px) maps to 0.
int32_t toSendInputAbsolute(int32_t screen_physical_px,
                            int32_t vscreen_origin_px,
                            int32_t vscreen_extent_px);

// ------------------------------------------------------------- route result

enum class InputRouteResult {
  Injected,       // resolved + every action injected
  UnknownWindow,  // window_id not in the live window registry
  Rejected,       // payload not injectable (unsupported button/kind/vk)
  InjectFailed,   // the platform sink reported a failed injection
};

const char* inputRouteResultName(InputRouteResult r);

// -------------------------------------------------------------- InputRouter

class InputRouter {
 public:
  // Stable per-connection identity (the SessionAuth* the handler
  // passes); the router never dereferences it.
  using SessionKey = const void*;

  // `registry`: the live window registry (window_id -> record).
  // `sink`: the platform injection seam. `virtual_screen`: provider for
  // the live virtual-screen box (production: system metrics; tests: a
  // fixed box); empty = degenerate 1x1 (all coordinates map to 0).
  InputRouter(const WindowRegistry* registry, ISendInputSink* sink,
              std::function<VirtualScreen()> virtual_screen = {});

  // Resolve `ev.window_id` via the registry, map coordinates, bring the
  // window to the foreground, and inject. Per-session key/button state
  // is updated ONLY after a fully successful injection (a failed
  // injection must not leave tracked state behind). Returns the outcome
  // (the caller audit-logs it; input_event has NO typed result envelope
  // in schema v0.1.0, so there is no wire reply either way).
  //
  // Mouse: MOVE/DOWN/UP (LEFT or RIGHT; MIDDLE and UNSPECIFIED are
  // rejected — they are not tracked or injected), DOUBLE_CLICK (LEFT:
  // down-up-down-up), WHEEL (line delta passthrough).
  // Keyboard: the client's windows_vk down/up; one wire event = one
  // injected key event (a repeat tick is another down event — the
  // target sees the client's OS repeat cadence, since Windows does not
  // auto-repeat injected keys). The client's own modifier keys arrive
  // as their own vk down/up events, which is what the virtual-key
  // state on Windows is built from; KeyInput.modifier_bits is audit
  // context only and is never re-injected.
  InputRouteResult route(SessionKey session, const protocol::InputEvent& ev);

  // Disconnect / explicit reset (FR-05 "disconnect/reset clears key
  // state"): release every key and mouse button `session` is still
  // holding, then clear its state. Mouse buttons first (press order),
  // then keys (reverse press order, via KeyStateTracker::resetAll).
  //
  // DELIBERATELY does NOT bring any window to the foreground: a
  // disconnect must not steal the user's foreground, and a KEYUP for a
  // key that is not physically pressed is a no-op for the foreground
  // app. Returns the number of release actions successfully injected.
  size_t resetSession(SessionKey session);

  // Forget the session's tracked state WITHOUT injecting releases (e.g.
  // the target window no longer exists; the connection is gone).
  void dropSession(SessionKey session);

  // Whether the session currently tracks any pressed key or button.
  bool hasTrackedState(SessionKey session) const;

 private:
  struct SessionInputState {
    KeyStateTracker keys;  // keys (press order) + mouse buttons
    std::string active_hwnd;  // last successfully routed window (debug)
    bool has_active = false;
  };

  // Map a logical client-space point to the SendInput normalized pair.
  static void mapPoint(const WindowRecord& rec, int32_t logical_x,
                       int32_t logical_y, const VirtualScreen& vs,
                       int32_t* norm_x, int32_t* norm_y);

  std::vector<InputAction> buildActions(const WindowRecord& rec,
                                        const protocol::InputEvent& ev,
                                        const VirtualScreen& vs,
                                        bool* injectable) const;
  void applyTracking(SessionInputState& st,
                     const protocol::InputEvent& ev) const;

  const WindowRegistry* registry_;
  ISendInputSink* sink_;
  std::function<VirtualScreen()> virtual_screen_;
  mutable std::mutex mu_;
  std::map<SessionKey, SessionInputState> states_;
};

}  // namespace remotewindows::core

#endif  // RWH_CORE_INPUT_ROUTER_HPP
