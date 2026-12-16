
#include "core/capture_session_manager.hpp"

#include <chrono>

namespace remotewindows::core {

namespace {

uint64_t monotonicUs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<microseconds>(steady_clock::now().time_since_epoch())
          .count());
}

// HI-BOX-NO-VIDEO-FIX-V4 (Fix 2): the worker's idle-pump cadence.
// The worker's cv wait is TIMED at kWorkerIdleWakeMs so an idle
// session still wakes periodically; on a wake with an EMPTY gate the
// worker pumps the encoder for at most kIdlePumpBudgetMs (the same
// 50 ms budget the encoder's own MF_E_NOTACCEPTING retry pump uses —
// the measured-safe pure-pump pattern). Bounded + non-busy: the timed
// wait parks the thread between wakes (blocking, ~zero CPU) and the
// pump is budgeted. WHY: the in-box MFT delivers a fed frame's access
// unit only when the encoder is PUMPED — encodeFrame (ProcessInput)
// alone delivers nothing; pre-fix the worker waited INDEFINITELY on an
// empty gate, so a SPARSE stream (one frame, then silence — the
// 2026-12-07 production signature: 1 frame fed over 25.8 min) held its
// IDR inside the MFT until teardown: zero packets sent, client blank.
constexpr int64_t kWorkerIdleWakeMs = 250;
constexpr uint32_t kIdlePumpBudgetMs = 50;

}  // namespace

// --------------------------------------------------------------- internals

struct CaptureSessionManager::Session {
  std::string window_id;
  std::string hwnd;
  std::string app_session_id;
  uint32_t width_px = 0;
  uint32_t height_px = 0;
  uint32_t dpi = 100;
  bool minimized = false;
  bool auto_shared = false;
  bool surface_started = false;  // adapter surface is up
  CaptureSessionState state = CaptureSessionState::Inactive;

  FrameGate gate;  // non-movable; bound set via reset() at construction
  std::unique_ptr<IVideoEncoder> encoder;
  std::unique_ptr<IEncodedFrameConsumer> sink;  // per-session counting sink

  std::thread worker;
  std::mutex worker_mu;
  std::condition_variable worker_cv;
  std::atomic<bool> stop_worker{false};
  // HI-BOX-ENCODE-CRASH-FIX (H3): a keyframe request deferred from
  // the registry-notify (resume) path to the WORKER thread — the only
  // thread allowed to touch the encoder. In the worker's cv predicate;
  // the worker clears it (exchange) before calling requestKeyframe.
  // Pre-fix the resume path called requestKeyframe() directly on the
  // notify thread, racing the worker's encodeFrame (both mutate the
  // encoder's inner state — a data race, UAF/double-free class).
  std::atomic<bool> keyframe_pending{false};
  bool worker_joined = false;  // guarded by the manager mutex
  // HI-BOX-WEDGE-ENCODER-FIX (#1): the worker sets this as its LAST
  // act (under worker_mu, with the cv notify) so a teardown caller can
  // wait for the exit with a BOUND instead of an unbounded join().
  // Guarded by worker_mu (written under it, read by the joiner's
  // cv-wait predicate).
  bool worker_exited = false;
  // HI-BOX-WEDGE-ENCODER-FIX (#3): mid-stream encoder-stall watchdog
  // state. enc_fed / enc_delivered / enc_last_output_us are touched
  // from the encoder's sink callbacks (worker thread by contract, but
  // atomic for seam safety); last_feed_us / last_stall_fire_us /
  // stall_recycles are WORKER-THREAD ONLY (the watchdog fires on the
  // worker — the sole encoder thread). Reset per encoder generation
  // (startSession) and per manager-triggered recycle
  // (resetStallAccountingForRecycle — HI-BOX-MFT-STALL-FIX), never
  // across a leak.
  std::atomic<uint64_t> enc_fed{0};
  std::atomic<uint64_t> enc_delivered{0};
  std::atomic<uint64_t> enc_last_output_us{0};
  std::atomic<uint64_t> enc_first_feed_us{0};
  std::atomic<bool> stall_reported{false};
  uint64_t last_feed_us = 0;
  uint64_t last_stall_fire_us = 0;
  // HI-BOX-HOST-MEM-LEAK: recycle timestamps for the SHARED sliding-window
  // exhaustion bound — pushed by BOTH checkEncoderStall (watchdog) and the
  // keyframe_pending handler (client/gap-driven recycles). Every recycle
  // leaks one MFT COM set regardless of trigger, so the leak-rate bound
  // must count all of them.
  std::vector<uint64_t> stall_recycles;
  // P1 (delivery-layer gap-episode fix, D1a Q3): a failure-class recycle
  // emission folded into the shared window above (the wrapper-internal
  // MEError/encode_exception path — onEncoderRecycled with trigger
  // meerror/other) sets this so the WORKER can run exhaustEncoder between
  // feeds. The exhaust MUST NOT run inside the sink callback
  // (noteEncoderRecycled fires from encodeFrame — it re-enters wrapper
  // teardown). Set under impl_->mu, consumed by the worker.
  std::atomic<bool> exhaust_encoder_deferred{false};
  // HI-BOX-REVERT6-AND-LIVELOCK: consecutive watchdog recycles that did
  // NOT restore delivery (the sliding window above is UNREACHABLE at the
  // production cadence — a ~30 s drainLocked per recycle makes 3
  // recycles span > the 60 s window — so this counter is the bound that
  // makes encoder_recycle_exhausted reachable; reset when output
  // resumes: stall_reported is exchanged by noteEncoded on recovery).
  // WORKER-THREAD ONLY (the watchdog fires on the worker).
  uint32_t unrecovered_recycles = 0;
  std::atomic<bool> fps_active{false};
  FpsGate fps_gate;  // guarded by worker_mu; the worker is its only user
  uint32_t recreate_attempts = 0;  // guarded by the manager mutex

  CaptureSessionMetrics metrics;
};

// HI-BOX-MFT-STALL-FIX (Part 2): a manager-triggered recycle
// (encoder->requestKeyframe() == full recycle: drain + EOS + fresh
// MFT) starts a NEW encoder generation. The watchdog's feed/output
// accounting (enc_fed / enc_delivered / enc_last_output_us /
// enc_first_feed_us / last_feed_us) described the PREVIOUS generation
// — carrying it across the re-establish judged the fresh generation
// against the stale generation's last output (the watchdog's `ref`)
// and in-flight backlog (fed > del), so the very next
// checkEncoderStall re-fired on the stale state and recycled the
// fresh generation before it could reach its first output (the
// software MFT's ~18-23-frame lookahead). That is the measured
// 2026-12-10 kill loop: del frozen at the initial 3-output burst
// across 3 recycles (fed creeping +1/~32 s), encoder_recycle_
// exhausted, no HRESULTs. Reset the feed/output accounting here so
// the fresh generation gets its own fair window from its first feed.
// The EXHAUSTION accounting (stall_reported / unrecovered_recycles /
// stall_recycles / last_stall_fire_us) is deliberately NOT reset —
// the consecutive-unrecovered bound (HI-BOX-REVERT6-AND-LIVELOCK)
// must still end a session whose recycles never recover, and the
// per-fire cooldown must still gate the re-fire cadence. Recovery
// still works: noteEncoded exchanges stall_reported on the first
// output of the fresh generation (the flag is not reset here).
// WORKER-THREAD ONLY (the sole encoder thread — H3 invariant; both
// call sites run on the worker, and the sink callbacks that write
// enc_delivered are worker-thread by contract).
void CaptureSessionManager::resetStallAccountingForRecycle(Session& s) {
  s.enc_fed.store(0);
  s.enc_delivered.store(0);
  s.enc_last_output_us.store(0);
  s.enc_first_feed_us.store(0);
  s.last_feed_us = 0;
}

// Per-session IEncodedFrameConsumer: updates the session metrics, then
// forwards to the app-layer sink (the later PROTOCOL §9 channel).
struct CountingSink : public IEncodedFrameConsumer {
  CaptureSessionManager& mgr;
  std::string window_id;
  CountingSink(CaptureSessionManager& m, std::string id)
      : mgr(m), window_id(std::move(id)) {}
  void onEncodedFrame(const EncodedFrame& frame) override {
    mgr.noteEncoded(window_id, frame);
  }
  void onEncoderError(const std::string& window_id,
                      const std::string& reason) override {
    mgr.noteEncoderError(window_id, reason);
  }
  // HI-BOX-NO-VIDEO-FIX (Fix 7): forward the encoder backend's
  // adoption report to the app-layer sink (no metrics).
  void onEncoderAdopted(const std::string& window_id,
                        const std::string& encoder,
                        const std::string& fallback_detail) override {
    mgr.noteEncoderAdopted(window_id, encoder, fallback_detail);
  }
  // HI-BOX-CLOSE-FREEZE-PHASE3 (H-FOUND): forward the paced wrapper's
  // full-recycle lifecycle marker to the app-layer sink. P1: `trigger`
  // rides along (the exhaustion-accounting fold lives in
  // noteEncoderRecycled — the manager side).
  void onEncoderRecycled(const std::string& window_id,
                         const std::string& trigger) override {
    mgr.noteEncoderRecycled(window_id, trigger);
  }
  // P1 (delivery-layer gap-episode fix): forward the wrapper's
  // gap-episode accounting + in-stream keyframe result emissions
  // (pure forwards — no metrics; the app layer logs them).
  void onKeyframeRequested(const std::string& window_id, uint64_t requests,
                           uint64_t frame_seq) override {
    mgr.noteKeyframeRequested(window_id, requests, frame_seq);
  }
  void onKeyframeInstream(const std::string& window_id,
                          const std::string& result) override {
    mgr.noteKeyframeInstream(window_id, result);
  }
};

