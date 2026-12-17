
// FR-12 (H-APPS, plan "graceful close of a launched app", PROTOCOL.md
// §11, schema 0.2.0): portable close_app tests.
//
// Covers the full host close_app behavior with RECORDED FAKE seams
// (no platform calls, deterministic on any host — no fixed sleeps):
//   - launch-registry scope (PROTOCOL §11 hard rule): unknown app_id
//     -> not_found; an application_session_id that does not match the
//     tracked session -> not_found (stale-session guard); nothing is
//     executed for any rejected request
//   - not_running: the tracked session is already closed (the sweep's
//     closed flag) or the process is dead (probe liveness); the
//     conservative "never a false not_running" rule (an unverifiable
//     process is not reported dead)
//   - ok: the REAL WM_CLOSE path (IWindowControl::requestClose — the
//     same PostMessage WM_CLOSE seam window_action uses for auxiliary
//     windows; NOT the window_action MAIN-window stop-streaming
//     policy) + the process actually EXITS within the bounded wait
//   - close_refused: the app did not exit within the bounded exit-wait
//     (the process survived the full budget). FIX-CLOSEAPP-
//     DECISION-WAIT: a Refused WINDOW decision is no longer terminal —
//     it falls through to the exit-wait, the authoritative "did the app
//     actually exit?" check; an unverified exit (no waiter injected) is
//     NEVER ok
//   - close_failed: the WM_CLOSE post failed, or the session has no
//     tracked window to close
//   - target resolution: the session's MAIN window is preferred over
//     session-member windows (the registry anchor) — never a wild
//     handle
//   - the close-wait budgets (FIX-CLOSEAPP-WAIT, 2026-12-13): the
//     window-decision wait is capped at close_wait_ms; the process-
//     exit wait is a BOUNDED POLLING loop — short slices up to a
//     separate exit_wait_budget_ms, returning success at the first
//     observed exit (early exit never pays the full budget) and
//     still refusing a genuinely stuck process after the full budget
//   - FIX-CLOSEAPP-WAIT regression: a process that exits at ~1.2 s
//     (beyond the legacy single ~300 ms wait, inside the new budget —
//     the live false-negative shape: UWP/packaged apps exit in
//     ~2-3 s) must yield ok, not close_refused
//   - FIX-CLOSEAPP-DECISION-WAIT regression: a WINDOW that survives the
//     300 ms decision slice but whose process exits within the exit
//     budget (the live false-negative shape: packaged UWP Calculator
//     closes at ~2-3 s, WINDOW_REMOVE reason=closed at +3314 ms) must
//     yield ok, not the ~345 ms close_refused the decision path used to
//     early-return; a genuinely stuck window is still refused after the
//     full bounded exit-wait (unified <= ~4.3 s total), and a prompt
//     close stays prompt (no added latency)
//   - FIX-CLOSEAPP-PACKAGED-PID regression: the PACKAGED (UWP) launch
//     class retains NO process handle and the session pid is the
//     transient broker — the bounded exit-wait was BLIND for that class
//     (OpenProcess(broker) fails -> StillRunning on every slice ->
//     close_refused @~321ms while the app exited ~3s later, live gate
//     record 12899f6). The exit-wait must instead wait on the REAL app
//     pid resolved from the session's tracked window (the window-owner
//     pid, captured while the window still existed) -> ok; a genuinely
//     stuck packaged app is still refused within the bounded budget;
//     and the CLASSIC retained-handle path is unchanged (regression
//     guard)
//   - FIX-P6-RESUME-ON-REFUSAL (2026-12-17): a degraded (suspended-
//     like) PACKAGED close — the window survives the decision slice
//     and the process never processes the posted WM_CLOSE (the P6
//     probe's lifecycle-degraded repro) — must ATTEMPT a bounded
//     resume (ONE activate on the registry-resolved session window,
//     mechanism B: the existing IWindowControl::activate seam) plus a
//     bounded second close attempt with the SAME un-inflated exit
//     budgets; a genuinely stuck app still returns a bounded, HONEST
//     close_refused (the resume must never turn a real refusal into
//     a lie); a HEALTHY packaged close (exit observed on the first
//     attempt) NEVER sees the resume step (budget protection — the
//     probe measured ~3.9-4.5 s healthy packaged close latency
//     against the ~4.3 s budget, headroom only ~0-500 ms); the
//     resume never blind-posts to a window the registry no longer
//     tracks (stale-token safety); and the handle-retained classic
//     path is unchanged
//   - after a successful close, the EXISTING app_status sweep reports
//     state = closed for the session (the client's "app is gone"
//     signal — no new signal is introduced)
//   - safe_message hygiene: stable user-safe prose only — never PIDs,
//     window handles, paths, or OS error text
//   - SessionAuth request dispatch: unpaired close_app is denied with
//     the typed result (nothing executed); paired close_app is
//     executed through the injected service (request_id echoed on the
//     close_app_result envelope); a missing service keeps the legacy
//     not_implemented placeholder (byte-identical pre-injection
//     behavior)

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/SessionAuth.hpp"
#include "core/app_close_service.hpp"
#include "core/catalog_service.hpp"
#include "core/window_registry.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
namespace core = remotewindows::core;

namespace {

// ----------------------------------------------------------- recorded fakes

// One app entry for the catalog.
core::CatalogRecord makeRecord(const std::string& display_name,
                               const std::string& identity_key,
                               const std::string& launch_target) {
  core::CatalogRecord r;
  r.display_name = display_name;
  r.identity_key = identity_key;
  r.launch_target = launch_target;
  r.source = "start_menu";
  r.priority = 10;
  r.available = true;
  r.app_id = core::makeAppId(identity_key, launch_target);
  return r;
}

class FakeSource : public core::CatalogSource {
 public:
  std::vector<core::CatalogRecord> records;
  std::vector<core::CatalogRecord> scan() override { return records; }
};

// Records launch requests; returns the configured outcome (pid 4242).
class FakeLauncher : public core::AppLauncher {
 public:
  core::LaunchOutcome next{true, "", "", 4242};
  int call_count = 0;
  core::LaunchOutcome launch(const core::LaunchRequest& /*req*/) override {
    ++call_count;
    return next;
  }
};

// Per-pid liveness table; unknown pids report alive (conservative —
// the same semantics as catalog_service_test's FakeProbe).
class FakeProbe : public core::ProcessProbe {
 public:
  std::map<uint32_t, bool> alive;
  bool isAlive(uint32_t pid) override {
    auto it = alive.find(pid);
    return it == alive.end() || it->second;
  }
};

// Records every requestClose call (the resolved hwnd token + the
// bounded wait asked for) and returns the configured outcome. The seam
// has NO destroy/terminate surface at all — the "NEVER force-kill"
// rule is structural (same as window_action_test's fake).
class FakeWindowControl : public core::IWindowControl {
 public:
  struct Close {
    std::string hwnd;
    uint32_t wait_ms;
  };
  std::vector<Close> close_posts;
  core::WindowCloseOutcome close_outcome = core::WindowCloseOutcome::Closed;
  // FIX-P6-RESUME-ON-REFUSAL: recorded activate calls (the resume
  // step) + a configurable result. The production seam documents
  // activate() as returning false on the foreground-lock limitation
  // (Win32WindowControl setForeground: SetForegroundWindow ->
  // AttachThreadInput escalation); the resume step treats the result
  // as ADVISORY (one bounded attempt, no retry loop), so tests
  // exercise both shapes.
  std::vector<std::string> activates;
  bool activate_result = true;

  bool activate(const std::string& hwnd) override {
    activates.push_back(hwnd);
    return activate_result;
  }
  bool minimize(const std::string&) override { return true; }
  bool restore(const std::string&) override { return true; }
  core::WindowCloseOutcome requestClose(const std::string& hwnd,
                                        uint32_t wait_ms) override {
    close_posts.push_back({hwnd, wait_ms});
    return close_outcome;
  }
};

// Records the process-exit waits (pid + retained handle + timeout) and
// returns the configured outcome.
class FakeProcessWaiter : public core::IProcessWaiter {
 public:
  struct Wait {
    uint32_t pid;
    void* handle;
    uint32_t timeout_ms;
  };
  std::vector<Wait> waits;
  core::ProcessExitWait result = core::ProcessExitWait::Exited;

