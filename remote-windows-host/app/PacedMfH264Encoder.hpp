#ifndef RWH_APP_PACED_H264_ENCODER_HPP
#define RWH_APP_PACED_H264_ENCODER_HPP

// RW-H-014 (H-FOUND): app-layer frame pacing/backpressure for the
// in-box Media Foundation H.264 encoder, implementing the MEASURED
// MFT batch envelope (RW-H-012, 2026-11-28 / 2026-12-01, dev PC,
// "Microsoft AVC DX12 Encoder") on top of the portable
// core::IVideoEncoder seam:
//
//   MEASURED ENVELOPE: the one reliably healthy mode is an 8-frame
//   burst -> 8 outputs -> END_OF_STREAM -> release. Pulling output #1
//   early, a mid-stream COMMAND_FLUSH, a mid-lifetime EOS+SOS
//   restart, or sustained input interleaved with pulling past ~24
//   outputs all wedge the encoder (silent) or hard-kill the host.
//
// This wrapper therefore runs each MFT instance for EXACTLY ONE batch
// (kBatchEnvelope = 8 source frames, the MFT's measured accept
// limit): feed the batch, pump the outputs to the sink (the backend
// owns no thread — caller-driven pumping is the only delivery path),
// then RE-ESTABLISH: fully drain the batch, END_OF_STREAM + release
// (the measured probe7e clean-release state), create a FRESH MFT
// instance, whose first output is a new stream-start IDR with fresh
// in-band SPS/PPS. The fresh MFT is the §9.5 resync point for the
// media channel: after every batch boundary (and after every size
// change / encoder error / minimize-resume) the client receives an
// IDR it can resynchronize on.
//
// LEAK MODEL (bounded, H-MEDIA-owned, inherited): stop() of a
// caller-driven MFT leaks its owned COM set — releasing a used MFT
// after EOS+drain faults the host (measured 2026-12-01 on this
// runner, SEH 0xc0000005 in mft_->Release(); the leak is the only
// teardown that does not kill the process). The leak is bounded to
// ONE MFT COM set per encoder session; in this wrapper one session =
// one 8-frame batch, so the rate is one COM set per batch (recorded
// in docs/STATUS.md). Leaked (never-released) MFT instances are also
// why a NEW instance never faults in SetInputType: the measured
// second-instance fault requires a previously RELEASED MFT instance
// in the process (the throwaway-smoke sequence), which this design
// never produces (see ReconfigureSizeMidStream: leaked predecessor +
// fresh instance is green).
//
// HI-BOX-ENCODE-CRASH-FIX (2026-12-06): the inner encoder's D3D12
// device + DXGI device manager now leak TOGETHER with the leaked COM
// set — the leaked MFT's async worker thread may reference the device
// through the manager, so the device must outlive it (the pre-fix
// destructor released the device under a live leaked MFT: heap
// corruption, the 2026-12-06 live crash). NOTE: the inner encoder's
// stop() leaks on EVERY stop of a live MFT (the 2026-12-01
// caller-driven-release fault applies to the CLEAN branch too —
// see ~MfH264Encoder), so under this wrapper the bounded leak rate is
// one COM set + one device pair per batch.
//
// requestKeyframe() without an in-flight stream is a no-op (a fresh
// stream's first output is an IDR anyway — a post-START_OF_STREAM
// empty COMMAND_FLUSH is measured to leave the encoder producing no
// output); with data in flight it RE-ESTABLISHES (drain + EOS + fresh
// MFT -> IDR) instead of the measured-wedge mid-stream flush.
//
// HI-BOX-NO-VIDEO-FIX-V5 (2026-12-08) — CONTINUOUS FEED for the
// SYNC (software) backend + MONOTONIC frame_seq across re-establish:
//
//  * The 8-frame batch envelope above is tuned for the ASYNC hardware
//    MFTs ("8-frame burst -> 8 outputs"; the measured wedge model).
//    The in-box SOFTWARE "H264 Encoder MFT" (sync, no event model)
//    was measured STABLE under continuous interleaved feeding —
//    30.16 fps @466x538 for 120 s AND 30.11 fps @1920x1080 for 90 s,
//    zero backpressure, flat memory (C:\rwh\diag\enc_probe.cpp sus
//    mode) — and its ~18-23-frame lookahead STARVES under the
//    8-frame envelope (a batch never reaches the first output; only
//    the EOS-flush emits, in ~8-frame bursts). When the adopted
//    backend is sync (inner->syncBackend()), this wrapper now runs
//    ONE MFT instance for the stream's lifetime: feed -> pump the
//    READY outputs (pumpReadyOutputs, ~0.1-1 ms) -> next feed. The
//    async/hardware path keeps the measured-safe envelope UNCHANGED.
//
//  * frame_seq is now MONOTONIC for the whole capture stream: the
//    wrapper tracks the last delivered seq and seeds every
//    re-established MFT with (last + 1) (MfH264Encoder ctor). The
//    pre-fix per-instance reset to 0 made the MediaServer gap-drop
//    treat every post-batch frame as obsolete — and the re-establish
//    keyframe (seq 0) as a DUPLICATE of the already-sent seq 0 — so
//    the stream could never resync (measured 2026-12-07: 56 encoded
//    -> packets_sent=1, obsolete_drops=1621, client 0 fps).
//
//  * Leak rate: continuous mode leaks ONE MFT COM set per capture
//    session (stop()), not one per 8-frame batch. The software MFT
//    creates NO D3D12 device (setupMft gates that on "Microsoft
//    AVC"), so the per-batch device-pair leak does not apply to it.
//
// WIN32 ONLY (includes the Win32 MF backend); NOT RUN on macOS by
// design (AGENTS.md). Follows the repo convention for Win32-only
// headers (guarded by `#ifdef _WIN32`).

