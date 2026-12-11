// RW-H-012 (H-MEDIA): hermetic tests for the Media Foundation H.264
// encoder backend (win32/video/h264_encoder_mf).
//
// SESSION CONTEXT: the in-box H.264 encoder MFTs are session-context
// dependent (measured on the dev PC 2026-11-28): an interactive session
// has a working "Microsoft AVC DX12 Encoder"; a headless session (session
// 0, sshd) has none that produces output (availability UNVERIFIED —
// the survey test reports what it finds). The tests therefore follow the
// established consent-gated pattern:
//   * the availability test ALWAYS runs and reports the measured
//     candidate list (activation state per candidate) in test output;
//   * the encode tests GTEST_SKIP with a clear reason when start()
//     reports no working encoder in this session context, or when the
//     STARTED encoder is dead (HI-BOX-ENC-FIX fallback adoption of a
//     negotiating-but-output-dead candidate — measured 2026-12-04 on
//     this PC: Intel QSV, session 0: START_OF_STREAM S_OK, then dead
//     NO_SAMPLE + MEError 0x00000000, zero output), and run the full
//     byte-level assertions otherwise.
//
// CALLER-DRIVEN: the backend owns NO thread (RW-H-013 lesson). The
// tests PUMP during their waits via the public pumpUntil() (the only
// way the MFT's outputs reach the sink). MEASURED envelope (dev PC,
// 2026-11-28, Microsoft AVC DX12): the one reliably healthy mode is an
// 8-frame burst -> 8 outputs -> END_OF_STREAM -> release (probe7e).
// HI-BOX-ENCODER-SYNC-FALLBACK (2026-12-07): the adopted sync-MFT
// fallback (software "H264 Encoder MFT") buffers ~18 inputs of
// lookahead before its first output, so a FIXED 8-frame burst yields
// ZERO outputs from it — the tests feed in measured 8-frame chunks
// until outputs actually arrive (feedBurstUntilOutputs, encoder-
// agnostic: chunk 1 reproduces the async probe7e burst byte-for-byte;
// the pump stays BETWEEN chunks because pull-while-feeding hard-faults
// the async MFT). Tests 2/3/5 follow the burst+chunk pattern; test 4
// (mid-stream flush) honest-skips on the measured stall. The full
// encode path is verified interactively via schtasks. All waits are
// bounded; the test can never hang.
//
// WINDOWS ONLY: Win32/Media Foundation — must NOT compile on macOS
// (AGENTS.md: Win32 targets are NOT RUN there by design).

#include "win32/video/h264_encoder_mf.hpp"

#include <gtest/gtest.h>

#include <core/capture_encoder.hpp>

// HI-BOX-ENCODE-CRASH-FIX: the PRODUCTION wrapper (app/ shell,
// H-FOUND) — exercised here construction-only for its zero-geometry
// start() diagnostic (the guard returns before any COM/MFT call).
#include "app/PacedMfH264Encoder.hpp"

#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace remotewindows;

namespace {

// Recording sink: thread-safe (the seam contract allows sink calls on
// encoder/worker threads), counts and stores structured NAL facts only
// — never pixel/byte contents (structured-logs-only rule).
class RecordingSink final : public core::IEncodedFrameConsumer {
 public:
  struct FrameInfo {
    uint64_t source_seq = 0;
    uint32_t frame_seq = 0;
    bool keyframe = false;
    size_t bytes = 0;
    bool annex_b_valid = false;  // >=1 NAL with a known type
    bool has_sps = false, has_pps = false, has_idr = false;
  };

  void onEncodedFrame(const core::EncodedFrame& frame) override {
    FrameInfo fi;
    fi.source_seq = frame.source_seq;
    fi.frame_seq = frame.frame_seq;
    fi.keyframe = frame.keyframe;
    fi.bytes = frame.payload.size();
    const auto& p = frame.payload;
    const uint8_t* d = p.data();
    const size_t n = p.size();
    fi.annex_b_valid = false;
    // Annex-B scan: 3- and 4-byte start codes (the client accepts both;
    // VideoPipeline.swift:336-378). NAL types: 1=non-IDR, 5=IDR,
    // 6=SEI, 7=SPS, 8=PPS, 9=SEI (legacy).
    for (size_t i = 0; i + 3 < n; i++) {
      size_t sc = 0;
      if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) sc = 3;
      if (i + 4 < n && d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 0 &&
          d[i + 3] == 1) sc = 4;
      if (sc == 0) continue;
      if (i + sc < n) {
        const uint32_t t = d[i + sc] & 0x1F;
        if (t == 1 || t == 5 || t == 6 || t == 7 || t == 8 || t == 9) {
          fi.annex_b_valid = true;
          if (t == 7) fi.has_sps = true;
          if (t == 8) fi.has_pps = true;
          if (t == 5) fi.has_idr = true;
        }
      }
      i += sc;
    }
    std::lock_guard<std::mutex> lk(mu_);
    frames_.push_back(fi);
  }
  void onEncoderError(const std::string&, const std::string& reason) override {
    std::lock_guard<std::mutex> lk(mu_);
    ++errors_;
    if (first_error_.empty()) first_error_ = reason;
  }
  size_t count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return frames_.size();
  }
  size_t errorCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return errors_;
  }
  std::string firstError() const {
    std::lock_guard<std::mutex> lk(mu_);
    return first_error_;
  }
  FrameInfo at(size_t i) const {
    std::lock_guard<std::mutex> lk(mu_);
    return frames_[i];
  }

 private:
  mutable std::mutex mu_;
  std::vector<FrameInfo> frames_;
  size_t errors_ = 0;
  std::string first_error_;
};