  core::ProcessExitWait waitExit(uint32_t pid, void* handle,
                                 uint32_t timeout_ms) override {
    waits.push_back({pid, handle, timeout_ms});
    return result;
  }
};

// FIX-CLOSEAPP-WAIT fake: a process that exits at `exit_at_ms` of
// VIRTUAL wait time. Each waitExit call consumes `timeout_ms` of
// virtual time (the real seam blocks up to its timeout and returns
// the moment the process exits) and reports Exited once the
// cumulative virtual wait reaches exit_at_ms. Fully deterministic —
// no real sleeps, no wall-clock dependence — so a slow-exit process
// (the live UWP false-negative shape) is reproduced exactly:
// pre-fix the single ~300 ms wait never reaches exit_at_ms ->
// StillRunning; post-fix the bounded polling loop does -> Exited.
class TimedExitProcessWaiter : public core::IProcessWaiter {
 public:
  uint32_t exit_at_ms = 0;      // virtual time at which the process exits
  uint64_t waited_ms = 0;       // cumulative virtual wait time consumed
  std::vector<uint32_t> timeouts;  // requested timeout per call

  core::ProcessExitWait waitExit(uint32_t /*pid*/, void* /*handle*/,
                                 uint32_t timeout_ms) override {
    timeouts.push_back(timeout_ms);
    waited_ms += timeout_ms;
    return waited_ms >= exit_at_ms ? core::ProcessExitWait::Exited
                                   : core::ProcessExitWait::StillRunning;
  }
};

// FIX-CLOSEAPP-PACKAGED-PID fake: models the PRODUCTION Win32ProcessWaiter
// behavior at the seam, including the PACKAGED (UWP) blind spot. The real
// seam (win32/catalog/Win32ProcessWaiter.cpp):
//   - a retained handle is authoritative (wait on the HANDLE);
//   - no handle -> OpenProcess(pid); if the open FAILS (a reaped
//     broker/bootstrapper pid is unopenable) -> `if (!h) return
//     StillRunning;` — BLIND: every slice reports StillRunning.
// This fake reproduces that: waits addressed to a pid OTHER than
// `real_pid` with no handle are BLIND (always StillRunning — the live
// false negative); waits addressed to `real_pid` observe an exit at
// `exit_at_ms` of VIRTUAL wait time (the real app's UWP-class late
// close). A retained handle short-circuits to Exited (the classic seam
// contract: the handle is authoritative). Records the pid + handle +
// timeout of every call so a test can prove WHICH process the exit-wait
// targeted. Fully deterministic — no real sleeps, no wall-clock
// dependence.
class PackagedBlindWaiter : public core::IProcessWaiter {
 public:
  struct Wait {
    uint32_t pid;
    void* handle;
    uint32_t timeout_ms;
  };
  std::vector<Wait> waits;
  uint32_t real_pid = 0;     // the REAL app process — exits at exit_at_ms
  uint32_t exit_at_ms = 0;   // virtual time at which real_pid exits
  uint64_t waited_ms = 0;    // cumulative virtual wait on real_pid
  // FIX-P6-RESUME-ON-REFUSAL (optional, default OFF): model the
  // session window being DESTROYED while the exit-wait runs — the
  // FIRST waitExit call applies a registry Destroy event for
  // `destroy_hwnd` (production: the registry processes the window's
  // destruction). Stale-token safety test: after the window is gone,
  // the resume step must NOT blind-post to the (possibly recycled)
  // handle token — Windows reuses HWND values after destruction.
  core::WindowRegistry* destroy_registry = nullptr;
  std::string destroy_hwnd;
  bool destroy_applied = false;

  core::ProcessExitWait waitExit(uint32_t pid, void* handle,
                                 uint32_t timeout_ms) override {
    waits.push_back({pid, handle, timeout_ms});
    if (!destroy_applied && destroy_registry != nullptr &&
        !destroy_hwnd.empty()) {
      destroy_applied = true;
      core::NativeWindowInfo di;
      di.hwnd = destroy_hwnd;
      di.pid = pid;
      destroy_registry->applyEvent({core::WinEventKind::Destroy, di});
    }
    if (handle != nullptr)
      return core::ProcessExitWait::Exited;  // classic: handle authoritative
    if (pid != real_pid)
      return core::ProcessExitWait::StillRunning;  // broker: BLIND
    waited_ms += timeout_ms;
    return waited_ms >= exit_at_ms ? core::ProcessExitWait::Exited
                                   : core::ProcessExitWait::StillRunning;
  }
};

// ---------------------------------------------------------- registry helper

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

// ------------------------------------------------------------- the harness

// One tracked launch (LaunchService) + one registry MAIN window (the
// session anchor, + an optional session member), the fake seams, and
// the service under test.
struct CloseHarness {
  static constexpr uint32_t kPid = 4242;
  static constexpr const char* kMainHwnd = "0x5001";
  static constexpr const char* kAuxHwnd = "0x5002";

  core::CatalogRecord app;
  FakeSource src;
  core::CatalogService catalog;
  FakeLauncher launcher;
  FakeProbe probe;
  core::LaunchService launch;
  core::WindowRegistry registry;
  FakeWindowControl control;
  FakeProcessWaiter waiter;
  std::string app_id;
  std::string session_id;  // from the launch result
  std::string main_id;     // registry window id, role Main (anchor)
  std::string aux_id;      // registry window id, session member
  core::AppCloseService service;

  CloseHarness()
      : app(makeRecord("Notepad", "notepad", "C:\\start\\notepad.lnk")),
        catalog(&src),
        launch(catalog, &launcher, &probe, [] { return uint64_t{1000}; }),
        service(&launch, &registry, &control, &probe, &waiter) {
    src.records = {app};
    app_id = app.app_id;

    // Launch + track (the registry scope: close can only address what
    // the Host itself launched). (EXPECT_ only: gtest ASSERT_ macros
    // do a `return`, which is illegal in a constructor.)
    auto res = launch.handleLaunch(app_id);
    EXPECT_EQ(res.state, proto::LaunchState::STARTED);
    EXPECT_TRUE(res.application_session_id.has_value());
    session_id = res.application_session_id.value_or("");

    // The session's windows in the live registry: the anchor (the
    // app's MAIN window) + a session member (a dialog).
    registry.registerSession(session_id, kPid);
    main_id = createWindow(registry, kMainHwnd, kPid);
    EXPECT_FALSE(main_id.empty());
    EXPECT_TRUE(registry.setSessionAnchor(session_id, main_id));
    aux_id = createWindow(registry, kAuxHwnd, kPid);
    EXPECT_FALSE(aux_id.empty());
    EXPECT_TRUE(registry.associateWindow(aux_id, session_id));

    // The anchor is the session's MAIN window (role finalized).
    if (auto anchor = registry.find(main_id))
      EXPECT_EQ(anchor->role, core::WindowRole::Main);
  }

  proto::CloseApp req() const {
    proto::CloseApp r;
    r.app_id = app_id;
    return r;
  }
};

// FIX-CLOSEAPP-PACKAGED-PID harness: the PACKAGED (UWP) launch shape —
// the session tracks the transient BROKER/activation pid with NO
// retained process handle (win32/catalog/Win32Launcher.cpp:267: "No
// process handle: ActivateApplication does not hand one out"), while
// the session's MAIN window is owned by the REAL app process (a
// DIFFERENT pid — the window-owner pid the registry records via
// GetWindowThreadProcessId on the announced window; the
// FIX-PACKAGED-LINEAGE-ATTRIBUTION shape). Mirrors the live-gate
// evidence exactly (gate record 12899f6: activation/broker pid 6232;
// the real CalculatorApp.exe pid differs; close_refused @321ms while
// the app exited ~3s later).
struct PackagedCloseHarness {
  static constexpr uint32_t kBrokerPid = 6232;  // session/activation pid
  static constexpr uint32_t kRealPid = 12912;   // window-owner (real app) pid
  static constexpr const char* kMainHwnd = "0x6001";

  core::CatalogRecord app;
  FakeSource src;
  core::CatalogService catalog;
  FakeLauncher launcher;
  FakeProbe probe;
  core::LaunchService launch;
  core::WindowRegistry registry;
  FakeWindowControl control;
  std::string app_id;
  std::string session_id;
  std::string main_id;

