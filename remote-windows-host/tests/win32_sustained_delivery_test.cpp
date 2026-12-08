// HI-BOX-NO-VIDEO-FIX-V5 (H-FOUND): the SUSTAINED encoder + media-
// channel delivery gate — the acceptance criterion for "video will
// flow" (the 2026-12-07 no-video run: 56 encoded -> packets_sent=1,
// 1621 obsolete_drops, client 0 fps; docs/STATUS.md +
// docs/NO_VIDEO_HANDOFF.md).
//
// WHAT THIS TEST IS: an in-process, client-like consumer reading the
// REAL MediaServer channel (real CNG AES-256-GCM, real §9.2 handshake,
// real §9.4 framing, real drop-obsolete LatestFrameStore) while the
// PRODUCTION encoder wrapper (app::PacedMfH264Encoder over the in-box
// MF H.264 backend) encodes a synthetic 30 fps feed at the production
// geometry (466x538). NO WGC, NO window, NO consent: the capture
// source is replaced by a paced synthetic feed; everything downstream
// of it is the EXACT production seam (the same wiring the AppController
// runGui does: LatestFrameStore + MediaServer + StreamRegistry +
// PairedKeyStore + AeadCng).
//
// The software "H264 Encoder MFT" works in session 0 AND interactive
// (measured 2026-12-07, HI-BOX-ENCODER-SYNC-FALLBACK), but the gate is
// run INTERACTIVE (session 1) via schtasks per the house pattern — the
// production session context.
//
// GATES (the V1/V2 acceptance criteria):
//  * V1 sustained encoding: accepted feeds >= 80% of the paced feed
//    count AND encoder outputs >= 75% of accepted feeds over the whole
//    run (the probe-verified software-MFT rate; the ~23-frame
//    lookahead is the only structural deficit).
//  * V2 sustained delivery (THE PIVOTAL GATE): many packets on the
//    channel (NOT the measured starvation's 1), low obsolete_drops,
//    the first packet a valid H.264 stream-start keyframe (§9.5),
//    frame_seq strictly increasing across the run (the continuous
//    feed's monotonic seq — the pre-fix per-batch MFT re-establish
//    reset it and the MediaServer gap-drop starved the stream),
//    exactly ONE encoder session (no per-batch re-create: the COM-set
//    leak + frame_seq-reset source), and a steady consumer rate.
//
// RUN: gated behind RWH_SUSTAINED_DELIVERY=1 (default: GTEST_SKIP —
// the run is 90+ s by design and stays out of the default suite).
// Duration: RWH_SUSTAINED_SECS (default 90, clamped 10..600).
// Interactive session-1 execution (house pattern): one-shot schtasks
// (/SC ONCE, LogonType Interactive, RunAs Ninzalo) -> pure-ASCII CRLF
// bat -> SHA256-verified scp -> Start-Process -WindowStyle Hidden
// -RedirectStandardError -> delete task. Report token (stable, for
// report extraction — the vendored gtest has no testing::Info):
//   RWH-SUS-DELIVERY duration=...s fed=... accepted=... encoded=...
//   packets=... drops=... consumer_fps=... sessions=... encoder=...
//   first_kf=... first_h264=... seq_monotonic=... ws_start_mb=...
//   ws_end_mb=... verdict=PASS|FAIL
//
// WIN32 ONLY (the MF backend + the real CNG AEAD); NOT RUN on macOS by
// design (AGENTS.md). All waits are bounded (the test can never hang).

#include "app/LatestFrameStore.hpp"
#include "app/PacedMfH264Encoder.hpp"
#include "app/PairedKeyStore.hpp"
#include "app/Win32Env.hpp"
#include "core/capture_source.hpp"
#include "media/aead_cng.hpp"
#include "media/hmac_sha256.hpp"
#include "media/media_framing.hpp"
#include "media/stream_registry.hpp"
#include "network/media_server.hpp"
#include "network/tcp_socket.hpp"

