// RW-H-010 Stage 2 (H-WINDOWS, plan FR-03): hermetic Win32
// window-source integration test.
//
// The test process creates its OWN top-level window and owned dialog
// (plain Win32 windows — no user apps, no leftover processes; the
// watchdog must not trip) and verifies the real WinEvents adapter
// (SetWinEventHook thread + EnumWindows reconciliation scan) against
// the portable WindowRegistry:
//   * announce with a UUID window_id, correct pid/tid/title/class,
//     client-area geometry and DPI;
//   * owner link (owner_window_id) + session correlation + roles;
//   * WindowModal inference from the real IsWindowEnabled read;
//   * destroy -> Remove for the dialog only (parent survives);
//   * reconciliation: a window created BEFORE the hook is installed
//     is recovered by the initial scan (missed-CREATE); repeated
//     scans are idempotent (no duplicate announce);
//   * title change.
//
// SESSION CONTEXT (verified on the runner 2026-11-27, diag probes
// C:\rwh\diag_vis.cpp / diag_en.cpp): in a HEADLESS session (session
// 0, sshd) a top-level window can NEVER transition to the visible
// state — IsWindowVisible() stays FALSE even with WS_VISIBLE, and
// ShowWindow(SW_SHOWNORMAL) fails with ERROR_CANCELLED (1400).
// EnableWindow(FALSE) likewise REPORTS failure but still applies the
// state change (a STATECHANGE is observable). SW_MINIMIZE never
// registers for an unshown window. The suite therefore probes the
// context once (TopLevelWindowsCanBeShown) and asserts per context:
//   * interactive session: full visibility assertions (visible flag,
//     z-order ranks, minimize/restore);
//   * headless session: everything else (creation/announce/geometry/
//     DPI/owner/session/role/WindowModal AND the AppModal transition
//     via EnableWindow/STATECHANGE, destroy, scan, title), with the
//     visibility-dependent checks (visible flag, z-order ranks,
//     minimize/restore) recorded as expected-skip (NOT RUN in that
//     context) and the reported visible==false / z_order_rank==-1
//     asserted as the true adapter output for the context.
//
// WINDOWS ONLY: the test exercises real windows and WinEvents —
// meaningless (and uncompilable) on macOS. Recorded as NOT RUN on
// macOS by design (AGENTS.md: Win32 targets do not compile there).
//
// Hermeticity: every window this file creates is destroyed in
// TearDown (or immediately inside the capability probe); no process
// is launched; the only cross-thread activity is the adapter's own
// hook thread, which stop() joins.

#include "win32/windows/Win32WindowSource.hpp"

// HI-BOX-WGC-CLOAK-FIX: the cloak query + the un-cloak adapter under
// test (hermetic: the test's OWN window only).
#include "win32/windows/Win32DwmCloak.hpp"
#include "win32/windows/Win32WindowControl.hpp"

#include "app/Win32Env.hpp"

#include <gtest/gtest.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace remotewindows;

namespace {

bool IsUuid(const std::string& s) {
  if (s.size() != 36) return false;
  for (int i = 0; i < 36; ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (s[i] != '-') return false;
    } else if (s[i] < '0' || (s[i] > '9' && s[i] < 'a') || s[i] > 'f') {
      return false;
    }
  }
  if (s[14] != '4') return false;  // version 4
  const char v = s[19];
  return v == '8' || v == '9' || v == 'a' || v == 'b';
}

// Pump this (test) thread's message queue briefly — the created windows
// live on this thread.
void Pump() {
  MSG m;
  while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE) > 0) {
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  Sleep(10);
}

// Poll until `pred` holds (bounded), pumping this thread meanwhile.
bool WaitUntil(const std::function<bool()>& pred, int timeout_ms = 15000) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  for (;;) {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE) > 0) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
    if (pred()) return true;
    if (std::chrono::steady_clock::now() >= deadline) return pred();
    Sleep(20);
  }
}

// One-shot context probe: can a top-level window become VISIBLE in this
// session? (Interactive desktop: yes. Session 0 / headless: never —
// ShowWindow fails with ERROR_CANCELLED; see the file header.)
bool TopLevelWindowsCanBeShown() {
  static const bool can = [] {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = [](HWND h, UINT msg, WPARAM w, LPARAM l) -> LRESULT {
      return DefWindowProcW(h, msg, w, l);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RWHDiagCapProbe";
    RegisterClassExW(&wc);
    HWND h = CreateWindowExW(0, L"RWHDiagCapProbe", L"cap",
                             WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 64, 64,
                             nullptr, nullptr, GetModuleHandleW(nullptr),
                             nullptr);
    if (!h) return false;
    bool visible = false;
    for (int i = 0; i < 25 && !visible; ++i) {
      MSG m;
      while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
      }
      Sleep(50);
      visible = IsWindowVisible(h) != 0;
    }
    DestroyWindow(h);
    return visible;
  }();
  return can;
}

