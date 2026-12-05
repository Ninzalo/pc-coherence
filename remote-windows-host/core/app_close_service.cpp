
#include "core/app_close_service.hpp"

#include <chrono>
#include <map>

namespace remotewindows::core {

namespace {

// User-safe, machine-stable descriptions (the same content policy as
// app/SessionAuth.cpp and core/window_control.cpp safeMessageFor:
// stable English, never OS error text, never PII, never PIDs, window
// handles, or paths).
const char* safeMessageFor(const std::string& error_code) {
  if (error_code == "not_paired")
    return "Pair with the host before sending this message";
  if (error_code == "not_found")
    return "No running application matches this request";
  if (error_code == "not_running")
    return "The application is not currently running";
  if (error_code == "close_refused")
    return "The application did not close within the expected time";
  if (error_code == "close_failed")
    return "The close request could not be completed";
  return "Operation failed";
}

}  // namespace

AppCloseService::AppCloseService(const LaunchService* launch,
                                 const WindowRegistry* registry,
                                 IWindowControl* control, ProcessProbe* probe,
                                 IProcessWaiter* waiter, Config config)
    : launch_(launch),
      registry_(registry),
      control_(control),
      probe_(probe),
      waiter_(waiter),
      config_(config) {}

protocol::CloseAppResult AppCloseService::handle(
    const protocol::CloseApp& req, bool paired) const {
  protocol::CloseAppResult r;
  r.app_id = req.app_id;
  r.ok = false;

  // PROTOCOL §6: pairing IS the authorization. Unpaired requests are
  // DENIED and NOTHING is executed (no seam call at all).
  if (!paired) {
    r.error_code = "not_paired";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }
  if (!launch_) {
    r.error_code = "not_implemented";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }

  // Launch-registry scope (PROTOCOL §11 hard rule): the Host acts only
  // on apps IT launched and tracks, addressed by app_id. Unknown app_id
  // -> not_found; an optional session id that does not match the
  // tracked session is also not_found (stale-session guard).
  const std::map<std::string, LaunchSession> sessions = launch_->sessions();
  const auto it = sessions.find(req.app_id);
  if (it == sessions.end()) {
    r.error_code = "not_found";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }
  const LaunchSession& sess = it->second;  // bound to the locked copy
  if (req.application_session_id.has_value() &&
      *req.application_session_id != sess.application_session_id) {
    r.error_code = "not_found";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }
  if (sess.closed) {
    r.error_code = "not_running";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }
  // Point-in-time liveness (the same conservative check as
  // LaunchService::sweep): the session may have died since the last
  // heartbeat sweep. An access-restricted / unverifiable process is
  // NEVER reported dead (no false not_running); a session without
  // liveness data (pid 0 + no retained handle) is skipped, exactly as
  // sweep does.
  if (probe_ && !(sess.pid == 0 && sess.process_handle == nullptr)) {
    const bool alive =
        sess.process_handle ? probe_->isHandleAlive(sess.process_handle)
                            : probe_->isAlive(sess.pid);
    if (!alive) {
      r.error_code = "not_running";
      r.safe_message = safeMessageFor(r.error_code);
      return r;
    }
  }

  // Target resolution: the session's MAIN window through the live
  // registry (the anchor window — window_registry finalizes the
  // anchor to role Main; a session member window is the fallback when
  // the anchor's role is not finalized yet). Only a registry-resolved
  // opaque hwnd token is ever passed to the seam — never a wild
  // handle. A live session with NO tracked window (window not
  // detected yet, or already removed from the desktop) cannot be
  // gracefully closed -> close_failed.
  std::optional<WindowRecord> target;
  if (registry_) {
    for (const WindowRecord& rec : registry_->all()) {
      if (rec.app_session_id != sess.application_session_id) continue;
      if (!target.has_value() || rec.role == WindowRole::Main)
        target = rec;
    }
  }
  if (!target.has_value() || !control_) {
    r.error_code = "close_failed";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }

  // GRACEFUL CLOSE (the real path — NOT the window_action MAIN-window
  // stop-streaming policy, which unshares a window without ending the
  // app): post WM_CLOSE to the app's main window through the shared
  // IWindowControl seam (Win32: PostMessageW WM_CLOSE — the
  // application decides how to quit; its own unsaved-data prompt
  // works). The bounded decision wait for the WINDOW lives inside
  // requestClose; the remaining close-wait budget goes to the
  // process-exit wait below (together: at most one close_wait_ms).
  const auto t0 = std::chrono::steady_clock::now();
  const WindowCloseOutcome co =
      control_->requestClose(target->hwnd, config_.close_wait_ms);
  if (co == WindowCloseOutcome::Failed) {
    // The close could not even be requested (invalid token, platform
    // post failed) — nothing was sent to the app.
    r.error_code = "close_failed";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }
  if (co == WindowCloseOutcome::Refused) {
    // The window is still alive after the bounded decision wait: the
    // app kept it (e.g. a modal dialog is up on the PC). The app is
    // still running; the client may retry later or the user answers
    // the dialog on the PC.
    r.error_code = "close_refused";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }

  // The window closed within the wait. ok = the APP ACTUALLY EXITED
  // (PROTOCOL §11): wait for the process, spending only the remaining
  // close-wait budget. An unverified exit is never ok (the
  // conservative "no false CLOSED" rule, mirrored here).
  const uint64_t elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - t0)
          .count();
  const uint32_t remaining_ms =
      elapsed_ms >= config_.close_wait_ms
          ? 0u
          : static_cast<uint32_t>(config_.close_wait_ms - elapsed_ms);
  const ProcessExitWait exit =
      waiter_ ? waiter_->waitExit(sess.pid, sess.process_handle, remaining_ms)
              : ProcessExitWait::StillRunning;
  if (exit == ProcessExitWait::Exited) {
    r.ok = true;
    // ok = true => error_code / safe_message empty (PROTOCOL §11).
    // The existing app_status CLOSED sweep (heartbeat piggyback) is
    // the Client's "app is gone" signal — no new signal is
    // introduced.
    return r;
  }
  r.error_code = "close_refused";
  r.safe_message = safeMessageFor(r.error_code);
  return r;
}

}  // namespace remotewindows::core
