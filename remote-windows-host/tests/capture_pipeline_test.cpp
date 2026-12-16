
// RW-H-011 (H-MEDIA): portable capture-session pipeline tests —
// FR-03/FR-04/FR-06: per-window independence, auto-share of auxiliary
// surfaces (any pid, same app session — correlation from the real
// WindowRegistry), parent retention, minimize pause/low-fps, size-change
// recreation, bounded drop-obsolete gate, per-session metrics,
// SourceClosed isolation, consent typing.
//
// Portable: scripted registry events (the same seam the Win32 adapter
// drives) + a fake ICaptureSurfaceSource/IVideoEncoder. The registry is
// the REAL core::WindowRegistry — notifications are forwarded to the
// manager exactly as the app layer will do it.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "core/capture_session_manager.hpp"
#include "core/encoder_candidates.hpp"
#include "core/encoder_fallback.hpp"
#include "core/window_registry.hpp"

using namespace remotewindows;

namespace {

// ------------------------------------------------------------------ fakes

// Scripted capture source: records start/stop calls + geometry, can
// inject typed errors (ConsentRequired at start, SourceClosed async).
class FakeSource : public core::ICaptureSurfaceSource {
 public:
  struct StartRec {
    uint32_t width = 0, height = 0, dpi = 100;
    // HI-BOX-VIDEO-FIX (H-MEDIA): the static-content frame-request
    // cadence carried in the request (0 = event-driven only).
    uint32_t frame_req_fps = 0;
    bool frame_req_live = false;
  };

  core::CaptureError startSurface(const core::CaptureSurfaceRequest& req,
                                  core::IFrameConsumer& consumer) override {
    bool deliver_during = false;
    core::CaptureError result = core::CaptureError::None;
    {
      std::lock_guard<std::mutex> lk(mu_);
      starts_[req.window_id]++;
      start_geos_[req.window_id].push_back(
          {req.width_px, req.height_px, req.dpi_scale_percent,
           req.frame_request_fps, req.frame_request_fps_live != nullptr});
      // A NULL std::function assigned into an optional would still
      // register as "has a value" — store presence explicitly.
      if (req.frame_request_fps_live)
        last_frame_req_live_ = req.frame_request_fps_live;
      else
        last_frame_req_live_.reset();
      auto it = fail_next_starts_.find(req.window_id);
      if (it != fail_next_starts_.end() && it->second > 0) {
        it->second--;
        running_[req.window_id] = false;
        result = core::CaptureError::SourceClosed;  // scripted adapter failure
      } else {
        running_[req.window_id] = true;
        consumers_[req.window_id] = &consumer;
        if (frame_during_start_.has_value() &&
            *frame_during_start_ == req.window_id) {
          frame_during_start_.reset();
          deliver_during = true;
        }
      }
    }
    if (result != core::CaptureError::None) return result;
    if (deliver_during) {
      // HI-BOX-INITIAL-FRAME-FIX: deliver OUTSIDE the lock (the same
      // discipline as emit()): the consumer callback runs manager code
      // that takes the manager lock — emitting under this source's lock
      // would nest the two locks in the wrong order.
      core::CapturedFrame f;
      f.window_id = req.window_id;
      f.seq = 0;
      f.timestamp_us = 1;
      f.width = req.width_px;
      f.height = req.height_px;
      f.format = core::CaptureFrameFormat::Bgra8;
      f.pixels.assign(static_cast<size_t>(req.width_px) * req.height_px * 4,
                      0x11);
      consumer.onCapturedFrame(f);
    }
    return core::CaptureError::None;
  }

  core::CaptureError stopSurface(const std::string& window_id) override {
    std::lock_guard<std::mutex> lk(mu_);
    stops_[window_id]++;
    running_[window_id] = false;
    return core::CaptureError::None;
  }

  bool isRunning(const std::string& window_id) const override {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = running_.find(window_id);
    return it != running_.end() && it->second;
  }

  // test knobs (set BEFORE the call they script)
  void scriptSourceClosedOnNextStart(const std::string& window_id, int n) {
    std::lock_guard<std::mutex> lk(mu_);
    fail_next_starts_[window_id] = n;
  }

  // HI-BOX-INITIAL-FRAME-FIX: script a frame delivery DURING
  // startSurface — the WGC free-threaded pool can deliver the initial
  // composite while StartCapture is still on the start call stack
  // (before the manager's post-start Running transition). The frame
  // goes through the consumer exactly like a real FrameArrived.
  // One-shot (consumed by the matching startSurface).
  void scriptFrameDuringStart(const std::string& window_id) {
    std::lock_guard<std::mutex> lk(mu_);
    frame_during_start_ = window_id;
  }

  // Deliver a frame / async error through the stored consumer.
  void emit(const core::CapturedFrame& frame) {
    core::IFrameConsumer* c = nullptr;
    {
      std::lock_guard<std::mutex> lk(mu_);
      auto it = consumers_.find(frame.window_id);
      if (it != consumers_.end()) c = it->second;
    }
    if (c) c->onCapturedFrame(frame);
  }
  void fail(const std::string& window_id, core::CaptureError error) {
    core::IFrameConsumer* c = nullptr;
    {
      std::lock_guard<std::mutex> lk(mu_);
      auto it = consumers_.find(window_id);
      if (it != consumers_.end()) c = it->second;
    }
    if (c) c->onSourceError(window_id, error);
  }

  // test queries
  int startCount(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = starts_.find(id);
    return it == starts_.end() ? 0 : it->second;
  }
  int stopCount(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = stops_.find(id);
    return it == stops_.end() ? 0 : it->second;
  }
  std::vector<StartRec> startGeos(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = start_geos_.find(id);
    return it == start_geos_.end() ? std::vector<StartRec>{}
                                   : it->second;
  }
  // HI-BOX-VIDEO-FIX (H-MEDIA): the LIVE frame-request callback the
  // adapter re-queries on every cadence tick (captured at the last
  // startSurface) — the seam through which a client frame_rate_request
  // re-paces a RUNNING surface without a restart.
  std::optional<std::function<uint32_t()>> lastFrameReqLive() const {
    std::lock_guard<std::mutex> lk(mu_);
    return last_frame_req_live_;
  }

 private:
  mutable std::mutex mu_;
  std::map<std::string, int> starts_;
  std::map<std::string, int> stops_;
  std::map<std::string, bool> running_;
  std::map<std::string, std::vector<StartRec>> start_geos_;
  std::map<std::string, core::IFrameConsumer*> consumers_;
  std::map<std::string, int> fail_next_starts_;
  std::optional<std::string> frame_during_start_;
  std::optional<std::function<uint32_t()>> last_frame_req_live_;
};

// Per-encoder counters (one stats object per encoder instance; the
// factory replaces it on every (re)start).
struct FakeEncoderStats {
  std::atomic<int> started{0};
  std::atomic<int> keyframe_requests{0};
  std::atomic<int> encoded{0};
  std::atomic<int> keyframe_frames{0};
  std::atomic<int> delay_us{0};
  std::atomic<uint32_t> width{0};
  std::atomic<uint32_t> height{0};
  // HI-BOX-ENC-FIX test knobs (set by the factory at create time,
  // before the manager calls start — no concurrent access): script
  // start() to fail and carry a per-candidate failure detail.
  bool fail_start = false;
  std::string start_detail;
  // HI-BOX-ENCODE-CRASH-FIX (H3) test hooks: thread-affinity
  // recording. requestKeyframe MUST run on the per-session worker
  // thread (the encoder's only thread): pre-fix the resume path
  // called it directly on the registry-notify thread while the worker
  // could still be draining pre-minimize frames (data race).
  // encode_thread = the thread of the FIRST encodeFrame call (= the
  // worker); request_threads = the caller thread of EVERY
  // requestKeyframe call (in call order).
  std::mutex th_mu;
  std::vector<std::thread::id> request_threads;
  std::thread::id encode_thread;
  bool encode_thread_set = false;
};

class FakeEncoder : public core::IVideoEncoder {
 public:
  FakeEncoder(std::string id, core::IEncodedFrameConsumer& sink,
              std::shared_ptr<FakeEncoderStats> st)
      : id_(std::move(id)), sink_(sink), st_(std::move(st)) {}

  bool start(uint32_t width, uint32_t height, uint32_t /*fps*/) override {
    st_->started++;
    st_->width = width;
    st_->height = height;
    pending_keyframe_ = false;
    // HI-BOX-ENC-FIX: scripted start failure (the encoder-first
    // share path).
    if (st_->fail_start) return false;
    // HI-BOX-NO-VIDEO-FIX (Fix 7): mirror the production MFT backend —
    // a successful start reports the adoption through the sink chain
    // (CountingSink -> noteEncoderAdopted -> the app sink).
    sink_.onEncoderAdopted(id_, "fake_avc_dx12", "");
    return true;
  }
  std::string lastStartDetail() const override { return st_->start_detail; }
  bool encodeFrame(const core::CapturedFrame& frame) override {
    {
      // HI-BOX-ENCODE-CRASH-FIX (H3): the first encodeFrame caller IS
      // the per-session worker thread — record its identity for the
      // thread-affinity assertions.
      std::lock_guard<std::mutex> lk(st_->th_mu);
      if (!st_->encode_thread_set) {
        st_->encode_thread = std::this_thread::get_id();
        st_->encode_thread_set = true;
      }
    }
    const int d = st_->delay_us.load();
    if (d > 0) std::this_thread::sleep_for(std::chrono::microseconds(d));
    core::EncodedFrame ef;
    ef.window_id = id_;
    ef.source_seq = frame.seq;
    ef.frame_seq = frame_seq_++;
    ef.keyframe = pending_keyframe_;
    if (ef.keyframe) {
      pending_keyframe_ = false;
      st_->keyframe_frames++;
    }
    ef.payload = {0xAB, 0xCD};
    st_->encoded++;
    sink_.onEncodedFrame(ef);
    return true;
  }
  void requestKeyframe() override {
    {
      // HI-BOX-ENCODE-CRASH-FIX (H3): record the caller thread.
      std::lock_guard<std::mutex> lk(st_->th_mu);
      st_->request_threads.push_back(std::this_thread::get_id());
    }
    pending_keyframe_ = true;
    st_->keyframe_requests++;
  }
  void stop() override {}

 private:
  std::string id_;
  core::IEncodedFrameConsumer& sink_;
  std::shared_ptr<FakeEncoderStats> st_;
  bool pending_keyframe_ = false;
  uint32_t frame_seq_ = 0;
};

class FakeEncoderFactory : public core::IVideoEncoderFactory {
 public:
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id,
      core::IEncodedFrameConsumer& sink) override {
    auto st = std::make_shared<FakeEncoderStats>();
    {
      std::lock_guard<std::mutex> lk(mu_);
      stats_[window_id] = st;
      auto it = fail_start_.find(window_id);
      if (it != fail_start_.end()) {
        st->fail_start = true;
        st->start_detail = it->second;
      }
    }
    return std::make_unique<FakeEncoder>(window_id, sink, std::move(st));
  }
  std::shared_ptr<FakeEncoderStats> current(const std::string& window_id) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = stats_.find(window_id);
    return it == stats_.end() ? nullptr : it->second;
  }
  // HI-BOX-ENC-FIX test knob: script the NEXT encoder created for
  // `window_id` to fail start() with the given per-candidate detail
  // (set BEFORE the share call that creates the encoder).
  void scriptStartFailure(const std::string& window_id,
                          const std::string& detail) {
    std::lock_guard<std::mutex> lk(mu_);
    fail_start_[window_id] = detail;
  }

 private:
  std::mutex mu_;
  std::map<std::string, std::shared_ptr<FakeEncoderStats>> stats_;
  std::map<std::string, std::string> fail_start_;
};

class EncodedSink : public core::IEncodedFrameConsumer {
 public:
  void onEncodedFrame(const core::EncodedFrame& frame) override {
    std::lock_guard<std::mutex> lk(mu_);
    frames_.push_back(frame);
  }
  void onEncoderError(const std::string& window_id,
                      const std::string& reason) override {
    std::lock_guard<std::mutex> lk(mu_);
    errors_.emplace_back(window_id, reason);
  }
  // HI-BOX-VIDEO-FIX (H-MEDIA, Fix 3): the manager's resume-time
  // surface-start failure (previously metrics-only — invisible).
  void onSurfaceResumeFailed(const std::string& window_id,
                             core::CaptureError error) override {
    std::lock_guard<std::mutex> lk(mu_);
    resume_failures_.emplace_back(window_id, error);
  }
  // HI-BOX-ENC-FIX (H-MEDIA, Fix C): the manager's encoder start()
  // failure + the encoder's per-candidate detail (previously
  // stderr-only — invisible in the host file log).
  void onEncoderStartFailed(const std::string& window_id,
                            const std::string& detail) override {
    std::lock_guard<std::mutex> lk(mu_);
    encoder_start_failures_.emplace_back(window_id, detail);
  }
  // HI-BOX-NO-VIDEO-FIX (H-FOUND, Fix 3/4): the manager's
  // registry-driven start result (previously DISCARDED — a failed
  // auto-start left no signal at all).
  void onAutoStartResult(const std::string& window_id,
                         core::CaptureError error) override {
    std::lock_guard<std::mutex> lk(mu_);
    autostart_results_.emplace_back(window_id, error);
  }
  // HI-BOX-NO-VIDEO-FIX (H-MEDIA, Fix 7): the encoder backend's
  // adoption report (previously stderr-only).
  void onEncoderAdopted(const std::string& window_id,
                        const std::string& encoder,
                        const std::string& fallback_detail) override {
    std::lock_guard<std::mutex> lk(mu_);
    adopted_.emplace_back(window_id, encoder, fallback_detail);
  }
  // HI-BOX-WEDGE-ENCODER-FIX (#3): the encoder output RESUMED after an
  // encoder_stalled report (the proactive recycle recovered the
  // stream).
  void onEncoderRecovered(const std::string& window_id) override {
    std::lock_guard<std::mutex> lk(mu_);
    recovered_.push_back(window_id);
  }
  // P1 (delivery-layer gap-episode fix): the recycle generation event
  // now carries its TRIGGER (the wrapper's recycle() chokepoint tags
  // every path: meerror / recreate / other post-P1; gap_keyframe /
  // stall are forensic values that must NOT fire post-P1).
  void onEncoderRecycled(const std::string& window_id,
                         const std::string& trigger) override {
    std::lock_guard<std::mutex> lk(mu_);
    recycled_.emplace_back(window_id, trigger);
  }
  // P1: the gap-episode accounting + in-stream keyframe result lines
  // (the wrapper's emissions, forwarded through CountingSink -> the
  // manager -> this app-side sink).
  void onKeyframeRequested(const std::string& window_id, uint64_t requests,
                           uint64_t frame_seq) override {
    std::lock_guard<std::mutex> lk(mu_);
    keyframe_requested_.emplace_back(window_id, requests, frame_seq);
  }
  void onKeyframeInstream(const std::string& window_id,
                          const std::string& result) override {
    std::lock_guard<std::mutex> lk(mu_);
    keyframe_instream_.emplace_back(window_id, result);
  }
  int countFor(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    int n = 0;
    for (const auto& f : frames_)
      if (f.window_id == window_id) n++;
    return n;
  }
  size_t errorCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return errors_.size();
  }
  int resumeFailureCount(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    int n = 0;
    for (const auto& [id, err] : resume_failures_)
      if (id == window_id) n++;
    return n;
  }
  core::CaptureError lastResumeFailure(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = resume_failures_.rbegin(); it != resume_failures_.rend();
         ++it)
      if (it->first == window_id) return it->second;
    return core::CaptureError::None;
  }
  // HI-BOX-ENC-FIX queries.
  int encoderStartFailureCount(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    int n = 0;
    for (const auto& [id, d] : encoder_start_failures_)
      if (id == window_id) n++;
    return n;
  }
  std::string lastEncoderStartFailure(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = encoder_start_failures_.rbegin();
         it != encoder_start_failures_.rend(); ++it)
      if (it->first == window_id) return it->second;
    return std::string();
  }
  // HI-BOX-NO-VIDEO-FIX queries.
  int autoStartResultCount(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    int n = 0;
    for (const auto& [id, err] : autostart_results_)
      if (id == window_id) n++;
    return n;
  }
  core::CaptureError lastAutoStartResult(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = autostart_results_.rbegin();
         it != autostart_results_.rend(); ++it)
      if (it->first == window_id) return it->second;
    return core::CaptureError::SourceUnavailable;  // never reported
  }
  int encoderAdoptedCount(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    int n = 0;
    for (const auto& [id, enc, d] : adopted_)
      if (id == window_id) n++;
    return n;
  }
  std::string lastEncoderAdopted(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = adopted_.rbegin(); it != adopted_.rend(); ++it)
      if (std::get<0>(*it) == window_id) return std::get<1>(*it);
    return std::string();
  }
  // HI-BOX-WEDGE-ENCODER-FIX (#3) queries.
  int recoveredCount(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    int n = 0;
    for (const auto& id : recovered_)
      if (id == window_id) n++;
    return n;
  }
  // True when an onEncoderError with EXACTLY this (window_id, reason)
  // was recorded (the watchdog / leak-event tokens).
  bool hasError(const std::string& window_id,
                const std::string& reason) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& [id, r] : errors_)
      if (id == window_id && r == reason) return true;
    return false;
  }

  // HI-BOX-ENCODER-FEED-FIX (observability): match an error token by its
  // stable PREFIX. The stall event now carries a counter suffix
  // ("encoder_stalled fed=N del=M pend=K"), so exact matching no longer
  // works; the prefix is the stable part. Structured tokens only.
  bool hasErrorPrefix(const std::string& window_id,
                      const std::string& prefix) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& [id, r] : errors_)
      if (id == window_id && r.size() >= prefix.size() &&
          r.compare(0, prefix.size(), prefix) == 0)
        return true;
    return false;
  }

  // P1 (delivery-layer gap-episode fix) queries.
  int recycledCount(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    int n = 0;
    for (const auto& [id, t] : recycled_)
      if (id == window_id) n++;
    return n;
  }
  // True when an onEncoderRecycled with EXACTLY this (window_id,
  // trigger) was recorded (the trigger-field observability pin).
  bool hasRecycledWithTrigger(const std::string& window_id,
                              const std::string& trigger) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& [id, t] : recycled_)
      if (id == window_id && t == trigger) return true;
    return false;
  }
  int keyframeRequestedCount(const std::string& window_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    int n = 0;
    for (const auto& e : keyframe_requested_)
      if (std::get<0>(e) == window_id) n++;
    return n;
  }
  // True when the (window_id, requests, frame_seq) gap-episode
  // accounting tuple was recorded.
  bool hasKeyframeRequested(const std::string& window_id, uint64_t requests,
                            uint64_t frame_seq) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& e : keyframe_requested_)
      if (std::get<0>(e) == window_id && std::get<1>(e) == requests &&
          std::get<2>(e) == frame_seq)
        return true;
    return false;
  }
  // True when the (window_id, result) in-stream keyframe result tuple
  // was recorded.
  bool hasKeyframeInstream(const std::string& window_id,
                           const std::string& result) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& [id, r] : keyframe_instream_)
      if (id == window_id && r == result) return true;
    return false;
  }

 private:
  mutable std::mutex mu_;
  std::vector<core::EncodedFrame> frames_;
  std::vector<std::pair<std::string, std::string>> errors_;
  std::vector<std::pair<std::string, core::CaptureError>> resume_failures_;
  std::vector<std::pair<std::string, std::string>> encoder_start_failures_;
  std::vector<std::pair<std::string, core::CaptureError>> autostart_results_;
  std::vector<std::tuple<std::string, std::string, std::string>> adopted_;
  std::vector<std::string> recovered_;
  // P1 recorders.
  std::vector<std::pair<std::string, std::string>> recycled_;
  std::vector<std::tuple<std::string, uint64_t, uint64_t>> keyframe_requested_;
  std::vector<std::pair<std::string, std::string>> keyframe_instream_;
};

// ---------------------------------------------------------------- helpers

