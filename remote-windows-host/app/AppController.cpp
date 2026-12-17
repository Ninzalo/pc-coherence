
#include "app/AppController.hpp"

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iterator>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "app/Logger.hpp"
#include "app/LatestFrameStore.hpp"
#include "app/PairedKeyStore.hpp"
#include "app/SessionAuth.hpp"
#include "app/TrayController.hpp"
#include "app/window_emitter.hpp"
#include "core/catalog.hpp"
#include "core/catalog_service.hpp"
#include "core/catalog_source_composite.hpp"
#include "core/capture_encoder.hpp"
#include "core/pairing.hpp"
#include "core/protocol_types.hpp"
#include "core/source_ip_policy.hpp"
#include "media/hmac_sha256.hpp"
#include "media/media_framing.hpp"
#include "media/stream_registry.hpp"
#include "network/media_server.hpp"
#include "network/signaling_client.hpp"
#include "network/signaling_server.hpp"

#ifdef _WIN32
#include "app/PacedMfH264Encoder.hpp"
#include "app/Win32Env.hpp"
#include "app/Win32PairingCodePipe.hpp"
#include "core/capture_session_manager.hpp"
#include "core/dispatch_queue.hpp"
#include "core/input_router.hpp"
#include "core/power_service.hpp"
#include "core/window_control.hpp"
#include "core/app_close_service.hpp"
#include "core/resize_service.hpp"
#include "core/frame_rate_service.hpp"
#include "core/window_registry.hpp"
#include "media/aead_cng.hpp"
#include "win32/catalog/PackagedAppSource.hpp"
#include "win32/catalog/StartMenuSource.hpp"
#include "win32/catalog/Win32Launcher.hpp"
#include "win32/catalog/Win32ProcessProbe.hpp"
#include "win32/catalog/Win32ProcessTree.hpp"
#include "win32/catalog/Win32ProcessWaiter.hpp"
#include "win32/capture/WgcCaptureSource.hpp"
#include "win32/input/Win32SendInput.hpp"
#include "win32/power/Win32PowerAction.hpp"
#include "win32/power/Win32PrivilegeChecker.hpp"
#include "win32/windows/Win32WindowControl.hpp"
#include "win32/windows/Win32WindowResize.hpp"
#include "win32/windows/Win32WindowSource.hpp"
#endif

using namespace remotewindows;

namespace {

std::string hostName() {
#ifdef _WIN32
  wchar_t buf[64] = {0};
  DWORD n = 64;
  if (GetComputerNameW(buf, &n)) {
    std::string s;
    for (DWORD i = 0; i < n; ++i) s += (char)buf[i];
    return s;
  }
#endif
  return "windows-host";
}

// Machine-readable selftest report (consumed by the build/test runner).
// Keys are stable machine-readable English; values never contain secrets.
// Existing keys must stay (runner contract); RW-H-009 ADDS
// catalog_entries / launch / launch_unknown only.
void printSelftest(const remotewindows::app::SelftestResult& res) {
  std::printf("{\"selftest\":true,\"passed\":%s,\"stage\":\"%s\","
              "\"port\":%u,\"reply_kind\":\"%s\",\"envelopes\":%zu,"
              "\"pairing\":\"%s\",\"reply_kinds\":\"%s\","
              "\"error\":\"%s\","
              "\"catalog_entries\":%zu,\"launch\":\"%s\","
              "\"launch_unknown\":\"%s\","
              "\"media_handshake\":\"%s\","
              "\"media_handshake_reject\":\"%s\","
              "\"media_keyframe\":\"%s\",\"media_packets\":%zu}\n",
              res.passed ? "true" : "false", res.stage.c_str(),
              (unsigned)res.port, res.reply_kind.c_str(), res.envelopes,
              res.pairing.c_str(), res.reply_kinds.c_str(),
              res.error.c_str(), res.catalog_entries, res.launch.c_str(),
              res.launch_unknown.c_str(), res.media_handshake.c_str(),
              res.media_handshake_reject.c_str(), res.media_keyframe.c_str(),
              res.media_packets);
}

// SignalingServer::Handler is stateless with respect to connections
// (per-connection worker threads); the detached workers may briefly run
// onDisconnection after stop(). Wait for them to drain before the
// handler (and its session map) is destroyed.
void drainConnectionWorkers() {
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
}

// RW-H-009 selftest fakes: deterministic, in-memory, NO real processes.
// The selftest must stay safe on any machine (incl. non-interactive SSH
// runner sessions) and deterministic for the runner.
class SelftestCatalogSource : public core::CatalogSource {
 public:
  std::vector<core::CatalogRecord> scan() override {
    // Three synthetic entries with FAKE launch targets (never real paths:
    // the fake launcher does not execute them).
    const std::pair<const char*, const char*> apps[] = {
        {"File Explorer", "fake://selftest/explorer.lnk"},
        {"Notepad", "fake://selftest/notepad.lnk"},
        {"Access", "fake://selftest/access.lnk"},
    };
    std::vector<core::CatalogRecord> out;
    out.reserve(std::size(apps));
    for (const auto& [name, target] : apps) {
      core::CatalogRecord r;
      r.display_name = name;
      r.identity_key = core::normalizeIdentity(name);
      r.launch_target = target;
      r.source = "start_menu";
      r.priority = 10;
      r.available = true;
      r.icon_ref = "";
      r.app_id = core::makeAppId(r.identity_key, r.launch_target);
      out.push_back(std::move(r));
    }
    return out;
  }
};

class SelftestLauncher : public core::AppLauncher {
 public:
  core::LaunchOutcome launch(const core::LaunchRequest&) override {
    // Always ok, pid 4242 (deterministic). Never launches anything.
    return core::LaunchOutcome{true, "", "", 4242};
  }
};

class SelftestProbe : public core::ProcessProbe {
 public:
  bool isAlive(uint32_t) override { return true; }  // always alive
};

// ---------------------------------------------------------------------------
// RW-H-014 media-channel fakes + adapters (selftest + production wiring).
// Deterministic, in-process, side-effect-free: the selftest NEVER touches
// WGC capture or the MFT encoder (those are the consent-gated,
// Windows-runner integration test's domain).

// Deterministic fake AEAD for the channel-logic selftest: "seal" appends
// a 16-byte tag of 0xA5; "open" verifies + strips it. The real AES-256-
// GCM backend (media::AeadCng, WIN32) is verified by the RW-H-007 test
// vectors + the win32_media_e2e_test integration test.
class SelftestAead : public media::IAead {
 public:
  bool seal(const uint8_t*, const uint8_t*, const uint8_t* in, size_t in_len,
            uint8_t* out, size_t& out_len) const override {
    std::memcpy(out, in, in_len);
    for (size_t i = 0; i < media::kMediaGcmTagBytes; i++)
      out[in_len + i] = 0xA5;
    out_len = in_len + media::kMediaGcmTagBytes;
    return true;
  }
  bool open(const uint8_t*, const uint8_t*, const uint8_t* in, size_t in_len,
            uint8_t* out, size_t& out_len) const override {
    if (in_len < media::kMediaGcmTagBytes) return false;
    for (size_t i = 0; i < media::kMediaGcmTagBytes; i++)
      if (in[in_len - media::kMediaGcmTagBytes + i] != 0xA5) return false;
    std::memcpy(out, in, in_len - media::kMediaGcmTagBytes);
    out_len = in_len - media::kMediaGcmTagBytes;
    return true;
  }
};

// Fake encoded-frame source: one window ("selftest-win"), frame 0 is a
// keyframe (§9.5), later frames advance frame_seq one per poll (a fresh
// frame per tick — loopback clients always keep up).
class SelftestMediaFrames : public net::IMediaFrameProvider {
 public:
  static constexpr const char* kWindow = "selftest-win";
  std::optional<core::EncodedFrame> latest(
      const std::string& window_id) const override {
    if (window_id != kWindow) return std::nullopt;
    std::lock_guard<std::mutex> lk(mu_);
    if (next_ == 0) {
      core::EncodedFrame f;
      f.window_id = kWindow;
      f.frame_seq = 0;
      f.keyframe = true;
      // Fake annex-B access unit (SPS NAL prefix) — never real pixels.
      f.payload = {0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x1e};
      next_ = 1;
      return f;
    }
    core::EncodedFrame f;
    f.window_id = kWindow;
    f.frame_seq = next_++;
    f.keyframe = false;
    f.payload = {'m', 'e', 'd', 'i'};
    return f;
  }
  std::vector<std::string> knownWindowIds() const override {
    return {kWindow};
  }

 private:
  mutable std::mutex mu_;
  mutable uint32_t next_ = 0;
};

class SelftestMediaShared : public net::IMediaSharedProvider {
 public:
  std::vector<std::string> sharedWindowIds() const override {
    return {SelftestMediaFrames::kWindow};
  }
};

// Adapts the app-layer paired-key store to the media server's key view
// (PROTOCOL §9.2 handshake verification + §9.3 stream-key derivation).
class KeyStoreKeyProvider : public net::IMediaKeyProvider {
 public:
  explicit KeyStoreKeyProvider(const app::PairedKeyStore* store)
      : store_(store) {}
  std::string latestKey() const override {
    return store_ ? store_->latestKey() : std::string();
  }
  std::vector<std::string> activeKeys() const override {
    return store_ ? store_->activeKeys() : std::vector<std::string>{};
  }