  PackagedCloseHarness()
      : app(makeRecord(
            "Calculator", "calculator",
            "shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App")),
        catalog(&src),
        launch(catalog, &launcher, &probe, [] { return uint64_t{1000}; }) {
    src.records = {app};
    app_id = app.app_id;
    // The packaged launch: the BROKER pid, NO retained process handle.
    launcher.next = core::LaunchOutcome{true, "", "", kBrokerPid, nullptr};
    auto res = launch.handleLaunch(app_id);
    EXPECT_EQ(res.state, proto::LaunchState::STARTED);
    session_id = res.application_session_id.value_or("");
    EXPECT_FALSE(session_id.empty());
    // The session registers the BROKER as its primary pid (the
    // activation pid the packaged launch path reported).
    registry.registerSession(session_id, kBrokerPid);
    // The MAIN window is owned by the REAL app process — a DIFFERENT
    // pid (the window-owner pid; setSessionAnchor does not validate the
    // pid against the session, exactly as the production lineage
    // attribution anchors a descendant-owned window).
    main_id = createWindow(registry, kMainHwnd, kRealPid);
    EXPECT_FALSE(main_id.empty());
    EXPECT_TRUE(registry.setSessionAnchor(session_id, main_id));
    if (auto anchor = registry.find(main_id))
      EXPECT_EQ(anchor->role, core::WindowRole::Main);
  }

  proto::CloseApp req() const {
    proto::CloseApp r;
    r.app_id = app_id;
    return r;
  }
};

// CLASSIC-HANDLE guard harness: the classic launch shape — the session
// tracks a pid WITH a retained process handle (Win32: the
// ShellExecuteExW SEE_MASK_NOCLOSEPROCESS HANDLE), and the window is
// owned by that same pid. The exit-wait must keep using the RETAINED
// HANDLE (authoritative — it keeps the process object queryable after
// termination); the FIX-CLOSEAPP-PACKAGED-PID window-owner-pid
// resolution is ADDITIVE (used only when NO handle was retained) and
// must not touch this path.
struct ClassicHandleHarness {
  static constexpr uint32_t kPid = 4242;
  static constexpr const char* kMainHwnd = "0x5001";
  // Opaque stand-in for a Win32 HANDLE (the seam treats it as void*).
  int fake_handle_storage = 0;

  core::CatalogRecord app;
  FakeSource src;
  core::CatalogService catalog;
  FakeLauncher launcher;
  FakeProbe probe;
  core::LaunchService launch;
  core::WindowRegistry registry;
  FakeWindowControl control;
  std::string app_id;
  std::string session_id;
  std::string main_id;

  ClassicHandleHarness()
      : app(makeRecord("Notepad", "notepad", "C:\\start\\notepad.lnk")),
        catalog(&src),
        launch(catalog, &launcher, &probe, [] { return uint64_t{1000}; }) {
    src.records = {app};
    app_id = app.app_id;
    launcher.next =
        core::LaunchOutcome{true, "", "", kPid, &fake_handle_storage};
    auto res = launch.handleLaunch(app_id);
    EXPECT_EQ(res.state, proto::LaunchState::STARTED);
    session_id = res.application_session_id.value_or("");
    EXPECT_FALSE(session_id.empty());
    registry.registerSession(session_id, kPid);
    main_id = createWindow(registry, kMainHwnd, kPid);
    EXPECT_FALSE(main_id.empty());
    EXPECT_TRUE(registry.setSessionAnchor(session_id, main_id));
  }

  proto::CloseApp req() const {
    proto::CloseApp r;
    r.app_id = app_id;
    return r;
  }
};

// ------------------------------------------------------------- service API

}  // namespace

TEST(AppCloseService, UnpairedIsDeniedAndNothingExecutes) {
  CloseHarness h;
  auto r = h.service.handle(h.req(), /*paired=*/false);
  EXPECT_EQ(r.app_id, h.app_id);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error_code, "not_paired");
  EXPECT_FALSE(r.safe_message.empty());
  // PROTOCOL §6: unpaired -> nothing is executed (no seam call at all).
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.waiter.waits.empty());
}

TEST(AppCloseService, MissingLaunchServiceIsNotImplemented) {
  CloseHarness h;
  core::AppCloseService degraded(
      nullptr, &h.registry, &h.control, &h.probe, &h.waiter);
  auto r = degraded.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "not_implemented");
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.waiter.waits.empty());
}

TEST(AppCloseService, UnknownAppIdIsNotFoundAndNothingExecutes) {
  CloseHarness h;
  proto::CloseApp r2 = h.req();
  r2.app_id = "a000000000000002";  // never launched by the Host
  auto r = h.service.handle(r2, /*paired=*/true);
  EXPECT_EQ(r.app_id, r2.app_id);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error_code, "not_found");
  EXPECT_FALSE(r.safe_message.empty());
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.waiter.waits.empty());
}

TEST(AppCloseService, MismatchedSessionIdIsNotFoundStaleGuard) {
  CloseHarness h;
  proto::CloseApp r2 = h.req();
  r2.application_session_id = "99999999-8888-4777-8666-555555555555";
  auto r = h.service.handle(r2, /*paired=*/true);
  EXPECT_EQ(r.error_code, "not_found");
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.waiter.waits.empty());
}

TEST(AppCloseService, MatchingSessionIdIsAccepted) {
  CloseHarness h;
  proto::CloseApp r2 = h.req();
  r2.application_session_id = h.session_id;
  auto r = h.service.handle(r2, /*paired=*/true);
  // The session id matched: the close proceeded (ok path).
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  ASSERT_EQ(h.control.close_posts.size(), 1u);
}

TEST(AppCloseService, ClosedSessionIsNotRunning) {
  CloseHarness h;
  // The process died; the sweep marks the session closed (reported
  // once via app_status).
  h.probe.alive[CloseHarness::kPid] = false;
  auto swept = h.launch.sweep();
  ASSERT_EQ(swept.size(), 1u);
  EXPECT_EQ(swept[0].state, proto::AppRunState::CLOSED);
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "not_running");
  EXPECT_FALSE(r.safe_message.empty());
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.waiter.waits.empty());
}

TEST(AppCloseService, DeadProcessIsNotRunningWithoutSweep) {
  CloseHarness h;
  // The process died but no sweep ran yet: the point-in-time liveness
  // check catches it.
  h.probe.alive[CloseHarness::kPid] = false;
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "not_running");
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.waiter.waits.empty());
}

TEST(AppCloseService, UnverifiableLivenessIsNotFalseNotRunning) {
  CloseHarness h;
  core::AppCloseService no_probe(
      &h.launch, &h.registry, &h.control, /*probe=*/nullptr, &h.waiter);
  // No probe: the liveness check is skipped entirely (it must not
  // fabricate a dead verdict). The close proceeds to the seam.
  auto r = no_probe.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  ASSERT_EQ(h.control.close_posts.size(), 1u);
}

TEST(AppCloseService, OkWhenWindowClosesAndProcessExits) {
  CloseHarness h;
  h.waiter.result = core::ProcessExitWait::Exited;
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.app_id, h.app_id);
  EXPECT_TRUE(r.ok);
  // ok = true => error_code / safe_message empty (PROTOCOL §11).
  EXPECT_TRUE(r.error_code.empty());
  EXPECT_TRUE(r.safe_message.empty());
  // The REAL close path: WM_CLOSE posted ONCE, to the session's MAIN
  // window (the anchor) — resolved through the registry, never a wild
  // handle.
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  EXPECT_EQ(h.control.close_posts[0].hwnd, CloseHarness::kMainHwnd);
  // The process-exit wait ran for the tracked session's pid.
  ASSERT_EQ(h.waiter.waits.size(), 1u);
  EXPECT_EQ(h.waiter.waits[0].pid, CloseHarness::kPid);
}

TEST(AppCloseService, CloseGoesToMainWindowNotSessionMember) {
  CloseHarness h;
  h.waiter.result = core::ProcessExitWait::Exited;
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  // The MAIN window (anchor) is the target — NOT the session member.
  EXPECT_EQ(h.control.close_posts[0].hwnd, CloseHarness::kMainHwnd);
}

