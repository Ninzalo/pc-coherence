
// RW-H-019 (H-WINDOWS, plan Stage 3A source-side dismissal +
// FR-02/FR-03 client-facing window management): portable window-action
// tests.
//
// Covers the full host window_action behavior with RECORDED FAKE seams
// (no platform calls, deterministic on any host):
//   - each allow-listed action (activate/minimize/restore/
//     stop_streaming/request_close) executes through the seam and
//     returns the typed WindowActionResult
//   - target resolution window_id -> registry record (unknown window
//     -> typed not_found; NOTHING is executed — never a wild handle)
//   - unpaired -> denied (nothing executed); non-allow-listed action
//     -> rejected (nothing executed)
//   - SAFE CLOSE: request_close on an AUXILIARY window posts WM_CLOSE
//     (NEVER DestroyWindow); on a MAIN window it is stop_streaming
//     (never a terminate); a refused close reports status=failed and
//     the window STAYS (not force-removed from the registry)
//   - SessionAuth request dispatch: unpaired window_action denied with
//     the typed result; paired window_action executed through the
//     injected service (request_id/kind/window_id echoed on the
//     window_action_result envelope); a missing service keeps the
//     legacy not_implemented placeholder (byte-identical)

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "app/SessionAuth.hpp"
#include "core/window_control.hpp"
#include "core/window_registry.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
namespace core = remotewindows::core;

namespace {

// ----------------------------------------------------------- recorded fakes

// Records every seam call. `close_outcome` drives the request_close
// result; `fail_next` makes the next activate/minimize/restore call
// report a platform failure.
class FakeWindowControl : public core::IWindowControl {
 public:
  struct Op {
    proto::WindowActionKind action;
    std::string hwnd;
  };
  std::vector<Op> ops;                 // activate / minimize / restore
  std::vector<std::string> close_posts;  // requestClose calls (WM_CLOSE)
  core::WindowCloseOutcome close_outcome = core::WindowCloseOutcome::Closed;
  bool fail_next = false;

  // NOTE: the seam has NO destroy/terminate surface at all — the
  // "NEVER DestroyWindow / force-kill" rule is structural: the only
  // close path that exists is requestClose (WM_CLOSE post).

  bool activate(const std::string& hwnd) override {
    ops.push_back({proto::WindowActionKind::ACTIVATE, hwnd});
    if (fail_next) {
      fail_next = false;
      return false;
    }
    return true;
  }
  bool minimize(const std::string& hwnd) override {
    ops.push_back({proto::WindowActionKind::MINIMIZE, hwnd});
    if (fail_next) {
      fail_next = false;
      return false;
    }
    return true;
  }
  bool restore(const std::string& hwnd) override {
    ops.push_back({proto::WindowActionKind::RESTORE, hwnd});
    if (fail_next) {
      fail_next = false;
      return false;
    }
    return true;
  }
  core::WindowCloseOutcome requestClose(const std::string& hwnd,
                                        uint32_t /*bounded_wait_ms*/) override {
    close_posts.push_back(hwnd);
    return close_outcome;
  }
};

class FakeStopper : public core::ICaptureSessionStopper {
 public:
  std::vector<std::string> stopped;
  core::StopSessionOutcome outcome = core::StopSessionOutcome::Stopped;

  core::StopSessionOutcome stop(const std::string& window_id) override {
    stopped.push_back(window_id);
    return outcome;
  }
};

// ------------------------------------------------------------- registry help

core::NativeWindowInfo windowInfo(const std::string& hwnd, uint32_t pid) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.pid = pid;
  i.tid = pid * 10;
  i.has_title = true;
  i.title = "T";
  i.has_class = true;
  i.window_class = "App";
  i.has_geometry = true;
  i.x = 0;
  i.y = 0;
  i.width_px = 400;
  i.height_px = 300;
  i.dpi_scale_percent = 100;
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
                         uint32_t pid) {
  auto n = reg.applyEvent(
      {core::WinEventKind::Create, windowInfo(hwnd, pid)});
  if (n.empty() || n[0].kind != core::RegistryNotificationKind::Announce)
    return {};
  return n[0].window_id;
}

