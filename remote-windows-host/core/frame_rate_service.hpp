
#ifndef RWH_CORE_FRAME_RATE_SERVICE_HPP
#define RWH_CORE_FRAME_RATE_SERVICE_HPP

// RW-H-021 (H-MEDIA, plan FR-06 "Dynamic Frame Rate" — host half): the
// portable per-window FPS policy + push-loop pacer.
//
// FR-06: the display rate is changeable, the policy is PER-WINDOW, and
// the MEASURED (actual) FPS is available. The Client computes the target
// and sends a frame_rate_request (protocol v0.1.0 `FrameRateRequest` —
// window_id + target_fps [0..240, 0 = paused] + reason); the Host
// answers a typed `stream_status` (state + actual_fps + error_code —
// the v0.1.0 result kind for this request). There is NO dedicated
// frame_rate_ack message and NO FRAME_RATE Capability in the v0.1.0
// enum, so neither is added here (no protocol change — see
// docs/STATUS.md).
//
// PER-WINDOW POLICY: each window (the main window + every auto-shared
// auxiliary window, each with its own capture/encode path, RW-H-011/014)
// has an INDEPENDENT target FPS keyed by window_id. The policy is
// enforced in the PUSH-LOOP (frame drop), NOT the WGC capture: WGC stays
// event-driven at the display refresh rate (the capture cadence is NOT
// changed); the pacer drops/skips encoded access units (AUs) so the
// EMITTED rate hits the per-window target.
//
// PACING (the push-loop frame drop — core/frame_rate_service.cpp):
//   * target 0 = paused: no AU is emitted (the encoder keeps running; a
//     resume re-establishes a fresh IDR).
//   * KEYFRAMES ARE RETAINED (always emitted): they are the decoder's
//     resync points — dropping them would break decode after any drop.
//     Retaining keyframes also guarantees the "never drop the first
//     keyframe of a re-sync" rule (a re-sync's first frame is an IDR).
//   * NON-KEYFRAMES are paced to the target interval (1e6/target us):
//     an AU is emitted only when its timestamp is at/after the last
//     emit + interval; otherwise it is dropped (counted). A target at
//     or above the capture rate emits every AU; a lower target drops
//     AUs to hit the target. A non-keyframe arriving before a re-sync
//     keyframe is dropped (undecodable without the IDR).
//
// MEASURED FPS: the ACTUAL emitted AU rate (NOT the target) over a
// rolling window — if the source produces 30 fps and the target is 60,
// the measured is 30. Reported via stream_status.actual_fps (the
// frame_rate_ack's measured field; no new protocol type).
//
// PORTABLE: no platform headers. Target resolution uses the live
// WindowRegistry (window_id -> record; unknown -> typed not_found, never
// a wild handle — the same resolution the resize/window-action services
// use, RW-H-020/019). The Win32 MF encode path feeds this pacer in
// production (app/AppController.cpp); tests use a fake capture + fake
// encoder driving push() with a simulated clock (no real WGC, no real
// encode).

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>

#include "core/capture_encoder.hpp"
#include "core/protocol_types.hpp"
#include "core/window_registry.hpp"

namespace remotewindows::core {

// The wire bounds for target_fps (protocol v0.1.0 validation,
// fps_out_of_range): 0 = paused, 1..240 = frames per second.
inline constexpr uint32_t kFrameRateMinFps = 0;
inline constexpr uint32_t kFrameRateMaxFps = 240;

// A freshly-registered window with no client request yet paces to this
// default: at/above any realistic display refresh rate, so every AU is
// emitted (measured = the source rate) until the Client sets a target.
inline constexpr uint32_t kFrameRateDefaultFps = kFrameRateMaxFps;

// Typed outcome of a frame_rate_request (maps to stream_status.state +
// error_code). The stream_status result kind carries state + actual_fps
// + error_code (v0.1.0 has no dedicated frame_rate_ack message).
enum class FrameRateResult {
  Applied,         // ok: the per-window target is set; stream running
  NotPaired,       // unpaired -> denied (PROTOCOL §6; nothing applied)
  InvalidFps,      // target outside [0, kFrameRateMaxFps] -> nothing applied
  NotFound,        // window_id unknown to the registry -> nothing applied
  NotImplemented,  // no service injected -> legacy placeholder
};

// The portable per-window FPS policy + push-loop pacer.
//
// Thread-safe: every public method may be called from any thread (the
// per-connection signaling workers set targets through handle(); the
// per-window capture workers feed the pacer through push(); a periodic
// status reader asks for measuredFps()). `registry` (may be null) must
// outlive the service; it resolves window_id -> record for target
// validation (unknown -> typed not_found). A null registry makes
// handle() report not_found (nothing can be resolved); push() still
// paces already-registered windows.
class FrameRateService {
 public:
  struct Config {
    // The wire bound for target_fps (protocol v0.1.0: 0..240).
    uint32_t max_fps;
    // Rolling window for the measured (actual) emitted FPS.
    uint64_t measured_window_us;
    // The target a freshly-registered window paces to before any
    // client request (at/above the display refresh -> every AU).
    uint32_t default_fps;
    // Defaults live in the constructor, not in member initializers:
    // an in-class default argument (Config config = {} below) cannot
    // see NSDMIs of a nested type (complete-class context — the same
    // trap WindowResizeService::Config documents).
    Config()
        : max_fps(kFrameRateMaxFps), measured_window_us(2'000'000),
          default_fps(kFrameRateDefaultFps) {}
  };