TEST(AppCloseService, CloseRefusedWhenProcessSurvivesTheWait) {
  CloseHarness h;
  // The window closed, but the app is still alive after the
  // process-exit wait (e.g. a multi-window app whose process outlived
  // the last window, or an unverified exit).
  h.waiter.result = core::ProcessExitWait::StillRunning;
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.safe_message.empty());
  // FIX-P6-RESUME-ON-REFUSAL pin co-change: this harness session
  // retains NO process handle (FakeLauncher default), so the first
  // attempt ending without an observed exit triggers the bounded
  // resume second attempt (activate + re-post): the close is posted
  // TWICE (once per bounded attempt). The refusal OUTCOME is
  // unchanged: a process that never exits is refused.
  ASSERT_EQ(h.control.close_posts.size(), 2u);
  // FIX-CLOSEAPP-WAIT: the process-exit wait is now a bounded
  // polling loop, so the seam is consulted repeatedly up to the exit
  // budget (the exact bounded shape — call cap, slice cap, total
  // budget — is asserted in
  // StuckProcessIsRefusedAfterBoundedPolling). The refusal OUTCOME
  // itself is unchanged: a process that never exits is refused.
  EXPECT_FALSE(h.waiter.waits.empty());
}

TEST(AppCloseService, CloseRefusedWhenWindowDecisionRefused) {
  CloseHarness h;
  // The window is still alive after the bounded decision wait (e.g.
  // a modal unsaved-data dialog is up on the PC). FIX-CLOSEAPP-
  // DECISION-WAIT: a Refused window decision is NO LONGER terminal —
  // the bounded process-exit wait (the authoritative "did the app
  // actually exit?" check, PROTOCOL §11) now runs. The app is refused
  // only when it ALSO does not exit within the exit budget; here the
  // process is stuck, so the refusal stands — but it is now backed by
  // the full bounded exit-wait instead of a premature 300 ms decision.
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  h.waiter.result = core::ProcessExitWait::StillRunning;
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.safe_message.empty());
  // FIX-P6-RESUME-ON-REFUSAL pin co-change: this harness session
  // retains NO process handle, so the Refused + no-exit first
  // attempt triggers the bounded resume second attempt (re-post):
  // two close posts. The refusal outcome is unchanged.
  ASSERT_EQ(h.control.close_posts.size(), 2u);
  // The process-exit wait IS consulted now (pre-fix it was skipped on
  // the Refused path — the false-negative source).
  EXPECT_FALSE(h.waiter.waits.empty());
}

TEST(AppCloseService, CloseFailedWhenPostFails) {
  CloseHarness h;
  // The close could not even be requested (invalid token / platform
  // post failed) — nothing reached the app.
  h.control.close_outcome = core::WindowCloseOutcome::Failed;
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_failed");
  EXPECT_FALSE(r.safe_message.empty());
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  EXPECT_TRUE(h.waiter.waits.empty());
}

TEST(AppCloseService, CloseFailedWhenNoTrackedWindow) {
  CloseHarness h;
  // A live session whose window is not in the registry (not detected
  // yet, or already gone from the desktop) cannot be gracefully
  // closed -> close_failed; the process is never touched.
  // (The harness registry has the window; simulate absence by
  // constructing the service against an EMPTY registry.)
  core::WindowRegistry empty_registry;
  core::AppCloseService no_window(
      &h.launch, &empty_registry, &h.control, &h.probe, &h.waiter);
  auto r = no_window.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_failed");
  EXPECT_FALSE(r.safe_message.empty());
  EXPECT_TRUE(h.control.close_posts.empty());
  EXPECT_TRUE(h.waiter.waits.empty());
}

TEST(AppCloseService, MissingWaiterNeverReportsOk) {
  CloseHarness h;
  core::AppCloseService no_waiter(
      &h.launch, &h.registry, &h.control, &h.probe, /*waiter=*/nullptr);
  // The window closed, but the exit was never VERIFIED: an unverified
  // exit is never ok (the conservative "no false CLOSED" rule).
  auto r = no_waiter.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.ok);
  ASSERT_EQ(h.control.close_posts.size(), 1u);
}

TEST(AppCloseService, CloseWaitBudgetIsNeverExceeded) {
  CloseHarness h;
  core::AppCloseService::Config cfg;
  cfg.close_wait_ms = 300;
  core::AppCloseService budgeted(
      &h.launch, &h.registry, &h.control, &h.probe, &h.waiter, cfg);
  h.waiter.result = core::ProcessExitWait::Exited;
  auto r = budgeted.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  // The window-decision wait still takes the full close_wait_ms up
  // front (unchanged by FIX-CLOSEAPP-WAIT).
  EXPECT_EQ(h.control.close_posts[0].wait_ms, 300u);
  // FIX-CLOSEAPP-WAIT accounting: the process-exit wait has its OWN
  // bounded budget (exit_wait_budget_ms, default 4000) consumed in
  // short slices (exit_poll_interval_ms, default 200) — NOT the
  // legacy single "remaining close_wait_ms" wait. With an
  // instant-Exited seam the loop stops at the first observed exit:
  // exactly one slice is requested, capped at the poll interval (the
  // fakes are instant, so the slice is exactly the poll interval —
  // no wall-clock dependence).
  ASSERT_EQ(h.waiter.waits.size(), 1u);
  EXPECT_EQ(h.waiter.waits[0].timeout_ms, 200u);
  // The stuck-process side of the bound (the total requested wait
  // never exceeds the exit budget) is asserted in
  // StuckProcessIsRefusedAfterBoundedPolling.
}

// ------------------------------------------------- FIX-CLOSEAPP-WAIT (RED)

// The live false-negative regression (2026-12-13 E2E battery, stock
// Win11 25H2): close_app for packaged Calculator returned
// close_refused in ~380-390 ms while the close ACTUALLY SUCCEEDED
// (the app exited at +2.3-2.7 s — WINDOW_REMOVE reason=closed,
// APP_STATUS state=closed, process exit verified). Root cause: the
// process-exit wait was a single fixed ~300 ms call, so a UWP-class
// slow exit (2-3 s) was reported as a refusal. A process that exits
// at 1.2 s of virtual wait time — beyond the legacy single ~300 ms
// wait, inside the new bounded budget — MUST yield ok. (Default
// Config only: this test compiles and fails against the pre-fix
// code, which is what makes it a true regression guard.)
TEST(AppCloseService, ProcessExitingAfterLegacyWaitStillSucceeds) {
  CloseHarness h;
  TimedExitProcessWaiter timed;
  timed.exit_at_ms = 1200;  // UWP-class slow exit
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &timed);
  auto r = svc.handle(h.req(), /*paired=*/true);
  // Pre-fix: the single ~300 ms wait expires first -> StillRunning ->
  // close_refused (the false negative). Post-fix: the bounded
  // polling loop observes the exit -> ok.
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  EXPECT_TRUE(r.safe_message.empty());
  // The exit was OBSERVED through polling, not a single legacy wait:
  // 1200 ms / 200 ms slices = 6 calls (deterministic — the fakes are
  // instant, so every slice is the full poll interval).
  EXPECT_EQ(timed.timeouts.size(), 6u);
  // ...and within the bounded budget.
  EXPECT_LE(timed.waited_ms, 4000u);
  ASSERT_EQ(h.control.close_posts.size(), 1u);
}

// Early-exit promptness: success is returned at the FIRST observed
// exit — a close that completes quickly never pays the full budget.
// A process exiting at 450 ms of virtual wait time succeeds after 3
// slices (200+200+200 = 600 ms virtual) — far below the 4000 ms
// budget; the loop stops instead of draining it. (Also a regression
// guard: pre-fix the single ~300 ms wait expires before 450 ms.)
TEST(AppCloseService, EarlyExitReturnsPromptlyWithoutDrainingBudget) {
  CloseHarness h;
  TimedExitProcessWaiter timed;
  timed.exit_at_ms = 450;
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &timed);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  // 450 ms -> slices at 200/400/600: the third call observes the
  // exit and the loop stops immediately (600 ms virtual << 4000 ms
  // budget; a draining loop would have made 20 calls).
  EXPECT_EQ(timed.timeouts.size(), 3u);
  EXPECT_EQ(timed.waited_ms, 600u);
}