 private:
  const app::PairedKeyStore* store_;
};

// 16 random bytes per §9.2 host nonce (CSPRNG in production and
// selftest; never logged).
net::MediaServer::NonceSource mediaNonceSource() {
  return []() -> std::array<uint8_t, 16> {
    std::array<uint8_t, 16> n{};
    std::random_device rd;
    for (auto& b : n) b = static_cast<uint8_t>(rd());
    return n;
  };
}

// 64-char lowercase hex -> 32 raw bytes; false on any malformed input.
bool hexTo32(const std::string& hex, std::array<uint8_t, 32>& out) {
  if (hex.size() != 64) return false;
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  for (size_t i = 0; i < 32; i++) {
    const int hi = val(hex[2 * i]);
    const int lo = val(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  return true;
}

// Reads exactly `n` bytes (bounded deadline; false on timeout/close).
bool readExact(net::TcpSocket& s, uint8_t* buf, size_t n,
               std::chrono::milliseconds timeout, std::string& err) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  size_t got = 0;
  while (got < n) {
    if (std::chrono::steady_clock::now() >= deadline) {
      err = "timeout";
      return false;
    }
    std::int64_t rc = s.recvSome(buf + got, n - got, err);
    if (rc <= 0) return false;
    got += static_cast<size_t>(rc);
  }
  return true;
}

#ifdef _WIN32
// RW-H-014 (H-FOUND): the production window-discovery sink. Forwards
// every live top-level observation into the portable WindowRegistry
// (FR-03: event-driven where possible + reconciliation scans) and
// drives the capture pipeline off the resulting notifications:
//
//  * launch sessions are re-registered on every notification pass
//    (LaunchService keeps the session table; the registry correlates
//    windows to sessions — ADR-0006);
//  * when a live launch session disappears, the windows that belonged
//    to it are unshared (FR-04: release only that source's resources);
//  * every announced/re-announced session-associated
//    IndependentTopLevel window is explicitly shared (the manager's
//    auto-share policy additionally covers session-correlated
//    auxiliary windows — FR-03: dialogs appear without manual
//    selection; FR-04: the parent stream stays alive).
//
// Callbacks arrive on the Win32WindowSource hook thread; all sinks
// target thread-safe objects (registry, manager, launch service).
// Stable structured token for the typed capture error (the app layer
// logs the token only — never OS error text).
const char* captureErrorToken(core::CaptureError e) {
  switch (e) {
    case core::CaptureError::None: return "none";
    case core::CaptureError::ConsentRequired: return "consent_required";
    case core::CaptureError::SourceClosed: return "source_closed";
    case core::CaptureError::SourceUnavailable: return "source_unavailable";
    case core::CaptureError::InternalError: return "internal_error";
  }
  return "unknown";
}

// HI-BOX-NO-VIDEO-FIX-V3 (Fix 2): stable token for the window's
// surface kind — a structured log field only (never window contents).
const char* surfaceKindToken(core::WindowSurfaceKind k) {
  return k == core::WindowSurfaceKind::IndependentTopLevel ? "top_level"
                                                           : "child_control";
}

class ProductionWindowSink : public win32::WindowSourceSink {
 public:
  core::WindowRegistry* registry;
  core::CaptureSessionManager* capture_mgr;
  core::LaunchService* launch;
  app::Logger* log;  // app-qualified: this struct is at global scope
  // RW-H-017 (H-WINDOWS): window lifecycle EMISSION — turns every
  // registry notification into window_announce / window_remove
  // envelopes (Update/Reannounce ride the documented re-announce
  // workaround) and pushes them to the PAIRED signaling connections
  // only. nullptr = no emission (pre-RW-H-017 behavior).
  app::WindowSignalEmitter* emitter;
  std::set<std::string> live_sessions;  // last observed launch sessions
  // HI-BOX-NO-VIDEO-FIX (Fix 1): the launch sessions this sink has
  // already anchored (once per session — the deterministic anchor is
  // claimed on the batch where its primary window first has geometry).
  std::set<std::string> anchored_sessions;
  // HI-BOX-NO-VIDEO-FIX-V3 (Fix 2): (window_id, rejection token) pairs
  // already logged — a gate rejection is logged ONCE per window per
  // reason (bounded: a flapping window or a desktop full of uncorrelated
  // windows cannot flood host.log; a window that changes reason — e.g.
  // becomes minimized — logs the new token once).
  std::set<std::pair<std::string, std::string>> gate_reject_logged_;
  // FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13: launch sessions this
  // sink has already logged the launch.session diagnostic for (ONCE per
  // session — session id, app_id, activation pid; settles the packaged
  // broker/bootstrapper sub-reason on the next live run, structured and
  // title-free). Bounded: pruned with the session table like
  // anchored_sessions (a relaunch gets a fresh session id anyway).
  std::set<std::string> launch_logged_sessions_;

  // HI-BOX-WGC-CLOAK-FIX: the un-cloak adapter for cloaked share
  // targets (win32/windows/Win32WindowControl.hpp). The dispatch
  // worker ENQUEUES a cloaked share target's hwnd token (queueUncloak);
  // the dedicated un-cloak worker runs the Win32 calls. Wired before
  // window_source.start() (AppController wires the sink fields before
  // start()). nullptr = no un-cloak (the pre-fix behavior).
  win32::Win32WindowControl* uncloak_control = nullptr;

  // HI-BOX-CLOSE-FREEZE-PHASE3: the dispatch worker starts here. It is
  // inert until items arrive — items only arrive via onWindowEvent/
  // onScan, which the window source calls only after every public
  // pointer below has been assigned AND window_source.start() has run
  // (AppController wires the sink fields before start()).
  ProductionWindowSink() {
    dispatch_worker_ = std::thread([this] { dispatchWorkerLoop(); });
    // HI-BOX-WGC-CLOAK-FIX: the un-cloak worker starts here too —
    // inert until queueUncloak delivers (the only producer).
    uncloak_worker_ = std::thread([this] { uncloakWorkerLoop(); });
  }
  // Defensive join. The GUARANTEE is the explicit stopDispatch() in
  // AppController's teardown (right after window_source.stop(), before
  // the signaling emitter is destroyed by scope teardown — the worker
  // processes items that call emitter->...). If stopDispatch() ran,
  // this is a no-op; if it did NOT (a future refactor removing it),
  // the destructor join races the emitter's scope destruction — the
  // teardown-order comment in AppController::run documents the
  // contract.
  ~ProductionWindowSink() override { stopDispatch(); }

  // HI-BOX-CLOSE-FREEZE-PHASE3: stop the dispatch worker (bounded
  // shutdown — pending items are discarded with the queue). Call AFTER
  // window_source.stop() (the producer is stopped) and BEFORE the
  // signaling emitter / capture manager / registry are destroyed.
  // HI-BOX-WGC-CLOAK-FIX: the un-cloak worker stops here too (pending
  // un-cloaks are discarded with the queue — a lost un-cloak is
  // re-triggered by the next Reannounce / share re-assert through the
  // gate path). The join is unbounded-by-design like the dispatch
  // worker's: a wedged ShowWindow blocks shutdown exactly like every
  // existing thread join in this codebase (the liveness markers
  // localize it).
  void stopDispatch() {
    {
      std::lock_guard<std::mutex> lk(uncloak_mu_);
      uncloak_stopped_ = true;
    }
    uncloak_cv_.notify_all();
    if (uncloak_worker_.joinable()) uncloak_worker_.join();
    dispatch_queue_.stop();
    if (dispatch_worker_.joinable()) dispatch_worker_.join();
  }

  void onWindowEvent(const core::WindowEvent& event) override {
    // HI-BOX-CLOSE-FREEZE-PHASE3: HAND-OFF — the hook thread never
    // runs the pipeline. Pre-fix it did (registry apply + syncLaunch
    // Sessions + drainTerminatedStreams + emitter broadcast + capture
    // manager, all synchronous): one wedgeable step on the hook thread
    // dead-stopped BOTH the event path and the scan path at once (the
    // 2026-12-10 wedge: zero window events after the first destroy, a
    // second launch unannounced 4+ min). The worker applies the event
    // through the registry; the hook thread only enqueues (bounded,
    // non-blocking — push() never waits on anything that can wedge).
    core::DispatchItem item;
    item.kind = core::DispatchItem::kEvent;
    item.event = event;
    pushWithOverflowLog(std::move(item));
  }
  // Unchanged: a cheap registry-sequence read (mutex-held, no outward
  // calls) on the hook thread — the scan item carries the baseline.
  void onScanStarted() override { scan_seq_ = registry->eventSequence(); }
  void onScan(const std::vector<core::NativeWindowInfo>& scan) override {
    core::DispatchItem item;
    item.kind = core::DispatchItem::kScan;
    item.scan = scan;
    item.scan_started_at = scan_seq_;
    pushWithOverflowLog(std::move(item));
    // HI-BOX-CLOSE-FREEZE-PHASE3: scanner-liveness HEARTBEAT (hook
    // thread) — every 15th scan (~30 s at the 2 s cadence). The next
    // live E2E localizes ANY residual block from it: a heartbeat that
    // STOPS localizes the hook thread (window-API/pump wedge); a
    // heartbeat that CONTINUES with a GROWING `queued` localizes the
    // dispatch worker (a sink-side step wedged); `dropped` > 0 with a
    // stable `queued` means the worker keeps up but the desktop
    // outpaced it (overflow drops — level-triggered convergence).
    if (++scan_count_ % 15 == 0 && log) {
      log->write(app::LogLevel::Info, "capture.scanner_liveness",
                 {{"scan_seq", std::to_string(scan_seq_)},
                  {"queued", std::to_string(dispatch_queue_.size())},
                  {"dropped", std::to_string(dispatch_queue_.dropped_total())}});
    }
  }

 private:
  uint64_t scan_seq_ = 0;
  // HI-BOX-CLOSE-FREEZE-PHASE3: bounded dispatch hand-off (hook thread
  // enqueues; the worker runs the pipeline). core/dispatch_queue.hpp
  // carries the level-triggered convergence argument (drop/coalesce is
  // safe: the ~2 s reconciliation scan is the convergence backstop).
  core::DispatchQueue dispatch_queue_;
  std::thread dispatch_worker_;
  uint64_t scan_count_ = 0;       // hook thread only (onScan)
  uint64_t last_overflow_logged_ = 0;  // hook thread only (push path)

  // HI-BOX-WGC-CLOAK-FIX: un-cloak hand-off (dispatch worker enqueues;
  // the dedicated worker runs the Win32 calls — ShowWindow /
  // SetForegroundWindow cross threads and can block on a hung owner,
  // the wedge class: they must never run on the dispatch worker).
  // Bounded queue: a push onto a full queue is DROPPED — the next
  // Reannounce / share re-assert through the gate path re-enqueues
  // (level-triggered convergence, the dispatch queue's argument).
  static constexpr size_t kUncloakQueueCap = 64;
  std::mutex uncloak_mu_;
  std::condition_variable uncloak_cv_;
  std::deque<std::string> uncloak_queue_;  // hwnd tokens only
  bool uncloak_stopped_ = false;
  std::thread uncloak_worker_;

  void queueUncloak(const std::string& hwnd_token) {
    {
      std::lock_guard<std::mutex> lk(uncloak_mu_);
      if (uncloak_stopped_) return;
      if (uncloak_queue_.size() >= kUncloakQueueCap) return;  // bounded: drop
      uncloak_queue_.push_back(hwnd_token);
    }
    uncloak_cv_.notify_one();
  }

  // The un-cloak worker: pops hwnd tokens and runs the bounded
  // un-cloak (Win32WindowControl::uncloak — restore-if-minimized +
  // the documented foreground escalation; DWM composites a
  // foregrounded window and the cloak lifts). Structured log per item
  // (window CONTENTS are never logged — AGENTS rule 9): the hwnd token
  // + the stable outcome token.
  void uncloakWorkerLoop() {
    for (;;) {
      std::string token;
      {
        std::unique_lock<std::mutex> lk(uncloak_mu_);
        uncloak_cv_.wait_for(lk, std::chrono::milliseconds(200), [this] {
          return !uncloak_queue_.empty() || uncloak_stopped_;
        });
        if (uncloak_stopped_ && uncloak_queue_.empty()) return;
        if (uncloak_queue_.empty()) continue;  // timeout: re-check stop
        token = uncloak_queue_.front();
        uncloak_queue_.pop_front();
      }
      if (!uncloak_control) continue;
      const win32::UncloakOutcome outcome = uncloak_control->uncloak(token);
      if (log) {
        const char* tok = "unknown";
        switch (outcome) {
          case win32::UncloakOutcome::InvalidToken:
            tok = "invalid_token";
            break;
          case win32::UncloakOutcome::AlreadyComposited:
            tok = "already_composited";
            break;
          case win32::UncloakOutcome::Uncloaked:
            tok = "uncloaked";
            break;
          case win32::UncloakOutcome::StillCloaked:
            tok = "still_cloaked";
            break;
        }
        log->write(app::LogLevel::Info, "window.uncloak",
                   {{"hwnd", token}, {"result", tok}});
      }
    }
  }

  void pushWithOverflowLog(core::DispatchItem item) {
    dispatch_queue_.push(std::move(item));
    // Overflow logging: the FIRST drop, then every 50th (bounded — a
    // sustained worker wedge logs ~once per 50 drops, not per push).
    const uint64_t dropped = dispatch_queue_.dropped_total();
    if (dropped > last_overflow_logged_ &&
        (last_overflow_logged_ == 0 ||
         dropped - last_overflow_logged_ >= 50)) {
      if (log) {
        log->write(app::LogLevel::Warn, "capture.dispatch_overflow",
                   {{"dropped", std::to_string(dropped)},
                    {"queued", std::to_string(dispatch_queue_.size())}});
      }
      last_overflow_logged_ = dropped;
    }
  }

  // The dispatch worker: pops items and runs the FULL sink pipeline on
  // THIS thread — registry apply/reconcile + syncLaunchSessions +
  // drainTerminatedStreams + the notification loop (capture manager +
  // emitter). The hook thread is immune to whatever can wedge in here.
  // Item processing is UNBOUNDED by design (a wedged item blocks
  // shutdown-join like every existing thread join in this codebase);
  // the liveness markers above localize it.
  //
  // HI-BOX-SCANNER-WEDGE-PHASE4 (H-FOUND): scanner-staleness WATCHDOG.
  // Scan items are produced ONLY by the window-source hook thread (~2 s
  // cadence). If the hook thread dies or wedges, scans stop AND the
  // capture.scanner_liveness heartbeat (which lives ON the hook thread)
  // goes silent — so from the OUTSIDE a silent heartbeat cannot tell
  // "hook dead" from "worker dead". This watchdog runs on the worker
  // (the thread guaranteed alive while the app runs): it wakes every
  // kWatchdogPollMs while idle and, if NO scan item has arrived for
  // kScannerStaleMs, logs capture.scanner_dead ONCE (last_scan_seq +
  // stale_ms) so the next live E2E localizes a dead hook thread from
  // OUTSIDE without guessing. Worker-thread-local state — no
  // synchronization. stop() still wakes a blocked pop_for promptly.
  void dispatchWorkerLoop() {
    core::DispatchItem item;
    constexpr int64_t kWatchdogPollMs = 2000;
    constexpr int64_t kScannerStaleMs = 60000;
    const auto now_ms = [] {
      return std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now().time_since_epoch())
          .count();
    };
    int64_t last_scan_ms = now_ms();
    uint64_t last_scan_seq = 0;
    bool scanner_dead_logged = false;
    for (;;) {
      if (!dispatch_queue_.pop_for(item,
                                   std::chrono::milliseconds(kWatchdogPollMs))) {
        if (dispatch_queue_.stopped()) break;  // clean shutdown
        // Idle timeout — check scanner staleness (hook-thread liveness).
        const int64_t stale_ms = now_ms() - last_scan_ms;
        if (stale_ms > kScannerStaleMs && !scanner_dead_logged) {
          if (log) {
            log->write(app::LogLevel::Warn, "capture.scanner_dead",
                       {{"last_scan_seq", std::to_string(last_scan_seq)},
                        {"stale_ms", std::to_string(stale_ms)}});
          }
          scanner_dead_logged = true;
        }
        continue;
      }
      const auto t0 = std::chrono::steady_clock::now();
      if (item.kind == core::DispatchItem::kEvent) {
        handleNotifications(registry->applyEvent(item.event));
      } else {
        handleNotifications(
            registry->reconcile(item.scan, item.scan_started_at));
        // A scan item arrived => the hook thread is ALIVE. Reset the
        // watchdog (and allow a fresh scanner_dead if it dies again).
        last_scan_ms = now_ms();
        last_scan_seq = item.scan_started_at;
        scanner_dead_logged = false;
      }
      // HI-BOX-WINDOW-REGISTRY-CORROBORATED-REMOVE: windows the batch
      // KEPT despite a scan miss (the IsWindow liveness probe confirmed
      // them alive — the persistent enumeration miss is the production
      // bug this fix addresses). Structured INFO per keep — window
      // uuid + reason token only, NEVER window contents: a live E2E
      // confirms the fix is actively saving windows from this line,
      // and a keep episode that never clears localizes a persistent
      // enumeration miss from OUTSIDE.
      if (registry && log) {
        for (const auto& keep : registry->drainCorroboratedKeeps()) {
          log->write(app::LogLevel::Info, "window_keep_corroborated",
                     {{"window", keep.window_id},
                      {"reason", "scan_miss_iswindow_alive"}});
        }
      }
      // FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13: the lineage
      // attributions this batch recorded — a window owned by a BOUNDED
      // DESCENDANT of a session's activation pid claimed that session's
      // anchor (the packaged AppX broker/bootstrapper case). Structured
      // INFO per attribution — session id, app_id, activation pid,
      // window-owner pid, lineage depth ONLY, NEVER window contents
      // (house rule). This is the lineage evidence the fix requires to
      // be logged; with launch.session (activation_pid) and
      // gate_rejected (owner_pid) it makes the packaged pid divergence
      // fully visible in host.log. Bounded: the registry caps the drain
      // buffer (oldest dropped — the corroborated-keeps pattern), so an
      // undrained registry cannot grow without bound.
      if (registry && log) {
        for (const auto& att : registry->drainLineageAttributions()) {
          // app_id: the launch session table is keyed by app_id and the
          // attribution carries the session id — a bounded scan (lineage
          // claims are rare: once per window). A vanished session logs
          // an empty app_id (the pid evidence still lands).
          std::string app_id;
          if (launch) {
            for (const auto& [aid, ls] : launch->sessions()) {
              if (ls.application_session_id == att.session_id) {
                app_id = aid;
                break;
              }
            }
          }
          log->write(app::LogLevel::Info, "window.lineage_attributed",
                     {{"window", att.window_id},
                      {"session", att.session_id},
                      {"app_id", app_id},
                      {"activation_pid", std::to_string(att.activation_pid)},
                      {"owner_pid", std::to_string(att.owner_pid)},
                      {"depth", std::to_string(att.depth)}});
        }
      }
      // Slow-item marker: an item that took > 2 s (the encoder smoke
      // at ~1-2 s is the normal worst case). If it eventually RETURNS,
      // this localizes the slow step in host.log; a WEDGED item never
      // returns — the scanner_liveness heartbeat's growing `queued`
      // localizes that case instead.
      const auto ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - t0)
              .count();
      if (ms > 2000 && log) {
        log->write(app::LogLevel::Warn, "capture.dispatch_slow",
                   {{"kind", item.kind == core::DispatchItem::kEvent
                                 ? "event"
                                 : "scan"},
                    {"ms", std::to_string(ms)}});
      }
    }
  }

