
// RW-H-020 (H-WINDOWS, plan FR-04 "the Host resizes the remote window
// when requested" — host half): portable window-resize tests.
//
// Covers the full host resize_request behavior with a RECORDED FAKE
// seam (no platform calls, deterministic on any host):
//   - a paired resize_request resizes the registry-resolved window to
//     the requested size through the seam (SIZE ONLY — the seam
//     records the applied width/height) and returns the typed
//     resize_ack (ok + the applied, post-clamp size)
//   - out-of-range sizes are CLAMPED to the documented bounds (the
//     platform's min tracking size / monitor work area with the
//     documented floor/ceiling) and the ack carries the APPLIED size
//   - unknown window -> not_found, NOTHING executed (never a wild
//     handle); unpaired -> not_paired, nothing executed
//   - a zero dimension -> invalid_size (rejected, nothing executed);
//     a platform resize failure -> resize_failed; a missing seam ->
//     not_implemented (legacy placeholder)
//   - MINIMIZED window: the resize is still applied (the documented
//     behavior: it takes effect on restore; the host never
//     auto-restores — the seam has no restore surface at all, so the
//     rule is structural)
//   - MAXIMIZED window: the resize is still applied (the documented
//     behavior: the explicit size wins and the window leaves the
//     maximized state — a platform effect, the portable service
//     executes unconditionally)
//   - SessionAuth request dispatch: unpaired resize_request denied
//     with the typed result; paired resize_request executed through
//     the injected service (request_id echoed on the resize_ack
//     envelope); a missing service keeps the legacy not_implemented
//     placeholder (byte-identical)
//   - P4a ACK TRUTHFULNESS (D1d secondary finding): the ack reports
//     the ACTUALLY-APPLIED rect RE-READ through the seam after the
//     resize (queryAppliedSize) — NOT a tautological echo of the
//     clamped request. A WM_WINDOWPOSCHANGING veto (the window keeps
//     its size), a platform constraint snap under a clamp, and a
//     failed re-read (documented fallback to the clamped request) are
//     all covered over the scripted fake
//   - GEOMETRY EMISSION: after the programmatic resize, the registry's
//     existing geometry-change detection (the WinEvent LOCATIONCHANGE
//     path — the test drives the same LocationChange event the Win32
//     adapter delivers after SetWindowPos fires the hook) re-announces
//     the new geometry to the PAIRED client (the documented
//     re-announce workaround, RW-H-017)

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/SessionAuth.hpp"
#include "app/window_emitter.hpp"
#include "core/resize_service.hpp"
#include "core/window_registry.hpp"
#include "network/signaling_client.hpp"
#include "network/signaling_server.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
namespace core = remotewindows::core;
namespace netns = remotewindows::net;

namespace {

// Validates the registry's opaque handle-token format (the "0x"+hex
// contract the Win32 adapters parse — the fake fails malformed tokens
// exactly like the real seam: before any platform call).
bool validToken(const std::string& t) {
  if (t.size() < 3 || t[0] != '0' || (t[1] != 'x' && t[1] != 'X'))
    return false;
  for (size_t i = 2; i < t.size(); ++i) {
    const char c = t[i];
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                     (c >= 'A' && c <= 'F');
    if (!hex) return false;
  }
  return true;
}

// ----------------------------------------------------------- recorded fake

// Records every seam call. `bounds` is what querySizeBounds reports;
// `bounds_query_failed` simulates a platform query failure (the
// service must fall back to its documented floor/ceiling);
// `resize_fails` simulates a failed platform resize call.
// P4a (D1d secondary — ACK TRUTHFULNESS): `applied_override` scripts
// the rect the window ACTUALLY has after resizeWindow returns
// (nullopt = the platform applied the last request exactly — the
// normal case); `applied_query_fails` simulates a failed applied-rect
// re-read. Every queryAppliedSize call is recorded WITH its outcome
// in `applied_reads`.
class FakeResizeControl : public core::IWindowResizeControl {
 public:
  core::ResizeBounds bounds{100, 100, 1600, 1200};
  bool bounds_query_failed = false;
  bool resize_fails = false;
  std::optional<std::pair<uint32_t, uint32_t>> applied_override;
  bool applied_query_fails = false;

  struct Op {
    std::string hwnd;
    uint32_t width = 0;
    uint32_t height = 0;
  };
  std::vector<Op> resizes;  // every resizeWindow call (the recorded
                            // SetWindowPos sizes)

