#include "app/Win32PairingCodePipe.hpp"

#ifdef _WIN32

namespace remotewindows::app {
namespace {

// Every wait on this channel is BOUNDED or stop-interruptible: a query
// must never hang the host's worker thread, stop() must always be able
// to join, and the CLI can never hang (task requirement 3).
constexpr DWORD kPipeReadTimeoutMs = 5000;   // server: silent-client bound
constexpr DWORD kPipeWriteTimeoutMs = 2000;  // server: answer-write bound
constexpr DWORD kPipeDrainTimeoutMs = 1000;  // server: await client read+close
constexpr DWORD kClientBusyWaitMs = 2000;    // client: instance mid-query
constexpr DWORD kClientWriteTimeoutMs = 2000;
constexpr DWORD kClientReadTimeoutMs = 3000;

// Bounded, stop-interruptible overlapped read. Returns the byte count;
// 0 on timeout, client close, outright error, or stop — in every such
// case the request is simply NOT answered (nothing secret is revealed:
// no code has been produced yet, or the answer never reached a reader).
// `stop_event` may be null (client side: no stop source).
DWORD readBounded(HANDLE pipe, HANDLE stop_event, void* buf, DWORD cap,
                  DWORD timeout_ms) {
  OVERLAPPED ov = {};
  ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (ov.hEvent == nullptr) return 0;
  DWORD transferred = 0;
  if (ReadFile(pipe, buf, cap, &transferred, &ov)) {  // completed at once
    CloseHandle(ov.hEvent);
    return transferred;
  }
  if (GetLastError() != ERROR_IO_PENDING) {  // failed outright
    CloseHandle(ov.hEvent);
    return 0;
  }
  HANDLE waits[2];
  DWORD nwaits = 1;
  waits[0] = ov.hEvent;
  if (stop_event != nullptr) {
    waits[1] = stop_event;
    nwaits = 2;
  }
  if (WaitForMultipleObjects(nwaits, waits, FALSE, timeout_ms) !=
      WAIT_OBJECT_0) {  // timeout or stop
    CancelIoEx(pipe, &ov);
    GetOverlappedResult(pipe, &ov, &transferred, TRUE);  // reap
    CloseHandle(ov.hEvent);
    return 0;
  }
  if (!GetOverlappedResult(pipe, &ov, &transferred, FALSE)) {
    CloseHandle(ov.hEvent);
    return 0;
  }
  CloseHandle(ov.hEvent);
  return transferred;
}

// Bounded, stop-interruptible overlapped write. True when the full
// payload is in the pipe buffer. `data` is SECRET material on this
// channel: it is written to the pipe and nothing else — no log, no
// error path may carry it (the return is a bool, never the payload).
bool writeBounded(HANDLE pipe, HANDLE stop_event, const std::string& data,
                  DWORD timeout_ms) {
  OVERLAPPED ov = {};
  ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (ov.hEvent == nullptr) return false;
  DWORD transferred = 0;
  if (WriteFile(pipe, data.data(), static_cast<DWORD>(data.size()), &transferred,
                &ov)) {  // completed at once
    CloseHandle(ov.hEvent);
    return true;
  }
  if (GetLastError() != ERROR_IO_PENDING) {
    CloseHandle(ov.hEvent);
    return false;
  }
  HANDLE waits[2];
  DWORD nwaits = 1;
  waits[0] = ov.hEvent;
  if (stop_event != nullptr) {
    waits[1] = stop_event;
    nwaits = 2;
  }
  if (WaitForMultipleObjects(nwaits, waits, FALSE, timeout_ms) !=
      WAIT_OBJECT_0) {
    CancelIoEx(pipe, &ov);
    GetOverlappedResult(pipe, &ov, &transferred, TRUE);
    CloseHandle(ov.hEvent);
    return false;
  }
  if (!GetOverlappedResult(pipe, &ov, &transferred, FALSE) ||
      transferred != data.size()) {
    CloseHandle(ov.hEvent);
    return false;
  }
  CloseHandle(ov.hEvent);
  return true;
}

}  // namespace

Win32PairingCodePipeServer::Win32PairingCodePipeServer(
    std::function<std::string()> code_provider, std::wstring pipe_name)
    : service_(std::move(code_provider)), pipe_name_(std::move(pipe_name)) {}

Win32PairingCodePipeServer::~Win32PairingCodePipeServer() { stop(); }

bool Win32PairingCodePipeServer::start(std::string& err) {
  if (worker_.joinable()) return true;  // already running
  // FILE_FLAG_FIRST_PIPE_INSTANCE: fail cleanly (with a secret-free
  // reason) when the name is already owned — a second host instance or
  // a local squatter — instead of creating a shadow instance. NULL
  // security attributes: the process token's default security
  // descriptor (creator owner + SYSTEM + Administrators) — local and
  // same-user/elevated only; no other local standard user is granted
  // access. No TCP port is opened anywhere.
  pipe_ = CreateNamedPipeW(
      pipe_name_.c_str(),
      PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
      PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
      1 /* one instance; queries are serial and instant */, 256 /* out */,
      256 /* in */, 5000 /* default time-out (belt-and-braces; every
                           operation here is overlapped + explicitly
                           bounded) */,
      nullptr);
  if (pipe_ == INVALID_HANDLE_VALUE) {
    err = "CreateNamedPipeW failed (Win32 error " +
          std::to_string(GetLastError()) + ")";
    return false;
  }
  stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (stop_event_ == nullptr) {
    err = "CreateEventW failed (Win32 error " +
          std::to_string(GetLastError()) + ")";
    CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
    return false;
  }
  worker_ = std::thread([this] { run(); });
  return true;
}

void Win32PairingCodePipeServer::stop() {
  if (stop_event_ != nullptr) SetEvent(stop_event_);
  if (worker_.joinable()) worker_.join();
  if (stop_event_ != nullptr) {
    CloseHandle(stop_event_);
    stop_event_ = nullptr;
  }
  if (pipe_ != INVALID_HANDLE_VALUE) {
    CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
  }
}

void Win32PairingCodePipeServer::run() {
  // One persistent instance for the server's lifetime; DisconnectNamedPipe
  // resets it between clients so the pipe NAME never disappears mid-life
  // (a concurrent query can never see ERROR_FILE_NOT_FOUND while the host
  // runs). Every wait below is interruptible by stop_event_.
  while (true) {
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ov.hEvent == nullptr) break;
    const BOOL ok = ConnectNamedPipe(pipe_, &ov);
    const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    // Defensive connect pattern (MS "Named Pipe Server Using Overlapped
    // I/O"): success is ok==TRUE, or ERROR_PIPE_CONNECTED (a client
    // connected before the call), or ERROR_IO_PENDING (wait). Anything
    // else is fatal for this server — the host keeps serving without it.
    const bool connected = ok || err == ERROR_PIPE_CONNECTED;
    if (!connected && err != ERROR_IO_PENDING) {
      CloseHandle(ov.hEvent);
      break;
    }
    if (!connected) {  // ERROR_IO_PENDING: wait for connect or stop
      HANDLE waits[2] = {ov.hEvent, stop_event_};
      if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) ==
          WAIT_OBJECT_0 + 1) {  // stop() won
        CancelIoEx(pipe_, &ov);
        DWORD transferred = 0;
        GetOverlappedResult(pipe_, &ov, &transferred, TRUE);  // reap
        CloseHandle(ov.hEvent);
        break;
      }
      DWORD transferred = 0;
      if (!GetOverlappedResult(pipe_, &ov, &transferred, FALSE)) {
        CloseHandle(ov.hEvent);
        break;  // the connect failed outright
      }
    }
    CloseHandle(ov.hEvent);
    serveConnection(pipe_);
    DisconnectNamedPipe(pipe_);  // reset for the next client; name persists
    if (WaitForSingleObject(stop_event_, 0) == WAIT_OBJECT_0) break;
  }
}