#ifdef _WIN32

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

#include "core/capture_encoder.hpp"
#include "win32/video/h264_encoder_mf.hpp"

namespace remotewindows::app {

class PacedMfH264Encoder final : public core::IVideoEncoder {
 public:
  // The measured MFT batch envelope (RW-H-012): <=8 frames per MFT
  // session.
  static constexpr uint32_t kBatchEnvelope = 8;

  // `sink` must outlive the encoder (seam contract).
  PacedMfH264Encoder(std::string window_id,
                     core::IEncodedFrameConsumer& sink);
  ~PacedMfH264Encoder() override;

  PacedMfH264Encoder(const PacedMfH264Encoder&) = delete;
  PacedMfH264Encoder& operator=(const PacedMfH264Encoder&) = delete;

  // Create + start the inner MFT session at the surface geometry.
  // Called by the capture manager at session start; a second call on
  // a live wrapper re-establishes the stream at the (possibly new)
  // geometry (the manager itself recreates the wrapper on size
  // change — this path is the defensive one).
  bool start(uint32_t width, uint32_t height, uint32_t fps_hint) override;
  // Encode one source frame (runs on the per-session capture worker
  // thread — the only MFT caller). Enforces the batch envelope:
  // after kBatchEnvelope inputs the current MFT is re-established
  // (drain + EOS + fresh MFT) BEFORE the new input is fed. Bounded;
  // returns false only when no working encoder can be (re)created.
  bool encodeFrame(const core::CapturedFrame& frame) override;
  // Force an IDR in the next encoded output. No-op on a fresh stream
  // (its first output is an IDR anyway); with data in flight it
  // re-establishes the stream (fresh MFT -> IDR) instead of the
  // measured-wedge mid-stream COMMAND_FLUSH.
  void requestKeyframe() override;
  // Best-effort full drain (bounded), then EOS + release. Idempotent.
  void stop() override;
  // HI-BOX-NO-VIDEO-FIX-V4 (Fix 2): bounded idle pump — forwards to
  // the current inner MFT's pumpUntil. The manager's WORKER calls this
  // when the frame gate is EMPTY (sole encoder thread; never
  // concurrent with encodeFrame — pull-while-feeding hard-faults the
  // MFT, SEH 0xc0000005 measured 2026-11-28). Pure pump-without-feed
  // is the measured-safe pattern (the same call the in-flight drain
  // and the MF_E_NOTACCEPTING retry use). No-op without an inner
  // (fresh / failed / mid-recycle stream).
  void pumpOutputs(uint32_t timeout_ms) override;

