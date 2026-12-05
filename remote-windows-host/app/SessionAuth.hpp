#ifndef RWH_APP_SESSIONAUTH_HPP
#define RWH_APP_SESSIONAUTH_HPP

// RW-H-004 (H-NET): per-connection session authorization and the pairing
// state machine over the signaling channel (FR-13; PROTOCOL.md §6/§7).
//
// Portable (no Win32 APIs) so the state machine is unit-testable on any
// host. Components:
//   - PairingHost:             shared host-side one-time-code store.
//   - SessionAuth:             per-connection state machine; pure
//                              handle(envelope) -> replies (no I/O).
//   - SignalingSessionHandler: thin net::SignalingServer::Handler wiring.
//
// Content policy (AGENTS.md rule 9): structured logs only. Secret material
// (one-time codes, challenge nonces, derived session keys) is NEVER logged.

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "app/PairedKeyStore.hpp"
#include "app/window_emitter.hpp"
#include "core/input_router.hpp"
#include "core/pairing.hpp"
#include "core/protocol_types.hpp"
#include "network/signaling_server.hpp"

namespace remotewindows::core {
class CatalogService;
class LaunchService;
class PowerService;      // RW-H-015 (FR-08): typed SYSTEM_POWER_REQUEST adapter
class WindowActionService;  // RW-H-019 (Stage 3A): allow-listed WINDOW_ACTION
class WindowResizeService;  // RW-H-020 (FR-04 host): RESIZE_REQUEST handling
class FrameRateService;     // RW-H-021 (FR-06 host): FRAME_RATE_REQUEST
class SourceIpPolicy;       // RW-H-022 (H-NET/H-SEC): LAN source-IP hardening
class AppCloseService;      // FR-12 (H-APPS): graceful close_app (PROTOCOL §11)
}

namespace remotewindows::app {

class Logger;  // forward declared; handler takes an optional pointer

// Per-connection session state (task RW-H-004 requirement 1).
enum class SessionState {
  Unpaired = 0,  // no HELLO yet (or reset)
  Pairing = 1,   // challenge issued, awaiting a valid pairing attempt
  Paired = 2,    // pairing succeeded; session key derived
  Locked = 3,    // attempt limit hit; core lockout in effect
};

const char* sessionStateName(SessionState s);

// RW-H-008: shared cross-session control services (catalog + launch),
// injected by the app shell (RW-H-009 wiring). nullptr = legacy placeholder
// behavior (empty catalog / not_implemented) so the gating semantics and
// all pre-injection behavior stay byte-identical.
struct ControlServices {
  core::CatalogService* catalog = nullptr;
  core::LaunchService* launch = nullptr;
  // RW-H-015 (FR-08): the typed power adapter. nullptr = legacy
  // placeholder (not_implemented for a paired client) so all
  // pre-injection behavior stays byte-identical.
  core::PowerService* power = nullptr;
  // RW-H-018 (FR-05 host): the input router (window_id -> HWND via the
  // window registry + the platform SendInput seam + per-session
  // key/button state). nullptr = input_event stays dropped (pre-RW-H-018
  // behavior), so every pre-injection behavior stays byte-identical.
  core::InputRouter* input = nullptr;
  // RW-H-019 (Stage 3A source-side dismissal): the window-action
  // service (allow-listed activate/minimize/restore/stop_streaming/
  // request_close via the injected IWindowControl + ICaptureSession-
  // Stopper seams, target resolution via the window registry, typed
  // WindowActionResult). nullptr = legacy placeholder (not_implemented
  // for a paired client) so all pre-injection behavior stays
  // byte-identical.
  core::WindowActionService* window = nullptr;
  // RW-H-020 (FR-04 host): the window-resize service (window_id ->
  // live registry record, clamped to the documented sane bounds,
  // SIZE-ONLY SetWindowPos resize via the injected
  // IWindowResizeControl seam; typed ResizeAck with the applied size;
  // the registry's existing geometry-change detection then re-announces
  // the new geometry, RW-H-017). nullptr = legacy placeholder
  // (not_implemented for a paired client) so all pre-injection
  // behavior stays byte-identical.
  core::WindowResizeService* resize = nullptr;
  // RW-H-021 (FR-06 host): the per-window FPS policy + push-loop pacer
  // (frame_rate_request -> typed stream_status with the MEASURED fps;
  // each window's push-loop paces its AUs to its own target via frame
  // drop — keyframes retained, the first re-sync keyframe never
  // dropped). nullptr = legacy placeholder (not_implemented for a
  // paired client) so all pre-injection behavior stays byte-identical.
  core::FrameRateService* frame_rate = nullptr;
  // FR-12 (H-APPS, PROTOCOL §11, schema 0.2.0): the close_app service —
  // graceful close of an app the Host itself launched and tracks
  // (launch-registry scope; the session's main window resolved through
  // the live registry; the REAL WM_CLOSE via the shared IWindowControl
  // seam; bounded process-exit wait; the §11 error mapping
  // ok/not_found/not_running/close_refused/close_failed; v1 is
  // graceful-only — no force-terminate). nullptr = legacy placeholder
  // (not_implemented for a paired client) so all pre-injection
  // behavior stays byte-identical.
  core::AppCloseService* close_app = nullptr;
};


// Kinds gated by pairing (task RW-H-004 requirement 3 / PROTOCOL §6).
// While unpaired none of these may be processed; after pairing the
// catalog returns an empty placeholder and the rest answer
// not_implemented until their owning task lands.
bool isGatedControlKind(const std::string& kind);

// Host-side one-time-code store (FR-13: "one-time code shown on the Host,
// single use"). One shared instance per Host process; every unpaired
// session verifies against it, so the attempt limit and lockout are
// code-level (conservative) rather than per-client.
class PairingHost {
 public:
  PairingHost();
  PairingHost(const PairingHost&) = delete;
  PairingHost& operator=(const PairingHost&) = delete;

