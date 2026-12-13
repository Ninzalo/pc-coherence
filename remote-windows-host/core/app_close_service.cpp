
#include "core/app_close_service.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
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
  // works). The bounded window-decision wait lives inside
  // requestClose; the process-exit wait below has its OWN bounded
  // budget (Config::exit_wait_budget_ms — FIX-CLOSEAPP-WAIT).
  const WindowCloseOutcome co =
      control_->requestClose(target->hwnd, config_.close_wait_ms);
  if (co == WindowCloseOutcome::Failed) {
    // The close could not even be requested (invalid token, platform
    // post failed) — nothing was sent to the app.
    r.error_code = "close_failed";
    r.safe_message = safeMessageFor(r.error_code);
    return r;
  }
  // FIX-CLOSEAPP-DECISION-WAIT (2026-12-13): a Refused window
  // decision is NO LONGER terminal — it FALLS THROUGH to the bounded
  // process-exit wait below. The bounded decision wait
  // (requestClose at close_wait_ms=300) only reports whether the
  // WINDOW was destroyed within that slice; a UWP/packaged window
  // routinely survives it (live evidence, gate record a67092f:
  // packaged Calculator closed with WINDOW_REMOVE reason=closed at
  // +3314 ms while the decision path refused at ~345 ms — a false
  // negative). The authoritative "did the app actually exit?" check
  // (PROTOCOL §11: ok = the app exited) is the exit-wait, so a
  // Refused decision consults it: process exits within the exit
  // budget -> ok (the slow-close false negative is gone; a modal
  // dialog answered on the PC within the budget also resolves ok);
  // process genuinely still alive after the full budget ->
  // close_refused (honest). Unified worst case for BOTH decision
  // outcomes: close_wait_ms (300, unchanged — prompt closes stay
  // prompt) + exit_wait_budget_ms (4000) => <= ~4.3 s total.
  // NOTE: the window_action REQUEST_CLOSE path (core/window_control)
  // keeps its own fast-refusal semantics — there the registry's
  // window_remove is the authoritative async close signal, a
  // different contract; this change touches close_app only.
  // (WindowCloseOutcome::Failed above stays terminal: nothing was
  // ever sent to the app.)

  // ok = the APP ACTUALLY EXITED (PROTOCOL §11), so wait for the
  // process — with a BOUNDED POLLING wait (FIX-CLOSEAPP-WAIT,
  // 2026-12-13). The window closed within the decision slice
  // (Closed), or the decision was Refused and the fall-through
  // above gives the exit-wait the authoritative say.
  //
  // UWP/packaged apps take ~2-3 s to exit after WM_CLOSE (live
  // evidence 2026-12-13: packaged Calculator exited at +2.3-2.7 s
  // while the close itself succeeded), so the legacy single fixed
  // wait (the close_wait_ms remainder, ~300 ms) expired before the
  // process exited and reported a false-negative close_refused.
  // Instead: poll the seam in short slices (exit_poll_interval_ms)
  // up to a bounded total budget (exit_wait_budget_ms), returning
  // success at the FIRST observed exit — a typical fast close pays
  // only the real exit latency, never the full budget.
  //
  // Every bound is preserved:
  //   - each seam call is capped at one slice (the seam contract:
  //     "must return without blocking for longer than timeout_ms");
  //   - the loop is bounded by BOTH the wall-clock budget AND the
  //     call count (ceil(budget / interval), at least 1), so a seam
  //     that returns instantly (error path, fake) cannot spin;
  //   - an unobserved exit is NEVER ok (the conservative "no false
  //     CLOSED" rule — a missing waiter still reports close_refused);
  //   - a process genuinely still alive after the full budget still
  //     reports close_refused (honest failure).
  // No force-terminate anywhere: v1 is graceful-only by design (the
  // plan forbids force-closing applications).
  //
  // FIX-CLOSEAPP-PACKAGED-PID (2026-12-13): resolve the pid the
  // bounded exit-wait below waits on. The PACKAGED (UWP) launch class
  // retains NO process handle (Win32Launcher.cpp:267 —
  // "ActivateApplication does not hand one out") and the session pid
  // is the transient broker/bootstrapper, so the exit-wait's
  // OpenProcess(broker) fails and reports StillRunning on every
  // slice — BLIND (live gate record 12899f6: packaged Calculator
  // close_refused @~321ms while the app ACTUALLY exited ~3s later,
  // WINDOW_REMOVE at +2968ms). The REAL app pid IS discoverable from
  // the session's tracked window: the `target` record ABOVE is a
  // value snapshot taken BEFORE requestClose — so the window-owner
  // pid was captured WHILE THE WINDOW STILL EXISTED and survives the
  // window's destruction during the decision slice (fast close) or
  // during the exit-wait (UWP late close) — and WindowRecord.pid is
  // the window-owner pid (Win32: GetWindowThreadProcessId on the
  // announced window; for packaged apps that is the REAL app process,
  // e.g. CalculatorApp.exe, NOT the broker — the FIX-PACKAGED-
  // LINEAGE-ATTRIBUTION shape). Resolution rules (ADDITIVE — the
  // classic path is untouched):
  //   - a retained handle is ALWAYS authoritative (the seam waits on
  //     the handle): the classic launch path keeps its exact
  //     behavior;
  //   - no handle + a known window-owner pid (target->pid != 0):
  //     wait on the window-owner pid — the real app process for the
  //     packaged class; identical to sess.pid for a handle-less
  //     classic launch, whose main window is owned by the launched
  //     process;
  //   - no handle + no known window-owner pid (target->pid == 0):
  //     fall back to sess.pid (existing behavior — no crash, no
  //     hang; an unverified exit still never reports ok).
  // The bounded budget/semantics are UNCHANGED: decision slice +
  // exit_wait_budget_ms consumed in exit_poll_interval_ms slices,
  // first observed exit wins, a genuinely stuck process still
  // refuses within the bounded budget.
  uint32_t wait_pid = sess.pid;
  if (sess.process_handle == nullptr && target->pid != 0) {
    wait_pid = target->pid;
  }

  ProcessExitWait exit = ProcessExitWait::StillRunning;
  if (waiter_) {
    const uint32_t poll_ms = config_.exit_poll_interval_ms;
    const uint32_t budget_ms = config_.exit_wait_budget_ms;
    const auto t_exit = std::chrono::steady_clock::now();
    // Call-count bound: an instantly-returning seam cannot spin.
    const uint64_t max_calls =
        poll_ms == 0
            ? 1u
            : std::max<uint64_t>(
                  1u, (static_cast<uint64_t>(budget_ms) + poll_ms - 1u) /
                          poll_ms);
    for (uint64_t call = 0; call < max_calls; ++call) {
      const uint64_t elapsed_ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - t_exit)
              .count();
      // Wall-clock bound: stop once the total budget is consumed (the
      // real seam blocks up to one slice per call, so this converges
      // to budget_ms of real waiting). The first call always runs,
      // preserving the legacy "check once" semantics for a zero
      // budget (waitExit(0)).
      if (call > 0 && elapsed_ms >= budget_ms) break;
      const uint64_t left_ms =
          elapsed_ms >= budget_ms
              ? 0u
              : static_cast<uint64_t>(budget_ms) - elapsed_ms;
      const uint32_t slice_ms =
          poll_ms == 0
              ? 0u
              : static_cast<uint32_t>(std::min<uint64_t>(poll_ms, left_ms));
      // FIX-CLOSEAPP-PACKAGED-PID: wait_pid is the resolved pid
      // above (window-owner pid when no handle was retained;
      // sess.pid otherwise); the retained handle — when present —
      // stays authoritative inside the seam.
      exit = waiter_->waitExit(wait_pid, sess.process_handle, slice_ms);
      if (exit == ProcessExitWait::Exited)
        break;  // early exit -> return promptly, never drain the budget
      if (slice_ms == 0)
        break;  // a 0-timeout check that saw no exit: no budget to poll
    }
  }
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