class Win32WindowsRegistryTest : public ::testing::Test {
 protected:
  struct Sink final : win32::WindowSourceSink {
    core::WindowRegistry* reg = nullptr;
    std::mutex mu;
    core::EventSequence scan_seq = 0;
    std::vector<core::RegistryNotification> notifications;
    void onWindowEvent(const core::WindowEvent& ev) override {
      char line[160];
      std::snprintf(line, sizeof(line),
                    "E kind=%d hwnd=%s pid=%u geo=%d vis=%d st=%d z=%d "
                    "act=%d rel=%d\n",
                    (int)ev.kind, ev.info.hwnd.c_str(), ev.info.pid,
                    (int)ev.info.has_geometry, (int)ev.info.has_visibility,
                    (int)ev.info.has_state, (int)ev.info.has_z_order,
                    (int)ev.info.has_active, (int)ev.info.has_relationships);
      onEventRecorded(line);
      auto n = reg->applyEvent(ev);
      if (n.empty()) return;
      std::lock_guard lk(mu);
      notifications.insert(notifications.end(), n.begin(), n.end());
    }
    void onScanStarted() override { scan_seq = reg->eventSequence(); }
    void onScan(const std::vector<core::NativeWindowInfo>& scan) override {
      onEventRecorded("SCAN n=" + std::to_string(scan.size()));
      auto n = reg->reconcile(scan, scan_seq);
      std::lock_guard lk(mu);
      notifications.insert(notifications.end(), n.begin(), n.end());
    }
    bool removed(const std::string& window_id) {
      std::lock_guard lk(mu);
      for (const auto& n : notifications) {
        if (n.kind == core::RegistryNotificationKind::Remove &&
            n.window_id == window_id)
          return true;
      }
      return false;
    }
    size_t announcesFor(const std::string& window_id) {
      std::lock_guard lk(mu);
      size_t c = 0;
      for (const auto& n : notifications)
        if (n.kind == core::RegistryNotificationKind::Announce &&
            n.window_id == window_id)
          ++c;
      return c;
    }
    // Bounded structured timeline of what the adapter delivered (raw
    // events + scan markers) — diagnostics only, no window contents.
    void onEventRecorded(const std::string& line) {
      std::lock_guard lk(mu);
      if (raw_events.size() < 20000) raw_events.push_back(line);
    }
    std::vector<core::RegistryNotification> snapshot() {
      std::lock_guard lk(mu);
      return notifications;
    }
    std::vector<std::string> rawEvents() {
      std::lock_guard lk(mu);
      return raw_events;
    }

   private:
    std::vector<std::string> raw_events;
  };

  core::WindowRegistry registry_;
  Sink sink_;
  win32::Win32WindowSource::Options opts_{/*scan_interval_ms=*/500,
                                          /*initial_scan=*/true};
  win32::Win32WindowSource source_{opts_};
  std::wstring class_name_;
  std::vector<HWND> created_;
  // True when top-level windows can actually be shown in this session.
  bool visible_ctx_ = false;