  // Diagnostics (structured values only — never payload content).
  // Number of MFT instances created by this wrapper (= the bounded
  // wedge-leak count for this capture session).
  size_t encoderSessions() const { return sessions_; }
  // Friendly name of the most recent inner MFT ("" if none started).
  std::string selectedEncoder() const { return selected_; }
  bool innerDead() const { return inner_ && inner_->dead(); }
  // HI-BOX-ENC-FIX: the per-candidate failure detail from the last
  // FAILED ensureInner() (the production wrapper the capture manager
  // creates — its start() delegates to the inner MFT; the detail is
  // captured here because the inner encoder is destroyed on the
  // failure path before the manager could read it).
  std::string lastStartDetail() const override { return start_detail_; }

 private:
  // Forwards every encoded frame to the real sink (the manager's
  // counting sink) AND counts per-MFT-session deliveries, so the
  // wrapper knows when the current batch is fully delivered. Sink
  // calls arrive on the worker thread (the only pump thread).
  struct InnerSink final : public core::IEncodedFrameConsumer {
    explicit InnerSink(PacedMfH264Encoder& o) : owner(o) {}
    PacedMfH264Encoder& owner;
    void onEncodedFrame(const core::EncodedFrame& frame) override {
      owner.delivered_this_session_++;
      // HI-BOX-NO-VIDEO-FIX-V5: track the stream's seq high-water so
      // every re-established inner MFT continues the sequence instead
      // of restarting at 0 (the reset starved the MediaServer
      // gap-drop: 56 encoded -> 1 packet, 1621 obsolete_drops,
      // measured 2026-12-07). Written on the worker thread (the only
      // pump thread); read by ensureInner (worker thread via
      // recycle/requestKeyframe; caller thread via the defensive
      // start() re-establish, which runs before any feed).
      owner.next_frame_seq_.store(frame.frame_seq + 1);
      owner.real_sink_.onEncodedFrame(frame);
    }
    void onEncoderError(const std::string& window_id,
                        const std::string& reason) override {
      owner.real_sink_.onEncoderError(window_id, reason);
    }
    // HI-BOX-NO-VIDEO-FIX (H-MEDIA, Fix 7): forward the inner MFT's
    // adoption report to the real sink — ONCE per capture session
    // only. Later batches re-adopt silently (the selection is
    // established at session start; the process-scoped smoke cache
    // keeps it stable across batches). Atomic: the first adoption
    // fires on the manager thread (start()), later ones on the worker
    // thread (recycle) — exactly one report reaches the app sink.
    void onEncoderAdopted(const std::string& window_id,
                          const std::string& encoder,
                          const std::string& fallback_detail) override {
      bool expected = false;
      if (!owner.adoption_reported_.compare_exchange_strong(expected, true))
        return;
      owner.real_sink_.onEncoderAdopted(window_id, encoder, fallback_detail);
    }
    // P1 (delivery-layer gap-episode fix): forward the inner backend's
    // in-stream keyframe result line (codecapi / flush / unavailable)
    // to the real sink. The gap-episode accounting line (onKeyframe-
    // Requested) is emitted by the wrapper itself, not the backend.
    void onKeyframeInstream(const std::string& window_id,
                            const std::string& result) override {
      owner.real_sink_.onKeyframeInstream(window_id, result);
    }
  };

  // Create + start a fresh inner MFT at the current geometry. The
  // fresh MFT's first output is the new stream-start IDR.
  bool ensureInner();
  // Pump the current inner until this session's batch is fully
  // delivered (or the MFT dies / the bound elapses). Caller-driven
  // (worker thread only); pure pump-without-feed is the
  // measured-safe pattern.
  void drainLocked(uint32_t timeout_ms);
  // Re-establish: fully drain the current session, EOS + release it
  // (the bounded wedge-leak), create + start a fresh MFT (fresh
  // IDR on its first output). Bounded; on failure `inner_` is null.
  void recycle(uint32_t drain_timeout_ms,
               const std::string& trigger = "other");

  // Bounded drain before the EOS teardown (measured: the first frame
  // of a fresh stream takes several seconds; a full batch at the
  // measured 1-2 fps takes well under this).
  static constexpr uint32_t kRecycleDrainMs = 30000;
  // Teardown drain (stop()): best-effort — the session ends anyway.
  static constexpr uint32_t kStopDrainMs = 10000;
  // HI-BOX-MFT-STALL-FIX: drain budget for the CONTINUOUS (sync-MFT)
  // path — see drainLocked(). Ready outputs are pumped within the
  // first pumpUntil(100) slice; the budget only bounds the spin for
  // outputs that are UNREACHABLE without more input.
  static constexpr uint32_t kContinuousDrainMs = 250;

