#ifndef RWH_APP_PAIRINGCODEQUERY_HPP
#define RWH_APP_PAIRINGCODEQUERY_HPP

// HI-BOX-PAIRING-CODE-QUERY (H-FOUND): the portable request/response
// logic behind the localhost-only pairing-code channel.
//
// The running Windows Host exposes the CURRENT one-time pairing code to
// local callers over a machine-wide named pipe (WIN32 transport:
// app/Win32PairingCodePipe.hpp), and `rwh-host --get-pairing-code`
// queries it and prints the code to stdout. This header holds the
// protocol half so the logic is unit-testable on any host (the pipe
// itself is Win32-only and NOT RUN on macOS by design).
//
// SECRET POLICY (AGENTS rule 9 / Logger content policy): the one-time
// code is secret material. It travels over the pipe to the querying
// process's STDOUT ONLY — it is never logged, never written to a file,
// never persisted. Nothing in this translation unit logs; the code
// provider's return value must reach no sink other than the channel
// response.

#include <cstddef>
#include <functional>
#include <string>

namespace remotewindows::app {

// The single request the channel accepts — exact match, one line.
inline constexpr const char kPairingCodeRequest[] = "GET_PAIRING_CODE\n";

// Bound on the request bytes the server reads per connection (the
// request itself is 17; the bound keeps a garbage client from making
// the server buffer unbounded).
inline constexpr std::size_t kPairingCodeMaxRequestBytes = 64;

class PairingCodeQueryService final {
 public:
  // `code_provider` returns the host's current one-time code, minting a
  // fresh epoch when none is active. Production wires
  // SignalingSessionHandler::rotateOrCurrentCode — the SAME path the
  // tray's "Show pairing code..." uses (SessionAuth.cpp), so a query
  // never weakens the pairing security (300 s TTL, single-use consume,
  // SourceIpPolicy): it only ever reads or (re)mints via the existing,
  // mutex-guarded PairingHost API. The returned value is a SECRET:
  // never log it.
  explicit PairingCodeQueryService(std::function<std::string()> code_provider);

  // One request in, the response out. A request that is not exactly
  // kPairingCodeRequest yields an EMPTY response (the channel closes
  // without answering — no mint, no code, on garbage: a stray connect
  // can never rotate or read the code). A valid request yields
  // "<6 digits>\n" — or empty if the provider misbehaved (defensive:
  // "the code and nothing else"; a non-code never goes on the wire).
  std::string handleRequest(const std::string& request) const;

  // True iff `response` is exactly 6 ASCII digits + '\n' (the wire
  // format). The client validates before printing; tests cover both
  // sides of the contract.
  static bool isValidResponse(const std::string& response);

 private:
  std::function<std::string()> code_provider_;
};

}  // namespace remotewindows::app

#endif  // RWH_APP_PAIRINGCODEQUERY_HPP