struct CaptureSessionManager::Impl {
  ICaptureSurfaceSource& source;
  IVideoEncoderFactory& encoder_factory;
  IEncodedFrameConsumer& encoded_sink;
  CaptureManagerConfig config;
  mutable std::mutex mu;
  // Serializes teardown/recreate (worker join + encoder stop) so two
  // concurrent stops of the same session never double-join.
  std::mutex teardown_mu;
  std::map<std::string, std::unique_ptr<Session>> sessions;
  // HI-BOX-WEDGE-ENCODER-FIX (#1): bounded-leak holder for sessions
  // whose worker never exited (stuck inside a hard-stalled MFT call —
  // the encoder_wedged_leaked class). The holder is INTENTIONALLY
  // LEAKED (heap-allocated on first use, never destroyed): the stuck
  // worker thread still references its Session AND its encoder, and
  // destroying either under a live encoder call is exactly the
  // 0xc0000005 / heap-corruption class this codebase avoids (the same
  // bounded-leak model as the wedged MFT itself, PacedMfH264Encoder).
  // Bounded accounting: one entry per wedge event; the session is
  // unreachable afterwards (a later share starts a fresh one).
  std::vector<std::unique_ptr<Session>>* leaked_sessions = nullptr;
  // HI-BOX-MFT-STALL-FIX (work item 2): windows whose session TERMINALLY
  // ended (encoder_recycle_exhausted) and whose client teardown
  // notification has not been drained yet. Written by the session worker
  // (exhaustEncoder); drained by the app layer on the window-source
  // thread (drainTerminatedWindows), which emits window_remove/share_
  // stopped so the client tears down the dead video window. Locked
  // separately from mu (the drainer runs on a different thread than the
  // session worker; no lock-order coupling with mu/teardown_mu).
  std::mutex terminated_mu;
  std::vector<std::string> terminated_windows;
  // HI-BOX-CLOSE-FREEZE-PHASE2: the deferred-teardown queue. The
  // dispatch (window-source hook) thread queues window ids
  // (requestUnshare) and returns immediately; the dedicated teardown
  // thread runs the FULL unshareWindow for each (the bounded worker/
  // adapter joins are the second layer). Locked SEPARATELY from
  // mu/teardown_mu: the queue push must NEVER wait on a lock a wedged
  // teardown holds (teardown_mu is held for the WHOLE slow unshare —
  // that is exactly what dead-stopped the dispatch thread on
  // 2026-12-10). The queue mutex is taken only for the push/pop; the
  // slow teardown runs without it.
  std::mutex teardown_queue_mu;
  std::condition_variable teardown_queue_cv;
  std::vector<std::string> pending_teardowns;
  bool teardown_queue_stop = false;  // guarded by teardown_queue_mu
  std::thread teardown_thread;  // started in the ctor, joined in the dtor
};

// ------------------------------------------------------------- lifecycle

CaptureSessionManager::CaptureSessionManager(ICaptureSurfaceSource& source,
                                             IVideoEncoderFactory& encoder_factory,
                                             IEncodedFrameConsumer& encoded_sink,
                                             CaptureManagerConfig config)
    : impl_(std::unique_ptr<Impl>(new Impl{source, encoder_factory,
                                           encoded_sink, config})) {
  // HI-BOX-CLOSE-FREEZE-PHASE2: the dedicated teardown thread — the
  // dispatch thread's queue consumer (drainTeardownQueue). Started
  // here (not lazily) so the FIRST queued teardown never races thread
  // creation; joined in the destructor BEFORE the all-session sweep.
  impl_->teardown_thread = std::thread([this] { drainTeardownQueue(); });
}

CaptureSessionManager::~CaptureSessionManager() {
  // HI-BOX-CLOSE-FREEZE-PHASE2: stop the teardown thread FIRST — the
  // all-session sweep below is its SUPERSET (pending queue entries are
  // covered by the sweep; unshareWindow is idempotent). An in-flight
  // entry is bounded: every wait inside unshareWindow is bounded (the
  // worker/adapter joins). A permanently wedged OS-internal step
  // exposes the SAME destructor exposure as the pre-deferral code (the
  // sweep called unshareWindow inline on this thread) — no regression.
  {
    std::lock_guard<std::mutex> lk(impl_->teardown_queue_mu);
    impl_->teardown_queue_stop = true;
  }
  impl_->teardown_queue_cv.notify_all();
  if (impl_->teardown_thread.joinable()) impl_->teardown_thread.join();
  // HI-BOX-ENCODER-FEED-FIX (teardown): collect ALL session ids —
  // INCLUDING Ended ones — directly from the map. sharedWindowIds() now
  // EXCLUDES Ended sessions (so the media provider unregisters a dead
  // stream and the client's frozen window is torn down), but teardown
  // MUST still join every worker thread: destroying a Session whose
  // `std::thread worker` was never joined is std::terminate. An Ended
  // session (exhaustEncoder) is worker-EXITED but NOT JOINED — this
  // destructor is its only join point, so it cannot go through the
  // Ended-filtered sharedWindowIds().
  std::vector<std::string> ids;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    ids.reserve(impl_->sessions.size());
    for (const auto& [id, _] : impl_->sessions) ids.push_back(id);
  }
  for (const std::string& id : ids) unshareWindow(id);
}

uint64_t CaptureSessionManager::nowUs() const { return monotonicUs(); }

bool CaptureSessionManager::geometryChanged(const Session& s,
                                            const WindowRecord& rec) {
  return rec.width_px != s.width_px || rec.height_px != s.height_px ||
         rec.dpi_scale_percent != s.dpi;
}

// HI-BOX-VIDEO-FIX (H-MEDIA): apply the config's periodic frame-request
// policy to a surface request. No resolver -> event-driven only
// (frame_request_fps stays 0; pre-fix behavior). With a resolver: the
// static value is the target at request time, and the LIVE callback
// re-queries it on every adapter tick so a client frame_rate_request
// re-paces a running surface without a restart (0 = paused).
static void applyFrameRequestPolicy(const CaptureManagerConfig& cfg,
                                    const std::string& window_id,
                                    CaptureSurfaceRequest& req) {
  req.frame_request_fps = 0;
  req.frame_request_fps_live = nullptr;
  if (!cfg.fps_target_resolver) return;
  auto res = cfg.fps_target_resolver;
  req.frame_request_fps = res(window_id);
  req.frame_request_fps_live = [res, window_id]() -> uint32_t {
    return res(window_id);
  };
}

// Mark the session stopped, signal the worker, clear its queue. Internal
// state only (no adapter/encoder calls) — the manager lock is held by
// the caller in every use.
void CaptureSessionManager::stopSessionLocked(Session& s,
                                              CaptureSessionState next) {
  if (s.state == CaptureSessionState::Running ||
      s.state == CaptureSessionState::Paused) {
    s.state = next;
    s.metrics.state = next;
    s.stop_worker.store(true);
    s.gate.discard();
    notifyWorker(s);
  } else if (s.state == CaptureSessionState::Ended && !s.worker_joined) {
    // Worker may still be draining after a SourceClosed; stop it.
    s.stop_worker.store(true);
    s.gate.discard();
    notifyWorker(s);
  }
}

// HI-BOX-WEDGE-ENCODER-FIX (#1): TIME-BOUNDED replacement for the
// unbounded `worker.join()` teardown. teardown_mu held; the manager
// lock is NOT held (the worker's last callbacks take it).
//
// WHY: the worker can be stuck FOREVER inside a hard-stalled MFT call
// (the encoder_wedged_leaked class — input accepted, no output, no
// MEError; measured live 2026-12-08/09). The old code joined
// unbounded on the CALLING thread — in production that is the window
// scanner/hook thread (registry notification -> onRegistryNotification
// -> unshareWindow/recreate) — freezing the whole window pipeline: no
// further window.announced/update/remove, registry stale, media
// pipeline silent while the process kept serving (recurred twice on
// Dec 8). The worker now sets worker_exited as its last act (under
// worker_mu with the cv notify — the same lost-wakeup discipline as
// notifyWorker); the joiner waits for that flag with a BOUND.
//
// On timeout the worker is STUCK: the thread is DETACHED (never joined
// again) and the encoder is NOT touched — the stuck worker may be
// inside it, and touching a used MFT from another thread is the
// 0xc0000005 / heap-corruption class this codebase avoids. The caller
// must then LEAK the session (leakSessionEntry: bounded-leak model,
// the same class as the wedged MFT itself). Returns false.
//
// On timely exit the old behavior is preserved exactly: join (returns
// promptly — the flag is the worker's last act) + encoder stop/release.
bool CaptureSessionManager::joinAndRelease(Session& s) {
  if (s.worker.joinable() && !s.worker_joined) {
    const uint64_t timeout_ms = impl_->config.worker_join_timeout_ms;
    bool exited = true;
    if (timeout_ms > 0) {
      std::unique_lock<std::mutex> lk(s.worker_mu);
      exited = s.worker_cv.wait_for(
          lk, std::chrono::milliseconds(timeout_ms),
          [&s] { return s.worker_exited; });
    }
    if (!exited) {
      // STUCK worker: detach + skip the encoder release (see above).
      s.worker.detach();
      s.worker_joined = true;  // never joined; never will be
      return false;
    }
    s.worker.join();
  }
  s.worker_joined = true;
  if (s.encoder) {
    s.encoder->stop();
    s.encoder.reset();
  }
  return true;
}

// HI-BOX-WEDGE-ENCODER-FIX (#1): move the map entry for `window_id`
// into the never-destroyed holder (bounded-leak model). Call AFTER
// joinAndRelease returned false (the worker is detached; the encoder
// is untouched — the stuck worker may be inside it). The session is
// unreachable afterwards: a later share/recreate of the same window
// starts a FRESH session (the stale entry is gone from the map).
// Takes impl_->mu briefly; no callbacks under the lock.
void CaptureSessionManager::leakSessionEntry(const std::string& window_id) {
  std::lock_guard<std::mutex> mu(impl_->mu);
  auto it = impl_->sessions.find(window_id);
  if (it == impl_->sessions.end()) return;
  auto entry = std::move(it->second);
  impl_->sessions.erase(it);
  if (!impl_->leaked_sessions)
    impl_->leaked_sessions = new std::vector<std::unique_ptr<Session>>();
  impl_->leaked_sessions->push_back(std::move(entry));
}