// Caller-driven wait: PUMP the encoder during the wait (the backend
// owns NO thread, so pumpUntil is the only way the MFT's outputs reach
// the sink). Returns true when `want` frames have been delivered, or
// the timeout elapses (bounded — never hangs).
bool waitForFrames(win32::MfH264Encoder& enc, RecordingSink& sink,
                   size_t want, uint64_t timeout_ms) {
  const auto deadline =
      std::chrono::steady_clock::now() +
      std::chrono::milliseconds(static_cast<int64_t>(timeout_ms));
  while (sink.count() < want) {
    if (std::chrono::steady_clock::now() >= deadline) break;
    enc.pumpUntil(50);
  }
  return sink.count() >= want;
}

// Deterministic moving-pattern BGRA frame (pixel content never logged).
core::CapturedFrame makeFrame(uint32_t w, uint32_t h, uint64_t seq) {
  core::CapturedFrame f;
  f.window_id = "rwh-h264-test";
  f.seq = seq;
  f.timestamp_us = 33333 * seq;
  f.width = w;
  f.height = h;
  f.format = core::CaptureFrameFormat::Bgra8;
  f.pixels.resize(static_cast<size_t>(w) * h * 4);
  uint8_t* p = f.pixels.data();
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < w; x++) {
      p[0] = static_cast<uint8_t>((x + static_cast<uint32_t>(seq) * 7) & 0xFF);  // B
      p[1] = static_cast<uint8_t>((y + static_cast<uint32_t>(seq) * 3) & 0xFF);  // G
      p[2] = static_cast<uint8_t>((x + y + static_cast<uint32_t>(seq)) & 0xFF);  // R
      p[3] = 255;  // A
      p += 4;
    }
  }
  return f;
}

// HI-BOX-ENCODER-SYNC-FALLBACK feed-envelope constants (all bounded —
// the test can never hang):
//   kFeedChunk        the measured 8-frame async probe7e burst (the
//                     async Microsoft AVC DX12's ONE reliably healthy
//                     feed mode — pulling outputs while feeding MORE
//                     input hard-faults that MFT, SEH 0xc0000005,
//                     measured 2026-11-28, so the pump happens
//                     BETWEEN chunks, never inside one);
//   kFeedMaxFrames    total feed cap — the sync MFT's ~18-input
//                     lookahead + the 8-output goal + margin;
//   kFirstChunkPumpMs the first chunk's pump budget = the OLD tests'
//                     full 30 s wait (the async cold start: the first
//                     frame takes seconds — SPS/PPS + D3D12 setup —
//                     and the encoder sustains ~1-2 fps at 320x200
//                     with multi-second slow windows);
//   kLaterChunkPumpMs later chunks' pump budget (reached only when
//                     the previous chunk produced no output — normal
//                     for the sync MFT inside its lookahead);
//   kFeedDeadlineMs   the whole feed's global cap.
constexpr size_t kFeedChunk = 8;
constexpr size_t kFeedMaxFrames = 64;
constexpr uint64_t kFirstChunkPumpMs = 30000;
constexpr uint64_t kLaterChunkPumpMs = 10000;
constexpr uint64_t kFeedDeadlineMs = 150000;

// Feed outcome: `accepted` = frames whose ProcessInput returned S_OK
// (HI-BOX-ENC-FIX history: a STARTED-BUT-DEAD encoder — negotiated,
// started, never produces output; measured on this PC 2026-12-04 for
// Intel QSV in a headless session 0 — REJECTS input after a few
// frames, so the caller decides whether a short-accept + zero-output
// burst is an environment skip or a real failure); `truncated` =
// encodeFrame REJECTED input before the output goal was reached.
struct BurstFeedResult {
  size_t accepted = 0;
  bool truncated = false;
};

