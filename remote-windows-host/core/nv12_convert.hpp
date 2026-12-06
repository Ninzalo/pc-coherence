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

namespace remotewindows::core {

// BT.601 limited-range BGRA -> NV12 (the MFT's input type).
inline std::vector<uint8_t> bgra_to_nv12(const CapturedFrame& f) {
  const uint32_t w = f.width, h = f.height;
  // NV12 (YUV 4:2:0 semi-planar): a w*h Y plane followed by an
  // interleaved UV plane. The chroma loop writes ceil(w/2)*ceil(h/2)
  // UV pairs (2 bytes each); size the buffer to that ACTUAL footprint
  // (== w*h*3/2 for even geometry; see the file header for the crash
  // this fixes). static_cast<size_t> before the multiply so large
  // odd geometries cannot overflow a 32-bit intermediate.
  const size_t cw = (static_cast<size_t>(w) + 1) / 2;  // ceil(w/2)
  const size_t ch = (static_cast<size_t>(h) + 1) / 2;  // ceil(h/2)
  std::vector<uint8_t> nv12(static_cast<size_t>(w) * h + cw * ch * 2);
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

}  // namespace remotewindows::core

#endif  // RWH_CORE_NV12_CONVERT_HPP