  // P4a: every queryAppliedSize call (the applied-rect re-reads),
  // recorded WITH the outcome — reported=false for a failed re-read
  // (outputs untouched).
  struct AppliedRead {
    std::string hwnd;
    bool reported = false;
    uint32_t width = 0;
    uint32_t height = 0;
  };
  std::vector<AppliedRead> applied_reads;
  int bounds_queries = 0;

  bool querySizeBounds(const std::string& hwnd_key,
                       core::ResizeBounds& out) override {
    if (!validToken(hwnd_key)) return false;  // no wild handle, ever
    ++bounds_queries;
    if (bounds_query_failed) return false;
    out = bounds;
    return true;
  }
  bool resizeWindow(const std::string& hwnd_key, uint32_t width_px,
                    uint32_t height_px) override {
    if (!validToken(hwnd_key)) return false;  // no wild handle, ever
    resizes.push_back({hwnd_key, width_px, height_px});
    return !resize_fails;
  }
  // P4a: the applied-rect re-read. Default behavior: report the LAST
  // recorded resize size (the platform applied the request exactly —
  // the normal case, so the pre-P4a tests keep their semantics).
  // `applied_override` simulates a WM_WINDOWPOSCHANGING veto / a
  // platform constraint snap / rounding (the applied rect DIFFERS
  // from the request); `applied_query_fails` simulates a failed
  // re-read (outputs untouched).
  bool queryAppliedSize(const std::string& hwnd_key, uint32_t& out_width_px,
                        uint32_t& out_height_px) override {
    if (!validToken(hwnd_key)) return false;  // no wild handle, ever
    if (applied_query_fails) {
      applied_reads.push_back({hwnd_key, false, 0, 0});
      return false;
    }
    if (applied_override.has_value()) {
      out_width_px = applied_override->first;
      out_height_px = applied_override->second;
    } else if (!resizes.empty()) {
      out_width_px = resizes.back().width;
      out_height_px = resizes.back().height;
    } else {
      applied_reads.push_back({hwnd_key, false, 0, 0});
      return false;  // nothing applied yet: nothing to report
    }
    applied_reads.push_back({hwnd_key, true, out_width_px, out_height_px});
    return true;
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

// A harness with a registry (one session-anchored window), the fake
// seam, and the service under test.
struct ServiceHarness {
  core::WindowRegistry registry;
  FakeResizeControl control;
  core::WindowResizeService service;
  std::string win_id;

  ServiceHarness() : service(&registry, &control) {
    registry.registerSession("sess-1", 42);
    win_id = createWindow(registry, "0x5001", 42);
    registry.setSessionAnchor("sess-1", win_id);
  }

  static constexpr const char* kHwnd = "0x5001";

  proto::ResizeRequest request(uint32_t w, uint32_t h) const {
    proto::ResizeRequest r;
    r.window_id = win_id;
    r.client_width_px = w;
    r.client_height_px = h;
    return r;
  }
};

const char* kUnknownUuid = "99999999-8888-7777-6666-555555555555";

}  // namespace

// ------------------------------------------------------- resize execution

TEST(ResizeService, PairedResizeExecutesViaSeamAndAckCarriesAppliedSize) {
  ServiceHarness h;
  auto r = h.service.handle(h.request(800, 600), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  EXPECT_EQ(r.window_id, h.win_id);
  EXPECT_EQ(r.actual_width_px, 800u);
  EXPECT_EQ(r.actual_height_px, 600u);
  // Executed through the seam against the registry-resolved target
  // (the opaque HWND token — never the UUID).
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].hwnd, ServiceHarness::kHwnd);
  EXPECT_EQ(h.control.resizes[0].width, 800u);
  EXPECT_EQ(h.control.resizes[0].height, 600u);
}

TEST(ResizeService, OutOfRangeSizeIsClampedToUpperBounds) {
  ServiceHarness h;  // fake bounds: 100x100 .. 1600x1200
  auto r = h.service.handle(h.request(4000, 2000), /*paired=*/true);
  // CLAMP (the documented behavior — never reject a finite in-wire
  // size): applied at the boundary, the ack carries the applied size.
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.actual_width_px, 1600u);
  EXPECT_EQ(r.actual_height_px, 1200u);
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].width, 1600u);
  EXPECT_EQ(h.control.resizes[0].height, 1200u);
}

TEST(ResizeService, OutOfRangeSizeIsClampedToLowerBounds) {
  ServiceHarness h;  // fake bounds: 100x100 .. 1600x1200
  auto r = h.service.handle(h.request(10, 500), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.actual_width_px, 100u);   // clamped up
  EXPECT_EQ(r.actual_height_px, 500u);  // in range, unchanged
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].width, 100u);
  EXPECT_EQ(h.control.resizes[0].height, 500u);
}