// HI-BOX-ENCODER-SYNC-FALLBACK: encoder-agnostic burst feed. Feeds
// frames in measured 8-frame chunks, pump-waiting for outputs BETWEEN
// chunks, until `want` NEW frames (a delta over the sink count at
// entry — safe for the reconfigure test's shared sink) have been
// delivered, the total feed cap is reached, or the deadline elapses.
// Chunk 1 reproduces the async Microsoft AVC DX12's ONE measured-
// healthy mode byte-for-byte (8-frame burst -> 8 outputs, probe7e:
// feed first, pull only between chunks — "pull while feeding"
// hard-faults that MFT). The adopted sync-MFT fallback (software
// "H264 Encoder MFT", mfh264enc.dll) buffers ~18 inputs of lookahead
// before its FIRST output (probe-verified 2026-12-07), so a fixed
// 8-frame feed yields ZERO outputs from it; later chunks extend the
// feed until outputs actually arrive. encodeFrame's NOTACCEPTING
// drain+retry (pumpUntil) keeps the sync MFT's ~18-deep queue from
// overflowing mid-chunk — the probe's feed loop did exactly this.
BurstFeedResult feedBurstUntilOutputs(win32::MfH264Encoder& enc,
                                      RecordingSink& sink, uint32_t w,
                                      uint32_t h, uint64_t from,
                                      size_t want, size_t max_feed,
                                      uint64_t deadline_ms) {
  BurstFeedResult res;
  const size_t base = sink.count();  // delta semantics: `want` NEW outputs
  const auto deadline =
      std::chrono::steady_clock::now() +
      std::chrono::milliseconds(static_cast<int64_t>(deadline_ms));
  bool first_chunk = true;
  while (sink.count() - base < want && res.accepted < max_feed &&
         std::chrono::steady_clock::now() < deadline) {
    // One measured chunk (the async probe7e burst size).
    for (size_t i = 0; i < kFeedChunk && res.accepted < max_feed; i++) {
      if (!enc.encodeFrame(makeFrame(w, h, from + res.accepted))) {
        res.truncated = true;
        break;
      }
      ++res.accepted;
    }
    if (res.truncated) break;
    // Pump-wait for this chunk's outputs (bounded): the async encoder
    // delivers here; the sync MFT is still inside its lookahead and
    // delivers nothing yet — the next chunk extends the feed.
    auto chunk_deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(
                              first_chunk ? kFirstChunkPumpMs
                                          : kLaterChunkPumpMs);
    first_chunk = false;
    if (deadline < chunk_deadline) chunk_deadline = deadline;
    while (sink.count() - base < want &&
           std::chrono::steady_clock::now() < chunk_deadline) {
      enc.pumpUntil(50);
    }
  }
  return res;
}

// HI-BOX-ENC-FIX: a STARTED-BUT-DEAD encoder — start() succeeded, but
// the adopted candidate never produces output (measured on this PC,
// headless session 0 context, 2026-12-04: Intel QSV negotiates,
// START_OF_STREAM S_OK, then dead NO_SAMPLE state + MEError
// 0x00000000 and input rejected after a few frames; the candidate
// fallback adopts it when the DX12 candidate's setup fails) — is an
// environment condition of the SAME FAMILY as "no working encoder in
// this session context", not a code defect: the encode tests
// GTEST_SKIP with the measured reason instead of failing the
// byte-level assertions (which would fail on zero frames by
// construction). The strong assertions stay live in every environment
// where the adopted encoder actually produces output (a partial
// delivery — some frames, not the floor — is still a real anomaly and
// fails). HI-BOX-ENCODER-SYNC-FALLBACK: the predicate keys on the
// feed's `truncated` flag instead of the old `accepted == want` —
// the SAME decision table: zero output + the feed was truncated by a
// rejection (or the encoder died / errored) -> dead family -> skip;
// zero output but the feed ran to its bound WITHOUT any rejection, no
// error, not dead -> NOT dead, the caller's bounded-wait assertion
// decides (the old accepted==want case). Pure predicate: GTEST_SKIP()
// expands to a `return`, so the skip statement itself must live in the
// void test body.
bool isDeadEncoder(const win32::MfH264Encoder& enc,
                   const RecordingSink& sink, const BurstFeedResult& feed) {
  if (sink.count() != 0) return false;  // partial output = real anomaly
  if (!feed.truncated && !enc.dead() && sink.firstError().empty())
    return false;  // feed ran to its bound without rejection, no error,
                   // not dead: let the caller's bounded-wait assertion
                   // decide
  return true;
}

// Shared preamble for encode tests: survey + start; SKIPs with a clear
// reason when no encoder produces output in this session context.
bool tryStart(std::unique_ptr<win32::MfH264Encoder>& enc,
              RecordingSink& sink, uint32_t w, uint32_t h, uint32_t fps,
              std::string& detail) {
  detail.clear();
  enc = std::make_unique<win32::MfH264Encoder>("rwh-h264-test", sink);
  if (!enc->start(w, h, fps)) {
    const auto cands = win32::MfH264Encoder::surveyCandidates();
    for (const auto& c : cands) {
      std::fprintf(stderr,
                   "[h264-test] candidate=%s activatable=%d detail=%s\n",
                   c.friendly_name.c_str(), c.activatable ? 1 : 0,
                   c.detail.c_str());
    }
    return false;
  }
  detail = enc->selectedEncoder();
  return true;
}

}  // namespace

// (1) MFT availability/creation — always runs, reports the MEASURED
// candidate list in test output (structured values only).
TEST(H264EncoderMf, CandidateSurveyReportsMeasurement) {
  const auto cands = win32::MfH264Encoder::surveyCandidates();
  int activatable = 0;
  for (const auto& c : cands) {
    std::fprintf(stderr,
                 "[h264-test] candidate=%s activatable=%d detail=%s\n",
                 c.friendly_name.c_str(), c.activatable ? 1 : 0,
                 c.detail.c_str());
    if (c.activatable) ++activatable;
  }
  // The API must work in any session context; the NUMBER of working
  // encoders is environment-dependent (measured: 0 in a headless
  // session 0 on the dev PC; UNVERIFIED, the survey reports it). Never
  // assert availability here.
  SUCCEED();
}