#include <psapi.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace remotewindows;

namespace {

// Production geometry (the V4-verified share geometry) at 30 fps.
constexpr uint32_t kGeoW = 466;
constexpr uint32_t kGeoH = 538;
constexpr uint32_t kFeedFps = 30;
const char kWinId[] = "v5sus-0f9c3a2e-1b4d-4c7a-9e2f-8a3d5b7c9e01";
// Test session key (64-char lowercase hex; test material, never secret
// — the same convention as win32_media_e2e_test).
const char kSessionKeyHex[] =
    "deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef";

uint64_t EnvU64(const char* name, uint64_t fallback) {
  const char* v = std::getenv(name);
  if (!v || !*v) return fallback;
  char* end = nullptr;
  const unsigned long long parsed = std::strtoull(v, &end, 10);
  if (!end || end == v) return fallback;
  return static_cast<uint64_t>(parsed);
}

int64_t NowMs(const std::chrono::steady_clock::time_point& t0) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now() - t0)
      .count();
}

// Scans one annex-B access unit; returns the NAL types found (byte &
// 0x1F) in order. Empty when no start code is found. (Same helper as
// win32_media_e2e_test — the first AU must be SPS + IDR.)
std::vector<uint8_t> nalTypes(const std::vector<uint8_t>& au) {
  std::vector<uint8_t> types;
  size_t i = 0;
  while (i + 3 < au.size()) {
    if (au[i] == 0 && au[i + 1] == 0) {
      size_t sc = 2;
      if (au[i + 2] == 0) {
        if (i + 3 < au.size() && au[i + 3] == 1) {
          sc = 3;
          i += 4;
        } else {
          i += 2;
          continue;
        }
      } else {
        i += 3;
      }
      if (i < au.size()) {
        const uint8_t t = static_cast<uint8_t>(au[i] & 0x1F);
        if (t == 1 || t == 5 || t == 6 || t == 7 || t == 8 || t == 9)
          types.push_back(t);
      }
    } else {
      i++;
    }
  }
  return types;
}

bool WorkingSetMb(uint64_t& mb) {
  PROCESS_MEMORY_COUNTERS pmc {};
  if (!::GetProcessMemoryInfo(::GetCurrentProcess(), &pmc, sizeof(pmc)))
    return false;
  mb = pmc.WorkingSetSize / (1024 * 1024);
  return true;
}

}  // namespace