core::CapturedFrame frame(const std::string& wid, uint64_t seq,
                          uint64_t ts_us, uint32_t w = 8, uint32_t h = 8) {
  core::CapturedFrame f;
  f.window_id = wid;
  f.seq = seq;
  f.timestamp_us = ts_us;
  f.width = w;
  f.height = h;
  f.format = core::CaptureFrameFormat::Bgra8;
  f.pixels.assign(w * h * 4, 0x11);
  return f;
}

template <typename Pred>
bool waitFor(Pred pred, int timeout_ms = 5000) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    if (pred()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return pred();
}

// ---------------------------------------------------------------------------
// P1 (delivery-layer gap-episode fix, D1a CONFIRMED 2026-12-16) helpers:
// source-shape pins for the Win32-only encoder seam. The production
// encoder files (app/PacedMfH264Encoder.hpp, win32/video/h264_encoder_mf.cpp,
// app/AppController.cpp) do NOT compile on macOS (house rule — AGENTS.md),
// so the seam behavior cannot be executed portably. Per the P1 sub-plan
// TDD escape hatch the discriminator is a SOURCE-SHAPE PIN: it reads the
// production TEXT and asserts the dispatch shape. Pre-fix it fails RED for
// the right reason (the wrapper's requestKeyframe recycles — the storm
// trigger); the integrator's behavioral partial revert (the wrapper
// returning to recycle(), keeping the new API surface) flips it RED again.
// ---------------------------------------------------------------------------

// Read a whole text file from the remote-windows-host tree root
// (RWH_TEST_HOST_SRC_DIR, set in tests/CMakeLists.txt).
std::string ReadHostSource(const std::string& rel_path) {
  const std::string path = std::string(RWH_TEST_HOST_SRC_DIR) + "/" + rel_path;
  std::ifstream f(path);
  EXPECT_TRUE(f.good()) << "cannot open " << path;
  if (!f.good()) return std::string();
  return std::string((std::istreambuf_iterator<char>(f)),
                     std::istreambuf_iterator<char>());
}

// Extract the body of the function whose definition starts with
// `signature` (brace-matched). The pinned bodies carry no braces inside
// comments or string literals (verified against both definitions at pin
// time — keep it that way when editing them).
std::string ExtractFunctionBody(const std::string& text,
                                const std::string& signature) {
  const size_t sig = text.find(signature);
  if (sig == std::string::npos) return std::string();
  const size_t open = text.find('{', sig);
  if (open == std::string::npos) return std::string();
  int depth = 0;
  for (size_t i = open; i < text.size(); ++i) {
    if (text[i] == '{') {
      ++depth;
    } else if (text[i] == '}') {
      --depth;
      if (depth == 0) return text.substr(open + 1, i - open - 1);
    }
  }
  return std::string();
}

size_t CountOccurrences(const std::string& haystack,
                        const std::string& needle) {
  size_t n = 0;
  size_t pos = haystack.find(needle);
  while (pos != std::string::npos) {
    ++n;
    pos = haystack.find(needle, pos + needle.size());
  }
  return n;
}

// Full first-sight observation (mirrors tests/window_registry_test.cpp).
core::NativeWindowInfo makeInfo(const std::string& hwnd, uint32_t pid,
                                uint32_t w = 100, uint32_t h = 50,
                                uint32_t dpi = 100) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.pid = pid;
  i.tid = pid * 10;
  i.has_title = true;
  i.title = "T" + hwnd;
  i.has_class = true;
  i.window_class = "App";
  i.has_geometry = true;
  i.x = 10;
  i.y = 20;
  i.width_px = w;
  i.height_px = h;
  i.dpi_scale_percent = dpi;
  i.has_visibility = true;
  i.visible = true;
  i.has_state = true;
  i.enabled = true;
  i.minimized = false;
  i.maximized = false;
  i.has_z_order = true;
  i.z_order_rank = 0;
  i.has_relationships = true;
  return i;
}

// Create a window in the registry and forward all notifications to the
// manager (the app-layer seam). Returns the durable window_id.
std::string createWin(core::WindowRegistry& reg,
                      core::CaptureSessionManager& mgr, const std::string& hwnd,
                      uint32_t pid, uint32_t w = 100, uint32_t h = 50,
                      uint32_t dpi = 100,
                      std::optional<std::string> owner_hwnd = std::nullopt,
                      bool child_window = false) {
  auto info = makeInfo(hwnd, pid, w, h, dpi);
  info.owner_hwnd = owner_hwnd;
  if (owner_hwnd.has_value()) info.root_owner_hwnd = owner_hwnd;
  info.is_child_window = child_window;
  if (child_window) info.parent_hwnd = owner_hwnd;
  auto notifs = reg.applyEvent(core::WindowEvent{core::WinEventKind::Create,
                                                 std::move(info)});
  mgr.onRegistryNotifications(notifs);
  auto rec = reg.findByHwnd(hwnd);
  EXPECT_TRUE(rec.has_value());
  return rec ? rec->window_id : std::string();
}

void moveResize(core::WindowRegistry& reg, core::CaptureSessionManager& mgr,
                const std::string& hwnd, uint32_t w, uint32_t h,
                uint32_t dpi = 100) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.has_geometry = true;
  i.x = 10;
  i.y = 20;
  i.width_px = w;
  i.height_px = h;
  i.dpi_scale_percent = dpi;
  mgr.onRegistryNotifications(
      reg.applyEvent(core::WindowEvent{core::WinEventKind::LocationChange,
                                       std::move(i)}));
}

void setMinimized(core::WindowRegistry& reg, core::CaptureSessionManager& mgr,
                  const std::string& hwnd, bool minimized) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.has_state = true;
  i.enabled = true;
  i.minimized = minimized;
  i.maximized = false;
  auto kind = minimized ? core::WinEventKind::Minimize
                        : core::WinEventKind::Restore;
  mgr.onRegistryNotifications(
      reg.applyEvent(core::WindowEvent{kind, std::move(i)}));
}

void destroyWin(core::WindowRegistry& reg, core::CaptureSessionManager& mgr,
                const std::string& hwnd) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  mgr.onRegistryNotifications(
      reg.applyEvent(core::WindowEvent{core::WinEventKind::Destroy,
                                       std::move(i)}));
}

// ------------------------------------------------- HI-BOX-VIDEO-FIX helpers
//
// The app-layer notification loop (app/AppController.cpp
// ProductionWindowSink::handleNotifications) is a GUI path — NOT
// unit-testable. These helpers drive the SAME decision seam the app
// layer uses, so the shared gate (core::explicitShareGate — the single
// testable decision the fix moved into core/) is exercised exactly as
// the production loop applies it: forward to the manager, then attempt
// the explicit share when the gate fires (Update only when the window
// is not yet shared, so the manager's own Update policy is never
// shadowed).

void appApply(core::WindowRegistry& reg, core::CaptureSessionManager& mgr,
              core::WindowEvent ev) {
  for (const core::RegistryNotification& n : reg.applyEvent(std::move(ev))) {
    mgr.onRegistryNotification(n);
    if (core::explicitShareGate(n) &&
        (n.kind != core::RegistryNotificationKind::Update ||
         !mgr.isShared(n.record.window_id))) {
      auto rec = reg.find(n.record.window_id);
      if (rec) mgr.shareWindow(*rec);
    }
  }
}

// A window created HIDDEN (the UGREEN-NAS pattern: the app creates the
// window invisible; the Announce fires before it is ever shown).
std::string createHiddenWin(core::WindowRegistry& reg,
                            core::CaptureSessionManager& mgr,
                            const std::string& hwnd, uint32_t pid,
                            uint32_t w = 100, uint32_t h = 50,
                            uint32_t dpi = 100) {
  auto info = makeInfo(hwnd, pid, w, h, dpi);
  info.visible = false;  // created hidden
  appApply(reg, mgr, core::WindowEvent{core::WinEventKind::Create,
                                       std::move(info)});
  auto rec = reg.findByHwnd(hwnd);
  EXPECT_TRUE(rec.has_value());
  return rec ? rec->window_id : std::string();
}

void appShow(core::WindowRegistry& reg, core::CaptureSessionManager& mgr,
             const std::string& hwnd) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.has_visibility = true;
  i.visible = true;
  appApply(reg, mgr, core::WindowEvent{core::WinEventKind::Show,
                                       std::move(i)});
}

void appMinimize(core::WindowRegistry& reg, core::CaptureSessionManager& mgr,
                 const std::string& hwnd) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.has_state = true;
  i.enabled = true;
  i.minimized = true;
  i.maximized = false;
  appApply(reg, mgr, core::WindowEvent{core::WinEventKind::Minimize,
                                       std::move(i)});
}

void appRestore(core::WindowRegistry& reg, core::CaptureSessionManager& mgr,
                const std::string& hwnd) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.has_state = true;
  i.enabled = true;
  i.minimized = false;
  i.maximized = false;
  appApply(reg, mgr, core::WindowEvent{core::WinEventKind::Restore,
                                       std::move(i)});
}

// Shared fixture wiring (real registry + fakes). The manager is created
// via start() AFTER the config is set (the manager copies its config).
struct Fixture {
  core::WindowRegistry reg;
  FakeSource source;
  FakeEncoderFactory factory;
  EncodedSink sink;
  core::CaptureManagerConfig config;
  std::unique_ptr<core::CaptureSessionManager> mgr;

  void start() {
    mgr = std::make_unique<core::CaptureSessionManager>(source, factory,
                                                        sink, config);
  }

  // Share a tracked window explicitly (the app-layer anchor path).
  core::CaptureError share(const std::string& window_id) {
    auto rec = reg.find(window_id);
    EXPECT_TRUE(rec.has_value());
    return rec ? mgr->shareWindow(*rec) : core::CaptureError::InternalError;
  }
  core::CaptureSessionMetrics m(const std::string& id) const {
    return mgr->metrics(id);
  }
};

}  // namespace

// ------------------------------------------------------------------- gate

TEST(CaptureGate, BoundedDropObsoleteKeepsNewest) {
  core::FrameGate gate(4);
  for (int i = 0; i < 10; ++i) {
    EXPECT_TRUE(gate.submit(frame("w", i, i)));
  }
  EXPECT_EQ(gate.depth(), 4u);            // never exceeds the fixed bound
  EXPECT_EQ(gate.maxDepth(), 4u);
  EXPECT_EQ(gate.droppedCount(), 6u);     // obsolete evictions counted
  // Kept = the NEWEST four (FIFO order preserved).
  core::CapturedFrame f;
  for (int expected = 6; expected <= 9; ++expected) {
    ASSERT_TRUE(gate.pop(f));
    EXPECT_EQ(f.seq, static_cast<uint64_t>(expected));
  }
  EXPECT_FALSE(gate.pop(f));
}

// ---------------------------------------------------------- typed errors

TEST(CapturePipeline, ConsentRequiredTypedErrorIsSurfaced) {
  Fixture fx;
  fx.start();
  const std::string id =
      createWin(fx.reg, *fx.mgr, "0x1", 100);
  // Exercise the typed error through the same seam the WGC adapter uses:
  // a source that reports ConsentRequired at start must surface it
  // verbatim (and never block on the consent dialog).
  struct ConsentSource : public core::ICaptureSurfaceSource {
    core::CaptureError startSurface(const core::CaptureSurfaceRequest&,
                                    core::IFrameConsumer&) override {
      ++calls;
      return core::CaptureError::ConsentRequired;
    }
    core::CaptureError stopSurface(const std::string&) override {
      return core::CaptureError::None;
    }
    bool isRunning(const std::string&) const override { return false; }
    int calls = 0;
  };
  ConsentSource consent_src;
  FakeEncoderFactory factory;
  EncodedSink sink;
  core::CaptureSessionManager mgr(consent_src, factory, sink);
  auto rec = fx.reg.find(id).value();
  EXPECT_EQ(mgr.shareWindow(rec), core::CaptureError::ConsentRequired);
  EXPECT_FALSE(mgr.isShared(id));
  EXPECT_EQ(mgr.sharedCount(), 0u);
  EXPECT_EQ(consent_src.calls, 1);  // exactly one attempt, never retried
}

// ------------------------------------------------- initial-composite race

// HI-BOX-INITIAL-FRAME-FIX: the WGC free-threaded pool can deliver the
// initial composite WHILE startSurface is still on the stack (StartCapture
// is issued inside it; the manager's Running transition only follows the
// call). Pre-fix onCapturedFrame dropped every frame whose session was not
// Running, silently eating the initial composite — for a static XAML
// window that ONE frame is the stream's entire content (production
// 2026-12-11: arrived=1 / emitted=1 / frames_stored=0 across ~70 min and
// 126371 cadence invalidations). A frame delivered during the start call
// must count as received and reach the encoder.
TEST(CapturePipeline, FrameDeliveredDuringStartSurfaceIsNotDropped) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  fx.source.scriptFrameDuringStart(id);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  // The frame delivered inside startSurface (before the post-start state
  // transition) must be counted, not silently dropped.
  EXPECT_EQ(fx.mgr->metrics(id).frames_received, 1u);
  // ... and it must flow through the worker to the encoder.
  auto st = fx.factory.current(id);
  ASSERT_TRUE(st != nullptr);
  ASSERT_TRUE(waitFor([&] { return st->encoded.load() >= 1; }));
}

// --------------------------------------------------- per-window behavior

TEST(CapturePipeline, PerWindowIndependenceStopKeepsOthers) {
  Fixture fx;
  fx.start();
  // Two unrelated app sessions (different anchors).
  fx.reg.registerSession("sessA", 100);
  fx.reg.registerSession("sessB", 200);
  const std::string idA = createWin(fx.reg, *fx.mgr, "0xA", 100);
  const std::string idB = createWin(fx.reg, *fx.mgr, "0xB", 200);
  EXPECT_EQ(fx.share(idA), core::CaptureError::None);
  EXPECT_EQ(fx.share(idB), core::CaptureError::None);
  EXPECT_EQ(fx.mgr->sharedCount(), 2u);

  fx.source.emit(frame(idA, 1, 100));
  fx.source.emit(frame(idB, 1, 100));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->metrics(idA).frames_delivered >= 1 &&
           fx.mgr->metrics(idB).frames_delivered >= 1;
  }));

  // Stop A ONLY: B keeps running and keeps delivering.
  EXPECT_EQ(fx.mgr->unshareWindow(idA), core::CaptureError::None);
  EXPECT_FALSE(fx.mgr->isShared(idA));
  EXPECT_TRUE(fx.mgr->isShared(idB));
  EXPECT_EQ(fx.source.stopCount(idA), 1);
  EXPECT_EQ(fx.source.stopCount(idB), 0);
  EXPECT_EQ(fx.mgr->runningSurfaceCount(), 1u);

  const uint64_t b_delivered_before = fx.mgr->metrics(idB).frames_delivered;
  fx.source.emit(frame(idB, 2, 200));
  ASSERT_TRUE(waitFor(
      [&] { return fx.mgr->metrics(idB).frames_delivered > b_delivered_before; }));
  // A is dead: frames for it are ignored.
  fx.source.emit(frame(idA, 2, 200));
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  EXPECT_EQ(fx.mgr->metrics(idA).frames_received, 0u);
}

TEST(CapturePipeline, UnshareReleasesResourcesAndReshareWorks) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  EXPECT_EQ(fx.mgr->runningSurfaceCount(), 1u);
  EXPECT_EQ(fx.mgr->unshareWindow(id), core::CaptureError::None);
  EXPECT_EQ(fx.mgr->runningSurfaceCount(), 0u);
  EXPECT_EQ(fx.source.stopCount(id), 1);
  // Re-share starts a fresh session (new encoder, IDR at start).
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
  fx.source.emit(frame(id, 1, 1));
  ASSERT_TRUE(waitFor([&] { return fx.mgr->metrics(id).frames_delivered >= 1; }));
  auto st = fx.factory.current(id);
  ASSERT_TRUE(st != nullptr);
  EXPECT_EQ(st->started.load(), 1);
  EXPECT_EQ(st->keyframe_requests.load(), 1);
}

// ------------------------------------------------- FR-03 auto-share (B2)

TEST(CapturePipeline, AutoShareAuxiliaryDifferentPidSameAppSession) {
  // ADR-0006 scenario: the dialog is brokered into a DIFFERENT process;
  // correlation comes from the registry's owner chain, never the PID.
  Fixture fx;
  fx.start();
  fx.reg.registerSession("sess", 100, {100});
  const std::string idm = createWin(fx.reg, *fx.mgr, "0xM", 100);
  EXPECT_EQ(fx.reg.find(idm).value().app_session_id, "sess");
  EXPECT_EQ(fx.share(idm), core::CaptureError::None);
  EXPECT_EQ(fx.mgr->stateOf(idm), core::CaptureSessionState::Running);

  // The auxiliary dialog appears (pid 999 — NOT in the session's pid
  // set). NO manual share call: the Announce notification alone must
  // start its capture session (FR-03 auto-share / FR-04).
  const std::string idd =
      createWin(fx.reg, *fx.mgr, "0xD", 999, 64, 40, 100, std::string("0xM"));
  ASSERT_FALSE(idd.empty());
  auto recd = fx.reg.find(idd).value();
  EXPECT_EQ(recd.app_session_id, "sess");
  EXPECT_EQ(recd.role, core::WindowRole::Dialog);

  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->stateOf(idd) == core::CaptureSessionState::Running;
  }));
  EXPECT_EQ(fx.source.startCount(idd), 1);   // started by the policy
  EXPECT_EQ(fx.m(idd).auto_shared, true);    // no manual request
  EXPECT_EQ(fx.m(idd).width_px, 64u);
  EXPECT_EQ(fx.m(idd).height_px, 40u);
  // The parent was untouched by the auto-share.
  EXPECT_EQ(fx.source.startCount(idm), 1);
  EXPECT_EQ(fx.source.stopCount(idm), 0);
}

TEST(CapturePipeline, ChildControlSurfaceNeverGetsASession) {
  // FR-03: a WS_CHILD-style control is inside the parent surface — a
  // separate stream would duplicate pixels.
  Fixture fx;
  fx.start();
  fx.reg.registerSession("sess", 100);
  const std::string idm = createWin(fx.reg, *fx.mgr, "0xM", 100);
  EXPECT_EQ(fx.share(idm), core::CaptureError::None);
  const std::string idc = createWin(fx.reg, *fx.mgr, "0xC", 100, 32, 16, 100,
                                    std::string("0xM"), /*child_window=*/true);
  ASSERT_FALSE(idc.empty());
  auto rec = fx.reg.find(idc).value();
  EXPECT_EQ(rec.surface_kind, core::WindowSurfaceKind::ChildControl);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FALSE(fx.mgr->isShared(idc));
  EXPECT_EQ(fx.source.startCount(idc), 0);
  // Explicit share is also refused for a child control.
  EXPECT_EQ(fx.mgr->shareWindow(rec), core::CaptureError::SourceUnavailable);
}

// ---------------------------------------------------- parent retention

TEST(CapturePipeline, ParentRetentionDialogDestroyStopsOnlyDialog) {
  Fixture fx;
  fx.start();
  fx.reg.registerSession("sess", 100);
  const std::string idm = createWin(fx.reg, *fx.mgr, "0xM", 100);
  EXPECT_EQ(fx.share(idm), core::CaptureError::None);
  const std::string idd =
      createWin(fx.reg, *fx.mgr, "0xD", 999, 64, 40, 100, std::string("0xM"));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->stateOf(idd) == core::CaptureSessionState::Running;
  }));
  // Both streams alive while the dialog is open.
  EXPECT_EQ(fx.mgr->runningSurfaceCount(), 2u);

  // The dialog closes on Windows: ONLY its session is released.
  // HI-BOX-CLOSE-FREEZE-PHASE2: the destroy teardown is DEFERRED to
  // the manager's teardown thread (the dispatch thread must never run
  // it inline — a wedged adapter step would dead-stop the scanner),
  // so the release completes ASYNCHRONOUSLY within ms: bounded-wait
  // instead of synchronous checks. (!isShared implies the whole
  // teardown ran: stopSurface + join + erase.)
  destroyWin(fx.reg, *fx.mgr, "0xD");
  ASSERT_TRUE(waitFor([&] { return !fx.mgr->isShared(idd); }))
      << "the dialog's session must be released (deferred teardown)";
  EXPECT_EQ(fx.mgr->stateOf(idd), core::CaptureSessionState::Inactive);
  EXPECT_EQ(fx.source.stopCount(idd), 1);
  EXPECT_EQ(fx.source.stopCount(idm), 0);           // parent NOT stopped
  EXPECT_EQ(fx.mgr->stateOf(idm), core::CaptureSessionState::Running);
  EXPECT_EQ(fx.mgr->runningSurfaceCount(), 1u);

  // Parent keeps delivering.
  fx.source.emit(frame(idm, 1, 1));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->metrics(idm).frames_delivered >= 1;
  }));
}