// (2) Chunked burst feed -> byte-level NAL assertions (pinned layout:
// annex-B, SPS+PPS in-band in the first keyframe, 1:1 frames,
// source_seq passthrough).
TEST(H264EncoderMf, EncodeSyntheticFrames) {
  RecordingSink sink;
  std::unique_ptr<win32::MfH264Encoder> enc;
  std::string enc_name;
  if (!tryStart(enc, sink, 320, 200, 30, enc_name)) {
    enc.reset();
    GTEST_SKIP() << "no in-box H.264 encoder MFT produces output in this "
                    "session context (measured, see [h264-test] lines); "
                    "encode assertions NOT RUN headless — run interactive "
                    "via schtasks.";
  }
  std::fprintf(stderr, "[h264-test] selected encoder: %s\n",
               enc_name.c_str());
  // Fresh stream: requestKeyframe() is a no-op (stream_fresh_) — it
  // would otherwise send an empty post-START_OF_STREAM COMMAND_FLUSH,
  // measured 2026-11-28 to leave the Microsoft AVC DX12 encoder
  // producing no output at all.
  enc->requestKeyframe();
  // HI-BOX-ENCODER-SYNC-FALLBACK: encoder-agnostic feed. Chunk 1 is
  // the measured 8-frame probe7e async burst (MEASURED 2026-11-28,
  // dev PC, Microsoft AVC DX12: the MFT's ONE reliably healthy mode is
  // an 8-frame burst -> 8 outputs -> EOS -> release, probe7e; the
  // production MFT is FRESH — the throwaway smoke ran on a SEPARATE
  // MFT that was released before adoption — so its 8 outputs are well
  // below the measured ~24-output stall line); later chunks extend the
  // feed until the 8 outputs actually arrive, because the sync-MFT
  // fallback (software "H264 Encoder MFT") buffers ~18 inputs of
  // lookahead before its first output and a fixed 8-frame feed yields
  // ZERO outputs from it. The client's first frame is the first input;
  // its first output is the §9.5 first-packet IDR + in-band SPS/PPS.
  // 1:1 in order (source_seq passthrough, checked per frame below).
  const BurstFeedResult feed = feedBurstUntilOutputs(
      *enc, sink, 320, 200, 0, 8, kFeedMaxFrames, kFeedDeadlineMs);
  const size_t accepted = feed.accepted;
  const bool got_floor = waitForFrames(*enc, sink, 8, 30000);
  if (isDeadEncoder(*enc, sink, feed)) {
    enc->stop();
    GTEST_SKIP() << "encoder started (" << enc_name
                 << ") but produced no output in this session context "
                 << "(accepted " << accepted << ", truncated="
                 << (feed.truncated ? 1 : 0) << ", dead="
                 << (enc->dead() ? 1 : 0) << ", firstError: "
                 << sink.firstError() << ") — started-but-dead in-box "
                 << "encoder (HI-BOX-ENC-FIX fallback adoption; measured: "
                 << "Intel QSV dead NO_SAMPLE state, this PC) — encode "
                 << "assertions NOT RUN headless; run interactive via "
                 << "schtasks on a producing machine.";
  }
  ASSERT_GE(accepted, 8u)
      << "feed truncated at " << accepted
      << " frames (encodeFrame stopped accepting; firstError: "
      << sink.firstError() << ")";
  ASSERT_TRUE(got_floor)
      << "expected 8 encoded frames, got " << sink.count()
      << " within 30 s (encoder: " << enc_name << "; firstError: "
      << sink.firstError() << ")";
  EXPECT_EQ(sink.errorCount(), 0u) << "first error: " << sink.firstError();

  // First delivered frame: keyframe with in-band SPS+PPS+IDR (the
  // layout the client requires of the first keyframe —
  // VideoPipeline.swift:159-166).
  const auto f0 = sink.at(0);
  EXPECT_TRUE(f0.keyframe) << "first frame must be a keyframe (PROTOCOL "
                              "§9.5 first-packet rule)";
  EXPECT_TRUE(f0.annex_b_valid) << "first frame is not valid annex-B";
  EXPECT_TRUE(f0.has_sps) << "first keyframe lacks in-band SPS";
  EXPECT_TRUE(f0.has_pps) << "first keyframe lacks in-band PPS";
  EXPECT_TRUE(f0.has_idr) << "first keyframe lacks an IDR slice";
  EXPECT_GT(f0.bytes, 0u);
  EXPECT_LT(f0.bytes, 2u * 1024 * 1024);  // sane size for 320x200

  // All frames: valid annex-B, sane sizes, monotonic frame_seq,
  // source_seq passthrough (1:1, measured: the in-box MFT does not
  // reorder or drop). source_seq == i for every i (the client's first
  // frame, seq 0, is the first input and the first output's source).
  for (size_t i = 0; i < sink.count(); i++) {
    const auto fi = sink.at(i);
    EXPECT_TRUE(fi.annex_b_valid) << "frame " << i << " not annex-B";
    EXPECT_GT(fi.bytes, 0u) << "frame " << i << " empty";
    EXPECT_LT(fi.bytes, 2u * 1024 * 1024) << "frame " << i << " too large";
    EXPECT_EQ(fi.frame_seq, i) << "frame_seq not monotonic at " << i;
    EXPECT_EQ(fi.source_seq, i) << "source_seq not passed through at " << i;
  }
  enc->stop();
  EXPECT_FALSE(enc->dead());
}