TEST(ResizeService, PlatformBoundsRefineTheFloorAndCeiling) {
  // The platform reports a LARGER minimum than the floor and a SMALLER
  // maximum than the ceiling: the platform facts win (min = the window
  // minimum tracking size, max = the monitor work area).
  ServiceHarness h;
  h.control.bounds = {200, 150, 900, 700};
  auto big = h.service.handle(h.request(2000, 1500), /*paired=*/true);
  EXPECT_TRUE(big.ok);
  EXPECT_EQ(big.actual_width_px, 900u);
  EXPECT_EQ(big.actual_height_px, 700u);
  auto small = h.service.handle(h.request(10, 10), /*paired=*/true);
  EXPECT_TRUE(small.ok);
  EXPECT_EQ(small.actual_width_px, 200u);
  EXPECT_EQ(small.actual_height_px, 150u);
  ASSERT_EQ(h.control.resizes.size(), 2u);
  EXPECT_EQ(h.control.resizes[0].width, 900u);
  EXPECT_EQ(h.control.resizes[1].height, 150u);
}

TEST(ResizeService, BoundsQueryFailureFallsBackToFloorCeiling) {
  // The platform cannot report bounds (query failure): the documented
  // 64x64 floor / 38400x38400 ceiling (the wire kMaxDim) apply — the
  // resize is still possible and still sane.
  ServiceHarness h;
  h.control.bounds_query_failed = true;
  auto r = h.service.handle(h.request(10, 10), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.actual_width_px, 64u);
  EXPECT_EQ(r.actual_height_px, 64u);
  auto big = h.service.handle(h.request(40000, 40000), /*paired=*/true);
  EXPECT_TRUE(big.ok);
  EXPECT_EQ(big.actual_width_px, 38400u);
  EXPECT_EQ(big.actual_height_px, 38400u);
  ASSERT_EQ(h.control.resizes.size(), 2u);
  EXPECT_EQ(h.control.resizes[0].width, 64u);
  EXPECT_EQ(h.control.resizes[1].width, 38400u);
}

TEST(ResizeService, UnknownWindowIsNotFoundAndNothingExecutes) {
  ServiceHarness h;
  proto::ResizeRequest r;
  r.window_id = kUnknownUuid;
  r.client_width_px = 800;
  r.client_height_px = 600;
  auto out = h.service.handle(r, /*paired=*/true);
  EXPECT_FALSE(out.ok);
  EXPECT_EQ(out.error_code, "not_found");
  EXPECT_EQ(out.window_id, kUnknownUuid);
  EXPECT_EQ(out.actual_width_px, 0u);
  EXPECT_EQ(out.actual_height_px, 0u);
  // NEVER a wild handle: nothing executed — not even a bounds query.
  EXPECT_TRUE(h.control.resizes.empty());
  EXPECT_EQ(h.control.bounds_queries, 0);
}

TEST(ResizeService, UnpairedIsDeniedAndNothingExecutes) {
  ServiceHarness h;
  auto r = h.service.handle(h.request(800, 600), /*paired=*/false);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error_code, "not_paired");
  EXPECT_EQ(r.window_id, h.win_id);
  // PROTOCOL §6: unpaired -> nothing is executed.
  EXPECT_TRUE(h.control.resizes.empty());
  EXPECT_EQ(h.control.bounds_queries, 0);
}

TEST(ResizeService, ZeroSizeIsRejectedInvalidSize) {
  // A zero dimension is a REJECT (documented clamp-vs-reject): the
  // wire validation already drops such requests; defensive for direct
  // calls. Nothing is executed.
  ServiceHarness h;
  auto r = h.service.handle(h.request(0, 600), /*paired=*/true);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error_code, "invalid_size");
  EXPECT_TRUE(h.control.resizes.empty());
  EXPECT_EQ(h.control.bounds_queries, 0);
  auto r2 = h.service.handle(h.request(800, 0), /*paired=*/true);
  EXPECT_FALSE(r2.ok);
  EXPECT_EQ(r2.error_code, "invalid_size");
  EXPECT_TRUE(h.control.resizes.empty());
}