// A genuinely stuck process is STILL refused after the full budget
// (honest failure — the fix must never turn a refusal into a false
// ok), and the polling stays bounded: the instant-StillRunning seam
// (which also models a seam error-returning instantly) cannot spin —
// the loop is call-count capped (ceil(4000/200) = 20), every slice
// is capped at the poll interval, and the total requested wait never
// exceeds the exit budget. FIX-P6-RESUME-ON-REFUSAL: this harness
// session retains NO handle, so the stuck process also triggers the
// bounded resume second attempt — 20 slices + 1 settle + 20 slices
// (the SAME per-attempt bounds, twice; the budgets are un-inflated).
TEST(AppCloseService, StuckProcessIsRefusedAfterBoundedPolling) {
  CloseHarness h;
  h.waiter.result = core::ProcessExitWait::StillRunning;
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.safe_message.empty());
  ASSERT_EQ(h.control.close_posts.size(), 2u);  // FIX-P6: one per attempt
  // Bounded polling, default budget 4000 ms / interval 200 ms:
  // at most 20 + 1 settle + 20 slice waits, each <= 200 ms, total
  // <= 8200 ms (two bounded attempts — budgets un-inflated).
  ASSERT_FALSE(h.waiter.waits.empty());
  EXPECT_LE(h.waiter.waits.size(), 41u);
  uint64_t total_ms = 0;
  for (const auto& w : h.waiter.waits) {
    EXPECT_LE(w.timeout_ms, 200u);
    total_ms += w.timeout_ms;
  }
  EXPECT_LE(total_ms, 8200u);
}

// ------------------------------------- FIX-CLOSEAPP-DECISION-WAIT (RED)

// The live false-negative regression #2 (LIVE-REGATE-BATTERY-2026-12-13,
// gate record a67092f): close_app on packaged Calculator returned
// close_refused at ~345 ms while the close ACTUALLY SUCCEEDED
// (WINDOW_REMOVE reason=closed at +3314 ms, process exit verified,
// relaunch on the same host PID works). Root cause: the window-
// DECISION path — requestClose at close_wait_ms=300 posts WM_CLOSE and
// polls IsWindow for 300 ms; the UWP window survives past 300 ms ->
// WindowCloseOutcome::Refused -> the service EARLY-RETURNED
// close_refused BEFORE the bounded process-exit wait (FIX-CLOSEAPP-
// WAIT) could run, so that wait was UNREACHABLE for slow-closing
// windows. Fix: a Refused window decision is no longer terminal — it
// falls through to the bounded process-exit wait (the authoritative
// "did the app actually exit?" check, PROTOCOL §11: ok = the app
// exited). A window that closes after the 300 ms decision slice but
// whose process exits within the exit budget MUST yield ok.
TEST(AppCloseService, WindowRefusedButProcessExitsWithinBudgetIsOk) {
  CloseHarness h;
  // The window survived the 300 ms decision slice (Refused), but the
  // process exits at ~2.5 s of virtual wait time (UWP-class slow
  // close; live evidence: process exit ~2.3-3.3 s).
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  TimedExitProcessWaiter timed;
  timed.exit_at_ms = 2500;
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &timed);
  auto r = svc.handle(h.req(), /*paired=*/true);
  // Pre-fix: the Refused early-return reports close_refused and the
  // exit-wait never runs (the false negative). Post-fix: the bounded
  // exit-wait observes the exit -> ok.
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  EXPECT_TRUE(r.safe_message.empty());
  // The exit was observed through the bounded polling loop: 2500 ms /
  // 200 ms slices -> 13 calls (deterministic — the fakes are instant,
  // so every slice is the full poll interval).
  EXPECT_EQ(timed.timeouts.size(), 13u);
  EXPECT_LE(timed.waited_ms, 4000u);
  // The window-decision slice is UNCHANGED (300 ms) — the fix adds no
  // latency to the decision phase; prompt closes stay prompt.
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  EXPECT_EQ(h.control.close_posts[0].wait_ms, 300u);
}

// A genuinely stuck window (never closes; e.g. a modal dialog the user
// never answers) is STILL refused honestly — and the refusal is now
// backed by the FULL bounded exit-wait (the authoritative check), not a
// premature 300 ms decision. Unified total budget shape: decision slice
// (close_wait_ms=300, unchanged) + exit-wait (<= exit_wait_budget_ms=
// 4000) => <= ~4.3 s worst case for BOTH decision outcomes. The polling
// stays bounded: <= 20 slice waits, each <= 200 ms, total <= 4000 ms.
// FIX-P6-RESUME-ON-REFUSAL: this harness session retains NO handle, so
// the stuck window + process also trigger the bounded resume second
// attempt — 20 slices + 1 settle + 20 slices, total <= 8200 ms (the
// SAME per-attempt bounds, twice; the budgets are un-inflated).
TEST(AppCloseService, StuckWindowIsRefusedAfterBoundedExitPolling) {
  CloseHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  h.waiter.result = core::ProcessExitWait::StillRunning;  // never exits
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.safe_message.empty());
  // The window-decision slice is unchanged (300 ms); FIX-P6: the
  // close is posted twice (once per bounded attempt, same slice).
  ASSERT_EQ(h.control.close_posts.size(), 2u);
  EXPECT_EQ(h.control.close_posts[0].wait_ms, 300u);
  EXPECT_EQ(h.control.close_posts[1].wait_ms, 300u);
  // The exit-wait RAN (pre-fix it was unreachable on the Refused path)
  // and stayed bounded — twice (20 + 1 settle + 20 slices).
  ASSERT_FALSE(h.waiter.waits.empty());
  EXPECT_LE(h.waiter.waits.size(), 41u);
  uint64_t total_ms = 0;
  for (const auto& w : h.waiter.waits) {
    EXPECT_LE(w.timeout_ms, 200u);
    total_ms += w.timeout_ms;
  }
  EXPECT_LE(total_ms, 8200u);
}

// Prompt resolution on the new path: if the process has ALREADY exited
// by the time the exit-wait polls (the close completed while the window
// decision slice was elapsing), a Refused decision resolves ok on the
// FIRST slice — the new path never drains the budget for a close that
// already happened.
TEST(AppCloseService, AlreadyExitedProcessResolvesRefusedPromptly) {
  CloseHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  TimedExitProcessWaiter timed;
  timed.exit_at_ms = 0;  // already exited
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &timed);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  // Exactly one slice, no drain.
  ASSERT_EQ(timed.timeouts.size(), 1u);
  EXPECT_EQ(timed.waited_ms, 200u);
}

// FAST-CLOSE PROMPTNESS regression guard: the decision-path fix must
// NOT slow the prompt path. A classic Win32 window that closes within
// the 300 ms decision slice (Closed) with a process that exits
// immediately: exactly ONE requestClose at the unchanged 300 ms slice
// and exactly ONE exit-wait slice, then ok. (Passes pre-fix by
// construction — it guards the Closed path against future latency.)
TEST(AppCloseService, FastCloseRemainsPromptNoAddedLatency) {
  CloseHarness h;
  // Harness default: window decision Closed, waiter Exited (instant).
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  EXPECT_EQ(h.control.close_posts[0].wait_ms, 300u);  // slice unchanged
  ASSERT_EQ(h.waiter.waits.size(), 1u);  // first-slice exit, no drain
  EXPECT_EQ(h.waiter.waits[0].timeout_ms, 200u);
}

// -------------------------------------- FIX-CLOSEAPP-PACKAGED-PID (RED)

// The live false-negative regression #3 (LIVE-GATE-BATCH-2026-12-13,
// gate record 12899f6): close_app on packaged Calculator returned
// close_refused at ~321 ms (300 ms decision slice + ~21 ms BLIND
// exit-wait) while the app ACTUALLY exited ~3 s later (WINDOW_REMOVE
// reason=unavailable at +2968 ms). Root cause: the PACKAGED (UWP)
// launch class retains NO process handle (Win32Launcher.cpp:267 —
// "ActivateApplication does not hand one out") and the session pid is
// the transient broker/bootstrapper, so the bounded exit-wait's
// OpenProcess(broker) fails and the seam returns StillRunning on every
// slice (`if (!h) return StillRunning;`) — the exit-wait is BLIND for
// the packaged class. The REAL app pid IS discoverable from the
// announced window (GetWindowThreadProcessId returns the real
// CalculatorApp.exe pid, NOT the broker). Fix: the exit-wait waits on
// the window-owner pid resolved from the session's tracked window
// (captured while the window still existed). A packaged-style close
// where the window resolves to a real app pid that exits within the
// budget MUST yield ok.
TEST(AppCloseService, PackagedAppWaitsOnWindowOwnerPidAndExitsWithinBudgetIsOk) {
  PackagedCloseHarness h;
  // The UWP window survives the 300 ms decision slice (Refused) — the
  // live shape (gate record 12899f6).
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  PackagedBlindWaiter waiter;
  waiter.real_pid = PackagedCloseHarness::kRealPid;
  waiter.exit_at_ms = 2500;  // UWP-class late close (~2.5-3 s live)
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &waiter);
  auto r = svc.handle(h.req(), /*paired=*/true);
  // Pre-fix: the exit-wait is addressed to the BROKER pid (the only
  // thing the session tracked) with NO handle -> OpenProcess(broker)
  // fails -> StillRunning on every slice -> close_refused @~321 ms
  // even though the app exits ~3 s later (the live false negative).
  // Post-fix: the exit-wait is addressed to the window-owner (REAL
  // app) pid -> observes the exit -> ok.
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  EXPECT_TRUE(r.safe_message.empty());
  // Every exit-wait slice was addressed to the REAL app pid — NEVER
  // the broker (proves the fix waits on the real process).
  ASSERT_FALSE(waiter.waits.empty());
  for (const auto& w : waiter.waits) {
    EXPECT_EQ(w.pid, PackagedCloseHarness::kRealPid);
    EXPECT_TRUE(w.handle == nullptr);  // packaged class: no retained handle
  }
  // The exit was observed through the bounded polling loop: 2500 ms /
  // 200 ms slices -> 13 calls (deterministic — the fakes are instant,
  // so every slice is the full poll interval).
  EXPECT_EQ(waiter.waits.size(), 13u);
  EXPECT_EQ(waiter.waited_ms, 2600u);
  EXPECT_LE(waiter.waited_ms, 4000u);
  // The window-decision slice is UNCHANGED (300 ms) — the fix adds no
  // latency to the decision phase; prompt closes stay prompt.
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  EXPECT_EQ(h.control.close_posts[0].wait_ms, 300u);
}