// ------------------------------------------------------- minimize (B4)

TEST(CapturePipeline, MinimizePauseResumeWithFreshFrameAndIdr) {
  Fixture fx;  // default config: Pause policy
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  fx.source.emit(frame(id, 1, 100));
  ASSERT_TRUE(waitFor([&] { return fx.mgr->metrics(id).frames_delivered >= 1; }));

  setMinimized(fx.reg, *fx.mgr, "0x1", true);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Paused);
  EXPECT_EQ(fx.source.stopCount(id), 1);  // surface stopped
  EXPECT_EQ(fx.mgr->runningSurfaceCount(), 0u);

  // Frames while paused are not consumed.
  const uint64_t recv_before = fx.mgr->metrics(id).frames_received;
  fx.source.emit(frame(id, 2, 200));
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  EXPECT_EQ(fx.mgr->metrics(id).frames_received, recv_before);

  // Restore: fresh surface + fresh frame request + IDR.
  const uint64_t idr_before = fx.mgr->metrics(id).keyframe_requests;
  setMinimized(fx.reg, *fx.mgr, "0x1", false);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
  EXPECT_EQ(fx.source.startCount(id), 2);  // surface (re)started
  EXPECT_EQ(fx.mgr->metrics(id).keyframe_requests, idr_before + 1);
  // The SAME encoder instance saw an IDR request at start AND at
  // resume. HI-BOX-ENCODE-CRASH-FIX (H3): the resume-path request is
  // now DEFERRED to the session worker thread (pre-fix it ran
  // synchronously on the notify thread, racing the worker's
  // encodeFrame — the data race this branch fixes), so the
  // encoder-level count arrives asynchronously: bounded-wait instead
  // of a synchronous check.
  auto st = fx.factory.current(id);
  ASSERT_TRUE(st != nullptr);
  ASSERT_TRUE(waitFor([&] { return st->keyframe_requests.load() >= 2; }));
  EXPECT_EQ(st->keyframe_requests.load(), 2);

  // The deferred request has LANDED (pending_keyframe set) before the
  // next frame is emitted, so the frame-after-resume is
  // deterministically the resume IDR — the test's namesake assertion
  // stays live after the deferral fix.
  fx.source.emit(frame(id, 3, 300));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->metrics(id).frames_delivered >= 2;
  }));
  EXPECT_EQ(st->keyframe_frames.load(), 2);  // frame 1 (start IDR) + frame 3
}

// HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): the MediaServer gap-resync hook needs
// a PUBLIC, thread-safe entry to request an out-of-band IDR for a
// running session — the push loop detects a frame_seq gap (a P-frame
// was lost between the store and the wire) and must resync in ~1 frame
// instead of waiting for the next SCHEDULED GOP keyframe (~2s). The
// request must be DEFERRED to the session worker (HI-BOX-ENCODE-
// CRASH-FIX H3: the worker is the only thread allowed to touch the
// encoder) and counted in metrics.keyframe_requests like the other IDR
// sources (start/recreate/resume). PRE-Fix-2 this test is RED:
// requestKeyframe does not exist (compile failure).
TEST(CapturePipeline, RequestKeyframeIsDeferredToWorkerAndCounted) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  // Feed one frame so the worker runs encodeFrame at least once —
  // FakeEncoderStats::encode_thread (the worker identity) is recorded
  // on the FIRST encodeFrame, and the start IDR's requestKeyframe ran
  // on THIS (caller) thread before the worker existed.
  fx.source.emit(frame(id, 1, 100));
  ASSERT_TRUE(waitFor([&] { return fx.mgr->metrics(id).frames_delivered >= 1; }));
  auto st = fx.factory.current(id);
  ASSERT_TRUE(st != nullptr);
  ASSERT_EQ(st->keyframe_requests.load(), 1);  // the start IDR

  // The public entry: returns true for a Running session, and the
  // request LANDS on the encoder via the worker thread (bounded wait —
  // the deferral is asynchronous by design, H3).
  EXPECT_TRUE(fx.mgr->requestKeyframe(id));
  EXPECT_TRUE(waitFor([&] { return st->keyframe_requests.load() >= 2; }));
  EXPECT_EQ(st->keyframe_requests.load(), 2);
  {
    // H3 thread affinity: the deferred request ran on the WORKER
    // thread (== the encode thread), NOT on the caller (this test)
    // thread — a direct call here would be the pre-H3 data race.
    std::lock_guard<std::mutex> lk(st->th_mu);
    ASSERT_EQ(st->request_threads.size(), 2u);
    EXPECT_EQ(st->request_threads[0], std::this_thread::get_id());  // start
    EXPECT_EQ(st->request_threads[1], st->encode_thread);           // worker
  }
  // The manager-level counter counts EVERY IDR source (start + resync).
  EXPECT_EQ(fx.mgr->metrics(id).keyframe_requests, 2u);

  // Unknown window: false, no request issued.
  EXPECT_FALSE(fx.mgr->requestKeyframe("no-such-window"));

  // Non-Running session (paused via the minimize policy): false — no
  // encoder to resync; the resume path owns that IDR.
  setMinimized(fx.reg, *fx.mgr, "0x1", true);
  ASSERT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Paused);
  EXPECT_FALSE(fx.mgr->requestKeyframe(id));
  EXPECT_EQ(st->keyframe_requests.load(), 2);  // no extra request landed
}

TEST(CapturePipeline, MinimizeLowFpsPolicyConfigurable) {
  Fixture fx;
  fx.config.minimize_policy = core::MinimizePolicy::LowFps;
  fx.config.minimize_low_fps = 5;  // 200 ms/frame
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  for (int i = 0; i < 5; ++i) fx.source.emit(frame(id, i, i));
  ASSERT_TRUE(waitFor([&] { return fx.mgr->metrics(id).frames_delivered == 5u; }));

  setMinimized(fx.reg, *fx.mgr, "0x1", true);
  // LowFps: the session KEEPS RUNNING (no pause), throttled to 5 fps.
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
  EXPECT_EQ(fx.source.stopCount(id), 0);
  EXPECT_EQ(fx.m(id).fps_target, 5u);

  // A burst of frames: only a handful pass the gate while minimized.
  const uint64_t delivered_before = fx.mgr->metrics(id).frames_delivered;
  for (int i = 10; i < 60; ++i) fx.source.emit(frame(id, i, i));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->metrics(id).frames_received == 55u;  // 5 + 50
  }));
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  const uint64_t delivered_after = fx.mgr->metrics(id).frames_delivered;
  EXPECT_GT(fx.mgr->metrics(id).frames_dropped, 0u);  // throttle drops
  EXPECT_LT(delivered_after - delivered_before, 30u); // far below the burst
  EXPECT_GT(delivered_after, delivered_before);       // but not zero

  setMinimized(fx.reg, *fx.mgr, "0x1", false);
  EXPECT_EQ(fx.m(id).fps_target, 0u);  // unthrottled again
}

TEST(CapturePipeline, ShareMinimizedWindowStartsPaused) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  setMinimized(fx.reg, *fx.mgr, "0x1", true);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  // Pause policy + minimized at share time: session alive, no surface
  // (WGC delivers no frames for a minimized window).
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Paused);
  EXPECT_EQ(fx.source.startCount(id), 0);
  setMinimized(fx.reg, *fx.mgr, "0x1", false);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
  EXPECT_EQ(fx.source.startCount(id), 1);
}

// ---------------------------------------------------- recreation (B5)

TEST(CapturePipeline, SizeChangeRecreatesSessionWithIdr) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100, 100, 50);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  fx.source.emit(frame(id, 1, 1));
  ASSERT_TRUE(waitFor([&] { return fx.mgr->metrics(id).frames_delivered >= 1; }));
  EXPECT_EQ(fx.source.startGeos(id).back().width, 100u);

  // Size change (FR-06: recreate capture/encoder resources; FR-03:
  // handle resolution changes) — stop+start with the NEW geometry and
  // an IDR on the restart path.
  moveResize(fx.reg, *fx.mgr, "0x1", 200, 100);
  EXPECT_EQ(fx.source.stopCount(id), 1);
  EXPECT_EQ(fx.source.startCount(id), 2);
  EXPECT_EQ(fx.source.startGeos(id).back().width, 200u);
  EXPECT_EQ(fx.source.startGeos(id).back().height, 100u);
  // Encoder (re)initialized at the new geometry.
  auto st = fx.factory.current(id);
  ASSERT_TRUE(st != nullptr);
  EXPECT_EQ(st->width.load(), 200u);
  EXPECT_EQ(st->height.load(), 100u);
  EXPECT_EQ(st->started.load(), 1);  // the NEW encoder instance
  // IDR requested at start AND after recreation (manager-side count).
  EXPECT_EQ(fx.m(id).keyframe_requests, 2u);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);

  // New frames flow at the new size.
  fx.source.emit(frame(id, 2, 2, 200, 100));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->metrics(id).frames_delivered >= 2;
  }));
}

TEST(CapturePipeline, PositionOnlyMoveDoesNotRecreate) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100, 100, 50);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  // Move: same size — WGC tracks the window; no recreation (FR-04:
  // dialog movement is a no-op for the stream).
  core::NativeWindowInfo i;
  i.hwnd = "0x1";
  i.has_geometry = true;
  i.x = 500;
  i.y = 400;
  i.width_px = 100;
  i.height_px = 50;
  i.dpi_scale_percent = 100;
  fx.mgr->onRegistryNotifications(
      fx.reg.applyEvent(core::WindowEvent{core::WinEventKind::LocationChange,
                                          std::move(i)}));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(fx.source.stopCount(id), 0);
  EXPECT_EQ(fx.source.startCount(id), 1);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
}

// ------------------------------------------------------- drop gate (B6)

TEST(CapturePipeline, DropObsoleteQueueBoundedAtFixedDepth) {
  Fixture fx;
  fx.config.queue_depth = 4;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  auto st = fx.factory.current(id);
  ASSERT_TRUE(st != nullptr);
  st->delay_us = 300;  // slow encoder: the queue fills up

  const int kFrames = 400;
  size_t max_depth_seen = 0;
  for (int i = 0; i < kFrames; ++i) {
    fx.mgr->onCapturedFrame(frame(id, i, i));  // test thread = "adapter"
    max_depth_seen = std::max(max_depth_seen, fx.mgr->metrics(id).queue_depth);
  }
  EXPECT_LE(max_depth_seen, 4u);  // the bound held (sampled under load)
  // Wait for full accounting: every received frame ends up delivered,
  // dropped, or (temporarily) queued. The identity holds even while a
  // frame is in flight between gate.pop() and the delivery count, so it
  // is the correct settled predicate (depth==0 alone is racy).
  ASSERT_TRUE(waitFor([&] {
    const auto mm = fx.mgr->metrics(id);
    return mm.frames_received == static_cast<uint64_t>(kFrames) &&
           mm.frames_received == mm.frames_delivered + mm.frames_dropped +
                                mm.queue_depth;
  }, 20000));
  auto m = fx.mgr->metrics(id);
  // Accounting: every received frame is delivered, dropped, or in queue
  // (queue is empty when settled) — never unbounded, never lost-silent.
  EXPECT_EQ(m.frames_received, m.frames_delivered + m.frames_dropped +
                                     m.queue_depth);
  EXPECT_GT(m.frames_dropped, 0u);      // obsolete frames were dropped
  EXPECT_EQ(m.queue_max_depth, 4u);     // fixed bound is exposed
  EXPECT_LE(m.frames_dropped, static_cast<uint64_t>(kFrames - 1));
}

// ------------------------------------------------------------ metrics (B7)

TEST(CapturePipeline, MetricsCountsTimestampsAndStatesAreCorrect) {
  Fixture fx;
  fx.config.queue_depth = 8;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100, 32, 16, 150);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  for (int i = 0; i < 5; ++i)
    fx.source.emit(frame(id, i + 1, 100 * (i + 1), 32, 16));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->metrics(id).frames_delivered == 5u &&
           fx.mgr->metrics(id).queue_depth == 0u;
  }));
  auto m = fx.mgr->metrics(id);
  EXPECT_EQ(m.state, core::CaptureSessionState::Running);
  EXPECT_EQ(m.width_px, 32u);
  EXPECT_EQ(m.height_px, 16u);
  EXPECT_EQ(m.dpi_scale_percent, 150u);
  EXPECT_EQ(m.frames_received, 5u);
  EXPECT_EQ(m.frames_delivered, 5u);
  EXPECT_EQ(m.frames_dropped, 0u);
  EXPECT_EQ(m.queue_depth, 0u);
  EXPECT_EQ(m.queue_max_depth, 8u);
  EXPECT_EQ(m.last_frame_ts_us, 500u);
  EXPECT_EQ(m.error_count, 0u);
  EXPECT_EQ(m.keyframe_requests, 1u);  // IDR at start only
  EXPECT_EQ(m.surface_starts, 1u);
  EXPECT_FALSE(m.auto_shared);
  // The encoded frames are routed to the sink with the right window_id
  // and a keyframe flag on the first access unit.
  EXPECT_EQ(fx.sink.countFor(id), 5);
}

// ------------------------------------------------- SourceClosed (B8)

TEST(CapturePipeline, SourceClosedIsolatesSessionsAndRecreates) {
  Fixture fx;
  fx.start();
  fx.reg.registerSession("sessA", 100);
  fx.reg.registerSession("sessB", 200);
  const std::string idA = createWin(fx.reg, *fx.mgr, "0xA", 100);
  const std::string idB = createWin(fx.reg, *fx.mgr, "0xB", 200);
  EXPECT_EQ(fx.share(idA), core::CaptureError::None);
  EXPECT_EQ(fx.share(idB), core::CaptureError::None);

  fx.source.emit(frame(idA, 1, 1));
  fx.source.emit(frame(idB, 1, 1));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->metrics(idA).frames_delivered >= 1 &&
           fx.mgr->metrics(idB).frames_delivered >= 1;
  }));

  // A's adapter surface dies (WGC session ended) — B must be untouched.
  const uint64_t b_before = fx.mgr->metrics(idB).frames_delivered;
  fx.source.fail(idA, core::CaptureError::SourceClosed);
  // The manager marks A Ended and immediately recreates it (fresh
  // surface + IDR); B keeps running the whole time.
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->stateOf(idA) == core::CaptureSessionState::Running &&
           fx.source.startCount(idA) >= 2;
  }, 10000));
  EXPECT_EQ(fx.m(idA).keyframe_requests, 2u);   // start + recreation IDR
  EXPECT_GE(fx.m(idA).error_count, 1u);
  EXPECT_EQ(fx.source.stopCount(idB), 0u);
  EXPECT_EQ(fx.mgr->stateOf(idB), core::CaptureSessionState::Running);
  EXPECT_EQ(fx.factory.current(idB)->encoded.load(),
            static_cast<int>(b_before));  // B's encoder untouched

  // A delivers again after the recreation.
  // FLAKE-CAP regression pin: this bounded wait is the assertion that
  // caught the session-worker LOST-WAKEUP race (a worker_cv notify
  // issued without holding worker_mu could land in the waiter's
  // predicate-check -> futex-block window and leave A's recreated
  // worker asleep forever with the frame already queued — the 5 s
  // timeout below is the hang/failure detector, not a sleep). Fixed
  // in production (CaptureSessionManager::notifyWorker,
  // core/capture_session_manager.cpp) — the test itself needed no
  // change: the persistent fact (A delivers again) is asserted
  // exactly as before.
  fx.source.emit(frame(idA, 2, 2));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->metrics(idA).frames_delivered >= 2;
  }));
  // B continues independently.
  fx.source.emit(frame(idB, 2, 2));
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->metrics(idB).frames_delivered == b_before + 1;
  }));
}

TEST(CapturePipeline, SourceClosedExhaustsBoundedAttempts) {
  Fixture fx;
  fx.config.max_recreate_attempts = 2;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  // Script: the next 3 starts fail with SourceClosed.
  fx.source.scriptSourceClosedOnNextStart(id, 3);
  EXPECT_EQ(fx.share(id), core::CaptureError::SourceClosed);
  // Synchronous start failure: the session is Ended; both recreation
  // attempts are still available.
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Ended);
  EXPECT_EQ(fx.source.startCount(id), 1);
  // While the window is still tracked, registry news drives the
  // bounded recreation path (attempt 1 of 2) — which fails too.
  core::NativeWindowInfo i;
  i.hwnd = "0x1";
  i.has_title = true;
  i.title = "still here";
  fx.mgr->onRegistryNotifications(
      fx.reg.applyEvent(core::WindowEvent{core::WinEventKind::NameChange,
                                          std::move(i)}));
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Ended);
  EXPECT_EQ(fx.source.startCount(id), 2);  // the recreation attempt
  // Attempt 2 — the last one — also fails.
  core::NativeWindowInfo j;
  j.hwnd = "0x1";
  j.has_title = true;
  j.title = "still here 2";
  fx.mgr->onRegistryNotifications(
      fx.reg.applyEvent(core::WindowEvent{core::WinEventKind::NameChange,
                                          std::move(j)}));
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Ended);
  EXPECT_EQ(fx.source.startCount(id), 3);
  // Attempts exhausted: further news must not start surfaces again.
  core::NativeWindowInfo k;
  k.hwnd = "0x1";
  k.has_title = true;
  k.title = "still here 3";
  fx.mgr->onRegistryNotifications(
      fx.reg.applyEvent(core::WindowEvent{core::WinEventKind::NameChange,
                                          std::move(k)}));
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Ended);
  EXPECT_EQ(fx.source.startCount(id), 3);  // no further attempts
  // Remove still cleans up. HI-BOX-CLOSE-FREEZE-PHASE2: the destroy
  // teardown is DEFERRED to the manager's teardown thread, so the
  // release is asynchronous — bounded-wait instead of a synchronous
  // check (the dispatch thread must never block on teardown).
  destroyWin(fx.reg, *fx.mgr, "0x1");
  ASSERT_TRUE(waitFor([&] { return !fx.mgr->isShared(id); }))
      << "Remove must still clean up (deferred teardown)";
}

// ------------------------------------------------- HI-BOX-VIDEO-FIX
//
// Defect 1 (live run, HI-BOX-NOVIDEO-DIAG): the capture-share gate ran
// ONLY on Announce/Reannounce, so a window created hidden (announced
// without a capture session) and shown later — the UGREEN-NAS pattern
// — was never shared: permanently blank video window on the client,
// ZERO capture events in the host log, no WGC consent prompt ever
// raised (the consent gate is reached only at surface start).
//
// The decision now lives in testable code: core::explicitShareGate
// (capture_session_manager.hpp) + the app-layer hook
// (AppController.cpp ProductionWindowSink::handleNotifications — the
// app loop itself is a GUI path, verified by the human re-run; the
// tests below drive the same seam the production loop applies).

namespace {

// Build a notification with a controlled record (predicate matrix).
core::RegistryNotification notif(core::RegistryNotificationKind kind,
                                 bool visible, bool minimized,
                                 bool session,
                                 core::WindowSurfaceKind surface_kind) {
  core::WindowRecord r;
  r.hwnd = "0xH";
  r.window_id = "id-1";
  r.app_session_id = session ? "sess" : std::string();
  r.visible = visible;
  r.minimized = minimized;
  r.surface_kind = surface_kind;
  return core::RegistryNotification{kind, r.window_id, r, std::string()};
}

}  // namespace

