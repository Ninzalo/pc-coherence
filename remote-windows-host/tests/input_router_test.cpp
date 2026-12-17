
// RW-H-018 (H-INPUT, FR-05 host): portable input-routing tests.
//
// Covers the full FR-05 host behavior with a RECORDED FAKE sink (no
// platform calls, deterministic on any host):
//   - window_id -> live HWND resolution via the (real, portable)
//     WindowRegistry
//   - client-space logical -> physical (DPI) -> SendInput 0..65535
//     absolute mapping, asserted with hand-verified literals
//   - mouse (move/left/right/wheel/double-click) + keyboard (down/up/
//     repeat) routing; unsupported buttons/kinds rejected
//   - per-session key/button state tracking + disconnect/reset release
//     (mouse first, keys in reverse press order; no foreground steal)
//   - SessionAuth dispatch: unpaired input_event DENIED by the drop,
//     paired input_event routed (no typed result kind on the wire in
//     schema v0.1.0 — the reply stays empty in both states)
//   - HELLO capability honesty: INPUT + RESIZE advertised (both
//     handled: RW-H-018 / RW-H-020)

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "app/SessionAuth.hpp"
#include "core/input_router.hpp"
#include "core/window_registry.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
namespace core = remotewindows::core;

namespace {

// ----------------------------------------------------------- recorded fake

class FakeSink : public core::ISendInputSink {
 public:
  std::vector<core::InputAction> actions;
  std::vector<std::string> fronted;
  size_t attempts = 0;  // inject() calls (incl. failed ones)
  bool fail_inject = false;

  bool bringToFront(const std::string& hwnd) override {
    fronted.push_back(hwnd);
    return true;
  }
  bool inject(const core::InputAction& action) override {
    ++attempts;
    if (fail_inject) return false;
    actions.push_back(action);
    return true;
  }
};

core::NativeWindowInfo windowInfo(const std::string& hwnd, uint32_t pid,
                                  int32_t x, int32_t y, uint32_t w,
                                  uint32_t h, uint32_t dpi) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.pid = pid;
  i.tid = pid * 10;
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
  i.has_relationships = true;  // all edges nullopt
  return i;
}

// Create one window in the registry and return its durable window_id.
std::string createWindow(core::WindowRegistry& reg, const std::string& hwnd,
                         uint32_t pid, int32_t x, int32_t y, uint32_t w,
                         uint32_t h, uint32_t dpi) {
  auto n = reg.applyEvent(
      {core::WinEventKind::Create, windowInfo(hwnd, pid, x, y, w, h, dpi)});
  if (n.empty() || n[0].kind != core::RegistryNotificationKind::Announce)
    return {};
  return n[0].window_id;
}

proto::MouseInput mouse(proto::MouseKind kind, int32_t x = 0, int32_t y = 0,
                        proto::MouseButton button = proto::MouseButton::LEFT,
                        int32_t wheel = 0) {
  proto::MouseInput m;
  m.kind = kind;
  m.x = x;
  m.y = y;
  m.button = button;
  m.wheel_delta = wheel;
  return m;
}

proto::KeyInput key(uint32_t vk, bool down, bool repeat = false) {
  proto::KeyInput k;
  k.windows_vk = vk;
  k.key_down = down;
  k.is_repeat = repeat;
  return k;
}

}  // namespace

// ------------------------------------------------------- pure mapping tests

TEST(InputRouterMapping, LogicalToPhysicalUsesWindowDpi) {
  EXPECT_EQ(core::logicalToPhysical(100, 100), 100);
  EXPECT_EQ(core::logicalToPhysical(100, 150), 150);
  EXPECT_EQ(core::logicalToPhysical(1, 150), 2);     // 1.5 -> 2 (away from 0)
  EXPECT_EQ(core::logicalToPhysical(101, 150), 152);  // 151.5 -> 152
  EXPECT_EQ(core::logicalToPhysical(0, 200), 0);
  EXPECT_EQ(core::logicalToPhysical(-1, 150), -2);  // -1.5 -> -2
}

