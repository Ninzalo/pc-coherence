#ifndef RWH_WIN32_CAPTURE_WGCCAPTURESOURCE_HPP
#define RWH_WIN32_CAPTURE_WGCCAPTURESOURCE_HPP

// WIN32 ONLY (RW-H-011 Stage 2, H-MEDIA). Windows.Graphics.Capture
// implementation of the portable core::ICaptureSurfaceSource seam
// (core/capture_source.hpp). Compiles only on Windows; NOT RUN on macOS
// by design (root AGENTS.md: Win32 targets do not compile there).
//
// Doc-check 2026-11-27 — Microsoft Learn (learn.microsoft.com) plus
// the installed Windows SDK 10.0.26100.0 headers (cppwinrt
// v2.0.250303.5), verified on the build runner AND probe-verified on
// the runner OS build:
//   * Item from HWND: IGraphicsCaptureItemInterop::CreateForWindow
//     (Win10 1903+; interface uuid 3628E81B-3CAC-4C60-B7F4-
//     23CE0E0C3356, um/Windows.Graphics.Capture.Interop.h; factory
//     obtained via winrt::get_activation_factory<GraphicsCaptureItem,
//     IGraphicsCaptureItemInterop>). The
//     TryCreateFromWindowId(DWM window id) route is DEAD on the
//     26100-era OS build: no DWM attribute in 1..64 (probed against
//     Progman, other composited windows, and own windows) returns a
//     nonzero window id — DwmGetWindowAttribute yields S_OK + 0 — so
//     TryCreateFromWindowId can only get WindowId{0} and fails.
//     CreateForWindow needs no DWM id and was probe-verified
//     end-to-end (item creation + live frames in the interactive
//     session).
//   * Direct3D11CaptureFramePool::CreateFreeThreaded(IDirect3DDevice,
//     DirectXPixelFormat, Int32 maxFrames, SizeInt32 maxDimension) —
//     Win10 1809 (17763)+; FrameArrived is raised on the pool's internal
//     worker thread (no message pump / DispatcherQueue needed). The
//     projected IDirect3DDevice is NOT obtainable by QI (26100:
//     E_NOINTERFACE — it is an IInspectable-based projected type);
//     it comes from the CreateDirect3D11DeviceFromDXGIDevice factory
//     (um/Windows.Graphics.DirectX.Direct3D11.Interop.h) — see the
//     .cpp notes.
//   * GraphicsCaptureSession: CreateCaptureSession(item),
//     IsBorderRequired (1809+), StartCapture(), Close(). NOTE: in
//     SDK 26100's C++/WinRT projection the session Closed event
//     (GraphicsCaptureSessionClosedReason) and the item Closed event
//     are NOT exposed — a vanished source is detected via consecutive
//     TryGetNextFrame()==nullptr (30×) → SourceClosed; the registry's
//     destroy news remains the primary teardown driver.
//   * Frames: Direct3D11CaptureFrame::Surface() (this SDK's projection
//     name; ABI get_Surface) returns
//     Windows::Graphics::DirectX::Direct3D11::IDirect3DSurface — in
//     SDK 26100 a projected IInspectable-based interface (Description()
//     only; the raw COM GetBuffer is gone from the um interop header),
//     so the D3D11 texture is obtained via
//     IDirect3DDxgiInterfaceAccess::GetInterface (the documented WGC
//     pixel path). Correct pixel dimensions at any DPI (physical
//     pixels; the request geometry is physical client size × window
//     DPI scale).
//   * Consent (mandatory gate): GraphicsCaptureAccess.RequestAccessAsync(
//     GraphicsCaptureAccessKind::Programmatic) →
//     IAsyncOperation<AppCapabilityAccessStatus> — Win10 2104 (20348)+.
//     The Borderless kind needs the packaged
//     "graphicsCaptureWithoutBorder" capability (N/A for this desktop
//     host). NOTE: "IsUserConsentGranted" is NOT a documented API (both
//     candidate Learn pages 404 on 2026-11-27); RequestAccessAsync is
//     the documented consent path. The request may present a one-time OS
//     consent prompt (a USER ACTION — a human at the PC), so the adapter
//     polls the operation status only a bounded 2 s and, if the answer
//     is not Granted, returns ConsentRequired instead of starting a
//     capture. It NEVER waits indefinitely on the prompt.
//   * Minimized/occluded: WGC simply stops delivering frames (no
//     event); the portable manager drives the pause/resume policy and
//     the resume path restarts the surface (fresh frames + IDR).
//
// Pixel path (documented choice): each WGC D3D11 frame (B8G8R8A8 UNORM)
// is copied through a bounded D3D11 STAGING texture (CPU_ACCESS_READ)
// to a tight CPU BGRA8 buffer (CapturedFrame::pixels). The portable
// encoder seam (core::IVideoEncoder) takes CPU pixels; the media core
// has NO D3D11 encoder input path yet (no H.264 encoder exists in the
// tree — ADR-0007 video pipeline not yet integrated), so a zero-copy
// GPU→encoder path is impossible until the real encoder backend lands
// (cross-owner follow-up, filed in the RW-H-011 report). No
// full-screen GPU readback is done — only the per-window frame, and
// only the rows of the actual frame size (row pitch handled).
//
// hwnd token: the portable core carries the registry's opaque HWND
// token; the Win32 token format is "0x%llX" (win32/windows/
// Win32WindowSource.cpp HwndKeyImpl) and is parsed back here.