// The gate state matrix: the Announce/Reannounce conditions are
// UNCHANGED; the Update path (visibility transitions, event-driven OR
// the ~2 s reconciliation scan) is the new surface; Remove never
// shares.
TEST(CapturePipeline, ExplicitShareGateStateMatrix) {
  using core::RegistryNotificationKind;
  using core::WindowSurfaceKind;
  const WindowSurfaceKind top = WindowSurfaceKind::IndependentTopLevel;
  const WindowSurfaceKind child = WindowSurfaceKind::ChildControl;
  // Announce / Reannounce — the pre-fix conditions, unchanged.
  EXPECT_TRUE(core::explicitShareGate(
      notif(RegistryNotificationKind::Announce, true, false, true,
            top)));
  EXPECT_TRUE(core::explicitShareGate(
      notif(RegistryNotificationKind::Reannounce, true, false, true,
            top)));
  EXPECT_FALSE(core::explicitShareGate(
      notif(RegistryNotificationKind::Announce, /*visible=*/false, false,
            true, top)));  // hidden at creation — NOT shared (no change)
  EXPECT_FALSE(core::explicitShareGate(
      notif(RegistryNotificationKind::Announce, true, /*min=*/true, true,
            top)));
  EXPECT_FALSE(core::explicitShareGate(
      notif(RegistryNotificationKind::Announce, true, false,
            /*session=*/false, top)));  // uncorrelated
  EXPECT_FALSE(core::explicitShareGate(
      notif(RegistryNotificationKind::Announce, true, false, true,
            child)));  // child control — inside the parent surface
  // Update — the new re-evaluation (hidden→visible / restore).
  EXPECT_TRUE(core::explicitShareGate(
      notif(RegistryNotificationKind::Update, true, false, true, top)));
  EXPECT_FALSE(core::explicitShareGate(
      notif(RegistryNotificationKind::Update, /*visible=*/false, false, true,
            top)));  // visible→hidden: nothing to (re)share
  EXPECT_FALSE(core::explicitShareGate(
      notif(RegistryNotificationKind::Update, true, true, true, top)));
  EXPECT_FALSE(core::explicitShareGate(
      notif(RegistryNotificationKind::Update, true, false, false, top)));
  EXPECT_FALSE(core::explicitShareGate(
      notif(RegistryNotificationKind::Update, true, false, true, child)));
  // Remove never shares.
  EXPECT_FALSE(core::explicitShareGate(
      notif(RegistryNotificationKind::Remove, true, false, true, top)));
}

// HI-BOX-NO-VIDEO-FIX-V3 (Fix 2): the rejection TOKEN — why
// explicitShareGate returned false. RANK 3 of the 2026-12-07 DIAG:
// gate rejections were SILENT (the hidden-helper anchor was rejected
// on visible=false with zero host.log signature), so "capture never
// starts" was undiagnosable from the log. The app layer logs this
// token (with the window's values) when the gate rejects a window the
// client should see; the token is a stable structured identifier —
// never window contents (titles are not part of the decision and
// never surface here).
TEST(CapturePipeline, ExplicitShareGateRejectionTokens) {
  using core::RegistryNotificationKind;
  using core::WindowSurfaceKind;
  const WindowSurfaceKind top = WindowSurfaceKind::IndependentTopLevel;
  const WindowSurfaceKind child = WindowSurfaceKind::ChildControl;
  // Remove never shares — wrong_kind, not a content rejection.
  EXPECT_STREQ(core::explicitShareGateRejection(
                   notif(RegistryNotificationKind::Remove, true, false,
                         true, top)),
               "wrong_kind");
  // The four content conditions, in the gate's evaluation order.
  EXPECT_STREQ(core::explicitShareGateRejection(
                   notif(RegistryNotificationKind::Announce, true, false,
                         /*session=*/false, top)),
               "session_empty");
  EXPECT_STREQ(core::explicitShareGateRejection(
                   notif(RegistryNotificationKind::Announce,
                         /*visible=*/false, false, true, top)),
               "not_visible");
  EXPECT_STREQ(core::explicitShareGateRejection(
                   notif(RegistryNotificationKind::Announce, true,
                         /*min=*/true, true, top)),
               "minimized");
  EXPECT_STREQ(core::explicitShareGateRejection(
                   notif(RegistryNotificationKind::Announce, true, false,
                         true, child)),
               "not_own_surface");
  // Gate passes -> empty token.
  EXPECT_STREQ(core::explicitShareGateRejection(
                   notif(RegistryNotificationKind::Reannounce, true, false,
                         true, top)),
               "");
  // The two decisions NEVER disagree: the rejection token is non-empty
  // exactly when the gate is false (full kind x state matrix).
  for (auto kind : {RegistryNotificationKind::Announce,
                    RegistryNotificationKind::Reannounce,
                    RegistryNotificationKind::Update,
                    RegistryNotificationKind::Remove}) {
    for (bool visible : {false, true}) {
      for (bool minimized : {false, true}) {
        for (bool session : {false, true}) {
          for (auto surface : {top, child}) {
            const auto n = notif(kind, visible, minimized, session, surface);
            const char* tok = core::explicitShareGateRejection(n);
            ASSERT_NE(tok, nullptr);
            EXPECT_EQ(tok[0] != '\0', !core::explicitShareGate(n))
                << "kind=" << static_cast<int>(kind)
                << " visible=" << visible << " minimized=" << minimized
                << " session=" << session
                << " child=" << (surface == child) << " token=" << tok;
          }
        }
      }
    }
  }
}

// Defect 1, end to end at the app seam: hidden creation → no session;
// the later Show (Update) shares the window; already-shared Updates are
// NOT re-shared (idempotency; the manager's own Update policy owns the
// session); minimize/restore go through the manager's pause/resume,
// not a re-share.
TEST(CapturePipeline, HiddenThenVisibleWindowIsSharedOnUpdate) {
  Fixture fx;
  fx.start();
  fx.reg.registerSession("sessA", 100);
  // Created hidden: the Announce fires while invisible — no capture
  // session (the client still receives the window announce — a video
  // window with no frames before the fix).
  const std::string id = createHiddenWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_FALSE(fx.mgr->isShared(id));
  EXPECT_EQ(fx.source.startCount(id), 0);
  // Shown later (a Show event → an Update notification): the gate
  // re-runs on the Update path and the window finally gets shared.
  appShow(fx.reg, *fx.mgr, "0x1");
  EXPECT_TRUE(fx.mgr->isShared(id));
  EXPECT_EQ(fx.source.startCount(id), 1);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
  // Idempotency: a further state transition on the SHARED window is an
  // Update the app gate skips (already shared) — the manager's own
  // policy handles it; no second surface start.
  appMinimize(fx.reg, *fx.mgr, "0x1");
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Paused);
  EXPECT_EQ(fx.source.startCount(id), 1);  // pause stops, does not restart
  appRestore(fx.reg, *fx.mgr, "0x1");
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
  EXPECT_EQ(fx.source.startCount(id), 2);  // the manager's resume, not a
                                           // re-share
  // A second hidden window in another session is independent: its
  // Show shares it without touching the first window's session.
  fx.reg.registerSession("sessB", 200);
  const std::string id2 = createHiddenWin(fx.reg, *fx.mgr, "0x2", 200);
  EXPECT_FALSE(fx.mgr->isShared(id2));
  appShow(fx.reg, *fx.mgr, "0x2");
  EXPECT_TRUE(fx.mgr->isShared(id2));
  EXPECT_EQ(fx.source.startCount(id2), 1);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
}

// Defect 2 (latent, verified read-only): WGC delivers frames only on
// CONTENT CHANGE — a static window yields ZERO frames. The fix: the
// manager applies the config's periodic frame-request policy to every
// surface request (the WGC adapter realizes it as the dedicated-
// thread forced-redraw cadence; RequestFrameAsync does not exist on
// this platform generation — verified against the installed SDK 26100
// projection AND the live 26H2 runtime, 2026-12-04).
TEST(CapturePipeline, FrameRequestPolicyRidesTheSurfaceRequest) {
  Fixture fx;
  std::atomic<uint32_t> fps{30};
  fx.config.fps_target_resolver = [&fps](const std::string&) {
    return fps.load();
  };
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  auto geos = fx.source.startGeos(id);
  ASSERT_EQ(geos.size(), 1u);
  EXPECT_EQ(geos[0].frame_req_fps, 30u);  // the target at start time
  EXPECT_TRUE(geos[0].frame_req_live);    // + the live re-query seam
  // The client's frame_rate_request re-paces the RUNNING surface
  // without a restart: the adapter polls the live callback on every
  // cadence tick.
  auto live = fx.source.lastFrameReqLive();
  ASSERT_TRUE(live.has_value());
  EXPECT_EQ(live->operator()(), 30u);
  fps.store(10);
  EXPECT_EQ(live->operator()(), 10u);  // re-paced, same surface
  EXPECT_EQ(fx.source.startCount(id), 1);  // no restart
  // The resumed surface carries the (re-read) policy too.
  setMinimized(fx.reg, *fx.mgr, "0x1", true);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Paused);
  setMinimized(fx.reg, *fx.mgr, "0x1", false);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
  geos = fx.source.startGeos(id);
  ASSERT_EQ(geos.size(), 2u);
  EXPECT_EQ(geos[1].frame_req_fps, 10u);  // the current target
  EXPECT_TRUE(geos[1].frame_req_live);
}

// No resolver configured → event-driven only (frame_request_fps 0, no
// live callback): the pre-HI-BOX-VIDEO-FIX behavior; every existing
// test fixture (no resolver) exercises this default.
TEST(CapturePipeline, FrameRequestPolicyAbsentIsEventDriven) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  auto geos = fx.source.startGeos(id);
  ASSERT_EQ(geos.size(), 1u);
  EXPECT_EQ(geos[0].frame_req_fps, 0u);
  EXPECT_FALSE(geos[0].frame_req_live);
  EXPECT_FALSE(fx.source.lastFrameReqLive().has_value());
}

// Defect 3 (latent): resume-time surface-start failures were
// metrics-only — invisible in the host log; the session stayed Paused
// until the next transition with no trace. Now the manager reports the
// failure through the encoded sink (the app layer logs the WARN event
// capture.resume_failed — window identity + typed error token).
TEST(CapturePipeline, ResumeSurfaceStartFailureIsReported) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
  EXPECT_EQ(fx.sink.resumeFailureCount(id), 0);
  // Minimize: the manager pauses the session (default Pause policy).
  setMinimized(fx.reg, *fx.mgr, "0x1", true);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Paused);
  // The resume-time surface start FAILS (scripted adapter failure).
  fx.source.scriptSourceClosedOnNextStart(id, 1);
  setMinimized(fx.reg, *fx.mgr, "0x1", false);  // restore → resume path
  // The failure is now REPORTED through the sink (previously silent).
  EXPECT_EQ(fx.sink.resumeFailureCount(id), 1u);
  EXPECT_EQ(fx.sink.lastResumeFailure(id), core::CaptureError::SourceClosed);
  // The session stays Paused (the next restore transition retries) and
  // the metrics count the error (as before).
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Paused);
  EXPECT_GE(fx.m(id).error_count, 1u);
  // A later successful restore recovers — and reports nothing further.
  setMinimized(fx.reg, *fx.mgr, "0x1", true);
  setMinimized(fx.reg, *fx.mgr, "0x1", false);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
  EXPECT_EQ(fx.sink.resumeFailureCount(id), 1u);  // no duplicate report
}

// ------------------------------------------------- HI-BOX-ENC-FIX: the
// pure candidate-order / fallback decision (core::decideEncoderFallback
// — the rule the Win32 MFT backend's start loop follows; the backend
// itself is Win32-only = NOT RUN on macOS, this decision is the
// portable, tested core of the fallback).

TEST(EncoderFallback, NoCandidatesIsEmpty) {
  core::EncoderFallbackDecision d = core::decideEncoderFallback({});
  EXPECT_EQ(d.adopted, -1);
  EXPECT_TRUE(d.attempted.empty());
  EXPECT_TRUE(d.all_fail_detail.empty());
}

TEST(EncoderFallback, FirstSuccessNoFallback) {
  std::vector<core::EncoderCandidateAttempt> a;
  a.push_back({"avc_dx12", true, ""});
  a.push_back({"qsv", false, "start_of_stream=C00D36B5"});  // unattempted
  core::EncoderFallbackDecision d = core::decideEncoderFallback(a);
  EXPECT_EQ(d.adopted, 0);  // the preferred candidate succeeded
  ASSERT_EQ(d.attempted.size(), 1u);  // ...so the second was never tried
  EXPECT_EQ(d.attempted[0], 0);
  EXPECT_TRUE(d.all_fail_detail.empty());
}

TEST(EncoderFallback, Dx12FailQsvSuccess) {
  // The 2026-12-04 scenario with a live QSV: the DX12 candidate's
  // setup fails (D3D12 device creation dead after the reboot) and the
  // fallback adopts Quick Sync instead of hard-failing the start.
  std::vector<core::EncoderCandidateAttempt> a;
  a.push_back({"avc_dx12", false, "d3d12_create_device_failed 0x80004002"});
  a.push_back({"qsv", true, ""});
  core::EncoderFallbackDecision d = core::decideEncoderFallback(a);
  EXPECT_EQ(d.adopted, 1);
  ASSERT_EQ(d.attempted.size(), 2u);
  EXPECT_EQ(d.attempted[0], 0);
  EXPECT_EQ(d.attempted[1], 1);
  EXPECT_TRUE(d.all_fail_detail.empty());  // a candidate was adopted
}

TEST(EncoderFallback, AllFailAccumulatesPerCandidateDetail) {
  // Both candidates failed: the final detail carries BOTH per-candidate
  // failures in try order — the string that reaches the host file log
  // (capture.encoder_start_failed) so a run is diagnosable alone.
  std::vector<core::EncoderCandidateAttempt> a;
  a.push_back({"avc_dx12", false, "d3d12_create_device_failed 0x80004002"});
  a.push_back({"qsv", false, "start_of_stream=C00D36B5"});
  core::EncoderFallbackDecision d = core::decideEncoderFallback(a);
  EXPECT_EQ(d.adopted, -1);
  ASSERT_EQ(d.attempted.size(), 2u);
  EXPECT_EQ(
      d.all_fail_detail,
      "avc_dx12: d3d12_create_device_failed 0x80004002; "
      "qsv: start_of_stream=C00D36B5");
}

TEST(EncoderFallback, QsvFailExhausted) {
  // Quick Sync only (no Microsoft AVC candidate on the machine): its
  // failure IS the exhausted detail.
  std::vector<core::EncoderCandidateAttempt> a;
  a.push_back({"qsv", false, "start_of_stream=C00D36B5"});
  core::EncoderFallbackDecision d = core::decideEncoderFallback(a);
  EXPECT_EQ(d.adopted, -1);
  ASSERT_EQ(d.attempted.size(), 1u);
  EXPECT_EQ(d.all_fail_detail, "qsv: start_of_stream=C00D36B5");
}

TEST(EncoderFallback, OutcomesAfterFirstSuccessNotConsulted) {
  // Entries after the first success are unattempted (the loop stopped)
  // — the decision must not read them (no "ghost" fallback detail).
  std::vector<core::EncoderCandidateAttempt> a;
  a.push_back({"avc_dx12", false, "activate=800401F0"});
  a.push_back({"qsv", true, ""});
  a.push_back({"qsv", false, "must_not_be_consulted"});
  core::EncoderFallbackDecision d = core::decideEncoderFallback(a);
  EXPECT_EQ(d.adopted, 1);
  ASSERT_EQ(d.attempted.size(), 2u);
  EXPECT_EQ(d.attempted[1], 1);
  EXPECT_TRUE(d.all_fail_detail.empty());
}

// ------------------------------------------------- HI-BOX-NO-VIDEO-FIX:
// candidate-selection rules (core/encoder_candidates.hpp — pure,
// portable; the same decomposition as encoder_fallback.hpp above).
//
// Defect (2026-12-06 "no video" DIAG): the production filter kept only
// "Microsoft AVC" / "Quick Sync" names, so the third activatable
// in-box candidate ("H264 Encoder MFT") was NEVER tried; and a
// candidate that starts S_OK but produces no output (the measured
// dead-QSV state on the dev PC) was adopted on S_OK alone — a session
// that looked "running" while emitting ~0 fps. Fix 5 broadens the kept
// set (any non-NVIDIA H.264 encoder MFT) keeping the measured
// preference order; Fix 6 pins which candidates must pass the
// throwaway behavior smoke (dead-encoder detection) before adoption.

TEST(EncoderCandidates, SkipsOnlyNvidiaH264) {
  // Measured 2026-11-28 (RTX 5080): the NVIDIA MFT activates but
  // rejects system-memory NV12 and crashes the host on release —
  // skipped by name, everything else is kept.
  EXPECT_TRUE(core::isSkippedEncoderCandidate("NVIDIA H.264 Encoder MFT"));
  EXPECT_FALSE(core::isSkippedEncoderCandidate("Microsoft AVC DX12 Encoder"));
  EXPECT_FALSE(core::isSkippedEncoderCandidate(
      "Intel(R) Quick Sync Video H.264 Encoder MFT"));
  EXPECT_FALSE(core::isSkippedEncoderCandidate("H264 Encoder MFT"));
}

TEST(EncoderCandidates, KeepsEveryNonNvidiaH264Encoder) {
  // Fix 5: the DIAG's third candidate is now reachable.
  EXPECT_TRUE(core::isKeptEncoderCandidate("H264 Encoder MFT"));
  EXPECT_TRUE(core::isKeptEncoderCandidate(
      "Intel(R) Quick Sync Video H.264 Encoder MFT"));
  EXPECT_TRUE(core::isKeptEncoderCandidate("Microsoft AVC DX12 Encoder"));
  EXPECT_FALSE(core::isKeptEncoderCandidate("NVIDIA H.264 Encoder MFT"));
}

TEST(EncoderCandidates, LabelsFollowFallbackConvention) {
  // decideEncoderFallback's "label: detail" convention — short
  // structured labels, never OS error text or payload.
  // HI-BOX-NO-VIDEO-FIX-V5: the in-box software encoder gets its own
  // label ("h264_software") — it is the PREFERRED candidate, and the
  // fallback detail that reaches host.log must name it distinctly
  // from an unknown "h264_other" encoder.
  EXPECT_EQ(core::encoderCandidateLabel("Microsoft AVC DX12 Encoder"),
            "avc_dx12");
  EXPECT_EQ(core::encoderCandidateLabel(
                "Intel(R) Quick Sync Video H.264 Encoder MFT"),
            "qsv");
  EXPECT_EQ(core::encoderCandidateLabel("H264 Encoder MFT"), "h264_software");
}

TEST(EncoderCandidates, PreferenceOrderSoftwareFirstThenAvcQsvThenRest) {
  // HI-BOX-NO-VIDEO-FIX-V5 (2026-12-08): SOFTWARE-FIRST. Measured on
  // DESKTOP-PC (Win11 Pro 26H2 build 26300.10075 Insider + NVIDIA RTX
  // 5080 driver 32.0.16.2147): the hardware candidates are broken on
  // this platform — "Microsoft AVC DX12 Encoder" cannot be adopted on
  // a clean boot (negotiate_failed=80004005) and dies mid-stream when
  // it can (encode_failed 0x887A0005 -> D3D12 0x887A0020 permanent);
  // Intel QSV fails the behavior smoke (smoke_queue_full); the NVIDIA
  // MFT is skipped by name (fatal). The in-box SOFTWARE "H264 Encoder
  // MFT" sustained 30.16 fps @466x538 for 120 s AND 30.11 fps
  // @1920x1080 for 90 s with zero backpressure and flat memory
  // (C:\rwh\diag\enc_probe.cpp sus mode). Preference: software first,
  // then Microsoft AVC, then Quick Sync, then every other kept
  // candidate in enumeration order (the hardware candidates remain as
  // behavior-smoke-gated fallbacks for platforms where they work).
  // Enumeration order: qsv, avc, h264_em, other.
  std::vector<std::string> names = {
      "Intel(R) Quick Sync Video H.264 Encoder MFT",  // 0
      "Microsoft AVC DX12 Encoder",                   // 1
      "H264 Encoder MFT",                             // 2
      "Some Other H.264 Encoder MFT",                 // 3
  };
  std::vector<int> pref = core::encoderCandidatePreference(names);
  ASSERT_EQ(pref.size(), 4u);
  EXPECT_EQ(pref[0], 2);  // software "H264 Encoder MFT" first (V5)
  EXPECT_EQ(pref[1], 1);  // Microsoft AVC DX12 second (fallback)
  EXPECT_EQ(pref[2], 0);  // Quick Sync third (fallback)
  EXPECT_EQ(pref[3], 3);  // then enumeration order (additional fallbacks)
}