TEST(InputRouterMapping, SendInputAbsoluteSpanAndClamp) {
  // 0..65535 spans (extent - 1) physical px of the VIRTUAL screen.
  EXPECT_EQ(core::toSendInputAbsolute(0, 0, 1920), 0);
  EXPECT_EQ(core::toSendInputAbsolute(1919, 0, 1920), 65535);
  EXPECT_EQ(core::toSendInputAbsolute(100, 0, 1920), 3415);   // 3415.06
  EXPECT_EQ(core::toSendInputAbsolute(100, 0, 1080), 6074);   // 6073.68
  // Clamped to the absolute space (outside the virtual screen).
  EXPECT_EQ(core::toSendInputAbsolute(3838, 0, 1920), 65535);  // 2x span
  EXPECT_EQ(core::toSendInputAbsolute(-5, 0, 1920), 0);
  // Degenerate extent.
  EXPECT_EQ(core::toSendInputAbsolute(100, 0, 1), 0);
  // Multi-monitor virtual screen: origin offset matters (span = 3839).
  EXPECT_EQ(core::toSendInputAbsolute(-1920, -1920, 3840), 0);
  EXPECT_EQ(core::toSendInputAbsolute(1919, -1920, 3840), 65535);
  EXPECT_EQ(core::toSendInputAbsolute(0, -1920, 3840), 32776);  // ~0.5 span
}

// ------------------------------------------------------------- routing tests

TEST(InputRouterRoute, MoveResolvesHwndAndMapsCoordinates) {
  core::WindowRegistry reg;
  const std::string wid =
      createWindow(reg, "0x1001", 42, 100, 200, 800, 600, 150);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });

  proto::InputEvent ev;
  ev.window_id = wid;
  ev.input = mouse(proto::MouseKind::MOVE, 100, 100);
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::Injected);

  // The window was brought to the foreground ONCE, by its registry HWND.
  ASSERT_EQ(sink.fronted.size(), 1u);
  EXPECT_EQ(sink.fronted[0], "0x1001");
  // 100,100 @ 150% -> physical offset (150,150) -> screen (250,350):
  //   x: 250*65535/1919 = 8537.65  -> 8538
  //   y: 350*65535/1079 = 21257.88 -> 21258
  ASSERT_EQ(sink.actions.size(), 1u);
  EXPECT_EQ(sink.actions[0].kind, core::InputActionKind::MouseMove);
  EXPECT_EQ(sink.actions[0].norm_x, 8538);
  EXPECT_EQ(sink.actions[0].norm_y, 21258);
  EXPECT_FALSE(router.hasTrackedState(&sink));  // a move holds nothing
}

TEST(InputRouterRoute, MouseButtonsWheelAndDoubleClick) {
  core::WindowRegistry reg;
  const std::string wid = createWindow(reg, "0x1002", 42, 0, 0, 400, 300, 100);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });
  const core::InputRouteResult ok = core::InputRouteResult::Injected;

  // LEFT DOWN at (50,50): x 50*65535/1919 = 1707.53 -> 1708;
  //                       y 50*65535/1079 = 3036.84 -> 3037.
  proto::InputEvent ev;
  ev.window_id = wid;
  ev.input = mouse(proto::MouseKind::DOWN, 50, 50, proto::MouseButton::LEFT);
  EXPECT_EQ(router.route(&sink, ev), ok);
  ev.input = mouse(proto::MouseKind::UP, 50, 50, proto::MouseButton::RIGHT);
  EXPECT_EQ(router.route(&sink, ev), ok);
  ASSERT_EQ(sink.actions.size(), 2u);
  EXPECT_EQ(sink.actions[0].kind, core::InputActionKind::MouseLeftDown);
  EXPECT_EQ(sink.actions[0].norm_x, 1708);
  EXPECT_EQ(sink.actions[0].norm_y, 3037);
  EXPECT_EQ(sink.actions[1].kind, core::InputActionKind::MouseRightUp);
  EXPECT_EQ(sink.actions[1].norm_x, 1708);
  EXPECT_EQ(sink.actions[1].norm_y, 3037);
  // Button state tracked, then released.
  EXPECT_TRUE(router.hasTrackedState(&sink));
  ev.input = mouse(proto::MouseKind::UP, 50, 50, proto::MouseButton::LEFT);
  EXPECT_EQ(router.route(&sink, ev), ok);
  EXPECT_FALSE(router.hasTrackedState(&sink));

  // WHEEL: line delta passthrough (the Win32 sink scales by WHEEL_DELTA).
  // (The LEFT UP release above is a third injected action.)
  ev.input = mouse(proto::MouseKind::WHEEL, 0, 0, proto::MouseButton::LEFT,
                   /*wheel=*/2);
  EXPECT_EQ(router.route(&sink, ev), ok);
  ASSERT_EQ(sink.actions.size(), 4u);
  EXPECT_EQ(sink.actions[3].kind, core::InputActionKind::MouseWheel);
  EXPECT_EQ(sink.actions[3].wheel_delta, 2);

  // DOUBLE_CLICK (left): down-up-down-up at (10,10):
  // x 10*65535/1919 = 341.51 -> 342; y 10*65535/1079 = 607.37 -> 607.
  ev.input = mouse(proto::MouseKind::DOUBLE_CLICK, 10, 10,
                   proto::MouseButton::LEFT);
  EXPECT_EQ(router.route(&sink, ev), ok);
  ASSERT_EQ(sink.actions.size(), 8u);
  const std::vector<core::InputActionKind> expected = {
      core::InputActionKind::MouseLeftDown,
      core::InputActionKind::MouseLeftUp,
      core::InputActionKind::MouseLeftDown,
      core::InputActionKind::MouseLeftUp};
  for (size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(sink.actions[4 + i].kind, expected[i]);
    EXPECT_EQ(sink.actions[4 + i].norm_x, 342);
    EXPECT_EQ(sink.actions[4 + i].norm_y, 607);
  }
  // A double-click leaves no button state behind.
  EXPECT_FALSE(router.hasTrackedState(&sink));

  // MIDDLE button: not routed (not tracked, not injected).
  ev.input = mouse(proto::MouseKind::DOWN, 10, 10, proto::MouseButton::MIDDLE);
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::Rejected);
  EXPECT_EQ(sink.actions.size(), 8u);
}

