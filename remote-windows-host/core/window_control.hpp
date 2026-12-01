
#ifndef RWH_CORE_WINDOW_CONTROL_HPP
#define RWH_CORE_WINDOW_CONTROL_HPP

// RW-H-019 (H-WINDOWS, plan Stage 3A "source-side dismissal" + FR-02/FR-03
// client-facing window management): portable window-action service.
//
// Turns one protocol WindowAction (window_id + kind) into one typed
// protocol WindowActionResult, executing ONLY an allow-listed set of
// actions against the live window registry:
//
//   ACTIVATE       bring the target window to the foreground
//   MINIMIZE       ShowWindow(target, SW_MINIMIZE)
//   RESTORE        ShowWindow(target, SW_RESTORE)
//   STOP_STREAMING stop ONLY this window's capture session (unshare)
//   REQUEST_CLOSE  safe close — see the SAFE CLOSE SEMANTICS below
//
// Any other action kind is REJECTED (no arbitrary window operations —
// the plan forbids arbitrary remote command execution, and the host must
// never be able to kill an arbitrary process through this surface).
//
// SAFE CLOSE SEMANTICS (hard rule, plan: "Closing the Client
// presentation of a MAIN window must not silently terminate the app";
// Stage 3A: "When the user dismisses a remote auxiliary window on the
// Client, request source-side closure and wait for Host confirmation
// rather than only hiding the local copy"):
//   - REQUEST_CLOSE on an AUXILIARY window (any non-Main role) posts
//     WM_CLOSE to the target HWND. The APPLICATION decides whether to
//     close — if it has unsaved data it shows its own confirm dialog
//     (which the remote user sees in the mirrored stream). The host
//     NEVER calls DestroyWindow and NEVER terminates the process. The
//     source stays visible until the app actually closes it; the
//     registry then emits window_remove (RW-H-017) and the client tears
//     its presentation down.
//   - REQUEST_CLOSE on a MAIN window = stop_streaming (unshare ONLY).
//     A main window is never closed: closing it would end the
//     application, which the plan forbids the host from doing.
//   - A FAILED close (the app refuses / keeps the window within the
//     bounded decision window) reports state=FAILED (error_code
//     "close_refused") and the window stays visible — the client keeps
//     its presentation and reports the failure. The host never
//     force-closes.
//
// TARGET RESOLUTION: the action's durable window_id (UUID) is resolved
// to the live native handle through the WindowRegistry (the same
// opaque-token source the input router uses, RW-H-018). An unknown
// window_id yields a typed "not_found" result — the handler NEVER
// acts on a wild handle.
//
// PORTABLE: no platform headers. The platform window operations are
// injected through IWindowControl (Win32: win32/windows/
// Win32WindowControl; tests: a recording fake) and the per-window
// capture-session stop through ICaptureSessionStopper (production:
// CaptureSessionManager; tests: a recording fake).

#include <cstdint>
#include <optional>
#include <string>

#include "core/protocol_types.hpp"
#include "core/window_registry.hpp"

namespace remotewindows::core {

// Outcome of a platform close attempt (the REQUEST_CLOSE auxiliary
// path). The host only ever POSTS WM_CLOSE — the app owns the decision.
enum class WindowCloseOutcome {
  Closed,    // the app closed the window within the bounded decision
             // window (the registry emits window_remove; the client
             // tears its presentation down)
  Refused,   // the window is still alive after the bounded decision
             // window: the app kept it (e.g. it is showing its own
             // unsaved-data dialog and the remote user has not answered
             // yet, or it ignores close requests). The window STAYS
             // VISIBLE; the authoritative close signal is the registry's
             // window_remove whenever it eventually happens.
  Failed,    // the close could not even be requested (invalid handle,
             // platform post failed) — nothing was sent to the app
};

// The platform window-operation seam. `hwnd_key` is the registry's
// opaque handle token (never a raw handle; the adapter parses it and a
// malformed token must fail BEFORE any platform call — never a wild
// handle). All methods must be thread-safe (one worker thread per
// signaling connection may dispatch concurrently) and must return
// without blocking for unbounded time (requestClose's bounded wait is
// the only sanctioned wait, and it is bounded by its argument).
class IWindowControl {
 public:
  virtual ~IWindowControl() = default;

