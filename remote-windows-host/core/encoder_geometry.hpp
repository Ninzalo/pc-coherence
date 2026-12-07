#ifndef RWH_CORE_ENCODER_GEOMETRY_HPP
#define RWH_CORE_ENCODER_GEOMETRY_HPP

// HI-BOX-NO-VIDEO-FIX-V3 (Fix 3, H-MEDIA, 2026-12-07): encoder geometry
// normalization — the portable, unit-testable decision behind the Win32
// MFT backend's media-type construction.
//
// THE BUG (live DIAG 2026-12-07, image 659e81ff): the UGREEN main's
// visible rect was 913x607 — ODD x ODD. The raw window geometry flowed
// unnormalized into the MFT media types (MF_MT_FRAME_SIZE /
// MF_MT_DEFAULT_STRIDE in win32/video/h264_encoder_mf.cpp setupMft),
// and the in-box 4:2:0 H.264 encoders REJECT odd geometry there:
//   * Microsoft AVC DX12:    negotiate_failed=C00D3702 (MF_E_OUT_OF_RANGE)
//   * H264 Encoder MFT:      negotiate_failed=C00D36B4 (MF_E_INVALIDMEDIATYPE)
// while the SAME encoder binaries pass in isolation at even (synthetic)
// sizes (headless/interactive gates, 2026-12-07). 4:2:0 subsampling
// cannot represent an odd edge — the chroma planes have ceil(w/2) x
// ceil(h/2) samples — so the declared geometry must be EVEN.
//
// THE DECISION (house pattern, cf. core/encoder_fallback.hpp: factored
// out of the Win32-only MFT backend so it is unit-testable on macOS):
// PAD, never crop — the declared geometry is the input rounded UP to
// even (even_up), and the fed NV12 is padded to match (core/
// nv12_convert.hpp bgra_to_nv12_padded: at most a 1 px neutral edge on
// the right/bottom). Cropping would silently drop captured content and
// require row-slicing with stride care; padding is lossless, the strip
// is at most 1 px, and the declared media type then matches the ACTUAL
// fed buffers exactly.
//
// Alignment is 2 (the 4:2:0 chroma requirement) — NOT 16 (macroblock):
// no measured in-box MFT requires 16-alignment (the same binaries pass
// at even sizes that are not multiples of 16), so even is the
// codec-required minimum with the least deviation from the captured
// geometry.

#include <cstddef>
#include <cstdint>

namespace remotewindows::core {

// The encoder's declared geometry for a captured input geometry.
struct EncodeGeometry {
  uint32_t input_width = 0;   // the captured frame's width (as-is)
  uint32_t input_height = 0;
  uint32_t encode_width = 0;  // DECLARED to the MFT (even; >= input)
  uint32_t encode_height = 0;
};

// Round UP to the next even value (0 stays 0 — the caller's existing
// invalid_geometry guard owns the degenerate case; normalization must
// not paper over a zero geometry).
inline uint32_t even_up(uint32_t v) { return (v + 1u) & ~1u; }

// The normalization decision: input geometry -> declared encode
// geometry (pad mapping: declared >= input, declared even).
inline EncodeGeometry normalizeEncodeGeometry(uint32_t w, uint32_t h) {
  return EncodeGeometry{w, h, even_up(w), even_up(h)};
}

// The NV12 buffer size for a geometry: a w*h Y plane + ceil(w/2) x
// ceil(h/2) interleaved UV pairs (2 bytes each). Identical to the
// classic w*h*3/2 for EVEN geometry; strictly LARGER for odd geometry
// (the HI-BOX-ENCODE-CRASH-FIX-V2 0xC0000374 heap-corruption class —
// the classic formula under-allocated the chroma writes).
inline size_t nv12_buffer_size(uint32_t w, uint32_t h) {
  const size_t sw = w, sh = h;
  return sw * sh + ((sw + 1) / 2) * ((sh + 1) / 2) * 2;
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_ENCODER_GEOMETRY_HPP