// TIMING (constraint ii): the window-owner pid must be resolved WHILE
// THE WINDOW STILL EXISTS. The registry snapshot is taken BEFORE
// requestClose, so even when the window is destroyed within the
// decision slice (a FAST close), the exit-wait still has a valid pid
// to wait on. A packaged fast close whose real process exits at ~450
// ms of virtual wait time must yield ok after 3 slices — the captured
// pid survives the window's destruction. (Pre-fix: the exit-wait is
// addressed to the blind broker pid -> close_refused.)
TEST(AppCloseService, PackagedAppFastCloseUsesCapturedWindowOwnerPid) {
  PackagedCloseHarness h;
  // The window closes within the decision slice (Closed — fast close).
  h.control.close_outcome = core::WindowCloseOutcome::Closed;
  PackagedBlindWaiter waiter;
  waiter.real_pid = PackagedCloseHarness::kRealPid;
  waiter.exit_at_ms = 450;
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &waiter);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  // Every slice was addressed to the captured window-owner (real) pid.
  ASSERT_FALSE(waiter.waits.empty());
  for (const auto& w : waiter.waits)
    EXPECT_EQ(w.pid, PackagedCloseHarness::kRealPid);
  // 450 ms -> slices at 200/400/600: the third call observes the exit
  // and the loop stops immediately (no budget drain).
  EXPECT_EQ(waiter.waits.size(), 3u);
  EXPECT_EQ(waiter.waited_ms, 600u);
}

// A genuinely stuck packaged app (the REAL pid never exits) is STILL
// refused honestly within the bounded budget — and the refusal is now
// backed by waiting on the REAL app pid (not the blind broker). The
// polling stays bounded: <= 20 slice waits, each <= 200 ms, total
// <= 4000 ms. (Pre-fix this test ALSO refuses, but on the blind broker
// pid — the pid assertion below is what makes it a true regression
// guard for the fix.) FIX-P6-RESUME-ON-REFUSAL: the stuck packaged
// close (no retained handle + no observed exit) now ALSO runs the
// bounded resume second attempt — 20 slices + 1 settle + 20 slices,
// total <= 8200 ms (the SAME per-attempt bounds, twice; the budgets
// are un-inflated) — and the refusal stays honest.
TEST(AppCloseService, PackagedAppStuckRealProcessIsRefusedAfterBoundedBudget) {
  PackagedCloseHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  PackagedBlindWaiter waiter;
  waiter.real_pid = PackagedCloseHarness::kRealPid;
  waiter.exit_at_ms = UINT32_MAX;  // the real app NEVER exits
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &waiter);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.safe_message.empty());
  // The refusal is backed by waiting on the REAL app pid for the full
  // bounded budget — never the blind broker pid.
  ASSERT_FALSE(waiter.waits.empty());
  for (const auto& w : waiter.waits)
    EXPECT_EQ(w.pid, PackagedCloseHarness::kRealPid);
  EXPECT_LE(waiter.waits.size(), 41u);  // FIX-P6: 20 + 1 settle + 20
  uint64_t total_ms = 0;
  for (const auto& w : waiter.waits) {
    EXPECT_LE(w.timeout_ms, 200u);
    total_ms += w.timeout_ms;
  }
  EXPECT_LE(total_ms, 8200u);  // FIX-P6: two bounded attempts
  // The window-decision slice is unchanged (300 ms); FIX-P6: the
  // close is posted twice (once per bounded attempt, same slice).
  ASSERT_EQ(h.control.close_posts.size(), 2u);
  EXPECT_EQ(h.control.close_posts[0].wait_ms, 300u);
  EXPECT_EQ(h.control.close_posts[1].wait_ms, 300u);
}

// ------------------------- FIX-P6-RESUME-ON-REFUSAL (RED, 2026-12-17)

// The P6 defect (Area 9 hard FAIL): close_app returns close_refused
// for a suspended / lifecycle-degraded PACKAGED (UWP) app. D1c +
// p6_probe established the refusing layer is CORRECT (an honest
// bounded exit-wait — a degraded app simply does not process the
// posted WM_CLOSE within the ~4.3 s budget); the defect is UPSTREAM:
// the close path has NO resume/activate step, so a degraded app is
// never given a chance to pump the close. Fix shape (ADOPTED):
// resume-on-REFUSAL — a SECOND bounded attempt (ONE activate via the
// existing IWindowControl::activate seam + bounded settle + re-post +
// the SAME un-inflated exit-wait) fired ONLY after the first attempt
// ends without an observed exit; NOT resume-first (the probe measured
// healthy packaged closes at ~3.9-4.5 s against the ~4.3 s budget —
// pre-close latency on every close would flip marginal-healthy
// closes to refused). Trigger on QUERYABLE state: the packaged class
// (structurally: NO retained process handle — App Model suspension is
// NOT OS-queryable, p6_probe) + no observed exit. This test drives the
// degraded shape (Refused decision + the process NEVER processes the
// close — the probe's Phase B lifecycle-degraded repro) and asserts
// the resume was attempted and the second attempt is bounded. On
// CURRENT production (no resume step) this FAILS: no activate is
// recorded and the close is posted only once.
TEST(AppCloseService, PackagedRefusedCloseAttemptsResumeThenSecondBoundedClose) {
  PackagedCloseHarness h;
  // The degraded (suspended-like) packaged app: the UWP window
  // survives the decision slice (Refused — the live shape) and the
  // process NEVER processes the posted WM_CLOSE.
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  PackagedBlindWaiter waiter;
  waiter.real_pid = PackagedCloseHarness::kRealPid;
  waiter.exit_at_ms = UINT32_MAX;  // the degraded app never exits
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &waiter);
  auto r = svc.handle(h.req(), /*paired=*/true);
  // (1) The refusal stays HONEST: a genuinely stuck app is still
  // refused — the resume step never turns a real refusal into a lie.
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.safe_message.empty());
  // (2) The resume WAS attempted: exactly ONE activate, on the
  // session's registry-resolved MAIN window (never a wild handle,
  // never an unrelated window). Pre-fix: NO activate at all.
  ASSERT_EQ(h.control.activates.size(), 1u);
  EXPECT_EQ(h.control.activates[0], PackagedCloseHarness::kMainHwnd);
  // (3) The close was RE-POSTed to the SAME resolved window at the
  // UNCHANGED 300 ms decision slice (budgets un-inflated).
  ASSERT_EQ(h.control.close_posts.size(), 2u);
  EXPECT_EQ(h.control.close_posts[1].hwnd, PackagedCloseHarness::kMainHwnd);
  EXPECT_EQ(h.control.close_posts[1].wait_ms, 300u);
  // (4) The second attempt is BOUNDED: first budget (<= 20 slices)
  // + one settle slice + second budget (<= 20 slices), every slice
  // <= 200 ms, total <= 8200 ms — every wait on the REAL app pid
  // (packaged class: the window-owner pid, no retained handle).
  ASSERT_GE(waiter.waits.size(), 21u);
  EXPECT_LE(waiter.waits.size(), 41u);
  uint64_t total_ms = 0;
  for (const auto& w : waiter.waits) {
    EXPECT_EQ(w.pid, PackagedCloseHarness::kRealPid);
    EXPECT_TRUE(w.handle == nullptr);
    EXPECT_LE(w.timeout_ms, 200u);
    total_ms += w.timeout_ms;
  }
  EXPECT_LE(total_ms, 8200u);
}

