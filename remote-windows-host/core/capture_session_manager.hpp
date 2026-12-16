
#ifndef RWH_CORE_CAPTURE_SESSION_MANAGER_HPP
#define RWH_CORE_CAPTURE_SESSION_MANAGER_HPP

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/capture_encoder.hpp"
#include "core/capture_gate.hpp"
#include "core/capture_source.hpp"
#include "core/fps_policy.hpp"
#include "core/window_registry.hpp"

namespace remotewindows::core {

// Per-session encoded-frame sink (defined in the .cpp): updates the
// session metrics, then forwards to the app-layer IEncodedFrameConsumer.
struct CountingSink;

// RW-H-011 (H-MEDIA, FR-03/FR-04/FR-06 excerpt): the per-window
// capture-session pipeline.
//
// REGISTRY INTEGRATION (real WindowRegistry, core/window_registry.hpp):
// the registry is notification-RETURNING — applyEvent()/reconcile()
// yield std::vector<RegistryNotification>; it has no observer
// registration (that interface does not exist and the registry files
// are read-only for this task). The app layer (H-FOUND) therefore
// forwards every registry notification it receives to
// onRegistryNotification(s). The policy implemented on that stream:
//
//  * Announce / Reannounce — an IndependentTopLevel surface belonging
//    to an application session that is ALREADY SHARED (any role, ANY
//    pid: session correlation comes from the registry, ADR-0006) is
//    captured AUTOMATICALLY — no manual request (FR-03 auto-share,
//    FR-04: auxiliary windows need no separate share action).
//    ChildControl surfaces are never captured (their pixels are inside
//    the parent surface — no duplicate stream).
//  * Update (geometry: width/height/dpi scale changed) — the session is
//    RECREATED (stop + start with the new geometry, IDR on restart).
//    Position-only moves do NOT recreate (WGC tracks the window).
//    Rapid resize updates are coalesced (recreate_coalesce_ms).
//  * Update (minimized) — configurable policy: Pause (default) stops
//    the surface; restore restarts it with a fresh frame request + IDR.
//    LowFps keeps the surface running and throttles encoding to
//    minimize_low_fps via core::FpsGate (frames the gate rejects are
//    counted as dropped, never queued).
//  * Remove (closed / unavailable) — stops and releases ONLY that
//    session (FR-04: a dialog closing must not stop the parent stream).
//  * SourceClosed (adapter, async via IFrameConsumer) — the session is
//    marked Ended and the adapter surface is recreated (bounded
//    attempts), IDR on the restart path; other sessions are untouched.
//  * Parent retention: no session ever stops or recreates another
//    session. A dialog's whole lifecycle (auto-start, pause, close)
//    leaves the parent session running.
//
// ENCODING (RW-H-007 integration): gated frames are encoded by a
// PER-SESSION IVideoEncoder (created via IVideoEncoderFactory) into
// IEncodedFrameConsumer. IDR is requested at session start, after
// recreation, and after minimize-resume. The RW-H-007 media core has no
// H.264 encoder backend yet (ADR-0007: proposed) — see
// core/capture_encoder.hpp; the seam contract is what this pipeline
// uses and tests.
//
// THreading: every public method is thread-safe. The registry hook
// thread calls onRegistryNotification(s); adapter threads call the
// IFrameConsumer callbacks; the app thread calls share/unshare; metrics
// may be read at any time.

enum class MinimizePolicy {
  Pause,   // stop the surface while minimized (default)
  LowFps,  // keep the surface running, encode at minimize_low_fps
};

enum class CaptureSessionState {
  Inactive,  // no session for this window_id
  Running,   // surface running, frames being encoded
  Paused,    // minimized with the Pause policy: surface stopped
  Ended,     // source closed; pending registry-driven recreation
};

// Per-session metrics (FR-06: FPS/bitrate/queue-depth/dropped-frames
// tracking — the later STREAM_STATUS / PERFORMANCE_STATS surface reads
// these). Counters are cumulative for the window_id's lifetime in this
// manager; queue_depth / last_frame_ts are live.
struct CaptureSessionMetrics {
  CaptureSessionState state = CaptureSessionState::Inactive;
  uint32_t width_px = 0;
  uint32_t height_px = 0;
  uint32_t dpi_scale_percent = 100;
  bool minimized = false;
  bool auto_shared = false;    // started by the auto-share policy
  uint32_t fps_target = 0;     // active encode fps target (0 = unthrottled)
  uint64_t frames_received = 0;  // source frames accepted at the gate
  uint64_t frames_delivered = 0; // encoded frames handed to the sink
  uint64_t frames_dropped = 0;   // obsolete-evictions + throttle drops
  size_t queue_depth = 0;        // live
  size_t queue_max_depth = 0;    // fixed bound
  uint64_t last_frame_ts_us = 0; // last source frame timestamp
  uint64_t error_count = 0;      // source errors + encoder failures
  uint64_t keyframe_requests = 0;  // IDR requests issued (start/recreate/resume/gap-resync)
  uint64_t surface_starts = 0;   // adapter startSurface successes
  uint64_t last_recreate_ts_us = 0;
};

struct CaptureManagerConfig {
  // Fixed max depth of each session's pre-encode frame queue.
  size_t queue_depth = 8;
  // Minimized-window behavior (default: pause).
  MinimizePolicy minimize_policy = MinimizePolicy::Pause;
  // Encode fps while minimized under the LowFps policy.
  uint32_t minimize_low_fps = 5;
  // Static fps hint passed to encoder start (client-driven dynamic FPS
  // policy is FR-09 — a later task).
  uint32_t fps_hint = 30;
  // Ignore further geometry-change recreations for this long after the
  // last one (coalesce interactive resize; FR-06).
  uint32_t recreate_coalesce_ms = 250;
  // Max adapter-surface recreation attempts after a SourceClosed before
  // the session stays Ended (a later registry notification can retry).
  uint32_t max_recreate_attempts = 3;
  // HI-BOX-WEDGE-ENCODER-FIX (#3): mid-stream encoder-stall watchdog.
  // The in-box software H264 encoder hard-stalls mid stream (input
  // accepted, no output, no MEError — measured live 2026-12-08/09:
  // delivered_fps=0.0 for minutes while media_stats kept logging).
  // Detection existed ONLY at stop() time (h264_encoder_mf.cpp
  // encoder_wedged_leaked), so recovery was purely external (client
  // gap-resync keyframe request) and a stalled stream stayed frozen
  // until a user poked it. The worker now watches for "frames fed but
  // nothing encoded back" and recycles the encoder proactively
  // (requestKeyframe == full recycle on the paced wrapper). 0 disables
  // the watchdog. Default matches the stop()-time wedge threshold
  // (10 s) — a healthy encoder always emits inside a window at the
  // production cadence (V4 idle pump, V5 sync feed).
  uint32_t encoder_stall_watchdog_ms = 10000;
  // Recycle-loop bound: each recycle leaks one COM set under the
  // bounded-leak model (a used MFT can never be safely released
  // again — SEH 0xc0000005 measured 2026-12-01), and each recycle is
  // exactly the churn that feeds the scanner wedge. The session is
  // ended with an encoder_recycle_exhausted error instead of leaking
  // forever when EITHER bound trips: `encoder_recycle_max` recycles
  // inside `encoder_recycle_window_ms` (the fast-cadence leak-rate
  // bound), OR `encoder_recycle_max` CONSECUTIVE recycles
  // that did NOT restore delivery (HI-BOX-REVERT6-AND-LIVELOCK: the
  // window bound alone is UNREACHABLE at the production cadence — a
  // ~30 s drainLocked per recycle makes 3 recycles span > the window,
  // so exhaustion never fired and the session zombified).
  // HI-BOX-HOST-MEM-LEAK (P0): the WINDOW bound counts recycles from
  // EVERY trigger — watchdog (checkEncoderStall) AND the
  // keyframe_pending path (client/gap-driven recycles). Pre-fix the
  // keyframe path bypassed the bound entirely: the 2026-12-10 live
  // sweep's self-sustaining gap-episode loop recycled ~25x/min
  // FOREVER (measured 2.27 GB/min private-commit growth, ~93 MB +
  // ~14 threads per leaked MFT generation). The consecutive-UNRECOVERED
  // bound stays watchdog-only (keyframe recycles on a healthy stream
  // recover immediately — the window bound is the leak-rate bound).
  uint32_t encoder_recycle_max = 3;
  uint32_t encoder_recycle_window_ms = 60000;
  // HI-BOX-WEDGE-ENCODER-FIX (#1) teardown bound: the manager worker
  // join is TIME-BOUNDED. A worker stuck inside a hard-stalled MFT
  // call (the encoder_wedged_leaked class) used to block the calling —
  // scanner/hook — thread FOREVER via joinAndRelease, freezing the
  // whole window pipeline (recurred 2026-12-08). On timeout the
  // session is LEAKED (bounded-leak model, same class as the wedged
  // MFT) and the teardown returns. 0 = wait forever (never in
  // production).
  uint32_t worker_join_timeout_ms = 5000;
  // HI-BOX-VIDEO-FIX (H-MEDIA): optional per-window periodic frame-
  // REQUEST target resolver (the app wires the FrameRateService).
  // Returns the window's active frame-rate target for the static-
  // content frame-request cadence carried in
  // CaptureSurfaceRequest::frame_request_fps (0 = paused / event-
  // driven only). Null = no resolver (static event-driven capture —
  // the pre-HI-BOX-VIDEO-FIX behavior; test fakes are unaffected).
  std::function<uint32_t(const std::string&)> fps_target_resolver = nullptr;
};

// HI-BOX-VIDEO-FIX (H-MEDIA): the EXPLICIT-SHARE GATE — the single
// testable decision behind the app layer's shareWindow() attempts
// (app/AppController.cpp ProductionWindowSink). True for the registry
// notifications that should trigger an explicit share attempt:
//   * Announce / Reannounce — the first-sight path (unchanged from the
//     pre-HI-BOX-VIDEO-FIX gate: session-correlated, visible, not
//     minimized, independently rendered);
//   * Update — visibility/state transitions. A window created hidden
//     or minimized is announced to the client WITHOUT a capture
//     session (the gate was false at Announce time — the announce
//     carries no visibility gate, so the client creates a video window
//     for it); the later hidden→visible or minimize→restore transition
//     (event-driven, or a ~2 s reconciliation scan correcting a missed
//     event) must re-run the gate so the window finally gets shared
//     (the UGREEN-NAS pattern: announced hidden, shown later,
//     permanently blank on the client, zero capture events in the log).
// The manager's own Update policy (pause/resume/recreate, including
// its bounded recreation) is untouched: the app layer additionally
// skips the Update share for windows that already have a session
// (isShared), so this gate never shadows it. shareWindow() itself
// stays idempotent for already-shared windows (startSession early
// return on unchanged geometry).
inline bool explicitShareGate(const RegistryNotification& n) {
  if (n.kind != RegistryNotificationKind::Announce &&
      n.kind != RegistryNotificationKind::Reannounce &&
      n.kind != RegistryNotificationKind::Update)
    return false;
  const WindowRecord& r = n.record;
  return !r.app_session_id.empty() && r.visible && !r.minimized &&
         requiresOwnCaptureSurface(r);
}

// HI-BOX-NO-VIDEO-FIX-V3 (Fix 2): WHY explicitShareGate returned false
// — the stable rejection token the app layer logs (host.log) when the
// gate rejects a notification. RANK 3 of the 2026-12-07 DIAG: the
// hidden-helper anchor was rejected on visible=false with ZERO log
// signature, so "capture never starts" was undiagnosable from the log.
// Returns "" when the gate PASSES, else the FIRST failed condition in
// the gate's evaluation order:
//   "wrong_kind"     — not an Announce/Reannounce/Update (e.g. Remove)
//   "session_empty"  — record carries no app_session_id (ADR-0006:
//                      PID alone never associates; the window is not a
//                      session member and must not be captured)
//   "not_visible"    — IsWindowVisible == false (the V3 anchor case)
//   "minimized"      — IsIconic (the manager's minimize policy owns it)
//   "not_own_surface"— not an independently-rendered top level
// The token is a structured identifier only — never window contents.
// The two decisions NEVER disagree (test: full kind x state matrix).
inline const char* explicitShareGateRejection(const RegistryNotification& n) {
  if (n.kind != RegistryNotificationKind::Announce &&
      n.kind != RegistryNotificationKind::Reannounce &&
      n.kind != RegistryNotificationKind::Update)
    return "wrong_kind";
  const WindowRecord& r = n.record;
  // Same evaluation order as explicitShareGate — the FIRST failed
  // condition wins (so the token names the condition the gate would
  // have short-circuited on).
  if (r.app_session_id.empty()) return "session_empty";
  if (!r.visible) return "not_visible";
  if (r.minimized) return "minimized";
  if (!requiresOwnCaptureSurface(r)) return "not_own_surface";
  return "";  // the gate passes — no rejection
}

class CaptureSessionManager : public IFrameConsumer {
 public:
  // `source` / `encoder_factory` / `encoded_sink` must outlive the
  // manager. The manager is the IFrameConsumer the source delivers to.
  CaptureSessionManager(ICaptureSurfaceSource& source,
                        IVideoEncoderFactory& encoder_factory,
                        IEncodedFrameConsumer& encoded_sink,
                        CaptureManagerConfig config = {});
  ~CaptureSessionManager();
  CaptureSessionManager(const CaptureSessionManager&) = delete;
  CaptureSessionManager& operator=(const CaptureSessionManager&) = delete;
  friend struct CountingSink;  // defined in the .cpp; updates metrics

