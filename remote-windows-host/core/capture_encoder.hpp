
#ifndef RWH_CORE_CAPTURE_ENCODER_HPP
#define RWH_CORE_CAPTURE_ENCODER_HPP

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/capture_source.hpp"

namespace remotewindows::core {

// RW-H-011 (H-MEDIA): the video-encoder seam the capture pipeline feeds.
//
// ENCODER BACKEND STATUS (verified 2026-11-27 against this tree):
// the RW-H-007 portable media core (`media/`) implements PROTOCOL §9
// framing, per-window stream keys, the stream registry (with its
// core::FpsGate + keyframe_due state) and the AES-256-GCM AEAD — but it
// contains NO H.264 encoder: ADR-0007's status is "proposed (video
// pipeline not yet integrated)". This seam is therefore the H-MEDIA-
// owned integration point the pipeline feeds; the first concrete
// backend (D3D11/Media-Foundation H.264, Win32-only) is a follow-up
// H-MEDIA task filed with the RW-H-011 report (cross-owner request).
// The pipeline's per-session + IDR semantics below are the contract that
// backend must honor.

// One encoded video frame handed to IEncodedFrameConsumer (the PROTOCOL
// §9 channel in a later app-layer task — NOT wired in RW-H-011).
// `payload` is one access unit of the encoded bitstream (H.264 per
// ADR-0007); the codec is an encoder-backend detail.
struct EncodedFrame {
  std::string window_id;
  uint64_t source_seq = 0;  // seq of the source CapturedFrame it covers
  uint32_t frame_seq = 0;   // per-session encoded frame index
  bool keyframe = false;    // true: access unit contains an IDR frame
  std::vector<uint8_t> payload;
};

// Sink for encoded frames (thread-safe; called on encoder/worker
// threads).
class IEncodedFrameConsumer {
 public:
  virtual ~IEncodedFrameConsumer() = default;
  virtual void onEncodedFrame(const EncodedFrame& frame) = 0;
  // `reason` is a short structured token (e.g. "start_failed",
  // "encode_failed") — never pixel/contents data.
  virtual void onEncoderError(const std::string& window_id,
                              const std::string& reason) = 0;
  // RW-H-023 (H-MEDIA): a sink that retains per-window state (the
  // app-layer LatestFrameStore keeps a drop-obsolete latest frame + the
  // §9.5 keyframe anchor per window) frees that state when a capture
  // session for window_id is fully released (unshared / closed / ended).
  // The CaptureSessionManager calls this exactly when the session is
  // released; idempotent. A sink with no per-window state ignores it
  // (default no-op) — existing sinks are unaffected.
  virtual void onWindowReleased(const std::string& window_id) {}
  // HI-BOX-VIDEO-FIX (H-MEDIA): the manager's minimize-resume path
  // (capture_session_manager.cpp, need_resume) FAILED to start the
  // surface. The session stays Paused (the next restore transition
  // retries); before this hook that failure was metrics-only —
  // invisible in the host log. A registry notification has no return
  // channel, so the manager reports it through the encoded sink here
  // (the same unlock-before-callback channel as onEncoderError). The
  // app layer surfaces it as the structured WARN event
  // capture.resume_failed (window identity + typed error token —
  // capture.share_failed conventions). `error` is the typed start
  // failure (e.g. ConsentRequired, SourceClosed, InternalError). A
  // sink without a logging need ignores it (default no-op) — existing
  // sinks are unaffected (the RW-H-023 onWindowReleased pattern).
  virtual void onSurfaceResumeFailed(const std::string& window_id,
                                     CaptureError error) {}
  // HI-BOX-ENC-FIX (H-MEDIA): the manager's encoder start() FAILED —
  // the session start is aborted with CaptureError::InternalError
  // (encoder-first ordering: this fires BEFORE the surface/consent
  // gate, so an encoder failure is the blocker, not a missing consent).
  // `detail` is the encoder's per-candidate failure string
  // (IVideoEncoder::lastStartDetail, e.g. "avc_dx12:
  // d3d12_create_device_failed 0x80004002; qsv: start_of_stream
  // 0x..."). The app layer surfaces it as the structured WARN event
  // capture.encoder_start_failed (window identity + detail — the
  // capture.share_failed conventions), immediately preceding the
  // share-failure line: before this hook the detail was stderr-only
  // (the MFT selection/adoption console lines) and the file log
  // carried only reason="internal_error" — a run was NOT diagnosable
  // from host.log alone. A sink without a logging need ignores it
  // (default no-op) — existing sinks are unaffected (the
  // onWindowReleased / onSurfaceResumeFailed pattern).
  virtual void onEncoderStartFailed(const std::string& window_id,
                                    const std::string& detail) {}
  // HI-BOX-NO-VIDEO-FIX (H-FOUND, Fix 3/4): the manager's REGISTRY-
  // DRIVEN start (the AutoStart/Recreate path in onRegistryNotification)
  // completed with `error`. Before this hook the returned CaptureError
  // was DISCARDED — a failed auto-start (e.g. the zero-geometry guard)
  // left no log line at all, so "tracked-but-uncorrelated",
  // "auto-start-failed" and "running" were indistinguishable in
  // host.log. `error == CaptureError::None` = the session started
  // (the app layer logs the INFO success line; otherwise the WARN
  // failure line). Recreate rides the same hook (the same discarded
  // call site). A sink without a logging need ignores it (default
  // no-op) — existing sinks are unaffected (the onSurfaceResumeFailed
  // pattern).
  virtual void onAutoStartResult(const std::string& window_id,
                                 CaptureError error) {}
  // HI-BOX-NO-VIDEO-FIX (H-MEDIA, Fix 7): the per-session encoder
  // ADOPTION. `encoder` is the friendly name of the adopted MFT;
  // `fallback_detail` carries the per-candidate failure detail of the
  // candidates tried and rejected BEFORE the adopted one ("" when the
  // first preference won). Before this hook the selection was
  // stderr-only ("[h264-enc] selected=...") and the file log could not
  // say WHICH encoder a session adopted or why — the app layer logs
  // it as the structured INFO event capture.encoder_selected (window
  // identity + encoder name + short tokens; never payload or OS text).
  // Fires once per session start; a sink without a logging need
  // ignores it (default no-op).
  virtual void onEncoderAdopted(const std::string& window_id,
                                const std::string& encoder,
                                const std::string& fallback_detail) {}
  // HI-BOX-WEDGE-ENCODER-FIX (H-FOUND, #3): the encoder's output
  // RESUMED after an encoder_stalled report (the manager's mid-stream
  // watchdog fired, the proactive recycle produced a fresh encoder
  // generation, and encoded frames are flowing again). The stall
  // itself rides the established error channel
  // (onEncoderError reason="encoder_stalled" -> the app layer's WARN
  // capture.encoded_error); this hook closes the loop for monitoring
  // (the app layer logs the INFO event capture.encoder_recovered).
  // Fires at most once per stall episode (re-arms on the next stall
  // report). A sink without a logging need ignores it (default no-op —
  // the onEncoderAdopted pattern).
  virtual void onEncoderRecovered(const std::string& window_id) {}
  // HI-BOX-CLOSE-FREEZE-PHASE3 (H-FOUND): a FULL encoder recycle
  // completed (drain + EOS + fresh MFT generation — the paced
  // wrapper's recycle() chokepoint, which covers EVERY recycle path).
  // Before this hook the ~20 per-start "[h264-enc] selected=.../smoke ok"
  // stderr pairs of the 2026-12-10 run had NO structured host.log
  // counterpart (the adoption report is gated to once per session — the
  // later batches re-adopt silently), so encoder churn could not be
  // correlated with the transient delivery bursts from host.log alone.
  // The app layer logs the INFO event capture.encoder_recycled
  // (window identity + short tokens only — never payload or OS text).
  // Fires once per recycle() call on the encoder worker thread (the
  // sink-callback thread contract). A sink without a logging need
  // ignores it (default no-op — the onEncoderRecovered pattern).
  //
  // P1 (delivery-layer gap-episode fix, D1a CONFIRMED 2026-12-16):
  // `trigger` attributes the recycle's CAUSE so the exhaustion
  // accounting and the log can tell the paths apart: "meerror" (the
  // backend reported an MFT-level MEError — the instance was unusable;
  // failure class), "other" (an MFT C++ exception unwound the
  // encode/pump path — failure class), "recreate" (the async/hardware
  // batch envelope re-establishing by design — NOT failure class; the
  // only trigger that does NOT consume the exhaustion budget), and
  // the FORENSIC values "gap_keyframe" / "stall" — which MUST NOT fire
  // post-P1 (a gap-episode keyframe request resolves IN-STREAM now —
  // see onKeyframeRequested; a stall recycle is accounted where it
  // happens, in checkEncoderStall). Pre-P1 every recycle fired this
  // hook unattributed and the gap-episode path recycled (the
  // 2026-12-10 storm: ~25 full MFT recycles/min on a HEALTHY share).
  virtual void onEncoderRecycled(const std::string& window_id,
                                 const std::string& trigger) {}
  // P1 (delivery-layer gap-episode fix): a keyframe request ARRIVED
  // at the encoder with data in flight — the gap-episode entry point
  // (the MediaServer gap hook routes here through the manager). The
  // request resolves IN-STREAM (the wrapper delegates to the backend:
  // ICodecAPI ForceKeyFrame preferred, COMMAND_FLUSH fallback —
  // probe-verified 2026-12-16); it does NOT recycle. `requests` is
  // the session-cumulative count of such arrivals (the coalesced-
  // request counter the wrapper keeps); `frame_seq` is the wrapper's
  // stream high-water mark (last assigned seq + 1 — the seq domain
  // the MediaServer gap-drop judges; `last_sent` lives in the media
  // layer and is not available at this seam). Structured
  // observability only: the app layer logs capture.keyframe_requested
  // (window identity + counts only — never payload or window
  // contents). Default no-op (the onEncoderRecovered pattern).
  virtual void onKeyframeRequested(const std::string& window_id,
                                   uint64_t requests,
                                   uint64_t frame_seq) {}
  // P1: the in-stream keyframe REQUEST RESULT for that arrival — the
  // mechanism the backend applied: "codecapi" (ICodecAPI::SetValue
  // ForceKeyFrame — the P1 preferred path), "flush" (the COMMAND_FLUSH
  // fallback), "fresh" (the stream was fresh — the first output is an
  // IDR anyway, request skipped), "unavailable" (no mechanism
  // applied), or "contained" (the wrapper contained an exception from
  // the inner call — it NEVER falls back to recycle). The app layer
  // logs capture.keyframe_instream. Default no-op.
  virtual void onKeyframeInstream(const std::string& window_id,
                                  const std::string& result) {}
};

// Portable video encoder seam — ONE INSTANCE PER CAPTURE SESSION
// (FR-04: independent video stream per window). Created via
// IVideoEncoderFactory; the pipeline requests IDR (requestKeyframe)
// at session start, after every recreation (size change / source
// restart), and after minimize-resume.
class IVideoEncoder {
 public:
  virtual ~IVideoEncoder() = default;
  // Initialize for the surface geometry. `fps_hint` is a static hint
  // only (client-driven dynamic FPS policy is FR-09, a later task).
  // Returns false on failure (the pipeline treats the session as failed
  // and reports it).
  virtual bool start(uint32_t width, uint32_t height, uint32_t fps_hint) = 0;
  // HI-BOX-ENC-FIX (H-MEDIA): the per-candidate failure detail
  // accumulated by the LAST start() attempt (e.g. "avc_dx12:
  // d3d12_create_device_failed 0x80004002; qsv: start_of_stream
  // 0x..." — short structured tokens, never payload or OS error text).
  // The pipeline reads it right after a failed start() and surfaces it
  // through IEncodedFrameConsumer::onEncoderStartFailed (the host file
  // log — before this accessor the detail was stderr-only). Empty
  // after a successful start; backends without a detail channel
  // return "" (default).
  virtual std::string lastStartDetail() const { return {}; }
  // Encode one source frame; 0..N encoded frames are pushed to the sink
  // given at construction (B-frames may reorder). Returns false on
  // failure (the pipeline counts the error and keeps the session alive).
  virtual bool encodeFrame(const CapturedFrame& frame) = 0;
  // HI-BOX-NO-VIDEO-FIX-V4 (Fix 2, H-FOUND, 2026-12-07): bounded idle
  // pump. The capture manager's worker calls this when the frame gate
  // is EMPTY and the session is not stopping, so outputs an encoder is
  // still holding reach the sink WITHOUT requiring a subsequent feed.
  // THE GAP (live DIAG 2026-12-07): the in-box MFT delivers a fed
  // frame's access unit only when the encoder is PUMPED — encodeFrame
  // (ProcessInput) alone delivers nothing. Pre-fix the worker waited
  // INDEFINITELY on an empty gate, so a SPARSE stream (one frame, then
  // silence — the production signature: 1 frame fed over 25.8 min)
  // held its IDR inside the MFT until teardown: zero packets sent,
  // client Decode 0.0 fps blank. `timeout_ms` bounds the pump.
  // CALL-SITE CONTRACT (both halves are load-bearing):
  //  * the manager WORKER thread — the only thread allowed to touch an
  //    encoder (HI-BOX-ENCODE-CRASH-FIX invariant);
  //  * never concurrently with encodeFrame — a pull WHILE feeding
  //    hard-faults the in-box MFT (SEH 0xc0000005, measured
  //    2026-11-28); the worker's control flow runs the pump only after
  //    encodeFrame returned (pure pump, the measured-safe pattern).
  // Backends with no in-flight state do nothing (default no-op — the
  // onWindowReleased/onSurfaceResumeFailed pattern; existing fakes and
  // backends are unaffected).
  virtual void pumpOutputs(uint32_t /*timeout_ms*/) {}
  // Force an IDR in the next encoded output.
  virtual void requestKeyframe() = 0;
  // Flush and release codec state. Idempotent; safe after a failed start.
  virtual void stop() = 0;
};

// Factory for per-session encoder instances (dependency injection;
// tests use a deterministic fake, the app layer will use the real
// backend).
class IVideoEncoderFactory {
 public:
  virtual ~IVideoEncoderFactory() = default;
  virtual std::unique_ptr<IVideoEncoder> create(const std::string& window_id,
                                                IEncodedFrameConsumer& sink) = 0;
};

}  // namespace remotewindows::core

#endif  // RWH_CORE_CAPTURE_ENCODER_HPP