  // Starts (or restarts) a one-time-code epoch: generates the 6-digit
  // code via core::PairingManager::rotateCode and stamps its creation
  // time (drives the code TTL).
  void beginEpoch(uint64_t now_ms);

  // True while a generated, not-yet-consumed code is available.
  bool hasCode() const;

  // True while the generated code is available AND within its TTL
  // (core::PairingConfig code_ttl_seconds). Consumed OR expired codes
  // report false — the tray's rotate path (FR-13) must not display a
  // dead code.
  bool hasActiveCode(uint64_t now_ms) const;

  // The current code (in-process access, e.g. the selftest client).
  // NEVER log this value.
  std::string currentCode() const;

  // Verifies a presented code; updates attempts / lockout / expiry state.
  core::PairingState verifyCode(const std::string& presented, uint64_t now_ms);

  // Marks the current code consumed (successful pairing).
  void consume();

 private:
  // Must stay in sync with the PairingConfig passed to mgr_ below.
  static constexpr uint32_t kCodeTtlSeconds = 300;
  core::PairingManager mgr_;
  mutable std::mutex mu_;
  std::string code_;  // never logged
  uint64_t code_created_ms_ = 0;  // stamped in beginEpoch (drives TTL)
};

// Per-connection session state machine. Construct one per TCP connection
// and feed it that connection's envelopes in order (the signaling server
// runs one worker thread per connection, so no internal locking is
// needed).
class SessionAuth {
 public:
  explicit SessionAuth(PairingHost* pairing, std::string host_name,
                       std::function<uint64_t()> now_ms = {},
                       ControlServices* services = nullptr);

  SessionState state() const { return state_; }
  const std::string& hostName() const { return host_name_; }

  // Derived session key (empty until paired). Kept in memory for later
  // MAC use (PROTOCOL §7.4, ADR-0001 lightweight path) — never logged.
  const std::string& sessionKey() const { return session_key_; }

  // RW-H-018 (FR-05 host): the outcome of the most recent input_event
  // routed through handle() (nullopt until one is processed). Read by
  // the signaling handler for its structured audit log only.
  std::optional<core::InputRouteResult> lastInputRoute() const {
    return last_input_route_;
  }

  // Processes one client envelope and returns the envelopes to send back
  // (0..2). No I/O except the injected input routing (FR-05 host): a
  // PAIRED input_event is routed through the ControlServices input
  // router (window_id -> HWND, coordinate/DPI mapping, SendInput on
  // Windows) and its outcome recorded for the audit log — input_event
  // has NO typed result envelope in schema v0.1.0, so the reply is empty
  // in every state (unpaired = denied by the drop, PROTOCOL §6).
  // app_catalog_request while unpaired is still dropped (no error field
  // in schema v0.1.0), as are host->client kinds sent in the wrong
  // direction.
  std::vector<protocol::Envelope> handle(const protocol::Envelope& in);

 private:
 uint64_t nowMs() const;
  protocol::Envelope helloReply() const;
  protocol::Envelope challengeReply() const;
  protocol::Envelope pairingReply(bool accepted, const std::string& error_code,
                                  const std::string& safe_message) const;
  std::vector<protocol::Envelope> controlReply(const protocol::Envelope& in,
                                               bool paired);