TEST(ResizeService, PlatformFailureIsTypedFailed) {
  ServiceHarness h;
  h.control.resize_fails = true;
  auto r = h.service.handle(h.request(800, 600), /*paired=*/true);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error_code, "resize_failed");
  EXPECT_EQ(r.window_id, h.win_id);
  // The resize WAS attempted (once, with the clamped size)...
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].width, 800u);
  // ...and the ack reports NO applied size (nothing was applied).
  EXPECT_EQ(r.actual_width_px, 0u);
  EXPECT_EQ(r.actual_height_px, 0u);
}

TEST(ResizeService, MinimizedWindowResizeStillApplies) {
  // Documented behavior: a resize on a MINIMIZED window is applied
  // (SetWindowPos succeeds on a minimized window and updates its
  // RESTORE size); the new size takes effect when the window is next
  // restored. The host NEVER auto-restores — the seam exposes no
  // restore surface at all (the rule is structural; the only call the
  // service can make is resizeWindow).
  ServiceHarness h;
  core::NativeWindowInfo m;
  m.hwnd = ServiceHarness::kHwnd;
  m.has_state = true;
  m.enabled = true;
  m.minimized = true;
  m.maximized = false;
  auto n = h.registry.applyEvent({core::WinEventKind::Minimize, m});
  ASSERT_TRUE(h.registry.find(h.win_id).has_value());
  EXPECT_TRUE(h.registry.find(h.win_id)->minimized);

  auto r = h.service.handle(h.request(640, 480), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.actual_width_px, 640u);
  EXPECT_EQ(r.actual_height_px, 480u);
  // The resize was applied to the minimized window (it takes effect
  // on restore).
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].hwnd, ServiceHarness::kHwnd);
  EXPECT_EQ(h.control.resizes[0].width, 640u);
  EXPECT_EQ(h.control.resizes[0].height, 480u);
  // No auto-restore: the window is still minimized in the registry
  // (the service has no surface to un-minimize it).
  EXPECT_TRUE(h.registry.find(h.win_id)->minimized);
  (void)n;
}

TEST(ResizeService, MaximizedWindowResizeStillApplies) {
  // Documented behavior: a resize on a MAXIMIZED window is applied —
  // the explicit size wins and the window leaves the maximized state
  // (a platform effect of the explicit SetWindowPos size). The
  // portable service executes unconditionally.
  ServiceHarness h;
  core::NativeWindowInfo m;
  m.hwnd = ServiceHarness::kHwnd;
  m.has_geometry = true;
  m.x = 0;
  m.y = 0;
  m.width_px = 1920;
  m.height_px = 1040;
  m.has_state = true;
  m.enabled = true;
  m.minimized = false;
  m.maximized = true;
  h.registry.applyEvent({core::WinEventKind::LocationChange, m});
  ASSERT_TRUE(h.registry.find(h.win_id)->maximized);

  auto r = h.service.handle(h.request(800, 600), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.actual_width_px, 800u);
  EXPECT_EQ(r.actual_height_px, 600u);
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].width, 800u);
}

// ------------------------------------------------- P4a ack truthfulness
// (D1d secondary finding: the ack used to be a TAUTOLOGICAL ECHO of
// the clamped REQUEST — WindowResizeService built actual_width_px /
// actual_height_px from the post-clamp request and NEVER re-read the
// window, so a WM_WINDOWPOSCHANGING veto or a platform constraint
// snap was reported as the requested size no matter what the window
// really became. P4a: the service re-reads the ACTUALLY-APPLIED rect
// through the seam (queryAppliedSize) after the resize and reports
// THAT — the window's own state is the source of truth, the same
// principle the registry geometry observation follows, RW-H-017.
// Post-DPI-fix the re-read is in PHYSICAL pixels — the space the wire
// request lives in and the space the client expects.)

TEST(ResizeService, AckReportsReReadAppliedRectWhenWindowKeepsItsSize) {
  ServiceHarness h;
  // The documented WM_WINDOWPOSCHANGING-VETO case (Win32WindowResize
  // resizeWindow contract): SetWindowPos returns TRUE but the
  // application refuses the new size — the window KEEPS ITS CURRENT
  // SIZE (400x300, the registry record).
  h.control.applied_override = {400, 300};
  auto r = h.service.handle(h.request(800, 600), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  // P4a: the ack reports the ACTUALLY-APPLIED rect (the re-read),
  // NOT the clamped-request echo — 800x600 would be the old
  // tautology (the window is really still 400x300).
  EXPECT_EQ(r.actual_width_px, 400u);
  EXPECT_EQ(r.actual_height_px, 300u);
  // The re-read went through the seam against the registry-resolved
  // target (the opaque HWND token — never the UUID).
  ASSERT_EQ(h.control.applied_reads.size(), 1u);
  EXPECT_EQ(h.control.applied_reads[0].hwnd, ServiceHarness::kHwnd);
  EXPECT_TRUE(h.control.applied_reads[0].reported);
  // The resize was still ATTEMPTED with the clamped request.
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].width, 800u);
  EXPECT_EQ(h.control.resizes[0].height, 600u);
}

