#ifndef RWH_APP_LATESTFRAMESTORE_HPP
#define RWH_APP_LATESTFRAMESTORE_HPP

// RW-H-014 (H-FOUND): the app-layer sink for the capture pipeline's
// encoded frames. Implements core::IEncodedFrameConsumer (write side,
// the capture manager's encoded_sink) with DROP-OBSOLETE semantics
// (FR-06): per window_id exactly ONE encoded frame is retained — the
// most recent — and older frames are dropped, never queued. It also
// implements net::IMediaFrameProvider (read side): the media push
// loop (net::MediaServer) reads the latest frame per stream and sends
// at most one packet per stream per tick; a consumer that lags behind
// the encoder resynchronizes on the next keyframe, so no stale video
// is ever queued for the wire.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "core/capture_encoder.hpp"
#include "network/media_server.hpp"

namespace remotewindows::core {
class FrameRateService;  // RW-H-021 (FR-06 host): per-window FPS pacer
}

namespace remotewindows::app {

class LatestFrameStore : public core::IEncodedFrameConsumer,
                         public net::IMediaFrameProvider {
 public:
  // IEncodedFrameConsumer (called on the per-session capture worker
  // thread; thread-safe).
  void onEncodedFrame(const core::EncodedFrame& frame) override;
  void onEncoderError(const std::string& window_id,
                      const std::string& reason) override;

  // net::IMediaFrameProvider (media push loop read side; thread-safe).
  // Latest-frame access (drop-obsolete: one frame per window_id).
  std::optional<core::EncodedFrame> latest(const std::string& window_id) const override;
  // The §9.5 anchor: the most recent KEYFRAME per window_id, retained
  // separately from the drop-obsolete latest() slot. Keyframes arrive
  // only at encoder batch boundaries, so between boundaries latest()
  // holds a non-keyframe; a fresh media consumer must still be able to
  // start on a keyframe. Overwritten by each newer keyframe (bounded:
  // one frame per window_id).
  std::optional<core::EncodedFrame> latestKeyframe(const std::string& window_id) const override;
  // RW-H-023 (H-MEDIA): free the per-window retained state (the
  // drop-obsolete latest frame + the §9.5 keyframe anchor) when a capture
  // session for window_id is fully released (unshared / closed / ended).
  // Called by the CaptureSessionManager; idempotent. Without this the
  // store would retain one latest frame + one keyframe per window
  // FOREVER — a slow, unbounded memory leak as windows come and go.
  void onWindowReleased(const std::string& window_id) override;
  // Every window_id that has produced at least one frame in this
  // process (for the media stream binder; the shared-window set from
  // the capture manager is the authoritative removal signal).
  std::vector<std::string> knownWindowIds() const override;

  // Diagnostics (structured counters only — never payload content).
  uint64_t encodedTotal() const;
  uint64_t errorTotal() const;
  std::string firstError() const;  // first encoder error token; "" if none

  // RW-H-021 (FR-06 host): the per-window FPS pacer. When set, the
  // encode sink consults the pacer BEFORE storing an AU: a DROPPED AU
  // (a target lower than the capture rate, or paused) does NOT advance
  // the drop-obsolete latest() slot, so the media push loop (which
  // emits the latest AU per stream) EMITS at the target rate — the FPS
  // policy is enforced in the push path (frame drop), NOT the WGC
  // capture (the capture stays event-driven at the display refresh
  // rate). Keyframes are retained by the pacer (never dropped when the
  // target is > 0), so the §9.5 keyframe anchor + decode resync are
  // preserved. nullptr = no pacing (pre-injection behavior unchanged).
  // `pacer` must outlive the store (the production AppController
  // declares the pacer before the store references it stops).
  void setFpsPacer(core::FrameRateService* pacer) { pacer_ = pacer; }
  // A monotonic now() in microseconds (default: steady_clock). Tests
  // inject a simulated clock for deterministic pacing.
  void setNowUs(std::function<uint64_t()> now) { now_us_ = std::move(now); }

 private:
  uint64_t nowUs() const;
  mutable std::mutex mu_;
  std::map<std::string, core::EncodedFrame> latest_;
  // §9.5 anchor: the most recent keyframe per window_id, retained
  // alongside latest_ (overwritten by each newer keyframe).
  std::map<std::string, core::EncodedFrame> latest_key_;
  uint64_t encoded_total_ = 0;
  uint64_t error_total_ = 0;
  std::string first_error_;
  core::FrameRateService* pacer_ = nullptr;  // RW-H-021 (FR-06 host)
  std::function<uint64_t()> now_us_;
};

}  // namespace remotewindows::app

#endif  // RWH_APP_LATESTFRAMESTORE_HPP