void Win32PairingCodePipeServer::serveConnection(HANDLE pipe) {
  // One query per connection: read exactly one request, answer, drop.
  // Garbage or an oversized message gets NO answer and the connection is
  // dropped immediately — no mint, no code on a stray connect
  // (PairingCodeQueryService::handleRequest). All waits are
  // stop-interruptible and bounded.
  char buf[kPairingCodeMaxRequestBytes] = {0};
  const DWORD got =
      readBounded(pipe, stop_event_, buf, static_cast<DWORD>(sizeof(buf)),
                  kPipeReadTimeoutMs);
  if (got == 0) return;
  const std::string response =
      service_.handleRequest(std::string(buf, static_cast<size_t>(got)));
  if (response.empty()) return;  // garbage: drop without answering
  if (!writeBounded(pipe, stop_event_, response, kPipeWriteTimeoutMs)) return;
  // Delivery guarantee before the instance resets: one more bounded read
  // that simply waits for the client to read the answer and close (0
  // bytes = closed) or the bound to hit. The CLI client reads and closes,
  // so this completes in milliseconds; a client that never reads is
  // dropped after the bound. Without this, a server-side disconnect could
  // race an unread message-mode answer.
  char sink[kPairingCodeMaxRequestBytes] = {0};
  readBounded(pipe, stop_event_, sink, static_cast<DWORD>(sizeof(sink)),
              kPipeDrainTimeoutMs);
}