#ifdef _WIN32

#include <atomic>
#include <cstdint>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "core/capture_source.hpp"

namespace remotewindows::win32 {

// Windows.Graphics.Capture adapter for the portable capture pipeline.
// One instance may run any number of per-window surfaces concurrently;
// each surface owns its own GraphicsCaptureItem + free-threaded D3D11
// frame pool + capture session + worker thread (FR-03/FR-04
// independence: one dead or slow surface never affects the others).
//
// Thread-safety: startSurface/stopSurface/isRunning may be called from
// any thread; frames and error reports arrive on WGC-internal threads.
// The class is NOT copyable and must outlive the pipeline that uses it.
class WgcCaptureSource : public core::ICaptureSurfaceSource {
 public:
  WgcCaptureSource();
  ~WgcCaptureSource() override;
  WgcCaptureSource(const WgcCaptureSource&) = delete;
  WgcCaptureSource& operator=(const WgcCaptureSource&) = delete;

  // core::ICaptureSurfaceSource
  core::CaptureError startSurface(const core::CaptureSurfaceRequest& req,
                                  core::IFrameConsumer& consumer) override;
  core::CaptureError stopSurface(const std::string& window_id) override;
  bool isRunning(const std::string& window_id) const override;

  // Number of live surfaces (leak check in tests / host).
  size_t surfaceCount() const;

  // RW-H-011b: per-stage frame-path counters (permanent diagnostics).
  // One row per stage of the adapter's frame path (pool event → drain →
  // size check → QI/GetInterface → staging copy → emission). Reading
  // the table (adapter + manager metrics + encoder/sink counts) locates
  // the first zero-count stage when a surface delivers no frames.
  // Structured values only: COUNTS — never pixels or window contents.
  struct FrameStats {
    uint64_t frames_arrived = 0;      // FrameArrived handler entered
    uint64_t frames_wait_returned = 0;  // TryGetNextFrame() returned a frame
    uint64_t null_frames = 0;         // TryGetNextFrame() returned null
    uint64_t size_skips = 0;          // size invalid / beyond pool max
    uint64_t qi_failures = 0;         // QI / GetInterface failure
    uint64_t copy_failures = 0;       // staging create / copy / map failure
    uint64_t emitted = 0;             // onCapturedFrame() invoked
    uint64_t handler_errors = 0;      // exceptions in the frame handler
    uint64_t frame_requests = 0;      // HI-BOX-VIDEO-FIX: periodic
                                      // static-content frame requests
                                      // fired by the redraw cadence
                                      // (0 when no cadence configured)
  };
  // Returns false when no (live) surface exists for window_id.
  bool frameStats(const std::string& window_id, FrameStats& out) const;

  // FIX-UWP-ZERO-FRAME-WATCHDOG (H-MEDIA, 2026-12-13): stop the
  // dedicated zero-frame escalation worker (idempotent). The app layer
  // calls this in run()'s EXPLICIT teardown sequence — BEFORE the
  // capture manager is destroyed — so no stage-2 escalation can call
  // into a dying consumer (the ~WgcCaptureSource backstop runs it too,
  // but only after the surface sweep; the explicit call is the one
  // that guarantees the manager's lifetime). Bounded in COUNT (see
  // the .cpp); the join itself follows every existing thread-join
  // precedent in this codebase (a wedged OS-internal step blocks
  // shutdown exactly like the pre-existing workers — no regression).
  void stopEscalationWorker();