  void handleNotifications(const std::vector<core::RegistryNotification>& ns) {
    syncLaunchSessions();
    drainTerminatedStreams();
    for (const core::RegistryNotification& n : ns) processNotification(n);
  }

  // HI-BOX-MFT-STALL-FIX (work item 2): drain TERMINALLY ended capture
  // sessions (encoder_recycle_exhausted) and notify paired clients so
  // the dead video window is torn down. HI-BOX-CLOSE-FREEZE-PHASE3:
  // this runs on the DISPATCH WORKER thread (the sink hands every
  // notification to the worker; the window-source hook thread only
  // enqueues) — the worker is the thread guaranteed stopped
  // (stopDispatch(), called right after window_source.stop()) before
  // the signaling emitter is destroyed by scope teardown. The
  // exhaustion signal originates on the capture WORKER thread (destroyed
  // LAST), so emitting window_remove directly from there would be a
  // shutdown use-after-free; the manager queues the window instead
  // (drainTerminatedWindows) and THIS thread drains it. Reuses the
  // emitter's canonical Remove path (announced_ check + erase +
  // buildRemove + broadcastToPaired) via a synthesized Remove
  // notification — the window is still registry-tracked (no natural
  // Remove fires for it) and the client's handleWindowRemove is
  // reason-agnostic, so reason=share_stopped tears down the frozen
  // window. No new wire surface; no client change.
  void drainTerminatedStreams() {
    if (!emitter || !capture_mgr) return;
    for (const std::string& wid : capture_mgr->drainTerminatedWindows()) {
      core::RegistryNotification n;
      n.kind = core::RegistryNotificationKind::Remove;
      n.window_id = wid;
      n.remove_reason = "share_stopped";
      // A Remove is never a first announce, so onNotification returns
      // false; the window_remove broadcast fires for an announced window.
      emitter->onNotification(n);
      if (log) {
        log->write(app::LogLevel::Info, "capture.stream_end_notified",
                   {{"window", wid}, {"reason", "share_stopped"}});
      }
    }
  }

  // One registry notification through the full app pipeline: capture
  // policy -> emission -> explicit-share gate. Shared by the
  // event/scan delivery loop AND the Fix-1 launch-flow anchor
  // Reannounces (syncLaunchSessions) — the anchor's Reannounce must
  // ride the SAME pipeline so a visible anchored window starts
  // capturing in the batch that anchors it.
  void processNotification(const core::RegistryNotification& n) {
    capture_mgr->onRegistryNotification(n);
    // HI-BOX-CLOSE-FREEZE-PHASE2: chain marker — the dispatch thread
    // SAW the destroy news and queued the teardown (Remove is deferred
    // to the manager's teardown thread; the completion marker is
    // capture.window_released via the encoded sink). queued-
    // without-released localizes a teardown thread wedged inside
    // unshareWindow; the [wgc] stderr markers localize the wedge step.
    if (n.kind == core::RegistryNotificationKind::Remove && log) {
      // HI-BOX-WINDOW-REGISTRY-CORROBORATED-REMOVE: remove_reason
      // disambiguates the two Remove sources the diagnosis confused
      // under the hardcoded trigger label: "closed" = explicit DESTROY
      // win-event, "unavailable" = reconcile scan miss.
      log->write(app::LogLevel::Info, "capture.unshare_queued",
                 {{"window", n.window_id}, {"trigger", "registry_remove"},
                  {"remove_reason", n.remove_reason}});
    }
    // RW-H-017: emit the window lifecycle to paired clients (the
    // capture path above is unchanged).
    // HI-BOX-NO-VIDEO-FIX (Fix 4): the emitter returns true ONLY for
    // the FIRST window_announce of a window — the structured INFO
    // line that makes "announced" visible in host.log (window
    // identity only; never window contents). Pre-fix the host logged
    // NO success events, so "never tracked", "tracked-but-
    // uncorrelated" and "announced" were indistinguishable.
    if (emitter && emitter->onNotification(n) && log) {
      // HI-BOX-NO-VIDEO-FIX-V3 (Fix 2): RANK 3 — window.announced
      // logged ONLY the window uuid; the V3 failure (a hidden helper
      // holding the session anchor while the visible main waited
      // uncorrelated) was undiagnosable from it. The announce now
      // carries the admission-relevant fields: surface kind,
      // visibility state and geometry. Window TITLE is NEVER logged
      // (house rule: titles can contain document names — no window
      // contents/typed text).
      log->write(app::LogLevel::Info, "window.announced",
                 {{"window", n.window_id},
                  {"surface_kind", surfaceKindToken(n.record.surface_kind)},
                  {"visible", n.record.visible ? "true" : "false"},
                  {"minimized", n.record.minimized ? "true" : "false"},
                  {"width", std::to_string(n.record.width_px)},
                  {"height", std::to_string(n.record.height_px)},
                  // HI-BOX-WGC-CLOAK-FIX: the DWM cloak state at
                  // announce — a cloaked window is
                  // IsWindowVisible=TRUE but never composited (WGC:
                  // 0 frames; the arrived=0 defect).
                  {"cloaked", n.record.cloaked ? "true" : "false"}});
    }
    // HI-BOX-VIDEO-FIX (H-MEDIA): the explicit share gate (the single
    // testable decision, core::explicitShareGate) now covers the
    // UPDATE path too — a window created hidden or minimized is
    // announced to the client WITHOUT a capture session (the gate
    // was false at Announce time), and the later hidden→visible /
    // minimize→restore transition must share it. Before this fix the
    // gate ran only on Announce/Reannounce and was never re-run on a
    // visibility transition, so such a window stayed unshared forever
    // (permanently blank video window on the client, zero capture
    // events in the log — the UGREEN-NAS pattern). The transition
    // arrives as an Update notification on BOTH delivery paths:
    // event-driven (Win32WindowSource SHOW/HIDE/STATECHANGE/
    // LOCATIONCHANGE state refresh) and the ~2 s reconciliation scan
    // (Win32WindowSource::Impl::RunScanCadence → registry
    // reconcile → this same loop), so one hook covers both.
    // The Announce/Reannounce behavior is unchanged (idempotent
    // re-assert through the manager's startSession early return);
    // the Update path additionally requires "not yet shared" so the
    // manager's own Update policy (pause/resume/recreate, including
    // its bounded recreation attempts) is never shadowed.
    if (core::explicitShareGate(n) &&
        (n.kind != core::RegistryNotificationKind::Update ||
         !capture_mgr->isShared(n.record.window_id))) {
      // HI-BOX-WGC-CLOAK-FIX: a CLOAKED share target is never
      // composited — WGC delivers 0 frames against it (the arrived=0
      // defect: IsWindowVisible=TRUE, DWMWA_CLOAKED != 0). Enqueue the
      // un-cloak (dedicated worker) BEFORE the share attempt: the
      // session starts regardless; once DWM composites the window, the
      // initial composite (and every content change) arrives. The
      // record's cloak state is event/scan-converged (the ~2 s
      // reconciliation scan is the backstop), and the anchor registry
      // never prefers a cloaked candidate when a composited one is
      // tracked (HI-BOX-WGC-CLOAK-FIX, core half).
      if (n.record.cloaked) queueUncloak(n.record.hwnd);
      // Explicit share of the anchor (and any session-associated
      // independent top-level). Idempotent: re-asserts the session.
      const bool was_shared = capture_mgr->isShared(n.record.window_id);
      const core::CaptureError ce = capture_mgr->shareWindow(n.record);
      if (log) {
        if (ce != core::CaptureError::None) {
          // Structured, secret-free: the typed error token only
          // (ConsentRequired = the user must grant screen-capture
          // access once — a USER ACTION, never logged with detail).
          log->write(app::LogLevel::Info, "capture.share_failed",
                     {{"reason", captureErrorToken(ce)}});
        } else if (!was_shared) {
          // HI-BOX-NO-VIDEO-FIX (Fix 4): ONE concise INFO line per
          // share success (window identity only). Idempotent
          // re-asserts (already shared) stay quiet.
          log->write(app::LogLevel::Info, "capture.share_ok",
                     {{"window", n.record.window_id}});
        }
      }
    } else if (log) {
      // HI-BOX-NO-VIDEO-FIX-V3 (Fix 2): RANK 3 — a gate rejection was
      // SILENT (the V3 hidden-helper anchor was rejected on
      // visible=false with ZERO host.log signature, so "capture never
      // starts" was undiagnosable from the log). Log WHICH condition
      // failed — the stable token from core::explicitShareGateRejection
      // (the same evaluation order as the gate, unit-tested on Mac) —
      // with the window's values, deduped per (window, token). Only
      // the gate-relevant kinds: Remove is not a gate decision, and a
      // gate-passing Update on an already-shared window is the
      // manager's policy handoff (isShared guard), not a rejection —
      // both produce an empty/mismatched token and stay quiet.
      const char* rej = core::explicitShareGateRejection(n);
      const bool gate_kind =
          n.kind == core::RegistryNotificationKind::Announce ||
          n.kind == core::RegistryNotificationKind::Reannounce ||
          n.kind == core::RegistryNotificationKind::Update;
      if (*rej != '\0' && gate_kind &&
          gate_reject_logged_.insert({n.record.window_id, rej}).second) {
        log->write(app::LogLevel::Info, "capture.gate_rejected",
                   {{"window", n.record.window_id},
                    {"session", n.record.app_session_id},
                    // FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13: the
                    // WINDOW-OWNER pid (a window identity number, never
                    // a title). For a session_empty rejection this is
                    // the pid the share gate could not attribute; read
                    // alongside the launch.session diagnostic's
                    // activation_pid (and window.lineage_attributed's
                    // owner_pid/depth) it makes the packaged
                    // broker/bootstrapper pid mismatch visible in
                    // host.log. Deduped per (window, token) as before —
                    // first-sight once per window, not per scan.
                    {"owner_pid", std::to_string(n.record.pid)},
                    {"reason", rej},
                    {"surface_kind", surfaceKindToken(n.record.surface_kind)},
                    {"visible", n.record.visible ? "true" : "false"},
                    {"minimized", n.record.minimized ? "true" : "false"},
                    {"width", std::to_string(n.record.width_px)},
                    {"height", std::to_string(n.record.height_px)}});
      }
    }
  }

