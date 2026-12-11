#include "Win32WindowSource.hpp"

#ifndef _WIN32
#error "Win32WindowSource is a Windows-only adapter (rwh_win32_windows)"
#endif

// Portable core headers must precede the Win32 environment include so
// their guards protect them from win*.h macro collisions
// (Win32Env.hpp list). Win32WindowSource.hpp already includes the
// core header; keep that order stable.
#include "core/stream_geometry.hpp"
#include "app/Win32Env.hpp"
// HI-BOX-WGC-CLOAK-FIX: the DWM cloak-state query (a Win32 header —
// after Win32Env per the include-order rule above).
#include "win32/windows/Win32DwmCloak.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace remotewindows::win32 {
namespace {

using core::NativeWindowInfo;
using core::WinEventKind;
using core::WindowEvent;

std::string HwndKeyImpl(HWND hwnd) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "0x%llX",
                static_cast<unsigned long long>(
                    reinterpret_cast<ULONG_PTR>(hwnd)));
  return std::string(buf);
}

// Decodes the registry's opaque handle token ("0x1A2B" — the format
// HwndKeyImpl above emits) back to an HWND. Returns nullptr for
// malformed tokens (including the empty string) — never a wild
// handle. (Same parser as win32/input/Win32SendInput.cpp's and
// win32/windows/Win32WindowControl.cpp's; each Win32 target keeps a
// local copy so no cross-target dependency is introduced — the token
// format is an implementation detail of HwndKeyImpl.)
HWND HwndFromKey(const std::string& hwnd_key) {
  if (hwnd_key.size() < 3 || hwnd_key[0] != '0' ||
      (hwnd_key[1] != 'x' && hwnd_key[1] != 'X'))
    return nullptr;
  char* end = nullptr;
  const unsigned long long value =
      std::strtoull(hwnd_key.c_str() + 2, &end, 16);
  if (end == hwnd_key.c_str() + 2 || *end != '\0') return nullptr;
  return reinterpret_cast<HWND>(static_cast<ULONG_PTR>(value));
}

// Bounded cross-thread title read — HI-BOX-SCANNER-WEDGE-PHASE4 (H-FOUND).
//
// GetWindowTextLengthW/GetWindowTextW were the ONLY message-SENDING window
// APIs on the hook-thread path: for a cross-thread window they send
// WM_GETTEXTLENGTH/WM_GETTEXT to the OWNING thread, and a window whose owner
// is alive-but-not-pumping (or dying — the launch-burst transient helpers)
// blocks them indefinitely. That block dead-stopped the window-source hook
// thread (the 2026-12-10 wedge: the capture.scanner_liveness heartbeat froze
// 09:55:22Z and zero window events followed for 12.5+ min while the media and
// signaling threads stayed healthy). This replaces BOTH with ONE bounded
// SendMessageTimeoutW(WM_GETTEXT) send: SMTO_ABORTIFHUNG skips a window the
// system already flags not-responding, and the 250 ms cap bounds every read.
// A timed-out title is EMPTY — a display-only degradation the registry and the
// ~2 s reconciliation scan converge on the next cycle (window notifications
// are level-triggered), so a hung owner degrades one title instead of killing
// the scanner.
//
// SEMANTICS THAT MADE THE PHASE-3 ATTEMPT TRUNCATE THE TITLE TO 1 CHAR
// (probe-verified in-process 2026-12-10, C:\rwh\diag\probe-title-read.cpp —
// do NOT regress): SendMessageTimeoutW's RETURN VALUE IS A SUCCESS FLAG
// (1 = sent & processed, 0 = timed-out/failed) — NOT the message result. The
// actual result (for WM_GETTEXT: the number of characters copied) is written
// to *lpdwResult. Phase-3 read the RETURN value as the result, so
// WM_GETTEXTLENGTH "returned 1" -> length=1 -> WM_GETTEXT(wParam=2) copied
// 1 char -> the announced title truncated to "R" (PC test #459). This version
// reads *lpdwResult.
//
// WM_GETTEXT buffer protocol: wParam is the buffer capacity in characters; the
// window copies at most that many and reports the count copied via
// *lpdwResult. A buffer of max_chars + 2 wchars with wParam = max_chars + 1 is
// safe under either reading of wParam (with or without the null slot), and the
// final clamp guards the resize.
//
// Threading: ReadWindowText is called ONLY from MakeFullInfo/HandleEvent — both
// run exclusively on the hook thread — so the once-per-hwnd timeout set needs
// no lock (single-threaded access).
constexpr DWORD kTitleReadTimeoutMs = 250;
std::wstring ReadWindowText(HWND hwnd, size_t max_chars) {
  if (max_chars == 0) return std::wstring();
  std::wstring out(max_chars + 2, L'\0');  // text + null + 1 wchar margin
  DWORD_PTR copied_result = 0;
  const DWORD_PTR ok = SendMessageTimeoutW(
      hwnd, WM_GETTEXT, static_cast<WPARAM>(max_chars + 1),
      reinterpret_cast<LPARAM>(out.data()), SMTO_ABORTIFHUNG,
      kTitleReadTimeoutMs, &copied_result);
  if (ok == 0) {
    // Timed out (owner not pumping / hung) or the send failed: graceful
    // EMPTY-title fallback. Reported ONCE per hwnd to stderr (bounded by the
    // number of distinct hung windows) so the next live E2E can tell "hung
    // window owner, title degraded" from "healthy scan".
    static std::set<HWND> timeout_logged;  // hook thread only (see above)
    if (timeout_logged.insert(hwnd).second) {
      std::fprintf(stderr, "[wsource] title_timeout hwnd=%s\n",
                   HwndKeyImpl(hwnd).c_str());
    }
    return std::wstring();
  }
  size_t copied = static_cast<size_t>(copied_result);  // the REAL result
  if (copied > max_chars + 1) copied = max_chars + 1;  // buffer-safety clamp
  out.resize(copied);
  return out;
}

