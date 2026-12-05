
#include "app/SessionAuth.hpp"

#include <chrono>
#include <cstdio>

#include "app/Logger.hpp"
#include "core/catalog_service.hpp"
#include "core/app_close_service.hpp"
#include "core/input_router.hpp"
#include "core/power_service.hpp"
#include "core/window_control.hpp"
#include "core/resize_service.hpp"
#include "core/frame_rate_service.hpp"
#include "core/source_ip_policy.hpp"

namespace remotewindows::app {

namespace {

uint64_t steadyMs() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

const char* safeMessageFor(const std::string& error_code) {
  // User-safe, machine-stable descriptions. Never contain secrets.
  if (error_code == "invalid_code")
    return "Pairing code was not accepted";
  if (error_code == "locked")
    return "Too many attempts; pairing is temporarily locked";
  if (error_code == "expired")
    return "Pairing code expired";
  if (error_code == "not_paired")
    return "Pair with the host before sending this message";
  if (error_code == "not_implemented")
    return "Not implemented yet";
  return "Operation not allowed in the current session state";
}

}  // namespace

const char* sessionStateName(SessionState s) {
  switch (s) {
    case SessionState::Unpaired: return "unpaired";
    case SessionState::Pairing: return "pairing";
    case SessionState::Paired: return "paired";
    case SessionState::Locked: return "locked";
  }
  return "unknown";
}

bool isGatedControlKind(const std::string& kind) {
  return kind == "app_catalog_request" || kind == "launch_app" ||
         kind == "close_app" || kind == "input_event" ||
         kind == "resize_request" || kind == "window_action" ||
         kind == "frame_rate_request" || kind == "system_power_request";
}

// --------------------------------------------------------------- PairingHost

PairingHost::PairingHost()
    // PROTOCOL.md §7.4: 3 failures then a 60 s lockout; code TTL per
    // core::PairingConfig default (300 s).
    : mgr_(core::PairingConfig{"", 3, 60, kCodeTtlSeconds}) {}

void PairingHost::beginEpoch(uint64_t now_ms) {
  std::lock_guard<std::mutex> lk(mu_);
  std::string code;
  mgr_.rotateCode(code, now_ms);
  code_ = std::move(code);
  code_created_ms_ = now_ms;
}

bool PairingHost::hasCode() const {
  std::lock_guard<std::mutex> lk(mu_);
  return !code_.empty();
}

bool PairingHost::hasActiveCode(uint64_t now_ms) const {
  std::lock_guard<std::mutex> lk(mu_);
  if (code_.empty()) return false;
  // Same comparison as core::PairingManager::verifyCode (strict >).
  return now_ms - code_created_ms_ <= uint64_t(kCodeTtlSeconds) * 1000;
}

std::string PairingHost::currentCode() const {
  std::lock_guard<std::mutex> lk(mu_);
  return code_;
}

core::PairingState PairingHost::verifyCode(const std::string& presented,
                                           uint64_t now_ms) {
  std::lock_guard<std::mutex> lk(mu_);
  return mgr_.verifyCode(presented, now_ms);
}

void PairingHost::consume() {
  std::lock_guard<std::mutex> lk(mu_);
  code_.clear();
}

// -------------------------------------------------------------- SessionAuth

SessionAuth::SessionAuth(PairingHost* pairing, std::string host_name,
                         std::function<uint64_t()> now_ms,
                         ControlServices* services)
    : pairing_(pairing),
      host_name_(std::move(host_name)),
      now_ms_(std::move(now_ms)),
      services_(services) {}

uint64_t SessionAuth::nowMs() const {
  return now_ms_ ? now_ms_() : steadyMs();
}

protocol::Envelope SessionAuth::helloReply() const {
  protocol::Envelope reply;
  reply.kind = "hello";
  protocol::Hello h;
  h.product_name = "windows-host";
  h.app_version = "0.1.0";
  // RW-H-017 capability honesty: advertise only what is implemented.
  // MULTI_WINDOW + AUXILIARY_WINDOWS are real (the host emits
  // window_announce / window_remove to paired clients — the window
  // lifecycle emission path, incl. session-correlated auxiliary
  // dialogs). INPUT is RE-ADVERTISED — input_event is now routed to
  // the target window (window registry HWND resolution + SendInput
  // via the injected input router) and its per-session key/button
  // state is released on disconnect. RESIZE is RE-ADVERTISED
  // (RW-H-020, FR-04 host): resize_request is now handled for paired
  // clients (window registry HWND resolution + SIZE-ONLY SetWindowPos
  // resize via the injected IWindowResizeControl seam, clamped to the
  // documented sane bounds; typed resize_ack with the applied size).
  h.capabilities = {protocol::Capability::APP_CATALOG,
                    protocol::Capability::LAUNCH,
                    protocol::Capability::MULTI_WINDOW,
                    protocol::Capability::INPUT,
                    protocol::Capability::RESIZE,
                    protocol::Capability::POWER,
                    protocol::Capability::AUXILIARY_WINDOWS};
  reply.payload = h;
  return reply;
}

protocol::Envelope SessionAuth::challengeReply() const {
  protocol::Envelope challenge;
  challenge.kind = "pairing_challenge";
  protocol::PairingChallenge pc;
  pc.host_name = host_name_;
  // The challenge MUST carry the same nonce the server verifies the client's
  // echo against: the nonce_ member, which the hello handler assigns on the
  // line immediately before this is called. The previous behavior regenerated
  // a nonce here via makeChallengeNonce(nowMs()), so the challenge carried a
  // DIFFERENT nonce than nonce_ whenever the two nowMs() calls straddled a
  // millisecond boundary. The client then echoed the challenge's nonce, which
  // never matched nonce_, and pairing was rejected with invalid_code -- the
  // load-dependent async-loopback timing flake. Use the stored nonce.
  // RW-H-016.
  pc.challenge_nonce = nonce_;
  challenge.payload = pc;
  return challenge;
}

protocol::Envelope SessionAuth::pairingReply(bool accepted,
                                             const std::string& error_code,
                                             const std::string& safe_message)
    const {
  protocol::Envelope reply;
  reply.kind = "pairing_result";
  protocol::PairingResult pr;
  pr.accepted = accepted;
  pr.error_code = error_code;
  pr.safe_message = safe_message.empty() ? std::string() : safe_message;
  reply.payload = pr;
  return reply;
}

std::vector<protocol::Envelope> SessionAuth::controlReply(
    const protocol::Envelope& in, bool paired) {
  // Typed result envelope per request kind (PROTOCOL §6: "denied,
  // error_code = not_paired" while unpaired). request_id is echoed on
  // K_RESULT kinds. app_catalog carries no error field — unpaired
  // requests are dropped (empty return) and logged by the handler.
  const std::string& k = in.kind;

  if (k == "input_event") {
    // RW-H-018 (FR-05 host): input_event has NO typed result envelope
    // in schema v0.1.0 (fire-and-forget), so the reply is empty in
    // every state. While UNPAIRED the request is DENIED by the drop
    // (PROTOCOL §6; the handler audit-logs session.gated). While PAIRED
    // it is routed to the target window: window_id -> live HWND via
    // the window registry, client-space coordinates mapped to the
    // SendInput absolute space, the window brought to the foreground,
    // then the mouse/key actions injected (the Win32 seam does the real
    // SetForegroundWindow + SendInput). Per-session key/button state is
    // tracked by the router and released on disconnect (FR-05 "no
    // stuck keys"). The route outcome is recorded (lastInputRoute) for
    // the handler's audit log only — never sent on the wire.
    if (paired && services_ && services_->input) {
      if (const auto* ie = std::get_if<protocol::InputEvent>(&in.payload))
        last_input_route_ = services_->input->route(this, *ie);
      else
        last_input_route_ = core::InputRouteResult::Rejected;
    }
    return {};
  }

  if (k == "app_catalog_request") {
    if (!paired) return {};  // no error field on app_catalog; drop
    protocol::Envelope out;
    out.kind = "app_catalog";
    out.request_id = in.request_id;
    if (services_ && services_->catalog) {
      // RW-H-008: real catalog from the shared CatalogService (FR-01).
      bool force = false;
      if (const auto* req =
              std::get_if<protocol::AppCatalogRequest>(&in.payload))
        force = req->force_rescan;
      out.payload = services_->catalog->snapshot(force);
    } else {
      protocol::AppCatalog cat;
      cat.catalog_revision = 1;  // placeholder; empty entries (catalog
                                 // scanner is a later task — do not invent)
      cat.entries = {};
      out.payload = cat;
    }
    return {out};
  }

  if (k == "launch_app") {
    protocol::Envelope out;
    out.kind = "launch_result";
    out.request_id = in.request_id;
    protocol::LaunchResult lr;
    if (const auto* la = std::get_if<protocol::LaunchApp>(&in.payload))
      lr.app_id = la->app_id;
    if (paired && services_ && services_->launch) {
      // RW-H-008: real launch through the allow-listed LaunchService
      // (FR-02); the client sent only an app_id.
      lr = services_->launch->handleLaunch(lr.app_id);
    } else {
      lr.state = protocol::LaunchState::FAILED;
      lr.error_code = paired ? "not_implemented" : "not_paired";
      lr.safe_message = safeMessageFor(lr.error_code);
    }
    out.payload = lr;
    return {out};
  }

  if (k == "close_app") {
    // FR-12 (H-APPS, PROTOCOL §11, schema 0.2.0): close_app is now
    // HANDLED for PAIRED clients — graceful close of an app the Host
    // ITSELF launched and tracks (launch-registry scope: the client
    // sends only an app_id + optional session id; the service
    // resolves the tracked launch session, resolves the session's
    // main window through the live registry (never a wild handle),
    // posts the REAL WM_CLOSE through the shared IWindowControl seam
    // so the app decides how to quit, and waits for the process to
    // exit within the bounded close wait). GRACEFUL-ONLY in v1: no
    // force-terminate. Error mapping (PROTOCOL §11): ok / not_found /
    // not_running / close_refused / close_failed. UNPAIRED requests
    // are DENIED with error_code "not_paired" (PROTOCOL §6; nothing
    // is executed). A missing service (null) keeps the legacy
    // not_implemented placeholder.
    protocol::Envelope out;
    out.kind = "close_app_result";
    out.request_id = in.request_id;
    protocol::CloseAppResult car;
    if (const auto* ca = std::get_if<protocol::CloseApp>(&in.payload))
      car.app_id = ca->app_id;
    if (paired && services_ && services_->close_app) {
      protocol::CloseApp req;
      if (const auto* ca = std::get_if<protocol::CloseApp>(&in.payload))
        req = *ca;
      car = services_->close_app->handle(req, /*paired=*/true);
    } else {
      car.ok = false;
      car.error_code = paired ? "not_implemented" : "not_paired";
      car.safe_message = safeMessageFor(car.error_code);
    }
    out.payload = car;
    return {out};
  }

  if (k == "resize_request") {
    // RW-H-020 (FR-04 host): resize_request is now HANDLED for PAIRED
    // clients. The window_id is resolved to the live registry record
    // (never a wild handle; unknown -> typed not_found), the window is
    // resized to the requested size — SIZE ONLY (the Win32 seam uses
    // SetWindowPos SWP_NOMOVE: the position is NOT changed) — through
    // the injected window-resize service, clamped to the documented
    // sane bounds (minimum tracking size / monitor work area). The
    // typed resize_ack carries the APPLIED (post-clamp) size; the
    // registry's EXISTING geometry-change detection (WinEvent
    // LOCATIONCHANGE + the 2 s reconciliation scan, RW-H-017) then
    // re-announces the new geometry to the paired clients. UNPAIRED
    // requests are DENIED with error_code "not_paired" (PROTOCOL §6;
    // nothing is executed). A missing service (null) keeps the legacy
    // not_implemented placeholder.
    protocol::Envelope out;
    out.kind = "resize_ack";
    out.request_id = in.request_id;
    protocol::ResizeAck ra;
    if (const auto* rr = std::get_if<protocol::ResizeRequest>(&in.payload))
      ra.window_id = rr->window_id;
    if (paired && services_ && services_->resize) {
      protocol::ResizeRequest req;
      if (const auto* rr = std::get_if<protocol::ResizeRequest>(&in.payload))
        req = *rr;
      ra = services_->resize->handle(req, /*paired=*/true);
    } else {
      ra.ok = false;
      ra.error_code = paired ? "not_implemented" : "not_paired";
    }
    out.payload = ra;
    return {out};
  }

  if (k == "window_action") {
    // RW-H-019 (Stage 3A source-side dismissal): window_action is now
    // HANDLED for PAIRED clients. The allow-listed
    // activate/minimize/restore/stop_streaming/request_close are
    // executed through the injected window-action service — target
    // resolution window_id -> live registry record (never a wild
    // handle; unknown -> typed not_found), the platform window
    // operations + the per-window capture-session stop behind the
    // injectable IWindowControl / ICaptureSessionStopper seams, and
    // safe close semantics (auxiliary = PostMessage WM_CLOSE so the
    // app's own unsaved-data prompt works; main = stop_streaming,
    // never a terminate/force-kill) — and the typed
    // WindowActionResult (OK/DENIED/FAILED + error_code + safe_message)
    // is returned. UNPAIRED requests are DENIED with error_code
    // "not_paired" (PROTOCOL §6; nothing is executed). A missing
    // service (null) keeps the legacy not_implemented placeholder.
    protocol::Envelope out;
    out.kind = "window_action_result";
    out.request_id = in.request_id;
    protocol::WindowActionResult war;
    if (const auto* wa = std::get_if<protocol::WindowAction>(&in.payload)) {
      war.window_id = wa->window_id;
      war.kind = wa->kind;
    }
    if (paired && services_ && services_->window) {
      protocol::WindowAction req;
      if (const auto* wa = std::get_if<protocol::WindowAction>(&in.payload))
        req = *wa;
      war = services_->window->handle(req, /*paired=*/true);
    } else {
      war.state = protocol::WindowActionResultState::DENIED;
      war.error_code = paired ? "not_implemented" : "not_paired";
      war.safe_message = safeMessageFor(war.error_code);
    }
    out.payload = war;
    return {out};
  }

  if (k == "frame_rate_request") {
    // RW-H-021 (FR-06 host): frame_rate_request is now HANDLED for
    // PAIRED clients. The per-window target FPS is set through the
    // injected frame-rate service (each window's push-loop then paces
    // ITS AUs to its OWN target via frame drop — keyframes retained,
    // the first re-sync keyframe never dropped); the typed stream_status
    // carries the stream state + the MEASURED (actual) fps (the real
    // emitted AU rate, NOT the requested target). UNPAIRED requests are
    // DENIED with error_code "not_paired" (PROTOCOL §6; nothing is
    // applied). An unknown window_id -> typed not_found (nothing
    // applied, never a wild handle); an out-of-range target -> typed
    // invalid_fps. A missing service (null) keeps the legacy
    // not_implemented placeholder. (v0.1.0 has no dedicated
    // frame_rate_ack message — stream_status is the result kind; the
    // request is fire-and-forget with feedback via stream_status, so
    // request_id is NOT echoed.)
    protocol::Envelope out;
    out.kind = "stream_status";
    if (paired && services_ && services_->frame_rate) {
      protocol::FrameRateRequest req;
      if (const auto* fr = std::get_if<protocol::FrameRateRequest>(&in.payload))
        req = *fr;
      out.payload = services_->frame_rate->handle(req, /*paired=*/true,
                                                  nowMs() * 1000);
    } else {
      protocol::StreamStatus ss;
      if (const auto* fr = std::get_if<protocol::FrameRateRequest>(&in.payload))
        ss.window_id = fr->window_id;
      ss.state = protocol::StreamState::ERROR;
      ss.error_code = paired ? "not_implemented" : "not_paired";
      out.payload = ss;
    }
    return {out};
  }

  if (k == "system_power_request") {
    protocol::Envelope out;
    out.kind = "system_power_result";
    out.request_id = in.request_id;
    protocol::SystemPowerResult spr;
    if (const auto* sp =
            std::get_if<protocol::SystemPowerRequest>(&in.payload))
      spr.action = sp->action;
    if (paired && services_ && services_->power) {
      // RW-H-015 (FR-08): the typed power adapter — on Windows this is
      // the real path (SE_SHUTDOWN_NAME gate, then SetSuspendState /
      // InitiateSystemShutdownExW behind the injected executor). It
      // validates the enum (SLEEP/SHUTDOWN only), never auto-retries,
      // and reports accepted/denied/failed (ADR-0004).
      spr = services_->power->handleRequest(spr.action, /*paired=*/true);
    } else {
      spr.state = protocol::PowerResultState::DENIED;
      spr.error_code = paired ? "not_implemented" : "not_paired";
      spr.safe_message = safeMessageFor(spr.error_code);
    }
    out.payload = spr;
    return {out};
  }

  return {};  // defensive: unknown gated kind
}

std::vector<protocol::Envelope> SessionAuth::handle(
    const protocol::Envelope& in) {
  // ---- HELLO: always accepted; (re)issues the challenge when unpaired ----
  if (in.kind == "hello") {
    std::vector<protocol::Envelope> out{helloReply()};
    if (state_ != SessionState::Paired) {
      // Fresh nonce per challenge; the previous one stops being valid.
      nonce_ = core::makeChallengeNonce(nowMs());
      out.push_back(challengeReply());
      state_ = SessionState::Pairing;
    }
    return out;
  }

  // ---- PAIRING (client presents code + echoed nonce) --------------------
  if (in.kind == "pairing_challenge") {
    if (state_ == SessionState::Paired)
      return {pairingReply(true, "", "")};  // idempotent
    if (state_ == SessionState::Unpaired)
      return {pairingReply(false, "invalid_state",
                           "Send the pairing code after the host challenge")};

    // Pairing or Locked: verify nonce echo AND code.
    const auto* pc = std::get_if<protocol::PairingChallenge>(&in.payload);
    const bool nonce_ok =
        pc && pc->challenge_nonce.has_value() &&
        *pc->challenge_nonce == nonce_;
    const bool code_available = pairing_ && pairing_->hasCode();

    if (!nonce_ok || !code_available) {
      // Count the failed attempt (shared manager enforces the attempt
      // limit and lockout) but never pair: empty presentation can only
      // ever mismatch.
      const core::PairingState st =
          pairing_ ? pairing_->verifyCode("", nowMs())
                   : core::PairingState{};
      const std::string err = st.locked ? "locked" : "invalid_code";
      state_ = st.locked ? SessionState::Locked : SessionState::Pairing;
      return {pairingReply(false, err, safeMessageFor(err))};
    }

    const std::string presented = pc->one_time_code.value_or("");
    const core::PairingState st = pairing_->verifyCode(presented, nowMs());
    if (st.paired) {
      state_ = SessionState::Paired;
      session_key_ =
          core::PairingManager::deriveSessionKey(presented, host_name_);
      pairing_->consume();  // one-time code: single use
      return {pairingReply(true, "", "")};
    }
    state_ = st.locked ? SessionState::Locked : SessionState::Pairing;
    return {pairingReply(false, st.error, safeMessageFor(st.error))};
  }

  // ---- pairing_result is host->client only (PROTOCOL §3) ----------------
  if (in.kind == "pairing_result") {
    return {pairingReply(false, "invalid_state",
                         "pairing_result is sent by the host only")};
  }

  // ---- HEARTBEAT: allowed in every state (FR-02/FR-05 gating) -----------
  if (in.kind == "heartbeat") {
    protocol::Envelope out;
    out.kind = "heartbeat";
    protocol::Heartbeat hb;
    hb.sender_time_ms = static_cast<int64_t>(nowMs());
    out.payload = hb;
    std::vector<protocol::Envelope> replies{std::move(out)};
    // RW-H-008 heartbeat piggyback (thread-local: this connection's
    // replies only — net::Connection is owned by its worker thread).
    // Two concurrent workers may both observe the revision change and
    // both notify; a duplicate app_catalog_changed is idempotent for the
    // client, so no cross-connection coordination is needed.
    if (services_ && services_->catalog) {
      const uint32_t rev = services_->catalog->revision();
      if (rev != services_->catalog->lastBroadcastRevision()) {
        services_->catalog->markBroadcast(rev);
        protocol::Envelope ev;
        ev.kind = "app_catalog_changed";
        protocol::AppCatalogChanged ac;
        ac.catalog_revision = rev;
        ev.payload = ac;
        replies.push_back(std::move(ev));
      }
    }
    if (services_ && services_->launch) {
      for (auto st : services_->launch->sweep()) {
        protocol::Envelope ev;
        ev.kind = "app_status";
        ev.payload = std::move(st);
        replies.push_back(std::move(ev));
      }
    }
    return replies;
  }

  // ---- gated control kinds ----------------------------------------------
  if (isGatedControlKind(in.kind))
    return controlReply(in, state_ == SessionState::Paired);

  // Host->client kinds and anything else reaching the handler: drop.
  // (The server already dropped unknown/malformed envelopes before this
  // point; direction misuse is logged by the handler.)
  return {};
}

// ---------------------------------------------------- SignalingSessionHandler

SignalingSessionHandler::SignalingSessionHandler(std::string host_name,
                                                 Logger* log,
                                                 ControlServices* services,
                                                 PairedKeyStore* keys)
    : host_name_(std::move(host_name)), log_(log), services_(services),
      keys_(keys) {
  pairing_.beginEpoch(nowMs());
  if (log_)
    log_->write(LogLevel::Info, "host.pairing_epoch",
                {{ "host", host_name_}});  // no code material in logs
}

void SignalingSessionHandler::setSourceIpPolicy(core::SourceIpPolicy* p) {
  ip_policy_ = p;
  if (p)
    // The policy's "admission open" predicate: a fresh, unexpired one-time
    // code is active (so a not-yet-paired LAN client can still connect and
    // pair). Never logs the code.
    p->setAdmissionOpenFn([this] { return pairingOpen(); });
}

bool SignalingSessionHandler::pairingOpen() const {
  return pairing_.hasActiveCode(nowMs());
}

std::shared_ptr<SessionAuth> SignalingSessionHandler::sessionFor(
    net::Connection* c) {
  std::lock_guard<std::mutex> lk(mu_);
  auto it = sessions_.find(c);
  if (it == sessions_.end()) {
    std::function<uint64_t()> default_clock;
    auto s = std::make_shared<SessionAuth>(
        &pairing_, host_name_, default_clock, services_);
    it = sessions_.emplace(c, std::move(s)).first;
  }
  return it->second;
}

size_t SignalingSessionHandler::broadcastToPaired(
    const protocol::Envelope& envelope) {
  net::SignalingServer* server = server_;
  if (!server) return 0;
  // shared_ptr copies keep every Connection alive for the whole
  // iteration, even if a per-connection worker concurrently closes and
  // deregisters it (its send then fails and is simply not counted).
  const std::vector<std::shared_ptr<net::Connection>> live =
      server->liveConnections();
  std::vector<net::Connection*> paired;
  {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& c : live) {
      const auto it = sessions_.find(c.get());
      if (it != sessions_.end() &&
          it->second->state() == SessionState::Paired)
        paired.push_back(c.get());
    }
  }
  size_t reached = 0;
  for (net::Connection* c : paired) {
    std::string err;
    // Fire-and-forget: a failed send can only mean the connection is
    // closing (the worker deregisters the session); the next
    // notification re-announces anyway (idempotent upserts).
    if (c->sendEnvelope(envelope, err)) ++reached;
  }
  return reached;
}

