// RW-H-011 Stage 2 (H-MEDIA, plan FR-03): Windows.Graphics.Capture
// implementation of core::ICaptureSurfaceSource. WIN32 ONLY — see the
// header for the doc-check notes (2026-11-27) and the documented pixel
// path (bounded per-window D3D11 staging copy → tight CPU BGRA8).
//
// SDK 10.0.26100.0 / cppwinrt v2.0.250303.5 API notes (verified
// against the installed headers AND probe-verified on the runner OS
// build, 2026-11-27):
//   * Item creation: IGraphicsCaptureItemInterop::CreateForWindow
//     (HWND-based; interface uuid 3628E81B-3CAC-4C60-B7F4-
//     23CE0E0C3356, um/Windows.Graphics.Capture.Interop.h; obtained
//     via winrt::get_activation_factory<GraphicsCaptureItem,
//     IGraphicsCaptureItemInterop>). The DWM-window-id route
//     (DwmGetWindowAttribute + TryCreateFromWindowId) is DEAD on the
//     26100-era OS build: no DWM attribute in 1..64 — probed against
//     Progman, other composited windows, and own windows — returns a
//     nonzero window id (S_OK + 0), so TryCreateFromWindowId can only
//     get WindowId{0} and fails. CreateForWindow needs no DWM id at
//     all and was probe-verified end-to-end (item + frames).
//   * WGC device view: in SDK 26100 Windows::Graphics::DirectX::
//     Direct3D11::IDirect3DDevice is a projected IInspectable-based
//     type (NOVTABLE abi, Trim()), NOT a raw COM vtable — QI of the
//     D3D11 device by its GUID (A37624AB-8D5F-4650-9D3E-
//     9EAE3D9BC670) returns E_NOINTERFACE (probe-verified). The
//     documented route: QI IDXGIDevice, then the
//     CreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice*,
//     IInspectable**) factory (um/
//     Windows.Graphics.DirectX.Direct3D11.Interop.h) returns the
//     projected IInspectable; construct the projected type from the
//     ABI pointer via take_ownership_from_abi.
//   * Frame surface: Direct3D11CaptureFrame::Surface() (this SDK's
//     projection name; ABI get_Surface) →
//     Windows::Graphics::DirectX::Direct3D11::IDirect3DSurface — in
//     SDK 26100 a projected IInspectable-based interface exposing
//     Description() (Direct3DSurfaceDescription). The 26100 rework
//     REMOVED the raw COM IDirect3DSurface (GetBuffer) from the um
//     interop header; the actual D3D11 texture comes from
//     IDirect3DDxgiInterfaceAccess::GetInterface (uuid
//     A9B3D012-3DF2-4EE3-B8D1-8695F457D3C1, um/
//     windows.graphics.directx.direct3d11.interop.h) — the documented
//     WGC pixel path (probe-verified: 320x200 B8G8R8A8 frame read
//     back in the interactive session).
//   * Frame pool: Direct3D11CaptureFramePool::CreateFreeThreaded takes
//     Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice (the
//     projected type obtained via the factory above). There is NO
//     IsCreationDenied member in this SDK and NO session/item Closed
//     events in the projection — a vanished/occluded source is
//     detected via consecutive TryGetNextFrame()==nullptr (registry
//     destroy news is the primary teardown driver; this is the safety
//     net).
//   * Events: winrt::event_token + token overloads (attach =
//     FrameArrived(handler), detach = FrameArrived(token)); there is no
//     winrt::event_registration in this SDK's cppwinrt.
//   * Errors: winrt::hresult_error::code() (this cppwinrt has no
//     hresult_error::to_hresult member).
//   * SDK 26100 D3D11 rework (verified 2026-11-27 against the
//     installed um/d3d11.h): ID3D11DeviceContext::CopyResource (and
//     peers like UpdateSubresource) now return void and throw on
//     failure — HRESULT checks do NOT compile (C2440). The frame
//     handler catches, counts (copy_failures) and skips the frame.
//   * Consent: GraphicsCaptureAccess::RequestAccessAsync(Programmatic)
//     → IAsyncOperation<AppCapabilityAccessStatus>; polled via
//     IAsyncInfo::Status() with a bounded 2 s deadline (the OS prompt
//     is a USER ACTION — never a hang), then GetResults().
//   * Static-content frame request (HI-BOX-VIDEO-FIX, verified
//     2026-12-04): WGC is EVENT-DRIVEN — a window whose content does
//     not change produces ZERO frames (live run evidence: every
//     announced window measured 0.000000 fps; the client saw a
//     permanently blank video window). The public on-demand
//     frame-request API (RequestFrameAsync) DOES NOT EXIST on this
//     platform generation: verified absent in SDK 10.0.26100.0's
//     installed projection (winrt/impl/windows.graphics.capture.1.h,
//     winrt/impl/windows.graphics.capture.2.h, cppwinrt
//     winrt/windows.graphics.capture.h, um/
//     Windows.Graphics.Capture.Interop.h) AND absent from the live OS
//     (build 26300) WinRT class reflection. The verified mechanism to
//     make WGC emit a fresh composite for a STATIC window is a
//     periodic forced redraw of the captured window — run from a
//     DEDICATED cadence thread at the window's target frame rate
//     (session-0 quirk: SetTimer(NULL,...) on a WinRT hook thread
//     never ticks; a dedicated thread is required). Content-change
//     delivery is unaffected (FrameArrived still fires on change; the
//     cadence only adds frames when the window is static).
//     HI-BOX-NO-VIDEO-FIX-V4 (2026-12-07): the cadence flags were
//     RDW_UPDATENOW|RDW_ERASE — MISSING RDW_INVALIDATE, so the update
//     region stayed EMPTY and no WM_PAINT ever followed (47,003 ticks
//     -> 1 frame; probe-verified, see core/cadence_redraw.hpp). The
//     flags are now core::kCadenceRedrawFlags (RDW_INVALIDATE|
//     RDW_ALLCHILDREN, async — the owner paints on its message pump;
//     the cadence thread never blocks on the captured app).

#include "win32/capture/WgcCaptureSource.hpp"

// HI-BOX-NO-VIDEO-FIX-V4 (Fix 1): the cadence redraw-flag policy
// (portable + unit-testable; the call site static_asserts the
// constants against the SDK macros).
#include "core/cadence_redraw.hpp"
// FIX-UWP-ZERO-FRAME-WATCHDOG (H-MEDIA): the zero-frame watchdog
// decision (portable + fake-clock testable; this .cpp collects the raw
// facts — WGC counters + IsWindowVisible/IsIconic/DWMWA_CLOAKED — and
// executes the bounded two-stage escalation).
#include "core/zero_frame_watchdog.hpp"
// FIX-UWP-INITIAL-COMPOSITE-GRAB (H-MEDIA): the one-shot initial-
// composite grab decision (portable + fake-clock testable; this .cpp
// collects the raw facts — the WGC arrived counter + the surface-start
// stamp — and executes the one-shot PrintWindow composition grab).
#include "core/initial_composite_grab.hpp"

#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

// Win32 environment (pins Win10, undefs colliding SDK macros) BEFORE
// the SDK / WinRT headers.
#include "app/Win32Env.hpp"
// HI-BOX-WGC-CLOAK-FIX (H-MEDIA, additive log only): dwmapi for the
// start-line cloak state (after Win32Env per the include-order rule;
// dwmapi is already linked for this target — see the dxguid comment).
#include <dwmapi.h>

#include <d3d11.h>
// Raw COM interop header (SDK 26100): declares
// IDirect3DDxgiInterfaceAccess (uuid A9B3D012-3DF2-4EE3-B8D1-
// 8695F457D3C1) — the documented way to obtain the DXGI/D3D11
// interfaces from a WGC frame surface — and the
// CreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice*, IInspectable**)
// factory that yields the projected WGC device view (the 26100 rework
// removed the raw COM IDirect3DDevice/IDirect3DSurface interfaces;
// see the notes above).
#include <windows.graphics.directx.direct3d11.interop.h>
// HWND-based capture-item interop (SDK 26100):
// IGraphicsCaptureItemInterop (uuid 3628E81B-3CAC-4C60-B7F4-
// 23CE0E0C3356) — the working item-creation path on this OS build
// (the DWM window-id route is dead; see the notes above).
#include <windows.graphics.capture.interop.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>

