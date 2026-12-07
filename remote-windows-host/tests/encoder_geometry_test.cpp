// HI-BOX-NO-VIDEO-FIX-V3 (Fix 3, H-MEDIA): portable unit tests for the
// encoder geometry normalization decision (core/encoder_geometry.hpp)
// and the padded NV12 conversion (core/nv12_convert.hpp).
//
// THE BUG (live DIAG 2026-12-07, image 659e81ff): the UGREEN main's
// visible rect was 913x607 — ODD x ODD. The raw window geometry flowed
// unnormalized into the MFT media types, and the in-box 4:2:0 H.264
// encoders rejected odd geometry at SetOutputType/SetInputType:
//   * Microsoft AVC DX12:  negotiate_failed=C00D3702 (MF_E_OUT_OF_RANGE)
//   * H264 Encoder MFT:    negotiate_failed=C00D36B4 (MF_E_INVALIDMEDIATYPE)
// while the SAME binaries pass in isolation at even (synthetic) sizes.
// The fix normalizes the DECLARED geometry to EVEN (pad, never crop)
// and pads the fed NV12 to match — these tests pin the decision.
//
// PORTABLE: pure arithmetic (no Win32/MF), so this runs on macOS/
// Linux/Windows. The win32 encoder .cpp that calls it is NOT RUN on
// macOS by design (AGENTS.md) — the Windows runner is its compile gate
// at integration.

#include "core/encoder_geometry.hpp"
#include "core/nv12_convert.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

using namespace remotewindows;