size_t SignalingSessionHandler::sessionCount() const {
  std::lock_guard<std::mutex> lk(mu_);
  return sessions_.size();
}

std::string SignalingSessionHandler::rotateOrCurrentCode() {
  const uint64_t now = nowMs();
  if (!pairing_.hasActiveCode(now)) pairing_.beginEpoch(now);
  return pairing_.currentCode();  // never logged
}

bool SignalingSessionHandler::onEnvelope(net::Connection& c,
                                         const protocol::Envelope& e) {
  auto session = sessionFor(&c);
  std::vector<protocol::Envelope> replies = session->handle(e);

  // RW-H-014: hand the paired session key to the media channel
  // (PROTOCOL §9.2/§9.3) — acquired when a session reaches Paired, and
  // superseded (old key released, new key acquired) when a later pairing
  // derives a different key. The key is NEVER released on disconnect:
  // PROTOCOL §7.6 requires pairing state to persist across a disconnect,
  // and the media channel (a separate connection, §9.2) is still
  // authenticated by it. The key itself is never logged; only the state
  // transition is observed.
  if (keys_ && session->state() == SessionState::Paired) {
    const std::string key = session->sessionKey();
    std::lock_guard<std::mutex> lk(mu_);
    if (key != held_key_) {
      if (!held_key_.empty()) keys_->release(held_key_);  // supersession
      keys_->acquire(key);
      held_key_ = key;
    }
  }

  // RW-H-022 (H-NET/H-SEC): record the paired client's source IP into the
  // shared LAN source-IP policy (idempotent; a null policy = no hardening).
  // This is what keeps the paired client's later reconnects AND the
  // separately-opened media channel (PROTOCOL §9.2 / §7.6: pairing
  // persists across a signaling disconnect) admitted after the pairing
  // window closes. peerIp() is a stable, secret-free field (never logged).
  if (ip_policy_ && session->state() == SessionState::Paired)
    ip_policy_->addTrusted(c.peerIp());

  if (log_) {
    // Structured, secret-free audit log: peer, kind, state, and stable
    // error codes only. Never log codes, nonces, or session keys.
    std::vector<std::pair<std::string, std::string>> fields = {
        {"peer", c.peerName()},
        {"kind", e.kind},
        {"state", sessionStateName(session->state())}};
    const char* event = "session.message";
    if (e.kind == "hello") {
      event = "session.hello";
    } else if (e.kind == "pairing_challenge" || e.kind == "pairing_result") {
      event = "session.pairing";
      if (!replies.empty() && replies[0].kind == "pairing_result") {
        if (const auto* pr =
                std::get_if<protocol::PairingResult>(&replies[0].payload)) {
          fields.push_back(
              {"accepted", pr->accepted ? "true" : "false"});
          if (!pr->error_code.empty())
            fields.push_back({"error", pr->error_code});
        }
      }
    } else if (e.kind == "app_catalog_request" &&
               session->state() == SessionState::Paired) {
      // RW-H-008: real catalog reply. Stable fields only — never paths.
      event = "session.catalog";
      if (const auto* req =
              std::get_if<protocol::AppCatalogRequest>(&e.payload))
        fields.push_back({"force", req->force_rescan ? "true" : "false"});
      if (!replies.empty() && replies[0].kind == "app_catalog")
        if (const auto* cat =
                std::get_if<protocol::AppCatalog>(&replies[0].payload)) {
          fields.push_back({"entries", std::to_string(cat->entries.size())});
          fields.push_back(
              {"revision", std::to_string(cat->catalog_revision)});
        }
    } else if (e.kind == "launch_app" &&
               session->state() == SessionState::Paired) {
      // RW-H-008: real launch result. app_id only — never the launch
      // target, paths, or OS errors.
      event = "session.launch";
      if (const auto* la = std::get_if<protocol::LaunchApp>(&e.payload))
        fields.push_back({"app_id", la->app_id});
      if (!replies.empty() && replies[0].kind == "launch_result")
        if (const auto* lr =
                std::get_if<protocol::LaunchResult>(&replies[0].payload)) {
          fields.push_back({"state", protocol::launchStateName(lr->state)});
          if (!lr->error_code.empty())
            fields.push_back({"error", lr->error_code});
        }
    } else if (e.kind == "close_app" &&
               session->state() == SessionState::Paired) {
      // FR-12 (H-APPS): typed close result. app_id + the stable error
      // code only — never session ids, PIDs, window handles, or
      // message text (safe_message hygiene).
      event = "session.close_app";
      if (const auto* ca = std::get_if<protocol::CloseApp>(&e.payload))
        fields.push_back({"app_id", ca->app_id});
      if (!replies.empty() && replies[0].kind == "close_app_result")
        if (const auto* r =
                std::get_if<protocol::CloseAppResult>(&replies[0].payload)) {
          fields.push_back({"state", r->ok ? "ok" : "failed"});
          if (!r->ok && !r->error_code.empty())
            fields.push_back({"result", r->error_code});
        }
    } else if (e.kind == "system_power_request" &&
               session->state() == SessionState::Paired) {
      // RW-H-015: typed power result. Stable fields only (action enum
      // name, result state, error code) — never typed text or OS error
      // detail.
      event = "session.power";
      if (const auto* req =
              std::get_if<protocol::SystemPowerRequest>(&e.payload))
        fields.push_back({"action", protocol::powerActionName(req->action)});
      if (!replies.empty() && replies[0].kind == "system_power_result")
        if (const auto* r =
                std::get_if<protocol::SystemPowerResult>(&replies[0].payload)) {
          fields.push_back(
              {"state", protocol::powerResultStateName(r->state)});
          if (!r->error_code.empty())
            fields.push_back({"error", r->error_code});
        }
    } else if (e.kind == "input_event" &&
               session->state() == SessionState::Paired) {
      // RW-H-018 (FR-05 host): paired input routing. Stable fields
      // only: the window UUID (already sent to the client in
      // window_announce) + the route outcome name. Never log event
      // coordinates or key codes (input content is client data).
      event = "session.input";
      if (const auto* ie = std::get_if<protocol::InputEvent>(&e.payload))
        fields.push_back({"window", ie->window_id});
      const auto rr = session->lastInputRoute();
      fields.push_back(
          {"route", rr ? core::inputRouteResultName(*rr) : "none"});
    } else if (e.kind == "window_action" &&
               session->state() == SessionState::Paired) {
      // RW-H-019 (Stage 3A): typed window-action result. Stable fields
      // only: the window UUID (already sent to the client in
      // window_announce — not PII) + the action enum name + the result
      // state + the stable error code. Never log window titles or
      // handle values.
      event = "session.window_action";
      if (const auto* wa =
              std::get_if<protocol::WindowAction>(&e.payload))
        fields.push_back(
            {"action", protocol::windowActionKindName(wa->kind)});
      if (!replies.empty() && replies[0].kind == "window_action_result")
        if (const auto* r =
                std::get_if<protocol::WindowActionResult>(
                    &replies[0].payload)) {
          fields.push_back({"window", r->window_id});
          fields.push_back(
              {"state", protocol::windowActionResultStateName(r->state)});
          if (!r->error_code.empty())
            fields.push_back({"error", r->error_code});
        }
    } else if (e.kind == "resize_request" &&
               session->state() == SessionState::Paired) {
      // RW-H-020 (FR-04 host): paired resize request. Stable fields
      // only: the window UUID (already sent to the client in
      // window_announce — not PII) + the requested/applied size + the
      // outcome. Never log window titles or handle values.
      event = "session.resize";
      if (const auto* rr = std::get_if<protocol::ResizeRequest>(&e.payload)) {
        fields.push_back({"window", rr->window_id});
        fields.push_back({"requested",
                          std::to_string(rr->client_width_px) + "x" +
                              std::to_string(rr->client_height_px)});
      }
      if (!replies.empty() && replies[0].kind == "resize_ack")
        if (const auto* r =
                std::get_if<protocol::ResizeAck>(&replies[0].payload)) {
          fields.push_back(
              {"applied", std::to_string(r->actual_width_px) + "x" +
                              std::to_string(r->actual_height_px)});
          fields.push_back({"ok", r->ok ? "true" : "false"});
          if (!r->error_code.empty())
            fields.push_back({"error", r->error_code});
        }
    } else if (e.kind == "frame_rate_request" &&
               session->state() == SessionState::Paired) {
      // RW-H-021 (FR-06 host): paired frame-rate request. Stable fields
      // only: the window UUID (already sent to the client in
      // window_announce — not PII) + the requested target + the applied
      // state + the stable error code. Never log the measured fps as a
      // secret (it is a rate, not content) but keep it bounded.
      event = "session.frame_rate";
      if (const auto* fr = std::get_if<protocol::FrameRateRequest>(&e.payload)) {
        fields.push_back({"window", fr->window_id});
        fields.push_back({"target", std::to_string(fr->target_fps)});
      }
      if (!replies.empty() && replies[0].kind == "stream_status")
        if (const auto* r =
                std::get_if<protocol::StreamStatus>(&replies[0].payload)) {
          fields.push_back(
              {"state", protocol::streamStateName(r->state)});
          fields.push_back({"measured", std::to_string(r->actual_fps)});
          if (!r->error_code.empty())
            fields.push_back({"error", r->error_code});
        }
    } else if (isGatedControlKind(e.kind) &&
               session->state() != SessionState::Paired) {
      event = "session.gated";  // dropped or not_paired rejection
    }
    log_->write(LogLevel::Info, event, fields);
  }

  std::string err;
  for (auto& r : replies)
    if (!c.sendEnvelope(r, err)) return false;
  return true;
}