namespace {

using winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame;
using winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool;
using winrt::Windows::Graphics::Capture::GraphicsCaptureAccess;
using winrt::Windows::Graphics::Capture::GraphicsCaptureAccessKind;
using winrt::Windows::Graphics::Capture::GraphicsCaptureItem;
using winrt::Windows::Graphics::Capture::GraphicsCaptureSession;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using winrt::Windows::Graphics::SizeInt32;
using winrt::Windows::Security::Authorization::AppCapabilityAccess::AppCapabilityAccessStatus;

// Consecutive null TryGetNextFrame results before the surface reports
// SourceClosed (creation denied or item gone; no IsCreationDenied /
// Closed events exist in this SDK's projection).
constexpr uint32_t kNullFrameThreshold = 30;
constexpr uint32_t kConsentPollMs = 50;
constexpr std::chrono::seconds kConsentDeadline{2};

// HI-BOX-CLOSE-SCAN-FREEZE-FIX: the bound on a surface-worker join
// (joinWorkerBounded below). Mirrors CaptureManagerConfig::
// worker_join_timeout_ms (default 5000 ms, capture_session_manager.
// hpp). A HEALTHY worker teardown is far under this (cadence join
// <= one tick, frame wait <= one frame, the WGC Close calls ~ms);
// only a wedged WGC teardown reaches the bound — and then the
// bounded leak (not an unbounded join on the window-source hook
// thread) is the safe outcome.
constexpr uint64_t kSurfaceWorkerJoinTimeoutMs = 5000;

// FIX-UWP-ZERO-FRAME-WATCHDOG: adapter-side bounds for the zero-frame
// escalation (the decision itself — thresholds, stage sequencing,
// give-up — is the portable component core/zero_frame_watchdog.hpp,
// fake-clock testable). The escalation queue is BOUNDED: the decision
// latches each stage per window (at most 2 enqueues per window per
// capture session), so the bound only bites when MANY windows are
// zero-frame at once — then the overflow drop is logged (structured,
// ids/counters only) and the stage simply does not fire (degraded but
// bounded; the next window re-evaluates). The stage-1 foreground
// escalation mirrors the un-cloak worker's attempt shape (2 attempts,
// 200 ms apart — the foreground-lock races settle as the foreground
// changes); it runs ONLY on the dedicated escalation worker, never on
// the cadence thread (ShowWindow/SetForegroundWindow cross threads and
// can block on a hung owner: the wedge class — the un-cloak-worker
// precedent).
constexpr size_t kMaxPendingEscalations = 16;
constexpr int kStage1ForegroundAttempts = 2;
constexpr int kStage1AttemptGapMs = 200;

// FIX-UWP-INITIAL-COMPOSITE-GRAB: bounds for the one-shot initial-
// composite grab (the decision — the grace deadline + the one-shot
// latch — is the portable component core/initial_composite_grab.hpp,
// fake-clock testable). The grab EXECUTES on the dedicated escalation
// worker (stage 0) and the PrintWindow call runs on a DETACHED thread
// with a bounded wait: a hung DWM would otherwise wedge the shared
// escalation worker (the wedge class), and on timeout the grab is
// abandoned with a bounded GDI leak (mirrors leakSurface — one grab
// per surface generation, so the leak bound is one DIB/DC per hang).
constexpr int kGrabTimeoutMs = 5000;    // bounded PrintWindow wait
constexpr int kGrabPollMs = 50;         // completion poll interval
constexpr uint32_t kGrabMaxDim = 8192;  // sanity bound on the DIB size

uint64_t monotonicUs() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

// RW-H-011b: structured diagnostic log (stderr). Structured fields ONLY:
// stage / window_id / typed error token / counts / sizes / timestamps —
// never pixels or window contents. A few lines per surface lifecycle
// (start / stop / error); the per-stage counter table is read via
// frameStats() (tests / host).
void diagLog(const char* stage, const char* window_id, const char* extra,
             uint64_t ts_us) {
  std::fprintf(stderr, "[wgc] %s window_id=%s %s ts_us=%llu\n", stage,
               window_id, extra, static_cast<unsigned long long>(ts_us));
  std::fflush(stderr);
}

// (Global/anonymous scope: qualify the core namespace — `core` alone is
// not visible outside remotewindows::win32.)
const char* errorToken(remotewindows::core::CaptureError e) {
  switch (e) {
    case remotewindows::core::CaptureError::None: return "none";
    case remotewindows::core::CaptureError::ConsentRequired:
      return "consent_required";
    case remotewindows::core::CaptureError::SourceClosed:
      return "source_closed";
    case remotewindows::core::CaptureError::SourceUnavailable:
      return "source_unavailable";
    case remotewindows::core::CaptureError::InternalError:
      return "internal_error";
  }
  return "unknown";
}

// The Win32 HWND token is "0x%llX" (win32/windows/Win32WindowSource.cpp
// HwndKeyImpl); parse it back. Unparseable tokens → nullptr.
HWND ParseHwndToken(const std::string& token) {
  if (token.size() < 4 || token.rfind("0x", 0) != 0) return nullptr;
  errno = 0;
  unsigned long long v = std::strtoull(token.c_str() + 2, nullptr, 16);
  if (errno != 0 || v == 0) return nullptr;
  return reinterpret_cast<HWND>(static_cast<std::uintptr_t>(v));
}

// FIX-UWP-ZERO-FRAME-WATCHDOG stage 1: the stronger-than-plain
// re-activation. Sequence identical to the in-repo un-cloak precedent
// (win32/windows/Win32WindowControl.cpp setForeground: no-op when
// already foreground, direct SetForegroundWindow, then the
// AttachThreadInput foreground-lock escalation) — a FILE-LOCAL copy
// (same pattern as the start-line cloak read) keeps the H-MEDIA
// target free of a new dependency on win32/windows. Why not the
// activation manager: win32/catalog/Win32Launcher.cpp uses
// IApplicationActivationManager::ActivateApplication(aumid, nullptr,
// AO_NONE, &pid) exactly ONCE at launch — "the activation surface is
// exactly 'launch this catalog app'" (no args, no options); re-
// activation through the shell would need an HWND→AUMID map the
// capture adapter does not have and would widen that documented
// surface. The foreground transition IS the activation signal that
// gives a background UWP/XAML window the reason to produce its first
// composite (DWM composites a foregrounded window — the mechanism the
// cloak fix relies on). Graceful-only: no force-kill, no window
// destruction, no process manipulation. Returns true when the window
// is foreground afterwards.
bool escalateForeground(HWND target) {
  HWND fg = GetForegroundWindow();
  if (fg == target) return true;  // already foreground: no-op, cheap
  if (SetForegroundWindow(target)) return true;
  // Foreground-lock escalation: attach this thread's input to the
  // current foreground window's thread, set the foreground, detach.
  const DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
  const DWORD self_tid = GetCurrentThreadId();
  if (fg_tid && fg_tid != self_tid &&
      AttachThreadInput(fg_tid, self_tid, TRUE)) {
    const BOOL ok = SetForegroundWindow(target);
    AttachThreadInput(fg_tid, self_tid, FALSE);
    if (ok) return true;
  }
  return false;
}

// FIX-UWP-ZERO-FRAME-WATCHDOG: stable census tokens (structured log
// fields only — ids / typed tokens / counts / timestamps; never window
// titles or contents).
const char* watchdogActionToken(remotewindows::core::ZeroFrameWatchdogAction a) {
  using remotewindows::core::ZeroFrameWatchdogAction;
  switch (a) {
    case ZeroFrameWatchdogAction::kNone: return "none";
    case ZeroFrameWatchdogAction::kReActivate: return "re_activate";
    case ZeroFrameWatchdogAction::kRefreshSession: return "refresh_session";
    case ZeroFrameWatchdogAction::kGiveUp: return "give_up";
  }
  return "unknown";
}

}  // namespace

namespace remotewindows::win32 {

// HI-BOX-NO-VIDEO-FIX-V4 (Fix 1): pin the portable cadence-redraw
// policy constants against the Win32 SDK macros (the decision lives in
// core/cadence_redraw.hpp so it is unit-testable on macOS; the Win32
// call site MUST use the same bits).
static_assert(RDW_INVALIDATE == core::kRdwInvalidate,
              "RDW_INVALIDATE value drift");
static_assert(RDW_ALLCHILDREN == core::kRdwAllChildren,
              "RDW_ALLCHILDREN value drift");
static_assert(RDW_ERASE == core::kRdwErase, "RDW_ERASE value drift");
static_assert(RDW_UPDATENOW == core::kRdwUpdateNow,
              "RDW_UPDATENOW value drift");

// ------------------------------------------------------------ Surface

struct WgcCaptureSource::Surface {
  std::string window_id;
  HWND hwnd = nullptr;
  uint32_t max_w = 0;  // pool max dimension (request geometry)
  uint32_t max_h = 0;
  core::IFrameConsumer* consumer = nullptr;

  // WGC objects. DECLARATION ORDER IS THE DESTRUCTION CONTRACT
  // (members destroy in reverse order): the frame event token is
  // revoked explicitly by the worker BEFORE session/pool are closed,
  // the session must die before its pool, and device/ctx/staging must
  // outlive any in-flight frame copy.
  winrt::event_token frame_token{};
  GraphicsCaptureSession session = nullptr;
  Direct3D11CaptureFramePool pool = nullptr;
  GraphicsCaptureItem item = nullptr;
  winrt::com_ptr<ID3D11Texture2D> staging;
  winrt::com_ptr<ID3D11DeviceContext> ctx;
  winrt::com_ptr<ID3D11Device> device;
  uint32_t staging_w = 0;
  uint32_t staging_h = 0;

  std::atomic<uint64_t> seq{0};
  std::atomic<uint32_t> null_frames{0};
  // RW-H-011b per-stage frame-path counters (diagnostics).
  std::atomic<uint64_t> frames_arrived{0};
  std::atomic<uint64_t> frames_wait_returned{0};
  std::atomic<uint64_t> size_skips{0};
  std::atomic<uint64_t> qi_failures{0};
  std::atomic<uint64_t> copy_failures{0};
  std::atomic<uint64_t> emitted{0};
  std::atomic<uint64_t> handler_errors{0};
  // HI-BOX-VIDEO-FIX (H-MEDIA): static-content frame-request cadence.
  // The periodic forced-redraw tick (see the file-header note):
  // fps_live returns the window's CURRENT target frame rate (0 =
  // paused / event-driven only; the manager wires the frame-rate
  // service, so a client frame_rate_request re-paces the running
  // surface live). Null = no cadence (event-driven only — the
  // pre-HI-BOX-VIDEO-FIX behavior). frame_requests counts the ticks
  // fired (diagnostics; 0 when no cadence is configured).
  std::function<uint32_t()> fps_live = nullptr;
  std::thread cadence;
  std::atomic<uint64_t> frame_requests{0};
  // FIX-UWP-ZERO-FRAME-WATCHDOG: the watchdog anchor — monotonic stamp
  // taken when the cadence thread starts (the surface is live; the
  // [wgc] start line has been logged). The first escalation threshold
  // is measured from here. Plain uint64 written ONCE before the
  // cadence thread spawn and read-only afterwards (happens-before via
  // the thread creation).
  uint64_t watchdog_start_us = 0;
  // FIX-UWP-INITIAL-COMPOSITE-GRAB: the one-shot grab latch (the
  // portable decision's state). Owned + driven SOLELY by the cadence
  // thread (initialGrabTick — the same single-threaded-by-design
  // discipline as the watchdog state); no lock needed. The grab fires
  // at most once per surface generation (a stage-2 session refresh
  // builds a NEW surface with a fresh latch).
  core::InitialGrabState grab_state;
  std::atomic<bool> stopping{false};
  // HI-BOX-WGC-THREAD-FIX: set by the frame handler's OWN error path
  // (mid-frame exception) before it stops the surface, so reportOnce's
  // clean-stop guard does not suppress the handler's own error report
  // (otherwise the manager is never notified: silent zero-video plus,
  // with the self-erase gone, an unreclaimed surface).
  std::atomic<bool> error_stopping{false};
  std::atomic<bool> reported{false};
  std::atomic<bool> start_done{false};
  core::CaptureError start_err{core::CaptureError::InternalError};

  // HI-BOX-CLOSE-SCAN-FREEZE-FIX: the worker-exit handshake that
  // joinWorkerBounded waits on (mirrors CaptureSessionManager's
  // worker_exited). Guarded by stop_mu — set under the lock WITH the
  // cv notify (the lost-wakeup discipline; an unlocked notify can be
  // lost in the waiter's predicate-check -> block window).
  bool worker_exited = false;
  // Where the worker's teardown currently is (stable token; null =
  // teardown not entered — a worker parked pre-teardown is the
  // lost-wakeup signature). Surfaced ONLY in the join_timeout line:
  // it localizes a wedged teardown step (cadence_join / frame_wait /
  // event_detach / session_close / pool_close / couninitialize)
  // without adding per-stop log lines (house rule: a few lines per
  // surface lifecycle).
  std::atomic<const char*> teardown_stage{nullptr};

  std::mutex start_mu;
  std::condition_variable start_cv;
  std::mutex stop_mu;
  std::condition_variable stop_cv;
  std::mutex frame_mu;  // serializes in-flight frame work vs teardown

  std::thread worker;

