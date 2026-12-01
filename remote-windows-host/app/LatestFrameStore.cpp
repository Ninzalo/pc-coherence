#include "app/LatestFrameStore.hpp"

namespace remotewindows::app {

void LatestFrameStore::onEncodedFrame(const core::EncodedFrame& frame) {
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
}

void LatestFrameStore::onEncoderError(const std::string& window_id,
                                      const std::string& reason) {
  (void)window_id;
  std::lock_guard<std::mutex> lk(mu_);
  error_total_++;
  if (first_error_.empty() && !reason.empty()) first_error_ = reason;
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

std::vector<std::string> LatestFrameStore::knownWindowIds() const {
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<std::string> out;
  out.reserve(latest_.size());
  for (const auto& [id, f] : latest_) out.push_back(id);
  return out;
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
