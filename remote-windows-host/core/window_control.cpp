
#include "core/window_control.hpp"

#include <string>

namespace remotewindows::core {

namespace {

// The allow-list (the ONLY window operations the host will perform on
// behalf of a paired client). Everything else — including UNSPECIFIED
// and any future/unknown enum value — is rejected: the plan forbids
// arbitrary window operations through this surface.
bool isAllowListed(protocol::WindowActionKind kind) {
  switch (kind) {
    case protocol::WindowActionKind::ACTIVATE:
    case protocol::WindowActionKind::MINIMIZE:
    case protocol::WindowActionKind::RESTORE:
    case protocol::WindowActionKind::STOP_STREAMING:
    case protocol::WindowActionKind::REQUEST_CLOSE:
      return true;
    default:
      return false;
  }
}

// User-safe, machine-stable descriptions (the same content policy as
// app/SessionAuth.cpp safeMessageFor and core/power_policy.cpp: stable
// English, never OS error text, never PII).
const char* safeMessageFor(const std::string& error_code) {
  if (error_code == "not_paired")
    return "Pair with the host before sending this message";
  if (error_code == "not_found")
    return "The requested window is no longer available";
  if (error_code == "not_allowed")
    return "This window action is not allowed";
  if (error_code == "close_refused")
    return "The application kept the window open";
  if (error_code == "close_failed")
    return "The close request could not be delivered";
  if (error_code == "action_failed")
    return "The window operation failed";
  if (error_code == "stream_stop_failed")
    return "Stopping the window stream failed";
  return "Operation failed";
}

}  // namespace

WindowActionService::WindowActionService(const WindowRegistry* registry,
                                         IWindowControl* control,
                                         ICaptureSessionStopper* sessions,
                                         Config config)
    : registry_(registry),
      control_(control),
      sessions_(sessions),
      config_(config) {}

protocol::WindowActionResult WindowActionService::handle(
    const protocol::WindowAction& action, bool paired) const {
  protocol::WindowActionResult r;
  r.window_id = action.window_id;
  r.kind = action.kind;

  // PROTOCOL §6: pairing IS the authorization. Unpaired requests are
  // DENIED and NOTHING is executed (no seam call at all).
  if (!paired) {
    r.state = protocol::WindowActionResultState::DENIED;
    r.error_code = "not_paired";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }

  // Allow-list gate: reject ANY action not in the allow-list (no
  // arbitrary window operations; UNSPECIFIED and unknown values
  // included).
  if (!isAllowListed(action.kind)) {
    r.state = protocol::WindowActionResultState::DENIED;
    r.error_code = "not_allowed";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }

  // Target resolution: window_id (durable UUID) -> live registry
  // record. Unknown -> typed not_found; the handler never acts on a
  // wild handle.
  const std::optional<WindowRecord> rec =
      registry_ ? registry_->find(action.window_id)
                : std::nullopt;
  if (!rec.has_value()) {
    r.state = protocol::WindowActionResultState::DENIED;
    r.error_code = "not_found";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }

  switch (action.kind) {
    case protocol::WindowActionKind::ACTIVATE: {
      const bool ok = control_ && control_->activate(rec->hwnd);
      if (ok) {
        r.state = protocol::WindowActionResultState::OK;
      } else {
        r.state = protocol::WindowActionResultState::FAILED;
        r.error_code = "action_failed";
        r.safe_message = safeMessageFor(r.error_code);
      }
      return r;
    }
    case protocol::WindowActionKind::MINIMIZE: {
      const bool ok = control_ && control_->minimize(rec->hwnd);
      if (ok) {
        r.state = protocol::WindowActionResultState::OK;
      } else {
        r.state = protocol::WindowActionResultState::FAILED;
        r.error_code = "action_failed";
        r.safe_message = safeMessageFor(r.error_code);
      }
      return r;
    }
    case protocol::WindowActionKind::RESTORE: {
      const bool ok = control_ && control_->restore(rec->hwnd);
      if (ok) {
        r.state = protocol::WindowActionResultState::OK;
      } else {
        r.state = protocol::WindowActionResultState::FAILED;
        r.error_code = "action_failed";
        r.safe_message = safeMessageFor(r.error_code);
      }
      return r;
    }
    case protocol::WindowActionKind::STOP_STREAMING: {
      // Stop ONLY this window's capture session (the client stops
      // being shown this window). Idempotent: an already-stopped
      // session is the same observable outcome (the window is
      // unshared either way).
      const StopSessionOutcome so =
          sessions_ ? sessions_->stop(action.window_id)
                    : StopSessionOutcome::Failed;
      if (so == StopSessionOutcome::Stopped ||
          so == StopSessionOutcome::AlreadyStopped) {
        r.state = protocol::WindowActionResultState::OK;
      } else {
        r.state = protocol::WindowActionResultState::FAILED;
        r.error_code = "stream_stop_failed";
        r.safe_message = safeMessageFor(r.error_code);
      }
      return r;
    }
    case protocol::WindowActionKind::REQUEST_CLOSE: {
      if (rec->role == WindowRole::Main) {
        // MAIN window: request_close = stop_streaming (unshare ONLY).
        // The host NEVER terminates/kill the application: closing the
        // client presentation of a main window must not silently end
        // the app (plan). The window stays on the desktop; only its
        // stream stops, so the client tears down its presentation.
        const StopSessionOutcome so =
            sessions_ ? sessions_->stop(action.window_id)
                      : StopSessionOutcome::Failed;
        if (so == StopSessionOutcome::Stopped ||
            so == StopSessionOutcome::AlreadyStopped) {
          r.state = protocol::WindowActionResultState::OK;
        } else {
          r.state = protocol::WindowActionResultState::FAILED;
          r.error_code = "stream_stop_failed";
          r.safe_message = safeMessageFor(r.error_code);
        }
        return r;
      }
      // AUXILIARY window (any non-Main role): post WM_CLOSE. The APP
      // decides whether to close — if it has unsaved data it shows its
      // own confirm dialog (visible to the remote user in the mirrored
      // stream). The host never DestroyWindows and never kills the
      // process. A refused/kept window STAYS VISIBLE and the result
      // reports FAILED (the client keeps its presentation and reports
      // the failure); the registry's window_remove is the
      // authoritative close signal whenever the app eventually closes.
      const WindowCloseOutcome co =
          control_
              ? control_->requestClose(rec->hwnd, config_.close_wait_ms)
              : WindowCloseOutcome::Failed;
      switch (co) {
        case WindowCloseOutcome::Closed:
          r.state = protocol::WindowActionResultState::OK;
          break;
        case WindowCloseOutcome::Refused:
          r.state = protocol::WindowActionResultState::FAILED;
          r.error_code = "close_refused";
          r.safe_message = safeMessageFor(r.error_code);
          break;
        case WindowCloseOutcome::Failed:
          r.state = protocol::WindowActionResultState::FAILED;
          r.error_code = "close_failed";
          r.safe_message = safeMessageFor(r.error_code);
          break;
      }
      return r;
    }
    default:
      break;  // unreachable: the allow-list gate above
  }

  // Defensive (closed enum + allow-list gate): unreachable.
  r.state = protocol::WindowActionResultState::DENIED;
  r.error_code = "not_allowed";
  r.safe_message = safeMessageFor(r.error_code);
  return r;
}

}  // namespace remotewindows::core