  void requestStop() {
    // HI-BOX-CLOSE-SCAN-FREEZE-FIX: store + notify UNDER stop_mu —
    // the waiter's lock (the FLAKE-CAP lost-wakeup discipline; cf.
    // notifyWorker in capture_session_manager.cpp). An unlocked
    // notify landing between the waiter's predicate evaluation and
    // its futex block is LOST: the worker would park in stop_cv.wait
    // forever despite stopping==true, and every joiner — in
    // production the window-source hook thread inside stopSurface —
    // would hang on it (the close-phase freeze class). Lock order
    // note: callers may hold impl_->mu or start_mu here; NOTHING
    // takes stop_mu and then impl_->mu/start_mu (the worker's exit
    // handshake is its LAST act; joinWorkerBounded joins outside
    // stop_mu) — no inversion.
    std::lock_guard<std::mutex> lk(stop_mu);
    stopping.store(true);
    stop_cv.notify_all();
  }
};

struct WgcCaptureSource::Impl {
  std::mutex mu;
  std::map<std::string, std::unique_ptr<Surface>> surfaces;
  std::atomic<bool> consent_granted{false};  // process-level cache
  // HI-BOX-CLOSE-SCAN-FREEZE-FIX: bounded-leak holder for surfaces
  // whose worker WEDGED (joinWorkerBounded timed out). NEVER
  // destroyed (the detached worker thread — and potentially a late
  // WGC frame handler — reference the Surface by pointer; destroying
  // it under them is the UAF class). Process-lifetime, mirrors
  // CaptureSessionManager::leaked_sessions.
  std::vector<std::unique_ptr<Surface>>* leaked_surfaces = nullptr;

  // FIX-UWP-ZERO-FRAME-WATCHDOG: per-window watchdog state, keyed by
  // the registry UUID window_id. Written by the cadence thread (the
  // SOLE decision driver — the state machine is single-threaded by
  // design; watchdog_mu only guards the map structure against
  // concurrent stopSurface erase / escalation-worker reads). The state
  // SURVIVES a stage-2 capture-session refresh (the internal retire
  // inside startSurface does NOT come through the public stopSurface —
  // the escalation sequence must not re-arm itself through the refresh
  // it triggered) and is erased by the public stopSurface (a future
  // re-share is a NEW capture session: re-arm).
  std::mutex watchdog_mu;
  std::map<std::string, core::ZeroFrameWatchdogState> watchdog_states;

  // FIX-UWP-ZERO-FRAME-WATCHDOG: the dedicated escalation worker. The
  // cadence thread DECIDES (cheap, non-blocking) and HANDS OFF via the
  // bounded queue below; the worker EXECUTES the escalation actions —
  // the Win32 foreground calls (ShowWindow/SetForegroundWindow/
  // AttachThreadInput cross threads and can block on a hung owner: the
  // wedge class) and the stage-2 consumer call. In-repo precedent: the
  // app layer's un-cloak worker (AppController ProductionWindowSink —
  // "Called ONLY from the app layer's dedicated un-cloak worker —
  // never the dispatch worker"). Bounded queue: the decision latches
  // each stage per window (<= 2 enqueues per window per session), so
  // the bound only bites with many simultaneous zero-frame windows —
  // then the drop is logged and the stage simply does not fire.
  struct EscalationRequest {
    std::string window_id;
    int stage;  // 0 = initial-composite grab, 1 = re-activate,
                // 2 = session refresh
  };
  std::thread escalation_worker;
  std::mutex esc_mu;
  std::condition_variable esc_cv;
  std::deque<EscalationRequest> esc_queue;
  std::atomic<bool> esc_stopping{false};
};

WgcCaptureSource::WgcCaptureSource() : impl_(std::make_unique<Impl>()) {
  // FIX-UWP-ZERO-FRAME-WATCHDOG: the dedicated escalation worker
  // starts here — inert until the cadence thread's watchdog enqueues
  // (the only producer). Same lifecycle shape as the app layer's
  // un-cloak worker ("inert until queueUncloak delivers").
  impl_->escalation_worker = std::thread([this] { escalationWorkerLoop(); });
}

WgcCaptureSource::~WgcCaptureSource() {
  // FIX-UWP-ZERO-FRAME-WATCHDOG: stop the escalation worker FIRST —
  // its stage-2 action calls into the consumer (the manager), and its
  // stage-1/2 re-validation touches the surface map; stopping it before
  // the surface sweep keeps the destructor's map iteration stable and
  // guarantees no escalation call can race the manager's destruction
  // (AppController's explicit teardown calls stopEscalationWorker()
  // even earlier — this is the standalone-use backstop).
  stopEscalationWorker();
  // Stop every live surface (joins workers, releases WGC objects).
  std::vector<std::unique_ptr<Surface>> victims;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    for (auto& [id, s] : impl_->surfaces) {
      // HI-BOX-CLOSE-SCAN-FREEZE-FIX (drive-by): requestStop BEFORE
      // the move-out — the moved-from map entry is null, so the
      // pre-fix order (move, then s->requestStop()) dereferenced a
      // null Surface: a latent crash on the shutdown path whenever a
      // surface was still live at destruction.
      s->requestStop();
      victims.push_back(std::move(s));
    }
    impl_->surfaces.clear();
  }
  for (auto& v : victims) {
    // HI-BOX-CLOSE-SCAN-FREEZE-FIX: bounded join — a wedged worker
    // must not hang shutdown, and its Surface must not be destroyed
    // under a live worker thread: leak it instead (bounded-leak
    // model).
    if (!joinWorkerBounded(*v, "shutdown")) leakSurface(std::move(v));
  }
}

// ---------------------------------------------------------- consent

core::CaptureError WgcCaptureSource::consentGate() {
  if (impl_->consent_granted.load()) return core::CaptureError::None;
  // WinRT must be initialized on the calling thread (MTA; idempotent).
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  try {
    auto op =
        GraphicsCaptureAccess::RequestAccessAsync(GraphicsCaptureAccessKind::
                                                      Programmatic);
    // Bounded wait: the OS may present a one-time consent prompt — a
    // USER ACTION (a human at the PC). Never block on it; an
    // unanswered prompt is "not granted yet". Poll IAsyncInfo::Status
    // (no Completed handler needed in this cppwinrt's projection).
    const auto deadline =
        std::chrono::steady_clock::now() + kConsentDeadline;
    bool completed = false;
    for (;;) {
      // Fully qualified: the UMP include chain
      // (windows.graphics.capture.interop.h -> windows.ui.composition.h)
      // pulls in the 26100 legacy winrt projection headers
      // (winrt/AsyncInfo.h), which using-declare ABI::Windows::Foundation
      // ::AsyncStatus at global scope — a file-scope using declaration of
      // the winrt type made the unqualified name ambiguous (C2872).
      completed = op.Status() ==
                  winrt::Windows::Foundation::AsyncStatus::Completed;
      if (completed || std::chrono::steady_clock::now() >= deadline)
        break;
      std::this_thread::sleep_for(
          std::chrono::milliseconds(kConsentPollMs));
    }
    // SDK 26100's reworked enum (verified on the runner): values are
    // DeniedBySystem=0, NotDeclaredByApp=1, DeniedByUser=2,
    // UserPromptRequired=3, Allowed=4 — only Allowed means "granted".
    if (completed && op.GetResults() == AppCapabilityAccessStatus::Allowed) {
      impl_->consent_granted.store(true);  // stable for the process
      return core::CaptureError::None;
    }
    return core::CaptureError::ConsentRequired;
  } catch (...) {
    // API unavailable (pre-2104 build) or the async request itself
    // failed: the consent state is indeterminate — do NOT start a
    // capture that could block on a consent dialog.
    return core::CaptureError::ConsentRequired;
  }
}

// ------------------------------------------------- worker-thread body

