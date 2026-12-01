// RW-H-014 (H-FOUND): production-path integration test — a REAL captured
// window's frames encoded by the REAL in-box Media Foundation H.264
// backend (RW-H-012) and pushed over the PROTOCOL §9 media channel
// (TCP, §9.2 handshake + §9.4 framing + §9.5 keyframe-first), verified
// by an in-process media client that decrypts with the REAL CNG
// AES-264-GCM backend (media::AeadCng).
//
// This is the measurable HOST-side part of the T2 acceptance: real
// window -> valid H.264 stream (>=1 access unit) on the media channel.
// Client-side pixel display is a separate task (human-required).
//
// THE WHOLE PIPELINE IS PRODUCTION CODE (no mocks):
//   WgcCaptureSource (RW-H-011) + PacedMfH264Encoder (the RW-H-014
//   <=8-frame batch-envelope wrapper over the RW-H-012 MFT backend,
//   via the IVideoEncoderFactory seam) + CaptureSessionManager +
//   LatestFrameStore + MediaServer + StreamRegistry + PairedKeyStore
//   + AeadCng — exactly the wiring the AppController runGui does.
//
// HERMETIC + CONSENT-GATED + SESSION-CONTEXT-AWARE (mirrors the
// RW-H-011 WGC test): the process creates its OWN top-level window
// (known client size, repainting content) and drives the real WGC
// adapter.
//  * consent gate: GraphicsCaptureAccess::RequestAccessAsync is a
//    USER ACTION (a human at the PC grants it once per binary). IF
//    consent is not granted, the typed ConsentRequired path is
//    asserted and the live assertions GTEST_SKIP (blocker B4) — the
//    test must never hang on the OS prompt.
//  * session context: in a headless session (session 0, sshd runner)
//    a top-level window never becomes visible and WGC delivers no
//    frames — the frame assertions then GTEST_SKIP with the measured
//    reason. Interactive runs (schtasks, user session) exercise the
//    full path: >=1 H.264 access unit on the media channel, the
//    FIRST packet a keyframe (IDR, in-band SPS/PPS — §9.5), valid
//    annex-B NAL structure, and the received frame count recorded.
//
// All waits are bounded; the test can never hang on UI or the MFT.
// WINDOWS ONLY: NOT RUN on macOS by design (AGENTS.md).

#include "app/LatestFrameStore.hpp"
#include "app/PacedMfH264Encoder.hpp"
#include "app/PairedKeyStore.hpp"
#include "app/Win32Env.hpp"
#include "core/capture_session_manager.hpp"
#include "media/aead_cng.hpp"
#include "media/hmac_sha256.hpp"
#include "media/media_framing.hpp"
#include "media/stream_registry.hpp"
#include "network/media_server.hpp"
#include "win32/capture/WgcCaptureSource.hpp"
#include "win32/windows/Win32WindowSource.hpp"  // win32::HwndKey

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

using namespace remotewindows;

namespace {

constexpr int kClientW = 640;
constexpr int kClientH = 360;
constexpr uint64_t kShareTimeoutMs = 20000;  // bounded: consent + WGC + MFT
constexpr uint64_t kCollectMs = 60000;       // bounded: frame collection
const char kWinId[] = "e2e-0f9c3a2e-1b4d-4c7a-9e2f-8a3d5b7c9e01";  // v4-style
// Test session key (64-char lowercase hex; test material, never secret).
const char kSessionKeyHex[] =
    "deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef";
const wchar_t kClass[] = L"RWH_MEDIA_E2E_WINDOW";

std::atomic<uint32_t> s_paint_count{0};

LRESULT CALLBACK TestWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_PAINT) {
    // Cycles shades per paint so consecutive repaints are
    // pixel-different (WGC emits frames on content changes).
    PAINTSTRUCT ps;
    HDC dc = ::BeginPaint(hwnd, &ps);
    RECT rc{};
    ::GetClientRect(hwnd, &rc);
    HBRUSH bg = ::CreateSolidBrush(RGB(30, 90, 160));
    ::FillRect(dc, &rc, bg);
    ::DeleteObject(bg);
    RECT inner{rc.left + 40, rc.top + 40, rc.right - 40, rc.bottom - 40};
    const uint32_t shade = s_paint_count.fetch_add(1) % 6u;
    HBRUSH fg = ::CreateSolidBrush(RGB(220u - 30u * shade, 180u, 60u));
    ::FillRect(dc, &inner, fg);
    ::DeleteObject(fg);
    ::EndPaint(hwnd, &ps);
    return 0;
  }
  return ::DefWindowProcW(hwnd, msg, wp, lp);
}