  static void EnsureClass(const std::wstring& name) {
    static bool done = false;
    if (done) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = [](HWND h, UINT msg, WPARAM w, LPARAM l) -> LRESULT {
      return DefWindowProcW(h, msg, w, l);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = name.c_str();
    RegisterClassExW(&wc);
    done = true;
  }

  void SetUp() override {
    class_name_ = L"RWHTestWindowClass" +
                  std::to_wstring(static_cast<unsigned long>(
                      GetCurrentProcessId()));
    EnsureClass(class_name_);
    sink_.reg = &registry_;
    visible_ctx_ = TopLevelWindowsCanBeShown();
  }

  // Diagnostics: on a failing test, dump the structured adapter
  // timeline + notification sequence + final registry state to
  // C:\rwh\winreg_fail_<TestName>.log. Structured fields only — never
  // window contents (AGENTS.md hard rule 3 applies to logs too).
  void DumpFailDiagnostics() {
    const ::testing::TestInfo* info =
        ::testing::UnitTest::GetInstance()->current_test_info();
    const char* name = info ? info->name() : "unknown";
    const std::string path =
        std::string("C:\\rwh\\winreg_fail_") + name + ".log";
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return;
    std::fprintf(f, "# legend E kind: 0=Create 1=Show 2=Hide 3=Destroy "
                    "4=NameChange 5=LocationChange 6=FocusGained 7=FocusLost "
                    "8=Minimize 9=Restore 10=EnableChange\n");
    std::fprintf(f, "# legend n kind: 0=Announce 1=Update 2=Reannounce "
                    "3=Remove\n");
    std::fprintf(f, "# legend role: 0=Unspecified 1=Main 2=Document 3=Dialog "
                    "4=FilePicker 5=Popup 6=Tool 7=Auxiliary 8=Unknown\n");
    std::fprintf(f, "# legend mod: 0=None 1=WindowModal 2=AppModal; "
                    "surf: 0=IndependentTopLevel 1=ChildControl\n");
    for (const auto& line : sink_.rawEvents())
      std::fputs(line.c_str(), f);
    std::fputs("---- notifications ----\n", f);
    const auto notifs = sink_.snapshot();
    for (size_t i = 0; i < notifs.size(); ++i) {
      const auto& n = notifs[i];
      if (n.kind == core::RegistryNotificationKind::Remove) {
        std::fprintf(f, "%zu R id=%.8s reason=%s\n", i, n.window_id.c_str(),
                     n.remove_reason.c_str());
        continue;
      }
      const auto& r = n.record;
      std::fprintf(
          f,
          "%zu K=%d id=%.8s hwnd=%s pid=%u vis=%d en=%d min=%d rank=%d "
          "role=%d mod=%d surf=%d sess=%s owner=%s root=%s\n",
          i, (int)n.kind, n.window_id.c_str(), r.hwnd.c_str(), r.pid,
          (int)r.visible, (int)r.enabled, (int)r.minimized, r.z_order_rank,
          (int)r.role, (int)r.modality, (int)r.surface_kind,
          r.app_session_id.c_str(), r.owner_hwnd.value_or("-").c_str(),
          r.root_owner_hwnd.value_or("-").c_str());
    }
    std::fputs("---- final state ----\n", f);
    for (const auto& r : registry_.all()) {
      std::fprintf(
          f,
          "FINAL hwnd=%s pid=%u vis=%d en=%d rank=%d role=%d mod=%d "
          "sess=%s owner=%s root=%s active=%d\n",
          r.hwnd.c_str(), r.pid, (int)r.visible, (int)r.enabled,
          r.z_order_rank, (int)r.role, (int)r.modality,
          r.app_session_id.c_str(), r.owner_hwnd.value_or("-").c_str(),
          r.root_owner_hwnd.value_or("-").c_str(), (int)r.is_active);
    }
    std::fclose(f);
  }

  void TearDown() override {
    if (::testing::Test::HasFatalFailure() ||
        ::testing::Test::HasNonfatalFailure())
      DumpFailDiagnostics();
    for (HWND h : created_) {
      if (h && IsWindow(h)) DestroyWindow(h);
    }
    created_.clear();
    Pump();
    if (source_.running()) source_.stop();
  }

  HWND CreateTopLevel(const std::wstring& title, DWORD extra_style,
                      HWND owner, int x, int y, int w, int h) {
    // EXPECT (not ASSERT) — ASSERT_* macros expand to a bare return and
    // cannot appear in a non-void helper.
    HWND hw = CreateWindowExW(
        0, class_name_.c_str(), title.c_str(),
        WS_OVERLAPPEDWINDOW | extra_style, x, y, w, h, owner, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    EXPECT_NE(hw, nullptr);
    created_.push_back(hw);
    return hw;
  }

  void StartSource() {
    ASSERT_TRUE(source_.start(sink_));
    ASSERT_TRUE(WaitUntil([&] { return source_.ready(); }, 5000));
  }

  // Wait for the real Win32 visibility of `h`. In an interactive session
  // this completes creation (the window's show finishes as this thread
  // pumps); in a headless session it can never complete, so it is a
  // no-op there (the window stays unshown by OS constraint).
  void AwaitVisible(HWND h, int timeout_ms = 15000) {
    if (!visible_ctx_) return;
    ASSERT_TRUE(WaitUntil([&] { return IsWindowVisible(h); }, timeout_ms))
        << "window never became visible";
  }

  // Wait until the registry record for `h` reports the given visibility
  // (event- or scan-driven) AND, when `wait_z` is set, a valid z-order
  // rank. In a headless session the window is never shown, so the
  // expected visible value is false and the rank stays -1.
  void AwaitRegistryState(HWND h, bool expect_visible, bool wait_z,
                          int timeout_ms = 15000) {
    const std::string key = win32::HwndKey(h);
    ASSERT_TRUE(WaitUntil([&] {
      auto r = registry_.findByHwnd(key);
      if (!r || r->visible != expect_visible) return false;
      return !wait_z || r->z_order_rank >= 0;
    }, timeout_ms))
        << "registry never reached the expected state for " << key;
  }

  core::WindowRecord AwaitTracked(HWND h, int timeout_ms = 15000) {
    const std::string key = win32::HwndKey(h);
    bool ok = WaitUntil([&] {
      return registry_.findByHwnd(key).has_value();
    }, timeout_ms);
    if (!ok) ADD_FAILURE() << "window " << key << " was never tracked";
    auto rec = registry_.findByHwnd(key);
    if (!rec) return core::WindowRecord{};  // failure already recorded
    return *rec;
  }
};

// A8 (hermetic #1): announce with UUID identity + exact fields.
TEST_F(Win32WindowsRegistryTest, AnnouncesOwnTopLevelWithUuidIdentityAndGeometry) {
  // A8 (hermetic #1): announce with UUID identity + exact fields.
  StartSource();
  const std::string title =
      "RWH-Test-Main-" +
      std::to_string(static_cast<unsigned long>(GetCurrentProcessId()));
  const std::wstring wtitle(title.begin(), title.end());  // ASCII
  HWND main = CreateTopLevel(wtitle, WS_VISIBLE, nullptr, 100, 100, 400, 300);
  AwaitTracked(main);
  AwaitVisible(main);
  AwaitRegistryState(main, visible_ctx_ /*visible*/,
                     visible_ctx_ /*wait_z*/);
  const core::WindowRecord rec = *registry_.findByHwnd(win32::HwndKey(main));
  EXPECT_TRUE(IsUuid(rec.window_id));
  EXPECT_EQ(rec.pid, static_cast<uint32_t>(GetCurrentProcessId()));
  EXPECT_EQ(rec.tid, static_cast<uint32_t>(GetCurrentThreadId()));
  EXPECT_EQ(rec.title, title);
  const std::string class_ascii(class_name_.begin(), class_name_.end());
  EXPECT_EQ(rec.window_class, class_ascii);
  // Streamed geometry (HI-BOX-DELIVERED-FRAME-GEOMETRY, #6/#7): the
  // WINDOW rect — the WGC CreateForWindow capture region — NOT the
  // client rect. Same process => same DPI context as the adapter
  // thread.
  RECT wr{};
  ASSERT_TRUE(GetWindowRect(main, &wr));
  EXPECT_EQ(rec.x, wr.left);
  EXPECT_EQ(rec.y, wr.top);
  EXPECT_EQ(rec.width_px, static_cast<uint32_t>(wr.right - wr.left));
  EXPECT_EQ(rec.height_px, static_cast<uint32_t>(wr.bottom - wr.top));
  EXPECT_GE(rec.dpi_scale_percent, 25u);
  EXPECT_LE(rec.dpi_scale_percent, 400u);
  EXPECT_EQ(rec.visible, visible_ctx_);
  EXPECT_TRUE(rec.enabled);
  EXPECT_FALSE(rec.minimized);
  EXPECT_FALSE(rec.maximized);
  if (visible_ctx_) {
    EXPECT_GE(rec.z_order_rank, 0);
  } else {
    // Headless session: the window is never shown, so the adapter's
    // true z-order observation is "not visible" (-1).
    EXPECT_EQ(rec.z_order_rank, -1);
  }
  EXPECT_EQ(rec.surface_kind, core::WindowSurfaceKind::IndependentTopLevel);
}

// HI-BOX-DELIVERED-FRAME-GEOMETRY (#6, the regression test that would
// have caught the clipping): the registry record's geometry IS the WGC
// CreateForWindow capture region — the WINDOW rect, NOT the client
// rect. The WGC item captures the FULL window (title bar + borders),
// and the capture frame pool is sized from the record; a client-rect
// record makes the pool SMALLER than the capture region, so WGC clamps
// every delivered surface to the pool max anchored at the window
// top-left — the frame is the window's top-left region with the client
// right/bottom sliced off (live: window 466x438, client 452x401, the
// delivered frame missing ~14px right + ~37px bottom). Pre-fix the
// record carried GetClientRect, which is NOT the capture region for a
// caption window — this test asserts the record IS the window rect.
TEST_F(Win32WindowsRegistryTest, RecordGeometryIsTheWgcCaptureRegion) {
  StartSource();
  // A caption window (WS_OVERLAPPEDWINDOW): client rect < window rect.
  HWND w = CreateTopLevel(L"RWH-Test-CaptureRegion", WS_VISIBLE, nullptr,
                          120, 120, 466, 438);
  const core::WindowRecord rec = AwaitTracked(w);
  // The capture region (WGC CreateForWindow) is the WINDOW rect.
  RECT wr{};
  ASSERT_TRUE(GetWindowRect(w, &wr));
  const uint32_t win_w = static_cast<uint32_t>(wr.right - wr.left);
  const uint32_t win_h = static_cast<uint32_t>(wr.bottom - wr.top);
  // Sanity: a caption window's client rect is strictly smaller than its
  // window rect (otherwise this proves nothing about the crop).
  RECT cr{};
  ASSERT_TRUE(GetClientRect(w, &cr));
  const uint32_t cli_w = static_cast<uint32_t>(cr.right - cr.left);
  const uint32_t cli_h = static_cast<uint32_t>(cr.bottom - cr.top);
  ASSERT_LT(cli_w, win_w);
  ASSERT_LT(cli_h, win_h);
  // The record geometry IS the window rect (the capture region) — the
  // pool sized from it covers the full-window capture (no clamp crop).
  EXPECT_EQ(rec.x, wr.left);
  EXPECT_EQ(rec.y, wr.top);
  EXPECT_EQ(rec.width_px, win_w);
  EXPECT_EQ(rec.height_px, win_h);
}

// HI-BOX-SCANNER-WEDGE-PHASE4 (H-FOUND): wedge-class regression — a window
// whose OWNER thread is alive but NOT pumping must NOT dead-stop the
// window-source hook thread. The hook path's title read is now ONE bounded
// SendMessageTimeoutW(WM_GETTEXT) (SMTO_ABORTIFHUNG, 250 ms): against a
// non-pumping owner it times out and falls back to an EMPTY title, and the
// scan COMPLETES (the reconciliation cadence keeps delivering). Pre-fix the
// unbounded GetWindowText* title read blocked the hook thread here forever —
// the 2026-12-10 live wedge (capture.scanner_liveness heartbeat froze, zero
// window events for 12.5+ min while media/signaling stayed healthy).
//
// Boundedness proof: the Sink records a "SCAN n=.." line only AFTER a full
// enumeration (every per-window title read, including this window's) returns.
// We wait for the scan count to keep advancing after the non-pumping window
// exists. With the old unbounded read this wait times out — the hook thread
// is stuck inside the first scan that enumerates the window, so no further
// SCAN line is ever produced.
TEST_F(Win32WindowsRegistryTest, TitleReadOfNonPumpingOwnerWindowIsBounded) {
  StartSource();
  auto scanCount = [&] {
    size_t c = 0;
    for (const auto& line : sink_.rawEvents())
      if (line.rfind("SCAN ", 0) == 0) ++c;
    return c;
  };
  // Wait for the initial scan to be delivered so `base` is a clean baseline.
  ASSERT_TRUE(WaitUntil([&] { return scanCount() >= 1; }, 5000));
  const size_t base = scanCount();

  // A window owned by a thread that NEVER pumps its message queue: created
  // on `owner`, then the owner blocks — the exact wedge scenario.
  std::atomic<bool> owner_ready{false};
  std::atomic<bool> owner_stop{false};
  std::thread owner([&] {
    HWND w = CreateWindowExW(0, class_name_.c_str(), L"RWH-Test-NonPumping",
                             WS_OVERLAPPEDWINDOW, 300, 300, 300, 200, nullptr,
                             nullptr, GetModuleHandleW(nullptr), nullptr);
    EXPECT_NE(w, nullptr);
    owner_ready = true;
    while (!owner_stop.load()) Sleep(50);  // alive, NOT pumping
    if (w && IsWindow(w)) DestroyWindow(w);  // same-thread destroy: safe
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE) > 0) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
  });
  // Guarantee owner-thread cleanup on EVERY exit path (incl. ASSERT below).
  struct OwnerGuard {
    std::thread* t;
    std::atomic<bool>* stop;
    ~OwnerGuard() {
      stop->store(true);
      if (t->joinable()) t->join();
    }
  } og{&owner, &owner_stop};