// FLAKE-CAP: the worker waits on worker_cv with worker_mu held
// (predicate: stop_worker || gate.depth() > 0). A condition-variable
// wakeup can be lost only in the window between the waiter's
// predicate evaluation and its actual futex block; holding worker_mu
// across the notify makes that window unreachable — the producer either
// changes the state before the predicate runs (predicate sees it and
// does not block) or the notify waits for worker_mu until the waiter
// atomically blocks. The state change itself (stop_worker / gate)
// stays under the manager lock; only the notify moves under worker_mu.
// See the class comment for the fixed lock order.
void CaptureSessionManager::notifyWorker(Session& s) {
  std::lock_guard<std::mutex> lk(s.worker_mu);
  s.worker_cv.notify_all();
}

// ---------------------------------------------------------------- queries

bool CaptureSessionManager::isShared(const std::string& window_id) const {
  std::lock_guard<std::mutex> mu(impl_->mu);
  return impl_->sessions.find(window_id) != impl_->sessions.end();
}

CaptureSessionState CaptureSessionManager::stateOf(
    const std::string& window_id) const {
  std::lock_guard<std::mutex> mu(impl_->mu);
  auto it = impl_->sessions.find(window_id);
  return it == impl_->sessions.end() ? CaptureSessionState::Inactive
                                     : it->second->state;
}

CaptureSessionMetrics CaptureSessionManager::metrics(
    const std::string& window_id) const {
  std::lock_guard<std::mutex> mu(impl_->mu);
  auto it = impl_->sessions.find(window_id);
  if (it == impl_->sessions.end()) return CaptureSessionMetrics{};
  CaptureSessionMetrics m = it->second->metrics;
  m.queue_depth = it->second->gate.depth();
  m.queue_max_depth = it->second->gate.maxDepth();
  return m;
}

std::vector<std::string> CaptureSessionManager::sharedWindowIds() const {
  std::lock_guard<std::mutex> mu(impl_->mu);
  std::vector<std::string> out;
  for (const auto& [id, s] : impl_->sessions)
    // HI-BOX-ENCODER-FEED-FIX (teardown): an ENDED session — the recycle
    // bound was exhausted (exhaustEncoder) — is NO LONGER STREAMING.
    // Excluding it here makes the media server's syncStreams (the
    // IMediaSharedProvider view, app/AppController.cpp SharedWindows-
    // Provider) unregister its stream: streamsRegistered -> 0 and the
    // client's frozen video window is torn down through the EXISTING
    // session-end path instead of persisting with frozen counters (the
    // live 4ec6927 wedge signature: streams=1 + frames_stored frozen
    // forever after encoder_recycle_exhausted). The session STAYS in the
    // map (Ended) for metrics + the registry-driven recreate path; the
    // destructor joins its worker directly (it does not use this method).
    if (s->state != CaptureSessionState::Ended) out.push_back(id);
  return out;
}

size_t CaptureSessionManager::sharedCount() const {
  std::lock_guard<std::mutex> mu(impl_->mu);
  return impl_->sessions.size();
}

size_t CaptureSessionManager::runningSurfaceCount() const {
  std::vector<std::string> running;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    for (const auto& [_, s] : impl_->sessions)
      if (s->surface_started) running.push_back(s->window_id);
  }
  size_t n = 0;
  for (const std::string& id : running)
    if (impl_->source.isRunning(id)) ++n;
  return n;
}

size_t CaptureSessionManager::leakedSessionCount() const {
  std::lock_guard<std::mutex> mu(impl_->mu);
  return impl_->leaked_sessions ? impl_->leaked_sessions->size() : 0;
}

std::vector<std::string> CaptureSessionManager::drainTerminatedWindows() {
  // HI-BOX-MFT-STALL-FIX (work item 2): destructive drain — the client
  // is notified exactly once per terminal session end. The app layer
  // (ProductionWindowSink, window-source thread) emits window_remove/
  // share_stopped for each window returned here.
  std::lock_guard<std::mutex> mu(impl_->terminated_mu);
  std::vector<std::string> out(impl_->terminated_windows.begin(),
                               impl_->terminated_windows.end());
  impl_->terminated_windows.clear();
  return out;
}

// ------------------------------------------------------------- app layer

CaptureError CaptureSessionManager::shareWindow(const WindowRecord& record) {
  if (record.window_id.empty() ||
      record.surface_kind != WindowSurfaceKind::IndependentTopLevel) {
    // Child controls live inside the parent surface — a capture session
    // would duplicate pixels (FR-03: no duplicate stream).
    return CaptureError::SourceUnavailable;
  }
  return startSession(record, /*auto_shared=*/false, nowUs());
}

CaptureError CaptureSessionManager::unshareWindow(const std::string& window_id) {
  std::lock_guard<std::mutex> td(impl_->teardown_mu);
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(window_id);
    if (it == impl_->sessions.end()) return CaptureError::None;
    it->second->state = CaptureSessionState::Inactive;
    it->second->metrics.state = CaptureSessionState::Inactive;
    it->second->stop_worker.store(true);
    it->second->gate.discard();
    notifyWorker(*it->second);
  }
  // Adapter call outside the manager lock (the adapter's stop path may
  // fire onSourceError, which takes the lock). Idempotent by contract
  // when the surface is not running.
  impl_->source.stopSurface(window_id);
  // Join the worker OUTSIDE the manager lock (its last callbacks take
  // it), then erase the entry.
  Session* sp = nullptr;
  bool leaked = false;  // HI-BOX-WEDGE-ENCODER-FIX (#1): stuck worker
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(window_id);
    if (it != impl_->sessions.end()) sp = it->second.get();
  }
  if (sp) {
    sp->surface_started = false;
    const bool exited = joinAndRelease(*sp);
    if (exited) {
      std::lock_guard<std::mutex> mu(impl_->mu);
      auto it = impl_->sessions.find(window_id);
      if (it != impl_->sessions.end()) impl_->sessions.erase(it);
    } else {
      // HI-BOX-WEDGE-ENCODER-FIX (#1): the worker is STUCK (e.g.
      // inside a hard-stalled MFT call). LEAK the session (bounded-leak
      // model) instead of destroying it under the detached thread —
      // destroying the encoder under a live encoder call is the
      // 0xc0000005 / heap-corruption class. The entry leaves the map:
      // a later share of this window starts a fresh session. The
      // teardown CALLER (the scanner/hook thread in production) is
      // released within worker_join_timeout_ms instead of blocking
      // forever — the wedge class this fix removes.
      leakSessionEntry(window_id);
      leaked = true;
    }
  }
  // HI-BOX-WEDGE-ENCODER-FIX (#1): observability — a leaked (stuck)
  // session is a wedge event. Surface it through the established error
  // channel (the app layer logs WARN capture.encoded_error with the
  // reason token) so a dead scanner is visible in host.log BEFORE it
  // corrupts downstream results (the close_app failure-storm signature
  // of the Dec-8 incidents). Outside the manager lock.
  if (leaked)
    impl_->encoded_sink.onEncoderError(window_id, "worker_join_timeout_leaked");
  // RW-H-023 (H-MEDIA): the session is fully released — tell the app
  // encoded sink to free any per-window state it retained (the
  // LatestFrameStore drops its drop-obsolete latest frame + the §9.5
  // keyframe anchor for the window). Idempotent; a sink with no
  // per-window state is a no-op. Called OUTSIDE the manager lock
  // (unlock-before-callback, per the sink contract).
  impl_->encoded_sink.onWindowReleased(window_id);
  return CaptureError::None;
}

// HI-BOX-CLOSE-FREEZE-PHASE2: the dispatch thread's entry point —
// queue the teardown and return IMMEDIATELY. The queue mutex is taken
// ONLY for the push (no adapter/encoder/worker calls under it, no
// teardown_mu), so this can NEVER block on a lock a wedged teardown
// holds — the invariant that keeps the window scanner alive regardless
// of which OS-internal step wedges. The dedicated teardown thread
// (drainTeardownQueue) runs the full unshareWindow.
void CaptureSessionManager::requestUnshare(const std::string& window_id) {
  {
    std::lock_guard<std::mutex> lk(impl_->teardown_queue_mu);
    impl_->pending_teardowns.push_back(window_id);
  }
  impl_->teardown_queue_cv.notify_one();
}

// HI-BOX-CLOSE-FREEZE-PHASE2: the dedicated teardown thread's loop.
// Pops queued window ids and runs the FULL unshareWindow for each —
// with the bounded worker/adapter joins (HI-BOX-WEDGE-ENCODER-FIX #1
// + HI-BOX-CLOSE-SCAN-FREEZE-FIX) as the second layer: even a wedged
// WGC worker / encoder releases this thread within the bounds. Runs
// WITHOUT the queue mutex held (the slow work must not block the
// dispatch thread's pushes). Stopped by the destructor (the all-session
// sweep there covers anything still queued).
void CaptureSessionManager::drainTeardownQueue() {
  for (;;) {
    std::string window_id;
    {
      std::unique_lock<std::mutex> lk(impl_->teardown_queue_mu);
      impl_->teardown_queue_cv.wait(lk, [this] {
        return impl_->teardown_queue_stop ||
               !impl_->pending_teardowns.empty();
      });
      if (impl_->teardown_queue_stop) return;
      window_id = std::move(impl_->pending_teardowns.front());
      impl_->pending_teardowns.erase(impl_->pending_teardowns.begin());
    }
    // The typed error is intentionally not routed anywhere: the
    // session is gone from the map either way (None = released, or the
    // leak paths already reported via onEncoderError), and the
    // dispatch thread is long released.
    unshareWindow(window_id);
  }
}

// HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): out-of-band IDR request from the
// delivery layer (MediaServer gap-resync hook). impl_->mu is held for
// the WHOLE call — including notifyWorker (which takes worker_mu, the
// fixed order impl_->mu -> worker_mu) — so the Session cannot be
// erased between the flag set and the wake (unshareWindow erases under
// impl_->mu). No teardown_mu: the critical section is a flag set +
// notify only — the encoder call itself happens on the worker (H3).
bool CaptureSessionManager::requestKeyframe(const std::string& window_id) {
  std::lock_guard<std::mutex> mu(impl_->mu);
  auto it = impl_->sessions.find(window_id);
  if (it == impl_->sessions.end()) return false;
  Session& s = *it->second;
  if (s.state != CaptureSessionState::Running) return false;
  s.metrics.keyframe_requests++;  // every IDR source is counted
  // HI-BOX-ENCODE-CRASH-FIX (H3): DEFERRED to the session worker —
  // the only thread allowed to touch the encoder. keyframe_pending is
  // in the worker's cv predicate (no lost wakeup); the worker clears
  // it (exchange) before calling requestKeyframe.
  s.keyframe_pending.store(true);
  notifyWorker(s);
  return true;
}