  // ------------------------------------------------------ app layer
  // Start (or idempotently re-assert) the capture session for the
  // window described by its CURRENT registry record. The explicit path
  // is for the shared (anchor) window; auxiliary windows start via the
  // auto-share policy, not this call. Typed error from the adapter
  // (e.g. ConsentRequired) is returned and recorded.
  CaptureError shareWindow(const WindowRecord& record);
  // Stop and release ONLY this session. Typed error (None when the
  // session existed or already stopped).
  CaptureError unshareWindow(const std::string& window_id);
  // HI-BOX-CLOSE-FREEZE-PHASE2: DEFERRED unshare — the dispatch
  // (window-source hook) thread's entry point. Queue the teardown
  // and return IMMEDIATELY: the dedicated teardown thread runs the
  // full unshareWindow (with the bounded worker/adapter joins as the
  // second layer). The dispatch thread must NEVER execute the capture
  // teardown inline: a wedged adapter/encoder/COM step inside it
  // dead-stops the window scanner for good (2026-12-10 live evidence:
  // one clean close_app -> zero window events ever again, second
  // launch never announced, streams=1 byte-frozen 9+ min while the
  // host stayed alive). Ordering is safe: window ids are fresh UUIDs
  // (window_registry makeUuid) and a destroyed window produces no
  // further notifications, so a queued unshare can never race a
  // re-share of the same id; duplicate queues are idempotent (the
  // second unshareWindow finds no session). Unknown ids are a no-op.
  void requestUnshare(const std::string& window_id);
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): out-of-band IDR request for a
  // RUNNING session. The delivery layer (MediaServer push loop) calls
  // this when it drops a frame on a frame_seq gap, so the stream
  // resyncs within ~1 frame instead of waiting for the next
  // SCHEDULED GOP keyframe (~2s of keyframe-only starvation).
  // Thread-safe from ANY thread (the production caller is a per-
  // connection push-loop worker): the request is DEFERRED to the
  // session worker (HI-BOX-ENCODE-CRASH-FIX H3 — the worker is the
  // only thread allowed to touch the encoder) via keyframe_pending +
  // notifyWorker, and counted in metrics.keyframe_requests with the
  // other IDR sources. Returns false when no session exists for
  // `window_id` or it is not Running (Paused/Ended/Inactive — the
  // resume/recreate paths own those IDRs).
  bool requestKeyframe(const std::string& window_id);