// A harness with a registry (one MAIN anchor + one AUXILIARY member),
// the fake seams, and the service under test.
struct ServiceHarness {
  core::WindowRegistry registry;
  FakeWindowControl control;
  FakeStopper stopper;
  core::WindowActionService service;
  std::string main_id;    // role Main (session anchor)
  std::string aux_id;     // role Auxiliary (session member)

  ServiceHarness() : service(&registry, &control, &stopper) {
    registry.registerSession("sess-1", 42);
    main_id = createWindow(registry, "0x3001", 42);
    registry.setSessionAnchor("sess-1", main_id);
    aux_id = createWindow(registry, "0x3002", 42);
    registry.associateWindow(aux_id, "sess-1");
  }

  static constexpr const char* kMainHwnd = "0x3001";
  static constexpr const char* kAuxHwnd = "0x3002";

  proto::WindowAction action(const std::string& window_id,
                             proto::WindowActionKind kind) const {
    proto::WindowAction a;
    a.window_id = window_id;
    a.kind = kind;
    return a;
  }
};

const char* kUnknownUuid = "99999999-8888-7777-6666-555555555555";

}  // namespace

// ------------------------------------------- allow-listed actions (paired)

TEST(WindowActionService, ActivateExecutesAndReturnsOk) {
  ServiceHarness h;
  auto r = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::ACTIVATE), /*paired=*/true);
  EXPECT_EQ(r.state, proto::WindowActionResultState::OK);
  EXPECT_EQ(r.kind, proto::WindowActionKind::ACTIVATE);
  EXPECT_EQ(r.window_id, h.aux_id);
  EXPECT_TRUE(r.error_code.empty());
  ASSERT_EQ(h.control.ops.size(), 1u);
  EXPECT_EQ(h.control.ops[0].action, proto::WindowActionKind::ACTIVATE);
  EXPECT_EQ(h.control.ops[0].hwnd, ServiceHarness::kAuxHwnd);  // resolved
}

TEST(WindowActionService, MinimizeExecutesAndReturnsOk) {
  ServiceHarness h;
  auto r = h.service.handle(
      h.action(h.main_id, proto::WindowActionKind::MINIMIZE), /*paired=*/true);
  EXPECT_EQ(r.state, proto::WindowActionResultState::OK);
  EXPECT_EQ(r.kind, proto::WindowActionKind::MINIMIZE);
  EXPECT_EQ(r.window_id, h.main_id);
  ASSERT_EQ(h.control.ops.size(), 1u);
  EXPECT_EQ(h.control.ops[0].action, proto::WindowActionKind::MINIMIZE);
  EXPECT_EQ(h.control.ops[0].hwnd, ServiceHarness::kMainHwnd);
}

TEST(WindowActionService, RestoreExecutesAndReturnsOk) {
  ServiceHarness h;
  auto r = h.service.handle(
      h.action(h.main_id, proto::WindowActionKind::RESTORE), /*paired=*/true);
  EXPECT_EQ(r.state, proto::WindowActionResultState::OK);
  EXPECT_EQ(r.kind, proto::WindowActionKind::RESTORE);
  EXPECT_EQ(r.window_id, h.main_id);
  ASSERT_EQ(h.control.ops.size(), 1u);
  EXPECT_EQ(h.control.ops[0].action, proto::WindowActionKind::RESTORE);
  EXPECT_EQ(h.control.ops[0].hwnd, ServiceHarness::kMainHwnd);
}

TEST(WindowActionService, PlatformFailureIsTypedFailed) {
  ServiceHarness h;
  h.control.fail_next = true;
  auto r = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::ACTIVATE), /*paired=*/true);
  EXPECT_EQ(r.state, proto::WindowActionResultState::FAILED);
  EXPECT_EQ(r.kind, proto::WindowActionKind::ACTIVATE);
  EXPECT_EQ(r.window_id, h.aux_id);
  EXPECT_EQ(r.error_code, "action_failed");
  EXPECT_FALSE(r.safe_message.empty());
}

TEST(WindowActionService, StopStreamingStopsOnlyThatSession) {
  ServiceHarness h;
  auto r = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::STOP_STREAMING),
      /*paired=*/true);
  EXPECT_EQ(r.state, proto::WindowActionResultState::OK);
  EXPECT_EQ(r.kind, proto::WindowActionKind::STOP_STREAMING);
  EXPECT_EQ(r.window_id, h.aux_id);
  // ONLY the target window's session is stopped (FR-04: a dialog
  // closing must not stop the parent stream) — exactly one stop call,
  // for the target window_id, and no window operations at all.
  ASSERT_EQ(h.stopper.stopped.size(), 1u);
  EXPECT_EQ(h.stopper.stopped[0], h.aux_id);
  EXPECT_TRUE(h.control.ops.empty());
  EXPECT_TRUE(h.control.close_posts.empty());
}

