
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
  std::atomic<bool> fps_active{false};
  FpsGate fps_gate;  // guarded by worker_mu; the worker is its only user
  uint32_t recreate_attempts = 0;  // guarded by the manager mutex

  CaptureSessionMetrics metrics;
};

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
};

// ------------------------------------------------------------- lifecycle

CaptureSessionManager::CaptureSessionManager(ICaptureSurfaceSource& source,
                                             IVideoEncoderFactory& encoder_factory,
                                             IEncodedFrameConsumer& encoded_sink,
                                             CaptureManagerConfig config)
    : impl_(std::unique_ptr<Impl>(new Impl{source, encoder_factory,
                                           encoded_sink, config})) {}

CaptureSessionManager::~CaptureSessionManager() {
  const std::vector<std::string> ids = sharedWindowIds();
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

// Join the worker and release the encoder. teardown_mu held; the
// manager lock is NOT held (the worker's last callbacks take it).
void CaptureSessionManager::joinAndRelease(Session& s) {
  if (s.worker.joinable() && !s.worker_joined) s.worker.join();
  s.worker_joined = true;
  if (s.encoder) {
    s.encoder->stop();
    s.encoder.reset();
  }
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
  for (const auto& [id, _] : impl_->sessions) out.push_back(id);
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
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(window_id);
    if (it != impl_->sessions.end()) sp = it->second.get();
  }
  if (sp) {
    sp->surface_started = false;
    joinAndRelease(*sp);
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(window_id);
    if (it != impl_->sessions.end()) impl_->sessions.erase(it);
  }
  // RW-H-023 (H-MEDIA): the session is fully released — tell the app
  // encoded sink to free any per-window state it retained (the
  // LatestFrameStore drops its drop-obsolete latest frame + the §9.5
  // keyframe anchor for the window). Idempotent; a sink with no
  // per-window state is a no-op. Called OUTSIDE the manager lock
  // (unlock-before-callback, per the sink contract).
  impl_->encoded_sink.onWindowReleased(window_id);
  return CaptureError::None;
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
  joinAndRelease(*s);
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
        // HI-BOX-ENCODE-CRASH-FIX (H3): a keyframe request deferred
        // from the resume path (registry-notify thread) runs HERE —
        // on the worker thread, the only thread that touches the
        // encoder. requestKeyframe -> recycle mutates the encoder's
        // inner state (drain + EOS + fresh MFT); calling it from the
        // notify thread while this worker could still be draining
        // pre-minimize frames was a data race (UAF/double-free class).
        // Skipped while stopping (the session is ending;
        // joinAndRelease stops the encoder right after the join).
        if (s->keyframe_pending.exchange(false) && !s->stop_worker.load()) {
          if (s->encoder) s->encoder->requestKeyframe();
        }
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
        }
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
      s->surface_started = true;
      s->state = CaptureSessionState::Running;
      s->metrics.state = CaptureSessionState::Running;
      s->metrics.surface_starts++;
    } else {
      s->surface_started = false;
      s->state = CaptureSessionState::Paused;
      s->metrics.state = CaptureSessionState::Paused;
      s->metrics.fps_target = 0;
    }
  }
  if (failed_hard) {
    joinAndRelease(*s);
    {
      std::lock_guard<std::mutex> mu2(impl_->mu);
      impl_->sessions.erase(record.window_id);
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
    unshareWindow(n.window_id);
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
        s.surface_started = true;
        s.state = CaptureSessionState::Running;
        s.metrics.state = CaptureSessionState::Running;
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
        s.metrics.error_count++;  // stays Paused; the next restore retry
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
      if (s.recreate_attempts < cfg.max_recreate_attempts) {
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

// ------------------------------------------------------- encoded bookkeep

void CaptureSessionManager::noteEncoded(const std::string& window_id,
                                        const EncodedFrame& frame) {
  {
    std::lock_guard<std::mutex> mu(impl_->mu);
    auto it = impl_->sessions.find(window_id);
    if (it != impl_->sessions.end())
      it->second->metrics.frames_delivered++;
  }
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

}  // namespace remotewindows::core