core::CaptureError WgcCaptureSource::startOnThread(Surface& s) {
  using core::CaptureError;
  try {
    // 1. Item for the HWND via the HWND-based interop factory.
    //    (The DWM-window-id route is dead on the 26100-era OS build —
    //    see the file-header notes; CreateForWindow needs no DWM id.)
    GraphicsCaptureItem item = nullptr;
    {
      winrt::com_ptr<IGraphicsCaptureItemInterop> item_factory;
      try {
        item_factory = winrt::get_activation_factory<
            winrt::Windows::Graphics::Capture::GraphicsCaptureItem,
            IGraphicsCaptureItemInterop>();
      } catch (...) {
        item_factory = nullptr;
      }
      void* raw_item = nullptr;
      HRESULT chr = E_NOINTERFACE;
      if (item_factory) {
        chr = item_factory->CreateForWindow(
            s.hwnd,
            winrt::guid_of<
                winrt::Windows::Graphics::Capture::GraphicsCaptureItem>(),
            &raw_item);
      }
      if (SUCCEEDED(chr) && raw_item) {
        item =
            GraphicsCaptureItem(raw_item, winrt::take_ownership_from_abi);
      }
    }
    if (!item) {
      // The window vanished between the IsWindow check and now, the
      // interop factory is unavailable, or the surface cannot be
      // captured at all.
      return IsWindow(s.hwnd) ? CaptureError::SourceUnavailable
                              : CaptureError::SourceClosed;
    }
    s.item = item;

    // 2. D3D11 device (hardware, WARP fallback) + the WGC device view.
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, s.device.put(), nullptr, s.ctx.put());
    if (FAILED(hr) || !s.device || !s.ctx) {
      hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                             nullptr, 0, D3D11_SDK_VERSION, s.device.put(),
                             nullptr, s.ctx.put());
    }
    if (FAILED(hr) || !s.device || !s.ctx) return CaptureError::InternalError;

    // SDK 26100 (2026 rework, probe-verified): the projected
    // IDirect3DDevice is an IInspectable-based projected type, NOT a
    // raw COM vtable — QI of the D3D11 device by its GUID returns
    // E_NOINTERFACE. The documented route: QI IDXGIDevice, then the
    // CreateDirect3D11DeviceFromDXGIDevice factory (um/
    // Windows.Graphics.DirectX.Direct3D11.Interop.h) yields the
    // projected IInspectable; construct the projected type via its
    // take_ownership_from_abi constructor (the pool takes its own
    // reference).
    IDXGIDevice* dxgi_raw = nullptr;
    hr = s.device->QueryInterface(IID_IDXGIDevice,
                                  reinterpret_cast<void**>(&dxgi_raw));
    winrt::com_ptr<IDXGIDevice> dxgi_device;
    dxgi_device.attach(dxgi_raw);  // takes ownership of the QI reference
    if (FAILED(hr) || !dxgi_device) return CaptureError::InternalError;
    IInspectable* wgc_device_raw = nullptr;
    hr = CreateDirect3D11DeviceFromDXGIDevice(dxgi_device.get(),
                                              &wgc_device_raw);
    if (FAILED(hr) || !wgc_device_raw) return CaptureError::InternalError;
    IDirect3DDevice device_view(
        wgc_device_raw, winrt::take_ownership_from_abi);

    // 3. Free-threaded frame pool (Win10 1809+): FrameArrived fires on
    //    the pool's internal worker thread — no message pump needed.
    SizeInt32 maxDim{static_cast<int32_t>(s.max_w),
                     static_cast<int32_t>(s.max_h)};
    s.pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
        device_view, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, maxDim);
    if (!s.pool) return CaptureError::InternalError;

    // 4. Session (no capture border).
    s.session = s.pool.CreateCaptureSession(s.item);
    s.session.IsBorderRequired(false);

    // 5. Frame event. The handler runs on a WGC-internal thread; it
    //    NEVER takes the adapter map lock (it may call back into the
    //    manager, which takes the manager lock — the adapter map lock
    //    is only ever taken by start/stop/worker threads).
    s.frame_token = s.pool.FrameArrived([this, &s](
                                            const Direct3D11CaptureFramePool& pool,
                                            winrt::Windows::Foundation::
                                                IInspectable const&) {
      s.frames_arrived.fetch_add(1);
      if (s.stopping.load()) return;
      Direct3D11CaptureFrame frame = nullptr;
      try {
        frame = pool.TryGetNextFrame();
      } catch (...) {
        frame = nullptr;
      }
      if (!frame) {
        // Consecutive null frames: creation denied (e.g. consent
        // revoked) or the item is gone. No IsCreationDenied/Closed
        // events exist in this SDK's projection — the threshold is the
        // detection (the registry's destroy news is the primary
        // teardown driver; this is the safety net).
        if (s.null_frames.fetch_add(1) + 1 >= kNullFrameThreshold)
          reportOnce(s, CaptureError::SourceClosed);
        return;
      }
      s.null_frames.store(0);
      s.frames_wait_returned.fetch_add(1);
      try {
        std::lock_guard<std::mutex> lk(s.frame_mu);
        if (s.stopping.load() || !s.consumer) return;
        auto const dsurface = frame.Surface();
        // This SDK's IDirect3DSurface projection exposes only
        // Description() (Direct3DSurfaceDescription: Width/Height/
        // Format/MultisampleDescription).
        auto const desc = dsurface.Description();
        const int32_t w = desc.Width;
        const int32_t h = desc.Height;
        if (w <= 0 || h <= 0) {
          s.size_skips.fetch_add(1);
          return;
        }
        if (static_cast<uint32_t>(w) > s.max_w ||
            static_cast<uint32_t>(h) > s.max_h) {
          // The window outgrew the pool max dimension: skip the frame
          // (the registry's geometry update makes the manager
          // recreate the session with the new size).
          s.size_skips.fetch_add(1);
          return;
        }
        // SDK 26100 (2026 rework, runner-verified): the projected
        // surface is an IInspectable wrapper — its ABI pointer is NOT
        // the D3D11 texture's vtable, and the raw COM
        // IDirect3DSurface (GetBuffer) is gone from the SDK. The
        // documented WGC pixel path: QI the surface for
        // IDirect3DDxgiInterfaceAccess, then GetInterface
        // (IID_ID3D11Texture2D). get_abi yields the raw COM object;
        // QI through the raw COM IInspectable (the um interop header
        // pulls in the global ::IInspectable — the projected winrt one
        // is a different, non-raw type).
        auto* surface_inspectable =
            static_cast<IInspectable*>(winrt::get_abi(dsurface));
        ::Windows::Graphics::DirectX::Direct3D11::
            IDirect3DDxgiInterfaceAccess* dxgi_access = nullptr;
        if (FAILED(surface_inspectable->QueryInterface(
                __uuidof(
                    ::Windows::Graphics::DirectX::Direct3D11::
                        IDirect3DDxgiInterfaceAccess),
                reinterpret_cast<void**>(&dxgi_access))) ||
            !dxgi_access) {
          s.qi_failures.fetch_add(1);
          return;
        }
        ID3D11Texture2D* texture = nullptr;
        const HRESULT access_hr = dxgi_access->GetInterface(
            __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
        dxgi_access->Release();
        if (FAILED(access_hr) || !texture) {
          s.qi_failures.fetch_add(1);
          return;
        }
        // (Re)create the staging texture for the current frame size.
        if (!s.staging || s.staging_w != static_cast<uint32_t>(w) ||
            s.staging_h != static_cast<uint32_t>(h)) {
          D3D11_TEXTURE2D_DESC desc{};
          desc.Width = static_cast<UINT>(w);
          desc.Height = static_cast<UINT>(h);
          desc.MipLevels = 1;
          desc.ArraySize = 1;
          desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
          desc.SampleDesc.Count = 1;
          desc.Usage = D3D11_USAGE_STAGING;
          desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
          if (FAILED(s.device->CreateTexture2D(&desc, nullptr,
                                               s.staging.put()))) {
            s.staging = nullptr;
            s.copy_failures.fetch_add(1);
            return;
          }
          s.staging_w = static_cast<uint32_t>(w);
          s.staging_h = static_cast<uint32_t>(h);
        }
        // Bounded copy: this window's frame only (no full-screen
        // readback), row pitch handled. SDK 26100 (verified 2026-11-27
        // against the installed d3d11.h): CopyResource now returns
        // void and THROWS on failure — catch, count, skip the frame
        // (same policy as the QI/Map failure points below).
        try {
          s.ctx->CopyResource(s.staging.get(), texture);
        } catch (...) {
          texture->Release();
          s.copy_failures.fetch_add(1);
          return;
        }
        texture->Release();  // GetInterface reference; copy is done
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(s.ctx->Map(s.staging.get(), 0, D3D11_MAP_READ, 0,
                              &mapped))) {
          s.copy_failures.fetch_add(1);
          return;
        }
        std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4u);
        const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
        for (int32_t y = 0; y < h; ++y) {
          std::memcpy(pixels.data() + static_cast<size_t>(y) * w * 4u,
                      src + static_cast<size_t>(y) * mapped.RowPitch,
                      static_cast<size_t>(w) * 4u);
        }
        s.ctx->Unmap(s.staging.get(), 0);

        core::CapturedFrame cf;
        cf.window_id = s.window_id;
        cf.seq = s.seq.fetch_add(1);
        cf.timestamp_us = monotonicUs();
        cf.width = static_cast<uint32_t>(w);
        cf.height = static_cast<uint32_t>(h);
        cf.format = core::CaptureFrameFormat::Bgra8;
        cf.pixels = std::move(pixels);
        s.emitted.fetch_add(1);
        s.consumer->onCapturedFrame(cf);
      } catch (...) {
        // Any WinRT/D3D failure mid-frame: stop the surface and report
        // once (the manager decides recreation vs permanent end).
        s.handler_errors.fetch_add(1);
        // HI-BOX-WGC-THREAD-FIX: mark this stop as error-initiated so
        // reportOnce's clean-stop guard does not swallow it.
        s.error_stopping.store(true);
        // HI-BOX-CLOSE-SCAN-FREEZE-FIX: requestStop carries the
        // stop_mu-paired notify (the lost-wakeup discipline) — the
        // same shape as the external stop path.
        s.requestStop();
        // reportOnce MUST remain the LAST access to s: it can
        // synchronously destroy this Surface via the manager's
        // recreation path (onSourceError -> startSession ->
        // startSurface retirement -> join + ~Surface on THIS thread).
        // (The null-frame threshold path above relies on the same
        // invariant: reportOnce, then return.)
        reportOnce(s, CaptureError::SourceClosed);
      }
    });

    // 6. Start. E_ACCESSDENIED here = consent not actually granted
    //    (revoked mid-flight or the gate raced) → ConsentRequired.
    s.session.StartCapture();
    return CaptureError::None;
  } catch (winrt::hresult_error const& e) {
    if (e.code() == winrt::hresult(E_ACCESSDENIED))
      return core::CaptureError::ConsentRequired;
    return core::CaptureError::SourceUnavailable;
  } catch (...) {
    return core::CaptureError::InternalError;
  }
}

void WgcCaptureSource::reportOnce(Surface& s, core::CaptureError error) {
  if (s.reported.exchange(true)) return;
  // HI-BOX-WGC-THREAD-FIX: suppress ONLY a genuinely clean external
  // stop (stopSurface/requestStop). error_stopping marks a stop driven
  // by the frame handler's own error path — that error must still be
  // reported, or the manager never recreates the dead surface.
  if (s.stopping.load() && s.start_done.load() && !s.error_stopping.load()) {
    // Clean user-initiated stop won the race: the manager already
    // unshared the session; reporting would only count an error.
    return;
  }
  // Structured error line (ids / typed token / timestamp only).
  diagLog("error", s.window_id.c_str(),
          (std::string("err=") + errorToken(error)).c_str(), monotonicUs());
  if (s.consumer) s.consumer->onSourceError(s.window_id, error);
}

// HI-BOX-CLOSE-SCAN-FREEZE-FIX: bounded worker join. The close-phase
// pipeline freeze (2026-12-10 live evidence: a single clean
// close_app -> window destroy -> [wgc] start with NO stop line ever,
// media_stats frozen at streams=1, scanner silent forever) was an
// UNBOUNDED worker.join() on the window-source hook thread inside
// stopSurface: a WGC surface worker whose teardown wedges
// (destroyed-window session/pool Close, COM uninit — OS-internal)
// parked the hook thread for good, so NO window event was ever
// processed again (no window_remove, no re-share, dead stream never
// unregistered). This mirrors the manager's joinAndRelease bound
// (HI-BOX-WEDGE-ENCODER-FIX #1) one layer down: wait for the
// worker's exit handshake (worker_exited, set under stop_mu as the
// worker's LAST act) with a bound; on timeout DETACH and return
// false — the caller must then leakSurface() (never destroy the
// Surface under a live worker thread). join_site is a stable token
// for the join path (stop / retire / start_timeout / start_error /
// shutdown); the timeout line also carries the worker's
// teardown_stage (where it is wedged). Structured log line ONLY on
// timeout (one per wedge event; ids/tokens/timestamps only — never
// window contents).
bool WgcCaptureSource::joinWorkerBounded(Surface& s, const char* join_site) {
  if (!s.worker.joinable()) return true;
  bool exited = true;
  {
    std::unique_lock<std::mutex> lk(s.stop_mu);
    exited = s.stop_cv.wait_for(
        lk, std::chrono::milliseconds(kSurfaceWorkerJoinTimeoutMs),
        [&s] { return s.worker_exited; });
  }  // stop_mu released BEFORE the join: the worker's exit handshake
     // takes stop_mu briefly — joining while holding it would deadlock.
  if (!exited) {
    s.worker.detach();
    const char* stage = s.teardown_stage.load();
    diagLog("join_timeout", s.window_id.c_str(),
            (std::string("join=") + join_site + " stage=" +
             (stage != nullptr ? stage : "pre_teardown"))
                .c_str(),
            monotonicUs());
    return false;
  }
  s.worker.join();  // returns promptly — the flag is the worker's last act
  return true;
}

// HI-BOX-CLOSE-SCAN-FREEZE-FIX: bounded-leak holder (mirrors
// CaptureSessionManager::leakSessionEntry). The Surface stays alive
// for the process lifetime: the detached (wedged) worker thread —
// and potentially a late WGC frame handler — reference it by pointer.
// One leaked surface per wedge event (bounded); the join_timeout log
// line is the observability.
void WgcCaptureSource::leakSurface(std::unique_ptr<Surface>&& v) {
  std::lock_guard<std::mutex> mu(impl_->mu);
  if (!impl_->leaked_surfaces)
    impl_->leaked_surfaces = new std::vector<std::unique_ptr<Surface>>();
  impl_->leaked_surfaces->push_back(std::move(v));
}