// The payoff shape (and the honest-refusal counterpart): the degraded
// app is resumed by the activate and processes the ALREADY-QUEUED
// first WM_CLOSE (PostMessage succeeds even for a suspended app — the
// message waits in the thread queue, p6_probe) and exits at 4100 ms
// of cumulative virtual wait — JUST past the first 4000 ms budget.
// Pre-fix: the first budget drains without an observed exit ->
// close_refused (the defect: the app was never given a chance to
// pump the close). Post-fix: the resume activate gives the app its
// chance; the bounded settle slice (ONE poll interval, the existing
// exit_poll_interval_ms — no new budget) observes the exit -> ok, and
// the re-post is not needed. The resume path can therefore flip a
// marginal refusal into a VERIFIED ok — never a false one (the exit
// is observed through the same exit-wait seam).
TEST(AppCloseService, PackagedResumeSettleObservesExitIsOk) {
  PackagedCloseHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  PackagedBlindWaiter waiter;
  waiter.real_pid = PackagedCloseHarness::kRealPid;
  waiter.exit_at_ms = 4100;  // exits just past the first budget
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &waiter);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  EXPECT_TRUE(r.safe_message.empty());
  // The resume WAS attempted (one activate on the MAIN window)...
  ASSERT_EQ(h.control.activates.size(), 1u);
  EXPECT_EQ(h.control.activates[0], PackagedCloseHarness::kMainHwnd);
  // ...and the settle observed the exit BEFORE any re-post: the close
  // was posted exactly ONCE (no second WM_CLOSE needed).
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  // Accounting: 20 first-budget slices (4000 ms) + 1 settle slice
  // (200 ms) = 21 calls; the exit observed at 4200 >= 4100.
  ASSERT_EQ(waiter.waits.size(), 21u);
  EXPECT_EQ(waiter.waited_ms, 4200u);
}

// The mechanism-B reliability caveat, pinned: SetForegroundWindow MAY
// be foreground-locked from the host process (the P6 probe's harness
// observed gle=1407 with the AttachThreadInput escalation failing —
// UNPROVEN from the host's context; deferred to the P6 live gate).
// The activate result is ADVISORY: ONE bounded attempt, NO retry
// loop, and the bounded second attempt proceeds regardless. If the
// app is still stuck after the resume attempt, the refusal stays
// honest and bounded.
TEST(AppCloseService, PackagedResumeActivateFailureStillRefusesHonestly) {
  PackagedCloseHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  h.control.activate_result = false;  // the foreground-lock shape
  PackagedBlindWaiter waiter;
  waiter.real_pid = PackagedCloseHarness::kRealPid;
  waiter.exit_at_ms = UINT32_MAX;  // still stuck after the resume attempt
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &waiter);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.safe_message.empty());
  // The resume was attempted exactly once (no unbounded retry)...
  ASSERT_EQ(h.control.activates.size(), 1u);
  EXPECT_EQ(h.control.activates[0], PackagedCloseHarness::kMainHwnd);
  // ...and the bounded second attempt ran anyway (re-post at the
  // unchanged 300 ms slice + the same bounded exit-wait budgets).
  ASSERT_EQ(h.control.close_posts.size(), 2u);
  EXPECT_EQ(h.control.close_posts[1].wait_ms, 300u);
  ASSERT_GE(waiter.waits.size(), 21u);
  EXPECT_LE(waiter.waits.size(), 41u);
  uint64_t total_ms = 0;
  for (const auto& w : waiter.waits) {
    EXPECT_LE(w.timeout_ms, 200u);
    total_ms += w.timeout_ms;
  }
  EXPECT_LE(total_ms, 8200u);
}

// BUDGET PROTECTION (the probe's key constraint): a HEALTHY packaged
// close — the process exits within the FIRST bounded attempt — NEVER
// sees the resume step: no activate, no re-post, ONE bounded exit-
// wait. (Passes pre-fix by construction — it guards the fix against
// adding latency to the healthy path. The probe measured healthy
// packaged closes at ~3.9-4.5 s against the ~4.3 s budget: a resume-
// FIRST design would flip marginal-healthy closes to refused.)
TEST(AppCloseService, HealthyPackagedCloseNeverTriggersResume) {
  PackagedCloseHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  PackagedBlindWaiter waiter;
  waiter.real_pid = PackagedCloseHarness::kRealPid;
  waiter.exit_at_ms = 2500;  // healthy: exits within the FIRST budget
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &waiter);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  EXPECT_TRUE(h.control.activates.empty());
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  EXPECT_EQ(h.control.close_posts[0].wait_ms, 300u);
  ASSERT_EQ(waiter.waits.size(), 13u);  // 2500/200 -> 13 slices
  EXPECT_EQ(waiter.waited_ms, 2600u);
  EXPECT_LE(waiter.waited_ms, 4000u);
}

// STALE-TOKEN SAFETY (plan Forbidden: never blind-post to an
// unrelated window): the window closed within the decision slice and
// the registry processed its destruction while the exit-wait ran (the
// waiter fakes the Destroy event on the first slice). The process
// lingers. Once the registry no longer tracks the window, the resume
// step must NOT activate/re-post to the stale (possibly RECYCLED —
// Windows reuses HWND values after destruction) handle token. The
// window actions are skipped; the second bounded exit-wait still runs
// (process observation is window-independent — it still catches the
// marginal-healthy late exit). Pre-fix this FAILS on the wait count
// (no second attempt at all: 20 waits, not 41).
TEST(AppCloseService, PackagedResumeSkipsWindowActionsWhenWindowGone) {
  PackagedCloseHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Closed;
  PackagedBlindWaiter waiter;
  waiter.real_pid = PackagedCloseHarness::kRealPid;
  waiter.exit_at_ms = UINT32_MAX;  // the process never exits
  waiter.destroy_registry = &h.registry;
  waiter.destroy_hwnd = PackagedCloseHarness::kMainHwnd;
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &waiter);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.ok);
  // No blind activate/re-post to the gone window...
  EXPECT_TRUE(h.control.activates.empty());
  ASSERT_EQ(h.control.close_posts.size(), 1u);  // no re-post
  // ...but the bounded second attempt still ran: 20 first-budget
  // slices + 1 settle + 20 second-budget slices, every slice <= 200
  // ms, total <= 8200 ms, all on the REAL app pid.
  ASSERT_EQ(waiter.waits.size(), 41u);
  uint64_t total_ms = 0;
  for (const auto& w : waiter.waits) {
    EXPECT_EQ(w.pid, PackagedCloseHarness::kRealPid);
    EXPECT_LE(w.timeout_ms, 200u);
    total_ms += w.timeout_ms;
  }
  EXPECT_LE(total_ms, 8200u);
}

// CLASSIC PATH UNCHANGED (FIX_PLAN acceptance): a handle-retained
// classic launch that is stuck NEVER sees the resume step — no
// activate, exactly ONE close post, the SINGLE bounded exit-wait
// budget on the retained handle. (Passes pre-fix by construction —
// it guards the classic path against the fix regressing it.)
TEST(AppCloseService, ClassicStuckCloseNeverTriggersResume) {
  ClassicHandleHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  FakeProcessWaiter stuck;  // records (pid, handle, timeout)
  stuck.result = core::ProcessExitWait::StillRunning;  // never exits
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &stuck);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_EQ(r.error_code, "close_refused");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(h.control.activates.empty());
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  EXPECT_EQ(h.control.close_posts[0].wait_ms, 300u);
  // The SINGLE bounded exit-wait budget on the RETAINED handle.
  ASSERT_FALSE(stuck.waits.empty());
  EXPECT_LE(stuck.waits.size(), 20u);
  uint64_t total_ms = 0;
  for (const auto& w : stuck.waits) {
    EXPECT_EQ(w.handle, &h.fake_handle_storage);
    EXPECT_LE(w.timeout_ms, 200u);
    total_ms += w.timeout_ms;
  }
  EXPECT_LE(total_ms, 4000u);
}