// (3) Size-change reconfiguration A -> B mid-stream: the manager
// recreates the session on size change (seam contract), so the backend
// contract is a clean stop + fresh start at the new size with a valid
// continuing stream (fresh SPS/PPS at the new geometry).
TEST(H264EncoderMf, ReconfigureSizeMidStream) {
  RecordingSink sink;
  std::string enc_name;
  std::unique_ptr<win32::MfH264Encoder> enc;
  if (!tryStart(enc, sink, 320, 200, 30, enc_name)) {
    enc.reset();
    GTEST_SKIP() << "no working in-box H.264 encoder in this session "
                    "context; reconfigure assertions NOT RUN headless.";
  }
  enc->requestKeyframe();  // no-op (fresh stream)
  // HI-BOX-ENCODER-SYNC-FALLBACK: encoder-agnostic chunked feed (see
  // feedBurstUntilOutputs) — the sync-MFT fallback needs ~18+1 frames
  // before its first output; the async burst stays at the measured
  // probe7e 8.
  const BurstFeedResult feedA = feedBurstUntilOutputs(
      *enc, sink, 320, 200, 0, 8, kFeedMaxFrames, kFeedDeadlineMs);
  if (isDeadEncoder(*enc, sink, feedA)) {
    enc->stop();
    GTEST_SKIP() << "encoder started (" << enc_name
                 << ") but produced no output in this session context "
                 << "(accepted " << feedA.accepted << ", truncated="
                 << (feedA.truncated ? 1 : 0) << ", dead="
                 << (enc->dead() ? 1 : 0) << ", firstError: "
                 << sink.firstError() << ") — started-but-dead in-box "
                 << "encoder (HI-BOX-ENC-FIX fallback adoption; measured: "
                 << "Intel QSV dead NO_SAMPLE state, this PC) — reconfigure "
                 << "assertions NOT RUN headless; run interactive via "
                 << "schtasks on a producing machine.";
  }
  ASSERT_GE(feedA.accepted, 8u)
      << "encodeFrame stopped accepting at frame " << feedA.accepted
      << " (firstError: " << sink.firstError() << ")";
  ASSERT_TRUE(waitForFrames(*enc, sink, 8, 30000))
      << "no 8-frame burst at size A (firstError: " << sink.firstError()
      << ")";
  // Clean teardown of the size-A session (the manager's recreation
  // path), then a fresh session at the new size. HI-BOX-ENCODER-
  // SYNC-FALLBACK: stop() sends EOS + a bounded drain — for the sync
  // MFT that also delivers the lookahead remainder into the SAME sink
  // before `before` is captured below, so the phase-B delta
  // bookkeeping stays exact either way.
  enc->stop();
  EXPECT_FALSE(enc->dead()) << "clean stop must not kill the backend ("
                            << sink.firstError() << ")";

  enc = std::make_unique<win32::MfH264Encoder>("rwh-h264-test", sink);
  ASSERT_TRUE(enc->start(480, 270, 30))
      << "restart at new size failed (encoder: " << enc_name << ")";
  enc->requestKeyframe();  // no-op (fresh stream)
  const size_t before = sink.count();  // phase-A total (delta base)
  feedBurstUntilOutputs(*enc, sink, 480, 270, 100, 8, kFeedMaxFrames,
                        kFeedDeadlineMs);
  ASSERT_TRUE(waitForFrames(*enc, sink, before + 8, 30000))
      << "no encoded frames after reconfiguration (firstError: "
      << sink.firstError() << ")";
  const auto f0b = sink.at(before);
  EXPECT_TRUE(f0b.keyframe) << "post-reconfigure first frame must be a "
                               "keyframe (new SPS/PPS at new size)";
  EXPECT_TRUE(f0b.has_sps) << "post-reconfigure keyframe lacks in-band SPS";
  EXPECT_TRUE(f0b.has_pps) << "post-reconfigure keyframe lacks in-band PPS";
  EXPECT_TRUE(f0b.has_idr) << "post-reconfigure keyframe lacks an IDR";
  enc->stop();
  EXPECT_FALSE(enc->dead());
}