  ASSERT_TRUE(WaitUntil([&] { return owner_ready.load(); }, 5000));

  // The hook thread must keep scanning despite the non-pumping window: each
  // new SCAN line means a full enumeration (incl. the bounded title read of
  // the non-pumping window) COMPLETED. EXPECT (not ASSERT) so the owner is
  // always joined before the test returns.
  EXPECT_TRUE(WaitUntil([&] { return scanCount() >= base + 2; }, 8000))
      << "hook thread stopped scanning after a non-pumping-owner window "
         "appeared — its title read is NOT bounded (wedge regression)";
}

// A8 (hermetic #2): session anchor + owned dialog: owner link, role,
// WindowModal, session correlation, z-order relation.
TEST_F(Win32WindowsRegistryTest, OwnedDialogCorrelatesWithSessionOwnerAndModality) {
  StartSource();
  const uint32_t pid = static_cast<uint32_t>(GetCurrentProcessId());
  registry_.registerSession("sess-int", pid, {pid});
  HWND main = CreateTopLevel(L"RWH-Test-Parent", WS_VISIBLE, nullptr,
                             100, 100, 400, 300);
  AwaitTracked(main);
  AwaitVisible(main);
  HWND dialog = CreateTopLevel(L"RWH-Test-Dialog", WS_POPUP | WS_VISIBLE,
                               main, 200, 200, 300, 200);
  AwaitTracked(dialog);
  AwaitVisible(dialog);
  AwaitRegistryState(main, visible_ctx_, visible_ctx_);
  AwaitRegistryState(dialog, visible_ctx_, visible_ctx_);
  const core::WindowRecord parent =
      *registry_.findByHwnd(win32::HwndKey(main));
  EXPECT_EQ(parent.app_session_id, "sess-int");
  EXPECT_EQ(parent.role, core::WindowRole::Main);

  const core::WindowRecord drec =
      *registry_.findByHwnd(win32::HwndKey(dialog));
  EXPECT_EQ(drec.app_session_id, "sess-int");
  EXPECT_EQ(drec.role, core::WindowRole::Dialog);
  ASSERT_TRUE(drec.owner_window_id.has_value());
  EXPECT_EQ(*drec.owner_window_id, parent.window_id);
  EXPECT_EQ(drec.modality, core::WindowModality::WindowModal);
  EXPECT_EQ(drec.surface_kind, core::WindowSurfaceKind::IndependentTopLevel);
  if (visible_ctx_) {
    // Wait for the z-order to settle: the parent's stored rank is only
    // re-evaluated once a REORDER event or the reconciliation scan
    // observes the dialog sitting above it (each record caches the rank
    // computed when its own CREATE was processed). The dialog is created
    // directly above the parent, so dialog rank < parent rank.
    ASSERT_TRUE(WaitUntil([&] {
      auto d = registry_.findByHwnd(win32::HwndKey(dialog));
      auto p = registry_.findByHwnd(win32::HwndKey(main));
      return d && p && d->z_order_rank >= 0 &&
             p->z_order_rank > d->z_order_rank;
    }));
    const auto d_now = registry_.findByHwnd(win32::HwndKey(dialog));
    const auto p_now = registry_.findByHwnd(win32::HwndKey(main));
    ASSERT_TRUE(d_now.has_value() && p_now.has_value());
    EXPECT_LT(d_now->z_order_rank, p_now->z_order_rank);
  }
}