TEST(ResizeService, AckReportsReReadAppliedRectUnderClampAndPlatformSnap) {
  ServiceHarness h;  // fake bounds: 100x100 .. 1600x1200
  // Request 4000x2000 -> CLAMPED to 1600x1200 -> the platform snaps
  // the window to 1500x1100 (a constraint / rounding the bounds query
  // did not capture). The ack must report the RE-READ applied rect —
  // NEITHER the request (4000x2000) NOR the clamp result (1600x1200).
  h.control.applied_override = {1500, 1100};
  auto r = h.service.handle(h.request(4000, 2000), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.actual_width_px, 1500u);
  EXPECT_EQ(r.actual_height_px, 1100u);
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].width, 1600u);  // the clamp was applied
  EXPECT_EQ(h.control.resizes[0].height, 1200u);
  ASSERT_EQ(h.control.applied_reads.size(), 1u);
  EXPECT_TRUE(h.control.applied_reads[0].reported);
  EXPECT_EQ(h.control.applied_reads[0].hwnd, ServiceHarness::kHwnd);
}

TEST(ResizeService, AppliedRectReReadFailureFallsBackToClampedRequest) {
  ServiceHarness h;
  // The applied-rect re-read itself FAILS (a platform query failure):
  // the resize call succeeded, so the documented fallback reports the
  // clamped request — the fallback never turns a successful resize
  // into a failure, and the re-announce remains the client's
  // authoritative geometry source (RW-H-017).
  h.control.applied_query_fails = true;
  auto r = h.service.handle(h.request(800, 600), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.actual_width_px, 800u);
  EXPECT_EQ(r.actual_height_px, 600u);
  // The re-read WAS attempted (once, against the resolved target).
  ASSERT_EQ(h.control.applied_reads.size(), 1u);
  EXPECT_EQ(h.control.applied_reads[0].hwnd, ServiceHarness::kHwnd);
  EXPECT_FALSE(h.control.applied_reads[0].reported);
}

TEST(ResizeService, MissingSeamIsNotImplemented) {
  core::WindowRegistry registry;
  FakeResizeControl control;
  core::WindowResizeService service(&registry, /*control=*/nullptr);
  registry.registerSession("sess-1", 42);
  const std::string id = createWindow(registry, "0x5001", 42);
  proto::ResizeRequest r;
  r.window_id = id;
  r.client_width_px = 800;
  r.client_height_px = 600;
  auto out = service.handle(r, /*paired=*/true);
  EXPECT_FALSE(out.ok);
  EXPECT_EQ(out.error_code, "not_implemented");
  EXPECT_TRUE(control.resizes.empty());
}

// --------------------------------------------- SessionAuth request dispatch

namespace {

struct DispatchHarness {
  uint64_t now = 1'000'000'000ull;
  core::WindowRegistry registry;
  FakeResizeControl control;
  core::WindowResizeService service;
  app::PairingHost host;
  app::ControlServices services{nullptr, nullptr};
  std::shared_ptr<app::SessionAuth> session;
  std::string code;
  std::string win_id;