  std::string window_id_;
  core::IEncodedFrameConsumer& real_sink_;
  InnerSink inner_sink_;
  std::unique_ptr<win32::MfH264Encoder> inner_;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  uint32_t fps_ = 0;
  uint32_t batch_count_ = 0;  // inputs fed to the current inner (worker
                              // thread only)
  std::atomic<uint32_t> delivered_this_session_{0};
  // HI-BOX-NO-VIDEO-FIX-V5: the frame_seq the NEXT (re-established)
  // inner MFT must start from — (last delivered seq + 1), tracked in
  // InnerSink::onEncodedFrame. Keeps frame_seq MONOTONIC for the
  // stream's lifetime across MFT re-creations (the per-instance reset
  // made the MediaServer gap-drop starve the stream — see the file
  // header). Atomic: written on the worker thread, read by
  // ensureInner (both threads documented above).
  std::atomic<uint32_t> next_frame_seq_{0};
  // P1 (delivery-layer gap-episode fix): the session-cumulative count
  // of gap-episode keyframe requests delegated IN-STREAM (the
  // coalesced-request counter reported on the gap-episode accounting
  // line). Written on the worker thread (requestKeyframe); atomic for
  // the cross-thread read.
  std::atomic<uint64_t> gap_keyframe_requests_{0};
  // HI-BOX-NO-VIDEO-FIX-V5: the adopted inner backend is the SYNC
  // (software) MFT -> CONTINUOUS FEED (one instance for the stream's
  // lifetime: feed -> pump the READY outputs -> next feed; no 8-frame
  // envelope, no per-batch re-create). Set in ensureInner() from
  // inner->syncBackend(); false = the async/hardware envelope path
  // (the measured-safe 2026-11-28 behavior, UNCHANGED).
  bool continuous_ = false;
  // HI-BOX-NO-VIDEO-FIX (Fix 7): the adoption report fired once per
  // capture session (InnerSink::onEncoderAdopted gate).
  std::atomic<bool> adoption_reported_{false};
  size_t sessions_ = 0;
  std::string selected_;
  // HI-BOX-ENC-FIX: per-candidate failure detail of the last failed
  // ensureInner() ("" when the most recent create/start succeeded).
  std::string start_detail_;
  bool started_ = false;
};

// core::IVideoEncoderFactory over PacedMfH264Encoder — the PRODUCTION
// factory the app layer (H-FOUND) plugs into the capture pipeline in
// place of any null/mock encoder.
class PacedMfH264EncoderFactory final : public core::IVideoEncoderFactory {
 public:
  std::unique_ptr<core::IVideoEncoder> create(
      const std::string& window_id,
      core::IEncodedFrameConsumer& sink) override {
    return std::make_unique<PacedMfH264Encoder>(window_id, sink);
  }
};

// ------------------------------------------------------------- definition

PacedMfH264Encoder::PacedMfH264Encoder(std::string window_id,
                                       core::IEncodedFrameConsumer& sink)
    : window_id_(std::move(window_id)), real_sink_(sink), inner_sink_(*this) {}

PacedMfH264Encoder::~PacedMfH264Encoder() { stop(); }

bool PacedMfH264Encoder::ensureInner() {
  // HI-BOX-NO-VIDEO-FIX-V5: seed the inner with the stream's seq
  // high-water so frame_seq stays monotonic across re-establishes.
  auto enc = std::make_unique<win32::MfH264Encoder>(window_id_, inner_sink_,
                                                    next_frame_seq_.load());
  if (!enc->start(width_, height_, fps_)) {
    // HI-BOX-ENC-FIX: capture the per-candidate detail BEFORE `enc`
    // goes out of scope and is destroyed (the failure path releases
    // the inner encoder here; the manager reads lastStartDetail()
    // through this wrapper after start() returns false).
    start_detail_ = enc->lastStartDetail();
    if (start_detail_.empty()) {
      // HI-BOX-ENCODE-CRASH-FIX: defensive — every inner start()
      // failure path names its reason (audited: invalid_geometry /
      // mft_enum_failed / the per-candidate fallback detail /
      // mft_cxx_exception), but a non-empty detail is THIS wrapper's
      // contract: an unnamed inner failure must still never log
      // detail="".
      start_detail_ = "inner_no_detail";
    }
    return false;
  }
  selected_ = enc->selectedEncoder();
  // HI-BOX-NO-VIDEO-FIX-V5: the adopted backend decides the feed
  // strategy — sync (software) MFT -> continuous feed; async
  // (hardware) MFT -> the measured-safe 8-frame envelope.
  continuous_ = enc->syncBackend();
  start_detail_.clear();
  inner_ = std::move(enc);
  ++sessions_;
  return true;
}

void PacedMfH264Encoder::drainLocked(uint32_t timeout_ms) {
  if (!inner_) return;
  // HI-BOX-MFT-STALL-FIX: in CONTINUOUS (sync-MFT) mode the pending
  // outputs are UNREACHABLE without more input — the software MFT
  // holds a ~18-23-frame lookahead and a fed frame's access unit is
  // only produced once the lookahead has been filled, which requires
  // feeding, which requires THIS drain to finish (same worker
  // thread). The old loop spun the FULL timeout per recycle (30 s —
  // kRecycleDrainMs), freezing the feed path: measured 2026-12-10
  // wedge (host PID 19196) — +1 feed per ~32 s, del frozen at the
  // initial 3-output burst across 3 recycles, encoder_recycle_
  // exhausted, no HRESULTs. Cap the continuous drain at
  // kContinuousDrainMs: pump whatever is READY NOW (the first
  // pumpUntil(100) slice) and move on. The unreachable lookahead
  // outputs die with the old MFT; recycle's ensureInner creates a
  // fresh MFT whose first output is a fresh IDR (in-band SPS/PPS)
  // that resyncs the client. The async/hardware envelope path keeps
  // the full drain — its pending is bounded by the 8-frame envelope
  // and reachable (the envelope path never sets continuous_).
  uint32_t effective_ms = timeout_ms;
  if (continuous_ && timeout_ms > kContinuousDrainMs)
    effective_ms = kContinuousDrainMs;
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(
                            static_cast<int64_t>(effective_ms));
  for (;;) {
    const uint64_t pending =
        static_cast<uint64_t>(batch_count_) -
        static_cast<uint64_t>(delivered_this_session_.load());
    if (pending == 0) break;
    if (inner_->dead()) break;  // MEError: nothing more will be delivered
    if (std::chrono::steady_clock::now() >= deadline) break;
    inner_->pumpUntil(100);
  }
}

void PacedMfH264Encoder::recycle(uint32_t drain_timeout_ms,
                                 const std::string& trigger) {
  if (inner_) {
    // Measured probe7e clean-release sequence: all outputs consumed,
    // END_OF_STREAM, release. The release is the bounded wedge-leak
    // (one MFT COM set per session — see the file header).
    drainLocked(drain_timeout_ms);
    inner_->stop();  // idempotent; safe on a dead MFT
    inner_.reset();
  }
  batch_count_ = 0;
  delivered_this_session_ = 0;
  if (width_ != 0 && height_ != 0) ensureInner();  // fresh MFT -> fresh IDR
  // HI-BOX-CLOSE-FREEZE-PHASE3 (H-FOUND): the lifecycle marker for the
  // recycle itself — ONE structured event per recycle() call, at the
  // chokepoint every recycle path rides. P1 (delivery-layer gap-episode
  // fix, D1a 2026-12-16): the event now carries the recycle's TRIGGER
  // so the exhaustion accounting and the log can tell the paths apart:
  // "meerror" (the backend reported an MFT-level MEError — failure
  // class; the manager folds it into the shared 3-in-60s exhaustion
  // window), "recreate" (the async/hardware batch envelope
  // re-establishing by design — NOT failure class; does NOT consume the
  // budget), "other" (defensive catch-all). The gap-episode + stall
  // keyframe paths resolve IN-STREAM now (requestKeyframe) and do NOT
  // ride this chokepoint. Fires on the encoder worker thread (the
  // sink-callback thread contract — same as onEncodedFrame/onEncoderError).
  // Fires even when ensureInner() failed (the recycle DID happen — the
  // old generation is gone; the failure rides the established error
  // channel).
  real_sink_.onEncoderRecycled(window_id_, trigger);
}

bool PacedMfH264Encoder::start(uint32_t width, uint32_t height,
                               uint32_t fps_hint) {
  if (width == 0 || height == 0) {
    // HI-BOX-ENCODE-CRASH-FIX: name the failure BEFORE the early
    // return — pre-fix this path returned false WITHOUT setting
    // start_detail_, so the manager's capture.encoder_start_failed log
    // carried detail="" (the 2026-12-06 live run: window 2c5d32d3,
    // zero/degenerate geometry). ensureInner never runs on this path,
    // so the inner encoder's own "invalid_geometry" token never
    // reached the wrapper. Geometry values are not secret (window
    // dimensions only — never window contents).
    start_detail_ = "invalid_geometry w=" + std::to_string(width) +
                    " h=" + std::to_string(height);
    return false;
  }
  if (inner_) {
    // Defensive re-start (the manager normally hands a fresh wrapper
    // instance after a size change): re-establish at the new geometry.
    inner_->stop();
    inner_.reset();
  }
  width_ = width;
  height_ = height;
  fps_ = fps_hint;
  batch_count_ = 0;
  delivered_this_session_ = 0;
  const bool ok = ensureInner();
  started_ = ok;
  if (ok) {
    // Fresh stream: the first output is an IDR with in-band SPS/PPS
    // anyway. The request is a no-op inside the backend (an empty
    // post-START_OF_STREAM COMMAND_FLUSH is measured to leave the
    // encoder producing no output) — call it for seam-contract
    // parity.
    inner_->requestKeyframe();
  }
  return ok;
}

bool PacedMfH264Encoder::encodeFrame(const core::CapturedFrame& frame) {
  if (!started_ || width_ == 0 || height_ == 0) return false;
  try {
    if (!inner_) {
      if (!ensureInner()) return false;
    } else if (inner_->dead()) {
      // MEError: the instance is unusable; re-establish (fresh MFT ->
      // fresh IDR) before the next input. P1: the recycle rides the
      // chokepoint with the "meerror" trigger — the manager folds it
      // into the shared exhaustion accounting (D1a Q3).
      recycle(kRecycleDrainMs, "meerror");
      if (!inner_) return false;
    }
    if (continuous_) {
      // HI-BOX-NO-VIDEO-FIX-V5: CONTINUOUS FEED (sync/software MFT).
      // ONE instance for the stream's lifetime — NO 8-frame envelope,
      // NO per-batch re-create (the envelope is tuned for the async
      // hardware MFTs; the software MFT's ~18-23-frame lookahead
      // starves under it, and the per-batch re-create leaked a COM
      // set per batch AND reset frame_seq, which starved the
      // MediaServer gap-drop — measured 2026-12-07: 56 encoded ->
      // 1 packet, 1621 obsolete_drops). Feed one frame, then deliver
      // the outputs that are READY NOW (pumpReadyOutputs: ~0.1-1 ms
      // when nothing is ready — the pumpUntil ~50 ms cadence would
      // eat the 33 ms budget of a 30 fps feed loop). This is the
      // probe-verified interleave (enc_probe.cpp sustain_diag:
      // 30.16 fps @466x538 sustained 120 s, zero backpressure, flat
      // memory). frame_seq stays monotonic (the inner is seeded with
      // the stream's high-water on every re-establish above).
      const bool ok = inner_ && inner_->encodeFrame(frame);
      if (ok) {
        ++batch_count_;
        inner_->pumpReadyOutputs();
      }
      return ok;
    }
    // ---- async/hardware envelope path (measured-safe, UNCHANGED) ----
    if (batch_count_ >= kBatchEnvelope) {
      // The measured <=8-frame batch envelope: this MFT session is
      // spent. Re-establish BEFORE feeding the next input (EOS ->
      // fresh MFT -> IDR; the in-box MFT wedges on sustained
      // interleaved input past the envelope). P1: the recycle rides
      // the chokepoint with the "recreate" trigger — by-design envelope
      // re-establishment, NOT failure class (does NOT consume the
      // exhaustion budget).
      recycle(kRecycleDrainMs, "recreate");
      if (!inner_) return false;
    } else if (batch_count_ > delivered_this_session_.load()) {
      // In-flight outputs: keep the pipeline drained between feeds.
      // A pump with no concurrent ProcessInput (pure pump, as in the
      // RW-H-012 test waits) is the measured-safe pattern; the
      // per-instance output count stays <= the batch envelope, far
      // below the measured ~24-output sustained-interleave wedge line.
      inner_->pumpUntil(50);
    }
    const bool ok = inner_ && inner_->encodeFrame(frame);
    if (ok) ++batch_count_;
    return ok;
  } catch (...) {
    // An MFT C++ exception unwinding across the COM boundary must
    // never take the host process down (measured 2026-11-28): contain
    // it, report the failure (the pipeline counts it and keeps the
    // session alive), and drop the dead instance.
    if (inner_) {
      inner_->stop();
      inner_.reset();
    }
    real_sink_.onEncoderError(window_id_, "encode_exception");
    batch_count_ = 0;
    delivered_this_session_ = 0;
    return false;
  }
}

void PacedMfH264Encoder::requestKeyframe() {
  if (!started_ || !inner_) return;
  if (batch_count_ == 0) return;  // fresh stream: next output is an IDR
  // P1 (delivery-layer gap-episode fix, D1a CONFIRMED 2026-12-16):
  // resolve the gap-episode keyframe request IN-STREAM — delegate to
  // the inner backend's requestKeyframe (ICodecAPI ForceKeyFrame
  // preferred, COMMAND_FLUSH fallback — probe-verified 2026-12-16 on
  // the live software MFT). The pre-P1 code called recycle() here —
  // a FULL MFT generation replacement — and the MediaServer gap-hook
  // episode loop recycled ~25x/min (~93 MB + ~14 threads per
  // generation) until the exhaustion bound killed a HEALTHY share
  // (2026-12-10 live sweep, host PID 8772). NEVER fall back to
  // recycle(): that re-introduces the storm under another name.
  //
  // Gap-episode accounting line (structured; window UUID + counts +
  // seq high-water only — never payload or window contents). The
  // count is the session-cumulative in-stream delegations (the
  // manager coalesces arrivals into one keyframe_pending flag).
  const uint64_t requests = ++gap_keyframe_requests_;
  real_sink_.onKeyframeRequested(window_id_, requests,
                                 next_frame_seq_.load());
  try {
    inner_->requestKeyframe();
  } catch (...) {
    // Contain — a throw from the in-stream path is NOT a wedge signal;
    // log it through the established sink seam and keep the session
    // alive. Do NOT tear the inner down and do NOT recycle (the backend
    // contains its own failures via markMftAbort; a dead instance is
    // picked up by the MEError re-establish path on the next feed).
    real_sink_.onKeyframeInstream(window_id_, "contained");
  }
}

void PacedMfH264Encoder::stop() {
  if (inner_) {
    drainLocked(kStopDrainMs);  // best-effort full drain on teardown
    inner_->stop();  // EOS + bounded drain + (measured) wedge-leak
    inner_.reset();
  }
  batch_count_ = 0;
  started_ = false;
}

void PacedMfH264Encoder::pumpOutputs(uint32_t timeout_ms) {
  // HI-BOX-NO-VIDEO-FIX-V4 (Fix 2): sole-encoder-thread contract — the
  // manager worker calls this with the gate empty and NO feed in
  // flight (pure pump; pull-while-feeding hard-faults the MFT,
  // SEH 0xc0000005 measured 2026-11-28). Contained like every other
  // MFT entry point: an MFT C++ exception must never cross the COM
  // boundary into the worker (measured 2026-11-28).
  if (!started_ || !inner_) return;
  try {
    inner_->pumpUntil(timeout_ms);
  } catch (...) {
    if (inner_) {
      inner_->stop();
      inner_.reset();
    }
    real_sink_.onEncoderError(window_id_, "encode_exception");
    batch_count_ = 0;
    delivered_this_session_ = 0;
  }
}

}  // namespace remotewindows::app

#endif  // _WIN32
#endif  // RWH_APP_PACED_H264_ENCODER_HPP
