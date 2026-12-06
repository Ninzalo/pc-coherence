// HI-BOX-ENCODE-CRASH-FIX-V2 (H-MEDIA): portable regression test for the
// NV12 conversion buffer sizing (core/nv12_convert.hpp).
//
// THE BUG (2026-12-06 rwh-host encode crash): bgra_to_nv12 sized the
// NV12 buffer w*h*3/2, but the chroma loop writes ceil(w/2)*ceil(h/2)
// interleaved UV pairs (2 bytes each). For ODD width or height that is
// MORE than w*h/2, so the chroma writes ran past the end of the heap
// buffer -> heap corruption -> 0xC0000374 (STATUS_HEAP_CORRUPTION,
// ntdll+0x112FC5) detected at the next NV12 allocation on the per-session
// capture worker. The dump-proven encoded geometry was 937x661 (both
// odd): 800 bytes past the end per frame (AddressSanitizer
// heap-buffer-overflow, WRITE of size 1). These tests pin the buffer
// size for even AND odd geometry so the overflow cannot regress.
//
// PORTABLE: the conversion is pure arithmetic (no Win32/MF), so this
// runs on macOS/Linux/Windows. The win32 encoder .cpp that calls it is
// NOT RUN on macOS by design (AGENTS.md) — the Windows runner is its
// compile gate at integration.

#include "core/nv12_convert.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

using remotewindows::core::bgra_to_nv12;
using remotewindows::core::CaptureFrameFormat;
using remotewindows::core::CapturedFrame;

namespace {

// Deterministic moving-pattern BGRA frame (pixel content never logged —
// structured-values-only rule). pixels = w*h*4 (the caller contract
// enforced by MfH264Encoder::encodeFrame).
CapturedFrame makeFrame(uint32_t w, uint32_t h, uint64_t seq) {
  CapturedFrame f;
  f.window_id = "rwh-nv12-test";
  f.seq = seq;
  f.timestamp_us = 33333 * seq;
  f.width = w;
  f.height = h;
  f.format = CaptureFrameFormat::Bgra8;
  f.pixels.resize(static_cast<size_t>(w) * h * 4);
  uint8_t* p = f.pixels.data();
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < w; x++) {
      p[0] = static_cast<uint8_t>((x + seq * 7) & 0xFF);  // B
      p[1] = static_cast<uint8_t>((y + seq * 3) & 0xFF);  // G
      p[2] = static_cast<uint8_t>((x + y + seq) & 0xFF);  // R
      p[3] = 255;                                         // A
      p += 4;
    }
  }
  return f;
}

// The NV12 buffer size the FIXED conversion must produce: a w*h Y plane
// + ceil(w/2)*ceil(h/2) interleaved UV pairs (2 bytes each).
size_t expected_nv12_size(uint32_t w, uint32_t h) {
  const size_t cw = (static_cast<size_t>(w) + 1) / 2;  // ceil(w/2)
  const size_t ch = (static_cast<size_t>(h) + 1) / 2;  // ceil(h/2)
  return static_cast<size_t>(w) * h + cw * ch * 2;
}

}  // namespace

// Even geometry: the fixed size is IDENTICAL to the classic w*h*3/2
// (the fix is a no-op for the common case — no behavior change).
TEST(Nv12Convert, EvenGeometryBufferSizeUnchanged) {
  const struct {
    uint32_t w, h;
  } cases[] = {{320, 200}, {640, 480}, {1280, 720}, {1920, 1080}, {938, 662}};
  for (const auto& c : cases) {
    auto nv12 = bgra_to_nv12(makeFrame(c.w, c.h, 0));
    const size_t classic = static_cast<size_t>(c.w) * c.h * 3 / 2;
    EXPECT_EQ(nv12.size(), classic) << c.w << "x" << c.h;
    EXPECT_EQ(nv12.size(), expected_nv12_size(c.w, c.h)) << c.w << "x" << c.h;
  }
}

// Odd geometry — THE REGRESSION. Pre-fix the buffer was w*h*3/2, which
// under-allocates for odd w/h (the chroma writes overflowed it: 937x661
// by 800 bytes -> heap corruption -> 0xC0000374). The fixed buffer is
// w*h + ceil(w/2)*ceil(h/2)*2, which fits the chroma writes exactly.
TEST(Nv12Convert, OddGeometryBufferSizeFitsChromaWrites) {
  const struct {
    uint32_t w, h;
  } cases[] = {
      {937, 661},   // the dump-proven crash geometry (both odd)
      {321, 200},   // odd width
      {320, 201},   // odd height
      {321, 201},   // both odd
      {1367, 769},  // both odd (large)
  };
  for (const auto& c : cases) {
    auto nv12 = bgra_to_nv12(makeFrame(c.w, c.h, 0));
    const size_t fixed = expected_nv12_size(c.w, c.h);
    EXPECT_EQ(nv12.size(), fixed) << c.w << "x" << c.h;
    // For odd geometry the pre-fix size MUST be smaller than the fixed
    // size — that gap is exactly the overflow the fix removes.
    const size_t pre_fix = static_cast<size_t>(c.w) * c.h * 3 / 2;
    if (c.w % 2 != 0 || c.h % 2 != 0) {
      EXPECT_LT(pre_fix, fixed)
          << c.w << "x" << c.h
          << " (odd geometry needs MORE than the classic w*h*3/2)";
    }
  }
}

// The conversion completes and fills the whole (correctly sized) buffer
// for the crash geometry; a uniform input yields a uniform luma plane.
TEST(Nv12Convert, CrashGeometryConversionCompletesInRange) {
  const uint32_t w = 937, h = 661;  // the dump-proven crash geometry
  CapturedFrame f;
  f.window_id = "rwh-nv12-test";
  f.width = w;
  f.height = h;
  f.format = CaptureFrameFormat::Bgra8;
  f.pixels.assign(static_cast<size_t>(w) * h * 4, 0x80);  // mid-grey BGRA
  auto nv12 = bgra_to_nv12(f);
  ASSERT_EQ(nv12.size(), expected_nv12_size(w, h));
  ASSERT_FALSE(nv12.empty());
  // Uniform input -> uniform luma across the Y plane (spot-sampled).
  const uint8_t y0 = nv12[0];
  bool uniform = true;
  for (size_t i = 0; i < static_cast<size_t>(w) * h; i += 97) {
    if (nv12[i] != y0) {
      uniform = false;
      break;
    }
  }
  EXPECT_TRUE(uniform) << "uniform input must yield a uniform luma plane";
}