// A8 (hermetic #3): owner enable/disable drives app-modal inference
// end to end (real EnableWindow -> real STATECHANGE -> registry).
TEST_F(Win32WindowsRegistryTest, DisablingOwnerTransitionsDialogToAppModal) {
  StartSource();
  const uint32_t pid = static_cast<uint32_t>(GetCurrentProcessId());
  registry_.registerSession("sess-int", pid, {pid});
  HWND main = CreateTopLevel(L"RWH-Test-Parent", WS_VISIBLE, nullptr,
                             100, 100, 400, 300);
  AwaitTracked(main);
  AwaitVisible(main);
  HWND dialog = CreateTopLevel(L"RWH-Test-Dialog", WS_POPUP | WS_VISIBLE,
                               main, 200, 200, 300, 200);
  AwaitTracked(dialog);
  AwaitVisible(dialog);
  const auto drec0 = registry_.findByHwnd(win32::HwndKey(dialog));
  ASSERT_TRUE(drec0.has_value());
  ASSERT_EQ(drec0->modality, core::WindowModality::WindowModal);

  // EnableWindow(FALSE): the return value is context-dependent and has
  // been observed FALSE in BOTH verified contexts (headless runner
  // session 0, diag probe 2026-11-27; and the interactive user session,
  // 2026-11-27 schtasks run) while the state change is still APPLIED in
  // both — so the modality transition below (real STATECHANGE / scan
  // update observed by the registry) is the evidence, not the API
  // return value.
  (void)EnableWindow(main, FALSE);
  ASSERT_TRUE(WaitUntil([&] {
    auto r = registry_.findByHwnd(win32::HwndKey(dialog));
    return r && r->modality == core::WindowModality::AppModal;
  }));

  (void)EnableWindow(main, TRUE);  // return value not asserted (see above)
  ASSERT_TRUE(WaitUntil([&] {
    auto r = registry_.findByHwnd(win32::HwndKey(dialog));
    return r && r->modality == core::WindowModality::WindowModal;
  }));
}