TEST(SustainedDelivery, SoftwareEncoderSustainsEncodingAndDelivery) {
  if (std::getenv("RWH_SUSTAINED_DELIVERY") == nullptr ||
      std::string(std::getenv("RWH_SUSTAINED_DELIVERY")) != "1") {
    GTEST_SKIP() << "set RWH_SUSTAINED_DELIVERY=1 to run the sustained "
                    "encoder+delivery gate (90+ s by design; run it "
                    "interactive via schtasks — see the file header)";
  }
  uint64_t duration_secs = EnvU64("RWH_SUSTAINED_SECS", 90);
  if (duration_secs < 10) duration_secs = 10;
  if (duration_secs > 600) duration_secs = 600;

  // ------------------------------------------------- production wiring
  // (the runGui seam minus WGC: the capture source is a paced
  // synthetic feed; everything downstream is production code.)
  app::PairedKeyStore key_store;
  key_store.acquire(kSessionKeyHex);  // test pairing epoch (not a secret)
  media::StreamRegistry streams;
  media::AeadCng aead;
  app::LatestFrameStore store;
  app::PacedMfH264Encoder enc(kWinId, store);

  uint64_t ws_start_mb = 0;
  const bool have_ws_start = WorkingSetMb(ws_start_mb);

  const bool started = enc.start(kGeoW, kGeoH, kFeedFps);
  ASSERT_TRUE(started)
      << "the production encoder wrapper failed to start at the "
         "production geometry: detail=\""
      << enc.lastStartDetail()
      << "\" (V5 requires the in-box software 'H264 Encoder MFT' — "
         "hardware AVC DX12/QSV/NVIDIA are broken on this platform)";
  const std::string encoder_name = enc.selectedEncoder();

  struct Shared : net::IMediaSharedProvider {
    std::vector<std::string> sharedWindowIds() const override {
      return {std::string(kWinId)};
    }
  } shared;
  struct Keys : net::IMediaKeyProvider {
    app::PairedKeyStore* s;
    explicit Keys(app::PairedKeyStore& store) : s(&store) {}
    std::string latestKey() const override { return s->latestKey(); }
    std::vector<std::string> activeKeys() const override {
      return s->activeKeys();
    }
  } keys(key_store);
  std::atomic<uint64_t> nonce_ctr{0};
  net::MediaServer::NonceSource nonce = [&nonce_ctr]() {
    std::array<uint8_t, 16> n {};
    const uint64_t v = nonce_ctr.fetch_add(1) * 0x9E3779B97F4A7C15;
    std::memcpy(n.data(), &v, 8);
    std::memcpy(n.data() + 8, &nonce_ctr, 8);
    return n;
  };
  net::MediaServer server(aead, streams, store, keys, shared, nonce);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  const uint16_t mport = server.port(err);

  // --------------------------------------------- in-process media client
  // §9.2 handshake: read the 16-byte host nonce, answer with
  // HMAC-SHA256(session_key, "rwh-media-v1|" || nonce) (same as the
  // live client and win32_media_e2e_test).
  net::TcpSocket sock;
  ASSERT_TRUE(sock.connectTo("127.0.0.1", mport, err)) << err;
  ASSERT_TRUE(sock.setRecvTimeoutMs(1000, err)) << err;
  uint8_t nonce16[16] = {0};
  {
    size_t got = 0;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
    while (got < 16 && std::chrono::steady_clock::now() < deadline) {
      std::int64_t n = sock.recvSome(nonce16 + got, 16 - got, err);
      if (n <= 0) break;
      got += static_cast<size_t>(n);
    }
    ASSERT_EQ(got, 16u) << "host nonce not received: " << err;
  }
  {
    std::array<uint8_t, 32> kb {};
    for (size_t i = 0; i < 32; i++) {
      auto v = [](char c) {
        if (c <= '9') return c - '0';
        return c - 'a' + 10;
      };
      kb[i] = static_cast<uint8_t>(v(kSessionKeyHex[2 * i]) * 16 +
                                   v(kSessionKeyHex[2 * i + 1]));
    }
    uint8_t msg[29];
    std::memcpy(msg, "rwh-media-v1|", 13);
    std::memcpy(msg + 13, nonce16, 16);
    const auto mac = media::hmacSha256(kb.data(), 32, msg, 29);
    ASSERT_TRUE(sock.sendAll(mac.data(), mac.size(), err)) << err;
    uint8_t accept = 0;
    const auto d2 =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
    bool got_accept = false;
    while (std::chrono::steady_clock::now() < d2 && !got_accept) {
      std::int64_t n = sock.recvSome(&accept, 1, err);
      if (n <= 0) break;
      got_accept = true;
    }
    ASSERT_TRUE(got_accept) << "no handshake reply: " << err;
    ASSERT_EQ(accept, 0x01) << "media handshake rejected";
  }

  // The stream is registered by the server push loop (shared set +
  // paired key). Wait for it (bounded), then read the derived
  // key/nonce prefix from the SAME registry the server uses.
  const media::MediaStream* ms = nullptr;
  {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(10000);
    while (std::chrono::steady_clock::now() < deadline) {
      ms = streams.find(kWinId);
      if (ms) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }
  ASSERT_NE(ms, nullptr) << "stream not registered (shared=1, key_store="
                         << key_store.size() << ")";

  // ------------------------------------------------- paced synthetic feed
  // 30 fps at the production geometry (the probe-verified software-MFT
  // rate). The feeder thread is the SOLE MFT caller (the production
  // worker-thread contract): encodeFrame + its internal bounded pumps
  // all run here; the main thread only touches the wrapper after the
  // join. Content is a per-frame-varying gradient (pixel content is
  // never logged — house rule).
  std::atomic<uint64_t> fed{0}, accepted{0};
  std::atomic<bool> feed_done{false};
  std::atomic<int64_t> feed_done_ms{-1};
  const auto t_start = std::chrono::steady_clock::now();
  std::thread feeder([&] {
    const auto interval = std::chrono::microseconds(1000000 / kFeedFps);
    std::vector<uint8_t> pixels(static_cast<size_t>(kGeoW) * kGeoH * 4);
    uint64_t seq = 0;
    while (std::chrono::steady_clock::now() - t_start <
           std::chrono::seconds(static_cast<int64_t>(duration_secs))) {
      const auto target =
          t_start + std::chrono::microseconds(static_cast<int64_t>(seq) *
                                              interval.count());
      while (std::chrono::steady_clock::now() < target)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      const uint8_t v = static_cast<uint8_t>(seq & 0xFF);
      for (size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i + 0] = v;                          // B
        pixels[i + 1] = static_cast<uint8_t>(v ^ 0x5A);  // G
        pixels[i + 2] = static_cast<uint8_t>(~v);         // R
        pixels[i + 3] = 255;                              // A
      }
      core::CapturedFrame f;
      f.window_id = kWinId;
      f.seq = seq;
      f.timestamp_us = static_cast<uint64_t>(seq) * 33333;
      f.width = kGeoW;
      f.height = kGeoH;
      f.format = core::CaptureFrameFormat::Bgra8;
      f.pixels = pixels;
      if (enc.encodeFrame(f)) accepted.fetch_add(1);
      fed.fetch_add(1);
      ++seq;
    }
    feed_done_ms.store(NowMs(t_start));
    feed_done.store(true);
  });

  // ------------------------------------------------- collect + verify AUs
  // Bounded receives everywhere (a recv TIMEOUT on the idle channel is
  // NOT a close — the e2e-test pattern). Decrypts every packet with
  // the REAL CNG backend and tracks the §9.5 / monotonicity gates.
  uint32_t packet_counter = 0;  // §9.4 per-connection nonce counter
  uint64_t packets = 0, keyframes = 0;
  bool first_was_keyframe = false, first_valid_h264 = false;
  bool seq_monotonic = true;
  uint32_t last_seq = 0;
  auto first_pkt = std::chrono::steady_clock::now();
  auto last_pkt = first_pkt;
  const auto hard_deadline =
      t_start + std::chrono::seconds(static_cast<int64_t>(duration_secs) + 30);
  while (std::chrono::steady_clock::now() < hard_deadline) {
    // After the feed ends, allow a short straggler window, then stop.
    const int64_t fd_ms = feed_done_ms.load();
    if (fd_ms >= 0 && NowMs(t_start) > fd_ms + 2500) break;

    uint8_t hbuf[media::kMediaHeaderBytes];
    size_t got = 0;
    bool have_header = false;
    while (got < sizeof(hbuf)) {
      if (std::chrono::steady_clock::now() >= hard_deadline) break;
      const std::int64_t n =
          sock.recvSome(hbuf + got, sizeof(hbuf) - got, err);
      if (n < 0) continue;   // recv timeout (idle): keep collecting
      if (n == 0) break;     // peer closed
      got += static_cast<size_t>(n);
      if (got == sizeof(hbuf)) have_header = true;
    }
    if (!have_header) break;
    media::MediaHeader h;
    if (!media::parseHeader(hbuf, sizeof(hbuf), h) ||
        h.stream_id != ms->stream_id)
      break;
    if (h.payload_len < media::kMediaGcmTagBytes) break;
    std::vector<uint8_t> ct(h.payload_len);
    got = 0;
    bool have_ct = false;
    while (got < h.payload_len) {
      if (std::chrono::steady_clock::now() >= hard_deadline) break;
      const std::int64_t n =
          sock.recvSome(ct.data() + got, h.payload_len - got, err);
      if (n < 0) continue;  // recv timeout: keep collecting (bounded)
      if (n == 0) break;    // peer closed
      got += static_cast<size_t>(n);
      if (got == h.payload_len) have_ct = true;
    }
    if (!have_ct) break;
    std::vector<uint8_t> pt(h.payload_len - media::kMediaGcmTagBytes);
    size_t pt_len = pt.size();
    const auto nonce12 = media::buildNonce(ms->nonce_prefix, packet_counter++);
    if (!aead.open(ms->key.data(), nonce12.data(), ct.data(), ct.size(),
                   pt.data(), pt_len) ||
        pt_len == 0)
      break;  // auth failure: stop (reported below)

    const bool is_kf = (h.flags & media::kFlagKeyframe) != 0;
    const auto now = std::chrono::steady_clock::now();
    if (packets == 0) {
      first_pkt = now;
      first_was_keyframe = is_kf;
      const auto types = nalTypes(pt);
      bool has_idr = false, has_sps = false;
      for (uint8_t t : types) {
        if (t == 5) has_idr = true;
        if (t == 7) has_sps = true;
      }
      first_valid_h264 = !types.empty() && has_idr && has_sps;
      last_seq = h.frame_seq;
    } else {
      // The continuous feed keeps frame_seq MONOTONIC for the stream's
      // lifetime (one MFT instance — no per-batch reset): every
      // delivered packet's seq must exceed the previous one. The
      // pre-fix per-batch re-establish reset it and the gap-drop
      // starved the stream (the 2026-12-07 measurement).
      if (h.frame_seq <= last_seq) seq_monotonic = false;
      last_seq = h.frame_seq;
    }
    ++packets;
    if (is_kf) ++keyframes;
    last_pkt = now;
  }
  sock.close();
  feeder.join();

  // Teardown (bounded): the wrapper drains the lookahead tail, EOS +
  // leak the inner set (the measured-safe teardown), then the server
  // joins its workers.
  enc.stop();
  server.stop();

  // ------------------------------------------------------------- gates
  const uint64_t fed_n = fed.load(), acc_n = accepted.load();
  const uint64_t encoded = store.encodedTotal();
  const uint64_t pkts = server.packetsSent();
  const uint64_t drops = server.obsoleteDrops();
  const double run_secs =
      std::chrono::duration<double>(last_pkt - first_pkt).count();
  const double consumer_fps =
      packets > 1 && run_secs > 0 ? static_cast<double>(packets - 1) / run_secs
                                   : 0.0;
  uint64_t ws_end_mb = 0;
  const bool have_ws_end = WorkingSetMb(ws_end_mb);
  const int64_t ws_growth_mb =
      (have_ws_start && have_ws_end)
          ? static_cast<int64_t>(ws_end_mb) - static_cast<int64_t>(ws_start_mb)
          : -1;

  // V1 — sustained encoding (the probe-verified software-MFT rate).
  const uint64_t min_accepted =
      static_cast<uint64_t>(static_cast<double>(duration_secs) * kFeedFps *
                            0.80);
  const uint64_t min_encoded =
      static_cast<uint64_t>(static_cast<double>(acc_n) * 0.75);
  // V2 — sustained delivery (THE PIVOTAL GATE).
  const uint64_t min_packets =
      static_cast<uint64_t>(static_cast<double>(encoded) * 0.70);
  const uint64_t max_drops = pkts / 20 + 5;  // <=5% + a small bound

  EXPECT_GE(acc_n, min_accepted)
      << "V1: the encoder wrapper accepted too few feeds over the run "
         "(accepted=" << acc_n << " < " << min_accepted << "; fed=" << fed_n
         << ") — the continuous software feed is not sustaining";
  EXPECT_GE(encoded, min_encoded)
      << "V1: the encoder produced too few outputs (encoded=" << encoded
      << " < " << min_encoded << " of " << acc_n
      << " accepted) — lookahead starvation or encoder death";
  EXPECT_GE(pkts, min_packets)
      << "V2 SUSTAINED DELIVERY FAILED: only " << pkts << " packets on "
      << "the media channel for " << encoded << " encoded AUs (need >= "
      << min_packets << "; drops=" << drops
      << ") — this is the 2026-12-07 starvation signature "
         "(56 encoded -> 1 packet, 1621 obsolete_drops)";
  EXPECT_LE(drops, max_drops)
      << "V2: obsolete_drops too high (" << drops << " > " << max_drops
      << " for " << pkts << " packets) — the gap-drop is still firing "
         "(frame_seq not monotonic?)";
  EXPECT_TRUE(first_was_keyframe)
      << "PROTOCOL §9.5: the first packet on a stream MUST be a "
         "keyframe";
  EXPECT_TRUE(first_valid_h264)
      << "the first access unit is not a valid H.264 stream-start "
         "(want annex-B NALs incl. SPS + IDR — the real MFT output)";
  EXPECT_TRUE(seq_monotonic)
      << "V2: frame_seq went backwards or repeated on the wire — the "
         "continuous feed must keep it monotonic for the stream's "
         "lifetime (the per-batch reset starved the gap-drop)";
  EXPECT_EQ(enc.encoderSessions(), 1u)
      << "V2: the wrapper re-created the MFT mid-run (sessions="
      << enc.encoderSessions()
      << ") — continuous feed means ONE instance for the stream's "
         "lifetime (the per-batch re-create leaked a COM set per batch "
         "AND reset frame_seq)";
  EXPECT_EQ(encoder_name, "H264 Encoder MFT")
      << "V5: the software encoder must be the adopted candidate on "
         "this platform (hardware AVC DX12/QSV/NVIDIA are broken — "
         "measured 2026-12-08)";
  EXPECT_GE(consumer_fps, 20.0)
      << "V2: the consumer rate collapsed (" << consumer_fps
      << " fps over " << run_secs << " s) — frames are not flowing";
  EXPECT_LT(ws_growth_mb, 300)
      << "V1: unbounded memory growth over the run (ws " << ws_start_mb
      << " MB -> " << ws_end_mb << " MB)";

  // Stable report token (structured values only — never payload or
  // window content; house rule).
  const bool verdict = acc_n >= min_accepted && encoded >= min_encoded &&
                       pkts >= min_packets && drops <= max_drops &&
                       first_was_keyframe && first_valid_h264 &&
                       seq_monotonic && enc.encoderSessions() == 1u &&
                       encoder_name == "H264 Encoder MFT" &&
                       consumer_fps >= 20.0 && ws_growth_mb < 300;
  std::fprintf(stdout,
               "RWH-SUS-DELIVERY duration=%llums fed=%llu accepted=%llu "
               "encoded=%llu packets=%llu drops=%llu keyframes=%llu "
               "consumer_fps=%.1f sessions=%zu encoder=%s first_kf=%d "
               "first_h264=%d seq_monotonic=%d ws_start_mb=%llu "
               "ws_end_mb=%llu verdict=%s\n",
               static_cast<unsigned long long>(NowMs(t_start)),
               static_cast<unsigned long long>(fed_n),
               static_cast<unsigned long long>(acc_n),
               static_cast<unsigned long long>(encoded),
               static_cast<unsigned long long>(pkts),
               static_cast<unsigned long long>(drops),
               static_cast<unsigned long long>(keyframes), consumer_fps,
               enc.encoderSessions(), encoder_name.c_str(),
               first_was_keyframe ? 1 : 0, first_valid_h264 ? 1 : 0,
               seq_monotonic ? 1 : 0,
               static_cast<unsigned long long>(ws_start_mb),
               static_cast<unsigned long long>(ws_end_mb),
               verdict ? "PASS" : "FAIL");
  std::fflush(stdout);
}