HWND CreateTestWindow() {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = TestWndProc;
  wc.hInstance = ::GetModuleHandleW(nullptr);
  wc.hCursor = nullptr;  // default cursor (the ANSI/wide IDI_ constant
                         // forms depend on the UNICODE define order —
                         // not worth it for a test window)
  wc.hbrBackground = nullptr;
  wc.lpszClassName = kClass;
  if (::RegisterClassExW(&wc) == 0) {
    if (::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
  }
  RECT rc{0, 0, kClientW, kClientH};
  const DWORD style = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME;
  if (!::AdjustWindowRectEx(&rc, style, FALSE, 0)) return nullptr;
  HWND hwnd = ::CreateWindowExW(0, kClass, L"RWH media e2e test", style,
                                100, 100, rc.right - rc.left,
                                rc.bottom - rc.top, nullptr, nullptr,
                                ::GetModuleHandleW(nullptr), nullptr);
  if (!hwnd) return nullptr;
  ::ShowWindow(hwnd, SW_SHOWNORMAL);
  ::RedrawWindow(hwnd, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  return hwnd;
}

// Bounded wait with periodic synchronous repaint (drives WGC frames;
// RDW_UPDATENOW paints without a message loop).
bool WaitForRepaint(const std::function<bool()>& pred, HWND hwnd,
                    uint64_t timeout_ms, uint32_t repaint_every_ms = 250) {
  const auto deadline =
      std::chrono::steady_clock::now() +
      std::chrono::milliseconds(static_cast<int64_t>(timeout_ms));
  auto last_repaint = std::chrono::steady_clock::now();
  for (;;) {
    if (pred()) return true;
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) return false;
    if (hwnd && now - last_repaint >= std::chrono::milliseconds(repaint_every_ms)) {
      last_repaint = now;
      ::RedrawWindow(hwnd, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

// Scans one annex-B access unit; returns the NAL types found (byte &
// 0x1F) in order. Empty when no start code is found.
std::vector<uint8_t> nalTypes(const std::vector<uint8_t>& au) {
  std::vector<uint8_t> types;
  size_t i = 0;
  while (i + 3 < au.size()) {
    // 3- or 4-byte start code (00 00 01 / 00 00 00 01).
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
      } else if (au[i + 2] == 1) {
        sc = 3;
        i += 3;
      }
      (void)sc;
      if (i < au.size()) types.push_back(au[i] & 0x1F);
    } else {
      i++;
    }
  }
  return types;
}

}  // namespace

TEST(MediaE2E, RealWindowToH264OverMediaChannel) {
  HWND hwnd = CreateTestWindow();
  ASSERT_NE(hwnd, nullptr) << "test window creation failed";

  // ------------------------------------------------- production pipeline
  win32::WgcCaptureSource source;
  app::PacedMfH264EncoderFactory encoder_factory;
  app::LatestFrameStore frames;
  core::CaptureSessionManager mgr(source, encoder_factory, frames);

  core::WindowRecord rec;
  rec.window_id = kWinId;
  rec.hwnd = win32::HwndKey(hwnd);
  rec.pid = ::GetCurrentProcessId();
  rec.width_px = kClientW;
  rec.height_px = kClientH;
  rec.dpi_scale_percent = 100;
  rec.visible = true;
  rec.surface_kind = core::WindowSurfaceKind::IndependentTopLevel;

  // ------------------------------- media channel (same wiring as runGui)
  app::PairedKeyStore key_store;
  key_store.acquire(kSessionKeyHex);  // test pairing epoch (not a secret)
  media::StreamRegistry streams;
  media::AeadCng aead;
  struct Shared : net::IMediaSharedProvider {
    core::CaptureSessionManager* m;
    explicit Shared(core::CaptureSessionManager* mgr) : m(mgr) {}
    std::vector<std::string> sharedWindowIds() const override {
      return m ? m->sharedWindowIds() : std::vector<std::string>{};
    }
  } shared{&mgr};
  struct Keys : net::IMediaKeyProvider {
    app::PairedKeyStore* s;
    explicit Keys(app::PairedKeyStore* store) : s(store) {}
    std::string latestKey() const override {
      return s ? s->latestKey() : std::string();
    }
    std::vector<std::string> activeKeys() const override {
      return s ? s->activeKeys() : std::vector<std::string>{};
    }
  } keys{&key_store};
  std::atomic<uint64_t> nonce_ctr{0};
  net::MediaServer::NonceSource nonce = [&nonce_ctr]() {
    std::array<uint8_t, 16> n{};
    const uint64_t v = nonce_ctr.fetch_add(1) * 0x9E3779B97F4A7C15;
    std::memcpy(n.data(), &v, 8);
    std::memcpy(n.data() + 8, &nonce_ctr, 8);
    return n;
  };
  net::MediaServer server(aead, streams, frames, keys, shared, nonce);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  const uint16_t mport = server.port(err);

  // ---------------------------------------------------------------- share
  const core::CaptureError ce = mgr.shareWindow(rec);
  if (ce == core::CaptureError::ConsentRequired) {
    server.stop();
    ::DestroyWindow(hwnd);
    GTEST_SKIP() << "WGC capture consent is a USER ACTION (B4): grant "
                 << "screen-capture access for this binary once at the PC "
                 << "(GraphicsCaptureAccess prompt), then re-run. The "
                 << "typed ConsentRequired path was returned as designed "
                 << "(no hang on the OS prompt).";
  }
  ASSERT_EQ(ce, core::CaptureError::None)
      << "shareWindow failed with a non-consent error: "
      << static_cast<int>(ce);

  // ------------------------------------------------ in-process media client
  // Handshake (§9.2): read the 16-byte host nonce, answer with
  // HMAC-SHA256(session_key, "rwh-media-v1|" || nonce).
  net::TcpSocket sock;
  ASSERT_TRUE(sock.connectTo("127.0.0.1", mport, err)) << err;
  // Bounded receives everywhere (the test must never hang on an idle
  // connection — e.g. a static window whose stream went quiet).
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
    std::array<uint8_t, 32> kb{};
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
    const auto d2 = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(5000);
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
  // paired key). Wait for it, then read the derived key/nonce prefix
  // from the SAME registry the server uses (in-process convenience).
  const bool registered = WaitForRepaint(
      [&streams] { return streams.size() == 1u; }, hwnd, 5000);
  ASSERT_TRUE(registered)
      << "stream not registered (shared=" << mgr.sharedCount()
      << ", key_store=" << key_store.size() << ")";
  const media::MediaStream* ms = streams.find(kWinId);
  ASSERT_NE(ms, nullptr);

  // ------------------------------------------------- collect + verify AUs
  // WGC emits frames only on CONTENT CHANGE. Paint from THIS thread
  // (the window's OWNING thread): RDW_UPDATENOW then processes
  // WM_PAINT synchronously inline — no message pump needed (the
  // RW-H-011 pattern). A separate repaint thread would DEADLOCK:
  // cross-thread RDW_UPDATENOW waits for the owning thread to handle
  // WM_PAINT, and this thread never pumps while it collects (measured
  // 2026-12-01: repaint thread stuck in RedrawWindow, the test hung
  // forever in repaint.join()).
  uint32_t packet_counter = 0;  // §9.4 per-connection nonce counter
  size_t access_units = 0;
  size_t keyframes = 0;
  bool first_was_keyframe = false;
  bool first_valid_h264 = false;
  const auto collect_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(kCollectMs);
  auto last_repaint = std::chrono::steady_clock::now();
  while (std::chrono::steady_clock::now() < collect_deadline) {
    if (access_units >= 8) break;  // also covers a full batch envelope
    uint8_t hbuf[media::kMediaHeaderBytes];
    size_t got = 0;
    bool have_header = false;
    while (got < sizeof(hbuf)) {
      const auto now = std::chrono::steady_clock::now();
      if (now >= collect_deadline) break;
      if (now - last_repaint >= std::chrono::milliseconds(200)) {
        last_repaint = now;
        ::RedrawWindow(hwnd, nullptr, nullptr,
                       RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
      }
      const std::int64_t n = sock.recvSome(hbuf + got, sizeof(hbuf) - got, err);
      if (n < 0) continue;  // recv TIMEOUT (idle channel): keep collecting
                            // (deadline-bounded) — a timeout is NOT a close
      if (n == 0) break;  // peer closed: stop collecting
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
      if (std::chrono::steady_clock::now() >= collect_deadline) break;
      const std::int64_t n = sock.recvSome(ct.data() + got, h.payload_len - got,
                                          err);
      if (n < 0) continue;  // recv timeout: keep collecting (bounded)
      if (n == 0) break;  // peer closed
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
      break;  // auth failure: stop (and report below)

    const bool is_kf = (h.flags & media::kFlagKeyframe) != 0;
    access_units++;
    if (is_kf) keyframes++;
    if (access_units == 1) {
      first_was_keyframe = is_kf;
      // Real H.264 validation: annex-B start code + NAL types. The
      // MFT's first output is a stream-start IDR with in-band SPS/PPS
      // (NAL types 7/8/5).
      const auto types = nalTypes(pt);
      bool has_idr = false, has_sps = false;
      for (uint8_t t : types) {
        if (t == 5) has_idr = true;
        if (t == 7) has_sps = true;
      }
      first_valid_h264 = !types.empty() && has_idr && has_sps;
    }
  }
  sock.close();

  // ---------------------------------------------------------------- verify
  const auto metrics = mgr.metrics(kWinId);
  if (access_units == 0) {
    server.stop();
    mgr.unshareWindow(kWinId);
    ::DestroyWindow(hwnd);
    const uint64_t encoded = frames.encodedTotal();
    if (encoded == 0) {
      GTEST_SKIP() << "no H.264 output produced in this session context "
                   << "(encoded=" << encoded
                   << ", encoder_error=\"" << frames.firstError()
                   << "\", manager_errors=" << metrics.error_count
                   << "). Measured: WGC live capture needs a visible "
                   << "window (interactive session) + consent (B4); run "
                   << "via schtasks in the user session. The non-gated "
                   << "path (wiring, handshake, framing) is covered by "
                   << "media_server_test + the selftest.";
    }
    FAIL() << "frames were encoded (" << encoded
           << ") but NONE arrived on the media channel — production "
              "wiring defect (packets=" << server.packetsSent()
           << "). encoder_error=\"" << frames.firstError()
           << "\" manager_errors=" << metrics.error_count;
  }

  EXPECT_TRUE(first_was_keyframe)
      << "PROTOCOL §9.5: the first packet on a (re)start MUST be a "
         "keyframe; got " << access_units << " packets, " << keyframes
      << " keyframes";
  EXPECT_TRUE(first_valid_h264)
      << "first access unit is not a valid H.264 stream-start (want "
         "annex-B NALs incl. SPS + IDR; this is the real MFT output)";

  // Measurable result (recorded in the test log; stable token for
  // report extraction — the vendored gtest has no testing::Info):
  std::fprintf(stdout, "RWH-E2E media_channel_au=%zu keyframes=%zu "
               "encoded_total=%llu packets_sent=%llu\n",
               access_units, keyframes,
               static_cast<unsigned long long>(frames.encodedTotal()),
               static_cast<unsigned long long>(server.packetsSent()));
  std::fflush(stdout);

  // ------------------------------------------------------------ teardown
  // unshareWindow is synchronous: it stops the session, JOINS the
  // worker (encoder teardown: best-effort drain + EOS — bounded, can
  // take seconds for an in-flight batch) and only THEN releases the
  // adapter surface (measured order in capture_session_manager.cpp).
  server.stop();
  const core::CaptureError ue = mgr.unshareWindow(kWinId);
  EXPECT_EQ(ue, core::CaptureError::None);
  ASSERT_TRUE(
      WaitForRepaint([&source] { return source.surfaceCount() == 0u; },
                     hwnd, 5000))
      << "surface still open: " << source.surfaceCount();
  EXPECT_FALSE(mgr.isShared(kWinId));
  ::DestroyWindow(hwnd);
}