TEST(InputRouterRoute, KeyboardDownUpAndRepeat) {
  core::WindowRegistry reg;
  const std::string wid = createWindow(reg, "0x1003", 42, 0, 0, 400, 300, 100);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });
  const core::InputRouteResult ok = core::InputRouteResult::Injected;

  proto::InputEvent ev;
  ev.window_id = wid;
  ev.input = key(0x41, true);  // 'A' down
  EXPECT_EQ(router.route(&sink, ev), ok);
  ev.input = key(0x41, true, /*repeat=*/true);  // auto-repeat
  EXPECT_EQ(router.route(&sink, ev), ok);
  ev.input = key(0x41, false);  // 'A' up
  EXPECT_EQ(router.route(&sink, ev), ok);
  ASSERT_EQ(sink.actions.size(), 3u);
  EXPECT_EQ(sink.actions[0].kind, core::InputActionKind::KeyDown);
  EXPECT_EQ(sink.actions[0].vk, 0x41);
  EXPECT_EQ(sink.actions[1].kind, core::InputActionKind::KeyDown);  // repeat
  EXPECT_EQ(sink.actions[1].vk, 0x41);
  EXPECT_EQ(sink.actions[2].kind, core::InputActionKind::KeyUp);
  EXPECT_EQ(sink.actions[2].vk, 0x41);
  EXPECT_FALSE(router.hasTrackedState(&sink));
  // The target was foregrounded for the first (and only) window.
  ASSERT_EQ(sink.fronted.size(), 3u);
  for (const auto& h : sink.fronted) EXPECT_EQ(h, "0x1003");
}

TEST(InputRouterRoute, UnknownWindowIsNotInjected) {
  core::WindowRegistry reg;
  createWindow(reg, "0x1004", 42, 0, 0, 400, 300, 100);
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });

  proto::InputEvent ev;
  ev.window_id = "99999999-8888-7777-6666-555555555555";
  ev.input = mouse(proto::MouseKind::MOVE, 10, 10);
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::UnknownWindow);
  EXPECT_TRUE(sink.actions.empty());
  EXPECT_TRUE(sink.fronted.empty());
}

TEST(InputRouterRoute, InjectFailureLeavesNoTrackedState) {
  core::WindowRegistry reg;
  const std::string wid = createWindow(reg, "0x1005", 42, 0, 0, 400, 300, 100);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  sink.fail_inject = true;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });

  proto::InputEvent ev;
  ev.window_id = wid;
  ev.input = key(0x42, true);  // 'B' down — the injection fails
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::InjectFailed);
  EXPECT_FALSE(router.hasTrackedState(&sink));
  EXPECT_EQ(sink.attempts, 1u);          // the attempt was made...
  EXPECT_TRUE(sink.actions.empty());     // ...but nothing landed
  // A later reset has nothing to release (nothing was tracked).
  EXPECT_EQ(router.resetSession(&sink), 0u);
}