// ------------------------------------------------- zero-frame watchdog
//
// FIX-UWP-ZERO-FRAME-WATCHDOG (H-MEDIA, 2026-12-13): the adapter half
// of the UWP arrived=0 fix. Live evidence: background-launched UWP/
// XAML windows delivered arrived=0 for 90+ s on a healthy session
// (frame_req=5587/7734) while non-UWP controls streamed 55539/12965
// frames — the existing null-frame path (kNullFrameThreshold=30)
// CANNOT catch this class (it runs INSIDE FrameArrived; a window that
// never delivers never fires the handler), and DWMWA_CLOAKED does not
// predict delivery on the 26200 build (evidence inverted). Shape:
//   - the CADENCE thread DECIDES (watchdogTick below — cheap,
//     non-blocking, zero-work when arrived>=1) using the portable
//     decision component (core/zero_frame_watchdog.hpp, fake-clock
//     testable);
//   - the DEDICATED ESCALATION WORKER EXECUTES (the Win32 foreground
//     calls and the stage-2 consumer call can block on a hung owner —
//     the wedge class — so they NEVER run on the cadence thread; the
//     un-cloak-worker precedent);
//   - stage 1 = the stronger re-activation (escalateForeground: the
//     un-cloak precedent's AttachThreadInput+SetForegroundWindow
//     escalation, file-local copy); stage 2 = the capture-session
//     refresh through the EXISTING bounded recycle path (the
//     manager's SourceClosed coalesced recreate — no hand-rolled
//     teardown); after two failed escalations = give up, log the
//     final census, KEEP the session (honest degradation, nothing
//     killed). At most TWO escalations per capture session; the stage
//     latch in the portable state never re-arms after give-up.

void WgcCaptureSource::watchdogTick(Surface& s, bool cadence_active) {
  // ZERO WORK in the healthy / non-defect cases (one atomic load +
  // one bool): a surface that delivered frames is NEVER escalated (the
  // arrival counter is monotonic), a stopping surface is out of
  // scope, and a paused cadence (fps==0 = an explicit client pause)
  // has zero frames as its CONFIGURED state.
  if (s.stopping.load() || s.frames_arrived.load() > 0 || !cadence_active)
    return;

  // RAW facts — the thin win32 collector (the decision is the
  // portable component). IsWindowVisible / IsIconic are cheap cached
  // window-state reads; the cloak read is the same non-blocking
  // DwmGetWindowAttribute(DWMWA_CLOAKED) call the start line uses.
  // NO lock is held across any of them.
  core::ZeroFrameWatchdogFacts f;
  f.now_us = monotonicUs();
  f.start_us = s.watchdog_start_us;
  f.frames_arrived = s.frames_arrived.load();
  f.frame_requests = s.frame_requests.load();
  f.window_visible = s.hwnd ? IsWindowVisible(s.hwnd) != FALSE : false;
  f.window_iconic = s.hwnd ? IsIconic(s.hwnd) != FALSE : false;
  DWORD cloak = 0;
  const HRESULT cloak_hr =
      s.hwnd ? DwmGetWindowAttribute(s.hwnd, DWMWA_CLOAKED, &cloak,
                                     sizeof(cloak))
             : E_FAIL;
  f.window_cloaked = SUCCEEDED(cloak_hr) && cloak != 0;
  f.cadence_active = cadence_active;

  // The decision. The per-window state is single-threaded by design
  // (the cadence thread is the SOLE driver); watchdog_mu only guards
  // the map structure against the concurrent stopSurface erase — and
  // is NEVER held across a Win32 call or the consumer call.
  core::ZeroFrameWatchdogAction action =
      core::ZeroFrameWatchdogAction::kNone;
  unsigned new_stage = 0;
  {
    std::lock_guard<std::mutex> lk(impl_->watchdog_mu);
    core::ZeroFrameWatchdogState& st = impl_->watchdog_states[s.window_id];
    action = core::decideZeroFrameWatchdog(st, f,
                                           core::ZeroFrameWatchdogConfig{});
    new_stage = st.stage;
  }
  if (action == core::ZeroFrameWatchdogAction::kNone) return;

  // CENSUS log — on EVERY firing tick AND at give-up (the give-up
  // line IS the final census). Structured fields ONLY: the registry
  // UUID window_id, the typed action token, counts, the window-state
  // bits (DWMWA_CLOAKED / IsWindowVisible / IsIconic), elapsed ms,
  // timestamps — NEVER window titles or contents. This settles the
  // re-cloak question on the next live run. At most 3 lines per
  // window per capture session (the decision latches each stage).
  const uint64_t elapsed_ms =
      f.now_us >= f.start_us ? (f.now_us - f.start_us) / 1000 : 0;
  char census[320];
  std::snprintf(census, sizeof(census),
                "action=%s stage=%u arrived=%llu frame_req=%llu "
                "elapsed_ms=%llu cloaked=%s visible=%s iconic=%s",
                watchdogActionToken(action), new_stage,
                static_cast<unsigned long long>(f.frames_arrived),
                static_cast<unsigned long long>(f.frame_requests),
                static_cast<unsigned long long>(elapsed_ms),
                f.window_cloaked ? "true" : "false",
                f.window_visible ? "true" : "false",
                f.window_iconic ? "true" : "false");
  diagLog("zero_frame_watchdog", s.window_id.c_str(), census, f.now_us);

  // Hand off to the dedicated escalation worker (bounded,
  // NON-blocking: a deque push + a notify). Give-up needs no hand-off
  // — the census line above IS the terminal action; the session is
  // kept.
  if (action == core::ZeroFrameWatchdogAction::kGiveUp) return;
  const int stage = action == core::ZeroFrameWatchdogAction::kReActivate ? 1
                                                                         : 2;
  std::lock_guard<std::mutex> lk(impl_->esc_mu);
  if (impl_->esc_queue.size() >= kMaxPendingEscalations) {
    // Bounded-queue overflow: the stage does not fire (the state has
    // already latched — degraded but bounded: no spin, no unbounded
    // queue). Logged at most once per window per stage (the latch
    // guarantees <= 2 enqueue attempts per window per session).
    char overflow[160];
    std::snprintf(overflow, sizeof(overflow),
                  "action=%s stage=%d dropped reason=esc_queue_full "
                  "queue=%zu",
                  watchdogActionToken(action), stage,
                  impl_->esc_queue.size());
    diagLog("zero_frame_watchdog", s.window_id.c_str(), overflow, f.now_us);
    return;
  }
  impl_->esc_queue.push_back({s.window_id, stage});
  impl_->esc_cv.notify_one();
}

void WgcCaptureSource::escalationWorkerLoop() {
  for (;;) {
    Impl::EscalationRequest req;
    {
      std::unique_lock<std::mutex> lk(impl_->esc_mu);
      impl_->esc_cv.wait(lk, [this] {
        return impl_->esc_stopping.load() || !impl_->esc_queue.empty();
      });
      if (impl_->esc_stopping.load()) return;  // discard pending items
      req = std::move(impl_->esc_queue.front());
      impl_->esc_queue.pop_front();
    }  // esc_mu released BEFORE the action — never held across a
       // Win32 call or the consumer call.
    if (req.stage == 0)
      runInitialGrab(req.window_id);
    else if (req.stage == 1)
      runStage1ReActivate(req.window_id);
    else
      runStage2Refresh(req.window_id);
  }
}

void WgcCaptureSource::runStage1ReActivate(const std::string& window_id) {
  for (int attempt = 0; attempt < kStage1ForegroundAttempts; ++attempt) {
    if (attempt > 0)
      std::this_thread::sleep_for(
          std::chrono::milliseconds(kStage1AttemptGapMs));
    // Re-validate under impl_->mu: copy the HWND VALUE + the arrival
    // count; NEVER hold impl_->mu across the (potentially blocking)
    // Win32 calls below (house rule: no lock held across a Win32 call
    // that can block). The surface may have been retired/stopped
    // between the decision and the execution — then the escalation is
    // a no-op. The HWND value is re-checked with IsWindow right
    // before the calls (the un-cloak worker's queued-token exposure
    // class: a destroyed window's handle could be reused — bounded,
    // documented, and strictly narrower than the precedent's).
    HWND hwnd = nullptr;
    uint64_t arrived = 0;
    {
      std::lock_guard<std::mutex> mu(impl_->mu);
      if (impl_->esc_stopping.load()) return;
      auto it = impl_->surfaces.find(window_id);
      if (it == impl_->surfaces.end()) return;  // retired/stopped
      if (it->second->stopping.load()) return;  // tearing down
      hwnd = it->second->hwnd;
      arrived = it->second->frames_arrived.load();
    }
    if (arrived >= 1) {
      // Frames arrived between the decision and the execution: the
      // window IS delivering — the escalation is no longer needed.
      diagLog("zero_frame_escalation", window_id.c_str(),
              "stage=1 aborted reason=frames_arrived", monotonicUs());
      return;
    }
    if (!hwnd || !IsWindow(hwnd)) {
      diagLog("zero_frame_escalation", window_id.c_str(),
              "stage=1 aborted reason=window_gone", monotonicUs());
      return;
    }
    // The un-cloak precedent's attempt shape: IsIconic-gated
    // SW_RESTORE (a MAXIMIZED window must NOT be un-maximized — the
    // user's layout is not ours to change) + the foreground
    // escalation. Bounded: kStage1ForegroundAttempts attempts,
    // kStage1AttemptGapMs apart (the foreground-lock races settle as
    // the foreground changes), on THIS dedicated worker only.
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    const bool foreground = escalateForeground(hwnd);
    char extra[128];
    std::snprintf(extra, sizeof(extra), "stage=1 attempt=%d foreground=%s",
                  attempt, foreground ? "ok" : "failed");
    diagLog("zero_frame_escalation", window_id.c_str(), extra, monotonicUs());
  }
}

void WgcCaptureSource::runStage2Refresh(const std::string& window_id) {
  core::IFrameConsumer* consumer = nullptr;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    if (impl_->esc_stopping.load()) return;
    auto it = impl_->surfaces.find(window_id);
    // Clean-stop guard (mirrors reportOnce): a surface that is gone or
    // already stopping is being torn down by the manager/registry —
    // the refresh must NOT race it.
    if (it == impl_->surfaces.end() || it->second->stopping.load() ||
        !it->second->consumer)
      return;
    consumer = it->second->consumer;
  }  // impl_->mu released BEFORE the consumer call.
  // The refresh goes through the manager's EXISTING bounded recycle
  // path: onSourceError(SourceClosed) -> the session is marked Ended
  // -> the coalesced recreate (bounded by max_recreate_attempts +
  // recreate_coalesce_ms + the bounded worker joins / leak model). NO
  // hand-rolled teardown. SourceClosed is the only existing error
  // token that triggers the bounded recreate (SourceUnavailable ends
  // WITHOUT retry); the watchdog's own census line carries the true
  // reason (zero_frames), so the transcript stays honest. The
  // consumer pointer is valid for the call: AppController's explicit
  // teardown stops this worker BEFORE the capture manager is destroyed
  // (see the stopEscalationWorker call in run()'s teardown sequence).
  diagLog("zero_frame_escalation", window_id.c_str(),
          "stage=2 refresh=requested via=source_closed_bounded_recreate "
          "reason=zero_frames",
          monotonicUs());
  consumer->onSourceError(window_id, core::CaptureError::SourceClosed);
}