std::wstring ReadWindowClass(HWND hwnd) {
  wchar_t buf[256];
  const int got = GetClassNameW(hwnd, buf, 256);
  if (got <= 0) return std::wstring();
  return std::wstring(buf, static_cast<size_t>(got));
}

std::string ToUtf8(const std::wstring& w) {
  if (w.empty()) return std::string();
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, w.data(),
                                        static_cast<int>(w.size()), nullptr, 0,
                                        nullptr, nullptr);
  if (bytes <= 0) return std::string();
  std::string out(static_cast<size_t>(bytes), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      out.data(), bytes, nullptr, nullptr);
  return out;
}

// Z-order rank: position in the top-to-bottom visible top-level
// enumeration (0 = frontmost). -1 when the window is not visible or
// not on the default desktop.
int32_t ZOrderRank(HWND hwnd) {
  if (!IsWindowVisible(hwnd)) return -1;
  struct Ctx {
    HWND target;
    int32_t rank;
  } ctx{hwnd, -1};
  EnumWindows(
      [](HWND h, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (h == c->target) return FALSE;  // stop; rank already correct
        if (IsWindowVisible(h)) ++c->rank;
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&ctx));
  return ctx.rank;
}

uint32_t DpiScalePercent(HWND hwnd) {
  const UINT dpi = GetDpiForWindow(hwnd);  // Win10+; runner is Win11
  if (dpi == 0) return 100;
  return static_cast<uint32_t>((static_cast<DWORD>(dpi) * 100u) / 96u);
}

bool IsTopLevelTrackable(HWND hwnd) {
  const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
  return (style & WS_CHILD) == 0;  // children live inside a parent surface
}