// ------------------------------------------------- key/button state + reset

TEST(InputRouterState, ResetReleasesHeldKeysAndButtonsNoForegroundSteal) {
  core::WindowRegistry reg;
  const std::string wid = createWindow(reg, "0x1006", 42, 0, 0, 400, 300, 100);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });

  proto::InputEvent ev;
  ev.window_id = wid;
  ev.input = key(0x41, true);  // 'A' down
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::Injected);
  ev.input = key(0x42, true);  // 'B' down
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::Injected);
  ev.input = mouse(proto::MouseKind::DOWN, 5, 5);  // left button held
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::Injected);
  const size_t fronted_before = sink.fronted.size();
  ASSERT_EQ(fronted_before, 3u);

  // Disconnect / explicit reset: mouse first (press order), then keys in
  // REVERSE press order (B, then A) — and NO bringToFront (no foreground
  // steal on disconnect).
  EXPECT_EQ(router.resetSession(&sink), 3u);
  ASSERT_EQ(sink.actions.size(), 6u);
  EXPECT_EQ(sink.actions[3].kind, core::InputActionKind::MouseLeftUp);
  EXPECT_EQ(sink.actions[4].kind, core::InputActionKind::KeyUp);
  EXPECT_EQ(sink.actions[4].vk, 0x42);
  EXPECT_EQ(sink.actions[5].kind, core::InputActionKind::KeyUp);
  EXPECT_EQ(sink.actions[5].vk, 0x41);
  EXPECT_EQ(sink.fronted.size(), fronted_before);
  EXPECT_FALSE(router.hasTrackedState(&sink));
  // Idempotent: a second reset releases nothing.
  EXPECT_EQ(router.resetSession(&sink), 0u);
}

TEST(InputRouterState, DropSessionClearsWithoutInjection) {
  core::WindowRegistry reg;
  const std::string wid = createWindow(reg, "0x1007", 42, 0, 0, 400, 300, 100);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });

  proto::InputEvent ev;
  ev.window_id = wid;
  ev.input = key(0x43, true);  // 'C' down
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::Injected);
  EXPECT_TRUE(router.hasTrackedState(&sink));
  router.dropSession(&sink);
  EXPECT_FALSE(router.hasTrackedState(&sink));
  EXPECT_EQ(sink.actions.size(), 1u);  // nothing extra injected
  EXPECT_EQ(router.resetSession(&sink), 0u);
}

// --------------------------------------------------- SessionAuth dispatch

namespace {

const char* kUnknownUuid = "12121212-2222-3333-4444-555555555555";

struct InputHarness {
  uint64_t now = 1'000'000'000ull;
  core::WindowRegistry registry;
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router;
  app::PairingHost host;
  app::ControlServices services{nullptr, nullptr};
  std::shared_ptr<app::SessionAuth> session;
  std::string code;
  std::string window_id;
  static constexpr const char* kHwnd = "0x2001";

  InputHarness() : router(&registry, &sink, [this] { return vs; }) {
    host.beginEpoch(now);
    code = host.currentCode();
    services.input = &router;
    session = std::make_shared<app::SessionAuth>(
        &host, "DESKTOP-PC", [this] { return now; }, &services);
    window_id = createWindow(registry, kHwnd, 42, 0, 0, 400, 300, 100);
  }

  proto::Envelope hello() const {
    proto::Envelope e;
    e.kind = "hello";
    proto::Hello h;
    h.product_name = "macos-client";
    h.app_version = "0.1.0";
    e.payload = h;
    return e;
  }

  bool pairUp() {
    auto o1 = session->handle(hello());
    std::string nonce;
    for (const auto& e : o1) {
      if (e.kind != "pairing_challenge") continue;
      if (const auto* pc = std::get_if<proto::PairingChallenge>(&e.payload))
        if (pc->challenge_nonce.has_value()) nonce = *pc->challenge_nonce;
    }
    proto::Envelope attempt;
    attempt.kind = "pairing_challenge";
    proto::PairingChallenge pc;
    pc.one_time_code = code;
    pc.challenge_nonce = nonce;
    pc.host_name = "DESKTOP-PC";
    attempt.payload = pc;
    auto o2 = session->handle(attempt);
    if (o2.empty() || o2[0].kind != "pairing_result") return false;
    const auto* pr = std::get_if<proto::PairingResult>(&o2[0].payload);
    return pr && pr->accepted;
  }