// FIX-UWP-INITIAL-COMPOSITE-GRAB: the result of the one-shot
// PrintWindow composition grab. Heap-allocated + shared with the
// DETACHED grab thread (the thread owns a reference, so a hung grab
// cannot UAF the caller's stack — the caller abandons on timeout and
// the thread + its GDI leak, bounded: one grab per surface generation,
// so the leak bound is one DIB/DC per hang; mirrors leakSurface).
struct InitialGrabPixels {
  std::atomic<bool> done{false};
  bool ok = false;
  unsigned long err = 0;
  std::vector<uint8_t> pixels;  // top-down BGRA, w*h*4
};

// The one-shot composition grab (the Win32 actor for
// core/initial_composite_grab.hpp). PrintWindow(PW_RENDERFULLCONTENT)
// renders the window's CURRENT DWM composition surface — the initial
// composite for a suspended UWP window — WITHOUT requiring the target
// thread to pump (the live-verified method, 2026-12-13 session-1
// probe: a legible Calculator from the suspended, cloaked CoreWindow;
// flags=0 is blank, a screen BitBlt captures the wrong content,
// GetWindowDC fails, and the ApplicationFrameHost shell window
// captures only the placeholder — the CoreWindow is the target). Runs
// on a DETACHED thread (the caller bounded-waits): a hung DWM must not
// wedge the shared escalation worker (the wedge class). Top-down 32bpp
// DIB (negative biHeight) so the pixels are top-down BGRA — the SAME
// layout the WGC frame handler produces (CapturedFrame::pixels, tight
// w*h*4). Geometry = the request geometry (w x h) = the WINDOW rect,
// PHYSICAL post-DPI-fix (the host declares Per-Monitor v2 awareness via
// app/resources/rwh-host.manifest): PrintWindow renders the window's
// physical content 1:1 into a physical-sized DIB — top-left anchored,
// UNCROPPED — so the grabbed first frame stays geometrically consistent
// with the streamed frames. (Pre-fix the host was DPI-unaware: the
// request geometry was virtualized LOGICAL, the DIB logical-sized, and
// the physical content cropped to the DIB — the Calculator-crop class.
// The UNCROPPED/consistency claim is verified live in the batched PC
// cycle — incl. mixed-awareness targets — not assumed here.) hwnd/w/h
// are read
// ONCE on the calling thread (the caller re-validated them under
// impl_->mu).
static void grabWindowContentDetached(HWND hwnd, uint32_t w, uint32_t h,
                                      std::shared_ptr<InitialGrabPixels> out) {
  HDC screen = GetDC(nullptr);
  BITMAPINFO bmi{};
  bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bmi.bmiHeader.biWidth = static_cast<LONG>(w);
  bmi.bmiHeader.biHeight = -static_cast<LONG>(h);  // TOP-DOWN
  bmi.bmiHeader.biPlanes = 1;
  bmi.bmiHeader.biBitCount = 32;
  bmi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP dib =
      CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
  HDC mem = dib ? CreateCompatibleDC(screen) : nullptr;
  bool ok = false;
  unsigned long err = 0;
  if (!dib || !mem || !bits) {
    err = GetLastError();
  } else {
    HGDIOBJ old = SelectObject(mem, dib);
    const BOOL pw = PrintWindow(hwnd, mem, PW_RENDERFULLCONTENT);
    SelectObject(mem, old);
    if (!pw) {
      err = GetLastError();
    } else {
      auto* src = static_cast<uint8_t*>(bits);
      out->pixels.assign(src, src + static_cast<size_t>(w) * h * 4u);
      ok = true;
    }
  }
  if (mem) DeleteDC(mem);
  if (dib) DeleteObject(dib);
  if (screen) ReleaseDC(nullptr, screen);
  out->ok = ok;
  out->err = err;
  out->done.store(true);
}

// FIX-UWP-INITIAL-COMPOSITE-GRAB: the cadence-thread DECISION tick.
// Cheap + non-blocking; HANDS OFF via the SAME bounded escalation
// queue (stage 0) — the PrintWindow grab executes on the dedicated
// escalation worker (it can block on a hung DWM — the wedge class — so
// it NEVER runs on the cadence thread; the escalation-worker precedent).
void WgcCaptureSource::initialGrabTick(Surface& s) {
  // ZERO WORK in the common cases (a few atomic loads): a surface that
  // delivered frames is NEVER grabbed (the WGC path carries the first
  // frame — the classic-streaming regression guard), a stopping surface
  // is out of scope, and the one-shot latch disarms permanently after
  // the grab fires.
  if (s.stopping.load() || s.grab_state.grabbed ||
      s.frames_arrived.load() > 0)
    return;
  core::InitialGrabFacts f;
  f.now_us = monotonicUs();
  f.start_us = s.watchdog_start_us;
  f.frames_arrived = s.frames_arrived.load();
  const core::InitialGrabAction action = core::decideInitialCompositeGrab(
      s.grab_state, f, core::InitialCompositeGrabConfig{});
  if (action != core::InitialGrabAction::kGrabNow) return;
  // Hand off to the dedicated escalation worker (bounded, NON-blocking:
  // a deque push + a notify). The decision has LATCHED (s.grab_state),
  // so a queue-full drop is degraded-but-bounded (the grab simply does
  // not fire — logged, no spin; the latch guarantees <= 1 enqueue
  // attempt per surface generation).
  std::lock_guard<std::mutex> lk(impl_->esc_mu);
  if (impl_->esc_queue.size() >= kMaxPendingEscalations) {
    char dropped[160];
    std::snprintf(dropped, sizeof(dropped),
                  "result=dropped reason=esc_queue_full queue=%zu",
                  impl_->esc_queue.size());
    diagLog("initial_grab", s.window_id.c_str(), dropped, f.now_us);
    return;
  }
  impl_->esc_queue.push_back({s.window_id, 0});  // stage 0 = grab
  impl_->esc_cv.notify_one();
}

// FIX-UWP-INITIAL-COMPOSITE-GRAB: the escalation-worker EXECUTION of
// the one-shot grab. Feeds the window's current composition content
// into the EXISTING capture->encode->stream path as the first frame
// (NO protocol change — the frame flows through the existing keyframe
// path via IFrameConsumer::onCapturedFrame). A background-launched UWP
// window composites EXACTLY ONCE then suspends; WGC (content-change-
// driven) delivers arrived=0, so without this grab the client's
// first-frame timeout fires with nothing emitted. The grab is one-shot
// per surface generation (the decision latched) and fires ONLY while
// arrived==0 (classic streaming — any window already delivering WGC
// frames — is NEVER grabbed).
void WgcCaptureSource::runInitialGrab(const std::string& window_id) {
  // Phase 1: re-validate + copy the facts under impl_->mu. NEVER hold
  // impl_->mu across the PrintWindow grab (house rule: no lock held
  // across a Win32 call that can block). The surface may have been
  // retired/stopped between the decision and the execution.
  HWND hwnd = nullptr;
  uint32_t w = 0;
  uint32_t h = 0;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    if (impl_->esc_stopping.load()) return;
    auto it = impl_->surfaces.find(window_id);
    if (it == impl_->surfaces.end() || it->second->stopping.load()) return;
    Surface& s = *it->second;
    if (s.frames_arrived.load() >= 1) {
      // Frames arrived between the decision and the execution: the
      // window IS delivering — the WGC path carries the first frame,
      // the grab is no longer needed (mirrors runStage1ReActivate's
      // frames_arrived abort).
      diagLog("initial_grab", window_id.c_str(),
              "result=aborted reason=frames_arrived", monotonicUs());
      return;
    }
    if (!s.hwnd || !IsWindow(s.hwnd)) {
      diagLog("initial_grab", window_id.c_str(),
              "result=aborted reason=window_gone", monotonicUs());
      return;
    }
    hwnd = s.hwnd;
    w = s.max_w;
    h = s.max_h;
  }  // impl_->mu released BEFORE the grab.
  if (w == 0 || h == 0 || w > kGrabMaxDim || h > kGrabMaxDim) {
    diagLog("initial_grab", window_id.c_str(),
            "result=aborted reason=bad_geometry", monotonicUs());
    return;
  }
  // Phase 2: the one-shot PrintWindow composition grab on a DETACHED
  // thread with a bounded wait (a hung DWM must not wedge this shared
  // worker — the wedge class; on timeout the grab is abandoned with a
  // bounded GDI leak, mirrors leakSurface). The heap-shared result
  // keeps the detached thread from UAF-ing the caller's stack.
  auto pixels = std::make_shared<InitialGrabPixels>();
  std::thread(grabWindowContentDetached, hwnd, w, h, pixels).detach();
  for (int i = 0; i < kGrabTimeoutMs / kGrabPollMs && !pixels->done.load();
       ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(kGrabPollMs));
  if (!pixels->done.load()) {
    diagLog("initial_grab", window_id.c_str(), "result=timeout",
            monotonicUs());
    return;  // the detached thread + its GDI leak (bounded: one grab
             // per surface generation)
  }
  if (!pixels->ok) {
    char failed[96];
    std::snprintf(failed, sizeof(failed), "result=failed err=0x%08lX",
                  pixels->err);
    diagLog("initial_grab", window_id.c_str(), failed, monotonicUs());
    return;
  }
  // Phase 3: re-acquire the surface, reserve the seq + the emitted
  // count under impl_->mu, then emit OUTSIDE the lock. The consumer
  // pointer is valid for the call: AppController's explicit teardown
  // stops this worker BEFORE the capture manager is destroyed (the
  // runStage2Refresh contract). impl_->mu is NEVER held across the
  // consumer call (the manager may call back into the adapter — the
  // lock-order rule). The grab fires only while arrived==0, so there
  // is no in-flight WGC frame work to serialize against; the manager's
  // onCapturedFrame is thread-safe (IFrameConsumer contract).
  core::IFrameConsumer* consumer = nullptr;
  uint64_t seq = 0;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    if (impl_->esc_stopping.load()) return;
    auto it = impl_->surfaces.find(window_id);
    if (it == impl_->surfaces.end() || it->second->stopping.load() ||
        !it->second->consumer)
      return;  // stopped/retired during the grab
    Surface& s = *it->second;
    if (s.frames_arrived.load() >= 1) {
      // A WGC frame arrived during the grab: the WGC path is carrying —
      // drop the grab frame (avoid an out-of-order stale first frame).
      diagLog("initial_grab", window_id.c_str(),
              "result=aborted reason=frames_arrived_during_grab",
              monotonicUs());
      return;
    }
    consumer = s.consumer;
    seq = s.seq.fetch_add(1);  // reserve (monotonic across grab + WGC)
    s.emitted.fetch_add(1);
  }
  core::CapturedFrame cf;
  cf.window_id = window_id;
  cf.seq = seq;
  cf.timestamp_us = monotonicUs();
  cf.width = w;
  cf.height = h;
  cf.format = core::CaptureFrameFormat::Bgra8;
  cf.pixels = std::move(pixels->pixels);
  // Force opaque alpha: the 32bpp DIB's alpha channel is undefined,
  // the WGC B8G8R8A8 path delivers opaque content — match it (the
  // encoder's NV12 conversion ignores alpha, but a transparent first
  // frame would be a client-rendering hazard).
  for (size_t i = 3; i < cf.pixels.size(); i += 4) cf.pixels[i] = 255;
  consumer->onCapturedFrame(cf);
  char ok[128];
  std::snprintf(ok, sizeof(ok), "result=ok size=%ux%u seq=%llu", w, h,
                static_cast<unsigned long long>(seq));
  diagLog("initial_grab", window_id.c_str(), ok, monotonicUs());
}