TEST(WindowActionService, StopStreamingIdempotentWhenAlreadyStopped) {
  ServiceHarness h;
  h.stopper.outcome = core::StopSessionOutcome::AlreadyStopped;
  auto r = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::STOP_STREAMING),
      /*paired=*/true);
  // The window is unshared either way: idempotent OK.
  EXPECT_EQ(r.state, proto::WindowActionResultState::OK);
  EXPECT_TRUE(r.error_code.empty());
  ASSERT_EQ(h.stopper.stopped.size(), 1u);
}

TEST(WindowActionService, StopStreamingFailureIsTypedFailed) {
  ServiceHarness h;
  h.stopper.outcome = core::StopSessionOutcome::Failed;
  auto r = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::STOP_STREAMING),
      /*paired=*/true);
  EXPECT_EQ(r.state, proto::WindowActionResultState::FAILED);
  EXPECT_EQ(r.error_code, "stream_stop_failed");
  ASSERT_EQ(h.stopper.stopped.size(), 1u);
}

// ------------------------------------------------------------- target gate

TEST(WindowActionService, UnknownWindowIsNotFoundAndNothingExecutes) {
  ServiceHarness h;
  for (auto kind : {proto::WindowActionKind::ACTIVATE,
                    proto::WindowActionKind::MINIMIZE,
                    proto::WindowActionKind::RESTORE,
                    proto::WindowActionKind::STOP_STREAMING,
                    proto::WindowActionKind::REQUEST_CLOSE}) {
    SCOPED_TRACE(proto::windowActionKindName(kind));
    auto r = h.service.handle(h.action(kUnknownUuid, kind), /*paired=*/true);
    EXPECT_EQ(r.state, proto::WindowActionResultState::DENIED);
    EXPECT_EQ(r.error_code, "not_found");
    EXPECT_EQ(r.window_id, kUnknownUuid);
  }
  // NEVER a wild handle: no seam call of any kind reached the fakes.
  EXPECT_TRUE(h.control.ops.empty());
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.stopper.stopped.empty());
}

TEST(WindowActionService, UnpairedIsDeniedAndNothingExecutes) {
  ServiceHarness h;
  auto r = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::ACTIVATE),
      /*paired=*/false);
  EXPECT_EQ(r.state, proto::WindowActionResultState::DENIED);
  EXPECT_EQ(r.error_code, "not_paired");
  EXPECT_EQ(r.window_id, h.aux_id);
  EXPECT_FALSE(r.safe_message.empty());
  // PROTOCOL §6: unpaired -> nothing is executed.
  EXPECT_TRUE(h.control.ops.empty());
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.stopper.stopped.empty());
}

TEST(WindowActionService, NonAllowListedActionIsRejected) {
  ServiceHarness h;
  // UNSPECIFIED...
  auto r1 = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::UNSPECIFIED),
      /*paired=*/true);
  EXPECT_EQ(r1.state, proto::WindowActionResultState::DENIED);
  EXPECT_EQ(r1.error_code, "not_allowed");
  // ...and a value outside the known enum range (a corrupted / future
  // wire value must be rejected too — no arbitrary operations).
  auto r2 = h.service.handle(
      h.action(h.aux_id,
               static_cast<proto::WindowActionKind>(99)),
      /*paired=*/true);
  EXPECT_EQ(r2.state, proto::WindowActionResultState::DENIED);
  EXPECT_EQ(r2.error_code, "not_allowed");
  EXPECT_TRUE(h.control.ops.empty());
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.stopper.stopped.empty());
}

// ------------------------------------------------------------ safe close