// All fields populated (used for CREATE events and reconciliation
// scans — the scan IS the initial full field set).
NativeWindowInfo MakeFullInfo(HWND hwnd) {
  NativeWindowInfo info;
  info.hwnd = HwndKeyImpl(hwnd);
  DWORD pid = 0;
  const DWORD tid = GetWindowThreadProcessId(hwnd, &pid);
  info.tid = static_cast<uint32_t>(tid);
  info.pid = static_cast<uint32_t>(pid);
  info.has_title = true;
  info.title = ToUtf8(ReadWindowText(hwnd, 511));
  info.has_class = true;
  info.window_class = ToUtf8(ReadWindowClass(hwnd));
  // Streamed geometry (HI-BOX-DELIVERED-FRAME-GEOMETRY, #6/#7): the
  // WINDOW rect — the WGC CreateForWindow capture region — NOT the
  // client rect. The window rect and the client rect are read together
  // (ONE window-state update): the record geometry (the announce) and
  // the capture region (WGC) must agree, or the frame pool clamp crops
  // the delivered frame (#6: a pool smaller than the capture region ->
  // WGC clamps every surface to the pool max anchored at the window
  // top-left, slicing the client right/bottom) and the input-mapping
  // origin is offset from the frame's top-left by the non-client delta
  // (#7: every click lands at the wrong remote point). The contract
  // seam (core/stream_geometry.hpp) selects the window rect from this
  // one window-state read. (`style` is read once — reused below for
  // is_popup_style.)
  const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
  RECT wr{};
  RECT cr{};
  const bool has_window_rect =
      GetWindowRect(hwnd, &wr) && wr.right > wr.left && wr.bottom > wr.top;
  core::WindowRects rects;
  rects.x = wr.left;
  rects.y = wr.top;
  rects.width_px = static_cast<uint32_t>(wr.right - wr.left);
  rects.height_px = static_cast<uint32_t>(wr.bottom - wr.top);
  if (GetClientRect(hwnd, &cr) && cr.right > cr.left && cr.bottom > cr.top) {
    POINT client_origin{cr.left, cr.top};
    if (ClientToScreen(hwnd, &client_origin)) {
      rects.client_x = client_origin.x;
      rects.client_y = client_origin.y;
      rects.client_width_px = static_cast<uint32_t>(cr.right - cr.left);
      rects.client_height_px = static_cast<uint32_t>(cr.bottom - cr.top);
    }
  }
  if (has_window_rect) {
    const core::StreamedGeometry sg = core::streamedGeometry(rects);
    info.has_geometry = true;
    info.x = sg.x;
    info.y = sg.y;
    info.width_px = sg.width_px;
    info.height_px = sg.height_px;
  }
  info.dpi_scale_percent = DpiScalePercent(hwnd);
  info.has_visibility = true;
  info.visible = IsWindowVisible(hwnd) != 0;
  // HI-BOX-WGC-CLOAK-FIX: the DWM cloak state rides EVERY sighting —
  // a cloaked window is IsWindowVisible=TRUE but NOT composited (WGC:
  // 0 frames; the arrived=0 defect). DwmGetWindowAttribute is a
  // non-blocking attribute read (it sends NO messages to the owner —
  // not the wedge class the bounded title read defends against); a
  // DWM hiccup reads false (unknown = the pre-fix semantics).
  info.has_cloaked = true;
  info.cloaked = DwmWindowIsCloaked(hwnd);
  info.has_state = true;
  info.enabled = IsWindowEnabled(hwnd) != 0;
  info.minimized = IsIconic(hwnd) != 0;
  info.maximized = IsZoomed(hwnd) != 0;
  info.has_z_order = true;
  info.z_order_rank = ZOrderRank(hwnd);
  info.has_active = true;
  info.active = hwnd == GetForegroundWindow();
  info.has_relationships = true;
  const HWND owner = GetWindow(hwnd, GW_OWNER);
  if (owner) info.owner_hwnd = HwndKeyImpl(owner);
  const HWND root = GetAncestor(hwnd, GA_ROOTOWNER);
  if (root && root != hwnd) {
    info.root_owner_hwnd = HwndKeyImpl(root);
    if (!info.owner_hwnd) info.owner_hwnd = HwndKeyImpl(root);
  }
  // WS_POPUP top-level without an owner frame (role-heuristic input;
  // an owned popup is NOT popup-style — it is a dialog of its owner).
  info.is_popup_style = ((style & WS_POPUP) != 0) && (owner == nullptr);
  return info;
}

NativeWindowInfo MakeHwndInfo(HWND hwnd) {
  NativeWindowInfo info;
  info.hwnd = HwndKeyImpl(hwnd);
  return info;
}

}  // namespace

std::string HwndKey(HWND hwnd) { return HwndKeyImpl(hwnd); }