// ------------------------------------------------------ start / recreate

CaptureError CaptureSessionManager::startSession(const WindowRecord& record,
                                                 bool auto_shared,
                                                 uint64_t now_us) {
  const CaptureManagerConfig& cfg = impl_->config;
  // HI-BOX-ENCODE-CRASH-FIX: zero-geometry guard. A record with
  // w==0 or h==0 cannot produce a capturable surface; pre-fix it
  // created a degenerate session whose encoder start failed with an
  // EMPTY diagnostic detail (the 2026-12-06 live run: window
  // 2c5d32d3 logged capture.encoder_start_failed detail=""). Refuse
  // the start BEFORE any session/encoder/worker/surface is created.
  // The structured reason goes through the encoded sink (the app layer
  // logs WARN capture.encoder_start_failed detail="zero_geometry",
  // immediately preceding the capture.share_failed line the caller
  // emits for the returned error — the established idiom for an
  // aborted start; window identity only, never window contents).
  if (record.width_px == 0 || record.height_px == 0) {
    impl_->encoded_sink.onEncoderStartFailed(record.window_id,
                                             "zero_geometry");
    return CaptureError::SourceUnavailable;
  }
  std::lock_guard<std::mutex> td(impl_->teardown_mu);

  Session* s = nullptr;
  bool need_stop = false;  // existing surface to tear down first
  CaptureSessionState entry_state = CaptureSessionState::Inactive;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto& map = impl_->sessions;
    auto it = map.find(record.window_id);
    if (it == map.end()) {
      auto sess = std::make_unique<Session>();
      sess->gate.reset(cfg.queue_depth);
      sess->window_id = record.window_id;
      it = map.emplace(record.window_id, std::move(sess)).first;
      s = it->second.get();
    } else {
      s = it->second.get();
      entry_state = s->state;
      if (s->state == CaptureSessionState::Running ||
          s->state == CaptureSessionState::Paused) {
        if (!geometryChanged(*s, record)) {
          // Idempotent re-share with unchanged geometry.
          s->minimized = record.minimized;
          s->metrics.minimized = record.minimized;
          return CaptureError::None;
        }
        need_stop = true;  // size change: recreation
      }
      // Always stop the previous worker before the join below: after a
      // SourceClosed start failure the entry stays (Ended) with its
      // worker still running.
      s->stop_worker.store(true);
      s->gate.discard();
      notifyWorker(*s);
    }
  }

  if (need_stop) {
    std::lock_guard<std::mutex> mu(impl_->mu);
    stopSessionLocked(*s, CaptureSessionState::Inactive);
  }
  if (!joinAndRelease(*s)) {
    // HI-BOX-WEDGE-ENCODER-FIX (#1): the PREVIOUS worker is STUCK
    // (hard-stalled MFT call — the encoder_wedged_leaked class). Leak
    // that session (bounded-leak model) and start a FRESH one for this
    // (re)start. `s` dangles after the leak (the entry left the map).
    // entry_state / need_stop are kept: the coalesce-timestamp block
    // below still treats this start as a recreation, and the old
    // surface is released below exactly as before (the adapter stop is
    // keyed by window_id). The stuck worker keeps running detached
    // against the leaked session — the scanner/hook thread that drove
    // this recreation is released within worker_join_timeout_ms
    // instead of freezing forever (the Dec-8 wedge class).
    leakSessionEntry(record.window_id);
    {
      std::lock_guard<std::mutex> mu(impl_->mu);
      auto sess = std::make_unique<Session>();
      sess->gate.reset(cfg.queue_depth);
      sess->window_id = record.window_id;
      s = impl_->sessions
              .emplace(record.window_id, std::move(sess))
              .first->second.get();
    }
    impl_->encoded_sink.onEncoderError(record.window_id,
                                       "worker_join_timeout_leaked");
  }
  if (need_stop) {
    // Release the adapter surface (outside the manager lock; the
    // adapter's stop path may fire onSourceError, which takes the lock).
    impl_->source.stopSurface(record.window_id);
  }

  // New encoder + sink for this (re)start (the encoder is created with
  // the per-session counting sink so every delivered frame updates the
  // session metrics).
  IVideoEncoder* enc = nullptr;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    s->sink = std::make_unique<CountingSink>(*this, record.window_id);
    s->encoder = impl_->encoder_factory.create(record.window_id, *s->sink);
    enc = s->encoder.get();
    // HI-BOX-WEDGE-ENCODER-FIX (#3): fresh encoder generation — reset
    // the stall-watchdog state. The counters/timestamps describe the
    // PREVIOUS generation; a stale enc_fed > enc_delivered would fire
    // the watchdog against the fresh encoder instantly. (The recycle
    // bound timestamps are ALSO reset: a recreation is a new lease on
    // the encoder — the bound accounts for recycles WITHIN a session's
    // running life, and the registry recreate path is separately
    // bounded by max_recreate_attempts.)
    s->enc_fed.store(0);
    s->enc_delivered.store(0);
    s->enc_last_output_us.store(0);
    s->enc_first_feed_us.store(0);
    s->stall_reported.store(false);
    s->last_feed_us = 0;
    s->last_stall_fire_us = 0;
    s->stall_recycles.clear();
    s->unrecovered_recycles = 0;  // HI-BOX-REVERT6-AND-LIVELOCK
  }

  bool encoder_ok = false;
  std::string encoder_detail;  // HI-BOX-ENC-FIX (C): the encoder's
                               // per-candidate failure detail, captured
                               // right after the failed start() — BEFORE
                               // the block below releases s->encoder
                               // (the local `enc` would dangle).
  if (enc) {
    // Codec init outside the manager lock (a backend may push to the
    // sink from start()).
    encoder_ok = enc->start(record.width_px, record.height_px, cfg.fps_hint);
    if (!encoder_ok) encoder_detail = enc->lastStartDetail();
  }
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    if (!encoder_ok) {
      s->metrics.error_count++;
      s->state = CaptureSessionState::Inactive;
      s->metrics.state = CaptureSessionState::Inactive;
      s->encoder.reset();
      s->sink.reset();
    } else {
      // Record start-time fields (geometry, identity, app session).
      s->hwnd = record.hwnd;
      s->width_px = record.width_px;
      s->height_px = record.height_px;
      s->dpi = record.dpi_scale_percent;
      s->minimized = record.minimized;
      s->app_session_id = record.app_session_id;
      s->auto_shared = s->auto_shared || auto_shared;
      {
        std::lock_guard<std::mutex> lk(s->worker_mu);
        s->fps_gate.target_fps = cfg.minimize_low_fps;
        s->fps_gate.reset(now_us);
      }
      s->fps_active.store(record.minimized &&
                          cfg.minimize_policy == MinimizePolicy::LowFps);
      s->metrics.width_px = record.width_px;
      s->metrics.height_px = record.height_px;
      s->metrics.dpi_scale_percent = record.dpi_scale_percent;
      s->metrics.minimized = record.minimized;
      s->metrics.auto_shared = s->auto_shared;
      s->metrics.queue_max_depth = s->gate.maxDepth();
      // The coalesce window only starts after an actual recreation
      // (never after the very first start: the first size change must
      // always recreate).
      if (need_stop || entry_state == CaptureSessionState::Ended)
        s->metrics.last_recreate_ts_us = now_us;
      s->metrics.keyframe_requests++;  // IDR at start / after recreation
    }
  }
  if (!encoder_ok) {
    // No worker was started and the encoder was released above: remove
    // the entry entirely (a failed share leaves no shared session).
    {
      std::lock_guard<std::mutex> mu(impl_->mu);
      impl_->sessions.erase(record.window_id);
    }
    // Notify the app sink OUTSIDE the manager lock (unlock-before-callback).
    // RW-H-023: also release any per-window state the sink retained
    // (idempotent no-op when nothing was stored).
    impl_->encoded_sink.onEncoderError(record.window_id, "start_failed");
    // HI-BOX-ENC-FIX (C): surface the encoder's per-candidate failure
    // detail through the sink — the app layer logs it as the WARN
    // event capture.encoder_start_failed, immediately preceding the
    // capture.share_failed line the caller emits for the returned
    // InternalError. Before this hook the detail was stderr-only and
    // the file log carried only reason="internal_error" (the 2026-12-04
    // live run: 10x share_failed, zero frames, not diagnosable from
    // host.log alone).
    impl_->encoded_sink.onEncoderStartFailed(record.window_id,
                                             encoder_detail);
    impl_->encoded_sink.onWindowReleased(record.window_id);
    return CaptureError::InternalError;
  }
  enc->requestKeyframe();  // outside the lock (the sink may call back)

  // Worker (re)start: create AND assign under the manager lock so a
  // concurrent teardown can never miss the thread.
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    s->stop_worker.store(false);
    s->keyframe_pending.store(false);  // fresh worker: no stale request
    s->worker_joined = false;
    s->worker = std::thread([this, s] {
      for (;;) {
        {
          std::unique_lock<std::mutex> lk(s->worker_mu);
          // HI-BOX-NO-VIDEO-FIX-V4 (Fix 2): TIMED wait — the predicate
          // is UNCHANGED; the timeout only bounds how long an idle
          // session sleeps between idle pumps (kWorkerIdleWakeMs). A
          // notified wait still returns immediately; between wakes the
          // thread is parked (blocking, ~zero CPU).
          s->worker_cv.wait_for(
              lk, std::chrono::milliseconds(kWorkerIdleWakeMs), [s] {
                return s->stop_worker.load() || s->keyframe_pending.load() ||
                       s->gate.depth() > 0;
              });
        }
        if (s->stop_worker.load() && s->gate.depth() == 0) break;
        // P1 (delivery-layer gap-episode fix, D1a Q3): the wrapper-internal
        // MEError/encode_exception recycle path is accounted by
        // noteEncoderRecycled into the SAME shared sliding window the
        // watchdog's recycles ride (no parallel counter). The exhaust
        // runs HERE — between feeds on the worker — NOT inside the sink
        // callback (it re-enters wrapper teardown; noteEncoderRecycled
        // fires from encodeFrame on this very thread).
        if (s->exhaust_encoder_deferred.exchange(false)) {
          exhaustEncoder(*s);
          break;
        }
        // HI-BOX-ENCODE-CRASH-FIX (H3): a keyframe request deferred
        // from the resume path (registry-notify thread) runs HERE —
        // on the worker thread, the only thread that touches the
        // encoder (the in-stream request mutates the encoder's inner
        // state; calling it from the notify thread while this worker
        // could still be draining pre-minimize frames was a data race
        // (UAF/double-free class)). Skipped while stopping (the session
        // is ending; joinAndRelease stops the encoder right after the
        // join).
        if (s->keyframe_pending.exchange(false) && !s->stop_worker.load()) {
          if (s->encoder) {
            // P1 (delivery-layer gap-episode fix, D1a CONFIRMED
            // 2026-12-16): the keyframe request resolves IN-STREAM —
            // the wrapper delegates to the backend (ICodecAPI
            // ForceKeyFrame preferred, COMMAND_FLUSH fallback;
            // probe-verified 2026-12-16 on the live software MFT). It
            // does NOT recycle, so it does NOT ride the exhaustion
            // budget: the P0 HI-BOX-HOST-MEM-LEAK fold bounded
            // keyframe-driven RECYCLES (the self-sustaining gap-episode
            // loop recycled ~25x/min, ~93 MB + ~14 threads per
            // generation, 2026-12-10 live sweep host PID 8772); post-
            // P1 there are no recycles on this path. The in-stream IDR
            // CLOSES the gap (the next AU is an IDR with in-band
            // SPS/PPS), so the drop-obsolete slot does not re-arm the
            // episode — the loop terminates naturally. The stall
            // accounting is NOT reset: an in-stream IDR keeps the same
            // generation (no fresh MFT), and resetting would mask a
            // real stall. WORKER-THREAD ONLY (the sole encoder thread,
            // H3 invariant).
            s->encoder->requestKeyframe();
          }
        }
        // HI-BOX-WEDGE-ENCODER-FIX (#3): mid-stream encoder-stall
        // watchdog — runs HERE (the worker thread, the sole encoder
        // thread; the requestKeyframe inside is safe by the same H3
        // invariant as the deferred keyframe above). Returns true when
        // the recycle bound was exhausted and the session was ended:
        // exit now (the gate was discarded; the remaining frames are
        // moot for a dead encoder).
        if (checkEncoderStall(*s)) break;
        CapturedFrame frame;
        if (!s->gate.pop(frame)) {
          if (s->stop_worker.load()) break;
          // HI-BOX-NO-VIDEO-FIX-V4 (Fix 2): bounded IDLE PUMP. The
          // gate is empty, but the encoder may still HOLD outputs (the
          // in-box MFT delivers a fed frame's access unit only when
          // pumped — encodeFrame alone delivers nothing). Pre-fix the
          // worker waited INDEFINITELY here, so a SPARSE stream (one
          // frame, then silence) held its IDR inside the MFT until
          // teardown: zero packets sent, client blank (2026-12-07
          // production signature: 1 frame fed over 25.8 min). The pump
          // runs HERE — the worker thread, the ONLY thread that
          // touches the encoder (HI-BOX-ENCODE-CRASH-FIX invariant) —
          // and only after encodeFrame returned, never concurrent
          // with a feed (pull-while-feeding hard-faults the MFT,
          // SEH 0xc0000005, measured 2026-11-28). Bounded
          // (kIdlePumpBudgetMs); the next iteration's timed wait
          // re-parks (non-busy). Skipped while stopping (teardown-safe:
          // the join waits at most one budget out).
          if (!s->stop_worker.load() && s->encoder) {
            s->encoder->pumpOutputs(kIdlePumpBudgetMs);
          }
          continue;
        }
        if (s->stop_worker.load()) break;
        if (s->fps_active.load()) {
          bool pass;
          // FLAKE-CAP lock order: release worker_mu BEFORE taking the
          // manager lock (the notify paths take impl_->mu -> worker_mu;
          // nesting the other way would invert the order).
          {
            std::lock_guard<std::mutex> lk(s->worker_mu);
            pass = s->fps_gate.mayCapture(monotonicUs());
          }
          if (!pass) {
            std::lock_guard<std::mutex> mu(impl_->mu);
            auto it = impl_->sessions.find(s->window_id);
            if (it != impl_->sessions.end())
              it->second->metrics.frames_dropped++;  // throttle drop
            continue;
          }
        }
        const bool ok = s->encoder && s->encoder->encodeFrame(frame);
        if (!ok) {
          std::lock_guard<std::mutex> mu(impl_->mu);
          auto it = impl_->sessions.find(s->window_id);
          if (it != impl_->sessions.end()) it->second->metrics.error_count++;
        } else {
          // HI-BOX-WEDGE-ENCODER-FIX (#3): watchdog feed bookkeeping.
          // The feed recency is the watchdog's "the stream is ACTIVE"
          // signal: a stalled stream keeps being fed (the surface keeps
          // delivering, ProcessInput keeps accepting), a sparse/idle
          // stream stops being fed. Worker-thread-local writes.
          s->enc_fed.fetch_add(1);
          const uint64_t feed_now = monotonicUs();
          if (s->enc_first_feed_us.load() == 0)
            s->enc_first_feed_us.store(feed_now);
          s->last_feed_us = feed_now;
        }
      }
      // HI-BOX-WEDGE-ENCODER-FIX (#1): the worker's LAST act — the
      // bounded-join handshake. joinAndRelease waits on worker_cv for
      // this flag instead of blocking in an unbounded join() (a stuck
      // worker — inside a hard-stalled MFT call — used to freeze the
      // calling scanner/hook thread forever). Under worker_mu with the
      // notify (the same lost-wakeup discipline as notifyWorker); the
      // flag is read ONLY by the joiner's cv-wait predicate.
      {
        std::lock_guard<std::mutex> lk(s->worker_mu);
        s->worker_exited = true;
        s->worker_cv.notify_all();
      }
    });
  }

  // Surface start (outside the manager lock; the adapter's event path
  // calls onSourceError, which takes the lock). A window that is
  // minimized at share time with the Pause policy gets no surface yet:
  // WGC delivers no frames for a minimized window; restore starts it
  // (fresh frames + IDR).
  const bool start_surface = !(record.minimized &&
                               cfg.minimize_policy == MinimizePolicy::Pause);
  // HI-BOX-INITIAL-FRAME-FIX: the Running transition MUST happen-
  // before startSurface. startSurface issues StartCapture
  // synchronously, and the WGC free-threaded pool can deliver the
  // initial composite on its OWN thread while startSurface is still
  // on the stack — onCapturedFrame drops every frame whose session
  // is not Running, so the old transition-after-start ordering
  // silently ate the initial composite (production 2026-12-11:
  // arrived=1 / emitted=1 / frames_stored=0 across ~70 min and
  // 126371 cadence invalidations — for a static XAML window that
  // ONE frame is the stream's entire content). A FAILED startSurface
  // never reaches StartCapture (it is the last step of startOnThread;
  // every failure path returns before it), so no frame can arrive in
  // the failure window — the error paths below roll the pre-set state
  // back (SourceClosed -> Ended, hard fail -> Inactive + gate
  // discard). RED test: FrameDeliveredDuringStartSurfaceIsNotDropped.
  if (start_surface) {
    std::lock_guard<std::mutex> mu(impl_->mu);
    s->surface_started = true;
    s->state = CaptureSessionState::Running;
    s->metrics.state = CaptureSessionState::Running;
  }
  CaptureError err = CaptureError::None;
  if (start_surface) {
    CaptureSurfaceRequest req;
    req.window_id = record.window_id;
    req.hwnd = record.hwnd;
    req.width_px = record.width_px;
    req.height_px = record.height_px;
    req.dpi_scale_percent = record.dpi_scale_percent;
    // HI-BOX-VIDEO-FIX (H-MEDIA): static-content frame-request cadence
    // (the adapter requests frames at this rate even when the window
    // content does not change — a static window must keep producing
    // frames, not just the initial composite).
    applyFrameRequestPolicy(impl_->config, record.window_id, req);
    err = impl_->source.startSurface(req, *this);
  }

  CaptureError start_err = CaptureError::None;
  bool failed_hard = false;  // non-SourceClosed start failure: erase entry
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    if (err != CaptureError::None) {
      s->metrics.error_count++;
      s->surface_started = false;
      if (err == CaptureError::SourceClosed) {
        // Keep the entry (Ended): the window may still be tracked and a
        // later notification retries the recreation path.
        s->state = CaptureSessionState::Ended;
        s->metrics.state = CaptureSessionState::Ended;
      } else {
        // No session: stop the worker, then join + erase below (outside
        // the manager lock — the worker's last callbacks take it).
        s->state = CaptureSessionState::Inactive;
        s->metrics.state = CaptureSessionState::Inactive;
        s->stop_worker.store(true);
        s->gate.discard();
        notifyWorker(*s);
        failed_hard = true;
      }
    } else if (start_surface) {
      // State was pre-set to Running above (HI-BOX-INITIAL-FRAME-FIX —
      // the initial composite can arrive DURING startSurface).
      s->metrics.surface_starts++;
    } else {
      s->surface_started = false;
      s->state = CaptureSessionState::Paused;
      s->metrics.state = CaptureSessionState::Paused;
      s->metrics.fps_target = 0;
    }
  }
  if (failed_hard) {
    if (joinAndRelease(*s)) {
      std::lock_guard<std::mutex> mu2(impl_->mu);
      impl_->sessions.erase(record.window_id);
    } else {
      // HI-BOX-WEDGE-ENCODER-FIX (#1): stuck worker — LEAK instead of
      // erase (erasing would destroy the session under the detached
      // thread — the 0xc0000005 / heap-corruption class). Practically
      // unreachable here (the worker was just spawned and cannot be
      // inside an encoder call yet) but the bound holds for EVERY
      // teardown path.
      leakSessionEntry(record.window_id);
    }
    // RW-H-023: the session was hard-released (a surface start failure
    // that will not be retried) — free the sink's per-window state
    // (idempotent; covers the case where the encoder pushed a keyframe
    // before the surface failed).
    impl_->encoded_sink.onWindowReleased(record.window_id);
  }
  return err;
}