TEST(EncoderCandidates, PreferenceOrderEmptyAndUnknownNames) {
  EXPECT_TRUE(core::encoderCandidatePreference(std::vector<std::string>{}).empty());
  // HI-BOX-NO-VIDEO-FIX-V5: "H264 Encoder MFT" is now a KNOWN name
  // (the software-preferred tier); an unknown kept candidate stays in
  // the post-fallback enumeration tier.
  std::vector<std::string> names = {"H264 Encoder MFT", "Other H.264 MFT"};
  std::vector<int> pref = core::encoderCandidatePreference(names);
  ASSERT_EQ(pref.size(), 2u);
  EXPECT_EQ(pref[0], 0);  // software tier first (V5)
  EXPECT_EQ(pref[1], 1);  // then enumeration order (unknown candidates)
}

TEST(EncoderCandidates, BehaviorSmokeExemptsOnlyMicrosoftAvc) {
  // Fix 6: every kept candidate is smoked (dead-encoder detection)
  // EXCEPT "Microsoft AVC DX12" — the measured 2026-12-01 second-
  // instance fault requires the production MFT to be the FIRST
  // instance of that MFT type in the process.
  EXPECT_FALSE(core::candidateNeedsBehaviorSmoke("Microsoft AVC DX12 Encoder"));
  EXPECT_TRUE(core::candidateNeedsBehaviorSmoke(
      "Intel(R) Quick Sync Video H.264 Encoder MFT"));
  EXPECT_TRUE(core::candidateNeedsBehaviorSmoke("H264 Encoder MFT"));
}

// ------------------------------------------------- HI-BOX-ENC-FIX: the
// encoder detail rides the InternalError typed error to the file log.
//
// Defect (2026-12-04 live run): ALL launched apps failed with
// capture.share_failed reason="internal_error" (10x in host.log),
// zero frames, WGC consent never reached. The encoder starts FIRST in
// the pipeline (core::CaptureSessionManager::startSession — encoder
// before the surface/consent gate) and its per-candidate failure
// detail was STDERR-ONLY (the MFT console lines), so the file log was
// not diagnosable. Now the manager reads IVideoEncoder::lastStartDetail
// after a failed start() and reports it through
// IEncodedFrameConsumer::onEncoderStartFailed; the app layer logs the
// WARN event capture.encoder_start_failed (window identity + detail),
// immediately preceding the share_failed line for the returned
// InternalError.

TEST(CapturePipeline, EncoderStartFailureSurfacesDetailViaSink) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  // Script the per-session encoder to fail start() with the MFT
  // backend's detail shape ("label: token; label: token").
  fx.factory.scriptStartFailure(
      id, "avc_dx12: d3d12_create_device_failed 0x80004002; "
          "qsv: start_of_stream=C00D36B5");
  // Encoder-first: the typed error is InternalError (the
  // share_failed reason token) and the SURFACE IS NEVER ATTEMPTED —
  // the consent gate is a later blocker, not this one.
  EXPECT_EQ(fx.share(id), core::CaptureError::InternalError);
  EXPECT_EQ(fx.source.startCount(id), 0);
  // The detail travels with the failure (the new sink hook — the seam
  // the app layer turns into the capture.encoder_start_failed WARN).
  EXPECT_EQ(fx.sink.encoderStartFailureCount(id), 1);
  EXPECT_EQ(fx.sink.lastEncoderStartFailure(id),
            "avc_dx12: d3d12_create_device_failed 0x80004002; "
            "qsv: start_of_stream=C00D36B5");
  // Existing behavior unchanged: the "start_failed" token is still
  // reported, and a failed share leaves no shared session.
  EXPECT_EQ(fx.sink.errorCount(), 1u);
  EXPECT_FALSE(fx.mgr->isShared(id));
}

// A successful share reports NO encoder-start failure (the hook fires
// only on the encoder-failure path; a later surface failure is the
// resume-failure hook's domain, not this one).
TEST(CapturePipeline, EncoderStartSuccessReportsNoStartFailure) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  EXPECT_EQ(fx.share(id), core::CaptureError::None);
  EXPECT_EQ(fx.sink.encoderStartFailureCount(id), 0);
  EXPECT_EQ(fx.sink.errorCount(), 0u);
  EXPECT_TRUE(fx.mgr->isShared(id));
}

// ---------------------------------------------------------------------------
// HI-BOX-ENCODE-CRASH-FIX (H-MEDIA): zero-geometry guard.
//
// A window record with w==0 or h==0 cannot produce a capturable
// surface; pre-fix it created a degenerate session whose encoder start
// failed with an EMPTY diagnostic detail (2026-12-06 live run: window
// 2c5d32d3 logged capture.encoder_start_failed detail=""). The guard
// refuses the start BEFORE any session/encoder/worker/surface is
// created and reports the structured reason through the encoded sink
// (the app layer turns it into the WARN capture.encoder_start_failed
// detail="zero_geometry", immediately preceding the caller's
// capture.share_failed line for the returned error).
TEST(CapturePipeline, ZeroGeometryShareRefusedWithReason) {
  Fixture fx;
  fx.start();
  core::WindowRecord rec;
  rec.window_id = "zero-geo-1";
  rec.hwnd = "0xZG";
  rec.pid = 4242;
  // surface_kind defaults to IndependentTopLevel — the only kind
  // shareWindow accepts (a hand-built record needs no registry).
  rec.width_px = 0;
  rec.height_px = 0;
  EXPECT_EQ(fx.mgr->shareWindow(rec), core::CaptureError::SourceUnavailable);
  // No session, no encoder, no surface, no worker: nothing created.
  EXPECT_FALSE(fx.mgr->isShared("zero-geo-1"));
  EXPECT_EQ(fx.source.startCount("zero-geo-1"), 0);
  EXPECT_EQ(fx.factory.current("zero-geo-1"), nullptr);
  // The structured reason travelled through the sink hook.
  EXPECT_EQ(fx.sink.encoderStartFailureCount("zero-geo-1"), 1);
  EXPECT_EQ(fx.sink.lastEncoderStartFailure("zero-geo-1"), "zero_geometry");
  // The degenerate HALF-geometry record is refused the same way.
  rec.window_id = "zero-geo-2";
  rec.width_px = 640;
  rec.height_px = 0;
  EXPECT_EQ(fx.mgr->shareWindow(rec), core::CaptureError::SourceUnavailable);
  EXPECT_FALSE(fx.mgr->isShared("zero-geo-2"));
  EXPECT_EQ(fx.source.startCount("zero-geo-2"), 0);
  EXPECT_EQ(fx.sink.encoderStartFailureCount("zero-geo-2"), 1);
  EXPECT_EQ(fx.sink.lastEncoderStartFailure("zero-geo-2"), "zero_geometry");
}

// ------------------------------------------------- HI-BOX-NO-VIDEO-FIX:
// the geometry-arrival re-correlation + the registry-driven start
// result surfacing.
//
// Proven chain (2026-12-06 DIAG): a window first sighted hidden/unsized
// is tracked 0x0 (MakeFullInfo publishes client-area geometry ONLY for
// a non-empty rect); the anchor heuristic requires a non-zero client
// area AT FIRST SIGHT, and geometry arriving later never re-triggered
// correlation — the window stayed uncorrelated, unannounced and
// unstarted forever (the UGREEN-NAS pattern). The registry now
// re-correlates on the 0 -> non-zero geometry transition (mergeInto),
// and the launch flow anchors deterministically
// (anchorSessionPrimaryWindow — pinned in tests/window_registry_test.cpp).
// The registry-driven start result is no longer DISCARDED: it rides
// IEncodedFrameConsumer::onAutoStartResult (the app layer logs
// capture.autostart_ok / capture.autostart_failed — pre-fix the host
// logged NO success events and a failed auto-start left no signal).

TEST(CapturePipeline, GeometryArrivalReCorrelatesZeroGeometryWindow) {
  Fixture fx;
  fx.start();
  fx.reg.registerSession("sess", 100);

  // First sight: hidden, NO geometry (the MakeFullInfo 0x0 case —
  // has_geometry stays false). PID alone never correlates (ADR-0006
  // rule 3 needs corroboration; the anchor heuristic skips 0x0), so
  // the window stays uncorrelated.
  auto info = makeInfo("0xWG", 100);
  info.has_geometry = false;
  info.width_px = 0;
  info.height_px = 0;
  info.visible = false;  // created hidden
  appApply(fx.reg, *fx.mgr,
           core::WindowEvent{core::WinEventKind::Create, std::move(info)});
  auto rec0 = fx.reg.findByHwnd("0xWG").value();
  EXPECT_EQ(rec0.app_session_id, "");
  EXPECT_FALSE(fx.mgr->isShared(rec0.window_id));

  // The window renders: geometry arrives -> the registry re-correlates
  // (the anchor heuristic's second chance) -> session assigned, role
  // Main, and the Reannounce reaches the wire (the client finally
  // learns of the window).
  core::NativeWindowInfo geo;
  geo.hwnd = "0xWG";
  geo.has_geometry = true;
  geo.x = 10;
  geo.y = 20;
  geo.width_px = 640;
  geo.height_px = 480;
  geo.dpi_scale_percent = 100;
  auto notifs = fx.reg.applyEvent(
      core::WindowEvent{core::WinEventKind::LocationChange, std::move(geo)});
  fx.mgr->onRegistryNotifications(notifs);
  bool saw_reannounce = false;
  for (const auto& n : notifs) {
    if (n.kind == core::RegistryNotificationKind::Reannounce &&
        n.record.app_session_id == "sess")
      saw_reannounce = true;
  }
  EXPECT_TRUE(saw_reannounce);
  auto rec1 = fx.reg.findByHwnd("0xWG").value();
  EXPECT_EQ(rec1.app_session_id, "sess");
  EXPECT_EQ(rec1.role, core::WindowRole::Main);
  // Still hidden: the gate (and AutoStart) must NOT share yet.
  EXPECT_FALSE(fx.mgr->isShared(rec1.window_id));

  // The window is shown: the Update path's gate fires -> the session
  // starts (the full chain: correlated -> announced -> started).
  appShow(fx.reg, *fx.mgr, "0xWG");
  EXPECT_TRUE(fx.mgr->isShared(rec1.window_id));
  EXPECT_EQ(fx.mgr->stateOf(rec1.window_id),
            core::CaptureSessionState::Running);
}

// The registry-driven start result is no longer DISCARDED (Fix 3/4).
// Pre-fix the AutoStart caller discarded startSession's return: the
// zero-geometry guard's comment even promised the capture.share_failed
// line "the caller emits" — but the AutoStart caller emitted nothing,
// so a failed auto-start left NO trace in host.log.
TEST(CapturePipeline, AutoStartZeroGeometryFailureSurfacesViaSink) {
  Fixture fx;
  fx.start();
  fx.reg.registerSession("sess", 100, {100});
  const std::string idm = createWin(fx.reg, *fx.mgr, "0xM", 100);
  ASSERT_EQ(fx.share(idm), core::CaptureError::None);
  ASSERT_EQ(fx.mgr->stateOf(idm), core::CaptureSessionState::Running);

  // The auxiliary dialog appears 0x0 (first sight hidden/unsized) but
  // correlates via the owner edge (rule 1) -> Announce with session ->
  // AutoStart (another session of the app is Running) -> the
  // zero-geometry guard refuses the start.
  const std::string idd =
      createWin(fx.reg, *fx.mgr, "0xD", 100, 0, 0, 100, std::string("0xM"));
  ASSERT_FALSE(idd.empty());
  EXPECT_EQ(fx.reg.find(idd).value().app_session_id, "sess");

  // The failure surfaces through the sink hook (pre-fix: discarded).
  EXPECT_EQ(fx.sink.autoStartResultCount(idd), 1);
  EXPECT_EQ(fx.sink.lastAutoStartResult(idd),
            core::CaptureError::SourceUnavailable);
  // The structured reason still rides the encoder-start hook.
  EXPECT_EQ(fx.sink.encoderStartFailureCount(idd), 1);
  EXPECT_EQ(fx.sink.lastEncoderStartFailure(idd), "zero_geometry");
  // No session, no surface: nothing created.
  EXPECT_FALSE(fx.mgr->isShared(idd));
  EXPECT_EQ(fx.source.startCount(idd), 0);
}

// The success side of the same hook (Fix 4): pre-fix the host logged
// NO success events, so "never tracked" vs "tracked-but-uncorrelated"
// vs "running-but-silent" were indistinguishable in host.log.
TEST(CapturePipeline, AutoStartSuccessReportsViaSink) {
  Fixture fx;
  fx.start();
  fx.reg.registerSession("sess", 100, {100});
  const std::string idm = createWin(fx.reg, *fx.mgr, "0xM", 100);
  ASSERT_EQ(fx.share(idm), core::CaptureError::None);
  ASSERT_EQ(fx.mgr->stateOf(idm), core::CaptureSessionState::Running);

  // The auxiliary dialog appears with geometry: AutoStart succeeds.
  const std::string idd =
      createWin(fx.reg, *fx.mgr, "0xD", 100, 64, 40, 100, std::string("0xM"));
  ASSERT_FALSE(idd.empty());
  EXPECT_EQ(fx.sink.autoStartResultCount(idd), 1);
  EXPECT_EQ(fx.sink.lastAutoStartResult(idd), core::CaptureError::None);
  EXPECT_EQ(fx.mgr->stateOf(idd), core::CaptureSessionState::Running);
  EXPECT_TRUE(fx.mgr->isShared(idd));
  EXPECT_EQ(fx.m(idd).auto_shared, true);
}

TEST(CapturePipeline, EncoderAdoptionReportsViaSinkChain) {
  // HI-BOX-NO-VIDEO-FIX (Fix 7, manager-side segment): the encoder
  // backend reports the ADOPTION through its per-session sink;
  // CountingSink forwards it (noteEncoderAdopted) to the app sink —
  // pre-fix the selection was stderr-only and host.log could not say
  // WHICH encoder a session adopted. (The Win32 backend's emission is
  // covered on the Windows gate; the pure selection rules are covered
  // by the EncoderCandidates suite above.)
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  ASSERT_EQ(fx.share(id), core::CaptureError::None);
  EXPECT_EQ(fx.sink.encoderAdoptedCount(id), 1);
  EXPECT_EQ(fx.sink.lastEncoderAdopted(id), "fake_avc_dx12");
}

// HI-BOX-ENCODE-CRASH-FIX (H3): the resume path's IDR request is
// DEFERRED to the session worker thread.
//
// Pre-fix the resume path in onRegistryNotification called
// enc->requestKeyframe() DIRECTLY on the registry-notify thread while
// the worker could still be draining pre-minimize frames (the Pause
// path stops the SURFACE, not the worker): requestKeyframe -> recycle
// mutates the encoder's inner state concurrently with the worker's
// encodeFrame — a data race (UAF/double-free class). The fix defers
// the request through a per-session flag the worker services in its
// loop. This test pins the thread affinity: the resume-path
// requestKeyframe must arrive on the worker thread (the first
// encodeFrame caller), not on the notify thread. The START-path
// request (startSession, before the worker exists) legitimately runs
// on the caller thread — asserted as the baseline.
TEST(CapturePipeline, ResumeKeyframeRequestRunsOnWorkerThread) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0xKF", 4242);
  ASSERT_EQ(fx.share(id), core::CaptureError::None);
  auto st = fx.factory.current(id);
  ASSERT_NE(st, nullptr);
  // Drive one frame so the worker thread encodes (records its id).
  fx.source.emit(frame(id, 1, 1000));
  ASSERT_TRUE(waitFor([&] { return st->encoded.load() >= 1; }));
  std::thread::id worker_thread;
  {
    std::lock_guard<std::mutex> lk(st->th_mu);
    ASSERT_TRUE(st->encode_thread_set);
    worker_thread = st->encode_thread;
  }
  // The start-path keyframe request (before the worker exists) ran on
  // this (test) thread — the baseline for the assertion below.
  {
    std::lock_guard<std::mutex> lk(st->th_mu);
    ASSERT_GE(st->request_threads.size(), 1u);
    EXPECT_NE(st->request_threads.front(), worker_thread);
  }
  // Minimize -> Paused (the default policy), then restore -> the
  // resume path. The worker is idle by now (the frame was drained
  // before the minimize), so the deferred request must still run on
  // the worker thread.
  setMinimized(fx.reg, *fx.mgr, "0xKF", true);
  ASSERT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Paused);
  setMinimized(fx.reg, *fx.mgr, "0xKF", false);
  // The deferred requestKeyframe must arrive on the worker thread.
  // Pre-fix the resume path called it on the notify thread (here:
  // this test thread) -> this wait times out and the test fails.
  const bool on_worker = waitFor([&] {
    std::lock_guard<std::mutex> lk(st->th_mu);
    return !st->request_threads.empty() &&
           st->request_threads.back() == worker_thread;
  });
  EXPECT_TRUE(on_worker);
  // Sanity: the resume path DID request a keyframe (start + resume =
  // 2) and the session is Running again.
  EXPECT_EQ(fx.mgr->metrics(id).keyframe_requests, 2u);
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Running);
}

// ------------------------------------------------- HI-BOX-NO-VIDEO-FIX-V4
//
// Fix 2 (encoder pump gap): a SPARSE stream must DELIVER without a
// subsequent feed. The in-box MFT holds a fed frame's access unit
// until the encoder is PUMPED — encodeFrame (ProcessInput) alone
// delivers nothing (measured 2026-11-28 / 2026-12-07). Pre-fix the
// manager worker waited INDEFINITELY on an empty gate
// (capture_session_manager.cpp worker cv.wait), so a stream that fed
// ONE frame and then went quiet held its IDR inside the encoder until
// stop() — the 2026-12-07 live signature: 1 frame fed over 25.8 min,
// zero packets sent, client Decode 0.0 fps blank.
//
// DeferredOutputEncoder models that contract: encodeFrame accepts the
// input but delivers NOTHING; the encoded frame surfaces only on
// pumpOutputs() (exactly the MFT's behavior). The worker's bounded
// idle pump (timed cv wait + pump between waits) must deliver it
// without any further feed.
//
// RED pre-fix (the worker never pumped on an empty gate): this test
// times out. GREEN post-fix. The pump runs on the worker thread — the
// sole-encoder-thread invariant (HI-BOX-ENCODE-CRASH-FIX).
namespace {

class DeferredOutputEncoder final : public core::IVideoEncoder {
 public:
  DeferredOutputEncoder(std::string id, core::IEncodedFrameConsumer& sink)
      : id_(std::move(id)), sink_(sink) {}
  bool start(uint32_t, uint32_t, uint32_t) override { return true; }
  void stop() override {}
  // Accepts the input; delivers NOTHING (the output stays "inside the
  // MFT" until pumped — the modeled defect).
  bool encodeFrame(const core::CapturedFrame& frame) override {
    std::lock_guard<std::mutex> lk(mu_);
    pending_seqs_.push_back(frame.seq);
    accepted_++;
    return true;
  }
  void requestKeyframe() override {}
  // The pump delivers the accepted-but-undelivered inputs (models the
  // MFT emitting its queued outputs when polled). Called ONLY from the
  // worker thread (the seam contract); the mutex keeps the test-side
  // queries race-free. The sink callback runs OUTSIDE the lock (the
  // sink takes the manager lock; no cycle back into this encoder).
  void pumpOutputs(uint32_t /*timeout_ms*/) override {
    std::vector<uint64_t> seqs;
    {
      std::lock_guard<std::mutex> lk(mu_);
      seqs.swap(pending_seqs_);
    }
    pumps_++;
    for (uint64_t seq : seqs) {
      core::EncodedFrame ef;
      ef.window_id = id_;
      ef.source_seq = seq;
      ef.frame_seq = seq_out_++;
      ef.keyframe = true;
      ef.payload = {0xDE, 0xC0};
      sink_.onEncodedFrame(ef);
    }
  }
  int pumpCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return pumps_;
  }
  int acceptedCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return accepted_;
  }

 private:
  std::string id_;
  core::IEncodedFrameConsumer& sink_;
  mutable std::mutex mu_;
  std::vector<uint64_t> pending_seqs_;
  int accepted_ = 0;
  int pumps_ = 0;
  uint32_t seq_out_ = 0;
};

