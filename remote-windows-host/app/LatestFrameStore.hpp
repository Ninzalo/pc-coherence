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
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "core/capture_encoder.hpp"
#include "network/media_server.hpp"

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
  // Every window_id that has produced at least one frame in this
  // process (for the media stream binder; the shared-window set from
  // the capture manager is the authoritative removal signal).
  std::vector<std::string> knownWindowIds() const;

  // Diagnostics (structured counters only — never payload content).
  uint64_t encodedTotal() const;
  uint64_t errorTotal() const;
  std::string firstError() const;  // first encoder error token; "" if none

 private:
  mutable std::mutex mu_;
  std::map<std::string, core::EncodedFrame> latest_;
  // §9.5 anchor: the most recent keyframe per window_id, retained
  // alongside latest_ (overwritten by each newer keyframe).
  std::map<std::string, core::EncodedFrame> latest_key_;
  uint64_t encoded_total_ = 0;
  uint64_t error_total_ = 0;
  std::string first_error_;
};

}  // namespace remotewindows::app

#endif  // RWH_APP_LATESTFRAMESTORE_HPP