// -------------------------------------------------------- registry policy

void CaptureSessionManager::onRegistryNotifications(
    const std::vector<RegistryNotification>& ns) {
  for (const auto& n : ns) onRegistryNotification(n);
}

void CaptureSessionManager::onRegistryNotification(const RegistryNotification& n) {
  const CaptureManagerConfig& cfg = impl_->config;
  const uint64_t now = nowUs();

  if (n.kind == RegistryNotificationKind::Remove) {
    // FR-04: release ONLY this session; the parent and all unrelated
    // streams keep running.
    // HI-BOX-CLOSE-FREEZE-PHASE2: DEFERRED — this runs on the dispatch
    // (window-source hook) thread, which must NEVER execute the capture
    // teardown inline: a wedged adapter/encoder/COM step (or a lock a
    // wedged teardown holds) would dead-stop the scanner for good —
    // 2026-12-10 live evidence: one clean close_app, then ZERO window
    // events ever again. Queue and return; the manager's teardown
    // thread runs the full unshareWindow (bounded joins = second
    // layer). Ordering-safe: window ids are fresh UUIDs
    // (window_registry makeUuid) and a destroyed window produces no
    // further notifications, so a queued unshare can never race a
    // re-share of the same id; duplicates are idempotent.
    requestUnshare(n.window_id);
    return;
  }

  const WindowRecord& rec = n.record;

  enum class Action { None, AutoStart, Recreate };
  Action action = Action::None;
  bool is_recreate_of_ended = false;
  bool need_pause_surface_stop = false;
  bool need_resume = false;
  bool auto_shared = false;

  {
    std::lock_guard<std::mutex> td(impl_->teardown_mu);
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(rec.window_id);
    if (n.kind == RegistryNotificationKind::Announce ||
        n.kind == RegistryNotificationKind::Reannounce) {
      if (!requiresOwnCaptureSurface(rec)) return;  // child control
      if (it == impl_->sessions.end()) {
        // FR-03 auto-share: an independently rendered surface of an
        // ALREADY-SHARED application session — any role, ANY pid
        // (session correlation comes from the registry, ADR-0006) — is
        // captured without any manual request.
        if (!rec.app_session_id.empty()) {
          for (const auto& [_, s] : impl_->sessions) {
            if (s->app_session_id == rec.app_session_id &&
                (s->state == CaptureSessionState::Running ||
                 s->state == CaptureSessionState::Paused)) {
              action = Action::AutoStart;
              break;
            }
          }
        }
      } else if (it->second->state == CaptureSessionState::Ended) {
        // Source died but the window is still tracked: recreation path
        // (IDR on restart), bounded by max_recreate_attempts.
        if (it->second->recreate_attempts < cfg.max_recreate_attempts) {
          it->second->recreate_attempts++;
          auto_shared = it->second->auto_shared;
          is_recreate_of_ended = true;
          action = Action::Recreate;
        }
      } else if (it->second->state == CaptureSessionState::Running ||
                 it->second->state == CaptureSessionState::Paused) {
        if (geometryChanged(*it->second, rec) &&
            now - it->second->metrics.last_recreate_ts_us >=
                static_cast<uint64_t>(cfg.recreate_coalesce_ms) * 1000) {
          auto_shared = it->second->auto_shared;
          action = Action::Recreate;
        }
      }
    } else if (n.kind == RegistryNotificationKind::Update) {
      if (it == impl_->sessions.end()) return;
      Session& s = *it->second;
      if (s.state == CaptureSessionState::Inactive) return;
      if (s.state == CaptureSessionState::Ended) {
        // Source died but the window is still tracked: recreation path
        // (IDR on restart), bounded by max_recreate_attempts.
        if (s.recreate_attempts < cfg.max_recreate_attempts) {
          s.recreate_attempts++;
          auto_shared = s.auto_shared;
          action = Action::Recreate;
        }
      } else {
      // Minimize transition (configurable: pause vs low-fps).
      if (rec.minimized != s.minimized) {
        if (rec.minimized) {
          s.minimized = true;
          s.metrics.minimized = true;
          if (cfg.minimize_policy == MinimizePolicy::Pause &&
              s.state == CaptureSessionState::Running) {
            s.state = CaptureSessionState::Paused;
            s.metrics.state = CaptureSessionState::Paused;
            s.metrics.fps_target = 0;
            s.surface_started = false;
            need_pause_surface_stop = true;
          } else if (cfg.minimize_policy == MinimizePolicy::LowFps &&
                     s.state == CaptureSessionState::Running) {
            std::lock_guard<std::mutex> lk(s.worker_mu);
            s.fps_gate.target_fps = cfg.minimize_low_fps;
            s.fps_gate.reset(now);
            s.fps_active.store(true);
            s.metrics.fps_target = cfg.minimize_low_fps;
          }
        } else {
          s.minimized = false;
          s.metrics.minimized = false;
          if (s.state == CaptureSessionState::Paused) {
            need_resume = true;  // fresh surface + fresh frame + IDR
          } else {
            std::lock_guard<std::mutex> lk(s.worker_mu);
            s.fps_gate.reset(now);
            s.fps_active.store(false);
            s.metrics.fps_target = 0;
          }
        }
      }
      // Size/dpi change: recreation (coalesced for interactive resize,
      // FR-06). Position-only moves never recreate (WGC tracks the
      // window); a resize while paused is remembered and applied on
      // restore.
      if (s.state == CaptureSessionState::Paused) {
        if (geometryChanged(s, rec)) {
          s.width_px = rec.width_px;
          s.height_px = rec.height_px;
          s.dpi = rec.dpi_scale_percent;
          s.metrics.width_px = rec.width_px;
          s.metrics.height_px = rec.height_px;
          s.metrics.dpi_scale_percent = rec.dpi_scale_percent;
        }
      } else if (geometryChanged(s, rec) &&
                 now - s.metrics.last_recreate_ts_us >=
                     static_cast<uint64_t>(cfg.recreate_coalesce_ms) * 1000) {
        auto_shared = s.auto_shared;
        action = Action::Recreate;
      }
      }  // else: not Ended
    }
  }

  if (need_pause_surface_stop) {
    // Idempotent adapter call outside the manager lock.
    impl_->source.stopSurface(rec.window_id);
  }

  if (action == Action::AutoStart || action == Action::Recreate) {
    // AutoStart: the auto-share policy started it (no manual request).
    // Recreate: keep the existing session's auto_shared flag.
    const bool as = (action == Action::AutoStart) ? true : auto_shared;
    // HI-BOX-NO-VIDEO-FIX (Fix 3/4): the startSession result was
    // DISCARDED pre-fix — a failed registry-driven start (e.g. the
    // zero-geometry guard) left NO log line, so a failed auto-start
    // was indistinguishable from a running session in host.log (the
    // explicit share path at app/AppController.cpp logs its own
    // capture.share_failed; this path had no equivalent). Report the
    // typed error through the encoded sink (unlock-before-callback
    // channel, like onEncoderStartFailed): None = the session started
    // (the app layer logs the INFO success line), otherwise the app
    // layer logs the WARN failure line.
    const CaptureError auto_err = startSession(rec, as, now);
    impl_->encoded_sink.onAutoStartResult(rec.window_id, auto_err);
  }

  if (need_resume) {
    // Restore: fresh surface + fresh frame request + IDR (FR-03: resume
    // with a fresh frame request).
    std::lock_guard<std::mutex> td(impl_->teardown_mu);
    bool do_start = false;
    CaptureSurfaceRequest req;
    {
      std::lock_guard<std::mutex> mu(impl_->mu);
      auto it = impl_->sessions.find(rec.window_id);
      if (it != impl_->sessions.end() &&
          it->second->state == CaptureSessionState::Paused &&
          it->second->encoder) {
        do_start = true;
        req.window_id = it->second->window_id;
        req.hwnd = it->second->hwnd;
        req.width_px = it->second->width_px;
        req.height_px = it->second->height_px;
        req.dpi_scale_percent = it->second->dpi;
        // HI-BOX-VIDEO-FIX (H-MEDIA): the resumed surface carries the
        // same static-content frame-request policy (re-read live — the
        // client's target may have changed while the window was
        // minimized).
        applyFrameRequestPolicy(impl_->config, it->second->window_id, req);
        // HI-BOX-INITIAL-FRAME-FIX: the Running transition happens-
        // before startSurface (same race as the start path — the WGC
        // pool can deliver the post-restore composite WHILE
        // startSurface is on the stack, and onCapturedFrame drops
        // non-Running frames). A failed startSurface never reaches
        // StartCapture, so the failure branch below rolls the state
        // back to Paused cleanly.
        it->second->surface_started = true;
        it->second->state = CaptureSessionState::Running;
        it->second->metrics.state = CaptureSessionState::Running;
      }
    }
    CaptureError err = CaptureError::None;
    if (do_start) err = impl_->source.startSurface(req, *this);
    bool resume_failed = false;
    // Pinned: teardown_mu is held above (unshare/recreate serialize
    // on it), so the Session cannot be destroyed while `resumed` is
    // used below.
    Session* resumed = nullptr;
    {
      std::lock_guard<std::mutex> mu(impl_->mu);
      auto it = impl_->sessions.find(rec.window_id);
      if (it == impl_->sessions.end()) return;
      Session& s = *it->second;
      if (err == CaptureError::None) {
        // State was pre-set to Running above (HI-BOX-INITIAL-FRAME-FIX
        // — the post-restore composite can arrive DURING startSurface).
        s.metrics.surface_starts++;
        s.metrics.keyframe_requests++;  // IDR after resume
        {
          std::lock_guard<std::mutex> lk(s.worker_mu);
          s.fps_gate.reset(now);
        }
        s.fps_active.store(false);
        s.metrics.fps_target = 0;
        // HI-BOX-ENCODE-CRASH-FIX (H3): the IDR request is DEFERRED to
        // the session worker (flag + notify below). Pre-fix this block
        // captured `enc = s.encoder.get()` and the code after the
        // block called enc->requestKeyframe() — on the registry-notify
        // thread — while the worker could still be draining
        // pre-minimize frames (the Pause path stops the SURFACE, not
        // the worker): requestKeyframe -> recycle mutates the
        // encoder's inner MFT state concurrently with the worker's
        // encodeFrame reading it — a data race (UAF/double-free
        // class). The worker is the only thread allowed to touch the
        // encoder (see the worker loop).
        s.keyframe_pending.store(true);
        resumed = &s;
      } else {
        // HI-BOX-INITIAL-FRAME-FIX: roll back the pre-set Running
        // (a failed startSurface never reached StartCapture, so no
        // frame arrived in the window). The session stays Paused; the
        // next restore retry starts it again.
        s.surface_started = false;
        s.state = CaptureSessionState::Paused;
        s.metrics.state = CaptureSessionState::Paused;
        s.metrics.error_count++;  // the next restore retry
        // HI-BOX-VIDEO-FIX (H-MEDIA): this failure used to be
        // metrics-only — invisible in the host log. Report it to the
        // encoded sink (the app layer logs the WARN event
        // capture.resume_failed with the window identity + typed error
        // token); the session stays Paused and the next restore
        // transition retries.
        resume_failed = true;
      }
    }
    if (resume_failed) {
      // Unlock-before-callback (the sink may take its own locks; it
      // never re-enters the manager in production — the app-layer
      // logging sink writes the structured log line only).
      impl_->encoded_sink.onSurfaceResumeFailed(rec.window_id, err);
    }
    if (resumed) {
      // Wake the worker so it performs the deferred requestKeyframe
      // (keyframe_pending is in the worker's cv predicate — no lost
      // wakeup). Lock order: teardown_mu (held) -> worker_mu, a
      // sub-order of the manager's fixed teardown_mu -> mu ->
      // worker_mu order.
      notifyWorker(*resumed);
    }
  }
}