  proto::Envelope inputEvent(std::variant<proto::MouseInput, proto::KeyInput>
                                 input) const {
    proto::Envelope e;
    e.kind = "input_event";
    e.sequence = 1;
    proto::InputEvent iv;
    iv.window_id = window_id;
    iv.input = std::move(input);
    e.payload = std::move(iv);
    return e;
  }
};

}  // namespace

TEST(InputSessionDispatch, UnpairedInputEventIsDeniedByDrop) {
  InputHarness h;
  // No pairing yet: the session is Unpaired.
  EXPECT_EQ(h.session->state(), app::SessionState::Unpaired);
  auto replies = h.session->handle(
      h.inputEvent(proto::MouseInput{proto::MouseKind::MOVE,
                                     proto::MouseButton::LEFT, 10, 10, 0}));
  // Denied: no typed result kind in schema v0.1.0 -> drop, and NOTHING
  // was routed or injected.
  EXPECT_TRUE(replies.empty());
  EXPECT_TRUE(h.sink.actions.empty());
  EXPECT_TRUE(h.sink.fronted.empty());
  EXPECT_FALSE(h.session->lastInputRoute().has_value());
}

TEST(InputSessionDispatch, PairedInputEventIsRouted) {
  InputHarness h;
  ASSERT_TRUE(h.pairUp());
  ASSERT_EQ(h.session->state(), app::SessionState::Paired);

  // A schema-INVALID window_id would be rejected by the server-side
  // validator before the handler; the handler-level dispatch is what is
  // under test here. Route a real move...
  auto replies = h.session->handle(
      h.inputEvent(proto::MouseInput{proto::MouseKind::MOVE,
                                     proto::MouseButton::LEFT, 10, 10, 0}));
  // input_event has NO typed result envelope -> empty reply EVEN when
  // paired, but the event was routed to the resolved HWND.
  EXPECT_TRUE(replies.empty());
  ASSERT_EQ(h.sink.fronted.size(), 1u);
  EXPECT_EQ(h.sink.fronted[0], InputHarness::kHwnd);
  ASSERT_EQ(h.sink.actions.size(), 1u);
  EXPECT_EQ(h.sink.actions[0].kind, core::InputActionKind::MouseMove);
  EXPECT_EQ(h.session->lastInputRoute(), core::InputRouteResult::Injected);

  // ...and a keyboard key.
  replies = h.session->handle(
      h.inputEvent(proto::KeyInput{0x45, 0, true, false}));  // 'E' down
  EXPECT_TRUE(replies.empty());
  ASSERT_EQ(h.sink.actions.size(), 2u);
  EXPECT_EQ(h.sink.actions[1].kind, core::InputActionKind::KeyDown);
  EXPECT_EQ(h.sink.actions[1].vk, 0x45);

  // ...and a target the registry does not know -> recorded, not injected.
  {
    proto::InputEvent bad;
    bad.window_id = kUnknownUuid;
    bad.input = proto::MouseInput{proto::MouseKind::MOVE,
                                  proto::MouseButton::LEFT, 1, 1, 0};
    proto::Envelope e;
    e.kind = "input_event";
    e.sequence = 2;
    e.payload = bad;
    replies = h.session->handle(e);
  }
  EXPECT_TRUE(replies.empty());
  EXPECT_EQ(h.session->lastInputRoute(), core::InputRouteResult::UnknownWindow);
  EXPECT_EQ(h.sink.actions.size(), 2u);

  // Disconnect semantics: the held 'E' is released by the router's
  // reset (the handler calls it in onDisconnection; exercised directly
  // here with the same per-connection session key).
  EXPECT_EQ(h.router.resetSession(h.session.get()), 1u);
  ASSERT_EQ(h.sink.actions.size(), 3u);
  EXPECT_EQ(h.sink.actions[2].kind, core::InputActionKind::KeyUp);
  EXPECT_EQ(h.sink.actions[2].vk, 0x45);
}

