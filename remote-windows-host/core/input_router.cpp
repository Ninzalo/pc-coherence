
#include "core/input_router.hpp"

#include <cmath>

namespace remotewindows::core {

// ---------------------------------------------------- pure mapping helpers

int32_t logicalToPhysical(int32_t logical, uint32_t dpi_percent) {
  const double physical = static_cast<double>(logical) *
                          static_cast<double>(dpi_percent) / 100.0;
  return static_cast<int32_t>(std::llround(physical));
}

int32_t toSendInputAbsolute(int32_t screen_physical_px,
                            int32_t vscreen_origin_px,
                            int32_t vscreen_extent_px) {
  if (vscreen_extent_px <= 1) return 0;
  const double normalized =
      static_cast<double>(screen_physical_px - vscreen_origin_px) * 65535.0 /
      static_cast<double>(vscreen_extent_px - 1);
  const long long rounded = std::llround(normalized);
  if (rounded < 0) return 0;
  if (rounded > 65535) return 65535;
  return static_cast<int32_t>(rounded);
}

const char* inputRouteResultName(InputRouteResult r) {
  switch (r) {
    case InputRouteResult::Injected: return "injected";
    case InputRouteResult::UnknownWindow: return "unknown_window";
    case InputRouteResult::Rejected: return "rejected";
    case InputRouteResult::InjectFailed: return "inject_failed";
  }
  return "unknown";
}

// -------------------------------------------------------------- InputRouter

InputRouter::InputRouter(const WindowRegistry* registry, ISendInputSink* sink,
                         std::function<VirtualScreen()> virtual_screen)
    : registry_(registry),
      sink_(sink),
      virtual_screen_(std::move(virtual_screen)) {}

void InputRouter::mapPoint(const WindowRecord& rec, int32_t logical_x,
                           int32_t logical_y, const VirtualScreen& vs,
                           int32_t* norm_x, int32_t* norm_y) {
  // The client sends logical coordinates in the window's CLIENT space
  // (the captured surface). The registry record carries the WINDOW-rect
  // origin in screen pixels (PHYSICAL post-DPI-fix — Per-Monitor v2
  // declared via app/resources/rwh-host.manifest) + the window's
  // effective DPI:
  //   physical offset = logical * dpi / 100
  //   screen point    = window origin + physical offset
  //   normalized      = (screen - virtual origin) * 65535 / (extent - 1)
  // Out-of-client-area coordinates are NOT clamped to the window (a
  // drag may leave it); only the SendInput absolute space is clamped.
  const int32_t screen_x =
      rec.x + logicalToPhysical(logical_x, rec.dpi_scale_percent);
  const int32_t screen_y =
      rec.y + logicalToPhysical(logical_y, rec.dpi_scale_percent);
  *norm_x = toSendInputAbsolute(screen_x, vs.x, vs.width);
  *norm_y = toSendInputAbsolute(screen_y, vs.y, vs.height);
}

std::vector<InputAction> InputRouter::buildActions(
    const WindowRecord& rec, const protocol::InputEvent& ev,
    const VirtualScreen& vs, bool* injectable) const {
  std::vector<InputAction> actions;
  *injectable = true;
  if (const auto* m = std::get_if<protocol::MouseInput>(&ev.input)) {
    switch (m->kind) {
      case protocol::MouseKind::MOVE: {
        InputAction a{};
        a.kind = InputActionKind::MouseMove;
        mapPoint(rec, m->x, m->y, vs, &a.norm_x, &a.norm_y);
        actions.push_back(std::move(a));
        break;
      }
      case protocol::MouseKind::DOWN:
      case protocol::MouseKind::UP: {
        const bool down = m->kind == protocol::MouseKind::DOWN;
        if (m->button != protocol::MouseButton::LEFT &&
            m->button != protocol::MouseButton::RIGHT) {
          *injectable = false;  // MIDDLE / UNSPECIFIED: not routed
          break;
        }
        const bool left = m->button == protocol::MouseButton::LEFT;
        InputAction a{};
        a.kind = down ? (left ? InputActionKind::MouseLeftDown
                              : InputActionKind::MouseRightDown)
                      : (left ? InputActionKind::MouseLeftUp
                              : InputActionKind::MouseRightUp);
        mapPoint(rec, m->x, m->y, vs, &a.norm_x, &a.norm_y);
        actions.push_back(std::move(a));
        break;
      }
      case protocol::MouseKind::DOUBLE_CLICK: {
        if (m->button != protocol::MouseButton::LEFT) {
          *injectable = false;
          break;
        }
        // SendInput has no double-click flag: two down/up pairs.
        for (int i = 0; i < 2; ++i) {
          InputAction d{};
          d.kind = InputActionKind::MouseLeftDown;
          InputAction u{};
          u.kind = InputActionKind::MouseLeftUp;
          mapPoint(rec, m->x, m->y, vs, &d.norm_x, &d.norm_y);
          u.norm_x = d.norm_x;
          u.norm_y = d.norm_y;
          actions.push_back(std::move(d));
          actions.push_back(std::move(u));
        }
        break;
      }
      case protocol::MouseKind::WHEEL: {
        InputAction a{};
        a.kind = InputActionKind::MouseWheel;
        a.wheel_delta = m->wheel_delta;  // lines; the sink scales by 120
        actions.push_back(std::move(a));
        break;
      }
      default:
        *injectable = false;  // UNSPECIFIED
        break;
    }
  } else if (const auto* k = std::get_if<protocol::KeyInput>(&ev.input)) {
    if (k->windows_vk < 1 || k->windows_vk > 255) {
      *injectable = false;
    } else {
      InputAction a{};
      a.kind = k->key_down ? InputActionKind::KeyDown : InputActionKind::KeyUp;
      a.vk = static_cast<uint16_t>(k->windows_vk);
      actions.push_back(std::move(a));
      // One wire event = exactly one injected key event. A repeat tick
      // (key_down + is_repeat) therefore yields ONE more KeyDown — the
      // target app sees the same repeat cadence the client's OS produced
      // (Windows does not auto-repeat injected keys; the client forwards
      // each repeat as its own event).
    }
  }
  return actions;
}

void InputRouter::applyTracking(SessionInputState& st,
                                const protocol::InputEvent& ev) const {
  if (const auto* m = std::get_if<protocol::MouseInput>(&ev.input)) {
    if (m->kind == protocol::MouseKind::DOWN) {
      st.keys.mouseDown(static_cast<uint32_t>(m->button));
    } else if (m->kind == protocol::MouseKind::UP) {
      st.keys.mouseUp(static_cast<uint32_t>(m->button));
    }
    // MOVE / WHEEL / DOUBLE_CLICK leave button state unchanged.
  } else if (const auto* k = std::get_if<protocol::KeyInput>(&ev.input)) {
    WinKeyEvent ev2;
    ev2.vk = static_cast<uint16_t>(k->windows_vk);
    ev2.modifier_bits = k->modifier_bits;
    ev2.key_down = k->key_down;
    ev2.is_repeat = k->is_repeat;
    st.keys.apply(ev2);  // dedups re-presses; releases on key_up
  }
}

void InputRouter::set_coordinate_trace_hook(CoordinateTraceHook hook) {
  std::lock_guard<std::mutex> lk(mu_);
  trace_hook_ = std::move(hook);
}

InputRouteResult InputRouter::route(SessionKey session,
                                    const protocol::InputEvent& ev) {
  std::lock_guard<std::mutex> lk(mu_);
  if (!sink_ || !registry_) return InputRouteResult::Rejected;
  auto rec = registry_->find(ev.window_id);
  if (!rec) return InputRouteResult::UnknownWindow;

  const VirtualScreen vs = virtual_screen_ ? virtual_screen_()
                                           : VirtualScreen{};
  bool injectable = false;
  const std::vector<InputAction> actions =
      buildActions(*rec, ev, vs, &injectable);

  // P3c DIAGNOSTIC: per-mouse-event coordinate trace (no-op unless a
  // hook is installed — the production app installs one ONLY behind
  // RWH_INPUT_TRACE=1). Fires once per MOUSE event whose record
  // resolved, on every post-resolution outcome. The screen/normalized
  // values are recomputed with the SAME pure helpers mapPoint uses
  // (identical inputs -> identical outputs); the injected mouse
  // actions carry exactly these norm_x/norm_y, and the Win32 sink
  // passes them to SendInput unchanged. Cannot affect the outcome:
  // void, guarded, and invoked after each decision is made.
  const auto* trace_mouse = std::get_if<protocol::MouseInput>(&ev.input);
  auto fire_trace = [&](bool fronted, bool injected_ok) {
    if (!trace_hook_ || !trace_mouse) return;
    CoordinateTrace t;
    t.window_id = ev.window_id;
    t.kind = protocol::mouseKindName(trace_mouse->kind);
    t.button = protocol::mouseButtonName(trace_mouse->button);
    t.wire_x = trace_mouse->x;
    t.wire_y = trace_mouse->y;
    t.rec_x = rec->x;
    t.rec_y = rec->y;
    t.rec_width_px = rec->width_px;
    t.rec_height_px = rec->height_px;
    t.dpi_scale_percent = rec->dpi_scale_percent;
    t.cloaked = rec->cloaked;
    t.vs_x = vs.x;
    t.vs_y = vs.y;
    t.vs_width = vs.width;
    t.vs_height = vs.height;
    t.screen_x =
        rec->x + logicalToPhysical(trace_mouse->x, rec->dpi_scale_percent);
    t.screen_y =
        rec->y + logicalToPhysical(trace_mouse->y, rec->dpi_scale_percent);
    t.norm_x = toSendInputAbsolute(t.screen_x, vs.x, vs.width);
    t.norm_y = toSendInputAbsolute(t.screen_y, vs.y, vs.height);
    t.brought_to_front = fronted;
    t.inject_ok = injected_ok;
    trace_hook_(t);
  };

  if (!injectable || actions.empty()) {
    fire_trace(/*fronted=*/false, /*injected_ok=*/false);
    return InputRouteResult::Rejected;
  }

  // Bring the target window to the foreground FIRST so the injected
  // events land on the window the client is interacting with (the
  // documented approach + foreground-lock limitation live in the
  // Win32SendInput header). A foreground failure is NOT fatal: the
  // input is still injected (it lands on whatever is foreground).
  const bool fronted = sink_->bringToFront(rec->hwnd);
  bool all_ok = true;
  for (const auto& a : actions)
    all_ok = sink_->inject(a) && all_ok;
  if (!all_ok) {
    fire_trace(fronted, /*injected_ok=*/false);
    return InputRouteResult::InjectFailed;
  }

  // Track state only after a fully successful injection, so a failed
  // injection never leaves "pressed" keys behind that a later reset
  // would (pointlessly) release.
  SessionInputState& st = states_[session];
  applyTracking(st, ev);
  st.active_hwnd = rec->hwnd;
  st.has_active = true;
  fire_trace(fronted, /*injected_ok=*/true);
  return InputRouteResult::Injected;
}

size_t InputRouter::resetSession(SessionKey session) {
  std::vector<InputAction> releases;
  {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = states_.find(session);
    if (it == states_.end()) return 0;
    SessionInputState st = std::move(it->second);
    states_.erase(it);
    // Mouse buttons first (press order), then keys (reverse press
    // order, via the tracker).
    for (const uint32_t b : st.keys.mousePressed()) {
      InputAction a{};
      a.kind = b == static_cast<uint32_t>(protocol::MouseButton::LEFT)
                   ? InputActionKind::MouseLeftUp
                   : InputActionKind::MouseRightUp;
      releases.push_back(std::move(a));
    }
    st.keys.resetMouse();
    for (const WinKeyEvent& r : st.keys.resetAll()) {
      InputAction a{};
      a.kind = InputActionKind::KeyUp;
      a.vk = r.vk;
      releases.push_back(std::move(a));
    }
  }
  if (!sink_ || releases.empty()) return 0;
  // NO bringToFront here (see the header): a disconnect must not steal
  // the user's foreground.
  size_t ok = 0;
  for (const auto& r : releases)
    if (sink_->inject(r)) ++ok;
  return ok;
}

void InputRouter::dropSession(SessionKey session) {
  std::lock_guard<std::mutex> lk(mu_);
  states_.erase(session);
}

bool InputRouter::hasTrackedState(SessionKey session) const {
  std::lock_guard<std::mutex> lk(mu_);
  auto it = states_.find(session);
  if (it == states_.end()) return false;
  return it->second.keys.hasPressed() || !it->second.keys.mousePressed().empty();
}

}  // namespace remotewindows::core