  explicit FrameRateService(const WindowRegistry* registry = nullptr,
                            Config config = {});

  // Handle one client frame_rate_request. `paired` mirrors the caller
  // session's pairing state (PROTOCOL §6: pairing IS the authorization
  // — an unpaired request is DENIED and NOTHING is applied). `now_us` is
  // a monotonic timestamp (stamps the target change). Returns the typed
  // stream_status to send back (window_id echoed; on Applied,
  // actual_fps = the current MEASURED rate — the real emitted rate, NOT
  // the requested target):
  //   Applied        -> state RUNNING, error_code "" (empty)
  //   NotPaired      -> state ERROR,   error_code "not_paired"
  //   InvalidFps     -> state ERROR,   error_code "invalid_fps" (target
  //                     outside [0, max_fps]; the wire validation already
  //                     drops target > 240 — this is defensive for direct
  //                     calls)
  //   NotFound       -> state ERROR,   error_code "not_found" (the
  //                     window_id is unknown to the registry — nothing is
  //                     applied, never a wild handle)
  //   NotImplemented -> state ERROR,   error_code "not_implemented" (no
  //                     service injected — legacy placeholder)
  protocol::StreamStatus handle(const protocol::FrameRateRequest& req,
                                bool paired, uint64_t now_us);

  // The push-loop call: pace ONE encoded AU for its window. Returns true
  // iff the AU should be EMITTED (not dropped) — see the file header for
  // the drop/retain rules (paused -> drop; keyframe -> always retain;
  // non-keyframe -> paced to the target interval). `now_us` is a
  // monotonic timestamp. Updates the window's measured (emitted) rate.
  // A window that is not registered yet is paced to the default (every
  // AU emitted) until a target is set.
  bool push(const EncodedFrame& frame, uint64_t now_us);

  // The ACTUAL emitted FPS (NOT the target) over the rolling window.
  // 0.0 for an unknown window or a window that has emitted nothing.
  double measuredFps(const std::string& window_id, uint64_t now_us) const;

  // The currently-applied target FPS (0 = paused; the default for a
  // registered-but-unset window; 0 for an unregistered window).
  uint32_t targetFps(const std::string& window_id) const;

  // HI-BOX-VIDEO-FIX (H-MEDIA): true when a pacer entry exists for
  // window_id (the window was registered or already produced an AU).
  // Distinguishes "no policy info yet" (targetFps()==0 for a freshly
  // shared window that has delivered zero frames — the periodic
  // frame-request cadence maps this to the default) from an explicit
  // client pause (an entry exists with target 0 — the cadence stays
  // off).
  bool hasPacerEntry(const std::string& window_id) const;

  // True when window_id resolves against the live registry (the
  // "known window" check behind the typed not_found).
  bool isKnown(const std::string& window_id) const;

  // Register a window for the FPS policy (the capture/encode path calls
  // this when a window starts being shared). Idempotent; a fresh window
  // paces to the default (every AU emitted) until a target is set.
  void registerWindow(const std::string& window_id, uint64_t now_us);
  // Remove a window's policy + pacer state (the window is no longer
  // shared). Returns false if it was not registered.
  bool unregisterWindow(const std::string& window_id);

  // Mark a re-sync point (error recovery / minimize-resume / a stream
  // (re)start): the next EMITTED AU must be a keyframe. Cheap; idempotent.
  void markResync(const std::string& window_id, uint64_t now_us);

  // Diagnostics (structured counters only — never payload content).
  uint64_t emitted(const std::string& window_id) const;
  uint64_t dropped(const std::string& window_id) const;
  uint64_t keyframesEmitted(const std::string& window_id) const;
  size_t windowCount() const;

 private:
  struct WindowPace {
    uint32_t target_fps = kFrameRateDefaultFps;  // 0 = paused
    // The IDEAL next-emit time (a phase accumulator in microseconds — a
    // double so the interval 1e6/target is not biased by integer
    // truncation). A frame is emitted (when not a keyframe) when its
    // timestamp reaches next_emit_us; emitting advances it by the
    // interval (drift-corrected pacing). A keyframe resets it to
    // now + interval (the keyframe is the emitted frame).
    double next_emit_us = 0.0;
    // The next EMITTED AU must be a keyframe (fresh stream start /
    // re-sync). Set on register + markResync; cleared by the first
    // emitted keyframe.
    bool awaiting_resync_keyframe = true;
    // Emit timestamps within the measured window (pruned on access).
    std::deque<uint64_t> emit_times;
    uint64_t emitted = 0;
    uint64_t dropped = 0;
    uint64_t keyframes_emitted = 0;
  };

  // Create-or-fetch the pacer entry for window_id (caller holds mu_).
  WindowPace& paceLocked(const std::string& window_id);
  // Prune emit_times to the measured window (caller holds mu_).
  void pruneLocked(WindowPace& p, uint64_t now_us) const;
  // Record an emit + update the rolling window (caller holds mu_).
  void recordEmitLocked(WindowPace& p, uint64_t now_us);
  // The measured rate for a present entry (caller holds mu_).
  double measuredFpsLocked(WindowPace& p, uint64_t now_us) const;
  // Ensure the entry + apply the target (caller holds mu_).
  void applyTargetLocked(const std::string& window_id, uint32_t target_fps,
                         uint64_t now_us);

  const WindowRegistry* registry_;
  Config config_;
  mutable std::mutex mu_;
  std::map<std::string, WindowPace> windows_;
};

}  // namespace remotewindows::core

#endif  // RWH_CORE_FRAME_RATE_SERVICE_HPP