 private:
  struct Surface;  // per-window WGC state (defined in the .cpp)
  struct Impl;
  std::unique_ptr<Impl> impl_;

  // Process-level consent gate: Granted is cached (stable for the
  // process lifetime); non-Granted results are re-checked on each start
  // attempt (the user may grant consent later). Bounded wait — the
  // OS prompt is a user action, never a hang.
  core::CaptureError consentGate();
  // Worker-thread body: create the WGC objects, start the session, wait
  // for stop, tear down, self-erase from the surface map.
  void surfaceWorker(Surface& s);
  // WGC setup on the worker thread (item/device/pool/session/start).
  core::CaptureError startOnThread(Surface& s);
  // Report a source failure to the consumer at most once per surface.
  void reportOnce(Surface& s, core::CaptureError error);
  // HI-BOX-CLOSE-SCAN-FREEZE-FIX: bounded surface-worker join +
  // leak. joinWorkerBounded waits for the worker's exit handshake
  // (worker_exited, set under stop_mu as the worker's LAST act) with
  // a bound (kSurfaceWorkerJoinTimeoutMs, mirroring the manager's
  // worker_join_timeout_ms) instead of an unbounded join(); on
  // timeout it DETACHES and returns false — the caller must then
  // leakSurface() the surface (bounded-leak model, mirrors
  // CaptureSessionManager::leakSessionEntry: the wedged worker
  // references the Surface, so it must NEVER be destroyed under it).
  // The pre-fix unbounded joins on the window-source hook thread
  // were the close-phase pipeline freeze (2026-12-10: a single clean
  // close_app -> window destroy -> scanner silent forever, dead
  // stream never unregistered, [wgc] session leaked).
  bool joinWorkerBounded(Surface& s, const char* join_site);
  void leakSurface(std::unique_ptr<Surface>&& v);

  // FIX-UWP-ZERO-FRAME-WATCHDOG: the zero-frame watchdog. The cadence
  // thread DECIDES (watchdogTick — cheap, non-blocking, zero-work when
  // arrived>=1; the portable decision lives in
  // core/zero_frame_watchdog.hpp, fake-clock testable) and HANDS OFF
  // via a bounded queue; the dedicated escalation worker EXECUTES (the
  // Win32 foreground calls and the stage-2 consumer call can block on
  // a hung owner — the wedge class — so they NEVER run on the cadence
  // thread; the app layer's un-cloak-worker precedent). Stage 1 =
  // stronger re-activation (AttachThreadInput+SetForegroundWindow, the
  // un-cloak precedent's escalation); stage 2 = capture-session refresh
  // through the EXISTING bounded recycle path (the manager's
  // SourceClosed coalesced recreate). Thread-safety: the per-window
  // state machine is SINGLE-THREADED BY DESIGN — the cadence thread is
  // its sole driver; watchdog_mu only guards the map structure.
  void watchdogTick(Surface& s, bool cadence_active);
  void escalationWorkerLoop();
  void runStage1ReActivate(const std::string& window_id);
  void runStage2Refresh(const std::string& window_id);
  // FIX-UWP-INITIAL-COMPOSITE-GRAB: the one-shot initial-composite
  // grab. The cadence thread DECIDES (initialGrabTick — cheap,
  // non-blocking, zero-work when arrived>=1 or already grabbed; the
  // portable decision lives in core/initial_composite_grab.hpp,
  // fake-clock testable) and HANDS OFF via the SAME bounded escalation
  // queue (stage 0); the dedicated escalation worker EXECUTES (the
  // PrintWindow composition grab can block on a hung DWM — the wedge
  // class — so it NEVER runs on the cadence thread). A background-
  // launched UWP window composites EXACTLY ONCE then suspends; WGC
  // (content-change-driven) delivers arrived=0, so the grab feeds the
  // window's current composition content into the existing
  // capture->encode->stream path as the first frame (NO protocol
  // change). The grab is one-shot per surface generation (latched) and
  // fires ONLY while arrived==0 (classic streaming unchanged).
  void initialGrabTick(Surface& s);
  void runInitialGrab(const std::string& window_id);
};

}  // namespace remotewindows::win32

#endif  // _WIN32
#endif  // RWH_WIN32_CAPTURE_WGCCAPTURESOURCE_HPP