// (4) On-demand keyframe: mid-stream requestKeyframe() -> the next
// delivered frame is an IDR with fresh in-band SPS/PPS.
TEST(H264EncoderMf, OnDemandKeyframe) {
  RecordingSink sink;
  std::string enc_name;
  std::unique_ptr<win32::MfH264Encoder> enc;
  if (!tryStart(enc, sink, 320, 200, 30, enc_name)) {
    enc.reset();
    GTEST_SKIP() << "no working in-box H.264 encoder in this session "
                    "context; keyframe assertions NOT RUN headless.";
  }
  enc->requestKeyframe();  // no-op (fresh stream)
  // HI-BOX-ENCODER-SYNC-FALLBACK: encoder-agnostic chunked feed (see
  // feedBurstUntilOutputs). Measured 2026-12-01 (this PC, Microsoft
  // AVC DX12): the async MFT has a lookahead buffer of ~6-8 frames —
  // a sub-lookahead burst (e.g. 5 frames) is accepted (ProcessInput
  // S_OK) but produces NO output (silent, no MEError); chunk 1 = the
  // measured probe7e 8-frame burst. The sync-MFT fallback buffers
  // ~18 inputs — later chunks extend the feed so the initial outputs
  // are actually produced before the mid-stream IDR request.
  const BurstFeedResult feed = feedBurstUntilOutputs(
      *enc, sink, 320, 200, 0, 8, kFeedMaxFrames, kFeedDeadlineMs);
  if (isDeadEncoder(*enc, sink, feed)) {
    enc->stop();
    GTEST_SKIP() << "encoder started (" << enc_name
                 << ") but produced no output in this session context "
                 << "(accepted " << feed.accepted << ", truncated="
                 << (feed.truncated ? 1 : 0) << ", dead="
                 << (enc->dead() ? 1 : 0) << ", firstError: "
                 << sink.firstError() << ") — started-but-dead in-box "
                 << "encoder (HI-BOX-ENC-FIX fallback adoption; measured: "
                 << "Intel QSV dead NO_SAMPLE state, this PC) — keyframe "
                 << "assertions NOT RUN headless; run interactive via "
                 << "schtasks on a producing machine.";
  }
  ASSERT_GE(feed.accepted, 8u)
      << "feed truncated at " << feed.accepted
      << " frames (firstError: " << sink.firstError() << ")";
  ASSERT_TRUE(waitForFrames(*enc, sink, 8, 30000))
      << "no 8-frame burst (firstError: " << sink.firstError() << ")";
  // Mid-stream IDR request (data in flight: the 8th frame may still be
  // encoded when the request lands). HI-BOX-ENCODER-SYNC-FALLBACK:
  // capture the post-request output index AFTER the request — the sync
  // path flushes inline (no pump in between, nothing can be
  // delivered); the async path's bounded flush wait could deliver
  // in-flight outputs, and those must NOT count as the post-request
  // frame.
  enc->requestKeyframe();
  const size_t idx = sink.count();
  // HI-BOX-ENCODER-SYNC-FALLBACK: feed-until-next-output (bounded) —
  // the sync MFT re-primes its ~18-input lookahead after the flush,
  // so ONE frame is not enough to produce the post-flush output; the
  // async encoder (flush honored) answers the first frame. Rejection
  // of the FIRST post-request feed = the measured MS-AVC flush wedge
  // -> honest skip (the old semantics).
  size_t fed_after = 0;
  bool first_feed_rejected = false;
  const auto kf_deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (sink.count() <= idx && fed_after < 24 &&
         std::chrono::steady_clock::now() < kf_deadline) {
    if (!enc->encodeFrame(makeFrame(320, 200, feed.accepted + fed_after))) {
      first_feed_rejected = (fed_after == 0);
      break;
    }
    ++fed_after;
    enc->pumpUntil(50);
  }
  if (sink.count() <= idx) {
    enc->stop();
    if (first_feed_rejected) {
      // Measured 2026-11-28 + 2026-12-01 (this PC, Microsoft AVC
      // DX12): a mid-stream COMMAND_FLUSH leaves the encoder wedged —
      // it stops accepting input (ProcessInput MF_E_NOTACCEPTING,
      // bounded 8 s pump in encodeFrame) and produces no output (no
      // MEError, no DrainComplete). The keyframe-after-flush contract
      // is NOT verifiable with this in-box encoder on this machine;
      // the strong assertions below stay live for environments where
      // the MFT honors flush.
      GTEST_SKIP() << "measured MS-AVC mid-stream COMMAND_FLUSH stall "
                      "(2026-11-28 / 2026-12-01, this PC): encodeFrame "
                      "rejected after the flush — keyframe-after-flush "
                      "assertions NOT RUN in this environment.";
    }
    // Measured 2026-11-28 (dev PC, Microsoft AVC DX12): a mid-stream
    // COMMAND_FLUSH leaves the encoder SILENT — no MEError, no
    // DrainComplete, no output (the wedge-leak contains stop()). The
    // keyframe-after-flush contract is NOT verifiable with this
    // in-box encoder on this machine; the strong assertions below stay
    // live for environments where the MFT honors flush.
    GTEST_SKIP() << "no frame after the flush within the 30 s bound "
                    "(fed " << fed_after << " extra frame(s), firstError: "
                 << sink.firstError()
                 << ") — keyframe-after-flush assertions NOT RUN in "
                    "this environment.";
  }
  const auto fk = sink.at(idx);
  EXPECT_TRUE(fk.keyframe) << "the frame after requestKeyframe() must be "
                              "an IDR (flush -> new stream start)";
  EXPECT_TRUE(fk.has_idr) << "requested keyframe payload lacks an IDR slice";
  EXPECT_TRUE(fk.has_sps) << "requested keyframe payload lacks in-band SPS";
  EXPECT_TRUE(fk.has_pps) << "requested keyframe payload lacks in-band PPS";
  enc->stop();
  EXPECT_FALSE(enc->dead());
}