  // ------------------------------------------- registry stream (forwarded)
  // Apply one registry notification to the capture policy. Cheap; call
  // once per notification in delivery order (the same order the app
  // layer would emit WindowAnnounce/WindowUpdate/WindowRemove).
  void onRegistryNotification(const RegistryNotification& n);
  void onRegistryNotifications(const std::vector<RegistryNotification>& ns);

  // ----------------------------------------------------------- queries
  // True when a session for this window_id exists in ANY state
  // (Running/Paused/Ended).
  bool isShared(const std::string& window_id) const;
  CaptureSessionState stateOf(const std::string& window_id) const;
  CaptureSessionMetrics metrics(const std::string& window_id) const;
  std::vector<std::string> sharedWindowIds() const;
  size_t sharedCount() const;
  // Adapter surfaces currently running (leak check; == Running sessions).
  size_t runningSurfaceCount() const;
  // HI-BOX-WEDGE-ENCODER-FIX (#1): sessions whose worker failed to
  // exit within `worker_join_timeout_ms` and were leaked (bounded-leak
  // model) instead of blocking the teardown caller — the scanner
  // wedge class. Bounded accounting: one leaked session per wedge
  // event, never more (a later share of the same window starts a
  // fresh session; the leaked one stays unreachable).
  size_t leakedSessionCount() const;

