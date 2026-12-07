#ifndef RWH_CORE_NV12_CONVERT_HPP
#define RWH_CORE_NV12_CONVERT_HPP

// HI-BOX-ENCODE-CRASH-FIX-V2 (H-MEDIA, 2026-12-06): BT.601 limited-range
// BGRA -> NV12 conversion for the in-box H.264 encoder MFT's input type.
//
// Extracted from win32/video/h264_encoder_mf.cpp (where it lived in an
// anonymous namespace) so the conversion — pure arithmetic with NO
// Win32/Media-Foundation dependency — is unit-testable on any host
// (tests/nv12_convert_test.cpp). The win32 encoder calls
// core::bgra_to_nv12; the win32 .cpp itself stays NOT RUN on macOS by
// design (AGENTS.md — the Windows runner is its compile gate).
//
// THE FIX (the 2026-12-06 rwh-host encode crash): the NV12 buffer used
// to be sized w*h*3/2, but the chroma loop below writes a UV pair for
// every even (py, px) — ceil(w/2)*ceil(h/2) pairs, 2 bytes each. For
// ODD width or height that is MORE than the w*h/2 bytes implied by the
// classic total, so the chroma writes ran past the end of the heap
// buffer => heap corruption => 0xC0000374 (STATUS_HEAP_CORRUPTION)
// detected at the next NV12 allocation on the capture worker. The
// dump-proven crash geometry was 937x661 (both odd): 800 bytes past
// the end per frame (AddressSanitizer heap-buffer-overflow). The buffer
// is now sized to the ACTUAL chroma footprint — identical to w*h*3/2
// for even geometry (a no-op for the common case), larger only for odd.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/capture_source.hpp"
#include "core/encoder_geometry.hpp"

namespace remotewindows::core {

// BT.601 limited-range BGRA -> NV12 (the MFT's input type).
inline std::vector<uint8_t> bgra_to_nv12(const CapturedFrame& f) {
  const uint32_t w = f.width, h = f.height;
  // NV12 (YUV 4:2:0 semi-planar): a w*h Y plane followed by an
  // interleaved UV plane. The chroma loop writes ceil(w/2)*ceil(h/2)
  // UV pairs (2 bytes each); the buffer is sized to that ACTUAL
  // footprint via the shared decision (== w*h*3/2 for even geometry;
  // see the file header for the crash this prevents).
  std::vector<uint8_t> nv12(nv12_buffer_size(w, h));
  const uint8_t* p = f.pixels.data();
  uint8_t* y = nv12.data();
  uint8_t* c = y + static_cast<size_t>(w) * h;
  for (uint32_t py = 0; py < h; py++) {
    for (uint32_t px = 0; px < w; px++) {
      const uint32_t B = p[0], G = p[1], R = p[2];
      p += 4;
      y[px] = static_cast<uint8_t>(
          std::min<uint32_t>(235u,
                             std::max<uint32_t>(16u,
                                                16u + (66 * R + 129 * G +
                                                       25 * B) >>
                                                           8)));
      if ((py & 1u) == 0 && (px & 1u) == 0) {
        const int r = static_cast<int>(R), g = static_cast<int>(G),
                  b = static_cast<int>(B);
        c[0] = static_cast<uint8_t>(
            std::min<uint32_t>(255u,
                               std::max<uint32_t>(0u,
                                                  128u + (uint32_t)((-38 * r -
                                                                      74 * g +
                                                                      112 * b) >>
                                                                    8))));
        c[1] = static_cast<uint8_t>(
            std::min<uint32_t>(255u,
                               std::max<uint32_t>(
                                   0u,
                                   128u + (uint32_t)((112 * r - 94 * g -
                                                      18 * b) >>
                                                    8))));
        c += 2;
      }
    }
    y += w;
  }
  return nv12;
}

// HI-BOX-NO-VIDEO-FIX-V3 (Fix 3): BGRA -> NV12 padded to the DECLARED
// encode geometry (dst_w x dst_h — the even, normalized dims the MFT
// media type declares). CONTRACT: dst dims must be EVEN and >= the
// frame's dims (the encoder guarantees this via core/
// normalizeEncodeGeometry). The source region lands in the top-left;
// the padded edge (at most 1 px right/bottom) is limited-range NEUTRAL
// (Y=16, UV=128) — studio black, deterministic and testable. The chroma
// plane is unaffected by even-up padding (ceil(w/2) absorbs the +1), so
// it is copied as-is.
inline std::vector<uint8_t> bgra_to_nv12_padded(const CapturedFrame& f,
                                                uint32_t dst_w,
                                                uint32_t dst_h) {
  const uint32_t fw = f.width, fh = f.height;
  const std::vector<uint8_t> src = bgra_to_nv12(f);  // tight fw x fh
  std::vector<uint8_t> dst(nv12_buffer_size(dst_w, dst_h));
  // Limited-range neutral fill (Y=16, UV=128): the padded edge is at
  // most 1 px — neutral reads as a studio-black border, never as
  // corruption; deterministic and testable.
  uint8_t* dy = dst.data();
  uint8_t* duv = dy + static_cast<size_t>(dst_w) * dst_h;
  std::fill(dy, duv, 16);
  std::fill(duv,
            duv + ((static_cast<size_t>(dst_w) + 1) / 2) *
                      ((static_cast<size_t>(dst_h) + 1) / 2) * 2,
            128);
  // Luma: the source region into the top-left, dst row stride.
  const uint8_t* sy = src.data();
  for (uint32_t y = 0; y < fh; y++) {
    std::copy_n(sy + static_cast<size_t>(y) * fw, fw,
                dy + static_cast<size_t>(y) * dst_w);
  }
  // Chroma: interleaved UV rows (2*ceil(fw/2) bytes per chroma row in
  // the source; dst_w bytes per chroma row in the destination — dst_w
  // is even by contract, so 2*ceil(dst_w/2) == dst_w).
  const size_t cw = (static_cast<size_t>(fw) + 1) / 2;
  const size_t ch = (static_cast<size_t>(fh) + 1) / 2;
  const uint8_t* suv = src.data() + static_cast<size_t>(fw) * fh;
  for (size_t cy = 0; cy < ch; cy++) {
    std::copy_n(suv + cy * 2 * cw, 2 * cw, duv + cy * dst_w);
  }
  return dst;
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_NV12_CONVERT_HPP