  PairingHost* pairing_;
  std::string host_name_;
  std::function<uint64_t()> now_ms_;
  ControlServices* services_;  // RW-H-008; nullptr = legacy placeholders
  SessionState state_ = SessionState::Unpaired;
  std::string nonce_;       // issued challenge nonce; never logged
  std::string session_key_;  // never logged
  // RW-H-018: audit context for the last routed input_event (the
  // handler's structured log reads it; not sent on the wire).
  std::optional<core::InputRouteResult> last_input_route_;
};

// SignalingServer::Handler that maintains one SessionAuth per connection
// and routes envelopes through it. `log` is optional (nullptr in unit
// tests) and only receives structured, secret-free fields.
//
// RW-H-017 (H-WINDOWS): also implements app::WindowPushSink — the
// host->client window lifecycle emission (window_announce /
// window_remove from app::WindowSignalEmitter) broadcasts to every
// PAIRED connection and ONLY those (PROTOCOL §6: unpaired clients
// receive no window state).
class SignalingSessionHandler : public net::SignalingServer::Handler,
                                public WindowPushSink {
 public:
  // `keys` (RW-H-014, optional): the host-side store of currently-
  // paired session keys. On a session's transition to Paired its
  // derived session key is acquired there (refcounted per connection);
  // on disconnection (or re-pairing) it is released. The media channel
  // (PROTOCOL §9.2/§9.3) verifies handshakes against the store and
  // derives per-window stream keys from it. nullptr = legacy
  // behavior (no media key sharing).
  explicit SignalingSessionHandler(std::string host_name, Logger* log = nullptr,
                                   ControlServices* services = nullptr,
                                   PairedKeyStore* keys = nullptr);

  bool onEnvelope(net::Connection& c,
                  const protocol::Envelope& e) override;
  void onDisconnection(net::Connection& c) override;

  // RW-H-017 (H-WINDOWS): the host->client push channel. Sends
  // `envelope` to every connection whose session is Paired (never to
  // unpaired ones — PROTOCOL §6). Returns the number of paired
  // connections reached. Safe to call from any thread (the
  // registry-notification thread) concurrently with worker-thread
  // replies: per-connection send serialization lives in
  // net::Connection, and the connection snapshot keeps each
  // Connection alive for the duration of the send.
  size_t broadcastToPaired(const protocol::Envelope& envelope) override;

  // The signaling server owning the live connections (RW-H-017). Set
  // right after server construction, before the window-discovery source
  // starts, so no notification can arrive before this is set. nullptr
  // = no push channel (pre-RW-H-017 behavior). The server outlives
  // this handler in the app shell (the handler is a local declared
  // before the server; locals destruct in reverse order).
  void setSignalingServer(net::SignalingServer* server) { server_ = server; }

  // RW-H-022 (H-NET/H-SEC): install the shared LAN source-IP policy. The
  // handler records each client's IP on its Paired transition (trusted set)
  // and exposes the "pairing admission is open" predicate (a fresh,
  // unexpired one-time code is active) to the policy. The policy must
  // outlive the handler (or the last server that consults it). nullptr =
  // no source-IP hardening (byte-identical pre-RW-H-022 behavior; the
  // default for every test and the selftest).
  void setSourceIpPolicy(core::SourceIpPolicy* p);
  // True while a fresh, unexpired one-time code is active (the policy's
  // "admission open" predicate). Never logs the code.
  bool pairingOpen() const;

  // In-process access to the current one-time code (selftest only;
  // never logged).
  std::string currentPairingCode() const { return pairing_.currentCode(); }
  size_t sessionCount() const;

  // FR-13 UI channel (tray "Show pairing code...", RW-H-005): returns
  // the current active one-time code; if the code was already consumed
  // or expired (no active code) it starts a fresh epoch via
  // PairingHost::beginEpoch (core::PairingManager::rotateCode) and
  // returns the new code. Display-only: the value is shown via
  // MessageBox by the caller and is NEVER logged or written to a file.
  std::string rotateOrCurrentCode();

 private:
  std::shared_ptr<SessionAuth> sessionFor(net::Connection* c);

  PairingHost pairing_;
  std::string host_name_;
  Logger* log_;
  ControlServices* services_;  // RW-H-008; passed to every SessionAuth
  PairedKeyStore* keys_;       // RW-H-014; nullptr = no media key sharing
  // RW-H-017: the signaling server (connection snapshots for the push
  // channel); nullptr = no push channel. Set once before the window
  // source starts (see setSignalingServer).
  net::SignalingServer* server_ = nullptr;
  // RW-H-022: shared LAN source-IP policy (nullptr = no hardening). Owned
  // by the app shell (a shared_ptr); this is a non-owning pointer.
  core::SourceIpPolicy* ip_policy_ = nullptr;
  mutable std::mutex mu_;
  std::unordered_map<const net::Connection*, std::shared_ptr<SessionAuth>>
      sessions_;
  // RW-H-014: the derived session key (hex) currently held in the
  // paired key store. Persists across signaling disconnects (PROTOCOL
  // §7.6: "On any disconnect the Host resets per-connection key/button
  // state and sequence trackers; pairing state persists"); it is
  // released only when a later pairing epoch supersedes it (onEnvelope),
  // so the separately-opened media channel (PROTOCOL §9.2) stays
  // authenticated after the signaling connection ends.
  std::string held_key_;
  static uint64_t nowMs();
};

}  // namespace remotewindows::app

#endif
