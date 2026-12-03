
// RW-H-021 (H-MEDIA, plan FR-06 host half): the portable per-window FPS
// policy + push-loop pacer. See core/frame_rate_service.hpp for the
// documented pacing (frame drop, keyframe retention, never-drop-first-
// re-sync-keyframe) and measured-FPS semantics.

#include "core/frame_rate_service.hpp"

#include <algorithm>

namespace remotewindows::core {

FrameRateService::FrameRateService(const WindowRegistry* registry, Config config)
    : registry_(registry), config_(std::move(config)) {}

// ------------------------------------------------------------------- handle

protocol::StreamStatus FrameRateService::handle(
    const protocol::FrameRateRequest& req, bool paired, uint64_t now_us) {
  protocol::StreamStatus ss;
  ss.window_id = req.window_id;

  // PROTOCOL §6: pairing IS the authorization. An unpaired request is
  // DENIED and NOTHING is applied (no pacer mutation at all).
  if (!paired) {
    ss.state = protocol::StreamState::ERROR;
    ss.error_code = "not_paired";
    return ss;
  }

  // Range: 0 (paused) .. kFrameRateMaxFps (240) are the wire-valid values
  // (0 = paused per the proto). A target ABOVE the wire max is REJECTED
  // (typed invalid_fps; nothing applied) — the wire validation already
  // drops target > 240 (fps_out_of_range), so this is defensive for
  // direct calls. Chosen documented behavior: reject, don't clamp (an
  // absurd rate is a client bug; the wire bound is the contract).
  if (req.target_fps > config_.max_fps) {
    ss.state = protocol::StreamState::ERROR;
    ss.error_code = "invalid_fps";
    return ss;
  }

  // Target resolution: window_id (durable UUID) -> live registry record
  // (the same opaque-token source the input router + window-action/resize
  // services use). Unknown -> typed not_found; NOTHING is applied (never
  // a wild handle — not even a pacer entry is created). Resolved OUTSIDE
  // the service mutex (the registry has its own; avoid holding both).
  const bool known =
      registry_ && registry_->find(req.window_id).has_value();
  if (!known) {
    ss.state = protocol::StreamState::ERROR;
    ss.error_code = "not_found";
    return ss;
  }

  // Apply the per-window target (the push-loop paces to it). A target
  // change forces the next frame through (last_emit cleared — the FpsGate
  // reset contract, FR-09) so the new rate takes effect immediately; the
  // measured window is rolling (it converges to the new rate over the
  // window).
  {
    std::lock_guard<std::mutex> lk(mu_);
    applyTargetLocked(req.window_id, req.target_fps, now_us);
  }

  // The measured (actual) emitted rate — the real AU rate, NOT the
  // requested target (e.g. a 30 fps source with a 60 target measures 30).
  ss.state = protocol::StreamState::RUNNING;
  ss.actual_fps = measuredFps(req.window_id, now_us);
  return ss;
}

// -------------------------------------------------------------------- push

bool FrameRateService::push(const EncodedFrame& frame, uint64_t now_us) {
  std::lock_guard<std::mutex> lk(mu_);
  WindowPace& p = paceLocked(frame.window_id);

  // Paused (target 0): no AU is emitted. The encoder keeps running; a
  // resume re-establishes a fresh IDR (the first emitted frame after the
  // pause is a keyframe via markResync / the encoder re-establish).
  if (p.target_fps == 0) {
    ++p.dropped;
    return false;
  }
  // The ideal frame interval (a double — 1e6/target is NOT biased by
  // integer truncation, which would skew the measured rate low).
  const double interval_us = 1e6 / static_cast<double>(p.target_fps);

  // KEYFRAME RETENTION: keyframes (IDR) are the decoder's resync points —
  // they are NEVER dropped (dropping them would break decode after any
  // drop). This also guarantees the "never drop the first keyframe of a
  // re-sync" rule: a re-sync's first frame is an IDR, and it is emitted.
  // Emitting the keyframe resets the phase so the next non-keyframe is
  // due a full interval later (the keyframe IS the emitted frame).
  if (frame.keyframe) {
    p.next_emit_us = static_cast<double>(now_us) + interval_us;
    p.awaiting_resync_keyframe = false;
    recordEmitLocked(p, now_us);
    ++p.emitted;
    ++p.keyframes_emitted;
    return true;
  }

  // Non-keyframe.
  // Undecodable without the resync IDR: while awaiting the re-sync
  // keyframe, drop P/B-frames (they reference a state the decoder does
  // not have yet).
  if (p.awaiting_resync_keyframe) {
    ++p.dropped;
    return false;
  }
  // Paced to the target interval (drift-corrected phase accumulator):
  // emit when the frame's timestamp reaches the ideal next-emit time,
  // then advance the phase by the interval. A target at/above the
  // capture rate makes every AU due (every AU emitted); a lower target
  // drops the extras to hit the rate.
  if (static_cast<double>(now_us) >= p.next_emit_us) {
    p.next_emit_us += interval_us;
    recordEmitLocked(p, now_us);
    ++p.emitted;
    return true;
  }
  ++p.dropped;
  return false;
}

// ---------------------------------------------------------------- measured

double FrameRateService::measuredFps(const std::string& window_id,
                                     uint64_t now_us) const {
  std::lock_guard<std::mutex> lk(mu_);
  const auto it = windows_.find(window_id);
  if (it == windows_.end()) return 0.0;
  WindowPace p = it->second;  // copy: prune without mutating the shared map
  pruneLocked(p, now_us);
  return measuredFpsLocked(p, now_us);
}

uint32_t FrameRateService::targetFps(const std::string& window_id) const {
  std::lock_guard<std::mutex> lk(mu_);
  const auto it = windows_.find(window_id);
  if (it == windows_.end()) return 0;
  return it->second.target_fps;
}

bool FrameRateService::hasPacerEntry(const std::string& window_id) const {
  std::lock_guard<std::mutex> lk(mu_);
  return windows_.find(window_id) != windows_.end();
}

bool FrameRateService::isKnown(const std::string& window_id) const {
  return registry_ && registry_->find(window_id).has_value();
}

// ---------------------------------------------------------------- lifecycle

void FrameRateService::registerWindow(const std::string& window_id,
                                      uint64_t now_us) {
  std::lock_guard<std::mutex> lk(mu_);
  // Idempotent: a re-register does NOT change an applied target — it only
  // (re)marks the re-sync point (a (re)shared window's next emitted AU is
  // a keyframe, §9.5) so the decoder can resync.
  WindowPace& p = paceLocked(window_id);
  if (!windows_.count(window_id)) {
    p.target_fps = config_.default_fps;  // every AU until a client target
  }
  p.awaiting_resync_keyframe = true;
  (void)now_us;
}

bool FrameRateService::unregisterWindow(const std::string& window_id) {
  std::lock_guard<std::mutex> lk(mu_);
  return windows_.erase(window_id) > 0;
}

void FrameRateService::markResync(const std::string& window_id,
                                  uint64_t now_us) {
  std::lock_guard<std::mutex> lk(mu_);
  if (windows_.find(window_id) == windows_.end()) return;
  windows_.at(window_id).awaiting_resync_keyframe = true;
  (void)now_us;
}

// ---------------------------------------------------------------- counters

uint64_t FrameRateService::emitted(const std::string& window_id) const {
  std::lock_guard<std::mutex> lk(mu_);
  const auto it = windows_.find(window_id);
  return it == windows_.end() ? 0 : it->second.emitted;
}

uint64_t FrameRateService::dropped(const std::string& window_id) const {
  std::lock_guard<std::mutex> lk(mu_);
  const auto it = windows_.find(window_id);
  return it == windows_.end() ? 0 : it->second.dropped;
}

uint64_t FrameRateService::keyframesEmitted(const std::string& window_id)
    const {
  std::lock_guard<std::mutex> lk(mu_);
  const auto it = windows_.find(window_id);
  return it == windows_.end() ? 0 : it->second.keyframes_emitted;
}

size_t FrameRateService::windowCount() const {
  std::lock_guard<std::mutex> lk(mu_);
  return windows_.size();
}

// ------------------------------------------------------------------ locked

FrameRateService::WindowPace& FrameRateService::paceLocked(
    const std::string& window_id) {
  // A window that is not registered yet is paced to the default (every AU
  // emitted) — the pacer is the push-loop's authoritative gate, so a
  // first-sight AU still gets a (default) policy rather than being
  // silently dropped.
  auto it = windows_.find(window_id);
  if (it == windows_.end()) {
    WindowPace p;
    p.target_fps = config_.default_fps;
    p.awaiting_resync_keyframe = true;
    it = windows_.emplace(window_id, std::move(p)).first;
  }
  return it->second;
}

void FrameRateService::pruneLocked(WindowPace& p, uint64_t now_us) const {
  while (!p.emit_times.empty() &&
         now_us - p.emit_times.front() > config_.measured_window_us)
    p.emit_times.pop_front();
}

void FrameRateService::recordEmitLocked(WindowPace& p, uint64_t now_us) {
  p.emit_times.push_back(now_us);
  pruneLocked(p, now_us);
}

double FrameRateService::measuredFpsLocked(WindowPace& p,
                                           uint64_t now_us) const {
  pruneLocked(p, now_us);
  if (p.emit_times.empty()) return 0.0;
  // The rate over the RETAINED span (the measured window, or the elapsed
  // time since the first retained emit when the window is underfilled —
  // so a freshly-started stream reports its real early rate, not 0).
  uint64_t span_us = now_us - p.emit_times.front();
  if (span_us > config_.measured_window_us)
    span_us = config_.measured_window_us;
  if (span_us == 0) return static_cast<double>(p.emit_times.size());
  return static_cast<double>(p.emit_times.size()) / (static_cast<double>(span_us) / 1e6);
}

void FrameRateService::applyTargetLocked(const std::string& window_id,
                                         uint32_t target_fps,
                                         uint64_t now_us) {
  WindowPace& p = paceLocked(window_id);
  p.target_fps = target_fps;
  // A target change forces the next frame through (the FpsGate reset
  // contract, FR-09) so the new rate takes effect immediately: the
  // phase accumulator is reset to NOW (the next frame is due), and the
  // measured window is rolling (converges over the window).
  p.next_emit_us = static_cast<double>(now_us);
}

}  // namespace remotewindows::core
