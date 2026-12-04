// HI-BOX-ENC-FIX (H-MEDIA): the pure candidate-order / fallback DECISION
// of the H.264 encoder start path, factored out of the Win32-only MFT
// backend (win32/video/h264_encoder_mf.cpp) so it is unit-testable on
// macOS (tests/capture_pipeline_test.cpp). Header-only, like the other
// single testable decisions in core/ (core::explicitShareGate).
//
// ROOT CAUSE THIS DECOMPOSES (measured 2026-12-04, dev PC, live run):
// the backend keeps the in-box H.264 encoder candidates it can run (the
// NVIDIA MFT is skipped by name — see the backend header) and adopted
// the SINGLE name-chosen candidate ("Microsoft AVC" DX12 preferred,
// Intel "Quick Sync" fallback) with NO retry: its setup failure
// (D3D12CreateDevice failing after the 2026-12-04 reboot) hard-failed
// start() even though a second kept candidate existed. Every share
// therefore logged capture.share_failed reason="internal_error" with
// zero frames, and the per-candidate detail never reached the file log
// (stderr-only).
//
// The backend records one `EncoderCandidateAttempt` per tried candidate
// (in try order = preference order: "Microsoft AVC" first, "Quick Sync"
// second) and calls decideEncoderFallback(). The decision re-derives
// the loop's rule from those records: try each candidate AT MOST ONCE
// (no re-creation storms — and never a second "Microsoft AVC DX12" MFT
// instance in the process, which would hit the measured 0xc0000005
// double-instance fault in SetInputType), stop at the FIRST success;
// on exhaustion accumulate the per-candidate failure detail in try
// order ("label: detail; label: detail"). Outcomes recorded after the
// first success are unattempted (the loop stopped) and NOT consulted.

#ifndef RWH_CORE_ENCODER_FALLBACK_HPP
#define RWH_CORE_ENCODER_FALLBACK_HPP

#include <string>
#include <vector>

namespace remotewindows::core {

// One tried encoder candidate (the backend fills these per attempt).
struct EncoderCandidateAttempt {
  std::string label;  // short stable token for the detail string
                      // ("avc_dx12" / "qsv") — structured, never OS text
  bool ok = false;  // setup succeeded for this candidate
  std::string detail;  // failure token (consulted only when !ok; the
                       // backend sets one on every setup failure path)
};

// The fallback decision over the recorded attempts (in try order).
struct EncoderFallbackDecision {
  int adopted = -1;  // index into the attempts (the first success), or -1
  std::vector<int> attempted;  // indices in try order (the prefix up to
                               // and including the adopted candidate)
  // All-fail detail: "label: detail; label: detail" (empty iff a
  // candidate was adopted or no candidate was tried). An empty
  // per-candidate detail renders as "unknown" (defensive — the backend
  // sets a token on every setupMft failure path).
  std::string all_fail_detail;
};

// See the file header for the rule. Pure: no I/O, no allocation side
// effects beyond the returned strings.
inline EncoderFallbackDecision decideEncoderFallback(
    const std::vector<EncoderCandidateAttempt>& attempts) {
  EncoderFallbackDecision d;
  for (size_t i = 0; i < attempts.size(); ++i) {
    d.attempted.push_back(static_cast<int>(i));
    if (attempts[i].ok) {
      d.adopted = static_cast<int>(i);
      return d;  // the loop stops here: later entries are unattempted
    }
  }
  // Exhausted: accumulate the per-candidate failures in try order.
  for (size_t i = 0; i < attempts.size(); ++i) {
    if (i != 0) d.all_fail_detail += "; ";
    d.all_fail_detail += attempts[i].label + ": " +
                         (attempts[i].detail.empty() ? "unknown"
                                                     : attempts[i].detail);
  }
  return d;
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_ENCODER_FALLBACK_HPP