// ------------------------------------------------------- IFrameConsumer

void CaptureSessionManager::onCapturedFrame(const CapturedFrame& frame) {
  std::lock_guard<std::mutex> mu(impl_->mu);
  auto it = impl_->sessions.find(frame.window_id);
  if (it == impl_->sessions.end()) return;
  Session& s = *it->second;
  if (s.state != CaptureSessionState::Running) return;
  s.metrics.frames_received++;
  if (frame.timestamp_us > s.metrics.last_frame_ts_us)
    s.metrics.last_frame_ts_us = frame.timestamp_us;
  const uint64_t drops_before = s.gate.droppedCount();
  s.gate.submit(frame);
  s.metrics.frames_dropped += s.gate.droppedCount() - drops_before;
  notifyWorker(s);
}

void CaptureSessionManager::onSourceError(const std::string& window_id,
                                          CaptureError error) {
  const CaptureManagerConfig& cfg = impl_->config;
  WindowRecord restart_rec;
  bool restart = false;
  bool auto_shared = false;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(window_id);
    if (it == impl_->sessions.end()) return;
    Session& s = *it->second;
    s.metrics.error_count++;
    if (error == CaptureError::SourceClosed &&
        (s.state == CaptureSessionState::Running ||
         s.state == CaptureSessionState::Paused)) {
      // The adapter's surface is gone; the session is marked Ended and
      // immediately recreated (recreation path: fresh surface + IDR)
      // while the window is still shared. Other sessions are untouched
      // (FR-04 isolation).
      s.surface_started = false;
      s.state = CaptureSessionState::Ended;
      s.metrics.state = CaptureSessionState::Ended;
      s.stop_worker.store(true);
      s.gate.discard();
      notifyWorker(s);
      // HI-BOX-WEDGE-ENCODER-FIX (#3): debounce the recreation. A
      // SourceClosed BURST (the resize-churn signature: the WGC
      // surface dies on every resize step; the Dec-8 wedge evidence
      // ended with a leaked '[wgc] start ... size=937x661' resized
      // from 901x601 with NO matching stop) used to restart the
      // surface + encoder on EVERY error — bypassing
      // recreate_coalesce_ms and feeding the scanner-wedge churn (each
      // restart is unbounded-join territory on the scanner thread).
      // The restart is DEFERRED when the last recreation is inside the
      // coalesce window: the session stays Ended and the next registry
      // notification retries it (the Ended recreate path, bounded by
      // max_recreate_attempts). The attempt budget is NOT consumed by
      // a deferral (the check precedes the increment).
      const uint64_t coalesce_us =
          static_cast<uint64_t>(cfg.recreate_coalesce_ms) * 1000;
      if (s.recreate_attempts < cfg.max_recreate_attempts &&
          nowUs() - s.metrics.last_recreate_ts_us >= coalesce_us) {
        s.recreate_attempts++;
        restart = true;
        auto_shared = s.auto_shared;
        restart_rec.window_id = s.window_id;
        restart_rec.hwnd = s.hwnd;
        restart_rec.width_px = s.width_px;
        restart_rec.height_px = s.height_px;
        restart_rec.dpi_scale_percent = s.dpi;
        restart_rec.minimized = s.minimized;
        restart_rec.app_session_id = s.app_session_id;
        restart_rec.surface_kind = WindowSurfaceKind::IndependentTopLevel;
      }
    } else if (error == CaptureError::SourceUnavailable &&
               (s.state == CaptureSessionState::Running ||
                s.state == CaptureSessionState::Paused)) {
      // Permanent surface failure (OS consent revoked, capture
      // creation denied): the session is Ended WITHOUT a recreation
      // retry — retrying would spin against the refusal; re-sharing
      // requires a user action (consent) or a new explicit share.
      s.surface_started = false;
      s.state = CaptureSessionState::Ended;
      s.metrics.state = CaptureSessionState::Ended;
      s.stop_worker.store(true);
      s.gate.discard();
      notifyWorker(s);
    }
  }
  if (restart) startSession(restart_rec, auto_shared, nowUs());
}