  DispatchHarness() : service(&registry, &control) {
    registry.registerSession("sess-1", 42);
    win_id = createWindow(registry, "0x5001", 42);
    registry.setSessionAnchor("sess-1", win_id);
    host.beginEpoch(now);
    code = host.currentCode();
    services.resize = &service;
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

  proto::Envelope resize(uint32_t w, uint32_t h, std::optional<uint32_t> rid,
                         const std::string& window_id) const {
    proto::Envelope e;
    e.kind = "resize_request";
    e.request_id = rid;
    e.sequence = 2;  // required on resize_request (PROTOCOL §3)
    proto::ResizeRequest rr;
    rr.window_id = window_id;
    rr.client_width_px = w;
    rr.client_height_px = h;
    e.payload = rr;
    return e;
  }

  const proto::ResizeAck* ackOf(const std::vector<proto::Envelope>& replies) {
    if (replies.empty() || replies[0].kind != "resize_ack") return nullptr;
    return std::get_if<proto::ResizeAck>(&replies[0].payload);
  }
};

}  // namespace

TEST(ResizeDispatch, UnpairedResizeRequestDeniedTyped) {
  DispatchHarness h;
  EXPECT_EQ(h.session->state(), app::SessionState::Unpaired);
  auto replies = h.session->handle(h.resize(800, 600, 7, h.win_id));
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(replies[0].kind, "resize_ack");
  EXPECT_EQ(replies[0].request_id.value_or(0), 7u);  // echoed
  const auto* r = h.ackOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_FALSE(r->ok);
  EXPECT_EQ(r->error_code, "not_paired");
  EXPECT_EQ(r->window_id, h.win_id);
  // Nothing was executed.
  EXPECT_TRUE(h.control.resizes.empty());
  EXPECT_EQ(h.control.bounds_queries, 0);
}

TEST(ResizeDispatch, PairedResizeRequestExecutedAndAckTyped) {
  DispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  ASSERT_EQ(h.session->state(), app::SessionState::Paired);

  auto replies = h.session->handle(h.resize(640, 480, 9, h.win_id));
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(replies[0].kind, "resize_ack");
  EXPECT_EQ(replies[0].request_id.value_or(0), 9u);  // echoed
  const auto* r = h.ackOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_TRUE(r->ok);
  EXPECT_TRUE(r->error_code.empty());
  EXPECT_EQ(r->window_id, h.win_id);
  EXPECT_EQ(r->actual_width_px, 640u);
  EXPECT_EQ(r->actual_height_px, 480u);
  // Executed through the seam against the registry-resolved target.
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].hwnd, "0x5001");
  EXPECT_EQ(h.control.resizes[0].width, 640u);
  EXPECT_EQ(h.control.resizes[0].height, 480u);
}

TEST(ResizeDispatch, PairedResizeClampedSizeInAck) {
  DispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  // The fake bounds top out at 1600x1200: the request is clamped and
  // the ack carries the APPLIED size (the documented clamp behavior).
  auto replies = h.session->handle(h.resize(5000, 5000, 11, h.win_id));
  ASSERT_EQ(replies.size(), 1u);
  const auto* r = h.ackOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_TRUE(r->ok);
  EXPECT_EQ(r->actual_width_px, 1600u);
  EXPECT_EQ(r->actual_height_px, 1200u);
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].width, 1600u);
  EXPECT_EQ(h.control.resizes[0].height, 1200u);
}

TEST(ResizeDispatch, PairedResizeAckReportsReReadAppliedRectNotEcho) {
  // P4a (D1d secondary): through the REAL request dispatch (the
  // surface the client actually consumes), the ack must carry the
  // RE-READ applied rect — not the clamped-request echo. The window
  // vetoes the resize (WM_WINDOWPOSCHANGING case): SetWindowPos
  // returns TRUE, the window keeps its size, the ack says so.
  DispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  h.control.applied_override = {400, 300};  // the window keeps 400x300
  auto replies = h.session->handle(h.resize(800, 600, 12, h.win_id));
  ASSERT_EQ(replies.size(), 1u);
  const auto* r = h.ackOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_TRUE(r->ok);
  EXPECT_TRUE(r->error_code.empty());
  EXPECT_EQ(r->window_id, h.win_id);
  // The TRUTH: 400x300 (what the window really has), NOT 800x600
  // (the echo of the request).
  EXPECT_EQ(r->actual_width_px, 400u);
  EXPECT_EQ(r->actual_height_px, 300u);
  // The resize was attempted and the re-read went through the seam.
  ASSERT_EQ(h.control.resizes.size(), 1u);
  EXPECT_EQ(h.control.resizes[0].width, 800u);
  ASSERT_EQ(h.control.applied_reads.size(), 1u);
  EXPECT_TRUE(h.control.applied_reads[0].reported);
}

TEST(ResizeDispatch, PairedUnknownWindowIsNotFoundTyped) {
  DispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  auto replies =
      h.session->handle(h.resize(800, 600, 8, kUnknownUuid));
  ASSERT_EQ(replies.size(), 1u);
  const auto* r = h.ackOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_FALSE(r->ok);
  EXPECT_EQ(r->error_code, "not_found");
  EXPECT_EQ(r->window_id, kUnknownUuid);
  EXPECT_TRUE(h.control.resizes.empty());
}

