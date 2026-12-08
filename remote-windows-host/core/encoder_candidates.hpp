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
// (any non-NVIDIA H.264 encoder MFT) and — as of HI-BOX-NO-VIDEO-FIX-V5
// (2026-12-08) — prefer the in-box SOFTWARE "H264 Encoder MFT" first
// (measured stable on the dev PC where the hardware candidates are
// broken), then Microsoft AVC DX12, then Intel Quick Sync, then the
// rest in enumeration order as additional fallbacks.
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

// HI-BOX-NO-VIDEO-FIX-V5 (2026-12-08): SOFTWARE-FIRST preference.
// Measured on DESKTOP-PC (Win11 Pro 26H2 build 26300.10075 Insider +
// NVIDIA RTX 5080 driver 32.0.16.2147): the hardware candidates are
// broken on this platform — "Microsoft AVC DX12 Encoder" cannot be
// adopted on a clean boot (negotiate_failed=80004005 E_FAIL; a
// standalone probe fails SetInputType with 0xC00D36B4) and dies
// mid-stream when it can be adopted (encode_failed 0x887A0005
// DXGI_ERROR_DEVICE_REMOVED -> D3D12CreateDevice 0x887A0020
// permanent); Intel QSV fails the behavior smoke (smoke_queue_full);
// the NVIDIA MFT is skipped by name (measured-fatal). The in-box
// SOFTWARE "H264 Encoder MFT" (mfh264enc.dll, CPU-only) sustained
// 30.16 fps @466x538 for 120 s AND 30.11 fps @1920x1080 for 90 s
// with zero backpressure and flat memory (C:\rwh\diag\enc_probe.cpp
// sus mode, 2026-12-08). Preference: software first, then Microsoft
// AVC, then Quick Sync, then every other kept candidate in
// enumeration order — the hardware candidates remain as
// behavior-smoke-gated fallbacks for platforms where they work.
inline bool isSoftwareEncoderCandidate(const std::string& name) {
  return name.find("H264 Encoder MFT") != std::string::npos;
}

// Short structured label for the per-candidate attempt log/detail
// (the decideEncoderFallback "label: detail" convention — never OS
// error text or payload).
inline std::string encoderCandidateLabel(const std::string& name) {
  if (name.find("Microsoft AVC") != std::string::npos) return "avc_dx12";
  if (name.find("Quick Sync") != std::string::npos) return "qsv";
  // HI-BOX-NO-VIDEO-FIX-V5: the in-box software encoder gets its own
  // label — it is the PREFERRED candidate and the fallback detail
  // that reaches host.log must name it distinctly from an unknown
  // "h264_other" encoder.
  if (isSoftwareEncoderCandidate(name)) return "h264_software";
  return "h264_other";
}

// Preference order over the kept candidates (indices into the
// enumeration order): the in-box SOFTWARE "H264 Encoder MFT" first
// (HI-BOX-NO-VIDEO-FIX-V5 — measured stable where the hardware
// candidates are broken on this platform), then Microsoft AVC DX12,
// then Intel Quick Sync, then every other kept candidate in
// enumeration order (HI-BOX-NO-VIDEO-FIX Fix 5 — the additional
// fallbacks).
inline std::vector<int> encoderCandidatePreference(
    const std::vector<std::string>& names) {
  std::vector<int> pref;
  for (size_t i = 0; i < names.size(); i++) {
    if (isSoftwareEncoderCandidate(names[i]))
      pref.push_back(static_cast<int>(i));
  }
  for (size_t i = 0; i < names.size(); i++) {
    if (names[i].find("Microsoft AVC") != std::string::npos)
      pref.push_back(static_cast<int>(i));
  }
  for (size_t i = 0; i < names.size(); i++) {
    if (names[i].find("Quick Sync") != std::string::npos)
      pref.push_back(static_cast<int>(i));
  }
  for (size_t i = 0; i < names.size(); i++) {
    const bool is_sw = isSoftwareEncoderCandidate(names[i]);
    const bool is_avc = names[i].find("Microsoft AVC") != std::string::npos;
    const bool is_qsv = names[i].find("Quick Sync") != std::string::npos;
    if (!is_sw && !is_avc && !is_qsv) pref.push_back(static_cast<int>(i));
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