namespace {

// Deterministic moving-pattern BGRA frame (pixel content never logged —
// structured-values-only rule). pixels = w*h*4 (the caller contract
// enforced by MfH264Encoder::encodeFrame).
core::CapturedFrame makeFrame(uint32_t w, uint32_t h, uint64_t seq = 1) {
  core::CapturedFrame f;
  f.window_id = "rwh-geom-test";
  f.seq = seq;
  f.timestamp_us = 33333 * seq;
  f.width = w;
  f.height = h;
  f.format = core::CaptureFrameFormat::Bgra8;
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

}  // namespace

TEST(EncoderGeometry, EvenUpRoundsUpToEvenOnly) {
  EXPECT_EQ(core::even_up(0u), 0u);
  EXPECT_EQ(core::even_up(1u), 2u);      // 1x1: below the 4:2:0 minimum
  EXPECT_EQ(core::even_up(2u), 2u);
  EXPECT_EQ(core::even_up(3u), 4u);
  EXPECT_EQ(core::even_up(913u), 914u);  // the live DIAG geometry
  EXPECT_EQ(core::even_up(607u), 608u);
  EXPECT_EQ(core::even_up(1920u), 1920u);  // large even: unchanged
  EXPECT_EQ(core::even_up(1080u), 1080u);
  EXPECT_EQ(core::even_up(1921u), 1922u);
  EXPECT_EQ(core::even_up(3840u), 3840u);
  EXPECT_EQ(core::even_up(3841u), 3842u);
}

TEST(EncoderGeometry, NormalizeDeclaresEvenAndPreservesInput) {
  // Both odd — the live DIAG case (913x607).
  const auto both_odd = core::normalizeEncodeGeometry(913, 607);
  EXPECT_EQ(both_odd.input_width, 913u);
  EXPECT_EQ(both_odd.input_height, 607u);
  EXPECT_EQ(both_odd.encode_width, 914u);
  EXPECT_EQ(both_odd.encode_height, 608u);

  // Odd width only / odd height only.
  const auto odd_w = core::normalizeEncodeGeometry(913, 608);
  EXPECT_EQ(odd_w.encode_width, 914u);
  EXPECT_EQ(odd_w.encode_height, 608u);
  const auto odd_h = core::normalizeEncodeGeometry(912, 607);
  EXPECT_EQ(odd_h.encode_width, 912u);
  EXPECT_EQ(odd_h.encode_height, 608u);

  // 1x1 — the below-minimum case: normalizes UP to 2x2 (the smallest
  // geometry 4:2:0 can represent).
  const auto one = core::normalizeEncodeGeometry(1, 1);
  EXPECT_EQ(one.encode_width, 2u);
  EXPECT_EQ(one.encode_height, 2u);

  // Already even: declared == input (no-op).
  const auto even = core::normalizeEncodeGeometry(1920, 1080);
  EXPECT_EQ(even.encode_width, 1920u);
  EXPECT_EQ(even.encode_height, 1080u);

  // Degenerate zero stays zero — the caller's existing invalid_geometry
  // guard owns it (normalization must not paper over it).
  const auto zero = core::normalizeEncodeGeometry(0, 0);
  EXPECT_EQ(zero.encode_width, 0u);
  EXPECT_EQ(zero.encode_height, 0u);
}

TEST(EncoderGeometry, Nv12BufferSizeCoversChromaFootprint) {
  // Even: identical to the classic w*h*3/2.
  EXPECT_EQ(core::nv12_buffer_size(320, 200),
            static_cast<size_t>(320) * 200 + (320u * 200u) / 2);
  EXPECT_EQ(core::nv12_buffer_size(914, 608),
            static_cast<size_t>(914) * 608 + (914u / 2) * (608u / 2) * 2);
  // Odd (the V2 0xC0000374 crash class): strictly MORE than the classic
  // formula — the chroma plane holds ceil(w/2)*ceil(h/2) UV pairs.
  EXPECT_GT(core::nv12_buffer_size(937, 661),
            static_cast<size_t>(937) * 661 * 3 / 2);
  EXPECT_EQ(core::nv12_buffer_size(937, 661),
            static_cast<size_t>(937) * 661 + 469u * 331u * 2);
  // 1x1: 1 Y byte + 1 UV pair.
  EXPECT_EQ(core::nv12_buffer_size(1, 1), 3u);
}

TEST(EncoderGeometry, PaddedConversionMatchesDeclaredGeometry) {
  // The live DIAG case: 913x607 captured, 914x608 declared.
  const auto f = makeFrame(913, 607);
  const auto tight = core::bgra_to_nv12(f);
  const auto padded = core::bgra_to_nv12_padded(f, 914, 608);

  // The buffer is sized to the DECLARED geometry...
  ASSERT_EQ(padded.size(), core::nv12_buffer_size(914, 608));

  // Luma: the source region matches the tight conversion; the padded
  // column (x=913) and padded row (y=607) are limited-range neutral
  // (Y=16 — studio black, never mistaken for corruption).
  const uint8_t* py = padded.data();
  const uint8_t* ty = tight.data();
  for (uint32_t y = 0; y < 607; y++) {
    EXPECT_EQ(std::memcmp(py + static_cast<size_t>(y) * 914,
                          ty + static_cast<size_t>(y) * 913, 913),
              0)
        << "luma row " << y;
    EXPECT_EQ(py[static_cast<size_t>(y) * 914 + 913], 16)
        << "pad col row " << y;
  }
  for (size_t x = 0; x < 914; x++) EXPECT_EQ(py[static_cast<size_t>(607) * 914 + x], 16);

  // Chroma: the ceil() absorbs the +1 — the padded chroma plane is
  // IDENTICAL to the tight one (both 457 pairs x 304 rows).
  const uint8_t* pc = padded.data() + static_cast<size_t>(914) * 608;
  const uint8_t* tc = tight.data() + static_cast<size_t>(913) * 607;
  EXPECT_EQ(std::memcmp(pc, tc, static_cast<size_t>(457) * 304 * 2), 0);
}

TEST(EncoderGeometry, PaddedConversionEvenIsNoOp) {
  const auto f = makeFrame(100, 100);
  EXPECT_EQ(core::bgra_to_nv12_padded(f, 100, 100), core::bgra_to_nv12(f));
}

TEST(EncoderGeometry, PaddedConversionMinimumGeometry) {
  // 1x1 -> 2x2: Y = [src, 16; 16, 16], chroma = the 1 source UV pair.
  const auto f = makeFrame(1, 1);
  const auto tight = core::bgra_to_nv12(f);
  const auto padded = core::bgra_to_nv12_padded(f, 2, 2);
  ASSERT_EQ(padded.size(), core::nv12_buffer_size(2, 2));  // 4 + 2 = 6
  EXPECT_EQ(padded[0], tight[0]);
  EXPECT_EQ(padded[1], 16);
  EXPECT_EQ(padded[2], 16);
  EXPECT_EQ(padded[3], 16);
  EXPECT_EQ(std::memcmp(padded.data() + 4, tight.data() + 1, 2), 0);
}

TEST(EncoderGeometry, PaddedConversionCrashGeometryCompletes) {
  // The V2 dump-proven crash geometry 937x661 (both odd) -> 938x662:
  // the conversion completes and the buffer covers the full chroma
  // footprint (no heap overflow — the 0xC0000374 class).
  const auto f = makeFrame(937, 661);
  const auto padded = core::bgra_to_nv12_padded(f, 938, 662);
  ASSERT_EQ(padded.size(), core::nv12_buffer_size(938, 662));
  // The tight conversion at the same geometry is likewise correctly
  // sized (existing V2 behavior, now pinned via the shared helper).
  EXPECT_EQ(core::bgra_to_nv12(f).size(), core::nv12_buffer_size(937, 661));
}