  // HI-BOX-MFT-STALL-FIX (work item 2): windows whose capture session
  // TERMINALLY ended (encoder_recycle_exhausted) and whose client
  // teardown notification has NOT been sent yet. Returns AND CLEARS the
  // set (the client is notified exactly once per termination). The app
  // layer drains this on the window-source thread (the only thread
  // guaranteed stopped before the signaling emitter is destroyed) and
  // emits window_remove/share_stopped for each window, so the client
  // tears down the dead video window. Thread-safe: the writer is the
  // session worker (exhaustEncoder); the drainer is the window-source
  // thread.
  std::vector<std::string> drainTerminatedWindows();

  // -------------------------------------------------- IFrameConsumer
  void onCapturedFrame(const CapturedFrame& frame) override;
  void onSourceError(const std::string& window_id, CaptureError error) override;

 private:
  struct Session;
  struct Impl;
  std::unique_ptr<Impl> impl_;

  // Start/recreate a session for `record` (worker + encoder + surface).
  // `auto_shared` marks the auto-share path. Returns the typed error.
  CaptureError startSession(const WindowRecord& record, bool auto_shared,
                            uint64_t now_us);
  // Stop the session's worker + encoder + surface. `next` is the state
  // to record. Holds no lock while calling adapter/encoder methods
  // (those may call back into the manager). Must be called with
  // teardown_mu held and no manager lock held.
  void stopSessionLocked(Session& s, CaptureSessionState next_state);
  // Wake the session's worker. worker_cv is waited on with worker_mu
  // held, so the notify must hold worker_mu as well: a notify issued
  // without it can land in the waiter's predicate-check -> futex-block
  // window (a lost wakeup) and leave the worker asleep forever with
  // frames already queued (FLAKE-CAP root cause). Fixed lock order:
  // impl_->mu -> worker_mu -> gate.mu_ (no path may hold worker_mu
  // while acquiring impl_->mu).
  static void notifyWorker(Session& s);
  // HI-BOX-CLOSE-FREEZE-PHASE2: the dedicated teardown thread's loop —
  // pops queued window ids and runs the FULL unshareWindow for each
  // (bounded joins = the second layer). Owned by the manager: the
  // constructor starts it, the destructor stops and joins it BEFORE
  // touching any session (an in-flight entry is bounded — every wait
  // inside unshareWindow is bounded; the destructor's own all-session
  // sweep then covers anything still queued).
  void drainTeardownQueue();
  // True when `rec`'s geometry differs from the session's (size or dpi
  // scale — position is not part of the capture surface).
  static bool geometryChanged(const Session& s, const WindowRecord& rec);
  // IEncodedFrameConsumer bookkeeping (unlock-before-callback).
  void noteEncoded(const std::string& window_id, const EncodedFrame& frame);
  void noteEncoderError(const std::string& window_id,
                        const std::string& reason);