  void syncLaunchSessions() {
    if (!launch) return;
    std::set<std::string> now;
    for (const auto& [app_id, ls] : launch->sessions()) {
      if (ls.state == protocol::LaunchState::STARTED &&
          ls.application_session_id.empty() == false && ls.pid != 0) {
        registry->registerSession(ls.application_session_id, ls.pid);
        // FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13: the packaged
        // launch diagnostic — session id, app_id, ACTIVATION pid, ONCE
        // per session (structured, title-free). The window-owner pid
        // lands at gate_rejected first-sight (owner_pid) and every
        // lineage claim at window.lineage_attributed; together these
        // make the broker/bootstrapper pid divergence visible in
        // host.log and settle the UNPROVEN sub-reason (broker vs
        // pre-existing instance vs activation-semantics change) on the
        // next live run — the 2026-12-13 defect never logged the
        // actual pids.
        if (log &&
            launch_logged_sessions_.insert(ls.application_session_id).second) {
          log->write(app::LogLevel::Info, "launch.session",
                     {{"session", ls.application_session_id},
                      {"app_id", app_id},
                      {"activation_pid", std::to_string(ls.pid)}});
        }
        now.insert(ls.application_session_id);
      }
    }
    // Sessions that disappeared (process exited): unshare their
    // windows so their capture/encoder/transport resources release
    // (FR-04: only those — other streams keep running).
    // HI-BOX-CLOSE-FREEZE-PHASE2: DEFERRED teardown — this runs on the
    // dispatch (window-source hook) thread, which must NEVER execute
    // the capture teardown inline (a wedged adapter/COM step, or a
    // lock a wedged teardown holds, would dead-stop the scanner —
    // 2026-12-10 live evidence). Queue + marker; the manager's
    // teardown thread runs the bounded unshareWindow.
    for (const std::string& gone : live_sessions) {
      if (now.count(gone) == 0) {
        for (const core::WindowRecord& rec : registry->all()) {
          if (rec.app_session_id == gone) {
            if (log) {
              log->write(app::LogLevel::Info, "capture.unshare_queued",
                         {{"window", rec.window_id},
                          {"trigger", "session_gone"}});
            }
            capture_mgr->requestUnshare(rec.window_id);
          }
        }
      }
    }
    // HI-BOX-NO-VIDEO-FIX (Fix 1): forget the anchor memory for gone
    // sessions (a relaunch gets a fresh session id anyway).
    for (auto it = anchored_sessions.begin(); it != anchored_sessions.end();) {
      if (now.count(*it) == 0) it = anchored_sessions.erase(it);
      else ++it;
    }
    // FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13: prune the
    // launch.session diagnostic memory with the session table (a gone
    // session would otherwise keep its first-sight log slot forever; a
    // relaunch gets a fresh session id anyway).
    for (auto it = launch_logged_sessions_.begin();
         it != launch_logged_sessions_.end();) {
      if (now.count(*it) == 0) it = launch_logged_sessions_.erase(it);
      else ++it;
    }
    // HI-BOX-NO-VIDEO-FIX (Fix 1): the launch flow's DETERMINISTIC
    // anchor path (the registry comment's "setSessionAnchor() is the
    // deterministic path for that edge case"): for every freshly
    // eligible session, once, claim its primary window (the first
    // tracked top-level of the primary pid with a real client area)
    // as the session anchor. This closes the "main window first
    // sighted without geometry" edge case — pre-fix setSessionAnchor
    // had ZERO production callers, so a window first sighted 0x0
    // (hidden/unsized, MakeFullInfo publishes no geometry) was never
    // anchored and never announced. The Reannounce rides the same
    // pipeline as an event notification (capture policy + emission +
    // share gate). Returns false until a candidate window has
    // geometry — retried on the next batch (a cheap locked lookup).
    for (const std::string& sid : now) {
      if (anchored_sessions.count(sid)) continue;
      std::vector<core::RegistryNotification> anchor_notifs;
      if (registry->anchorSessionPrimaryWindow(sid, anchor_notifs)) {
        anchored_sessions.insert(sid);
        // HI-BOX-NO-VIDEO-FIX-V3 (Fix 2): RANK 3 — anchor selection
        // was UNLOGGED; the V3 failure was a hidden helper holding
        // the anchor while the visible main waited uncorrelated, with
        // zero log signature. Log WHICH window anchored, its
        // visibility state, and whether it was a HIDDEN fallback
        // (fallback = the anchor is not visible&&!minimized&&!cloaked
        // — the registry's three-pass COMPOSITED-preferred claim
        // prefers a composited candidate, then the V3 visible
        // preference, and only falls back to a hidden/cloaked/minimized
        // window when none is tracked). HI-BOX-WGC-CLOAK-FIX: a cloaked
        // anchor is IsWindowVisible=TRUE but never composited (WGC:
        // 0 frames — the arrived=0 defect), so cloaked joins the
        // fallback predicate. The anchored record rides the Reannounce the
        // registry emits for the claim. Window TITLE is never logged.
        if (log) {
          for (const core::RegistryNotification& an : anchor_notifs) {
            if (an.kind == core::RegistryNotificationKind::Reannounce &&
                an.record.app_session_id == sid) {
              log->write(app::LogLevel::Info, "capture.anchor",
                         {{"session", sid},
                          {"window", an.record.window_id},
                          {"visible",
                           an.record.visible ? "true" : "false"},
                          {"minimized",
                           an.record.minimized ? "true" : "false"},
                          // HI-BOX-WGC-CLOAK-FIX: the anchor's DWM
                          // cloak state (a cloaked anchor is never
                          // composited — WGC: 0 frames).
                          {"cloaked", an.record.cloaked ? "true" : "false"},
                          {"fallback",
                           (an.record.visible && !an.record.minimized &&
                            !an.record.cloaked)
                               ? "false"
                               : "true"}});
              break;
            }
          }
        }
        for (const core::RegistryNotification& an : anchor_notifs)
          processNotification(an);
      }
    }
    live_sessions = std::move(now);
  }
};

// One-shot window-creation probe for the runProbeTray bisect: register
// a fresh class (DefWindowProc), create a message-only window, report
// "ok" or "null:<lasterror>", destroy the window.
std::string probeWindow(const wchar_t* cls) {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = cls;
  if (!RegisterClassExW(&wc))
    return "reg_fail:" + std::to_string(GetLastError());
  HWND h = CreateWindowExW(0, cls, L"rwh-probe", 0, 0, 0, 0, 0,
                           HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr),
                           nullptr);
  const std::string r = h ? "ok" : "null:" + std::to_string(GetLastError());
  if (h) DestroyWindow(h);
  return r;
}