// A8 (hermetic #4): destroy -> Remove for the dialog only.
TEST_F(Win32WindowsRegistryTest, DestroyingDialogRemovesOnlyTheDialog) {
  StartSource();
  const uint32_t pid = static_cast<uint32_t>(GetCurrentProcessId());
  registry_.registerSession("sess-int", pid, {pid});
  HWND main = CreateTopLevel(L"RWH-Test-Parent", WS_VISIBLE, nullptr,
                             100, 100, 400, 300);
  AwaitTracked(main);
  AwaitVisible(main);
  HWND dialog = CreateTopLevel(L"RWH-Test-Dialog", WS_POPUP | WS_VISIBLE,
                               main, 200, 200, 300, 200);
  AwaitTracked(dialog);
  AwaitVisible(dialog);
  const core::WindowRecord parent =
      *registry_.findByHwnd(win32::HwndKey(main));
  const core::WindowRecord drec =
      *registry_.findByHwnd(win32::HwndKey(dialog));

  ASSERT_TRUE(DestroyWindow(dialog));
  ASSERT_TRUE(WaitUntil(
      [&] { return !registry_.findByHwnd(win32::HwndKey(dialog)); }));
  // Parent survives, untouched.
  const auto parent_after = registry_.findByHwnd(win32::HwndKey(main));
  ASSERT_TRUE(parent_after.has_value());
  EXPECT_EQ(parent_after->window_id, parent.window_id);
  EXPECT_EQ(parent_after->visible, visible_ctx_);
  EXPECT_EQ(parent_after->role, core::WindowRole::Main);
  // The Remove was for the dialog, with the explicit-destroy reason.
  EXPECT_TRUE(sink_.removed(drec.window_id));
  EXPECT_FALSE(sink_.removed(parent.window_id));
}

// A8 (hermetic #5): reconciliation — a window created BEFORE the hook
// exists is recovered by the initial scan (missed-CREATE); repeated
// scans are idempotent (no duplicate announce).
TEST_F(Win32WindowsRegistryTest, InitialScanRecoversWindowCreatedBeforeHook) {
  HWND late = CreateTopLevel(L"RWH-Test-PreHook", WS_VISIBLE, nullptr,
                             50, 50, 250, 150);
  // No source yet: nothing can have observed this window.
  EXPECT_FALSE(registry_.findByHwnd(win32::HwndKey(late)).has_value());

  StartSource();  // the initial scan must announce the missed window
  const core::WindowRecord rec = AwaitTracked(late);
  EXPECT_TRUE(IsUuid(rec.window_id));
  EXPECT_EQ(rec.title, "RWH-Test-PreHook");

  // Let several periodic scans run: no duplicate announces.
  Pump();
  Sleep(1600);  // > 3 scan intervals (500 ms)
  EXPECT_EQ(sink_.announcesFor(rec.window_id), 1u);
}