TEST(WindowActionService, RequestCloseAuxiliaryPostsWmCloseNotDestroy) {
  ServiceHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Closed;
  auto r = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::REQUEST_CLOSE),
      /*paired=*/true);
  EXPECT_EQ(r.state, proto::WindowActionResultState::OK);
  EXPECT_EQ(r.kind, proto::WindowActionKind::REQUEST_CLOSE);
  EXPECT_EQ(r.window_id, h.aux_id);
  // The close was POSTED to the app (WM_CLOSE via the seam)...
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  EXPECT_EQ(h.control.close_posts[0], ServiceHarness::kAuxHwnd);
  // ...and NEVER force-removed / destroyed by the host (structural:
  // the seam has no destroy surface — see the fake's note).
  EXPECT_TRUE(h.control.ops.empty());
  EXPECT_TRUE(h.stopper.stopped.empty());  // auxiliary: no unshare either
}

TEST(WindowActionService, RequestCloseMainIsStopStreamingNotTerminate) {
  ServiceHarness h;
  auto r = h.service.handle(
      h.action(h.main_id, proto::WindowActionKind::REQUEST_CLOSE),
      /*paired=*/true);
  // MAIN window: request_close = stop_streaming (unshare ONLY) — the
  // host NEVER terminates/kills the application.
  EXPECT_EQ(r.state, proto::WindowActionResultState::OK);
  EXPECT_EQ(r.kind, proto::WindowActionKind::REQUEST_CLOSE);
  EXPECT_EQ(r.window_id, h.main_id);
  ASSERT_EQ(h.stopper.stopped.size(), 1u);
  EXPECT_EQ(h.stopper.stopped[0], h.main_id);
  // No close post, no window operations (the seam has no destroy
  // surface at all — the never-terminate rule is structural).
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.control.ops.empty());
}

TEST(WindowActionService, RequestCloseMainFailedStopIsTypedFailed) {
  ServiceHarness h;
  h.stopper.outcome = core::StopSessionOutcome::Failed;
  auto r = h.service.handle(
      h.action(h.main_id, proto::WindowActionKind::REQUEST_CLOSE),
      /*paired=*/true);
  EXPECT_EQ(r.state, proto::WindowActionResultState::FAILED);
  EXPECT_EQ(r.error_code, "stream_stop_failed");
  EXPECT_TRUE(h.control.close_posts.empty());  // still no close attempt
}

TEST(WindowActionService, RequestCloseRefusedReportsFailedAndWindowStays) {
  ServiceHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  auto r = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::REQUEST_CLOSE),
      /*paired=*/true);
  // A refused close (the app kept the window — e.g. its unsaved-data
  // dialog) -> status=FAILED + the window STAYS VISIBLE (not
  // force-removed): the client keeps its presentation and reports the
  // failure; the registry's window_remove is the authoritative close
  // signal whenever the app eventually closes.
  EXPECT_EQ(r.state, proto::WindowActionResultState::FAILED);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_EQ(r.kind, proto::WindowActionKind::REQUEST_CLOSE);
  EXPECT_EQ(r.window_id, h.aux_id);
  EXPECT_FALSE(r.safe_message.empty());
  // The close WAS requested (once)...
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  EXPECT_EQ(h.control.close_posts[0], ServiceHarness::kAuxHwnd);
  // ...and the host has no force-destroy surface to call (structural:
  // the seam exposes only requestClose).
  // The window is still live in the registry (the client's presentation
  // target survives the refused close).
  ASSERT_TRUE(h.registry.find(h.aux_id).has_value());
}

TEST(WindowActionService, RequestCloseFailedPostIsTypedFailed) {
  ServiceHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Failed;
  auto r = h.service.handle(
      h.action(h.aux_id, proto::WindowActionKind::REQUEST_CLOSE),
      /*paired=*/true);
  EXPECT_EQ(r.state, proto::WindowActionResultState::FAILED);
  EXPECT_EQ(r.error_code, "close_failed");
  ASSERT_TRUE(h.registry.find(h.aux_id).has_value());
}

// --------------------------------------------- SessionAuth request dispatch

namespace {

struct DispatchHarness {
  uint64_t now = 1'000'000'000ull;
  core::WindowRegistry registry;
  FakeWindowControl control;
  FakeStopper stopper;
  core::WindowActionService service;
  app::PairingHost host;
  app::ControlServices services{nullptr, nullptr};
  std::shared_ptr<app::SessionAuth> session;
  std::string code;
  std::string aux_id;

