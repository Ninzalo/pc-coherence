#include "app/LatestFrameStore.hpp"

#include <chrono>

#include "core/frame_rate_service.hpp"

namespace remotewindows::app {

void LatestFrameStore::onEncodedFrame(const core::EncodedFrame& frame) {
  // RW-H-021 (FR-06 host): FPS pacing (frame drop in the push path). If a
  // pacer is set and it says DROP (target below the capture rate, or
  // paused), this AU does NOT advance the drop-obsolete latest() slot —
  // the media push loop keeps emitting the last EMITTED frame at the
  // target rate. Keyframes are retained by the pacer (never dropped when
  // the target > 0), so the §9.5 keyframe anchor (latest_key_) and decode
  // resync are preserved; the WGC capture cadence is unchanged (the pacer
  // sits AFTER encode, before store).
  if (pacer_ && !pacer_->push(frame, nowUs())) return;
  {
    std::lock_guard<std::mutex> lk(mu_);
    encoded_total_++;
    latest_[frame.window_id] = frame;  // drop-obsolete: one frame per window
    if (frame.keyframe) {
      // §9.5 anchor: retain the most recent keyframe separately from the
      // drop-obsolete latest slot. Keyframes arrive only at encoder batch
      // boundaries, so between boundaries latest() holds a non-keyframe;
      // a fresh media consumer must still be able to start on a keyframe
      // (the media push loop's first-packet-must-be-keyframe gate).
      latest_key_[frame.window_id] = frame;
    }
    // HI-BOX-NO-VIDEO-FIX-V6 (Fix 1): bump the store generation so a
    // media push loop parked in waitForFrame() wakes IMMEDIATELY
    // (event-driven delivery replaces the blind 20 ms poll — the
    // delivery-starvation fix; see network/media_server.hpp).
    frame_generation_++;
  }
  // Notify OUTSIDE the lock: the generation bump above is under mu_
  // (the waiter's predicate runs under mu_), so no wakeup is lost;
  // notifying under the lock would only lengthen the store path on
  // the capture worker thread.
  frame_cv_.notify_all();
}

void LatestFrameStore::onEncoderError(const std::string& window_id,
                                      const std::string& reason) {
  // RW-H-021 (FR-06 host): an encoder error forces a re-establish (a fresh
  // IDR is the next frame). Mark the pacer's re-sync point so the next
  // EMITTED AU is a keyframe (the decoder resyncs on it).
  if (pacer_) pacer_->markResync(window_id, nowUs());
  std::lock_guard<std::mutex> lk(mu_);
  error_total_++;
  if (first_error_.empty() && !reason.empty()) first_error_ = reason;
}

uint64_t LatestFrameStore::nowUs() const {
  if (now_us_) return now_us_();
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::optional<core::EncodedFrame> LatestFrameStore::latest(
    const std::string& window_id) const {
  std::lock_guard<std::mutex> lk(mu_);
  auto it = latest_.find(window_id);
  if (it == latest_.end()) return std::nullopt;
  return it->second;
}

std::optional<core::EncodedFrame> LatestFrameStore::latestKeyframe(
    const std::string& window_id) const {
  std::lock_guard<std::mutex> lk(mu_);
  auto it = latest_key_.find(window_id);
  if (it == latest_key_.end()) return std::nullopt;
  return it->second;
}

void LatestFrameStore::onWindowReleased(const std::string& window_id) {
  // RW-H-023 (H-MEDIA): the capture session for this window is fully
  // released — free the per-window retained state. Idempotent (a double
  // release erases nothing the second time).
  std::lock_guard<std::mutex> lk(mu_);
  latest_.erase(window_id);
  latest_key_.erase(window_id);
}

std::vector<std::string> LatestFrameStore::knownWindowIds() const {
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<std::string> out;
  out.reserve(latest_.size());
  for (const auto& [id, f] : latest_) out.push_back(id);
  return out;
}

// HI-BOX-NO-VIDEO-FIX-V6 (Fix 1): the event-driven wake (see the
// IMediaFrameProvider comment in network/media_server.hpp). The
// generation is bumped under mu_ in onEncodedFrame (the waiter's
// predicate runs under mu_ — no lost wakeup); the notify there is
// outside the lock. The timeout keeps the wait bounded: a silent
// producer still lets the push loop re-sync streams and keeps
// MediaServer::stop() latency at <= kPushTickMs.
uint64_t LatestFrameStore::frameGeneration() const {
  std::lock_guard<std::mutex> lk(mu_);
  return frame_generation_;
}

void LatestFrameStore::waitForFrame(uint64_t since_generation,
                                    std::chrono::milliseconds timeout) const {
  std::unique_lock<std::mutex> lk(mu_);
  frame_cv_.wait_for(lk, timeout, [this, since_generation] {
    return frame_generation_ != since_generation;
  });
}

uint64_t LatestFrameStore::encodedTotal() const {
  std::lock_guard<std::mutex> lk(mu_);
  return encoded_total_;
}

uint64_t LatestFrameStore::errorTotal() const {
  std::lock_guard<std::mutex> lk(mu_);
  return error_total_;
}

std::string LatestFrameStore::firstError() const {
  std::lock_guard<std::mutex> lk(mu_);
  return first_error_;
}

}  // namespace remotewindows::app
