
#ifndef RWH_CORE_APP_CLOSE_SERVICE_HPP
#define RWH_CORE_APP_CLOSE_SERVICE_HPP

// FR-12 (H-APPS, plan "graceful close of a launched app", PROTOCOL.md
// §11, schema 0.2.0): the portable close_app service.
//
// Turns one protocol CloseApp (app_id + optional
// application_session_id) into one typed protocol CloseAppResult,
// acting ONLY on the Host's own launch registry (LaunchService): the
// Client can never address a path, process name, PID, window handle,
// or command (PROTOCOL §4/§10). GRACEFUL-ONLY in v1 — the service
// posts a normal close (WM_CLOSE) to the session's main window
// through the existing IWindowControl seam and waits for the PROCESS
// to exit; the application decides how to quit (unsaved-data dialogs
// stay on the PC for the user). There is NO force-terminate in v1
// (a `force` flag or a separate kind is a FUTURE extension,
// deliberately not shipped: it would bypass the unsaved-data
// protection).
//
// Result semantics (PROTOCOL §11; ok = true => error_code empty):
//   not_found     - no launch session for that app_id (unknown to the
//                   Host registry), or the optional session id does
//                   not match the tracked session
//   not_running   - the tracked session exists but is already closed
//                   (the sweep's closed flag, or a probe liveness
//                   check — the same conservative semantics as
//                   LaunchService::sweep)
//   close_refused - the app did not exit within the Host's bounded
//                   exit-wait budget (Config::exit_wait_budget_ms;
//                   e.g. a modal dialog is up on the PC and was not
//                   answered, or the process survived the full
//                   budget); the app is still running. FIX-CLOSEAPP-
//                   DECISION-WAIT: a Refused WINDOW decision is no
//                   longer terminal — it falls through to the
//                   exit-wait (the authoritative "did the app
//                   actually exit?" check), so a slow-closing window
//                   whose process exits within the budget reports ok.
//                   FIX-P6-RESUME-ON-REFUSAL (2026-12-17): for the
//                   PACKAGED (no-retained-handle) class, a first
//                   attempt ending WITHOUT an observed exit is
//                   followed by ONE bounded resume-then-close second
//                   attempt (one registry-resolved-window activate +
//                   a bounded settle + a re-post + the SAME bounded
//                   exit-wait); close_refused is returned only if the
//                   app STILL has not exited after both bounded
//                   attempts. Healthy closes never see the resume
//                   step; handle-retained classic launches are
//                   unchanged.
//   close_failed  - internal failure while performing the close (no
//                   live window to close, WM_CLOSE post failed)
//
// After a successful close the Host's existing app_status sweep
// (heartbeat piggyback, RW-H-008) reports state = closed for that
// session — that existing signal is how the Client learns the app is
// gone. No new signal is introduced.
//
// PORTABLE: no platform headers. The platform operations are injected
// (Win32: win32/windows/Win32WindowControl + win32/catalog/
// Win32ProcessWaiter; tests: recording fakes):
//   - IWindowControl::requestClose posts the REAL WM_CLOSE — the
//     same safe-close path window_action's REQUEST_CLOSE uses for
//     auxiliary windows (PostMessage WM_CLOSE + bounded decision
//     wait; NEVER DestroyWindow, never terminate). The window_action
//     MAIN-window stop-streaming policy is a different, unchanged
//     behavior of WindowActionService and is NOT used here:
//     close_app ALWAYS asks the application to quit.
//     FIX-P6-RESUME-ON-REFUSAL (2026-12-17): the resume-on-refusal
//     second attempt for the degraded PACKAGED class also uses this
//     seam — IWindowControl::activate (ONE bounded attempt on the
//     registry-resolved session window; the result is ADVISORY: the
//     documented foreground-lock limitation must not abort the
//     bounded second attempt). Full design + the recorded foreground
//     product decision + the mechanism-A follow-up seam + the
//     reliability caveat: the FIX-P6 block in core/app_close_service.cpp.
//   - IProcessWaiter performs the bounded process-exit wait (the
//     "did the app actually exit?" decision behind ok = true).
//     FIX-CLOSEAPP-WAIT (2026-12-13): AppCloseService consumes this
//     seam in a BOUNDED POLLING LOOP — repeated slice waits (each
//     still capped at its timeout_ms, per the seam contract) up to
//     Config::exit_wait_budget_ms — returning success at the first
//     observed exit, because UWP/packaged apps take ~2-3 s to exit
//     after WM_CLOSE and the legacy single ~300 ms wait reported a
//     false-negative close_refused.
//     FIX-CLOSEAPP-DECISION-WAIT (2026-12-13): this exit-wait is now
//     ALSO the authority after a Refused window decision — the
//     decision path no longer early-returns close_refused, so the
//     exit-wait is reachable for slow-closing (UWP-class) windows.
//     FIX-CLOSEAPP-PACKAGED-PID (2026-12-13): for the PACKAGED (UWP)
//     launch class — which retains NO process handle and whose session
//     pid is the transient broker — AppCloseService addresses the
//     exit-wait at the window-owner pid of the session's tracked
//     window (Win32: GetWindowThreadProcessId on the announced
//     window; the pid is captured from the pre-requestClose registry
//     snapshot, so it survives the window's destruction). A retained
//     handle stays authoritative (the classic path is unchanged), and
//     the bounded budget/semantics are unchanged.
//   - ProcessProbe is the point-in-time liveness check before the
//     close (an access-restricted / unverifiable process is NEVER
//     reported dead — no false not_running).