// ------------------------------------------------- encoder-stall watchdog

// HI-BOX-WEDGE-ENCODER-FIX (#3): mid-stream encoder-stall watchdog.
// WORKER-THREAD ONLY (the sole encoder thread — the requestKeyframe
// below is safe by the same H3 invariant as the deferred keyframe
// handling in the worker loop; no lock is held at any call).
//
// WHY: the in-box software H264 encoder hard-stalls mid stream (input
// accepted, no output, no MEError — measured live 2026-12-08/09:
// delivered_fps=0.0 for minutes while media_stats kept logging).
// Detection existed ONLY at stop() time (h264_encoder_mf.cpp
// encoder_wedged_leaked), so recovery was purely EXTERNAL (the client
// gap-resync keyframe request) and a stalled stream stayed frozen
// until a user poked it — and every recycle is exactly the churn that
// feeds the #1 scanner wedge. The worker now recycles the encoder
// PROACTIVELY (requestKeyframe == full recycle on the paced wrapper:
// drain + stop + fresh MFT) instead of waiting to be poked.
//
// Fire condition (all must hold):
//  * frames fed but nothing encoded back (enc_fed > enc_delivered —
//    input in flight, output starved);
//  * the stall window elapsed since the last output (or the first feed
//    when nothing was ever emitted);
//  * feeding is RECENT — a stalled stream keeps being fed (the surface
//    keeps delivering, ProcessInput keeps accepting), while a
//    sparse/idle stream stops being fed; its pending output is
//    lookahead, not a stall, and recycling would leak a COM set for
//    nothing (the V4 idle-pump signature: 1 frame over 25.8 min);
//  * the per-fire cooldown elapsed — after a recycle, the fresh
//    encoder gets a full window to prove output. enc_fed > enc_delivered
//    stays true across a recycle until the new generation's output
//    catches up; without the cooldown the watchdog would re-fire every
//    iteration and exhaust the bound instantly.
//
// Returns true when the recycle bound was EXHAUSTED and the session
// was ended (the worker must exit).
bool CaptureSessionManager::checkEncoderStall(Session& s) {
  const uint64_t threshold_ms = impl_->config.encoder_stall_watchdog_ms;
  if (threshold_ms == 0) return false;  // watchdog disabled
  if (s.stop_worker.load()) return false;

  const uint64_t fed = s.enc_fed.load();
  const uint64_t delivered = s.enc_delivered.load();
  if (fed == 0 || fed <= delivered) return false;  // nothing in flight

  const uint64_t now = monotonicUs();
  const uint64_t threshold_us = threshold_ms * 1000;
  const uint64_t last_out = s.enc_last_output_us.load();
  const uint64_t ref = last_out != 0 ? last_out : s.enc_first_feed_us.load();
  if (ref == 0 || now - ref < threshold_us) return false;
  // Feed recency (see above).
  if (s.last_feed_us != 0 && now - s.last_feed_us > threshold_us) return false;
  // Per-fire cooldown (see above).
  if (s.last_stall_fire_us != 0 && now - s.last_stall_fire_us < threshold_us)
    return false;

  // Recycle bound (bounded-leak model): each recycle leaks one COM set
  // under the bounded-leak model and is exactly the churn that feeds
  // the scanner wedge. K recycles in T -> end the session with an
  // error instead of leaking forever.
  const uint64_t window_us =
      static_cast<uint64_t>(impl_->config.encoder_recycle_window_ms) * 1000;
  while (!s.stall_recycles.empty() && now - s.stall_recycles.front() > window_us)
    s.stall_recycles.erase(s.stall_recycles.begin());
  if (s.stall_recycles.size() >= impl_->config.encoder_recycle_max) {
    exhaustEncoder(s);
    return true;
  }
  // HI-BOX-REVERT6-AND-LIVELOCK: the sliding-window bound ALONE is
  // UNREACHABLE at the production recycle cadence — every recycle
  // blocks the worker ~30 s in drainLocked (kRecycleDrainMs,
  // app/PacedMfH264Encoder.hpp), so recycles fire at a ~32 s period and
  // THREE span ~64 s > the 60 s window: the window only ever retains 2
  // timestamps, the bound of 3 is NEVER reached, exhaustEncoder NEVER
  // fired, and the stalled session zombified forever (proven 2026-12-09:
  // encoder_recycle_exhausted=0 + encoder_recovered=0 across the whole
  // log, a ~32-34 s stall/recycle cadence = the 30 s drain). The
  // consecutive-UNRECOVERED counter below is cadence-INDEPENDENT:
  // stall_reported is exchanged by noteEncoded when output resumes (the
  // recovery signal) — false here => delivery recovered since the last
  // stall report => a fresh streak; still set => the last recycle did
  // NOT restore delivery => the streak grows. After
  // encoder_recycle_max consecutive unrecovered recycles the session
  // ends (the window bound stays as the fast-cadence leak-rate bound).
  if (!s.stall_reported.load()) s.unrecovered_recycles = 0;
  if (s.unrecovered_recycles >= impl_->config.encoder_recycle_max) {
    exhaustEncoder(s);
    return true;
  }
  s.unrecovered_recycles++;
  s.stall_recycles.push_back(now);
  s.last_stall_fire_us = now;
  s.stall_reported.store(true);

  // Observability: the established error channel (the app layer logs
  // WARN capture.encoded_error reason=encoder_stalled — the same
  // channel as encoder_wedged_leaked, so the existing monitoring keeps
  // working). noteEncoderError takes impl_->mu ALONE (no worker_mu is
  // held here — the fixed lock order impl_->mu -> worker_mu holds).
  //
  // HI-BOX-ENCODER-FEED-FIX (observability): carry the per-frame
  // watchdog counters on the stall event so a future stall is NOT
  // silent. fed/delivered/pend answer the wedge-diagnosis question
  // "was the feed active and how much is in flight when the output
  // stopped" — the 2026-12-09 wedge (recycle re-smokes the MFT but the
  // stream never recovers; frames_stored frozen across recycles) could
  // not be told apart from a dead feed because the event carried no
  // counters. House token convention (h264_encoder_mf.cpp
  // "encode_failed 0x%08X"): the stable "encoder_stalled" prefix is
  // kept verbatim, the space-separated counter suffix is safe (only
  // "start_failed" is exact-filtered). Structured tokens only — never
  // payload / window contents / secrets (AGENTS rule 9). `fed` and
  // `delivered` were loaded at the top of this call (worker thread is
  // the sole feeder; no concurrent update inside this function).
  {
    char buf[96];
    const uint64_t pend = fed > delivered ? fed - delivered : 0;
    snprintf(buf, sizeof(buf), "encoder_stalled fed=%llu del=%llu pend=%llu",
             static_cast<unsigned long long>(fed),
             static_cast<unsigned long long>(delivered),
             static_cast<unsigned long long>(pend));
    noteEncoderError(s.window_id, buf);
  }
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(s.window_id);
    if (it != impl_->sessions.end()) it->second->metrics.keyframe_requests++;
  }
  // Proactive recycle: requestKeyframe on the paced wrapper == full
  // recycle (drain + stop + fresh MFT -> fresh IDR). Worker thread —
  // the sole encoder thread (H3 invariant).
  if (s.encoder) {
    s.encoder->requestKeyframe();
    // HI-BOX-MFT-STALL-FIX (Part 2): the recycle started a fresh
    // encoder generation — reset the watchdog feed/output accounting
    // (the exhaustion bookkeeping above is deliberately KEPT) so the
    // fresh generation gets its fair window from its first feed
    // instead of the very next check re-firing on the stale
    // generation's last-output/backlog state and killing it before
    // it reaches its first output (the software MFT's lookahead).
    resetStallAccountingForRecycle(s);
  }
  return false;
}