void WgcCaptureSource::stopEscalationWorker() {
  {
    std::lock_guard<std::mutex> lk(impl_->esc_mu);
    impl_->esc_stopping.store(true);
  }
  impl_->esc_cv.notify_all();
  // The join is unbounded-by-design like every existing thread join in
  // this codebase (the un-cloak worker precedent: "a wedged
  // ShowWindow blocks shutdown exactly like every existing thread
  // join in this codebase (the liveness markers localize it)"). The
  // worker's actions are bounded in COUNT (2 foreground attempts,
  // 1 refresh) and its stage-2 call is bounded by the manager's own
  // joins (kSurfaceWorkerJoinTimeoutMs + the 10 s start wait); a
  // permanently wedged OS-internal step exposes the SAME destructor
  // exposure as the pre-existing workers — no regression.
  if (impl_->escalation_worker.joinable()) impl_->escalation_worker.join();
}

void WgcCaptureSource::surfaceWorker(Surface& s) {
  core::CaptureError err;
  bool init_ok = true;
  try {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
  } catch (...) {
    // WinRT/COM unavailable on this thread: a typed error instead of
    // an uncaught exception (std::terminate would kill the whole
    // process — the worker must never take the app down).
    init_ok = false;
  }
  err = init_ok ? startOnThread(s) : core::CaptureError::InternalError;
  {
    std::lock_guard<std::mutex> lk(s.start_mu);
    s.start_err = err;
    s.start_done = true;
  }
  s.start_cv.notify_all();

  // Structured start line (ids / size / typed token / timestamp only).
  std::string extra =
      "err=" + std::string(errorToken(err)) +
      " size=" + std::to_string(s.max_w) + "x" + std::to_string(s.max_h);
  // HI-BOX-WGC-CLOAK-FIX (H-MEDIA — additive log only, NO capture
  // behavior change): the target window's DWM cloak state. A cloaked
  // window is IsWindowVisible=TRUE but never composited (WGC: 0
  // frames — the arrived=0 defect), so future zero-delivery runs are
  // self-diagnosing from this line. Same non-blocking DWMWA_CLOAKED
  // attribute read as the shared helper (win32/windows/Win32DwmCloak,
  // the canonical implementation); kept file-local here so the
  // H-MEDIA target gains no new dependency. Unknown reads false (the
  // pre-fix semantics).
  {
    DWORD cloak = 0;
    const HRESULT cloak_hr =
        s.hwnd ? DwmGetWindowAttribute(s.hwnd, DWMWA_CLOAKED, &cloak,
                                       sizeof(cloak))
               : E_FAIL;
    extra += std::string(" cloaked=") +
             (SUCCEEDED(cloak_hr) && cloak != 0 ? "true" : "false");
  }
  diagLog("start", s.window_id.c_str(), extra.c_str(), monotonicUs());

  if (err == core::CaptureError::None && !s.stopping.load()) {
    // HI-BOX-VIDEO-FIX (H-MEDIA): the static-content frame-request
    // cadence. WGC delivers frames only on CONTENT CHANGE — a static
    // window would otherwise yield zero frames. The dedicated thread
    // (session-0: SetTimer(NULL,...) on a WinRT thread never ticks)
    // invalidates the captured window's client area at the target
    // rate — ASYNC (core::kCadenceRedrawFlags: RDW_INVALIDATE|
    // RDW_ALLCHILDREN, no RDW_UPDATENOW): the invalidate marks the
    // update region and posts WM_PAINT to the OWNING thread's queue;
    // the owner paints on its message pump (what every real
    // application does), so this thread never blocks on the captured
    // app. WGC then emits a fresh composite per content change
    // (FrameArrived — the normal path). fps_live is re-queried every
    // tick, so a client frame_rate_request re-paces the RUNNING
    // surface without a restart (0 = paused: the thread stays alive,
    // re-checking at 100 Hz, until stop).
    if (!s.stopping.load()) {
      // FIX-UWP-ZERO-FRAME-WATCHDOG: the watchdog anchor — stamped
      // here (the surface is live, the [wgc] start line is out) so the
      // first escalation threshold is measured from the session start,
      // not from the first cadence tick.
      s.watchdog_start_us = monotonicUs();
      s.cadence = std::thread([&s, this] {
        for (;;) {
          uint32_t fps = 0;
          if (s.fps_live) {
            try {
              fps = s.fps_live();
            } catch (...) {
              fps = 0;  // resolver fault → event-driven this tick
            }
          }
          // FIX-UWP-ZERO-FRAME-WATCHDOG: the zero-frame watchdog tick
          // (after the fps read and BEFORE the fps==0 branch, so it
          // also runs while the cadence is paused / event-driven — the
          // decision skips a paused cadence via the cadence_active
          // fact). The cadence thread is the deliberate host: it is
          // per-surface, alive for the whole surface lifetime, and NOT
          // a WGC callback thread (the frame handler only bumps
          // atomics). The tick is zero-work whenever the surface
          // delivered frames (one atomic load).
          watchdogTick(s, fps > 0);
          // FIX-UWP-INITIAL-COMPOSITE-GRAB: the one-shot initial-
          // composite grab tick (after the watchdog tick, same host +
          // same zero-work discipline: a surface that delivered frames
          // or already grabbed is zero-work — a few atomic loads). The
          // grab DECISION latches here (cadence thread = sole driver);
          // the grab EXECUTES on the dedicated escalation worker (stage
          // 0 — the PrintWindow call can block, the wedge class).
          initialGrabTick(s);
          if (fps == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (s.stopping.load()) break;
            continue;
          }
          if (fps > 60u) fps = 60u;  // display-refresh ceiling
          const auto step = std::chrono::microseconds(1000000u / fps);
          const auto t0 = std::chrono::steady_clock::now();
          s.frame_requests.fetch_add(1);
          // HI-BOX-NO-VIDEO-FIX-V4 (Fix 1): RDW_INVALIDATE IS REQUIRED.
          // Pre-fix the flags were RDW_UPDATENOW|RDW_ERASE with NO
          // invalidate: RDW_UPDATENOW only processes the window's
          // EXISTING update region, and a freshly painted window has
          // an EMPTY region — so no WM_PAINT followed, no content
          // changed, and WGC (content-change-driven) emitted nothing
          // but the initial composite. Live DIAG 2026-12-07: 47,003
          // cadence ticks -> exactly 1 frame; the probe's
          // production-flags phase: 204 calls ALL returned TRUE with 0
          // frames (a RedrawWindow/InvalidateRect return value is NOT
          // paint evidence). The fixed flags are
          // core::kCadenceRedrawFlags (core/cadence_redraw.hpp):
          // RDW_INVALIDATE|RDW_ALLCHILDREN, ASYNC (no RDW_UPDATENOW)
          // — the owner paints on its message pump, so this cadence
          // thread never blocks on the captured app (the sync variant
          // blocked avg 5.8 ms/max 14.7 ms per cross-thread call and
          // can block indefinitely on a non-pumping owner — a
          // teardown hazard for the cadence join). ALLCHILDREN covers
          // child controls (real apps own them; WGC needs the
          // COMPOSITE to change). Probe 2026-12-07 (wgc_probe.cpp
          // self mode — a separate thread invalidating cross-thread
          // while the owner pumps: the exact production pattern):
          // async+children 203 frames/10 s, first frame 26 ms, 39 us
          // avg/355 us max per call; baseline (no invalidation) 0
          // frames/5 s.
          RedrawWindow(s.hwnd, nullptr, nullptr,
                       static_cast<UINT>(core::kCadenceRedrawFlags));
          const auto elapsed = std::chrono::steady_clock::now() - t0;
          if (elapsed >= step) continue;  // the redraw ate the budget
          std::this_thread::sleep_for(step - elapsed);
          if (s.stopping.load()) break;
        }
      });
    }
    // HI-BOX-CLOSE-FREEZE-PHASE2: the worker's idle-wait ENTRY — the
    // worker is now parked on stop_cv, waiting for requestStop.
    // Surfaced INDEPENDENTLY of join_timeout (which only fires when a
    // joiner reaches the bounded join): if the next live run shows
    // start + worker_parked and NO teardown_stage line, requestStop
    // NEVER arrived — the block is upstream of requestStop (the
    // manager/dispatch side), NOT in the worker teardown.
    diagLog("worker_parked", s.window_id.c_str(), "", monotonicUs());
    std::unique_lock<std::mutex> lk(s.stop_mu);
    s.stop_cv.wait(lk, [&s] { return s.stopping.load(); });
  }

  // Teardown — see the Surface declaration-order contract. Join the
  // cadence thread FIRST (its RedrawWindow calls must not race session
  // teardown or window destruction), wait for an in-flight frame copy
  // (frame_mu), then revoke the frame event, then close session + pool
  // in order, then release the COM objects.
  // HI-BOX-CLOSE-SCAN-FREEZE-FIX: stage markers — surfaced ONLY in
  // the join_timeout line (one per wedge event); they localize a
  // wedged teardown step without adding per-stop log lines.
  // HI-BOX-CLOSE-FREEZE-PHASE2: ALSO surfaced per transition as a
  // [wgc] teardown_stage line (~6 lines per capture session —
  // bounded): the phase-1 markers only surfaced in the join_timeout
  // line, which NEVER fired in the 2026-12-10 wedge (no joiner
  // reached the bounded join) — the worker's parked/wedged step was
  // then invisible. The stage line now localizes ANY wedge step
  // independently of the join path.
  s.teardown_stage.store("cadence_join");
  diagLog("teardown_stage", s.window_id.c_str(), "cadence_join",
          monotonicUs());
  if (s.cadence.joinable()) s.cadence.join();
  s.teardown_stage.store("frame_wait");
  diagLog("teardown_stage", s.window_id.c_str(), "frame_wait",
          monotonicUs());
  {
    std::lock_guard<std::mutex> lk(s.frame_mu);
  }
  s.teardown_stage.store("event_detach");
  diagLog("teardown_stage", s.window_id.c_str(), "event_detach",
          monotonicUs());
  if (s.frame_token) {
    try {
      s.pool.FrameArrived(s.frame_token);  // token overload = detach
    } catch (...) {
    }
    s.frame_token = {};
  }
  s.teardown_stage.store("session_close");
  diagLog("teardown_stage", s.window_id.c_str(), "session_close",
          monotonicUs());
  if (s.session) {
    try {
      s.session.Close();
    } catch (...) {
    }
    s.session = nullptr;
  }
  s.teardown_stage.store("pool_close");
  diagLog("teardown_stage", s.window_id.c_str(), "pool_close",
          monotonicUs());
  if (s.pool) {
    try {
      s.pool.Close();
    } catch (...) {
    }
    s.pool = nullptr;
  }
  s.item = nullptr;
  s.staging = nullptr;
  s.ctx = nullptr;
  s.device = nullptr;
  s.consumer = nullptr;
  // Structured stop line: the full per-stage counter table (counts only
  // — the first zero-count stage locates where frame flow stopped).
  {
    char line[352];
    std::snprintf(line, sizeof(line),
                  "err=%s size=%lux%lu arrived=%llu wait_ok=%llu null=%lu "
                  "size_skip=%llu qi_fail=%llu copy_fail=%llu emitted=%llu "
                  "handler_err=%llu frame_req=%llu",
                  errorToken(s.start_err),
                  static_cast<unsigned long>(s.max_w),
                  static_cast<unsigned long>(s.max_h),
                  static_cast<unsigned long long>(s.frames_arrived.load()),
                  static_cast<unsigned long long>(s.frames_wait_returned.load()),
                  static_cast<unsigned long>(s.null_frames.load()),
                  static_cast<unsigned long long>(s.size_skips.load()),
                  static_cast<unsigned long long>(s.qi_failures.load()),
                  static_cast<unsigned long long>(s.copy_failures.load()),
                  static_cast<unsigned long long>(s.emitted.load()),
                  static_cast<unsigned long long>(s.handler_errors.load()),
                  static_cast<unsigned long long>(s.frame_requests.load()));
    diagLog("stop", s.window_id.c_str(), line, monotonicUs());
  }
  s.teardown_stage.store("couninitialize");
  diagLog("teardown_stage", s.window_id.c_str(), "couninitialize",
          monotonicUs());
  ::CoUninitialize();
  // HI-BOX-CLOSE-SCAN-FREEZE-FIX: the worker's LAST act — the exit
  // handshake joinWorkerBounded waits on (mirrors
  // CaptureSessionManager::joinAndRelease / worker_exited). Under
  // stop_mu with the cv notify — the lost-wakeup discipline (an
  // unlocked notify can be lost in the waiter's predicate-check ->
  // block window). After this the thread function returns; a joiner
  // that timed out before this point has detached + leaked the
  // Surface (it stays alive for this handshake — harmless).
  {
    std::lock_guard<std::mutex> lk(s.stop_mu);
    s.worker_exited = true;
    s.stop_cv.notify_all();
  }
  // HI-BOX-WGC-THREAD-FIX (0xc0000409): NO self-erase here. The former
  // self-erase block ran ~Surface() ON THIS THREAD, destroying the
  // `worker` member (LAST-declared => destroyed FIRST) while it was
  // still joinable — it is this very thread => std::thread::~thread on
  // a joinable thread => std::terminate => abort => __fastfail.
  // Reclaim is the map owners' job: they move the surface OUT of
  // impl_->surfaces BEFORE join + delete on a safe (non-worker)
  // thread — startSurface retirement / timeout / failure, stopSurface,
  // ~WgcCaptureSource. A mid-frame handler error is reported via
  // reportOnce (error_stopping) so the manager recreates the surface;
  // nothing is left unreclaimed.
}