class DeferredOutputEncoderFactory final : public core::IVideoEncoderFactory {
 public:
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id,
      core::IEncodedFrameConsumer& sink) override {
    auto enc = std::make_unique<DeferredOutputEncoder>(window_id, sink);
    std::lock_guard<std::mutex> lk(mu_);
    current_ = enc.get();
    return enc;
  }
  DeferredOutputEncoder* current() const {
    std::lock_guard<std::mutex> lk(mu_);
    return current_;
  }

 private:
  mutable std::mutex mu_;
  DeferredOutputEncoder* current_ = nullptr;
};

}  // namespace

TEST(CapturePipeline, SparseStreamDeliversViaWorkerIdlePump) {
  FakeSource source;
  DeferredOutputEncoderFactory factory;
  EncodedSink sink;
  core::CaptureManagerConfig config;
  core::CaptureSessionManager mgr(source, factory, sink, config);

  // A valid, visible, top-level record (mirrors the Win32 hermetic
  // test's record shape so the share gate accepts it).
  core::WindowRecord rec;
  rec.window_id = "idle-pump-1";
  rec.hwnd = "0xIP";
  rec.pid = 4242;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr.shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] { return mgr.stateOf("idle-pump-1") ==
                                  core::CaptureSessionState::Running; }));

  // ONE frame, then SILENCE — the sparse-stream case (the production
  // signature: a single fed frame, no second feed for 25.8 min).
  source.emit(frame("idle-pump-1", 1, 1000));

  // The worker's idle pump must deliver the fed frame's output WITHOUT
  // a second feed. Bounded wait; the worker wakes every
  // kWorkerIdleWakeMs and pumps — delivery lands well inside this
  // bound. Pre-fix (indefinite cv wait, no pump) this TIMES OUT.
  ASSERT_TRUE(waitFor([&] { return sink.countFor("idle-pump-1") >= 1; },
                      5000))
      << "the worker's idle pump must deliver a fed frame's output "
         "without a subsequent feed (HI-BOX-NO-VIDEO-FIX-V4 Fix 2)";
  EXPECT_GE(factory.current()->pumpCount(), 1);
  EXPECT_EQ(factory.current()->acceptedCount(), 1);
  // The session stays healthy (the pump is bounded and non-fatal).
  EXPECT_EQ(mgr.stateOf("idle-pump-1"), core::CaptureSessionState::Running);
  EXPECT_EQ(mgr.unshareWindow("idle-pump-1"), core::CaptureError::None);
}

// ------------------------------------------------- HI-BOX-WEDGE-ENCODER-FIX
//
// Simulation models for the two intertwined host defects — #3 (the
// mid-stream encoder-stall watchdog) and #1 (the scanner-thread wedge on
// a stuck capture teardown). NOT live reproduction: the fakes below
// deterministically reproduce the production failure signatures
// (a hard-stalled sync MFT — input accepted, zero output, no MEError;
// and a worker stuck forever inside an encoder call).

namespace {

// Models the in-box software H264 MFT hard-stall (measured live
// 2026-12-08/09): input ACCEPTED (encodeFrame returns true), ZERO
// output (pumpOutputs delivers nothing), no error. Pre-fix the manager
// had NO mid-stream watchdog — detection existed only at stop() time
// (the MFT backend's encoder_wedged_leaked) — so a stalled stream stayed
// frozen until an external client keyframe request.
//
// requestKeyframe() counts recycles (on the paced wrapper it is a full
// recycle: drain + stop + fresh MFT — the manager's proactive-recycle
// signal). recover_after_ < 0 => NEVER recover (a permanent stall, so
// the recycle bound can be exercised to exhaustion). Otherwise the
// accepted backlog is delivered once recycles_ >= recover_after_
// (models the fresh-MFT recovery); the test arms recover_after_ at
// runtime (setRecoverAfter) exactly when the watchdog fires, so the
// recovery is deterministic and independent of the start IDR count.
class StalledEncoder final : public core::IVideoEncoder {
 public:
  StalledEncoder(std::string id, core::IEncodedFrameConsumer& sink,
                 int recover_after)
      : id_(std::move(id)), sink_(sink), recover_after_(recover_after) {}
  bool start(uint32_t, uint32_t, uint32_t) override { return true; }
  void stop() override {
    std::lock_guard<std::mutex> lk(mu_);
    stopped_ = true;
  }
  bool encodeFrame(const core::CapturedFrame& f) override {
    std::lock_guard<std::mutex> lk(mu_);
    pending_seqs_.push_back(f.seq);
    accepted_++;
    return true;  // input accepted — the stall is on the OUTPUT side
  }
  void requestKeyframe() override {
    std::lock_guard<std::mutex> lk(mu_);
    recycles_++;  // the manager's proactive recycle (the watchdog)
  }
  void pumpOutputs(uint32_t) override {
    std::vector<uint64_t> seqs;
    {
      std::lock_guard<std::mutex> lk(mu_);
      if (recover_after_ >= 0 && recycles_ >= recover_after_)
        seqs.swap(pending_seqs_);  // recovery: the backlog is delivered
    }
    for (uint64_t seq : seqs) {
      core::EncodedFrame ef;
      ef.window_id = id_;
      ef.source_seq = seq;
      ef.frame_seq = seq_out_++;
      ef.keyframe = true;
      ef.payload = {0xDE, 0xC0};
      sink_.onEncodedFrame(ef);  // outside the lock (the sink takes the manager lock)
    }
  }
  int recycles() const {
    std::lock_guard<std::mutex> lk(mu_);
    return recycles_;
  }
  int accepted() const {
    std::lock_guard<std::mutex> lk(mu_);
    return accepted_;
  }
  bool stopped() const {
    std::lock_guard<std::mutex> lk(mu_);
    return stopped_;
  }
  void setRecoverAfter(int n) {
    std::lock_guard<std::mutex> lk(mu_);
    recover_after_ = n;
  }

 private:
  std::string id_;
  core::IEncodedFrameConsumer& sink_;
  int recover_after_;
  mutable std::mutex mu_;
  std::vector<uint64_t> pending_seqs_;
  int accepted_ = 0;
  int recycles_ = 0;
  uint32_t seq_out_ = 0;
  bool stopped_ = false;
};

class StalledEncoderFactory final : public core::IVideoEncoderFactory {
 public:
  explicit StalledEncoderFactory(int recover_after = -1)
      : recover_after_(recover_after) {}
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id,
      core::IEncodedFrameConsumer& sink) override {
    auto enc =
        std::make_unique<StalledEncoder>(window_id, sink, recover_after_);
    std::lock_guard<std::mutex> lk(mu_);
    current_ = enc.get();
    return enc;
  }
  StalledEncoder* current() const {
    std::lock_guard<std::mutex> lk(mu_);
    return current_;
  }

 private:
  int recover_after_;
  mutable std::mutex mu_;
  StalledEncoder* current_ = nullptr;
};

// Models a worker stuck inside a hard-stalled MFT call: encodeFrame
// accepts the input and NEVER returns (the thread is blocked inside a
// ProcessInput/ProcessOutput that will never complete — the
// encoder_wedged_leaked class). This is the capture thread that the #1
// scanner-wedge joinAndRelease used to block on forever. The in_encode
// flag lets the test detect that the worker is stuck. It never wakes:
// the stuck worker and its (leaked) session reference this object, and
// waking it would touch a manager the test may have destroyed
// (bounded-leak model — the same class as the wedged MFT itself).
class StuckEncoder final : public core::IVideoEncoder {
 public:
  explicit StuckEncoder(std::string id) : id_(std::move(id)) {}
  bool start(uint32_t, uint32_t, uint32_t) override { return true; }
  void stop() override {}
  bool encodeFrame(const core::CapturedFrame&) override {
    in_encode_.store(true);
    for (;;)  // block forever — the hard-stalled MFT call
      std::this_thread::sleep_for(std::chrono::hours(1));
  }
  void requestKeyframe() override {}
  bool inEncode() const { return in_encode_.load(); }

 private:
  std::string id_;
  std::atomic<bool> in_encode_{false};
};

// Creates a StuckEncoder for the designated stuck window and a healthy
// (synchronous-delivery) FakeEncoder for every other window (the
// post-leak health check needs a working encoder to prove the manager
// stays functional after a bounded leak).
class StuckEncoderFactory final : public core::IVideoEncoderFactory {
 public:
  explicit StuckEncoderFactory(std::string stuck_id)
      : stuck_id_(std::move(stuck_id)) {}
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id,
      core::IEncodedFrameConsumer& sink) override {
    if (window_id == stuck_id_) {
      auto enc = std::make_unique<StuckEncoder>(window_id);
      std::lock_guard<std::mutex> lk(mu_);
      current_stuck_ = enc.get();
      return enc;
    }
    auto st = std::make_shared<FakeEncoderStats>();
    return std::make_unique<FakeEncoder>(window_id, sink, std::move(st));
  }
  StuckEncoder* currentStuck() const {
    std::lock_guard<std::mutex> lk(mu_);
    return current_stuck_;
  }

 private:
  std::string stuck_id_;
  mutable std::mutex mu_;
  StuckEncoder* current_stuck_ = nullptr;
};

}  // namespace

// HI-BOX-WEDGE-ENCODER-FIX (#3): the mid-stream encoder-stall watchdog
// must recycle the encoder PROACTIVELY when frames are fed but nothing
// is encoded back — instead of waiting for an external client keyframe
// request. Pre-fix there was NO mid-stream watchdog (detection only at
// stop() time), so a stalled stream stayed frozen (delivered stays 0);
// this test TIMES OUT pre-fix (RED) and passes post-fix (GREEN).
TEST(CapturePipeline, EncoderStallWatchdogRecyclesProactively) {
  FakeSource source;
  // recover_after = -1 (never deliver) until the test arms recovery at
  // the exact moment the watchdog fires — deterministic, independent of
  // the start IDR request count.
  StalledEncoderFactory factory(/*recover_after=*/-1);
  EncodedSink sink;
  core::CaptureManagerConfig config;
  config.encoder_stall_watchdog_ms = 300;  // fast for the test
  core::CaptureSessionManager mgr(source, factory, sink, config);

  core::WindowRecord rec;
  rec.window_id = "stall-watch-1";
  rec.hwnd = "0xSW";
  rec.pid = 4243;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr.shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr.stateOf("stall-watch-1") == core::CaptureSessionState::Running;
  }));
  const int base_recycles = factory.current()->recycles();  // the start IDR

  // Feed continuously (the watchdog's feed-recency guard needs an
  // ACTIVE stream). The encoder accepts but delivers NOTHING (the hard
  // stall). The watchdog must fire after ~encoder_stall_watchdog_ms and
  // recycle proactively (requestKeyframe => recycles > base).
  uint64_t seq = 1;
  const auto feed_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
  while (std::chrono::steady_clock::now() < feed_deadline &&
         factory.current()->recycles() <= base_recycles) {
    const uint64_t s = seq++;
    source.emit(frame("stall-watch-1", s, s * 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_TRUE(waitFor([&] { return factory.current()->recycles() > base_recycles; },
                      3000))
      << "the mid-stream encoder-stall watchdog must recycle the encoder "
         "PROACTIVELY when frames feed but nothing is encoded back "
         "(HI-BOX-WEDGE-ENCODER-FIX #3)";
  EXPECT_TRUE(sink.hasErrorPrefix("stall-watch-1", "encoder_stalled"));

  // Arm recovery at the current recycle count (the fresh-MFT model):
  // the next idle pump delivers the accepted backlog and the recovery
  // event closes the loop.
  factory.current()->setRecoverAfter(factory.current()->recycles());
  ASSERT_TRUE(waitFor([&] { return sink.countFor("stall-watch-1") >= 1; }, 5000))
      << "the recycled (fresh) encoder generation must deliver — the "
         "stream recovers instead of staying frozen";
  EXPECT_GE(sink.recoveredCount("stall-watch-1"), 1);
  EXPECT_EQ(mgr.stateOf("stall-watch-1"), core::CaptureSessionState::Running);
  EXPECT_EQ(mgr.unshareWindow("stall-watch-1"), core::CaptureError::None);
}

// HI-BOX-WEDGE-ENCODER-FIX (#3): the recycle loop must be BOUNDED. After
// K recycles in T seconds against a PERMANENTLY stalled encoder, the
// session must end with an error instead of leaking a COM set per
// recycle forever (the Dec-8 ~30s wedge cadence / 26MB->1.6GB growth).
TEST(CapturePipeline, EncoderStallRecycleBoundEndsStream) {
  FakeSource source;
  StalledEncoderFactory factory(/*recover_after=*/-1);  // never recovers
  EncodedSink sink;
  core::CaptureManagerConfig config;
  config.encoder_stall_watchdog_ms = 200;
  config.encoder_recycle_max = 2;
  config.encoder_recycle_window_ms = 5000;
  core::CaptureSessionManager mgr(source, factory, sink, config);

  core::WindowRecord rec;
  rec.window_id = "stall-exhaust-1";
  rec.hwnd = "0xSE";
  rec.pid = 4244;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr.shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr.stateOf("stall-exhaust-1") == core::CaptureSessionState::Running;
  }));
  // The encoder's recycle counter includes the START IDR request
  // (requestKeyframe at session start); the watchdog bound counts only
  // the PROACTIVE recycles, so measure against this baseline.
  const int base_recycles = factory.current()->recycles();

  // Feed continuously; the encoder never recovers. The watchdog fires,
  // recycles, and after the bound (2 recycles) EXHAUSTS: the session
  // ends with an error instead of leaking forever.
  uint64_t seq = 1;
  const auto feed_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
  while (std::chrono::steady_clock::now() < feed_deadline &&
         !sink.hasError("stall-exhaust-1", "encoder_recycle_exhausted")) {
    const uint64_t s = seq++;
    source.emit(frame("stall-exhaust-1", s, s * 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_TRUE(
      waitFor([&] {
        return sink.hasError("stall-exhaust-1", "encoder_recycle_exhausted");
      }, 5000))
      << "the recycle loop must BOUND (end the stream + error) after K "
         "recycles in T instead of leaking a COM set per recycle forever "
         "(HI-BOX-WEDGE-ENCODER-FIX #3)";
  EXPECT_EQ(mgr.stateOf("stall-exhaust-1"), core::CaptureSessionState::Ended);
  EXPECT_TRUE(factory.current()->stopped());
  // The watchdog recycle loop is BOUNDED: at most encoder_recycle_max
  // (2) PROACTIVE recycles beyond the start IDR — never more.
  EXPECT_LE(factory.current()->recycles(), base_recycles + 2);
  EXPECT_TRUE(sink.hasErrorPrefix("stall-exhaust-1", "encoder_stalled"));
  // The ended session is released normally (no leak of the entry).
  EXPECT_EQ(mgr.unshareWindow("stall-exhaust-1"), core::CaptureError::None);
  EXPECT_EQ(mgr.leakedSessionCount(), 0u);
}

// P1 (delivery-layer gap-episode fix, D1a CONFIRMED 2026-12-16): a
// delivery-layer seq-gap episode must resolve with ONE in-stream IDR
// request — NOT a full MFT recycle generation, and NOT the exhaustion
// budget. The 2026-12-10 live sweep (host PID 8772) measured the pre-P1
// failure: the MediaServer gap hook -> requestKeyframe -> the wrapper's
// recycle() storm (~25x/min; ~93 MB + ~14 threads per generation)
// tripped the exhaustion bound and killed a HEALTHY share (all 26
// encoded_error events encoder_recycle_exhausted; encode_failed=0 — the
// encoder NEVER failed; the delivery layer's intentional drops were
// misread as encoder discontinuities). LINEAGE: this test's predecessor
// KeyframeDrivenRecycleBoundEndsStream (HI-BOX-HOST-MEM-LEAK P0) pinned
// the OPPOSITE contract — that keyframe-driven RECYCLES ride the shared
// exhaustion bound. P1 removes the recycles at the source (the wrapper
// delegates IN-STREAM), so the keyframe path consumes NO budget; the
// bound still applies to the recycles that remain (stall path:
// EncoderStallRecycleBoundEndsStream /
// EncoderStallSlowRecycleCadenceStillExhausts; failure-class wrapper
// recycles: MeerrorRecycleEmissionsShareExhaustionBudget). Drives the
// EXACT production entry point (requestKeyframe — the same call the gap
// hook makes) PAST the old bound: the session must stay Running with
// zero encoder_recycle_exhausted and EXACTLY one in-stream request per
// drive at the encoder seam. RED pre-fix: the handler consumed the
// budget and ended the session at/after drive 2 (the wait for the
// in-stream request times out / the session is no longer Running).
// GREEN post-fix.
TEST(CapturePipeline, KeyframeRequestsResolveInStreamWithoutExhaustion) {
  FakeSource source;
  FakeEncoderFactory factory;
  EncodedSink sink;
  core::CaptureManagerConfig config;
  config.encoder_recycle_max = 2;
  config.encoder_recycle_window_ms = 5000;  // the drive loop fits inside
  core::CaptureSessionManager mgr(source, factory, sink, config);

  core::WindowRecord rec;
  rec.window_id = "kf-instream-1";
  rec.hwnd = "0xKI";
  rec.pid = 4246;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr.shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr.stateOf("kf-instream-1") == core::CaptureSessionState::Running;
  }));
  // The encoder's requestKeyframe counter includes the START IDR request
  // (the direct call at session start) — measure against this baseline
  // (same convention as the predecessor bound tests).
  const int base_requests =
      factory.current("kf-instream-1")->keyframe_requests.load();

  // Drive the EXACT production entry point the media gap hook calls,
  // PAST the old bound (5 > encoder_recycle_max=2). Each drive must
  // resolve with EXACTLY ONE in-stream request at the encoder seam —
  // waited per drive (deterministic; no coalescing ambiguity).
  for (int i = 0; i < 5; ++i) {
    const int before =
        factory.current("kf-instream-1")->keyframe_requests.load();
    ASSERT_TRUE(mgr.requestKeyframe("kf-instream-1"))
        << "drive " << i
        << ": the session must still be Running — pre-P1 the handler "
           "consumed the exhaustion budget on keyframe drives and ended "
           "the session (the 2026-12-10 gap-episode storm; D1a "
           "CONFIRMED 2026-12-16)";
    ASSERT_TRUE(waitFor([&] {
      return factory.current("kf-instream-1")->keyframe_requests.load() >
             before;
    }, 2000))
        << "drive " << i
        << ": a delivery-layer gap episode must resolve with one "
           "in-stream request at the encoder seam";
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    EXPECT_EQ(factory.current("kf-instream-1")->keyframe_requests.load(),
              before + 1)
        << "drive " << i
        << ": exactly ONE in-stream request per drive — no recycle "
           "generation, no duplication";
  }
  EXPECT_FALSE(sink.hasError("kf-instream-1", "encoder_recycle_exhausted"))
      << "a gap-episode keyframe request must NOT consume the recycle "
         "budget: the 2026-12-10 storm exhausted a HEALTHY share "
         "(encoder_recycle_exhausted x26, encode_failed=0)";
  EXPECT_EQ(mgr.stateOf("kf-instream-1"), core::CaptureSessionState::Running)
      << "the session must survive the gap episodes (in-stream IDR)";
  // The session is released normally (no leak of the entry).
  EXPECT_EQ(mgr.unshareWindow("kf-instream-1"), core::CaptureError::None);
  EXPECT_EQ(mgr.leakedSessionCount(), 0u);
}