  DispatchHarness() : service(&registry, &control, &stopper) {
    registry.registerSession("sess-1", 42);
    aux_id = createWindow(registry, "0x3002", 42);
    registry.associateWindow(aux_id, "sess-1");
    host.beginEpoch(now);
    code = host.currentCode();
    services.window = &service;
    session = std::make_shared<app::SessionAuth>(
        &host, "DESKTOP-PC", [this] { return now; }, &services);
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

  proto::Envelope windowAction(proto::WindowActionKind kind,
                               std::optional<uint32_t> request_id = 7) const {
    proto::Envelope e;
    e.kind = "window_action";
    e.request_id = request_id;
    proto::WindowAction wa;
    wa.window_id = aux_id;
    wa.kind = kind;
    e.payload = wa;
    return e;
  }

  const proto::WindowActionResult* resultOf(
      const std::vector<proto::Envelope>& replies) {
    if (replies.empty() || replies[0].kind != "window_action_result")
      return nullptr;
    return std::get_if<proto::WindowActionResult>(&replies[0].payload);
  }
};

}  // namespace

TEST(WindowActionDispatch, UnpairedWindowActionDeniedTyped) {
  DispatchHarness h;
  EXPECT_EQ(h.session->state(), app::SessionState::Unpaired);
  auto replies =
      h.session->handle(h.windowAction(proto::WindowActionKind::ACTIVATE));
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(replies[0].kind, "window_action_result");
  EXPECT_EQ(replies[0].request_id.value_or(0), 7u);  // echoed
  const auto* r = h.resultOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->state, proto::WindowActionResultState::DENIED);
  EXPECT_EQ(r->error_code, "not_paired");
  EXPECT_EQ(r->window_id, h.aux_id);
  EXPECT_EQ(r->kind, proto::WindowActionKind::ACTIVATE);
  // Nothing was executed.
  EXPECT_TRUE(h.control.ops.empty());
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.stopper.stopped.empty());
}

TEST(WindowActionDispatch, PairedWindowActionExecutedAndReplyTyped) {
  DispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  ASSERT_EQ(h.session->state(), app::SessionState::Paired);

  auto replies =
      h.session->handle(h.windowAction(proto::WindowActionKind::RESTORE));
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(replies[0].kind, "window_action_result");
  EXPECT_EQ(replies[0].request_id.value_or(0), 7u);  // echoed
  const auto* r = h.resultOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->state, proto::WindowActionResultState::OK);
  EXPECT_TRUE(r->error_code.empty());
  EXPECT_EQ(r->window_id, h.aux_id);
  EXPECT_EQ(r->kind, proto::WindowActionKind::RESTORE);
  // Executed through the seam against the registry-resolved target.
  ASSERT_EQ(h.control.ops.size(), 1u);
  EXPECT_EQ(h.control.ops[0].action, proto::WindowActionKind::RESTORE);
  EXPECT_EQ(h.control.ops[0].hwnd, "0x3002");
}

TEST(WindowActionDispatch, PairedUnknownWindowIsNotFoundTyped) {
  DispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  proto::Envelope e;
  e.kind = "window_action";
  e.request_id = 8;
  proto::WindowAction wa;
  wa.window_id = kUnknownUuid;
  wa.kind = proto::WindowActionKind::REQUEST_CLOSE;
  e.payload = wa;
  auto replies = h.session->handle(e);
  ASSERT_EQ(replies.size(), 1u);
  const auto* r = h.resultOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->state, proto::WindowActionResultState::DENIED);
  EXPECT_EQ(r->error_code, "not_found");
  EXPECT_EQ(r->window_id, kUnknownUuid);
  EXPECT_TRUE(h.control.close_posts.empty());
}

TEST(WindowActionDispatch, PairedWithoutServiceIsLegacyNotImplemented) {
  // The legacy placeholder stays byte-identical when no service is
  // injected (the selftest + any pre-injection wiring).
  DispatchHarness h;
  h.services.window = nullptr;
  ASSERT_TRUE(h.pairUp());
  auto replies =
      h.session->handle(h.windowAction(proto::WindowActionKind::ACTIVATE));
  ASSERT_EQ(replies.size(), 1u);
  const auto* r = h.resultOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->state, proto::WindowActionResultState::DENIED);
  EXPECT_EQ(r->error_code, "not_implemented");
  EXPECT_TRUE(h.control.ops.empty());
}
