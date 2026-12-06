// HI-BOX-NO-VIDEO-FIX (H-MEDIA): the PURE encoder-candidate selection
// rules — the name filter, preference order, and smoke-decision logic
// extracted from win32/video/h264_encoder_mf.cpp so they are testable
// portably (the same decomposition as core/encoder_fallback.hpp).
//
// Background (the 2026-12-06 "no video" DIAG): the production MFT
// backend kept ONLY candidates whose friendly name contained "Microsoft
// AVC" or "Quick Sync". A third activatable in-box candidate ("H264
// Encoder MFT") was therefore NEVER tried, and a candidate that starts
// with S_OK but produces no output (the measured dead QSV state on the
// dev PC) was adopted on S_OK alone — a session that looked "running"
// while emitting ~0 fps. The rules below broaden the candidate set
// (any non-NVIDIA H.264 encoder MFT) and keep the measured preference
// order (Microsoft AVC DX12 first, Intel Quick Sync second, the rest
// in enumeration order as additional fallbacks).
//
// Header-only and Win32-free by design: the backend (.cpp) applies
// these rules to MFT_ENUM results; the portable test suite pins them.

#ifndef RWH_CORE_ENCODER_CANDIDATES_HPP
#define RWH_CORE_ENCODER_CANDIDATES_HPP

#include <string>
#include <vector>

namespace remotewindows::core {

// A candidate the enumeration must NOT keep. Measured 2026-11-28 on
// the dev PC (RTX 5080, Win11 26H2): the NVIDIA H.264 MFT activates
// and negotiates but rejects system-memory NV12 input
// (MF_E_UNSUPPORTED_D3D_TYPE) after START_OF_STREAM, and releasing it
// after that sequence crashes the host process (unpreventable from
// client code). Fatal AND non-functional here — skipped by name.
inline bool isSkippedEncoderCandidate(const std::string& name) {
  return name.find("NVIDIA H.264") != std::string::npos;
}

// Kept-candidate rule: every enumerated H.264 encoder MFT except the
// skipped ones (HI-BOX-NO-VIDEO-FIX Fix 5 — the previous filter also
// dropped every other activatable candidate, e.g. "H264 Encoder MFT",
// so a working third fallback could never be reached).
inline bool isKeptEncoderCandidate(const std::string& name) {
  return !isSkippedEncoderCandidate(name);
}

// Short structured label for the per-candidate attempt log/detail
// (the decideEncoderFallback "label: detail" convention — never OS
// error text or payload).
inline std::string encoderCandidateLabel(const std::string& name) {
  if (name.find("Microsoft AVC") != std::string::npos) return "avc_dx12";
  if (name.find("Quick Sync") != std::string::npos) return "qsv";
  return "h264_other";
}

// Preference order over the kept candidates (indices into the
// enumeration order): Microsoft AVC DX12 first, Intel Quick Sync
// second, then every other kept candidate in enumeration order
// (HI-BOX-NO-VIDEO-FIX Fix 5 — the additional fallbacks; the existing
// preference order is unchanged).
inline std::vector<int> encoderCandidatePreference(
    const std::vector<std::string>& names) {
  std::vector<int> pref;
  for (size_t i = 0; i < names.size(); i++) {
    if (names[i].find("Microsoft AVC") != std::string::npos)
      pref.push_back(static_cast<int>(i));
  }
  for (size_t i = 0; i < names.size(); i++) {
    if (names[i].find("Quick Sync") != std::string::npos)
      pref.push_back(static_cast<int>(i));
  }
  for (size_t i = 0; i < names.size(); i++) {
    const bool is_avc = names[i].find("Microsoft AVC") != std::string::npos;
    const bool is_qsv = names[i].find("Quick Sync") != std::string::npos;
    if (!is_avc && !is_qsv) pref.push_back(static_cast<int>(i));
  }
  return pref;
}

// True when a candidate MUST run the throwaway behavior smoke before
// adoption (HI-BOX-NO-VIDEO-FIX Fix 6 — dead-encoder detection). The
// measured 2026-12-01 exception applies to "Microsoft AVC DX12" ONLY:
// the SECOND MFT instance of that MFT type faults in SetInputType
// (0xc0000005) when the throwaway smoke instance was RELEASED before
// it — the production MFT must be the first "Microsoft AVC DX12"
// instance in the process, so no smoke runs for it. Every other kept
// candidate is smoked on a fresh disposable instance (leaked, never
// released — the released-predecessor condition the measured fault
// requires; see the .cpp leak model).
inline bool candidateNeedsBehaviorSmoke(const std::string& name) {
  return name.find("Microsoft AVC") == std::string::npos;
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_ENCODER_CANDIDATES_HPP