// P1 discriminator (source-shape pin — the Win32 encoder seam does NOT
// compile on macOS; see the helper block above): a gap-episode keyframe
// request must resolve IN-STREAM — the wrapper delegates to the inner
// backend's requestKeyframe (exactly one in-stream request at the
// backend seam) and must NOT recycle (zero MFT generation replacements).
// The backend must prefer ICodecAPI::SetValue(CODECAPI_AVEncVideoForce-
// KeyFrame) — probe-verified on the live software MFT (probe_p1,
// 2026-12-16, run_force_codecapi_session0.txt: S_OK, key consumed, IDR
// on the NEXT input AU, no stream break) — with the existing FLUSH path
// as fallback, and the probe-proven silent no-op attribute-store
// SetUINT32 call must be GONE. RED pre-fix: the wrapper body contains
// recycle(kRecycleDrainMs) (the storm trigger) and no in-stream
// delegation; the backend body contains the attribute-store no-op and
// no ICodecAPI path.
TEST(CapturePipeline, P1KeyframeRequestResolvesInStreamNotRecycle) {
  const std::string wrapper = ReadHostSource("app/PacedMfH264Encoder.hpp");
  const std::string body = ExtractFunctionBody(
      wrapper, "void PacedMfH264Encoder::requestKeyframe()");
  ASSERT_FALSE(body.empty())
      << "PacedMfH264Encoder::requestKeyframe body not found — the pin "
         "must track the production definition";
  // (a) ZERO recycles: the storm-trigger call must be GONE from the body.
  EXPECT_EQ(CountOccurrences(body, "recycle(kRecycleDrainMs)"), 0u)
      << "P1: a gap-episode keyframe request must NOT recycle (the "
         "2026-12-10 storm: ~25 full MFT recycles/min, ~93 MB + ~14 "
         "threads per generation -> encoder_recycle_exhausted on a "
         "HEALTHY share; D1a CONFIRMED 2026-12-16)";
  // (b) EXACTLY ONE in-stream request at the backend seam.
  EXPECT_EQ(CountOccurrences(body, "inner_->requestKeyframe()"), 1u)
      << "P1: the wrapper must delegate to the inner encoder's "
         "in-stream requestKeyframe exactly once";

  const std::string backend = ReadHostSource("win32/video/h264_encoder_mf.cpp");
  const std::string backend_body = ExtractFunctionBody(
      backend, "void MfH264Encoder::requestKeyframe()");
  ASSERT_FALSE(backend_body.empty())
      << "MfH264Encoder::requestKeyframe body not found — the pin must "
         "track the production definition";
  // Preferred mechanism: ICodecAPI::SetValue(ForceKeyFrame).
  EXPECT_NE(backend_body.find("ICodecAPI"), std::string::npos)
      << "P1: the backend must prefer ICodecAPI (probe-verified on the "
         "live software MFT: S_OK + IDR on the next input AU)";
  EXPECT_NE(backend_body.find("CODECAPI_AVEncVideoForceKeyFrame"),
            std::string::npos)
      << "P1: the backend must set CODECAPI_AVEncVideoForceKeyFrame";
  // The probe-proven silent no-op must be GONE (the attribute-store
  // path answers S_OK but the key is IGNORED —
  // run_force_attr_session0.txt).
  EXPECT_EQ(CountOccurrences(
                backend_body,
                "mft_attrs_->SetUINT32(CODECAPI_AVEncVideoForceKeyFrame"),
            0u)
      << "P1: the attribute-store SetUINT32(ForceKeyFrame) call is a "
         "probe-proven silent no-op and must be removed";
  // The stream_fresh_ skip is KEPT (the measured DX12 wedge guard).
  EXPECT_NE(backend_body.find("stream_fresh_"), std::string::npos)
      << "P1: the stream_fresh_ skip (the measured DX12 wedge guard) "
         "must be kept";
}

// ---------------------------------------------------------------------------
// P1 accounting fakes + tests (the MEError/encode_exception recycle path
// and the gap-episode observability chain).
// ---------------------------------------------------------------------------

// P1 (delivery-layer gap-episode fix, D1a Q3) accounting fake: models the
// paced wrapper's MEError/encode_exception recycle path — every accepted
// feed emits ONE onEncoderRecycled(window, "meerror") through the sink
// chain (CountingSink -> noteEncoderRecycled) and delivers NOTHING (the
// stall shape). P1 folds that emission into the SAME shared exhaustion
// window the watchdog's recycles ride (no parallel counter): after
// encoder_recycle_max failure-class emissions inside the window, the
// deferred-bound check ends the session (encoder_recycle_exhausted).
// Pre-fold (pure forward — the P0-era state where the wrapper-internal
// recycles were the residual UNCOUNTED generation source): the emissions
// feed NOTHING — the session stays Running (RED: the exhaustion wait
// times out). GREEN post-fold.
class MeerrorRecyclingEncoder : public core::IVideoEncoder {
 public:
  MeerrorRecyclingEncoder(std::string id, core::IEncodedFrameConsumer& sink)
      : id_(std::move(id)), sink_(sink) {}
  bool start(uint32_t, uint32_t, uint32_t) override { return true; }
  std::string lastStartDetail() const override { return std::string(); }
  bool encodeFrame(const core::CapturedFrame&) override {
    // The wrapper's recycle() chokepoint fires onEncoderRecycled after
    // the generation is replaced — modeled here as one emission per
    // accepted feed (the MEError storm shape: ~25/min on 2026-12-10).
    sink_.onEncoderRecycled(id_, "meerror");
    return true;  // feed accepted; NOTHING delivered (the stall shape)
  }
  void requestKeyframe() override {}
  void stop() override { stopped_ = true; }
  bool stopped() const { return stopped_; }

 private:
  std::string id_;
  core::IEncodedFrameConsumer& sink_;
  bool stopped_ = false;
};

class MeerrorRecyclingEncoderFactory : public core::IVideoEncoderFactory {
 public:
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id,
      core::IEncodedFrameConsumer& sink) override {
    return std::make_unique<MeerrorRecyclingEncoder>(window_id, sink);
  }
};

// P1 observability fake: models the wrapper's gap-episode accounting
// emissions — ONE onKeyframeRequested + ONE onKeyframeInstream on the
// first feed (the in-stream resolution shape), then healthy keyframe
// delivery. Pins the emission chain: encoder seam -> CountingSink ->
// the manager's note forwards -> the app-side sink.
class KeyframeEpisodeEncoder : public core::IVideoEncoder {
 public:
  KeyframeEpisodeEncoder(std::string id, core::IEncodedFrameConsumer& sink)
      : id_(std::move(id)), sink_(sink) {}
  bool start(uint32_t, uint32_t, uint32_t) override { return true; }
  std::string lastStartDetail() const override { return std::string(); }
  bool encodeFrame(const core::CapturedFrame& frame) override {
    if (!episode_reported_) {
      episode_reported_ = true;
      sink_.onKeyframeRequested(id_, 1, 42);
      sink_.onKeyframeInstream(id_, "codecapi");
    }
    core::EncodedFrame ef;
    ef.window_id = id_;
    ef.source_seq = frame.seq;
    ef.frame_seq = 0;
    ef.keyframe = true;
    ef.payload = {0xAB};
    sink_.onEncodedFrame(ef);
    return true;
  }
  void requestKeyframe() override {}
  void stop() override {}

 private:
  std::string id_;
  core::IEncodedFrameConsumer& sink_;
  bool episode_reported_ = false;
};

class KeyframeEpisodeEncoderFactory : public core::IVideoEncoderFactory {
 public:
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id,
      core::IEncodedFrameConsumer& sink) override {
    return std::make_unique<KeyframeEpisodeEncoder>(window_id, sink);
  }
};

// P1 accounting test (D1a Q3): the wrapper-internal MEError/
// encode_exception recycle path must ride the SAME exhaustion accounting
// as the watchdog's recycles (the residual UNCOUNTED generation source —
// the pre-P0 state let ~25 full MFT recycles/min leak unboundedly; the
// P0 fold covered the DEFERRED keyframe path only). One feed = one
// failure-class recycle emission; after encoder_recycle_max emissions in
// the window the session must END (encoder_recycle_exhausted). RED
// pre-fold: the emissions feed nothing (pure forward) — the session
// stays Running and the exhaustion wait times out. GREEN post-fold.
TEST(CapturePipeline, MeerrorRecycleEmissionsShareExhaustionBudget) {
  FakeSource source;
  MeerrorRecyclingEncoderFactory factory;
  EncodedSink sink;
  core::CaptureManagerConfig config;
  config.encoder_recycle_max = 2;
  config.encoder_recycle_window_ms = 5000;  // the drive loop fits inside
  config.encoder_stall_watchdog_ms = 0;  // ISOLATE: the exhaustion must
                                         // come from the chokepoint fold,
                                         // not the watchdog (the stall
                                         // tests cover the watchdog).
  core::CaptureSessionManager mgr(source, factory, sink, config);

  core::WindowRecord rec;
  rec.window_id = "meerror-budget-1";
  rec.hwnd = "0xME";
  rec.pid = 4247;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr.shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr.stateOf("meerror-budget-1") == core::CaptureSessionState::Running;
  }));

  // Feed frames: each accepted feed emits ONE meerror recycle through
  // the sink chain. The shared window fills after encoder_recycle_max
  // (2) failure-class emissions -> the deferred-bound check ends the
  // session (exhaustEncoder MUST NOT run inside the sink callback — it
  // re-enters wrapper teardown — the worker checks the flag between
  // feeds, the same seam as keyframe_pending).
  uint64_t seq = 1;
  const auto feed_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
  while (std::chrono::steady_clock::now() < feed_deadline &&
         !sink.hasError("meerror-budget-1", "encoder_recycle_exhausted")) {
    const uint64_t s = seq++;
    source.emit(frame("meerror-budget-1", s, s * 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_TRUE(
      waitFor([&] {
        return sink.hasError("meerror-budget-1", "encoder_recycle_exhausted");
      }, 3000))
      << "the MEError/encode_exception recycle path must ride the SAME "
         "exhaustion accounting as the watchdog's (D1a Q3 — the residual "
         "UNCOUNTED generation source): after encoder_recycle_max "
         "failure-class recycles in the window the session must END "
         "instead of recycling forever";
  EXPECT_EQ(mgr.stateOf("meerror-budget-1"), core::CaptureSessionState::Ended);
  // The emissions carried their trigger through the whole chain.
  EXPECT_GE(sink.recycledCount("meerror-budget-1"), 2);
  EXPECT_TRUE(sink.hasRecycledWithTrigger("meerror-budget-1", "meerror"));
  // The ended session is released normally (no leak of the entry).
  EXPECT_EQ(mgr.unshareWindow("meerror-budget-1"), core::CaptureError::None);
  EXPECT_EQ(mgr.leakedSessionCount(), 0u);
}

// P1 observability pin: the recycle generation event carries its TRIGGER
// through the whole chain (encoder seam -> CountingSink ->
// noteEncoderRecycled -> the app-side sink). The app layer logs the
// trigger (capture.encoder_recycled trigger=...) — the attribution the
// D1a re-aim asked for (encoder_recycled had NO cause field; the Q3
// attribution gap). Behavioral half here (the manager seam); the
// app-layer log line is pinned by P1EncoderRecycledLogCarriesTrigger
// (source-shape — AppController.cpp is Win32-only).
TEST(CapturePipeline, EncoderRecycledEventCarriesTriggerThroughChain) {
  FakeSource source;
  MeerrorRecyclingEncoderFactory factory;  // emits onEncoderRecycled("meerror")
  EncodedSink sink;
  core::CaptureManagerConfig config;
  config.encoder_stall_watchdog_ms = 0;  // isolate: no watchdog interference
  core::CaptureSessionManager mgr(source, factory, sink, config);

  core::WindowRecord rec;
  rec.window_id = "kf-trigger-1";
  rec.hwnd = "0xKT";
  rec.pid = 4248;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr.shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr.stateOf("kf-trigger-1") == core::CaptureSessionState::Running;
  }));

  // One feed -> ONE meerror emission through the chain.
  source.emit(frame("kf-trigger-1", 1, 1000));
  ASSERT_TRUE(waitFor([&] { return sink.recycledCount("kf-trigger-1") >= 1; }))
      << "the recycle generation event must reach the app-side sink";
  EXPECT_TRUE(sink.hasRecycledWithTrigger("kf-trigger-1", "meerror"))
      << "the emission must carry its trigger (the observability pin)";
  EXPECT_EQ(mgr.unshareWindow("kf-trigger-1"), core::CaptureError::None);
}

// P1 observability pin: the gap-episode accounting line + the in-stream
// keyframe result line reach the app-side sink through the chain
// (encoder seam -> CountingSink -> noteKeyframeRequested /
// noteKeyframeInstream -> the app-side sink). The app layer logs
// capture.keyframe_requested / capture.keyframe_instream.
TEST(CapturePipeline, KeyframeEpisodeHooksReachTheAppSink) {
  FakeSource source;
  KeyframeEpisodeEncoderFactory factory;
  EncodedSink sink;
  core::CaptureManagerConfig config;
  config.encoder_stall_watchdog_ms = 0;
  core::CaptureSessionManager mgr(source, factory, sink, config);

  core::WindowRecord rec;
  rec.window_id = "kf-episode-1";
  rec.hwnd = "0xKE";
  rec.pid = 4249;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr.shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr.stateOf("kf-episode-1") == core::CaptureSessionState::Running;
  }));

  source.emit(frame("kf-episode-1", 1, 1000));
  ASSERT_TRUE(
      waitFor([&] { return sink.keyframeRequestedCount("kf-episode-1") >= 1; }))
      << "the gap-episode accounting line must reach the app-side sink";
  EXPECT_TRUE(sink.hasKeyframeRequested("kf-episode-1", 1, 42))
      << "the accounting tuple (window, requests, frame_seq) must ride "
         "the chain";
  EXPECT_TRUE(sink.hasKeyframeInstream("kf-episode-1", "codecapi"))
      << "the in-stream keyframe result line must reach the app-side sink";
  EXPECT_EQ(mgr.unshareWindow("kf-episode-1"), core::CaptureError::None);
}

// P1 regression guard (value pin): the exhaustion budget defaults are
// PINNED at 3 recycles / 60 s window (the production values — AppController
// does not override them; the sub-plan forbids changing them). A drift
// here silently changes the exhaustion semantics the whole P0/P1 chain
// accounts against.
TEST(CapturePipeline, EncoderRecycleBudgetDefaultsPinned) {
  core::CaptureManagerConfig config;
  EXPECT_EQ(3u, config.encoder_recycle_max)
      << "P1 regression guard: encoder_recycle_max must stay pinned at 3 "
         "(the sub-plan forbids changing the value)";
  EXPECT_EQ(60000u, config.encoder_recycle_window_ms)
      << "P1 regression guard: the recycle window must stay pinned at "
         "60000 ms (3-in-60s)";
}