bool IsWindowKeyAlive(const std::string& hwnd_key) {
  // HI-BOX-WINDOW-REGISTRY-CORROBORATED-REMOVE (contract:
  // Win32WindowSource.hpp + the core seam in window_registry.hpp):
  // IsWindow is a NON-BLOCKING handle validation — it sends no
  // messages and cannot wedge on a hung owner thread (the wedge class
  // ReadWindowText above already defends against). Malformed/NULL
  // tokens return false: the registry cannot corroborate, so the
  // scan-miss removal proceeds exactly as before the fix.
  HWND hwnd = HwndFromKey(hwnd_key);
  if (!hwnd) return false;
  return IsWindow(hwnd) != FALSE;
}

struct Win32WindowSource::Impl {
  Options opts;
  WindowSourceSink* sink = nullptr;
  std::thread thread;
  std::thread scan_thread;
  std::atomic<bool> running{false};
  std::atomic<bool> ready{false};
  std::atomic<bool> scan_stop{false};
  std::atomic<DWORD> thread_id{0};
  // HI-BOX-SCANNER-WEDGE-PHASE4: hook-thread per-message exception counters
  // (logged once-per-N to bound spam; window id / counter only — never window
  // contents). Accessed only on the hook thread, so no synchronization.
  uint64_t hook_exception_count_ = 0;
  uint64_t scan_exception_count_ = 0;

  static constexpr UINT kScanNowMsg = static_cast<UINT>(WM_APP + 0x10);
  static Impl* active;  // at most one instance per process

  explicit Impl(Options o) : opts(std::move(o)) {}
  ~Impl() {
    if (active == this) active = nullptr;
  }

  void HandleEvent(DWORD event, HWND hwnd) {
    if (!sink) return;
    WindowEvent ev;
    switch (event) {
      case EVENT_OBJECT_CREATE:
        ev = WindowEvent{WinEventKind::Create, MakeFullInfo(hwnd)};
        break;
      case EVENT_OBJECT_DESTROY:
        // The HWND must not be queried on destroy (it is being
        // destroyed); emit the key only.
        ev = WindowEvent{WinEventKind::Destroy, MakeHwndInfo(hwnd)};
        break;
      case EVENT_OBJECT_NAMECHANGE: {
        ev.kind = WinEventKind::NameChange;
        ev.info = MakeHwndInfo(hwnd);
        ev.info.has_title = true;
        ev.info.title = ToUtf8(ReadWindowText(hwnd, 511));
        break;
      }
      case EVENT_OBJECT_LOCATIONCHANGE: {
        ev.kind = WinEventKind::LocationChange;
        ev.info = MakeHwndInfo(hwnd);
        const NativeWindowInfo full = MakeFullInfo(hwnd);
        ev.info.has_geometry = full.has_geometry;
        ev.info.x = full.x;
        ev.info.y = full.y;
        ev.info.width_px = full.width_px;
        ev.info.height_px = full.height_px;
        // On this OS build minimize/restore shows up as a location
        // change, not a STATECHANGE — refresh the state too so the
        // registry's minimized/maximized flags track it (probe
        // 2026-11-27).
        ev.info.has_state = true;
        ev.info.enabled = full.enabled;
        ev.info.minimized = full.minimized;
        ev.info.maximized = full.maximized;
        break;
      }
      case EVENT_OBJECT_REORDER: {
        ev.kind = WinEventKind::LocationChange;
        ev.info = MakeHwndInfo(hwnd);
        const NativeWindowInfo full = MakeFullInfo(hwnd);
        ev.info.has_z_order = true;
        ev.info.z_order_rank = full.z_order_rank;
        // Same state-refresh rationale as LOCATIONCHANGE (the reorder
        // is part of the minimize/restore footprint on this build).
        ev.info.has_state = true;
        ev.info.enabled = full.enabled;
        ev.info.minimized = full.minimized;
        ev.info.maximized = full.maximized;
        break;
      }
      case EVENT_OBJECT_SHOW:
      case EVENT_OBJECT_HIDE: {
        ev.kind =
            (event == EVENT_OBJECT_SHOW) ? WinEventKind::Show
                                         : WinEventKind::Hide;
        ev.info = MakeHwndInfo(hwnd);
        ev.info.has_visibility = true;
        ev.info.visible = IsWindowVisible(hwnd) != 0;
        // HI-BOX-WGC-CLOAK-FIX: cloak rides the show/hide event too
        // (a non-blocking attribute read; the ~2 s reconciliation scan
        // is the convergence backstop).
        ev.info.has_cloaked = true;
        ev.info.cloaked = DwmWindowIsCloaked(hwnd);
        break;
      }
      case EVENT_OBJECT_FOCUS: {
        if (hwnd != GetForegroundWindow()) break;
        ev.kind = WinEventKind::FocusGained;
        ev.info = MakeHwndInfo(hwnd);
        break;
      }
      case EVENT_OBJECT_STATECHANGE: {
        // Minimize/restore by IsIconic; the same state change also
        // carries the enabled flag (which drives app-modal inference
        // in the registry) and maximized.
        ev.kind = IsIconic(hwnd) ? WinEventKind::Minimize : WinEventKind::Restore;
        ev.info = MakeHwndInfo(hwnd);
        ev.info.has_state = true;
        ev.info.enabled = IsWindowEnabled(hwnd) != 0;
        ev.info.minimized = IsIconic(hwnd) != 0;
        ev.info.maximized = IsZoomed(hwnd) != 0;
        break;
      }
      default:
        return;
    }
    sink->onWindowEvent(ev);
  }