// i: mirrors TrayController::wndProc — reads GWLP_USERDATA on EVERY
//    message (before the switch), including WM_NCCREATE.
LRESULT CALLBACK probeSelfOfTop(HWND h, UINT m, WPARAM w, LPARAM l) {
  auto* self = reinterpret_cast<void*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  (void)self;
  if (m == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
    SetWindowLongPtrW(h, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

// j: reads GWLP_USERDATA only inside WM_NCCREATE.
LRESULT CALLBACK probeReadInNcCreate(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_NCCREATE) {
    const LONG_PTR cur = GetWindowLongPtrW(h, GWLP_USERDATA);
    (void)cur;
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
    SetWindowLongPtrW(h, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

// k: standard pattern — SetWindowLongPtrW only, never reads USERDATA
//    during creation.
LRESULT CALLBACK probeStandardOnly(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
    SetWindowLongPtrW(h, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

// l: intercepts WM_NCCREATE but only forwards to DefWindowProcW
//    (pure-interception test — no property writes).
LRESULT CALLBACK probeNcCreateForward(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_NCCREATE) return DefWindowProcW(h, m, w, l);
  return DefWindowProcW(h, m, w, l);
}

// m: WM_NCCREATE via SetPropW (the documented SetProp/GetProp
//    alternative to GWLP_USERDATA).
LRESULT CALLBACK probeSetPropInNc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
    SetPropW(h, L"RWHProbeSelf", cs->lpCreateParams);
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

// n: WM_NCCREATE forwarded; SetWindowLongPtrW(GWLP_USERDATA) done
//    later, after creation, in response to a custom message.
LRESULT CALLBACK probeDeferredSet(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_NCCREATE) return DefWindowProcW(h, m, w, l);
  if (m == WM_APP + 42) {
    SetWindowLongPtrW(h, GWLP_USERDATA, 0x1234);
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

// q: candidate fix — SetWindowLongPtrW(GWLP_USERDATA) in WM_NCCREATE
//    AND return DefWindowProcW's result (the documented contract).
LRESULT CALLBACK probeFixedSetLong(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
    SetWindowLongPtrW(h, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    return DefWindowProcW(h, m, w, l);
  }
  return DefWindowProcW(h, m, w, l);
}

// r: candidate fix — SetPropW in WM_NCCREATE + DefWindowProcW result.
LRESULT CALLBACK probeFixedSetProp(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
    SetPropW(h, L"RWHProbeSelf", cs->lpCreateParams);
    return DefWindowProcW(h, m, w, l);
  }
  return DefWindowProcW(h, m, w, l);
}
#endif

}  // namespace

namespace remotewindows::app {

int AppController::runGui(const Options& opts) {
  Logger& log = Logger::instance();
  std::string err;
  if (!log.init(Logger::defaultPath(err))) {
    std::fprintf(stderr, "warning: log file not opened: %s\n",
                 err.c_str());
  }

#ifdef _WIN32
  // RW-H-009: real Win32 catalog + launch services (FR-01/FR-02). The
  // services are shared across per-connection worker threads (both are
  // internally synchronized); the handler passes them to every
  // SessionAuth. Startup scan so the first client catalog request serves
  // a cached snapshot.
  win32::StartMenuSource start_menu_source;
  win32::PackagedAppSource packaged_app_source;
  win32::Win32Launcher launcher;
  win32::Win32ProcessProbe probe;
  // HI-BOX-CATALOG-PACKAGED-APPS (#9): composite catalog source — the
  // .lnk Start Menu scan PLUS the packaged (AppX) AppsFolder
  // enumeration; core::dedupeCatalog merges overlaps (packaged
  // priority 20 wins). The revision-stamp flow is unchanged: the
  // composite is just another CatalogSource, and packaged apps now
  // reach the client typed APP_TYPE_PACKAGED.
  core::CompositeCatalogSource catalog_source({&start_menu_source,
                                               &packaged_app_source});
  core::CatalogService catalog(&catalog_source);
  core::LaunchService launch(catalog, &launcher, &probe);
  // RW-H-015 (FR-08): the real typed power path — SE_SHUTDOWN_NAME gate
  // (Win32PrivilegeChecker) + the documented Win32 power actions
  // (Win32PowerAction: SetSuspendState / InitiateSystemShutdownExW),
  // behind the portable adapter. The adapter never auto-retries and is
  // only reached by a paired client (PROTOCOL §6/§10, ADR-0004).
  // Declared before `services`/the handler so it outlives both.
  win32::Win32PrivilegeChecker power_privilege;
  win32::Win32PowerAction power_action;
  core::PowerService power(
      core::PowerService::Config{power_action.executor(), &power_privilege});
  ControlServices services{&catalog, &launch};
  services.power = &power;
  // catalog.ready: entry count + revision + duration_ms ONLY — never
  // names or paths (structured log discipline).
  const auto t0 = std::chrono::steady_clock::now();
  const protocol::AppCatalog snap = catalog.snapshot(/*force_rescan=*/true);
  const auto t1 = std::chrono::steady_clock::now();
  log.write(LogLevel::Info, "catalog.ready",
            {{"entries", std::to_string(snap.entries.size())},
             {"revision", std::to_string(snap.catalog_revision)},
             {"duration_ms",
              std::to_string(std::chrono::duration_cast<
                                 std::chrono::milliseconds>(t1 - t0)
                                 .count())}});

  // ---- RW-H-014: PRODUCTION capture -> encode -> media channel ----------
  // Real seams only (no null/mock encoder on the production path):
  //   Win32WindowSource -> WindowRegistry        (FR-03 discovery)
  //   -> ProductionWindowSink auto-share         (FR-03/FR-04 policy)
  //   -> CaptureSessionManager                   (per-window sessions;
  //      RW-H-011) over the WgcCaptureSource (RW-H-011 Stage 2)
  //   -> PacedMfH264Encoder (in-box MF H.264, RW-H-012 backend,
  //      <=8-frame batch envelope, re-establish on change — RW-H-014)
  //   -> LatestFrameStore (FR-06 drop-obsolete sink)
  //   -> MediaServer over TCP 47988 (PROTOCOL §9, ADR-0008).
  // Construction order = dependency order; destruction (reverse) keeps
  // every provider alive while the consumers that reference it stop.
  app::PairedKeyStore key_store;  // the handler acquires/release keys here
  media::StreamRegistry stream_registry;
  // window_registry is declared here (before the capture pipeline) so the
  // FPS pacer below can be constructed against it and OUTLIVE the
  // encode sink + capture manager in destruction order (the pacer must
  // stay alive while capture_mgr stops delivering frames to the sink).
  core::WindowRegistry window_registry;
  // HI-BOX-WINDOW-REGISTRY-CORROBORATED-REMOVE: the registry's
  // corroborated-remove seam. A reconciliation scan that misses a
  // tracked window gets a second opinion (IsWindow) before the
  // registry removes it: the host's EnumWindows scan provably misses
  // live AFH/XAML-hosted top-levels that external probes enumerate
  // every second, and the pre-fix removals were never recovered
  // (docs/STATUS.md). Probe-alive -> the window is KEPT (no
  // window_remove, the stream survives) and re-synced by the next
  // scan that sees it; the dispatch worker logs
  // window_keep_corroborated per keep. Probe-dead -> removal as
  // before. Contract: IsWindowKeyAlive is a non-blocking handle
  // validation (no messages sent) — safe under the registry mutex.
  window_registry.setLivenessProbe(&win32::IsWindowKeyAlive);
  // FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13: the process-tree seam
  // for packaged-lineage anchor correlation (core/process_lineage.hpp).
  // ONE CreateToolhelp32Snapshot pid->parent snapshot per reconcile()
  // batch (the registry caches it; the per-window lineage check is a
  // bounded in-memory lookup — never a per-window process enumeration,
  // the wedge-hazard bound). The bounded descendant scope (depth <= 4,
  // <= 64 nodes) lets a window owned by a CHILD of the activation pid
  // anchor the session when the exact-pid passes find NO candidate —
  // the packaged AppX broker/bootstrapper case (live evidence
  // 2026-12-13: Notepad window-owner pid 6628 vs the session's
  // activation pid; ~24 min / ~700 scan batches of session_empty gate
  // rejections). Read-only; graceful-only; empty map on failure (no
  // lineage attribution, exact-pid path unchanged).
  window_registry.setProcessTreeProvider(&win32::SnapshotProcessTree);
  // RW-H-021 (FR-06 host): the per-window FPS policy + push-path pacer.
  // The encode sink (LatestFrameStore) consults it before storing each
  // AU: a dropped AU does not advance the latest() slot, so the media
  // push loop emits at the per-window target rate (frame drop — the WGC
  // capture cadence is unchanged). frame_rate_request (SessionAuth)
  // sets the per-window target through this same service. Declared
  // before frame_store so it outlives the sink + capture manager.
  core::FrameRateService fps_service(&window_registry);
  app::LatestFrameStore frame_store;
  frame_store.setFpsPacer(&fps_service);
  // HI-BOX-VIDEO-FIX (H-MEDIA, Fix 3): the app-layer encoded sink —
  // forwards EVERYTHING to the real sink (LatestFrameStore) unchanged,
  // but surfaces the manager's resume-time surface-start failure
  // (core::IEncodedFrameConsumer::onSurfaceResumeFailed — the
  // capture_session_manager.cpp need_resume path, previously
  // metrics-only and invisible in the host log) as the structured WARN
  // event capture.resume_failed (window identity + typed error token;
  // the capture.share_failed conventions). Declared before
  // capture_mgr so it outlives the manager that references it.
  struct ResumeFailureSink : core::IEncodedFrameConsumer {
    core::IEncodedFrameConsumer* inner;
    app::Logger* log;
    // Explicit constructor: a class with virtual members is NOT an
    // aggregate (MSVC C2440 on the brace form).
    ResumeFailureSink(core::IEncodedFrameConsumer* inner, app::Logger* log)
        : inner(inner), log(log) {}
    void onEncodedFrame(const core::EncodedFrame& f) override {
      inner->onEncodedFrame(f);
    }
    // HI-BOX-ENC-FIX (H-MEDIA, Fix C extension): MID-STREAM encoder
    // errors (the MFT's MEError -> mft_error_%08X, encode_failed,
    // encoder_wedged_leaked, mft_cxx_exception) were metrics-only here
    // (LatestFrameStore counters) and INVISIBLE in the host log — a
    // session whose adopted encoder is dead (negotiates, starts, never
    // produces output: measured on this PC for Intel QSV, session 0,
    // 2026-12-04 — the fallback can adopt it when the DX12 candidate
    // fails) would show Running + zero frames with no log line at
    // all. The WARN capture.encoded_error event (window + short
    // structured reason token, secret-free) makes that state
    // diagnosable from host.log alone. "start_failed" is NOT logged
    // here — the manager emits it right before onEncoderStartFailed,
    // which already carries the full per-candidate detail.
    void onEncoderError(const std::string& window_id,
                        const std::string& reason) override {
      if (log && reason != "start_failed") {
        log->write(app::LogLevel::Warn, "capture.encoded_error",
                   {{"window", window_id}, {"reason", reason}});
      }
      inner->onEncoderError(window_id, reason);
    }
    void onWindowReleased(const std::string& window_id) override {
      // HI-BOX-CLOSE-FREEZE-PHASE2: chain marker — the window's capture
      // session is FULLY released (the deferred teardown completed).
      // Pairs with capture.unshare_queued: queued-without-released
      // localizes a teardown thread wedged inside unshareWindow. INFO;
      // window identity only.
      if (log) {
        log->write(app::LogLevel::Info, "capture.window_released",
                   {{"window", window_id}});
      }
      inner->onWindowReleased(window_id);
    }
    void onSurfaceResumeFailed(const std::string& window_id,
                               core::CaptureError error) override {
      if (log) {
        log->write(app::LogLevel::Warn, "capture.resume_failed",
                   {{"window", window_id},
                    {"reason", captureErrorToken(error)}});
      }
      inner->onSurfaceResumeFailed(window_id, error);
    }
    // HI-BOX-ENC-FIX (H-MEDIA, Fix C): the capture manager's encoder
    // start() FAILED (startSession, encoder-first ordering — this
    // fires BEFORE the surface/consent gate). Before this fix the
    // encoder's per-candidate detail was STDERR-ONLY (the MFT
    // selection/adoption console lines) and the file log showed only
    // capture.share_failed reason="internal_error" (the 2026-12-04
    // live run: 10x share_failed, zero frames). The detail now travels
    // through IEncodedFrameConsumer::onEncoderStartFailed into this
    // WARN event, logged BEFORE the caller emits the share_failed
    // line — a run is diagnosable from host.log alone. Structured,
    // secret-free: short tokens + HRESULTs only (never payload or OS
    // error text).
    void onEncoderStartFailed(const std::string& window_id,
                              const std::string& detail) override {
      if (log) {
        log->write(app::LogLevel::Warn, "capture.encoder_start_failed",
                   {{"window", window_id}, {"detail", detail}});
      }
      inner->onEncoderStartFailed(window_id, detail);
    }
    // HI-BOX-NO-VIDEO-FIX (H-FOUND, Fix 3/4): the manager's
    // registry-driven start (AutoStart/Recreate) COMPLETED — pre-fix
    // the startSession result was DISCARDED, so a failed auto-start
    // (e.g. the zero-geometry guard) left no log line at all. INFO on
    // success (capture.autostart_ok), WARN on failure
    // (capture.autostart_failed + the typed token) — window identity
    // only, never window contents.
    void onAutoStartResult(const std::string& window_id,
                           core::CaptureError error) override {
      if (log) {
        if (error == core::CaptureError::None) {
          log->write(app::LogLevel::Info, "capture.autostart_ok",
                     {{"window", window_id}});
        } else {
          log->write(app::LogLevel::Warn, "capture.autostart_failed",
                     {{"window", window_id},
                      {"reason", captureErrorToken(error)}});
        }
      }
      inner->onAutoStartResult(window_id, error);
    }
    // HI-BOX-NO-VIDEO-FIX (H-MEDIA, Fix 7): the encoder backend
    // ADOPTED an MFT for this session — the friendly name + the
    // rejected-candidates detail ("" when the first preference won).
    // Pre-fix the selection was stderr-only ("[h264-enc] selected=")
    // and the file log could not say WHICH encoder a session adopted
    // or why. INFO; window identity + short tokens only.
    void onEncoderAdopted(const std::string& window_id,
                          const std::string& encoder,
                          const std::string& fallback_detail) override {
      if (log) {
        std::vector<std::pair<std::string, std::string>> fields = {
            {"window", window_id}, {"encoder", encoder}};
        if (!fallback_detail.empty())
          fields.push_back({"fallbacks", fallback_detail});
        log->write(app::LogLevel::Info, "capture.encoder_selected", fields);
      }
      inner->onEncoderAdopted(window_id, encoder, fallback_detail);
    }
    // HI-BOX-CLOSE-FREEZE-PHASE3 (H-FOUND): the two lifecycle events
    // that closed the 2026-12-10 observability gap. The run's ~20
    // stderr "[h264-enc] selected=.../smoke ok" pairs had exactly ONE
    // host.log counterpart (capture.encoder_selected — the adoption
    // report is gated to once per session) and ZERO recycle/recovered
    // events, so the 11 transient delivery bursts could not be
    // correlated with encoder churn from host.log alone (the recorded
    // onEncoderRecovered follow-up, now manifesting). capture.encoder_
    // recovered closes the stall->recycle->recovery loop (the manager
    // fires it at most once per stall episode); capture.encoder_
    // recycled marks EVERY full recycle (the paced wrapper's
    // chokepoint — P1 2026-12-16: the backend MEError re-establishment
    // "meerror" and the async/hardware batch envelope "recreate"; the
    // gap-episode + stall keyframe paths resolve IN-STREAM now and no
    // longer ride this chokepoint). INFO; window identity + short
    // tokens only — never payload or OS text (rule 9).
    void onEncoderRecovered(const std::string& window_id) override {
      if (log) {
        log->write(app::LogLevel::Info, "capture.encoder_recovered",
                   {{"window", window_id}});
      }
      inner->onEncoderRecovered(window_id);
    }
    void onEncoderRecycled(const std::string& window_id,
                           const std::string& trigger) override {
      if (log) {
        // P1 (delivery-layer gap-episode fix, D1a 2026-12-16): the
        // recycle generation event now carries its TRIGGER so host.log
        // can attribute the churn (meerror / recreate / other post-P1;
        // gap_keyframe / stall are forensic values that must NOT fire).
        log->write(app::LogLevel::Info, "capture.encoder_recycled",
                   {{"window", window_id}, {"trigger", trigger}});
      }
      inner->onEncoderRecycled(window_id, trigger);
    }
    // P1 (delivery-layer gap-episode fix, D1a 2026-12-16): the gap-
    // episode accounting line + the in-stream keyframe result line
    // (the paced wrapper's emissions, forwarded through the manager).
    // INFO; window identity + counts / result tokens only — never
    // payload or window contents (rule 9).
    void onKeyframeRequested(const std::string& window_id, uint64_t requests,
                             uint64_t frame_seq) override {
      if (log) {
        log->write(app::LogLevel::Info, "capture.keyframe_requested",
                   {{"window", window_id},
                    {"requests", std::to_string(requests)},
                    {"frame_seq", std::to_string(frame_seq)}});
      }
      inner->onKeyframeRequested(window_id, requests, frame_seq);
    }
    void onKeyframeInstream(const std::string& window_id,
                            const std::string& result) override {
      if (log) {
        log->write(app::LogLevel::Info, "capture.keyframe_instream",
                   {{"window", window_id}, {"result", result}});
      }
      inner->onKeyframeInstream(window_id, result);
    }
  } resume_log_sink{&frame_store, &log};
  win32::WgcCaptureSource capture_source;
  app::PacedMfH264EncoderFactory encoder_factory;
  // HI-BOX-VIDEO-FIX (H-MEDIA, Fix 2): the periodic static-content
  // frame-request cadence (the WGC adapter realizes it as a periodic
  // client-area invalidation of the captured window — the public
  // RequestFrameAsync API was removed in the 2026 SDK/OS rework). The
  // cadence follows the window's frame-rate target (FR-06, RW-H-021):
  // a client frame_rate_request re-paces a running surface live
  // (the adapter re-queries this on every tick; the adapter clamps
  // targets above 60 to 60, the display-refresh ceiling). A window
  // with NO pacer entry yet — freshly shared, zero delivered frames,
  // exactly the static-window defect — has targetFps()==0 "no info
  // yet", mapped here to the default 60 so the cadence actually
  // starts; an explicit client pause (entry exists, target 0) stays
  // off (event-driven only).
  core::CaptureManagerConfig capture_cfg;
  capture_cfg.fps_target_resolver = [&fps_service](const std::string& id) {
    if (fps_service.hasPacerEntry(id)) return fps_service.targetFps(id);
    return 60u;  // default periodic cadence (no policy info yet)
  };
  core::CaptureSessionManager capture_mgr(capture_source, encoder_factory,
                                          resume_log_sink, capture_cfg);
  // RW-H-018 (FR-05 host): paired-client INPUT routing. The portable
  // router (core/input_router.hpp) resolves the event's window_id to
  // the live HWND via the window registry, maps the client-space
  // logical coordinates to the SendInput 0..65535 absolute space
  // (window client-area geometry + effective DPI from the registry
  // record; the virtual-screen box from the live system metrics),
  // tracks per-session key/button state (a signaling disconnect
  // releases it — no stuck keys), and the Win32 seam performs the real
  // SetForegroundWindow + SendInput (win32/input/Win32SendInput; see
  // its header for the documented foreground approach). Declared after
  // window_registry (its source of truth); local destruction order
  // keeps the registry + sink alive while the handler (and its
  // SessionAuths) reference the router.
  win32::Win32SendInput send_input;
  core::InputRouter input_router(
      &window_registry, &send_input,
      [] {
        core::VirtualScreen vs;
        vs.x = GetSystemMetrics(SM_XVIRTUALSCREEN);
        vs.y = GetSystemMetrics(SM_YVIRTUALSCREEN);
        vs.width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        vs.height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (vs.width <= 0 || vs.height <= 0)
          vs = core::VirtualScreen{};  // degenerate: all coords map to 0
        return vs;
      });
  services.input = &input_router;
  // P3c DIAGNOSTIC (branch diag/p3c-coordinate-trace): env-gated
  // per-mouse-event coordinate trace for the input-mapping defect
  // (foreground clicks inject but produce no remote effect). OFF by
  // default — the hook is installed ONLY when RWH_INPUT_TRACE=1, so
  // with the gate unset route() runs the unchanged path (no hook).
  // When on, ONE structured "input.trace" line per routed MOUSE event
  // carries the full coordinate chain: wire x/y, the registry record
  // geometry + DPI + cloak flag, the virtual-screen box, the computed
  // screen point, the normalized SendInput pair, and the
  // bringToFront/inject outcomes. Content policy: coordinates /
  // geometry / window-ids / flags ONLY — never window contents, typed
  // text, or secrets (the debug gate is the explicit permission for
  // coordinate values; structured-logs rule otherwise unchanged).
  // The hook runs under the router mutex and only writes to the
  // Logger (its own mutex) — no re-entrancy into the router.
  if (const char* trace_env = std::getenv("RWH_INPUT_TRACE");
      trace_env != nullptr && std::strcmp(trace_env, "1") == 0) {
    input_router.set_coordinate_trace_hook(
        [&log](const core::CoordinateTrace& t) {
          log.write(LogLevel::Info, "input.trace",
                    {{"window", t.window_id},
                     {"kind", t.kind},
                     {"button", t.button},
                     {"wire_x", std::to_string(t.wire_x)},
                     {"wire_y", std::to_string(t.wire_y)},
                     {"rec_x", std::to_string(t.rec_x)},
                     {"rec_y", std::to_string(t.rec_y)},
                     {"rec_w", std::to_string(t.rec_width_px)},
                     {"rec_h", std::to_string(t.rec_height_px)},
                     {"dpi", std::to_string(t.dpi_scale_percent)},
                     {"cloaked", t.cloaked ? "1" : "0"},
                     {"vs_x", std::to_string(t.vs_x)},
                     {"vs_y", std::to_string(t.vs_y)},
                     {"vs_w", std::to_string(t.vs_width)},
                     {"vs_h", std::to_string(t.vs_height)},
                     {"screen_x", std::to_string(t.screen_x)},
                     {"screen_y", std::to_string(t.screen_y)},
                     {"norm_x", std::to_string(t.norm_x)},
                     {"norm_y", std::to_string(t.norm_y)},
                     {"front", t.brought_to_front ? "1" : "0"},
                     {"inject", t.inject_ok ? "1" : "0"}});
        });
  }
  // RW-H-019 (H-WINDOWS, Stage 3A source-side dismissal): paired-client
  // window_action handling. The portable service (core/window_control.
  // hpp) resolves window_id -> live registry record (never a wild
  // handle; unknown -> typed not_found) and executes ONLY the
  // allow-listed actions:
  //   activate / minimize / restore — Win32WindowControl (the real
  //     SetForegroundWindow / ShowWindow surface of IWindowControl),
  //   stop_streaming                — unshare ONLY that window's
  //     capture session (CaptureSessionManager; the window stops
  //     being streamed to clients),
  //   request_close                 — SAFE CLOSE: an auxiliary window
  //     gets a PostMessage WM_CLOSE (the APP decides whether to close;
  //     its own unsaved-data prompt works), a MAIN window becomes
  //     stop_streaming (unshare) — the app is NEVER terminated or
  //     force-killed.
  // Declared after window_registry + capture_mgr (its dependencies);
  // local destruction order keeps the registry + capture manager +
  // adapter alive while the handler (and its SessionAuths) reference
  // the service.
  win32::Win32WindowControl window_control;
  struct CaptureSessionStopperAdapter : core::ICaptureSessionStopper {
    core::CaptureSessionManager* mgr;
    explicit CaptureSessionStopperAdapter(core::CaptureSessionManager* m)
        : mgr(m) {}
    core::StopSessionOutcome stop(const std::string& window_id) override {
      if (!mgr) return core::StopSessionOutcome::Failed;
      const bool was_shared = mgr->isShared(window_id);
      // unshareWindow stops and releases ONLY this window's session
      // (FR-04: other streams keep running); None = the session
      // existed or was already stopped (both = the window is
      // unshared, the idempotent outcome the service expects).
      const core::CaptureError e = mgr->unshareWindow(window_id);
      if (e != core::CaptureError::None)
        return core::StopSessionOutcome::Failed;
      return was_shared ? core::StopSessionOutcome::Stopped
                        : core::StopSessionOutcome::AlreadyStopped;
    }
  } session_stopper{&capture_mgr};
  core::WindowActionService window_service(&window_registry,
                                           &window_control,
                                           &session_stopper);
  services.window = &window_service;
  // FR-12 (H-APPS): paired-client close_app handling — graceful close
  // of an app the Host itself launched and tracks (PROTOCOL §11).
  // The portable service (core/app_close_service.hpp) acts ONLY on the
  // launch registry: the tracked session is resolved by app_id (+
  // optional session id), the session's MAIN window is resolved
  // through the live window registry (never a wild handle), the REAL
  // WM_CLOSE is posted through the SAME Win32WindowControl seam
  // window_action uses (PostMessageW WM_CLOSE — the app decides how to
  // quit; its own unsaved-data prompt works), and the bounded
  // process-exit wait runs through the Win32ProcessWaiter seam
  // (WaitForSingleObjectEx on the retained launch handle; never a
  // TerminateProcess — v1 is graceful-only, no force-terminate).
  // Declared after window_registry + window_control (its
  // dependencies); local destruction order keeps the registry +
  // adapters + launch service alive while the handler (and its
  // SessionAuths) reference the service.
  win32::Win32ProcessWaiter process_waiter;
  core::AppCloseService close_service(&launch, &window_registry,
                                      &window_control, &probe,
                                      &process_waiter);
  services.close_app = &close_service;
  // RW-H-020 (FR-04 host): paired-client RESIZE handling. The portable
  // service (core/resize_service.hpp) resolves window_id -> live
  // registry record (never a wild handle; unknown -> typed
  // not_found), clamps the requested size to the documented sane
  // bounds (the window's minimum tracking size / the containing
  // monitor's work area, via the seam), and resizes through the Win32
  // seam (SetWindowPos SIZE only — SWP_NOMOVE: the window's position
  // is NOT changed; no z-order change, no activation). The registry's
  // EXISTING geometry-change detection (WinEvent LOCATIONCHANGE + the
  // 2 s reconciliation scan, RW-H-017) then re-announces the new
  // geometry to the paired clients. Declared after window_registry
  // (its source of truth); local destruction order keeps the registry
  // + adapter alive while the handler references the service.
  win32::Win32WindowResize window_resize;
  core::WindowResizeService resize_service(&window_registry,
                                           &window_resize);
  services.resize = &resize_service;
  // RW-H-021 (FR-06 host): wire the frame-rate service into the request
  // dispatch (frame_rate_request -> per-window target -> typed
  // stream_status with the measured fps).
  services.frame_rate = &fps_service;
  media::AeadCng media_aead;
  win32::Win32WindowSource window_source;
  ProductionWindowSink window_sink;
  window_sink.registry = &window_registry;
  window_sink.capture_mgr = &capture_mgr;
  window_sink.launch = &launch;
  window_sink.log = &log;
  // HI-BOX-WGC-CLOAK-FIX: the un-cloak adapter for cloaked share
  // targets (window_control is declared above; the sink's un-cloak
  // worker is stopped in stopDispatch() before either is destroyed).
  window_sink.uncloak_control = &window_control;
  KeyStoreKeyProvider media_keys(&key_store);
  struct SharedWindowsProvider : net::IMediaSharedProvider {
    core::CaptureSessionManager* mgr;
    explicit SharedWindowsProvider(core::CaptureSessionManager* m) : mgr(m) {}
    std::vector<std::string> sharedWindowIds() const override {
      return mgr ? mgr->sharedWindowIds() : std::vector<std::string>{};
    }
  } shared_windows{&capture_mgr};

  SignalingSessionHandler handler(hostName(), &log, &services, &key_store);
#else
  SignalingSessionHandler handler(hostName(), &log);
#endif
  net::SignalingServer server(&handler);
#ifdef _WIN32
  // RW-H-017 (H-WINDOWS): host->client window lifecycle emission.
  // Every registry notification (via ProductionWindowSink) becomes a
  // window_announce / window_remove envelope (Update/Reannounce ride
  // the documented re-announce workaround) and is pushed to the PAIRED
  // signaling connections only — through the session handler, which
  // owns the per-connection pairing state. Must be wired before
  // window_source.start() below so no notification can outrun it.
  app::WindowSignalEmitter window_emitter(&handler);
  window_sink.emitter = &window_emitter;
  handler.setSignalingServer(&server);
#endif
  // RW-H-022 (H-NET/H-SEC): LAN-only source-IP hardening for the 0.0.0.0
  // bind (Option C). One shared policy is consulted by BOTH the signaling
  // and media accept loops (before a worker/handshake is spawned): the
  // session handler records each paired client's IP (the trusted set) and
  // exposes the open-pairing-window predicate; a NEW source IP is admitted
  // only while a fresh pairing code is active. Installed ONLY on the
  // production GUI host (this path) — every portable test and the selftest
  // leave the policy null (byte-identical pre-RW-H-022 behavior). Declared
  // here (before `media_server` below) so the shared_ptr outlives both
  // servers; each admission lambda also captures it by value.
  auto ip_policy = std::make_shared<core::SourceIpPolicy>();
  handler.setSourceIpPolicy(ip_policy.get());
  server.setSourceIpAdmission(
      [p = ip_policy](const std::string& ip) { return p->admit(ip); });
  const std::string addr = opts.addr.empty() ? "0.0.0.0" : opts.addr;
  if (!server.start(addr, opts.port, err)) {
    log.write(LogLevel::Error, "host.start_failed",
              {{"addr", addr}, {"port", std::to_string(opts.port)},
               {"error", err}});
    return 2;
  }
  uint16_t actual = server.port(err);
  log.write(LogLevel::Info, "host.start",
            {{"addr", addr}, {"port", std::to_string(actual)}});

#ifdef _WIN32
  // HI-BOX-PAIRING-CODE-QUERY: localhost-only pairing-code query
  // channel. A machine-wide named pipe (\\.\pipe\rwh-pairing-code):
  // no TCP port, no firewall surface, no 0.0.0.0 bind — and the
  // global ("." prefix) namespace makes it reachable from ANY local
  // session, including the non-interactive SSH session the
  // coordinating agent runs. The provider is the SAME
  // rotateOrCurrentCode path the tray's "Show pairing code..." uses,
  // so a query never weakens the pairing security (300 s TTL,
  // single-use consume, SourceIpPolicy untouched) and mints a fresh
  // epoch only when none is active. The code reaches the querying
  // process's STDOUT ONLY — never logged, never written to a file
  // (AGENTS rule 9); the log events below carry no code material. A
  // pipe that cannot be created (e.g. a second host instance —
  // FILE_FLAG_FIRST_PIPE_INSTANCE) degrades the host like the tray
  // icon: logged, never fatal.
  Win32PairingCodePipeServer pairing_pipe(
      [&handler]() { return handler.rotateOrCurrentCode(); });
  {
    std::string pipe_err;
    if (pairing_pipe.start(pipe_err))
      log.write(LogLevel::Info, "host.pairing_code_pipe", {});
    else
      log.write(LogLevel::Warn, "host.pairing_code_pipe_failed",
                {{"error", pipe_err}});
  }

  // Window discovery (FR-03) + the dedicated media channel (PROTOCOL §9,
  // ADR-0008: TCP 47988). Both degrade gracefully: a media bind failure
  // does not stop the signaling host (FR-10), and a window-hook failure
  // is logged (the catalog/launch path keeps serving).
  if (!window_source.start(window_sink))
    log.write(LogLevel::Error, "host.window_source_failed", {});
  net::MediaServer media_server(
      media_aead, stream_registry, frame_store, media_keys, shared_windows,
      mediaNonceSource(),
      [&log](const std::string& event, const std::string& detail) {
        // Structured, secret-free event tokens (never keys/nonces/bytes).
        std::vector<std::pair<std::string, std::string>> fields;
        if (!detail.empty()) fields.emplace_back("detail", detail);
        log.write(LogLevel::Info, "media." + event, fields);
      });
  static constexpr uint16_t kMediaPort = 47988;  // ADR-0008 / PROTOCOL §9
  // RW-H-022: the media channel shares the SAME source-IP policy as
  // signaling — a paired client's IP admits its separately-opened §9.2
  // media handshake; a NEW IP is admitted only while the pairing window is
  // open (then still must pass the §9.2 HMAC handshake, which the policy
  // does not weaken).
  media_server.setSourceIpAdmission(
      [p = ip_policy](const std::string& ip) { return p->admit(ip); });
  // HI-BOX-NO-VIDEO-FIX-V6 (Fix 2): gap resync. When the push loop
  // drops a frame on a frame_seq gap it calls this hook IMMEDIATELY,
  // so the encoder resyncs within ~1 frame instead of the ~2s of
  // keyframe-only starvation (every P-frame dropped until the next
  // SCHEDULED GOP IDR). The hook runs on the per-connection push-loop
  // WORKER thread and must not block: requestKeyframe only sets the
  // session's keyframe_pending flag + notifies its worker cv — the
  // encoder call itself is deferred to the session worker
  // (HI-BOX-ENCODE-CRASH-FIX H3). Lifetime: capture_mgr is declared
  // BEFORE media_server and media_server.stop() joins the push threads
  // before destruction, so the captured reference cannot dangle.
  media_server.setKeyframeRequestHook(
      [&capture_mgr](const std::string& window_id) {
        capture_mgr.requestKeyframe(window_id);
      });
  if (!media_server.start(addr, kMediaPort, err)) {
    log.write(LogLevel::Error, "host.media_start_failed",
              {{"port", std::to_string(kMediaPort)}, {"error", err}});
  } else {
    log.write(LogLevel::Info, "host.media_start",
              {{"port", std::to_string(media_server.port(err))}});
    // RW-H-022 (Option A): the structured LAN-posture line — listening on
    // all interfaces, control gated by pairing, media AES-256-GCM, the
    // source-IP allow-list, and the recommended firewall restriction.
    log.write(LogLevel::Info, "host.lan_posture",
              {{"banner", core::lanPostureBanner(addr, actual, kMediaPort)}});
  }
#endif

  TrayController tray(
      [&server, &handler]() -> TrayStatus {
        std::string e2;
        return TrayStatus{server.port(e2), server.connectionCount(),
                          handler.sessionCount()};
      },
      [&handler]() -> std::string {
        // FR-13 UI channel: shown via MessageBox by the tray; the code
        // is never logged or persisted (AGENTS rule 9).
        return handler.rotateOrCurrentCode();
      },
      [&log](bool ok, const std::string& detail) {
        if (ok) {
          log.write(LogLevel::Info, "tray.icon", {});
        } else {
          // Degraded mode: no notification area in this session (e.g.
          // a non-interactive session). The host serves without the
          // tray icon; logged immediately so live diagnosis works.
          log.write(LogLevel::Error, "tray.icon_failed",
                    {{"detail", detail}});
        }
      });
#ifdef _WIN32
  // Console-subsystem build: a console window exists in GUI mode.
  // Closing it (CTRL_CLOSE) or Ctrl+C must NOT stop the host — the
  // tray is the UI and the server must keep running (diagnosis
  // 2026-11-24: user-visible "host stops after 1 s" failure mode).
  ::SetConsoleCtrlHandler([](DWORD) { return TRUE; }, TRUE);
#endif
  int rc = tray.run();
  if (rc != 0) {
    log.write(LogLevel::Error, "tray.failed",
              {{"code", std::to_string(rc)},
               {"detail", tray.lastError().empty() ? "n/a" : tray.lastError()},
               {"window", tray.windowKind()}});
  } else if (!tray.iconOk()) {
    // Degraded mode: no notification area in this session (e.g. a
    // non-interactive session). The host served without a tray icon.
    log.write(LogLevel::Error, "tray.icon_failed",
              {{"detail", tray.lastError()},
               {"window", tray.windowKind()}});
  } else {
    log.write(LogLevel::Info, "tray.exit",
              {{"window", tray.windowKind()}});
  }

#ifdef _WIN32
  // Teardown order: the pairing-code pipe first (its worker's provider
  // reads handler.pairing_ — still alive here; joining it before the
  // rest stops new code queries during teardown), then the media push
  // workers (they read frame_store / capture_mgr / key_store — all
  // still alive), then the window hook (it drives capture_mgr via
  // notifications), then the sink's DISPATCH WORKER (HI-BOX-CLOSE-
  // FREEZE-PHASE3: it processes the queued notifications — registry
  // apply + capture manager + emitter — so it must be stopped AFTER
  // the hook thread (no more producers) and BEFORE the signaling
  // emitter / capture manager / registry are destroyed by scope
  // teardown), then the signaling server; the capture manager +
  // source tear down last via scope destruction (reverse construction
  // order).
  // FIX-UWP-ZERO-FRAME-WATCHDOG (H-MEDIA): stop the zero-frame
  // escalation worker BEFORE the capture manager is destroyed by scope
  // teardown (capture_mgr at :1297 is destroyed BEFORE capture_source
  // at :1277 — reverse construction order). The worker's stage-2
  // action calls the consumer (the manager) through the existing
  // bounded SourceClosed recycle path; stopping it here guarantees no
  // escalation can call into a dying consumer. ~WgcCaptureSource runs
  // the same call as a standalone-use backstop.
  capture_source.stopEscalationWorker();
  pairing_pipe.stop();
  media_server.stop();
  window_source.stop();
  window_sink.stopDispatch();
#endif
  server.stop();
  drainConnectionWorkers();
  log.write(LogLevel::Info, "host.stop",
            {{"envelopes", std::to_string(server.envelopesReceived())}});
  return rc;
}

int AppController::runGetPairingCode(const Options& opts) {
  (void)opts;  // the query needs no options (fixed pipe name)
#ifdef _WIN32
  std::string code, err;
  if (!QueryPairingCodeViaPipe(code, err)) {
    // Secret-free reason to stderr; the code NEVER appears here (a
    // failed query never learned one).
    std::fprintf(stderr, "error: %s\n", err.c_str());
    return 3;
  }
  // stdout ONLY — the sole sink for the code in this process. Never
  // logged, never written to a file, never persisted (AGENTS rule 9).
  std::printf("%s\n", code.c_str());
  std::fflush(stdout);
  return 0;
#else
  std::fprintf(stderr,
               "error: --get-pairing-code is only supported on Windows\n");
  return 3;
#endif
}

int AppController::runProbeTray(const Options& opts) {
#ifdef _WIN32
  Logger& log = Logger::instance();
  std::string err;
  if (!log.init(Logger::defaultPath(err))) {
    std::fprintf(stderr, "warning: log file not opened: %s\n", err.c_str());
  }

  // a: right after logger init — before any networking object exists.
  log.write(LogLevel::Info, "probe.a_logger_only",
            {{"window", probeWindow(L"RWHProbeA")}});

  SignalingSessionHandler handler(hostName(), &log);
  log.write(LogLevel::Info, "probe.b_handler",
            {{"window", probeWindow(L"RWHProbeB")}});

  net::SignalingServer server(&handler);
  if (!server.start("0.0.0.0", opts.port, err)) {
    log.write(LogLevel::Error, "probe.start_failed",
              {{"port", std::to_string(opts.port)}, {"error", err}});
    return 2;
  }
  log.write(LogLevel::Info, "probe.c_server",
            {{"window", probeWindow(L"RWHProbeC")}});

  ::SetConsoleCtrlHandler([](DWORD) { return TRUE; }, TRUE);
  log.write(LogLevel::Info, "probe.d_ctrl_handler",
            {{"window", probeWindow(L"RWHProbeD")}});

  // e/f/g/h: replicate the exact TrayController::run() window setup to
  // isolate which element (class name / wndProc / lpCreateParams /
  // title) breaks creation — d above passed with DefWindowProc + fresh
  // names + nullptr param + title L"rwh-probe".
  struct ProbeParam {
    int x;
  };
  ProbeParam param{0};
  struct ProbeCase {
    const char* label;
    const wchar_t* cls;
    const wchar_t* title;
    LRESULT (*proc)(HWND, UINT, WPARAM, LPARAM);
    void* lp_param;
  };
  const ProbeCase cases[13] = {
      // e: exact TrayController replication (name+proc+param+title)
      {"probe.e_exact", L"RWHTrayWindow", L"RWH", &TrayController::wndProc,
       &param},
      // f: fresh class name, everything else same as e -> isolates name
      {"probe.f_freshname", L"RWHTrayWindowF", L"RWH",
       &TrayController::wndProc, &param},
      // g: control — identical to the passing a-d pattern
      {"probe.g_control", L"RWHTrayWindowG", L"rwh-probe", DefWindowProcW,
       nullptr},
      // h: fresh name + tray wndProc + nullptr param -> isolates lpParam
      {"probe.h_nullparam", L"RWHTrayWindowH", L"RWH",
       &TrayController::wndProc, nullptr},
      // i: USERDATA read on every message (exact TrayController shape)
      {"probe.i_selfoftop", L"RWHTrayWindowI", L"RWH", &probeSelfOfTop,
       nullptr},
      // j: USERDATA read inside WM_NCCREATE only
      {"probe.j_readinnc", L"RWHTrayWindowJ", L"RWH", &probeReadInNcCreate,
       nullptr},
      // k: standard pattern — set USERDATA, never read during creation
      {"probe.k_standard", L"RWHTrayWindowK", L"RWH", &probeStandardOnly,
       nullptr},
      // l: intercepts WM_NCCREATE, only forwards (pure interception)
      {"probe.l_ncforward", L"RWHTrayWindowL", L"RWH", &probeNcCreateForward,
       nullptr},
      // m: WM_NCCREATE via SetPropW (alternative storage)
      {"probe.m_setprop", L"RWHTrayWindowM", L"RWH", &probeSetPropInNc,
       nullptr},
      // n: WM_NCCREATE forwarded; SetWindowLongPtrW deferred post-creation
      {"probe.n_deferred", L"RWHTrayWindowN", L"RWH", &probeDeferredSet,
       nullptr},
      // p: DefWindowProcW + title L"RWH" -> isolates the title
      {"probe.p_title", L"RWHTrayWindowP", L"RWH", DefWindowProcW, nullptr},
      // q: candidate fix — SetWindowLongPtrW + DefWindowProcW result
      {"probe.q_fixedsetlong", L"RWHTrayWindowQ", L"RWH", &probeFixedSetLong,
       &param},
      // r: candidate fix — SetPropW + DefWindowProcW result
      {"probe.r_fixedsetprop", L"RWHTrayWindowR", L"RWH", &probeFixedSetProp,
       &param},
  };
  for (const ProbeCase& c : cases) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = c.proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = c.cls;
    const ATOM atom = RegisterClassExW(&wc);
    const DWORD reg_err = GetLastError();
    std::string window = "reg_fail:" + std::to_string(reg_err);
    if (atom) {
      HWND h = CreateWindowExW(0, c.cls, c.title, 0, 0, 0, 0, 0,
                               HWND_MESSAGE, nullptr,
                               GetModuleHandleW(nullptr), c.lp_param);
      window = h ? "ok" : "null:" + std::to_string(GetLastError());
      if (h) {
        // n: prove SetWindowLongPtrW(GWLP_USERDATA) works post-creation.
        if (std::strcmp(c.label, "probe.n_deferred") == 0) {
          PostMessageW(h, WM_APP + 42, 0, 0);
          Sleep(50);
          MSG m2{};
          while (PeekMessageW(&m2, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m2);
            DispatchMessageW(&m2);
          }
          const LONG_PTR v = GetWindowLongPtrW(h, GWLP_USERDATA);
          window += " lateuserdata=" + std::to_string((unsigned long)v);
        }
        DestroyWindow(h);
      }
    }
    log.write(LogLevel::Info, c.label,
              {{"window", window}, {"atom", std::to_string(atom)}});
  }

  server.stop();
  drainConnectionWorkers();
  log.write(LogLevel::Info, "probe.done", {});
  return 0;
#else
  std::fprintf(stderr, "probe-tray is Windows-only\n");
  return 2;
#endif
}

int AppController::runSelftest(const Options& opts) {
  Logger& log = Logger::instance();
  std::string err;
  if (!log.init(Logger::defaultPath(err))) {
    std::fprintf(stderr, "warning: log file not opened: %s\n",
                 err.c_str());
  }

  SelftestResult res;
  res.pairing = "none";
  // RW-H-009 report defaults: the launch exchange was not reached.
  res.launch = "none";
  res.launch_unknown = "missed";
  // RW-H-014 report defaults: the media exchange was not reached.
  res.media_handshake = "none";
  res.media_handshake_reject = "none";
  res.media_keyframe = "none";

  // RW-H-009: fake-backed catalog + launch services. Deterministic and
  // side-effect-free: the selftest NEVER launches a real process (it must
  // stay safe on any machine, incl. non-interactive SSH runner sessions).
  SelftestCatalogSource fake_source;
  SelftestLauncher fake_launcher;
  SelftestProbe fake_probe;
  core::CatalogService catalog(&fake_source);
  core::LaunchService launch(catalog, &fake_launcher, &fake_probe);
  ControlServices services{&catalog, &launch};
  // RW-H-015: the selftest deliberately does NOT wire a power service —
  // it must stay safe on any machine (incl. non-interactive SSH runner
  // sessions); a real power path is never reachable from the selftest.
  // The handler answers a paired power request with the legacy
  // placeholder (DENIED not_implemented) while power is null.

  // RW-H-014: the paired-session-key store the media channel (step 10)
  // verifies §9.2 handshakes against; the handler acquires the derived
  // session key here on pairing (PROTOCOL §9.7: no pairing, no key, no
  // media).
  app::PairedKeyStore key_store;
  SignalingSessionHandler handler(hostName(), &log, &services, &key_store);
  net::SignalingServer server(&handler);
  if (!server.start("127.0.0.1", opts.port, err)) {
    res.stage = "start";
    res.error = err;
    log.write(LogLevel::Error, "selftest.fail",
              {{"stage", "start"}, {"error", err}});
    printSelftest(res);
    return 1;
  }
  res.port = server.port(err);
  log.write(LogLevel::Info, "selftest.server_up",
            {{"port", std::to_string(res.port)}});

  // In-process client performing the full handshake (the server runs its
  // accept/worker threads itself):
  //   HELLO -> HELLO -> PAIRING_CHALLENGE -> PAIRING_RESULT(accepted)
  //          -> APP_CATALOG_REQUEST -> APP_CATALOG(empty)
  // The pairing code + host name are captured for the §9 media key
  // derivation in step 10 (the same derivation the handler performs).
  std::string pairing_code, media_host;
  {
    net::SignalingClient client;
    if (client.connectTo("127.0.0.1", res.port, err)) {
      auto expect = [&client, &res, &err](
                        const char* want_kind,
                        const char* fail_stage = "exchange")
          -> std::optional<protocol::Envelope> {
        std::string err_code;
        auto env = client.readEnvelope(5000, err, err_code);
        if (!env) {
          res.stage = fail_stage;
          res.error = err.empty() ? err_code : err;
          return std::nullopt;
        }
        if (env->kind != want_kind) {
          res.stage = fail_stage;
          res.error = std::string("expected kind ") + want_kind + " got " +
                      env->kind;
          return std::nullopt;
        }
        res.reply_kind = env->kind;
        res.reply_kinds += (res.reply_kinds.empty() ? "" : ";") +
                           env->kind;
        return env;
      };

      // 1. Client HELLO.
      protocol::Envelope hello;
      hello.kind = "hello";
      protocol::Hello h;
      h.product_name = "macos-client";
      h.app_version = "0.1.0";
      h.capabilities = {protocol::Capability::APP_CATALOG,
                        protocol::Capability::INPUT};
      hello.payload = h;
      if (client.sendEnvelope(hello, err)) {
        // 2. Host HELLO.
        auto r1 = expect("hello");
        if (r1 && r1->schema_major != protocol::kProtocolMajor) {
          res.stage = "exchange";
          res.error = "schema_major mismatch";
          r1.reset();
        }

        // 3. Host PAIRING_CHALLENGE (nonce + host name, no code).
        auto r2 = r1 ? expect("pairing_challenge") : std::nullopt;
        std::string nonce, echoed_host;
        if (r2) {
          if (const auto* pc =
                  std::get_if<protocol::PairingChallenge>(&r2->payload)) {
            nonce = pc->challenge_nonce.value_or("");
            echoed_host = pc->host_name.value_or("");
          }
          media_host = echoed_host;
          if (nonce.empty()) {
            res.stage = "exchange";
            res.error = "challenge without nonce";
            r2.reset();
          }
        }

        // 4. Client pairing attempt: code (in-process, simulating the
        //    user typing the Host-displayed code) + echoed nonce.
        if (r2) {
          protocol::Envelope attempt;
          attempt.kind = "pairing_challenge";
          protocol::PairingChallenge pc;
          pairing_code = handler.currentPairingCode();
          pc.one_time_code = pairing_code;
          pc.challenge_nonce = nonce;
          pc.host_name = echoed_host;
          attempt.payload = pc;
          if (!client.sendEnvelope(attempt, err)) {
            res.stage = "exchange";
            res.error = err;
          }
        }

        // 5. Host PAIRING_RESULT (accepted per the canonical vector).
        auto r3 = r2 ? expect("pairing_result") : std::nullopt;
        if (r3) {
          if (const auto* pr =
                  std::get_if<protocol::PairingResult>(&r3->payload)) {
            res.pairing = pr->accepted ? "accepted" : "rejected";
            if (!pr->accepted) {
              res.stage = "exchange";
              res.error = "pairing rejected: " + pr->error_code;
            }
          }
        }

        // 6. Post-pairing control exchange: APP_CATALOG_REQUEST.
        std::optional<protocol::Envelope> r4;
        if (r3 && res.pairing == "accepted") {
          protocol::Envelope req;
          req.kind = "app_catalog_request";
          req.request_id = 1;
          protocol::AppCatalogRequest acr;
          acr.force_rescan = false;
          req.payload = acr;
          if (client.sendEnvelope(req, err))
            r4 = expect("app_catalog");
          else {
            res.stage = "exchange";
            res.error = err;
            r4.reset();
          }
        }

        // 7. APP_CATALOG: exactly the 3 fake-backed entries (RW-H-009;
        //    the catalog service is real, the source is a fake).
        if (r4) {
          if (const auto* cat =
                  std::get_if<protocol::AppCatalog>(&r4->payload)) {
            res.catalog_entries = cat->entries.size();
            if (cat->entries.size() == 3 &&
                r4->request_id.value_or(0) == 1u) {
              res.passed = true;
            } else {
              res.stage = "exchange";
              res.error = "app_catalog unexpected content";
            }
          } else {
            res.stage = "exchange";
            res.error = "app_catalog bad payload";
          }
        }

        // 8. LAUNCH_APP (first catalog entry) -> LAUNCH_RESULT started +
        //    non-empty application_session_id (PROTOCOL §5: session id
        //    present when state is started).
        if (res.passed) {
          const auto first_id =
              std::get_if<protocol::AppCatalog>(&r4->payload)
                  ->entries.front()
                  .app_id;
          protocol::Envelope lreq;
          lreq.kind = "launch_app";
          lreq.request_id = 2;
          protocol::LaunchApp la;
          la.app_id = first_id;  // app_id only — never paths/commands
          lreq.payload = la;
          std::optional<protocol::Envelope> r5;
          if (client.sendEnvelope(lreq, err))
            r5 = expect("launch_result");
          else {
            res.stage = "exchange";
            res.error = err;
          }
          if (r5) {
            const auto* lr =
                std::get_if<protocol::LaunchResult>(&r5->payload);
            if (lr && lr->state == protocol::LaunchState::STARTED &&
                lr->app_id == first_id &&
                lr->application_session_id.has_value() &&
                !lr->application_session_id->empty()) {
              res.launch = "started";
            } else {
              res.launch = "failed";
              res.stage = "exchange";
              res.error = "launch_result unexpected (want started + "
                          "application_session_id)";
            }
          }
        }

        // 9. LAUNCH_APP(unknown app_id) -> LAUNCH_RESULT failed +
        //    error_code unknown_app_id (allow-list gate; the launcher is
        //    never called for unknown ids).
        if (res.passed) {
          protocol::Envelope ureq;
          ureq.kind = "launch_app";
          ureq.request_id = 3;
          protocol::LaunchApp la;
          la.app_id = "app-nope";
          ureq.payload = la;
          std::optional<protocol::Envelope> r6;
          if (client.sendEnvelope(ureq, err))
            r6 = expect("launch_result");
          else {
            res.stage = "exchange";
            res.error = err;
          }
          if (r6) {
            const auto* lr =
                std::get_if<protocol::LaunchResult>(&r6->payload);
            if (lr && lr->state == protocol::LaunchState::FAILED &&
                lr->app_id == "app-nope" &&
                lr->error_code == "unknown_app_id") {
              res.launch_unknown = "rejected";
            } else {
              res.stage = "exchange";
              res.error = "unknown-app launch_result unexpected (want "
                          "failed + unknown_app_id)";
            }
          }
        }
      } else {
        res.stage = "exchange";
        res.error = err;
      }
      client.close();
    } else {
      res.stage = "exchange";
      res.error = err;
    }
  }

  // 10. RW-H-014: media channel exchange (PROTOCOL §9.2/§9.4/§9.5) —
  //     fake-backed + deterministic (no capture, no MFT: those are the
  //     consent-gated Windows integration test's domain). The paired
  //     session key was acquired into key_store in step 4; the media
  //     server must (a) reject a handshake proof under a wrong key
  //     (the §9.2 gate — no paired key match, no media) and (b)
  //     accept the proof under the real session key, then push
  //     keyframe-first §9.4-framed packets.
  if (res.passed && !pairing_code.empty() && !media_host.empty()) {
    const std::string session_key =
        core::PairingManager::deriveSessionKey(pairing_code, media_host);
    media::StreamRegistry media_streams;
    SelftestAead media_aead;
    SelftestMediaFrames media_frames;
    SelftestMediaShared media_shared;
    KeyStoreKeyProvider media_keys(&key_store);
    net::MediaServer media_server(media_aead, media_streams, media_frames,
                                  media_keys, media_shared,
                                  mediaNonceSource(), nullptr);
    if (media_server.start("127.0.0.1", 0, err)) {
      const uint16_t mport = media_server.port(err);

      // 10a. Wrong key -> 0x00 reject (§9.2).
      {
        net::TcpSocket s;
        uint8_t result_byte = 0;
        if (s.connectTo("127.0.0.1", mport, err)) {
          uint8_t nonce16[16] = {0};
          if (readExact(s, nonce16, 16, std::chrono::milliseconds(3000),
                        err)) {
            uint8_t msg[29];
            std::memcpy(msg, "rwh-media-v1|", 13);
            std::memcpy(msg + 13, nonce16, 16);
            const std::array<uint8_t, 32> zero_key{};
            const auto mac = media::hmacSha256(zero_key.data(), 32, msg, 29);
            if (s.sendAll(mac.data(), mac.size(), err))
              if (readExact(s, &result_byte, 1,
                            std::chrono::milliseconds(3000), err))
                res.media_handshake_reject =
                    (result_byte == 0x00) ? "rejected" : "unexpected";
          }
        }
        s.close();
      }

      // 10b. Paired key -> 0x01 accept + keyframe-first packets (§9.5).
      {
        net::TcpSocket sock;
        uint8_t result_byte = 0;
        bool hs_ok = false;
        if (sock.connectTo("127.0.0.1", mport, err)) {
          uint8_t nonce16[16] = {0};
          if (readExact(sock, nonce16, 16,
                        std::chrono::milliseconds(3000), err)) {
            uint8_t msg[29];
            std::memcpy(msg, "rwh-media-v1|", 13);
            std::memcpy(msg + 13, nonce16, 16);
            std::array<uint8_t, 32> key_bytes{};
            if (hexTo32(session_key, key_bytes)) {
              const auto mac =
                  media::hmacSha256(key_bytes.data(), 32, msg, 29);
              if (sock.sendAll(mac.data(), mac.size(), err))
                hs_ok = readExact(sock, &result_byte, 1,
                                  std::chrono::milliseconds(3000), err);
            }
          }
        }
        if (hs_ok && result_byte == 0x01) {
          res.media_handshake = "accepted";
          const uint8_t dummy[32] = {0};
          uint16_t want_id = 0;
          media::streamIdFor(SelftestMediaFrames::kWindow, want_id);
          for (int i = 0; i < 3; i++) {
            uint8_t hbuf[media::kMediaHeaderBytes];
            if (!readExact(sock, hbuf, sizeof(hbuf),
                           std::chrono::milliseconds(2000), err))
              break;
            media::MediaHeader h;
            if (!media::parseHeader(hbuf, sizeof(hbuf), h) ||
                h.stream_id != want_id)
              break;
            if (h.payload_len < media::kMediaGcmTagBytes) break;
            std::vector<uint8_t> ct(h.payload_len);
            if (!readExact(sock, ct.data(), ct.size(),
                           std::chrono::milliseconds(2000), err))
              break;
            std::vector<uint8_t> pt(h.payload_len -
                                    media::kMediaGcmTagBytes);
            size_t pt_len = pt.size();
            if (!media_aead.open(dummy, dummy, ct.data(), ct.size(),
                                 pt.data(), pt_len) ||
                pt_len == 0)
              break;
            res.media_packets++;
            if (i == 0)
              res.media_keyframe = (h.flags & media::kFlagKeyframe)
                                       ? "received"
                                       : "missing";
          }
        }
        sock.close();
      }
      media_server.stop();
    }
  }

  res.envelopes = server.envelopesReceived();
  // RW-H-009: pass requires the pre-existing conditions AND the
  // fake-backed catalog + launch exchange. RW-H-014 adds the media
  // channel exchange (handshake gate + keyframe-first push).
  res.passed = res.passed && res.catalog_entries == 3 &&
               res.launch == "started" && res.launch_unknown == "rejected" &&
               res.media_handshake == "accepted" &&
               res.media_handshake_reject == "rejected" &&
               res.media_keyframe == "received" && res.media_packets >= 1;
  if (!res.passed && res.stage != "start" && res.stage != "exchange" &&
      (res.media_handshake != "accepted" ||
       res.media_handshake_reject != "rejected" ||
       res.media_keyframe != "received")) {
    res.stage = "media";
    res.error = "media channel exchange: handshake=" + res.media_handshake +
                " reject=" + res.media_handshake_reject +
                " keyframe=" + res.media_keyframe + " packets=" +
                std::to_string(res.media_packets);
  }
  server.stop();
  drainConnectionWorkers();
  if (res.passed) {
    log.write(LogLevel::Info, "selftest.pass",
              {{"port", std::to_string(res.port)},
               {"pairing", res.pairing}});
  } else {
    log.write(LogLevel::Error, "selftest.fail",
              {{"stage", res.stage}, {"error", res.error}});
  }
  printSelftest(res);
  return res.passed ? 0 : 1;
}

}  // namespace remotewindows::app