TEST(InputSessionDispatch, HelloAdvertisesInputAndResize) {
  InputHarness h;
  const auto replies = h.session->handle(h.hello());
  ASSERT_FALSE(replies.empty());
  ASSERT_EQ(replies[0].kind, "hello");
  const auto* hello = std::get_if<proto::Hello>(&replies[0].payload);
  ASSERT_NE(hello, nullptr);
  const bool has_input =
      std::find(hello->capabilities.begin(), hello->capabilities.end(),
                proto::Capability::INPUT) != hello->capabilities.end();
  const bool has_resize =
      std::find(hello->capabilities.begin(), hello->capabilities.end(),
                proto::Capability::RESIZE) != hello->capabilities.end();
  const bool has_multi =
      std::find(hello->capabilities.begin(), hello->capabilities.end(),
                proto::Capability::MULTI_WINDOW) != hello->capabilities.end();
  EXPECT_TRUE(has_input);      // RW-H-018: input is now handled (real)
  EXPECT_TRUE(has_resize);     // RW-H-020: resize_request is now handled
  EXPECT_TRUE(has_multi);      // unchanged (RW-H-017)
}

// ------------------------------------------------- P3c DIAGNOSTIC traces

// P3c DIAGNOSTIC (branch diag/p3c-coordinate-trace): the coordinate
// trace hook must fire EXACTLY ONCE per routed MOUSE event carrying
// the FULL mapping chain, and must not fire for keyboard events or
// when no hook is installed. These tests pin the traced values with
// the SAME hand-verified literals the mapping tests use, so a future
// change to the trace (or to the mapping it mirrors) cannot silently
// diverge.

namespace {

// Records every CoordinateTrace the router fires.
struct TraceRecorder {
  std::vector<core::CoordinateTrace> traces;
  core::CoordinateTraceHook hook() {
    return [this](const core::CoordinateTrace& t) { traces.push_back(t); };
  }
};

}  // namespace

TEST(InputRouterTrace, FiresOncePerMouseEventWithFullCoordinateChain) {
  core::WindowRegistry reg;
  const std::string wid =
      createWindow(reg, "0x2001", 42, 100, 200, 800, 600, 150);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });
  TraceRecorder rec;
  router.set_coordinate_trace_hook(rec.hook());

  // A mouse MOVE: one trace, full chain.
  proto::InputEvent ev;
  ev.window_id = wid;
  ev.input = mouse(proto::MouseKind::MOVE, 100, 100);
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::Injected);
  ASSERT_EQ(rec.traces.size(), 1u);
  const core::CoordinateTrace& t = rec.traces[0];
  EXPECT_EQ(t.window_id, wid);
  EXPECT_STREQ(t.kind, "move");
  // The test helper's `mouse()` defaults the button to LEFT — the
  // trace faithfully reports the WIRE payload's button field.
  EXPECT_STREQ(t.button, "left");
  EXPECT_EQ(t.wire_x, 100);
  EXPECT_EQ(t.wire_y, 100);
  EXPECT_EQ(t.rec_x, 100);
  EXPECT_EQ(t.rec_y, 200);
  EXPECT_EQ(t.rec_width_px, 800u);
  EXPECT_EQ(t.rec_height_px, 600u);
  EXPECT_EQ(t.dpi_scale_percent, 150u);
  EXPECT_FALSE(t.cloaked);
  EXPECT_EQ(t.vs_x, 0);
  EXPECT_EQ(t.vs_y, 0);
  EXPECT_EQ(t.vs_width, 1920);
  EXPECT_EQ(t.vs_height, 1080);
  // 100,100 @ 150% -> physical offset (150,150) -> screen (250,350):
  //   x: 250*65535/1919 = 8537.65  -> 8538
  //   y: 350*65535/1079 = 21257.88 -> 21258
  EXPECT_EQ(t.screen_x, 250);
  EXPECT_EQ(t.screen_y, 350);
  EXPECT_EQ(t.norm_x, 8538);
  EXPECT_EQ(t.norm_y, 21258);
  EXPECT_TRUE(t.brought_to_front);
  EXPECT_TRUE(t.inject_ok);
  // The traced normalized pair must EQUAL what was actually injected
  // (the trace mirrors the mapping, it does not replace it).
  ASSERT_EQ(sink.actions.size(), 1u);
  EXPECT_EQ(sink.actions[0].norm_x, t.norm_x);
  EXPECT_EQ(sink.actions[0].norm_y, t.norm_y);

  // A mouse DOWN (left): a SECOND trace (one per event), button left.
  proto::InputEvent ev2;
  ev2.window_id = wid;
  ev2.input = mouse(proto::MouseKind::DOWN, 50, 60);
  EXPECT_EQ(router.route(&sink, ev2), core::InputRouteResult::Injected);
  ASSERT_EQ(rec.traces.size(), 2u);
  EXPECT_STREQ(rec.traces[1].kind, "down");
  EXPECT_STREQ(rec.traces[1].button, "left");
  EXPECT_EQ(rec.traces[1].wire_x, 50);
  EXPECT_EQ(rec.traces[1].wire_y, 60);
}