  void RunScan() {
    if (!sink) return;
    sink->onScanStarted();
    std::vector<NativeWindowInfo> scan;
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
          if (!IsTopLevelTrackable(h)) return TRUE;
          auto* v = reinterpret_cast<std::vector<NativeWindowInfo>*>(lp);
          v->push_back(MakeFullInfo(h));
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&scan));
    sink->onScan(scan);
  }

  void Run() {
    running = true;
    // HI-BOX-SCANNER-WEDGE-PHASE4: reason the hook thread leaves its pump
    // loop — logged unconditionally at exit so a dead scanner is never
    // silent. Default covers SetWinEventHook failure.
    const char* exit_reason = "hook_failed";
    // One hook covers CREATE..NAMECHANGE (0x8000..0x800C): DESTROY,
    // SHOW, HIDE, REORDER, FOCUS, STATECHANGE, LOCATIONCHANGE and
    // NAMECHANGE all fall inside. WINEVENT_OUTOFCONTEXT delivers to
    // THIS thread's message queue — the pump below is the message
    // loop the hook requires.
    HWINEVENTHOOK hook = SetWinEventHook(
        EVENT_OBJECT_CREATE, EVENT_OBJECT_NAMECHANGE, nullptr,
        [](HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG, DWORD,
           DWORD) {
          Impl* self = active;
          if (!self || !hwnd || idObject != OBJID_WINDOW) return;
          // Never call window APIs on a destroying HWND.
          if (event != EVENT_OBJECT_DESTROY &&
              !IsTopLevelTrackable(hwnd)) {
            return;
          }
          // HI-BOX-SCANNER-WEDGE-PHASE4: a throwing event handler must NOT
          // kill the hook thread (the thread-DIED wedge reading). Swallow,
          // count and log (event id / counter only — never window contents);
          // the ~2 s reconciliation scan converges the missed state.
          try {
            self->HandleEvent(event, hwnd);
          } catch (...) {
            const uint64_t n = ++self->hook_exception_count_;
            if (n <= 20) {
              std::fprintf(stderr,
                           "[wsource] window_event_exception event=%lu n=%llu\n",
                           static_cast<unsigned long>(event),
                           static_cast<unsigned long long>(n));
            }
          }
        },
        0, 0, WINEVENT_OUTOFCONTEXT);
    if (hook) {
      ready = true;
      // The periodic reconciliation cadence lives on a dedicated
      // thread that posts kScanNowMsg here (a NULL-window SetTimer on
      // this thread never ticks on the runner's Win11 build — probe
      // 2026-11-27, see header).
      if (opts.initial_scan) {
        try {
          RunScan();
        } catch (...) {
          std::fprintf(stderr, "[wsource] initial_scan_exception\n");
        }
      }
      MSG msg;
      for (;;) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got == 0) {  // WM_QUIT — clean stop()
          exit_reason = "wm_quit";
          break;
        }
        if (got == -1) {  // GetMessageW error — the scanner died on its own
          exit_reason = "getmessage_error";
          break;
        }
        if (msg.message == kScanNowMsg) {
          // HI-BOX-SCANNER-WEDGE-PHASE4: one bad scan must NOT kill the
          // scanner; the next cadence (level-triggered reconcile) converges.
          try {
            RunScan();
          } catch (...) {
            const uint64_t n = ++scan_exception_count_;
            if (n <= 20) {
              std::fprintf(stderr, "[wsource] scan_exception n=%llu\n",
                           static_cast<unsigned long long>(n));
            }
          }
        } else {
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
        }
      }
      UnhookWinEvent(hook);
    }
    // HI-BOX-SCANNER-WEDGE-PHASE4: NEVER a silent exit (invariant: the hook
    // thread's work is bounded by construction and any death is logged).
    // "wm_quit" = clean stop(); anything else = the scanner died on its own —
    // visible in host.log so the next live E2E localizes it without guessing.
    std::fprintf(stderr, "[wsource] scanner_thread_exited reason=%s\n",
                 exit_reason);
    ready = false;
    running = false;
    if (active == this) active = nullptr;
  }

  // Dedicated cadence thread: every scan_interval_ms, ask the hook
  // thread to run a reconciliation scan. All scanning itself stays on
  // the hook thread (events and scans are serialized there).
  void RunScanCadence() {
    // Wait for the hook thread to register its id.
    for (int i = 0; i < 100 && thread_id.load() == 0 && !scan_stop.load();
         ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    while (!scan_stop.load()) {
      std::this_thread::sleep_for(
          std::chrono::milliseconds(opts.scan_interval_ms));
      if (scan_stop.load()) break;
      const DWORD tid = thread_id.load();
      if (tid != 0) PostThreadMessageW(tid, kScanNowMsg, 0, 0);
    }
  }
};