// A8 (hermetic #6): real title change (+ minimize/restore when the
// session can show windows).
TEST_F(Win32WindowsRegistryTest, TitleChangeAndMinimizeRestoreUpdateRecord) {
  StartSource();
  HWND main = CreateTopLevel(L"RWH-Test-Rename", WS_VISIBLE, nullptr,
                             100, 100, 400, 300);
  AwaitTracked(main);
  AwaitVisible(main);

  EXPECT_TRUE(SetWindowTextW(main, L"RWH-Test-Renamed"));
  ASSERT_TRUE(WaitUntil([&] {
    auto r = registry_.findByHwnd(win32::HwndKey(main));
    return r && r->title == "RWH-Test-Renamed";
  }));

  if (!visible_ctx_) {
    // Headless session: minimize/restore never register for an
    // unshown window (OS constraint) — NOT RUN there. The title change
    // above is the state-transition evidence for this context.
    return;
  }

  EXPECT_TRUE(ShowWindow(main, SW_MINIMIZE));
  ASSERT_TRUE(WaitUntil([&] {
    auto r = registry_.findByHwnd(win32::HwndKey(main));
    return r && r->minimized;
  }));

  EXPECT_TRUE(ShowWindow(main, SW_RESTORE));
  ASSERT_TRUE(WaitUntil([&] {
    auto r = registry_.findByHwnd(win32::HwndKey(main));
    return r && !r->minimized;
  }));
}

// RW-H-020 (FR-04 host): a PROGRAMMATIC resize — SetWindowPos on the
// test process's OWN window (hermetic; no user windows are ever
// touched) — is picked up by the adapter's EXISTING geometry-change
// detection and the registry record carries the new size. This is the
// detection path the production resize_request handler (core/
// resize_service.hpp) relies on: the SetWindowPos the host issues
// fires EVENT_OBJECT_LOCATIONCHANGE (the low-latency hook path), with
// the reconciliation scan as backstop (500 ms here, 2 s in
// production); the registry then re-announces the new geometry to the
// paired clients (the portable emission path is covered by
// resize_service_test). SIZE ONLY: the resize uses the same SWP_NOMOVE
// contract the production adapter uses, so the window's position is
// unchanged.
TEST_F(Win32WindowsRegistryTest, ProgrammaticResizeUpdatesRegistryGeometry) {
  StartSource();
  HWND w = CreateTopLevel(L"RWH-Test-Resize", WS_VISIBLE, nullptr,
                          100, 100, 300, 200);
  const core::WindowRecord base = AwaitTracked(w);
  const std::string key = win32::HwndKey(w);

  // A clearly different size, SIZE ONLY (SWP_NOMOVE | SWP_NOZORDER |
  // SWP_NOACTIVATE — the production adapter's exact contract).
  const int new_w = 520;
  const int new_h = 340;
  const size_t ev_mark = sink_.rawEvents().size();
  ASSERT_TRUE(SetWindowPos(w, nullptr, 0, 0, new_w, new_h,
                           SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));

  // The registry must pick up the new geometry (bounded; the hook is
  // the low-latency path, the 500 ms scan is the backstop). The
  // registry stores the WINDOW rect (the WGC capture region —
  // HI-BOX-DELIVERED-FRAME-GEOMETRY) — compute the expected value the
  // same way the adapter does (GetWindowRect).
  RECT wr{};
  ASSERT_TRUE(GetWindowRect(w, &wr));
  const uint32_t exp_w = static_cast<uint32_t>(wr.right - wr.left);
  const uint32_t exp_h = static_cast<uint32_t>(wr.bottom - wr.top);
  ASSERT_TRUE(WaitUntil([&] {
    auto r = registry_.findByHwnd(key);
    return r && r->width_px == exp_w && r->height_px == exp_h;
  }, 3000))
      << "the registry never picked up the programmatic resize";

  const auto r = registry_.findByHwnd(key).value();
  EXPECT_EQ(r.width_px, exp_w);
  EXPECT_EQ(r.height_px, exp_h);
  // SWP_NOMOVE: the position is unchanged.
  EXPECT_EQ(r.x, base.x);
  EXPECT_EQ(r.y, base.y);

  // Diagnostic only (no assertion — both detectors are legitimate):
  // which detector delivered the new geometry in THIS session
  // context. The LOCATIONCHANGE hook (kind=5) is the low-latency
  // path; the reconciliation scan is the backstop.
  bool via_hook = false;
  const auto raw = sink_.rawEvents();
  for (size_t i = ev_mark; i < raw.size(); ++i) {
    if (raw[i].find("kind=5") != std::string::npos &&
        raw[i].find("hwnd=" + key) != std::string::npos) {
      via_hook = true;
      break;
    }
  }
  GTEST_LOG_(INFO) << "programmatic resize detected via LOCATIONCHANGE "
                      "hook: "
                   << (via_hook ? "yes (low-latency path)"
                                : "no (reconciliation scan backstop)");
}