// ------------------------------------------------------ public API

core::CaptureError WgcCaptureSource::startSurface(
    const core::CaptureSurfaceRequest& req, core::IFrameConsumer& consumer) {
  using core::CaptureError;
  const CaptureError consent = consentGate();
  if (consent != CaptureError::None) return consent;
  const HWND hwnd = ParseHwndToken(req.hwnd);
  if (!hwnd) return CaptureError::SourceUnavailable;
  if (!IsWindow(hwnd)) return CaptureError::SourceClosed;

  auto surface = std::make_unique<Surface>();
  surface->window_id = req.window_id;
  surface->hwnd = hwnd;
  surface->max_w = req.width_px;
  surface->max_h = req.height_px;
  surface->consumer = &consumer;
  // HI-BOX-VIDEO-FIX (H-MEDIA): the static-content frame-request
  // cadence (the dedicated-thread forced-redraw tick). The live
  // callback re-queries the frame-rate service every tick; a request
  // that carries only the static value (no live callback) gets a
  // fixed-rate fallback.
  {
    std::function<uint32_t()> fps_fn = req.frame_request_fps_live;
    if (!fps_fn && req.frame_request_fps > 0) {
      const uint32_t fixed = req.frame_request_fps;
      fps_fn = [fixed]() -> uint32_t { return fixed; };
    }
    surface->fps_live = std::move(fps_fn);
  }
  Surface* raw = surface.get();

  std::unique_ptr<Surface> retired;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->surfaces.find(req.window_id);
    if (it != impl_->surfaces.end()) {
      retired = std::move(it->second);
      impl_->surfaces.erase(it);
      retired->requestStop();
    }
    impl_->surfaces.emplace(req.window_id, std::move(surface));
  }
  raw->worker = std::thread([this, raw] { surfaceWorker(*raw); });
  if (retired) {
    // HI-BOX-CLOSE-SCAN-FREEZE-FIX: bounded join — the recreate path
    // runs on the same window-source hook-thread class as
    // stopSurface (and on the frame-handler thread via the
    // SourceClosed restart), so a wedged OLD worker must not freeze
    // the caller: leak it instead. The old surface is fully gone
    // (worker joined) or leaked before this returns.
    if (!joinWorkerBounded(*retired, "retire"))
      leakSurface(std::move(retired));
  }

  // Bounded wait for the start result (item/device/pool/session +
  // StartCapture; normally well under a second).
  std::unique_lock<std::mutex> lk(raw->start_mu);
  const bool done = raw->start_cv.wait_for(
      lk, std::chrono::seconds(10),
      [&raw] { return raw->start_done.load(); });
  if (!done) {
    raw->requestStop();
    lk.unlock();
    if (!joinWorkerBounded(*raw, "start_timeout")) {
      // Wedged inside startOnThread: detach + bounded leak — the
      // stuck worker references the Surface (destroying it under the
      // worker is the UAF class), so the map entry moves to the
      // leak holder instead of being erased.
      std::unique_ptr<Surface> stuck;
      {
        std::lock_guard<std::mutex> mu(impl_->mu);
        auto it = impl_->surfaces.find(raw->window_id);
        if (it != impl_->surfaces.end() && it->second.get() == raw) {
          stuck = std::move(it->second);
          impl_->surfaces.erase(it);
        }
      }
      if (stuck) leakSurface(std::move(stuck));
      return CaptureError::InternalError;
    }
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->surfaces.find(raw->window_id);
    if (it != impl_->surfaces.end() && it->second.get() == raw) {
      impl_->surfaces.erase(it);
    }
    return CaptureError::InternalError;
  }
  const CaptureError err = raw->start_err;
  lk.unlock();
  if (err != CaptureError::None) {
    raw->requestStop();
    if (!joinWorkerBounded(*raw, "start_error")) {
      // Wedged in teardown after a failed start: detach + bounded
      // leak (same ownership rule as the start_timeout path — the
      // map entry moves to the leak holder, never destroyed under
      // the live worker).
      std::unique_ptr<Surface> stuck;
      {
        std::lock_guard<std::mutex> mu(impl_->mu);
        auto it = impl_->surfaces.find(raw->window_id);
        if (it != impl_->surfaces.end() && it->second.get() == raw) {
          stuck = std::move(it->second);
          impl_->surfaces.erase(it);
        }
      }
      if (stuck) leakSurface(std::move(stuck));
      return err;
    }
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->surfaces.find(raw->window_id);
    if (it != impl_->surfaces.end() && it->second.get() == raw) {
      impl_->surfaces.erase(it);
    }
    return err;
  }
  return CaptureError::None;
}

core::CaptureError WgcCaptureSource::stopSurface(
    const std::string& window_id) {
  // HI-BOX-CLOSE-FREEZE-PHASE2: entry marker — proves the teardown
  // caller reached the adapter (the 2026-12-10 wedge NEVER got here:
  // the block was UPSTREAM, so no [wgc] line at all was written).
  // Logged BEFORE the impl_->mu acquisition: this line present with no
  // follow-up localizes a block on the map mutex / requestStop / the
  // bounded join; its ABSENCE (with the manager's
  // capture.unshare_queued present in host.log) localizes the block
  // between the manager queue and the adapter.
  diagLog("stop_enter", window_id.c_str(), "", monotonicUs());
  // FIX-UWP-ZERO-FRAME-WATCHDOG: clear the per-window watchdog state —
  // a public stop ENDS this capture session; a future re-share (and
  // the geometry-driven restart, which re-enters through here) is a
  // NEW session and re-arms the watchdog. NOTE the deliberate
  // asymmetry: the stage-2 refresh's internal retire (inside
  // startSurface) does NOT come through here — the escalation sequence
  // survives the refresh it triggered (it must never re-arm itself
  // through its own remedy). watchdog_mu is taken alone (never nested
  // with impl_->mu — no lock-order interaction).
  {
    std::lock_guard<std::mutex> lk(impl_->watchdog_mu);
    impl_->watchdog_states.erase(window_id);
  }
  std::unique_ptr<Surface> victim;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->surfaces.find(window_id);
    if (it == impl_->surfaces.end()) return core::CaptureError::None;
    victim = std::move(it->second);
    impl_->surfaces.erase(it);
  }
  victim->requestStop();
  // HI-BOX-CLOSE-SCAN-FREEZE-FIX: bounded join — in production this
  // runs on the window-source hook thread (registry Remove ->
  // onRegistryNotification -> unshareWindow -> stopSurface). The
  // pre-fix UNBOUNDED worker.join() froze the hook thread for good
  // whenever the WGC worker's teardown wedged (2026-12-10 live
  // evidence: [wgc] start with NO stop line ever, media_stats frozen
  // at streams=1, scanner silent — no window_remove, no re-share).
  // On timeout the surface is leaked (bounded-leak model) and the
  // caller is released within the bound, so the manager's teardown
  // (joinAndRelease -> map erase -> streams->0) and the emitter's
  // window_remove still run.
  if (!joinWorkerBounded(*victim, "stop")) leakSurface(std::move(victim));
  return core::CaptureError::None;
}

bool WgcCaptureSource::isRunning(const std::string& window_id) const {
  std::lock_guard<std::mutex> mu(impl_->mu);
  auto it = impl_->surfaces.find(window_id);
  return it != impl_->surfaces.end() && it->second->start_done.load() &&
         !it->second->stopping.load() &&
         it->second->start_err == core::CaptureError::None;
}

size_t WgcCaptureSource::surfaceCount() const {
  std::lock_guard<std::mutex> mu(impl_->mu);
  return impl_->surfaces.size();
}

bool WgcCaptureSource::frameStats(const std::string& window_id,
                                  FrameStats& out) const {
  std::lock_guard<std::mutex> mu(impl_->mu);
  auto it = impl_->surfaces.find(window_id);
  if (it == impl_->surfaces.end()) return false;
  const Surface& s = *it->second;
  out.frames_arrived = s.frames_arrived.load();
  out.frames_wait_returned = s.frames_wait_returned.load();
  out.null_frames = s.null_frames.load();
  out.size_skips = s.size_skips.load();
  out.qi_failures = s.qi_failures.load();
  out.copy_failures = s.copy_failures.load();
  out.emitted = s.emitted.load();
  out.handler_errors = s.handler_errors.load();
  out.frame_requests = s.frame_requests.load();
  return true;
}

}  // namespace remotewindows::win32