  // Bring the window to the foreground (SetForegroundWindow). Returns
  // false when the token is malformed or foregrounding failed (the
  // documented foreground-lock limitation — see the Win32 adapter).
  virtual bool activate(const std::string& hwnd_key) = 0;

  // ShowWindow(hwnd, SW_MINIMIZE). Returns false on a malformed token
  // or a failed platform call.
  virtual bool minimize(const std::string& hwnd_key) = 0;

  // ShowWindow(hwnd, SW_RESTORE). Returns false on a malformed token
  // or a failed platform call.
  virtual bool restore(const std::string& hwnd_key) = 0;

  // REQUEST_CLOSE (auxiliary path): post WM_CLOSE to the window (the
  // app decides — its own unsaved-data prompt works) and wait up to
  // `bounded_wait_ms` for the app's decision (window destruction).
  // NEVER DestroyWindow, never terminate the process. See
  // WindowCloseOutcome for the result semantics.
  virtual WindowCloseOutcome requestClose(const std::string& hwnd_key,
                                          uint32_t bounded_wait_ms) = 0;
};

// Outcome of stopping a per-window capture session (the STOP_STREAMING
// action and the MAIN-window REQUEST_CLOSE).
enum class StopSessionOutcome {
  Stopped,        // a session existed and was stopped (the window is no
                  // longer streamed to clients)
  AlreadyStopped, // no session existed (idempotent: the window was
                  // already unshared — same observable outcome)
  Failed,         // the stop failed (platform/resource error)
};

// The per-window capture-session stop seam. Production: the
// CaptureSessionManager (unshareWindow stops ONLY the given window's
// session — FR-04: a dialog closing must not stop the parent stream).
// Tests: a recording fake. Thread-safe.
class ICaptureSessionStopper {
 public:
  virtual ~ICaptureSessionStopper() = default;
  // Stop and release ONLY the session for `window_id`.
  virtual StopSessionOutcome stop(const std::string& window_id) = 0;
};

// The window-action service (the host half of Stage 3A source-side
// dismissal). Stateless and thread-safe: every public method may be
// called from any thread (the per-connection signaling workers).
// `registry`, `control`, and `sessions` must outlive the service.
class WindowActionService {
 public:
  struct Config {
    // Bounded wait for the app's decision after a WM_CLOSE post
    // (REQUEST_CLOSE, auxiliary path). Keeps the signaling worker
    // responsive: an app showing an unsaved-data dialog is not
    // blockable — the bounded wait elapses and the result reports
    // "close_refused" while the window stays visible (the client
    // keeps its presentation; the registry's window_remove is the
    // authoritative close signal whenever the app eventually closes).
    uint32_t close_wait_ms;
    // Default 300ms: fast dialogs tear down in a few dozen ms; a
    // modal unsaved-data prompt must never block the worker. (A
    // default *member* initializer would not be visible from the
    // in-class default argument below — complete-class context.)
    Config() : close_wait_ms(300) {}
  };

  WindowActionService(const WindowRegistry* registry,
                      IWindowControl* control, ICaptureSessionStopper* sessions,
                      Config config = {});

  // Handle one client window_action. `paired` mirrors the caller
  // session's pairing state (PROTOCOL §6: pairing IS the
  // authorization — unpaired requests are DENIED and NOTHING is
  // executed). Returns the typed WindowActionResult to send back
  // (window_id + kind echoed; state OK/DENIED/FAILED + error_code +
  // safe_message). Result semantics:
  //   ok        -> state=OK (error_code empty)
  //   denied    -> state=DENIED, error_code "not_paired" | "not_allowed"
  //   not_found -> state=DENIED, error_code "not_found" (the target is
  //                unknown to the registry — the action is refused,
  //                never executed on a wild handle)
  //   failed    -> state=FAILED, error_code "close_refused" |
  //                "close_failed" | "action_failed" | "stream_stop_failed"
  protocol::WindowActionResult handle(const protocol::WindowAction& action,
                                      bool paired) const;

 private:
  const WindowRegistry* registry_;
  IWindowControl* control_;
  ICaptureSessionStopper* sessions_;
  Config config_;
};

}  // namespace remotewindows::core

#endif  // RWH_CORE_WINDOW_CONTROL_HPP