Win32WindowSource::Impl* Win32WindowSource::Impl::active = nullptr;

Win32WindowSource::Win32WindowSource(Options opts)
    : impl_(std::make_unique<Impl>(std::move(opts))) {}

Win32WindowSource::~Win32WindowSource() { stop(); }

bool Win32WindowSource::start(WindowSourceSink& sink) {
  if (impl_->running.load() || Win32WindowSource::Impl::active)
    return false;  // one per process
  Impl::active = impl_.get();
  impl_->sink = &sink;
  impl_->scan_stop = false;
  try {
    impl_->thread = std::thread([this] {
      impl_->thread_id = static_cast<DWORD>(GetCurrentThreadId());
      impl_->Run();
    });
    impl_->scan_thread = std::thread([this] { impl_->RunScanCadence(); });
  } catch (...) {
    impl_->scan_stop = true;
    if (impl_->scan_thread.joinable()) impl_->scan_thread.join();
    if (impl_->thread.joinable()) {
      const DWORD tid = impl_->thread_id.load();
      if (tid != 0) PostThreadMessageW(tid, WM_QUIT, 0, 0);
      impl_->thread.join();
    }
    if (Impl::active == impl_.get()) Impl::active = nullptr;
    impl_->sink = nullptr;
    return false;
  }
  return true;
}

void Win32WindowSource::stop() {
  // Stop the cadence thread first (it posts to the hook thread's
  // queue), then quit the hook thread.
  impl_->scan_stop = true;
  if (impl_->scan_thread.joinable()) impl_->scan_thread.join();
  if (!impl_->thread.joinable()) {
    if (Impl::active == impl_.get()) Impl::active = nullptr;
    return;
  }
  const DWORD tid = impl_->thread_id.load();
  if (tid != 0) PostThreadMessageW(tid, WM_QUIT, 0, 0);
  impl_->thread.join();
  impl_->sink = nullptr;
  if (Impl::active == impl_.get()) Impl::active = nullptr;
}

bool Win32WindowSource::running() const { return impl_->running; }

bool Win32WindowSource::ready() const { return impl_->ready; }

void Win32WindowSource::requestScan() {
  if (!impl_->running.load()) return;
  const DWORD tid = impl_->thread_id;
  if (tid != 0) PostThreadMessageW(tid, impl_->kScanNowMsg, 0, 0);
}

}  // namespace remotewindows::win32