void SignalingSessionHandler::onDisconnection(net::Connection& c) {
  std::shared_ptr<SessionAuth> session;
  {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = sessions_.find(&c);
    if (it != sessions_.end()) {
      session = it->second;
      // RW-H-018 (FR-05 host, PROTOCOL §7.6: "On any disconnect the
      // Host resets per-connection key/button state and sequence
      // trackers; pairing state persists"): release every key and
      // mouse button this session is still holding BEFORE it goes
      // away, so no key stays stuck on the remote desktop (the
      // router targets the session's last active window and does
      // NOT steal the user's foreground — see core/input_router.hpp).
      if (services_ && services_->input)
        services_->input->resetSession(session.get());
      sessions_.erase(it);
      // NOTE (PROTOCOL §7.6): the paired session key is NOT released
      // here. "On any disconnect the Host resets per-connection
      // key/button state and sequence trackers; pairing state persists."
      // The media channel is a separate connection (PROTOCOL §9.2) that
      // is still authenticated by the key, so releasing it here would
      // reject valid media handshakes after the signaling link ends.
      // The key is released only when a later pairing epoch supersedes
      // it (onEnvelope).
    }
  }
  if (log_ && session)
    log_->write(LogLevel::Info, "session.disconnect",
                {{"peer", c.peerName()},
                 {"state", sessionStateName(session->state())}});
}

uint64_t SignalingSessionHandler::nowMs() { return steadyMs(); }

}  // namespace remotewindows::app