TEST(ResizeDispatch, PairedWithoutServiceIsLegacyNotImplemented) {
  // The legacy placeholder stays byte-identical when no service is
  // injected (the selftest + any pre-injection wiring).
  DispatchHarness h;
  h.services.resize = nullptr;
  ASSERT_TRUE(h.pairUp());
  auto replies = h.session->handle(h.resize(800, 600, 7, h.win_id));
  ASSERT_EQ(replies.size(), 1u);
  const auto* r = h.ackOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_FALSE(r->ok);
  EXPECT_EQ(r->error_code, "not_implemented");
  EXPECT_TRUE(h.control.resizes.empty());
}

TEST(ResizeDispatch, HelloAdvertisesResizeCapability) {
  DispatchHarness h;
  const auto replies = h.session->handle(h.hello());
  ASSERT_FALSE(replies.empty());
  ASSERT_EQ(replies[0].kind, "hello");
  const auto* hello = std::get_if<proto::Hello>(&replies[0].payload);
  ASSERT_NE(hello, nullptr);
  const bool has_resize =
      std::find(hello->capabilities.begin(), hello->capabilities.end(),
                proto::Capability::RESIZE) != hello->capabilities.end();
  EXPECT_TRUE(has_resize);  // RW-H-020: resize_request is now handled
}

// --------------------------------------------------- geometry emission (e)

namespace {

// Full emission harness: real registry + emitter + session handler +
// real loopback signaling channel (no live WGC — scripted events; the
// same pattern as window_emission_test, RW-H-017), plus the resize
// service over the fake seam.
struct ResizeEmissionFixture {
  std::string err;
  core::WindowRegistry registry;
  FakeResizeControl control;
  core::WindowResizeService service;
  app::SignalingSessionHandler handler;  // logger: nullptr
  netns::SignalingServer server;
  app::WindowSignalEmitter emitter;
  std::string win_id;

  ResizeEmissionFixture()
      : service(&registry, &control),
        handler("HOST-020"), server(&handler), emitter(&handler) {
    const bool ok = server.start("127.0.0.1", 0, err);
    if (!ok) {
      std::fprintf(stderr, "ResizeEmissionFixture: server start failed: %s\n",
                   err.c_str());
      std::abort();
    }
    handler.setSignalingServer(&server);
    registry.registerSession("sess-020", 4242);
  }

  uint16_t port() { return server.port(err); }

  // Create the session-anchored window and return its durable
  // window_id. MUST be driven after the client pairs — the emitter
  // only pushes to PAIRED connections (PROTOCOL §6), so an announce
  // before pairing reaches zero connections (the same order as
  // window_emission_test).
  std::string spawnWindow(uint32_t w, uint32_t h) {
    auto info = windowInfo("0xA0", 4242);
    info.title = "MainWindow";
    info.width_px = w;
    info.height_px = h;
    drive({core::WinEventKind::Create, info});  // through the emitter
    const auto rec = registry.findByHwnd("0xA0");
    if (!rec.has_value()) return {};
    win_id = rec->window_id;
    return win_id;
  }

  // Apply one scripted event to the registry and feed every resulting
  // notification to the emitter (mirrors ProductionWindowSink).
  void drive(core::WindowEvent event) {
    for (const core::RegistryNotification& n : registry.applyEvent(event))
      emitter.onNotification(n);
  }

  // The LocationChange event the Win32 adapter delivers AFTER a
  // programmatic SetWindowPos fires the EVENT_OBJECT_LOCATIONCHANGE
  // hook: the window's new geometry (position unchanged — SIZE ONLY).
  core::WindowEvent locationChange(uint32_t w, uint32_t h) {
    core::NativeWindowInfo i;
    i.hwnd = "0xA0";
    i.has_geometry = true;
    i.x = 0;
    i.y = 0;
    i.width_px = w;
    i.height_px = h;
    i.dpi_scale_percent = 100;
    i.has_state = true;
    i.enabled = true;
    i.minimized = false;
    i.maximized = false;
    return {core::WinEventKind::LocationChange, i};
  }
};

// HELLO -> host HELLO + challenge -> code + nonce -> PAIRING_RESULT
// accepted (same in-process pairing pattern as window_emission_test).
bool pairClient(netns::SignalingClient& client,
                app::SignalingSessionHandler& handler,
                std::string& err) {
  proto::Envelope hello;
  hello.kind = "hello";
  proto::Hello h;
  h.product_name = "macos-client";
  h.app_version = "0.1.0";
  hello.payload = h;
  if (!client.sendEnvelope(hello, err)) return false;

  std::string code;
  auto r1 = client.readEnvelope(5000, err, code);
  if (!r1 || r1->kind != "hello") return false;
  auto r2 = client.readEnvelope(5000, err, code);
  if (!r2 || r2->kind != "pairing_challenge") return false;
  const auto* pc = std::get_if<proto::PairingChallenge>(&r2->payload);
  if (!pc || !pc->challenge_nonce.has_value()) return false;

  proto::Envelope attempt;
  attempt.kind = "pairing_challenge";
  proto::PairingChallenge ap;
  ap.one_time_code = handler.currentPairingCode();
  ap.challenge_nonce = *pc->challenge_nonce;
  attempt.payload = ap;
  if (!client.sendEnvelope(attempt, err)) return false;

  auto r3 = client.readEnvelope(5000, err, code);
  if (!r3 || r3->kind != "pairing_result") return false;
  const auto* pr = std::get_if<proto::PairingResult>(&r3->payload);
  return pr && pr->accepted;
}

}  // namespace

