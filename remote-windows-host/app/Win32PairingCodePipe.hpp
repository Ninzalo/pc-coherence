#ifndef RWH_APP_WIN32PAIRINGCODEPIPE_HPP
#define RWH_APP_WIN32PAIRINGCODEPIPE_HPP

// HI-BOX-PAIRING-CODE-QUERY (H-FOUND): the localhost-only named-pipe
// transport behind the pairing-code query channel.
//
// The running Windows Host serves the CURRENT one-time pairing code on
// a machine-wide named pipe; `rwh-host --get-pairing-code` connects,
// queries, and prints the code to stdout (AppController::
// runGetPairingCode). The portable request/response contract lives in
// app/PairingCodeQuery.hpp and is unit-tested on any host; this
// transport is Win32-only and NOT RUN on macOS by design (the Windows
// runner is its compile gate — see tests/win32_pairing_code_pipe_test).
//
// WHY A NAMED PIPE (task requirement 1): a machine-wide object is
// inherently local — no TCP port, no firewall surface, no 0.0.0.0 bind
// — and the "." prefix puts it in the GLOBAL namespace, so it is
// visible to every session, including session-0 services and
// non-interactive SSH sessions. That cross-session reach is exactly
// why the coordinating agent can query the host over SSH.
//
// SECURITY POSTURE (this is secret material — AGENTS rule 9):
// - The pipe is created with NULL security attributes: the process
//   token's default security descriptor applies (creator owner +
//   SYSTEM + Administrators). Other local standard users are denied;
//   no network principal is granted beyond what SMB authentication +
//   that DACL already require. No listening port is opened anywhere.
// - Only the exact request token is answered (PairingCodeQueryService);
//   garbage gets no answer and NO mint — a stray or probing connect can
//   never read or rotate the code.
// - The provider is SignalingSessionHandler::rotateOrCurrentCode — the
//   SAME path the tray's "Show pairing code..." uses — so the query
//   never weakens the pairing security (300 s TTL, single-use consume,
//   SourceIpPolicy are untouched).
// - The code travels to the querying process's STDOUT ONLY. It is never
//   logged, never written to a file, never persisted. Nothing in this
//   translation unit logs; error strings never contain the code.

#include <functional>
#include <string>
#include <thread>

// Portable protocol header FIRST (include-order rule, app/Win32Env.hpp).
#include "app/PairingCodeQuery.hpp"

#ifdef _WIN32

#include "app/Win32Env.hpp"

namespace remotewindows::app {

// The machine-wide pipe name. The leading "." selects the global
// namespace (all sessions); production uses this fixed name.
inline constexpr const wchar_t kPairingCodePipeName[] =
    L"\\\\.\\pipe\\rwh-pairing-code";

// Server half — runs inside the GUI host (AppController::runGui) for
// the host's whole lifetime. One worker thread; one persistent pipe
// instance reset between clients with DisconnectNamedPipe, so the pipe
// NAME never disappears mid-life (a concurrent query can never see
// ERROR_FILE_NOT_FOUND while the host runs).
//
// Threading contract: start()/stop() are called from the host thread
// only (runGui); the worker thread is joined by stop() (and by the
// destructor, which calls stop()). stop() is bounded: the worker's
// blocking waits are all stop-interruptible or time-capped.
class Win32PairingCodePipeServer final {
 public:
  // `code_provider` returns the current one-time code, minting a fresh
  // epoch when none is active (production: handler.rotateOrCurrentCode).
  // The value is a SECRET: it is written to the pipe response only.
  explicit Win32PairingCodePipeServer(
      std::function<std::string()> code_provider,
      std::wstring pipe_name = kPairingCodePipeName);
  ~Win32PairingCodePipeServer();

  // Non-copyable: owns a thread + kernel handles.
  Win32PairingCodePipeServer(const Win32PairingCodePipeServer&) = delete;
  Win32PairingCodePipeServer& operator=(const Win32PairingCodePipeServer&) =
      delete;

  // Creates the pipe instance + starts the accept worker. Returns false
  // (with a secret-free reason in `err`) when the pipe cannot be
  // created — e.g. a second host instance already owns the name
  // (FILE_FLAG_FIRST_PIPE_INSTANCE). The caller logs the failure and
  // keeps serving (degraded, like the tray icon).
  bool start(std::string& err);

  // Signals the worker to stop, joins it, and closes the handles.
  // Idempotent; safe from the destructor.
  void stop();

 private:
  void run();
  // Serves ONE connection: reads one request, answers, drops. A garbage
  // or oversized request gets NO answer and the connection is dropped
  // immediately (no mint, no code on a stray connect).
  void serveConnection(HANDLE pipe);

  PairingCodeQueryService service_;
  std::wstring pipe_name_;
  std::thread worker_;
  HANDLE pipe_ = INVALID_HANDLE_VALUE;
  HANDLE stop_event_ = nullptr;
};

// Client half — runs in the `rwh-host --get-pairing-code` process.
// Connects to the pipe (waiting briefly for a free instance when one is
// mid-query), sends the request, reads the answer with a BOUNDED wait
// (the CLI can never hang), and validates the wire format. On success
// `code_out` holds the 6-digit code and NOTHING else; on failure
// `err_out` holds a secret-free reason and `code_out` stays empty (a
// failed query never learned a code; the error never contains one).
// The caller prints the code to stdout ONLY — never log it, never write
// it to a file (AGENTS rule 9).
bool QueryPairingCodeViaPipe(std::string& code_out, std::string& err_out,
                             const std::wstring& pipe_name =
                                 kPairingCodePipeName);

}  // namespace remotewindows::app

#endif  // _WIN32
#endif  // RWH_APP_WIN32PAIRINGCODEPIPE_HPP