TEST(InputRouterTrace, MultiMonitorNegativeOriginChain) {
  // The defect scenario's shape: a window on a SECONDARY monitor at a
  // negative origin, 150% DPI, virtual screen spanning both monitors.
  core::WindowRegistry reg;
  const std::string wid =
      createWindow(reg, "0x2002", 42, -1920, 0, 1920, 1080, 150);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  core::VirtualScreen vs{-1920, 0, 3840, 1080};
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });
  TraceRecorder rec;
  router.set_coordinate_trace_hook(rec.hook());

  proto::InputEvent ev;
  ev.window_id = wid;
  ev.input = mouse(proto::MouseKind::DOWN, 640, 360);
  EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::Injected);
  ASSERT_EQ(rec.traces.size(), 1u);
  const core::CoordinateTrace& t = rec.traces[0];
  EXPECT_EQ(t.rec_x, -1920);
  EXPECT_EQ(t.rec_y, 0);
  EXPECT_EQ(t.dpi_scale_percent, 150u);
  EXPECT_EQ(t.vs_x, -1920);
  EXPECT_EQ(t.vs_width, 3840);
  // 640,360 @ 150% -> physical offset (960,540) -> screen (-960,540):
  //   x: (-960 - (-1920))*65535/3839 = 960*65535/3839 = 16388.02 -> 16388
  //   y: 540*65535/1079 = 32797.87 -> 32798
  EXPECT_EQ(t.screen_x, -960);
  EXPECT_EQ(t.screen_y, 540);
  EXPECT_EQ(t.norm_x, 16388);
  EXPECT_EQ(t.norm_y, 32798);
  ASSERT_EQ(sink.actions.size(), 1u);
  EXPECT_EQ(sink.actions[0].norm_x, t.norm_x);
  EXPECT_EQ(sink.actions[0].norm_y, t.norm_y);
}

TEST(InputRouterTrace, SilentWithoutHookAndForKeysAndUnknownWindow) {
  core::WindowRegistry reg;
  const std::string wid =
      createWindow(reg, "0x2003", 42, 0, 0, 800, 600, 100);
  ASSERT_FALSE(wid.empty());
  FakeSink sink;
  core::VirtualScreen vs{0, 0, 1920, 1080};

  // No hook installed: routing works exactly as before (trace off).
  {
    core::InputRouter router(&reg, &sink, [&vs] { return vs; });
    proto::InputEvent ev;
    ev.window_id = wid;
    ev.input = mouse(proto::MouseKind::MOVE, 10, 10);
    EXPECT_EQ(router.route(&sink, ev), core::InputRouteResult::Injected);
  }

  // Hook installed: KEY events must NOT trace (mouse-only), and an
  // UNKNOWN window must NOT trace (the record never resolved).
  core::InputRouter router(&reg, &sink, [&vs] { return vs; });
  TraceRecorder rec;
  router.set_coordinate_trace_hook(rec.hook());

  proto::InputEvent kev;
  kev.window_id = wid;
  kev.input = key(0x41, true);  // 'A' down
  EXPECT_EQ(router.route(&sink, kev), core::InputRouteResult::Injected);

  proto::InputEvent uev;
  uev.window_id = "no-such-window";
  uev.input = mouse(proto::MouseKind::MOVE, 1, 1);
  EXPECT_EQ(router.route(&sink, uev), core::InputRouteResult::UnknownWindow);

  EXPECT_TRUE(rec.traces.empty());
}