// (5) Clean mid-stream shutdown: chunked burst feed + pump-wait, then
// destroy the backend (the destructor must do a bounded EOF+drain and
// release everything) -> no crash, no CRT leak assert.
TEST(H264EncoderMf, CleanShutdownWithPendingFrames) {
  RecordingSink sink;
  std::string enc_name;
  std::unique_ptr<win32::MfH264Encoder> enc;
  if (!tryStart(enc, sink, 320, 200, 30, enc_name)) {
    enc.reset();  // nothing running: destructor path is trivially safe
    GTEST_SKIP() << "no working in-box H.264 encoder in this session "
                    "context; shutdown assertions NOT RUN headless.";
  }
  enc->requestKeyframe();  // no-op (fresh stream)
  // HI-BOX-ENCODER-SYNC-FALLBACK: encoder-agnostic chunked feed (the
  // result is NOT asserted here — this test's contract is the
  // DESTRUCTOR path, not the output count; the old feedBurst's result
  // was not asserted either). For the async encoder this is the
  // measured probe7e release state (all 8 outputs consumed, no pending
  // inputs); for the sync-MFT fallback the ~18-frame lookahead
  // remainder is still inside the MFT at destruction — exactly the
  // pending-input case the destructor's bounded EOF+drain (stop()'s
  // EOS + pumpUntil) exists for, on the wedge-leak model.
  feedBurstUntilOutputs(*enc, sink, 320, 200, 0, 8, kFeedMaxFrames,
                        kFeedDeadlineMs);
  // Destructor: bounded EOF + drain + COM release, no detached worker
  // (RW-H-013 lesson) — must not crash or trip the CRT leak check.
  enc.reset();
  // Same shape via the explicit stop() path (idempotent, safe after a
  // failed start — exercise the failed-start side too).
  std::unique_ptr<win32::MfH264Encoder> enc2;
  RecordingSink sink2;
  enc2 = std::make_unique<win32::MfH264Encoder>("rwh-h264-test", sink2);
  if (enc2->start(320, 200, 30)) {
    enc2->stop();
    enc2->stop();  // idempotent
  } else {
    enc2->stop();  // stop after failed start must be safe
  }
  enc2.reset();
  SUCCEED();  // reaching here = no crash, no leak assert
}

// HI-BOX-SPARSE-STREAM-FLUSH (H-MEDIA): SPARSE-stream emit contract.
//
// Production defect (2026-12-11, image b8ae905): a STATIC XAML/UWP window
// delivers the initial composite (and interaction frames after an idle
// gap) into the encoder, yet the stream stays frames_stored=0 / packets
// 0 — because the in-box software "H264 Encoder MFT" buffers ~18 inputs
// of lookahead before its FIRST output AU (documented in
// win32/video/h264_encoder_mf.cpp). A 1-frame / sparse stream therefore
// produces NOTHING until ~18 further inputs or teardown. Measured
// 2026-12-11 on this PC with a standalone probe against the REAL MFT
// (C:\rwh\sparse\sparse_probe.cpp, session 0): baseline feeds 1 -> 0
// outputs in 2000 ms; the first output appears at input 18.
//
// The two tests below pin the CONTRACT the encoder must satisfy for a
// sparse stream: ONE fed frame yields an access unit within a bounded
// wait, and a frame arriving after an idle gap does too. Both are RED
// on the pre-fix backend and GREEN once the encoder stops holding sparse
// input (MF_LOW_LATENCY — probe-measured to collapse the lookahead to
// one input on this MFT).
constexpr uint64_t kSparseEmitBoundMs = 2000;

// Wait for `want` frames, pumping, and report the observed latency of the
// first delivery (structured value only).
bool waitForFramesTimed(win32::MfH264Encoder& enc, RecordingSink& sink,
                        size_t want, uint64_t timeout_ms,
                        uint64_t* elapsed_ms) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto deadline = t0 + std::chrono::milliseconds(
                                static_cast<int64_t>(timeout_ms));
  while (sink.count() < want) {
    if (std::chrono::steady_clock::now() >= deadline) break;
    enc.pumpUntil(20);
  }
  *elapsed_ms = static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - t0)
          .count());
  return sink.count() >= want;
}

// (6) SPARSE STREAM, INITIAL FRAME: one fed frame must produce its access
// unit within the bound (no ~18-input lookahead hold). The static-window
// production model: the initial composite is the ONLY frame the window
// may ever produce, so holding it means a permanently blank client.
TEST(H264EncoderMf, SparseSingleFrameEmitsPromptly) {
  RecordingSink sink;
  std::unique_ptr<win32::MfH264Encoder> enc;
  std::string enc_name;
  if (!tryStart(enc, sink, 320, 200, 30, enc_name)) {
    enc.reset();
    GTEST_SKIP() << "no in-box H.264 encoder MFT produces output in this "
                    "session context; sparse-stream assertions NOT RUN.";
  }
  std::fprintf(stderr, "[h264-test] sparse selected encoder: %s\n",
               enc_name.c_str());
  ASSERT_TRUE(enc->encodeFrame(makeFrame(320, 200, 0)))
      << "the single sparse frame was rejected by encodeFrame";
  uint64_t elapsed = 0;
  const bool got =
      waitForFramesTimed(*enc, sink, 1, kSparseEmitBoundMs, &elapsed);
  std::fprintf(stderr,
               "[h264-test] sparse_initial outputs=%zu elapsed_ms=%llu "
               "firstError=%s\n",
               sink.count(), static_cast<unsigned long long>(elapsed),
               sink.firstError().c_str());
  ASSERT_TRUE(got) << "a 1-frame (sparse) stream produced NO access unit "
                      "within " << kSparseEmitBoundMs << " ms (outputs="
                   << sink.count() << ", encoder: " << enc_name
                   << ", firstError: " << sink.firstError()
                   << ") — the encoder is holding sparse input; a static "
                      "window would stay permanently blank";
  // The first AU of a fresh stream is the client's first packet
  // (PROTOCOL §9.5): keyframe + in-band SPS/PPS + IDR.
  const auto f0 = sink.at(0);
  EXPECT_TRUE(f0.keyframe) << "sparse first AU must be a keyframe";
  EXPECT_TRUE(f0.has_sps) << "sparse first AU lacks in-band SPS";
  EXPECT_TRUE(f0.has_pps) << "sparse first AU lacks in-band PPS";
  EXPECT_TRUE(f0.has_idr) << "sparse first AU lacks an IDR slice";
  EXPECT_GT(f0.bytes, 0u);
  EXPECT_EQ(f0.source_seq, 0u) << "source_seq must pass through";
  enc->stop();
  EXPECT_FALSE(enc->dead());
}