  // HI-BOX-WEDGE-ENCODER-FIX (#1): bounded replacement for the
  // unbounded `worker.join()` teardown. Returns true when the worker
  // exited within `worker_join_timeout_ms` (the caller then finishes
  // the normal release); false when the worker is STUCK (e.g. inside
  // a hard-stalled MFT call) — the caller must then LEAK the session
  // (move it into the never-destroyed holder; joinAndRelease has
  // already detached the thread and skipped encoder->stop(), which
  // would race the stuck worker's encoder use). Never called twice
  // for the same session.
  bool joinAndRelease(Session& s);
  // HI-BOX-WEDGE-ENCODER-FIX (#1): move the map entry for
  // `window_id` into the never-destroyed leaked_sessions holder
  // (bounded-leak model). Call AFTER joinAndRelease returned false.
  void leakSessionEntry(const std::string& window_id);

  // HI-BOX-WEDGE-ENCODER-FIX (#3): mid-stream encoder-stall watchdog,
  // worker-thread only (sole encoder thread — requestKeyframe is safe
  // here by the same invariant as the keyframe_pending handling).
  // Returns true when the recycle bound was exhausted and the session
  // was ended (the worker must exit).
  bool checkEncoderStall(Session& s);

  // HI-BOX-MFT-STALL-FIX (Part 2): reset the stall watchdog's
  // feed/output accounting (enc_fed / enc_delivered / enc_last_output_us
  // / enc_first_feed_us / last_feed_us) after a manager-triggered
  // recycle, so the fresh encoder generation gets its own fair window
  // from its first feed instead of being judged against the previous
  // generation's stale state. The exhaustion accounting (stall_reported
  // / unrecovered_recycles / stall_recycles / last_stall_fire_us) is
  // deliberately NOT reset. Worker thread only (the sole encoder
  // thread). Defined in the .cpp next to the Session struct.
  static void resetStallAccountingForRecycle(Session& s);