bool QueryPairingCodeViaPipe(std::string& code_out, std::string& err_out,
                             const std::wstring& pipe_name) {
  code_out.clear();
  err_out.clear();
  HANDLE pipe = CreateFileW(
      pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0 /* no sharing */,
      nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
  if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY) {
    // The single instance is mid-query (milliseconds); wait briefly and
    // retry once so a concurrent query never spuriously fails.
    if (WaitNamedPipeW(pipe_name.c_str(), kClientBusyWaitMs)) {
      pipe = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                         nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    }
  }
  if (pipe == INVALID_HANDLE_VALUE) {
    const DWORD e = GetLastError();
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
      err_out = "the Windows Host is not running (pairing-code pipe not found)";
    else if (e == ERROR_PIPE_BUSY)
      err_out = "the pairing-code pipe is busy";
    else
      err_out = "cannot open the pairing-code pipe (Win32 error " +
                std::to_string(e) + ")";
    return false;  // code_out stays empty: a failed query learned nothing
  }

  bool answered = false;
  std::string response;
  do {  // one scoped block so every exit path closes the handle once
    // Send the request (bounded).
    const DWORD req_len =
        static_cast<DWORD>(sizeof(kPairingCodeRequest) - 1 /* NUL */);
    OVERLAPPED wov = {};
    wov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (wov.hEvent == nullptr) break;
    DWORD sent = 0;
    if (WriteFile(pipe, kPairingCodeRequest, req_len, &sent, &wov)) {
      // completed at once
    } else if (GetLastError() == ERROR_IO_PENDING &&
               WaitForSingleObject(wov.hEvent, kClientWriteTimeoutMs) ==
                   WAIT_OBJECT_0 &&
               GetOverlappedResult(pipe, &wov, &sent, FALSE) &&
               sent == req_len) {
      // written
    } else {
      CancelIoEx(pipe, &wov);
      DWORD ignored = 0;
      GetOverlappedResult(pipe, &wov, &ignored, TRUE);
      CloseHandle(wov.hEvent);
      break;
    }
    CloseHandle(wov.hEvent);

    // Read the answer (bounded — the CLI can never hang).
    char buf[64] = {0};
    const DWORD got =
        readBounded(pipe, nullptr, buf, static_cast<DWORD>(sizeof(buf)),
                    kClientReadTimeoutMs);
    if (got == 0) break;  // timeout / host gone: no answer
    response.assign(buf, static_cast<size_t>(got));
    answered = true;
  } while (false);

  CloseHandle(pipe);
  if (!answered) {
    err_out = "the Windows Host did not answer the pairing-code query";
    return false;
  }
  // Validate before printing: an unvalidated value never reaches stdout.
  if (!PairingCodeQueryService::isValidResponse(response)) {
    err_out = "the Windows Host returned an unexpected response";
    return false;
  }
  code_out = response.substr(0, 6);
  return true;
}

}  // namespace remotewindows::app

#endif  // _WIN32