// (e): after a PROGRAMMATIC resize (the service resizes through the
// seam; the Win32 adapter's SetWindowPos fires the
// EVENT_OBJECT_LOCATIONCHANGE hook, which delivers a LocationChange
// with the new geometry — the low-latency detection path, with the 2 s
// reconciliation scan as backstop), the registry re-announces the NEW
// geometry to the paired client (the documented re-announce workaround
// — the wire window_update kind stays unused, RW-H-017).
TEST(ResizeEmission, ProgrammaticResizeIsReannouncedToPairedClient) {
  ResizeEmissionFixture fx;
  netns::SignalingClient client;
  ASSERT_TRUE(client.connectTo("127.0.0.1", fx.port(), fx.err)) << fx.err;
  ASSERT_TRUE(pairClient(client, fx.handler, fx.err)) << fx.err;

  // The window is created AFTER the client pairs (the emitter only
  // pushes to PAIRED connections): the paired client sees the original
  // geometry (400x300).
  ASSERT_EQ(fx.spawnWindow(400, 300), fx.win_id);
  std::string code;
  auto g1 = client.readEnvelope(5000, fx.err, code);
  ASSERT_TRUE(g1.has_value()) << fx.err;
  EXPECT_EQ(g1->kind, "window_announce");
  const auto* a1 = std::get_if<proto::WindowAnnounce>(&g1->payload);
  ASSERT_NE(a1, nullptr);
  EXPECT_EQ(a1->window_id, fx.win_id);
  EXPECT_EQ(a1->width_px, 400u);
  EXPECT_EQ(a1->height_px, 300u);

  // 1) The paired client resizes: the service resizes the
  //    registry-resolved window through the seam (SIZE ONLY).
  proto::ResizeRequest req;
  req.window_id = fx.win_id;
  req.client_width_px = 640;
  req.client_height_px = 480;
  const proto::ResizeAck ack = fx.service.handle(req, /*paired=*/true);
  ASSERT_TRUE(ack.ok);
  ASSERT_EQ(fx.control.resizes.size(), 1u);
  EXPECT_EQ(fx.control.resizes[0].hwnd, "0xA0");
  EXPECT_EQ(fx.control.resizes[0].width, 640u);
  EXPECT_EQ(fx.control.resizes[0].height, 480u);

  // 2) The registry's EXISTING geometry-change detection picks up the
  //    new size (the WinEvent LOCATIONCHANGE hook path — the same
  //    event the Win32 adapter delivers after SetWindowPos) and the
  //    emitter re-announces the new geometry.
  fx.drive(fx.locationChange(640, 480));
  auto g2 = client.readEnvelope(5000, fx.err, code);
  ASSERT_TRUE(g2.has_value()) << fx.err;
  EXPECT_EQ(g2->kind, "window_announce");  // the re-announce workaround
  const auto* a2 = std::get_if<proto::WindowAnnounce>(&g2->payload);
  ASSERT_NE(a2, nullptr);
  EXPECT_EQ(a2->window_id, fx.win_id);  // same durable id (upsert)
  EXPECT_EQ(a2->width_px, 640u);        // the NEW geometry
  EXPECT_EQ(a2->height_px, 480u);
  EXPECT_EQ(a2->x, 0);  // position unchanged (SIZE ONLY)
  EXPECT_EQ(a2->y, 0);

  // 3) Idempotence: a second identical LocationChange (e.g. the 2 s
  //    reconciliation scan re-reading the same size) emits NOTHING.
  fx.drive(fx.locationChange(640, 480));
  auto g3 = client.readEnvelope(800, fx.err, code);
  EXPECT_FALSE(g3.has_value());
  client.close();
}