// HI-BOX-WINDOW-REGISTRY-CORROBORATED-REMOVE: the liveness probe
// seam. IsWindowKeyAlive decodes the registry's opaque hwnd token
// (the HwndKey format) and returns IsWindow — the second opinion the
// registry consults BEFORE removing a window a scan missed (the
// production bug: the host's EnumWindows scan provably misses live
// AFH/XAML-hosted top-levels; docs/STATUS.md). Malformed/NULL tokens
// never yield a wild handle (false = cannot corroborate; the removal
// proceeds as before the fix). Hermetic: this test's own window,
// destroyed immediately (the file-header hermeticity rule). NOT RUN
// on macOS (Win32 target; AGENTS.md).
TEST(IsWindowKeyAliveTest, MalformedTokensAndRealWindowLiveness) {
  // Malformed / empty / NULL tokens -> false, never a wild handle.
  EXPECT_FALSE(win32::IsWindowKeyAlive(""));
  EXPECT_FALSE(win32::IsWindowKeyAlive("0x"));
  EXPECT_FALSE(win32::IsWindowKeyAlive("nothex"));
  EXPECT_FALSE(win32::IsWindowKeyAlive("0xZZ"));
  EXPECT_FALSE(win32::IsWindowKeyAlive("1A2B"));
  EXPECT_FALSE(win32::IsWindowKeyAlive("0x1A2Bjunk"));
  EXPECT_FALSE(win32::IsWindowKeyAlive("0x0"));

  // A real live window: true (the token round-trips through
  // HwndKey -> IsWindowKeyAlive -> IsWindow).
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = [](HWND h, UINT msg, WPARAM w, LPARAM l) -> LRESULT {
    return DefWindowProcW(h, msg, w, l);
  };
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"RWHIsWindowKeyAliveProbe";
  RegisterClassExW(&wc);
  HWND h = CreateWindowExW(0, L"RWHIsWindowKeyAliveProbe", L"alive",
                           WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr,
                           nullptr, GetModuleHandleW(nullptr), nullptr);
  ASSERT_NE(h, nullptr);
  const std::string key = win32::HwndKey(h);
  EXPECT_TRUE(win32::IsWindowKeyAlive(key));

  DestroyWindow(h);
  Pump();  // let the destruction settle
  // After destruction the handle is no longer a window -> false.
  EXPECT_FALSE(win32::IsWindowKeyAlive(key));
}

// HI-BOX-WGC-CLOAK-FIX (H-WINDOWS): the DWM cloak-state query + the
// un-cloak adapter. Hermetic: the test's OWN window, destroyed
// immediately (the file-header hermeticity rule); no user windows are
// ever touched. NOT RUN on macOS (Win32 target; AGENTS.md).
TEST(UncloakTest, MalformedTokensAndOwnWindowCompositedState) {
  win32::Win32WindowControl ctl;

  // Malformed / empty tokens -> InvalidToken: the parse fails BEFORE
  // any Win32 call (never a wild handle — the file's scoping rule).
  EXPECT_EQ(ctl.uncloak(""), win32::UncloakOutcome::InvalidToken);
  EXPECT_EQ(ctl.uncloak("nothex"), win32::UncloakOutcome::InvalidToken);
  EXPECT_EQ(ctl.uncloak("0xZZ"), win32::UncloakOutcome::InvalidToken);
  EXPECT_EQ(ctl.uncloak("0x0"), win32::UncloakOutcome::InvalidToken);

  // The cloak query on a NULL handle: false (unknown = not cloaked).
  EXPECT_FALSE(win32::DwmWindowIsCloaked(nullptr));

  // A plain window of the TEST process: DWM never cloaks it —
  // uncloak is a no-op (AlreadyComposited: no Win32 state change, no
  // foreground steal; safe in ANY session context). In session 0 the
  // DWM query may fail (unknown) — which is ALSO "not cloaked" (the
  // pre-fix semantics), so the assertions hold in both contexts.
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = [](HWND h, UINT msg, WPARAM w, LPARAM l) -> LRESULT {
    return DefWindowProcW(h, msg, w, l);
  };
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"RWHUncloakProbe";
  RegisterClassExW(&wc);
  HWND h = CreateWindowExW(0, L"RWHUncloakProbe", L"uncloak",
                           WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr,
                           nullptr, GetModuleHandleW(nullptr), nullptr);
  ASSERT_NE(h, nullptr);
  EXPECT_FALSE(win32::DwmWindowIsCloaked(h));
  EXPECT_EQ(ctl.uncloak(win32::HwndKey(h)),
            win32::UncloakOutcome::AlreadyComposited);

  DestroyWindow(h);
  Pump();  // let the destruction settle
}

}  // namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