// HI-BOX-REVERT6-AND-LIVELOCK: the recycle bound must be REACHABLE at
// the PRODUCTION recycle cadence. PROOF (2026-12-09 diagnosis of the
// deployed 7834dce image): every recycle blocks the worker ~30 s in
// drainLocked (kRecycleDrainMs, app/PacedMfH264Encoder.hpp), so
// recycles fire at a ~32 s period; THREE recycles span ~64 s > the
// 60 s window — the sliding-window bound only ever retains 2
// timestamps, the bound of 3 is NEVER reached, exhaustEncoder NEVER
// fired, and the stalled session zombified forever (the live log:
// encoder_recycle_exhausted=0, encoder_recovered=0, a ~32-34 s
// stall/recycle cadence = the 30 s drain). This test reproduces the
// SAME arithmetic at test scale: window 600 ms < 2 x the ~400 ms
// recycle period (the per-fire cooldown = encoder_stall_watchdog_ms),
// encoder_recycle_max 3 — against a NEVER-recovering encoder. Pre-fix
// (sliding-window bound only) exhaustion NEVER fires and the feed loop
// runs to the deadline — this test TIMES OUT (RED). Post-fix: the
// consecutive-UNRECOVERED-recycle counter is cadence-independent ->
// the session ends with encoder_recycle_exhausted after exactly 3
// recycles (GREEN).
TEST(CapturePipeline, EncoderStallSlowRecycleCadenceStillExhausts) {
  FakeSource source;
  StalledEncoderFactory factory(/*recover_after=*/-1);  // never recovers
  EncodedSink sink;
  core::CaptureManagerConfig config;
  config.encoder_stall_watchdog_ms = 400;  // stall window + per-fire cooldown
  config.encoder_recycle_max = 3;
  config.encoder_recycle_window_ms = 600;  // < 2 x period: the sliding
                                           // window can NEVER hold 3
  core::CaptureSessionManager mgr(source, factory, sink, config);

  core::WindowRecord rec;
  rec.window_id = "stall-cadence-1";
  rec.hwnd = "0xSC";
  rec.pid = 4245;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr.shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr.stateOf("stall-cadence-1") ==
           core::CaptureSessionState::Running;
  }));
  // The encoder's recycle counter includes the START IDR request
  // (requestKeyframe at session start); the watchdog bound counts only
  // the PROACTIVE recycles, so measure against this baseline.
  const int base_recycles = factory.current()->recycles();

  // Feed continuously; the encoder NEVER recovers (the production
  // zombie: packets_delta=0, delivered_fps=0.0 forever). The session
  // must end with encoder_recycle_exhausted after at most
  // encoder_recycle_max (3) proactive recycles — REGARDLESS of the
  // recycle cadence.
  uint64_t seq = 1;
  const auto feed_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(3500);
  while (std::chrono::steady_clock::now() < feed_deadline &&
         !sink.hasError("stall-cadence-1", "encoder_recycle_exhausted")) {
    const uint64_t s = seq++;
    source.emit(frame("stall-cadence-1", s, s * 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_TRUE(
      waitFor([&] {
        return sink.hasError("stall-cadence-1", "encoder_recycle_exhausted");
      }, 3000))
      << "the recycle bound must be REACHABLE at the production cadence: a "
         "recycle period > window/2 makes the sliding-window bound "
         "unreachable (3 recycles span > the window), so exhaustion must "
         "ALSO count CONSECUTIVE unrecovered recycles "
         "(HI-BOX-REVERT6-AND-LIVELOCK)";
  EXPECT_EQ(mgr.stateOf("stall-cadence-1"), core::CaptureSessionState::Ended);
  EXPECT_TRUE(factory.current()->stopped());
  // Bounded: at most encoder_recycle_max (3) PROACTIVE recycles beyond
  // the start IDR — never more (the pre-fix zombie recycled forever).
  EXPECT_LE(factory.current()->recycles(), base_recycles + 3);
  EXPECT_TRUE(sink.hasErrorPrefix("stall-cadence-1", "encoder_stalled"));
  // The zombie signature: delivery NEVER recovered.
  EXPECT_EQ(sink.recoveredCount("stall-cadence-1"), 0);
  // The ended session is released normally (no leak of the entry).
  EXPECT_EQ(mgr.unshareWindow("stall-cadence-1"), core::CaptureError::None);
  EXPECT_EQ(mgr.leakedSessionCount(), 0u);
}

// HI-BOX-ENCODER-FEED-FIX (teardown): after encoder_recycle_exhausted
// the DEAD stream must leave the media registry. sharedWindowIds() is
// the IMediaSharedProvider view the media server's syncStreams registers
// streams from (app/AppController.cpp SharedWindowsProvider); an ENDED
// session left in it keeps streamsRegistered()==1 forever with frozen
// counters and the client holds a frozen video window (the live 4ec6927
// wedge signature: encoder_recycle_exhausted at 22:11:49Z, then
// streams=1 + frames_stored=2 frozen for the rest of the log). The fix
// excludes ENDED sessions from sharedWindowIds() so the stream is
// unregistered (streams -> 0) through the EXISTING session-end path — no
// new wire messages. The session stays in the map (Ended) for metrics +
// the registry recreate path; the destructor joins its worker directly.
// RED pre-fix (the Ended session stayed in sharedWindowIds), GREEN
// post-fix.
TEST(CapturePipeline, EncoderStallExhaustedStreamLeavesRegistry) {
  FakeSource source;
  StalledEncoderFactory factory(/*recover_after=*/-1);  // never recovers
  EncodedSink sink;
  core::CaptureManagerConfig config;
  config.encoder_stall_watchdog_ms = 200;
  config.encoder_recycle_max = 2;
  config.encoder_recycle_window_ms = 5000;
  core::CaptureSessionManager mgr(source, factory, sink, config);

  core::WindowRecord rec;
  rec.window_id = "stall-registry-1";
  rec.hwnd = "0xSR";
  rec.pid = 4245;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr.shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr.stateOf("stall-registry-1") ==
           core::CaptureSessionState::Running;
  }));
  // While streaming, the window IS in the shared set (the media
  // provider registers its stream).
  ASSERT_NE(std::find(mgr.sharedWindowIds().begin(),
                      mgr.sharedWindowIds().end(),
                      "stall-registry-1"),
            mgr.sharedWindowIds().end());

  // Drive to exhaustion (the encoder never recovers): the watchdog
  // recycles, the consecutive-unrecovered bound ends the session.
  uint64_t seq = 1;
  const auto feed_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
  while (std::chrono::steady_clock::now() < feed_deadline &&
         !sink.hasError("stall-registry-1", "encoder_recycle_exhausted")) {
    const uint64_t s = seq++;
    source.emit(frame("stall-registry-1", s, s * 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_TRUE(waitFor([&] {
    return sink.hasError("stall-registry-1", "encoder_recycle_exhausted");
  }, 5000));
  ASSERT_EQ(mgr.stateOf("stall-registry-1"), core::CaptureSessionState::Ended);

  // THE FIX: the dead (Ended) session must NOT remain in the shared set
  // — the media server unregisters its stream (streamsRegistered -> 0)
  // and the client's frozen window is torn down via the existing path.
  const auto ids = mgr.sharedWindowIds();
  EXPECT_EQ(std::find(ids.begin(), ids.end(), "stall-registry-1"), ids.end())
      << "an ENDED (exhausted) session must leave sharedWindowIds (the "
         "media provider) so the dead stream is unregistered (streams->0) "
         "instead of persisting with frozen counters (HI-BOX-ENCODER-"
         "FEED-FIX teardown)";

  // HI-BOX-MFT-STALL-FIX (work item 2): the terminal exhaustion is also
  // QUEUED FOR CLIENT NOTIFICATION. The app layer (ProductionWindowSink,
  // window-source thread) drains this and emits window_remove/share_
  // stopped, so the client tears down the dead video window (the
  // confirmed live gap: after exhaustion the client's frozen window
  // persisted with "Video channel: Open" — no session-end event was
  // ever sent). Drain is destructive: notified exactly once per
  // termination.
  auto ended = mgr.drainTerminatedWindows();
  EXPECT_NE(std::find(ended.begin(), ended.end(), "stall-registry-1"),
            ended.end())
      << "encoder_recycle_exhausted must queue the window for client "
         "notification (drainTerminatedWindows) so the dead video window "
         "is torn down (HI-BOX-MFT-STALL-FIX work item 2)";
  EXPECT_TRUE(mgr.drainTerminatedWindows().empty())
      << "drainTerminatedWindows must be destructive (notify once per "
         "termination)";

  // The Ended session is still fully releasable (its worker was joined
  // by unshareWindow — no leak, no std::terminate on the joinable thread).
  EXPECT_EQ(mgr.unshareWindow("stall-registry-1"), core::CaptureError::None);
  EXPECT_EQ(mgr.leakedSessionCount(), 0u);
}

// HI-BOX-WEDGE-ENCODER-FIX (#3): the SourceClosed restart is DEBOUNCED.
// A SourceClosed BURST (the resize-churn signature that fed the #1
// scanner wedge — the Dec-8 evidence ended with a leaked WGC start
// resized with NO matching stop) used to restart the surface + encoder
// on EVERY error, bypassing recreate_coalesce_ms. The restart must be
// deferred inside the coalesce window (the session stays Ended; a later
// registry notification retries it, bounded by max_recreate_attempts).
TEST(CapturePipeline, SourceClosedRestartCoalescesBurst) {
  Fixture fx;
  fx.start();
  const std::string id = createWin(fx.reg, *fx.mgr, "0x1", 100);
  ASSERT_EQ(fx.share(id), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->stateOf(id) == core::CaptureSessionState::Running;
  }));
  fx.source.emit(frame(id, 1, 1));
  ASSERT_TRUE(waitFor([&] { return fx.mgr->metrics(id).frames_delivered >= 1; }));

  // First SourceClosed: the session is Ended + immediately recreated
  // (the FIRST recreation is never coalesced — last_recreate_ts starts
  // at 0, so the first error always restarts).
  fx.source.fail(id, core::CaptureError::SourceClosed);
  ASSERT_TRUE(waitFor([&] {
    return fx.mgr->stateOf(id) == core::CaptureSessionState::Running &&
           fx.source.startCount(id) >= 2;
  }, 10000));
  EXPECT_EQ(fx.source.startCount(id), 2);

  // Second SourceClosed IMMEDIATELY after the first recreation: the
  // restart is DEFERRED (inside the recreate_coalesce_ms window) — the
  // session stays Ended and NO new surface/encoder is started.
  fx.source.fail(id, core::CaptureError::SourceClosed);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(fx.source.startCount(id), 2);  // deferred — no new start
  EXPECT_EQ(fx.mgr->stateOf(id), core::CaptureSessionState::Ended);

  // A later registry notification retries the recreation (the Ended
  // path, bounded by max_recreate_attempts) — the deferral is not a
  // dead end.
  core::NativeWindowInfo i;
  i.hwnd = "0x1";
  i.has_title = true;
  i.title = "still here";
  fx.mgr->onRegistryNotifications(
      fx.reg.applyEvent(
          core::WindowEvent{core::WinEventKind::NameChange, std::move(i)}));
  EXPECT_EQ(fx.source.startCount(id), 3);  // the retry
}

// HI-BOX-WEDGE-ENCODER-FIX (#1): the teardown caller (in production the
// window scanner/hook thread) must NEVER block forever on a STUCK
// capture worker. Pre-fix unshareWindow ran an UNBOUNDED worker.join();
// a worker stuck inside a hard-stalled MFT call froze the caller for
// good (no further window events — the Dec-8 scanner wedge). Post-fix
// the join is TIME-BOUNDED (worker_join_timeout_ms) and the stuck
// session is LEAKED (bounded-leak model) instead of blocking.
TEST(CapturePipeline, StuckWorkerTeardownIsBoundedAndLeaks) {
  // Heap-allocate everything: if the teardown helper gets STUCK (the
  // pre-fix RED path), the stuck worker + helper threads keep
  // referencing these objects; leaking them (never destroying) keeps
  // the references valid until process exit. Post-fix (GREEN) the
  // teardown returns and we clean up normally.
  auto source = std::make_unique<FakeSource>();
  auto factory = std::make_unique<StuckEncoderFactory>("stuck-1");
  auto sink = std::make_unique<EncodedSink>();
  auto config = std::make_unique<core::CaptureManagerConfig>();
  config->worker_join_timeout_ms = 300;  // fast bound for the test
  auto mgr = std::make_unique<core::CaptureSessionManager>(
      *source, *factory, *sink, *config);

  core::WindowRecord rec;
  rec.window_id = "stuck-1";
  rec.hwnd = "0xSK";
  rec.pid = 4245;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  ASSERT_EQ(mgr->shareWindow(rec), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr->stateOf("stuck-1") == core::CaptureSessionState::Running;
  }));

  // Feed a frame: the worker pops it and enters encodeFrame — which
  // BLOCKS FOREVER (the hard-stalled MFT call — the stuck capture
  // thread of the #1 wedge).
  source->emit(frame("stuck-1", 1, 1000));
  ASSERT_TRUE(waitFor([&] { return factory->currentStuck()->inEncode(); }, 5000))
      << "the worker must be stuck inside encodeFrame";

  // Teardown from a helper thread — in production this is the window
  // scanner/hook thread (registry notification -> onRegistryNotification
  // -> unshareWindow). Pre-fix: unshareWindow blocks FOREVER on the
  // stuck worker's unbounded join (the scanner freeze). Post-fix: it
  // returns within worker_join_timeout_ms (the session is leaked).
  std::atomic<bool> done{false};
  std::thread teardown([&] {
    mgr->unshareWindow("stuck-1");
    done.store(true);
  });
  const bool finished = waitFor([&] { return done.load(); }, 5000);
  if (!finished) {
    // RED (pre-fix): the unbounded join froze the teardown caller. Fail
    // cleanly (do NOT hang the suite): detach the stuck helper + leak
    // everything (the stuck threads reference them).
    teardown.detach();
    source.release();
    factory.release();
    sink.release();
    config.release();
    mgr.release();
    FAIL() << "unshareWindow blocked on a stuck worker (unbounded join) — "
              "the scanner-hook-thread wedge (HI-BOX-WEDGE-ENCODER-FIX #1)";
  }
  teardown.join();

  // GREEN: the teardown returned within the bound.
  EXPECT_FALSE(mgr->isShared("stuck-1"));    // the session left the map
  EXPECT_EQ(mgr->leakedSessionCount(), 1u);  // bounded-leak accounting
  EXPECT_TRUE(sink->hasError("stuck-1", "worker_join_timeout_leaked"));

  // The manager is still functional: a healthy window can still be
  // shared + delivered (the leak is bounded and isolated).
  core::WindowRecord rec2;
  rec2.window_id = "healthy-1";
  rec2.hwnd = "0xHL";
  rec2.pid = 4246;
  rec2.width_px = 320;
  rec2.height_px = 240;
  rec2.dpi_scale_percent = 100;
  rec2.minimized = false;
  rec2.visible = true;
  rec2.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec2.app_session_id = "sess";
  ASSERT_EQ(mgr->shareWindow(rec2), core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr->stateOf("healthy-1") == core::CaptureSessionState::Running;
  }));
  source->emit(frame("healthy-1", 1, 1000));
  ASSERT_TRUE(waitFor([&] { return sink->countFor("healthy-1") >= 1; }))
      << "the manager must stay functional after a bounded leak";

  // Cleanup: release the healthy session. The stuck session stays
  // leaked (bounded-leak model); the manager destructor does not touch
  // it (it is not in the map).
  EXPECT_EQ(mgr->unshareWindow("healthy-1"), core::CaptureError::None);
  mgr.reset();
}


// ===================================================================
// HI-BOX-CLOSE-FREEZE-PHASE2: window-destroy teardown must NEVER
// execute on the dispatch (window-source hook) thread. The 2026-12-10
// decisive live E2E proved the phase-1 bounded joins were never
// reached: after ONE clean close_app the scanner dead-stopped (zero
// window events ever again; a second launch was never announced) and
// the stream stayed byte-frozen — the destroy path blocked UPSTREAM
// of the join site (a lock acquisition or an OS-internal adapter/COM
// step inside the inline teardown). These tests encode the invariant:
// the dispatch entry points (requestUnshare / onRegistryNotification
// Remove) return IMMEDIATELY even when the adapter teardown wedges
// forever; the deferred teardown thread executes the full unshare.
// ===================================================================

// Models a WGC adapter whose stopSurface wedges inside an OS-internal
// COM call on a destroyed-window session (the close-phase freeze
// class): the call is entered and NEVER returns. Like StuckEncoder it
// never wakes — in the wedge tests the manager + source + the wedged
// teardown thread are LEAKED (never destroyed): destroying the manager
// would join the wedged teardown thread forever (bounded-leak model —
// the same class as the wedged OS call itself).
class WedgingStopSource : public core::ICaptureSurfaceSource {
 public:
  explicit WedgingStopSource(std::string wedged_id)
      : wedged_id_(std::move(wedged_id)) {}

  core::CaptureError startSurface(const core::CaptureSurfaceRequest& req,
                                  core::IFrameConsumer& consumer) override {
    std::lock_guard<std::mutex> lk(mu_);
    running_[req.window_id] = true;
    consumers_[req.window_id] = &consumer;
    return core::CaptureError::None;
  }
  core::CaptureError stopSurface(const std::string& window_id) override {
    if (window_id == wedged_id_) {
      entered_.store(true);
      for (;;)  // block forever — the wedged OS-internal COM call
        std::this_thread::sleep_for(std::chrono::hours(1));
    }
    std::lock_guard<std::mutex> lk(mu_);
    running_[window_id] = false;
    return core::CaptureError::None;
  }
  bool isRunning(const std::string& window_id) const override {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = running_.find(window_id);
    return it != running_.end() && it->second;
  }
  // The deferred teardown reached the wedged stopSurface (the teardown
  // was executed, not silently dropped).
  bool entered() const { return entered_.load(); }

 private:
  std::string wedged_id_;
  std::atomic<bool> entered_{false};
  mutable std::mutex mu_;
  std::map<std::string, bool> running_;
  std::map<std::string, core::IFrameConsumer*> consumers_;
};

namespace {
core::WindowRecord makeRec(const std::string& id, const std::string& hwnd,
                           uint32_t pid) {
  core::WindowRecord rec;
  rec.window_id = id;
  rec.hwnd = hwnd;
  rec.pid = pid;
  rec.width_px = 640;
  rec.height_px = 480;
  rec.dpi_scale_percent = 100;
  rec.minimized = false;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;
  rec.app_session_id = "sess";
  return rec;
}
}  // namespace

// requestUnshare (the dispatch-thread entry point) must return
// IMMEDIATELY even when the adapter teardown wedges forever — the
// queued teardown runs on the dedicated thread and reaches stopSurface
// (proven by the entered flag). Pre-fix (inline teardown) the caller
// blocks forever on the wedged stopSurface: this test TIMES OUT pre-fix
// (RED) and passes post-fix (GREEN).
TEST(CapturePipeline, RequestUnshareNeverBlocksDispatchThreadOnWedgedAdapter) {
  // Everything is heap-allocated and LEAKED (never destroyed): the
  // wedged teardown thread references the source + session forever;
  // destroying the manager would join it (hang). Bounded-leak model.
  auto source = std::make_unique<WedgingStopSource>("wedged-1");
  auto factory = std::make_unique<FakeEncoderFactory>();
  auto sink = std::make_unique<EncodedSink>();
  auto config = std::make_unique<core::CaptureManagerConfig>();
  auto mgr = std::make_unique<core::CaptureSessionManager>(
      *source, *factory, *sink, *config);

  ASSERT_EQ(mgr->shareWindow(makeRec("wedged-1", "0xW1", 4301)),
            core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr->stateOf("wedged-1") == core::CaptureSessionState::Running;
  }));

  // The dispatch-thread call under test (in production: the window-
  // source hook thread). It must return while the adapter is wedged.
  std::atomic<bool> done{false};
  std::thread dispatch([&] {
    mgr->requestUnshare("wedged-1");
    done.store(true);
  });
  const bool finished = waitFor([&] { return done.load(); }, 3000);
  if (!finished) {
    // RED (pre-fix): the teardown ran INLINE on the caller — the
    // wedged stopSurface froze the dispatch thread (the scanner
    // dead-stop class). Fail cleanly: detach + leak everything.
    dispatch.detach();
    source.release();
    factory.release();
    sink.release();
    config.release();
    mgr.release();
    FAIL() << "requestUnshare blocked on a wedged adapter teardown — the "
              "dispatch-thread dead-stop (HI-BOX-CLOSE-FREEZE-PHASE2)";
  }
  dispatch.join();

  // GREEN: the deferred teardown EXECUTED (reached the wedged
  // stopSurface) instead of being dropped.
  ASSERT_TRUE(waitFor([&] { return source->entered(); }, 3000))
      << "the deferred teardown must run on its own thread (reaching "
         "stopSurface) — the queue must not drop the teardown";

  // Leak ALWAYS (both paths): the wedged teardown thread + session +
  // manager stay alive until process exit (bounded-leak model). NO
  // destruction — the manager destructor would join the wedged
  // teardown thread forever (the wedge is permanent by design).
  source.release();
  factory.release();
  sink.release();
  config.release();
  mgr.release();
}

// The PRODUCTION dispatch entry point — onRegistryNotification(Remove)
// (registry destroy news -> the window-source hook thread) — must
// return immediately even with a wedged adapter; the teardown is
// deferred to the manager's dedicated thread. Pre-fix the Remove
// branch ran unshareWindow INLINE (the exact production path of the
// 2026-12-10 dead-stop): RED pre-fix, GREEN post-fix.
TEST(CapturePipeline, RemoveNotificationDefersTeardownOffDispatchThread) {
  auto source = std::make_unique<WedgingStopSource>("wedged-2");
  auto factory = std::make_unique<FakeEncoderFactory>();
  auto sink = std::make_unique<EncodedSink>();
  auto config = std::make_unique<core::CaptureManagerConfig>();
  auto mgr = std::make_unique<core::CaptureSessionManager>(
      *source, *factory, *sink, *config);

  ASSERT_EQ(mgr->shareWindow(makeRec("wedged-2", "0xW2", 4302)),
            core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr->stateOf("wedged-2") == core::CaptureSessionState::Running;
  }));

  core::RegistryNotification n;
  n.kind = core::RegistryNotificationKind::Remove;
  n.window_id = "wedged-2";
  n.remove_reason = "window_destroyed";

  std::atomic<bool> done{false};
  std::thread dispatch([&] {
    mgr->onRegistryNotification(n);
    done.store(true);
  });
  const bool finished = waitFor([&] { return done.load(); }, 3000);
  if (!finished) {
    dispatch.detach();
    source.release();
    factory.release();
    sink.release();
    config.release();
    mgr.release();
    FAIL() << "onRegistryNotification(Remove) blocked on a wedged adapter "
              "teardown — the dispatch-thread dead-stop "
              "(HI-BOX-CLOSE-FREEZE-PHASE2)";
  }
  dispatch.join();

  ASSERT_TRUE(waitFor([&] { return source->entered(); }, 3000))
      << "the deferred teardown must run on its own thread";

  // Leak ALWAYS (both paths — see the previous test): no destruction;
  // the manager destructor would join the wedged teardown thread.
  source.release();
  factory.release();
  sink.release();
  config.release();
  mgr.release();
}

// Semantics preservation: with a HEALTHY adapter the deferred path
// still executes the FULL teardown — the adapter stopSurface runs, the
// session leaves the map (isShared false / streams accounting), and
// the window_release hook fires. The Remove call itself returns.
TEST(CapturePipeline, DeferredUnshareExecutesFullTeardown) {
  FakeSource source;
  FakeEncoderFactory factory;
  EncodedSink sink;
  core::CaptureSessionManager mgr(source, factory, sink);

  ASSERT_EQ(mgr.shareWindow(makeRec("defer-1", "0xD1", 4303)),
            core::CaptureError::None);
  ASSERT_TRUE(waitFor([&] {
    return mgr.stateOf("defer-1") == core::CaptureSessionState::Running;
  }));

  core::RegistryNotification n;
  n.kind = core::RegistryNotificationKind::Remove;
  n.window_id = "defer-1";
  n.remove_reason = "window_destroyed";
  std::atomic<bool> done{false};
  std::thread dispatch([&] {
    mgr.onRegistryNotification(n);
    done.store(true);
  });
  ASSERT_TRUE(waitFor([&] { return done.load(); }, 3000))
      << "the Remove notification must be applied (queued) promptly";
  dispatch.join();

  // The deferred teardown completes the FULL unshare (bounded wait —
  // the teardown thread runs it asynchronously).
  ASSERT_TRUE(waitFor([&] { return source.stopCount("defer-1") >= 1; }, 5000))
      << "the deferred teardown must call the adapter stopSurface";
  ASSERT_TRUE(waitFor([&] { return !mgr.isShared("defer-1"); }, 5000))
      << "the deferred teardown must release the session (streams -> 0)";
  // Erased from the map (stateOf reports Inactive for unknown ids) —
  // the session is no longer Running.
  EXPECT_NE(mgr.stateOf("defer-1"), core::CaptureSessionState::Running);
  // The manager destructor joins the (now idle) teardown thread.
}