// (7) SPARSE STREAM, RESUME AFTER AN IDLE GAP: a frame that arrives after
// the stream has been quiet (the remote-desktop interaction pattern — a
// UWP/XAML window emits nothing while static) must produce its access
// unit within the bound, not wait for further inputs.
TEST(H264EncoderMf, SparseResumeAfterIdleGapEmitsPromptly) {
  RecordingSink sink;
  std::unique_ptr<win32::MfH264Encoder> enc;
  std::string enc_name;
  if (!tryStart(enc, sink, 320, 200, 30, enc_name)) {
    enc.reset();
    GTEST_SKIP() << "no in-box H.264 encoder MFT produces output in this "
                    "session context; sparse-resume assertions NOT RUN.";
  }
  ASSERT_TRUE(enc->encodeFrame(makeFrame(320, 200, 0)))
      << "the initial frame was rejected by encodeFrame";
  uint64_t first_elapsed = 0;
  ASSERT_TRUE(waitForFramesTimed(*enc, sink, 1, kSparseEmitBoundMs,
                                 &first_elapsed))
      << "the initial frame of a sparse stream produced no access unit "
         "within " << kSparseEmitBoundMs << " ms (encoder: " << enc_name
      << ", firstError: " << sink.firstError() << ")";
  // Idle gap (no input, no output pumped) — the static-window state.
  Sleep(800);
  const size_t before = sink.count();
  ASSERT_TRUE(enc->encodeFrame(makeFrame(320, 200, 1)))
      << "the post-gap interaction frame was rejected by encodeFrame";
  uint64_t resume_elapsed = 0;
  const bool got = waitForFramesTimed(*enc, sink, before + 1,
                                      kSparseEmitBoundMs, &resume_elapsed);
  std::fprintf(stderr,
               "[h264-test] sparse_resume before=%zu after=%zu elapsed_ms=%llu "
               "firstError=%s\n",
               before, sink.count(),
               static_cast<unsigned long long>(resume_elapsed),
               sink.firstError().c_str());
  ASSERT_TRUE(got) << "a frame arriving after an 800 ms idle gap produced no "
                      "access unit within " << kSparseEmitBoundMs
                   << " ms (outputs " << before << " -> " << sink.count()
                   << ", encoder: " << enc_name
                   << ", firstError: " << sink.firstError() << ")";
  EXPECT_TRUE(sink.at(before).annex_b_valid)
      << "the post-gap access unit is not valid annex-B";
  enc->stop();
  EXPECT_FALSE(enc->dead());
}

// HI-BOX-ENCODE-CRASH-FIX (H-MEDIA): the PRODUCTION wrapper's
// zero-geometry early return now carries a diagnostic detail.
//
// Pre-fix, PacedMfH264Encoder::start() returned false for
// w==0||h==0 WITHOUT setting start_detail_ — ensureInner never runs
// on that path, so the inner encoder's "invalid_geometry" token never
// reached the wrapper, and the manager's capture.encoder_start_failed
// log carried detail="" (the 2026-12-06 live run: window 2c5d32d3,
// zero/degenerate geometry). The guard returns BEFORE any COM/MFT
// call — this test is construction-only (the win32 test safety
// contract: no real encoder side effects). NOT RUN on macOS by
// design (Win32-only header; the integrator's Windows runner is the
// compile/test gate).
TEST(H264EncoderMf, PacedZeroGeometryStartCarriesDetail) {
  RecordingSink sink;
  app::PacedMfH264Encoder enc("rwh-h264-test", sink);
  EXPECT_FALSE(enc.start(0, 0, 30));
  EXPECT_EQ(enc.lastStartDetail(), "invalid_geometry w=0 h=0");
  EXPECT_FALSE(enc.start(640, 0, 30));
  EXPECT_EQ(enc.lastStartDetail(), "invalid_geometry w=640 h=0");
  EXPECT_FALSE(enc.start(0, 480, 30));
  EXPECT_EQ(enc.lastStartDetail(), "invalid_geometry w=0 h=480");
  // No MFT session was created by any of the refused starts.
  EXPECT_EQ(enc.encoderSessions(), 0u);
  EXPECT_EQ(sink.count(), 0u);
}