// HI-BOX-WEDGE-ENCODER-FIX (#3): the recycle bound is exhausted — end
// the session instead of leaking COM sets forever. WORKER-THREAD ONLY
// (the sole encoder thread — stop() is safe here; the backend applies
// its own bounded-leak model). The session stays in the map (Ended):
// the registry-driven recreate path can retry it within the existing
// max_recreate_attempts bound. The adapter surface is NOT stopped here
// (an adapter join from the worker thread is the #1 wedge class; the
// surface is released by the next teardown/recreate — frames of an
// Ended session are dropped, so the stream is stopped from the
// client's perspective either way).
void CaptureSessionManager::exhaustEncoder(Session& s) {
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    s.state = CaptureSessionState::Ended;
    s.metrics.state = CaptureSessionState::Ended;
    s.metrics.error_count++;
  }
  s.stop_worker.store(true);
  s.gate.discard();
  if (s.encoder) s.encoder->stop();
  noteEncoderError(s.window_id, "encoder_recycle_exhausted");
  // HI-BOX-MFT-STALL-FIX (work item 2): queue this TERMINALLY ended
  // window for client notification. The app layer (ProductionWindowSink,
  // window-source thread) drains this and emits window_remove/share_
  // stopped so the client tears down the dead video window. Without it
  // the client's frozen window persisted with "Video channel: Open" (the
  // confirmed live gap: no session-end event was sent after exhaustion).
  // The session stays in the map (Ended) for the registry recreate path;
  // this is a client-visible notification handoff, not a session removal.
  {
    std::lock_guard<std::mutex> mu(impl_->terminated_mu);
    impl_->terminated_windows.push_back(s.window_id);
  }
}

// ------------------------------------------------------- encoded bookkeep

void CaptureSessionManager::noteEncoded(const std::string& window_id,
                                        const EncodedFrame& frame) {
  bool recovered = false;
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(window_id);
    if (it != impl_->sessions.end()) {
      Session& s = *it->second;
      s.metrics.frames_delivered++;
      // HI-BOX-WEDGE-ENCODER-FIX (#3): watchdog bookkeeping — the
      // encoder produced output. enc_delivered is the watchdog's
      // "output resumed" signal (enc_fed > enc_delivered = input in
      // flight with nothing encoded back).
      s.enc_delivered.fetch_add(1);
      s.enc_last_output_us.store(monotonicUs());
      // A stall was reported for this session and output resumed: the
      // proactive recycle recovered the stream. Fire the recovery
      // event at most once per stall episode (the exchange re-arms on
      // the next stall report).
      if (s.stall_reported.exchange(false)) recovered = true;
    }
  }
  if (recovered)
    impl_->encoded_sink.onEncoderRecovered(window_id);  // outside the lock
  impl_->encoded_sink.onEncodedFrame(frame);  // outside the lock
}

void CaptureSessionManager::noteEncoderError(const std::string& window_id,
                                             const std::string& reason) {
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(window_id);
    if (it != impl_->sessions.end()) it->second->metrics.error_count++;
  }
  impl_->encoded_sink.onEncoderError(window_id, reason);  // outside the lock
}

void CaptureSessionManager::noteEncoderAdopted(
    const std::string& window_id, const std::string& encoder,
    const std::string& fallback_detail) {
  // HI-BOX-NO-VIDEO-FIX (Fix 7): pure forward — no metrics to update.
  // Outside the lock like the sibling notes (the app sink may log).
  impl_->encoded_sink.onEncoderAdopted(window_id, encoder, fallback_detail);
}

void CaptureSessionManager::noteEncoderRecycled(
    const std::string& window_id, const std::string& trigger) {
  // HI-BOX-CLOSE-FREEZE-PHASE3 (H-FOUND): forward — the recycle is a
  // generation event (no metrics; the stall/recovery accounting rides
  // encoder_stalled / encoder_recovered / encoder_recycle_exhausted).
  // Outside the lock like the sibling notes (the app sink may log).
  // Encoder-worker thread (the sink-callback thread contract).
  //
  // P1 (delivery-layer gap-episode fix, D1a Q3) exhaustion-accounting
  // fold: the wrapper-internal recycle path (MEError re-establishment —
  // trigger "meerror"; MFT C++ exception — "other") rides the SAME
  // shared sliding window the watchdog's recycles ride — no parallel
  // counter. The forensic "gap_keyframe" / "stall" values are counted
  // too (a recycle tagged with either is a recycle — the pre-P1 shapes;
  // post-P1 they must not fire). The by-design envelope recycle
  // ("recreate" — the async/hardware batch envelope re-establishing
  // after the startup grace) keeps the logging but does NOT consume the
  // budget: it is not a failure class (the 2026-12-10 storm was
  // failure-class recycles on a HEALTHY share). The exhaust itself is
  // DEFERRED to the worker loop top (this runs INSIDE the sink callback
  // — exhaustEncoder re-enters wrapper teardown).
  {
    std::lock_guard<std::mutex> lock(impl_->mu);
    auto it = impl_->sessions.find(window_id);
    if (it != impl_->sessions.end()) {
      Session& s = *it->second;
      if (trigger == "meerror" || trigger == "other" ||
          trigger == "gap_keyframe" || trigger == "stall") {
        const uint64_t now = nowUs();
        const uint64_t window_us = static_cast<uint64_t>(
                                       impl_->config.encoder_recycle_window_ms) *
                                   1000;
        while (!s.stall_recycles.empty() &&
               now - s.stall_recycles.front() > window_us)
          s.stall_recycles.erase(s.stall_recycles.begin());
        if (s.stall_recycles.size() >= impl_->config.encoder_recycle_max) {
          s.exhaust_encoder_deferred.store(true);
        } else {
          s.stall_recycles.push_back(now);
        }
      }
    }
  }
  impl_->encoded_sink.onEncoderRecycled(window_id, trigger);
}

void CaptureSessionManager::noteKeyframeRequested(
    const std::string& window_id, uint64_t requests, uint64_t frame_seq) {
  // P1 (delivery-layer gap-episode fix): pure forward — the gap-episode
  // accounting line (no metrics). Outside the lock like the sibling
  // notes (the app sink may log). Encoder-worker thread (the sink-
  // callback thread contract).
  impl_->encoded_sink.onKeyframeRequested(window_id, requests, frame_seq);
}

void CaptureSessionManager::noteKeyframeInstream(
    const std::string& window_id, const std::string& result) {
  // P1: pure forward — the in-stream keyframe result line (no metrics).
  // Outside the lock like the sibling notes (the app sink may log).
  // Encoder-worker thread (the sink-callback thread contract).
  impl_->encoded_sink.onKeyframeInstream(window_id, result);
}

}  // namespace remotewindows::core
