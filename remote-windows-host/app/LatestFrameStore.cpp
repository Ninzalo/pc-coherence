#include "app/LatestFrameStore.hpp"

#include <cstdio>

namespace remotewindows::app {

void LatestFrameStore::onEncodedFrame(const core::EncodedFrame& frame) {
  std::lock_guard<std::mutex> lk(mu_);
  encoded_total_++;
  latest_[frame.window_id] = frame;  // drop-obsolete: one frame per window
  // TEMP (T2-DEBUG-2, remove before merge): structured write log —
  // the keyframe flag + frame_seq per write (drop-point measurement).
  std::fprintf(stderr, "[STOREDIAG] win=%s seq=%llu kf=%d total=%llu\n",
               frame.window_id.c_str(),
               static_cast<unsigned long long>(frame.frame_seq),
               frame.keyframe ? 1 : 0,
               static_cast<unsigned long long>(encoded_total_));
  std::fflush(stderr);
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