// CLASSIC regression guard (constraint i): the classic launch path
// retains a process handle — the exit-wait must keep using the RETAINED
// HANDLE (authoritative: it keeps the process object queryable after
// termination). The packaged window-owner-pid resolution is ADDITIVE
// (used only when NO handle was retained) and must not touch this
// path. (Passes pre-fix by construction — it guards the classic path
// against the fix regressing it.)
TEST(AppCloseService, ClassicRetainedHandlePathUnchangedWaitsOnHandle) {
  ClassicHandleHarness h;
  PackagedBlindWaiter waiter;  // records (pid, handle, timeout)
  core::AppCloseService svc(
      &h.launch, &h.registry, &h.control, &h.probe, &waiter);
  auto r = svc.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.error_code.empty());
  ASSERT_EQ(h.control.close_posts.size(), 1u);
  // The exit-wait ran and was addressed to the RETAINED HANDLE + the
  // session pid — the classic path is UNCHANGED by the fix.
  ASSERT_FALSE(waiter.waits.empty());
  EXPECT_EQ(waiter.waits[0].handle, &h.fake_handle_storage);
  EXPECT_EQ(waiter.waits[0].pid, ClassicHandleHarness::kPid);
}

TEST(AppCloseService, SweepReportsClosedAfterSuccessfulClose) {
  CloseHarness h;
  h.waiter.result = core::ProcessExitWait::Exited;
  auto r = h.service.handle(h.req(), /*paired=*/true);
  EXPECT_TRUE(r.ok);
  // After the app exited, the EXISTING app_status sweep (the client's
  // "app is gone" signal — no new signal) reports state = closed for
  // the session, and reports it exactly once.
  h.probe.alive[CloseHarness::kPid] = false;
  auto swept = h.launch.sweep();
  ASSERT_EQ(swept.size(), 1u);
  EXPECT_EQ(swept[0].app_id, h.app_id);
  EXPECT_EQ(swept[0].state, proto::AppRunState::CLOSED);
  EXPECT_EQ(swept[0].application_session_id, h.session_id);
  EXPECT_TRUE(h.launch.sweep().empty());  // reported at most once
}

TEST(AppCloseService, SafeMessagesAreUserSafeProse) {
  // Every error path returns one of the stable, user-safe strings —
  // never a PID, window handle, path, or OS error text (asserted by
  // exact value, which is the strongest hygiene check available).
  struct Case {
    std::string code;
    std::string message;
  };
  const std::vector<Case> cases = {
      {"not_paired", "Pair with the host before sending this message"},
      {"not_found", "No running application matches this request"},
      {"not_running", "The application is not currently running"},
      {"close_refused", "The application did not close within the expected time"},
      {"close_failed", "The close request could not be completed"},
  };
  CloseHarness h;
  h.control.close_outcome = core::WindowCloseOutcome::Refused;
  // FIX-CLOSEAPP-DECISION-WAIT: a Refused window decision now falls
  // through to the bounded exit-wait, so the close_refused case needs
  // the process to ALSO be stuck (StillRunning) — otherwise the
  // exit-wait would observe a (hypothetical) exit and the result would
  // be ok, not close_refused.
  h.waiter.result = core::ProcessExitWait::StillRunning;
  for (const auto& c : cases) {
    SCOPED_TRACE(c.code);
    proto::CloseApp q = h.req();
    proto::CloseAppResult r;
    if (c.code == "not_paired") {
      r = h.service.handle(q, /*paired=*/false);
    } else if (c.code == "not_found") {
      q.app_id = "a000000000000002";
      r = h.service.handle(q, /*paired=*/true);
    } else if (c.code == "not_running") {
      h.probe.alive[CloseHarness::kPid] = false;
      r = h.service.handle(q, /*paired=*/true);
      h.probe.alive[CloseHarness::kPid] = true;
    } else if (c.code == "close_refused") {
      r = h.service.handle(q, /*paired=*/true);
    } else {
      h.control.close_outcome = core::WindowCloseOutcome::Failed;
      r = h.service.handle(q, /*paired=*/true);
      h.control.close_outcome = core::WindowCloseOutcome::Refused;
    }
    EXPECT_EQ(r.error_code, c.code);
    EXPECT_EQ(r.safe_message, c.message);
  }
}

// --------------------------------------------- SessionAuth request dispatch

namespace {

struct CloseDispatchHarness {
  CloseHarness inner;
  app::PairingHost host;
  app::ControlServices services;
  std::shared_ptr<app::SessionAuth> session;
  std::string code;
  uint64_t now = 1'000'000'000ull;

  CloseDispatchHarness() {
    host.beginEpoch(now);
    code = host.currentCode();
    services.close_app = &inner.service;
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

  proto::Envelope closeApp(uint32_t request_id) const {
    proto::Envelope e;
    e.kind = "close_app";
    e.request_id = request_id;
    proto::CloseApp ca;
    ca.app_id = inner.app_id;
    e.payload = ca;
    return e;
  }

  const proto::CloseAppResult* resultOf(
      const std::vector<proto::Envelope>& replies) {
    if (replies.empty() || replies[0].kind != "close_app_result")
      return nullptr;
    return std::get_if<proto::CloseAppResult>(&replies[0].payload);
  }
};

}  // namespace

TEST(CloseAppDispatch, UnpairedCloseAppDeniedTypedAndNothingExecutes) {
  CloseDispatchHarness h;
  EXPECT_EQ(h.session->state(), app::SessionState::Unpaired);
  auto replies = h.session->handle(h.closeApp(7));
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(replies[0].kind, "close_app_result");
  EXPECT_EQ(replies[0].request_id.value_or(0), 7u);  // echoed
  const auto* r = h.resultOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->app_id, h.inner.app_id);
  EXPECT_FALSE(r->ok);
  EXPECT_EQ(r->error_code, "not_paired");
  EXPECT_FALSE(r->safe_message.empty());
  // Nothing was executed.
  EXPECT_TRUE(h.inner.control.close_posts.empty());
  EXPECT_TRUE(h.inner.waiter.waits.empty());
}

TEST(CloseAppDispatch, PairedCloseAppExecutedAndResultTyped) {
  CloseDispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  ASSERT_EQ(h.session->state(), app::SessionState::Paired);
  h.inner.waiter.result = core::ProcessExitWait::Exited;

  auto replies = h.session->handle(h.closeApp(9));
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(replies[0].kind, "close_app_result");
  EXPECT_EQ(replies[0].request_id.value_or(0), 9u);  // echoed
  const auto* r = h.resultOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->app_id, h.inner.app_id);
  EXPECT_TRUE(r->ok);
  EXPECT_TRUE(r->error_code.empty());
  EXPECT_TRUE(r->safe_message.empty());
  // Executed through the seam against the registry-resolved MAIN
  // window.
  ASSERT_EQ(h.inner.control.close_posts.size(), 1u);
  EXPECT_EQ(h.inner.control.close_posts[0].hwnd, CloseHarness::kMainHwnd);
}

TEST(CloseAppDispatch, PairedNotFoundIsTyped) {
  CloseDispatchHarness h;
  ASSERT_TRUE(h.pairUp());
  proto::Envelope e;
  e.kind = "close_app";
  e.request_id = 10;
  proto::CloseApp ca;
  ca.app_id = "a000000000000002";  // never launched by the Host
  e.payload = ca;
  auto replies = h.session->handle(e);
  ASSERT_EQ(replies.size(), 1u);
  const auto* r = h.resultOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_FALSE(r->ok);
  EXPECT_EQ(r->error_code, "not_found");
  EXPECT_TRUE(h.inner.control.close_posts.empty());
  EXPECT_TRUE(h.inner.waiter.waits.empty());
}

TEST(CloseAppDispatch, PairedWithoutServiceIsLegacyNotImplemented) {
  // The legacy placeholder stays byte-identical when no close service
  // is injected (the selftest + any pre-injection wiring).
  CloseDispatchHarness h;
  h.services.close_app = nullptr;
  ASSERT_TRUE(h.pairUp());
  auto replies = h.session->handle(h.closeApp(11));
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(replies[0].kind, "close_app_result");
  EXPECT_EQ(replies[0].request_id.value_or(0), 11u);
  const auto* r = h.resultOf(replies);
  ASSERT_NE(r, nullptr);
  EXPECT_FALSE(r->ok);
  EXPECT_EQ(r->error_code, "not_implemented");
  EXPECT_TRUE(h.inner.control.close_posts.empty());
}