#include <cstdint>
#include <optional>
#include <string>

#include "core/catalog_service.hpp"
#include "core/protocol_types.hpp"
#include "core/window_control.hpp"
#include "core/window_registry.hpp"

namespace remotewindows::core {

// Outcome of the bounded process-exit wait (the close_app "did the
// app actually exit?" decision).
enum class ProcessExitWait {
  Exited,       // the process exited within the bounded wait
  StillRunning, // still running after the wait, OR the exit could not
                // be verified (conservative default — mirrors the
                // ProcessProbe "never a false CLOSED" rule: an
                // unverified exit must never report ok)
};

// The process-exit wait seam (FR-12). The retained platform handle
// from the launch (LaunchOutcome::process_handle; Win32: the
// ShellExecuteExW HANDLE) is preferred — it keeps the process object
// queryable after termination (a natural exit is observed reliably;
// by pid alone a reaped process is unopenable and a reused pid can
// look dead). The pid is the fallback when no handle was retained.
// Implementations must be thread-safe (one signaling worker per
// connection may dispatch concurrently) and must return without
// blocking for longer than `timeout_ms`.
class IProcessWaiter {
 public:
  virtual ~IProcessWaiter() = default;
  // Wait up to `timeout_ms` for the process to exit.
  // `timeout_ms == 0` checks once. pid == 0 && process_handle ==
  // nullptr (nothing to wait on), or any platform error, reports
  // StillRunning (the exit was NOT observed — never a false "exited").
  virtual ProcessExitWait waitExit(uint32_t pid, void* process_handle,
                                   uint32_t timeout_ms) = 0;
};

// The close_app service (host half of FR-12). Stateless and thread-
// safe: every public method may be called from any thread (the
// per-connection signaling workers). `launch`, `registry`, `control`,
// `probe`, and `waiter` must outlive the service. `launch` is
// required (null = the request answers not_implemented); `registry`,
// `control`, `probe`, and `waiter` may be null (degraded: the
// affected decision is conservative — a missing registry/control
// cannot close anything -> close_failed; a missing probe/waiter never
// reports a dead or an exited process).
class AppCloseService {
 public:
  struct Config {
    // Bounded wait for the app's WINDOW to close after the WM_CLOSE
    // post — passed to IWindowControl::requestClose as the
    // window-decision wait. Default 300ms: fast apps close their
    // window within tens of ms; a modal unsaved-data prompt must
    // never block the worker. FIX-CLOSEAPP-DECISION-WAIT: a Refused
    // outcome at the end of this slice is no longer terminal — the
    // service falls through to the bounded exit-wait (the
    // authoritative exit check), so this slice stays a prompt fast
    // path and the slow-close budget lives in exit_wait_budget_ms,
    // not here. (A default *member* initializer would not be visible
    // from the in-class default argument below — complete-class
    // context.)
    uint32_t close_wait_ms;
    // FIX-CLOSEAPP-WAIT (2026-12-13): total BOUNDED budget for the
    // process-exit wait, consumed in short slices of
    // exit_poll_interval_ms. The legacy design spent only the
    // close_wait_ms REMAINDER on the exit wait (a single ~300ms
    // call), which produced false-negative close_refused for
    // UWP/packaged apps that take ~2-3 s to exit after WM_CLOSE
    // (live evidence: packaged Calculator exit observed at
    // +2.3-2.7 s while the close itself succeeded). Default 4000ms:
    // covers the observed UWP exit latency with >= ~1.2 s margin
    // while keeping the worst-case honest-failure block bounded
    // (~4.3 s including the window decision). Success is returned as
    // soon as the process is observed exited — a typical fast close
    // pays only the real exit latency, never the full budget. A
    // process genuinely still alive after the full budget still
    // reports close_refused (honest failure).
    uint32_t exit_wait_budget_ms;
    // Per-call slice of the exit-wait budget: every IProcessWaiter::
    // waitExit call is bounded by this (the seam's contract — return
    // within timeout_ms — is preserved per call). The real seam
    // (WaitForSingleObjectEx) returns the moment the process exits,
    // so the slice bounds each blocking call without adding exit-
    // detection latency. Default 200ms -> <= 20 slices per budget.
    // 0 degenerates to a single waitExit(0) check (the legacy
    // "check once" semantics).
    uint32_t exit_poll_interval_ms;
    Config()
        : close_wait_ms(300),
          exit_wait_budget_ms(4000),
          exit_poll_interval_ms(200) {}
  };