  // Ends a session whose encoder stalled past the recycle bound:
  // state -> Ended, encoder stopped (bounded-leak path), error event
  // emitted. Worker thread only.
  void exhaustEncoder(Session& s);
  // HI-BOX-NO-VIDEO-FIX (Fix 7): forward the encoder backend's
  // adoption report (CountingSink -> app sink). No metrics: the
  // adoption is a selection event, not a frame/error count.
  void noteEncoderAdopted(const std::string& window_id,
                          const std::string& encoder,
                          const std::string& fallback_detail);
  // HI-BOX-CLOSE-FREEZE-PHASE3 (H-FOUND): forward the paced wrapper's
  // full-recycle lifecycle marker (CountingSink -> app sink).
  // P1 (delivery-layer gap-episode fix, D1a 2026-12-16): `trigger`
  // attributes the recycle's cause (see IEncodedFrameConsumer::
  // onEncoderRecycled) and drives the exhaustion-accounting fold —
  // failure-class recycles ("meerror" / "other"; "gap_keyframe" /
  // "stall" would be forensic) feed the SAME shared sliding window
  // the watchdog's recycles ride (no parallel counter); the by-design
  // envelope recycle ("recreate") keeps the logging but does NOT
  // consume the budget.
  void noteEncoderRecycled(const std::string& window_id,
                           const std::string& trigger);
  // P1 (delivery-layer gap-episode fix): pure forwards of the wrapper's
  // gap-episode accounting + in-stream keyframe result emissions
  // (CountingSink -> app sink; no metrics — the app layer logs
  // capture.keyframe_requested / capture.keyframe_instream).
  void noteKeyframeRequested(const std::string& window_id, uint64_t requests,
                             uint64_t frame_seq);
  void noteKeyframeInstream(const std::string& window_id,
                            const std::string& result);
  uint64_t nowUs() const;
};

}  // namespace remotewindows::core

#endif  // RWH_CORE_CAPTURE_SESSION_MANAGER_HPP