  AppCloseService(const LaunchService* launch,
                  const WindowRegistry* registry, IWindowControl* control,
                  ProcessProbe* probe, IProcessWaiter* waiter,
                  Config config = {});

  // Handle one client close_app. `paired` mirrors the caller session's
  // pairing state (PROTOCOL §6: pairing IS the authorization —
  // unpaired requests are DENIED and NOTHING is executed, no seam
  // call at all). Returns the typed CloseAppResult to send back
  // (app_id echoed; the request_id echo happens on the
  // close_app_result envelope by the caller).
  protocol::CloseAppResult handle(const protocol::CloseApp& req,
                                  bool paired) const;

 private:
  // FIX-P6-RESUME-ON-REFUSAL: resolve the session's target window
  // through the LIVE registry (the same rules as the initial
  // resolution in handle(): MAIN-role preference, session-member
  // fallback). Used by the resume-on-refusal step so the activate /
  // re-post only ever target a window the registry STILL tracks —
  // never the pre-attempt snapshot token (a destroyed window's HWND
  // value can be recycled by Windows for an unrelated window;
  // posting to it would be a blind post — plan Forbidden).
  std::optional<WindowRecord> resolveSessionWindow(
      const LaunchSession& session) const;
  // FIX-P6-RESUME-ON-REFUSAL: the bounded exit-wait polling loop
  // (the FIX-CLOSEAPP-WAIT / FIX-CLOSEAPP-PACKAGED-PID shape),
  // extracted so the resume second attempt runs the IDENTICAL
  // bounded loop — same call-count cap, same slice cap, same budget
  // (the budgets are UN-INFLATED: close_wait_ms / exit_wait_budget_ms
  // / exit_poll_interval_ms unchanged; the P6 probe's budget finding
  // forbids inflation). Returns StillRunning when no waiter is wired
  // (an unverified exit is never ok).
  ProcessExitWait boundedExitWait(uint32_t wait_pid,
                                  void* process_handle) const;

  const LaunchService* launch_;
  const WindowRegistry* registry_;
  IWindowControl* control_;
  ProcessProbe* probe_;
  IProcessWaiter* waiter_;
  Config config_;
};

}  // namespace remotewindows::core

#endif  // RWH_CORE_APP_CLOSE_SERVICE_HPP
