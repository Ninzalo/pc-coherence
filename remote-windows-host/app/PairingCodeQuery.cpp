#include "app/PairingCodeQuery.hpp"

namespace remotewindows::app {
namespace {

bool isSixDigits(const std::string& s) {
  return s.size() == 6 &&
         s.find_first_not_of("0123456789") == std::string::npos;
}

}  // namespace

PairingCodeQueryService::PairingCodeQueryService(
    std::function<std::string()> code_provider)
    : code_provider_(std::move(code_provider)) {}

std::string PairingCodeQueryService::handleRequest(
    const std::string& request) const {
  // Exact match only: garbage gets NO answer (and NO mint — the provider
  // is not called), so a stray or probing connect can never read or
  // rotate the code.
  if (request != kPairingCodeRequest) return {};
  const std::string code = code_provider_ ? code_provider_() : std::string();
  // Defensive: "the code and nothing else." rotateOrCurrentCode always
  // yields 6 digits; the only path to something else is a concurrent
  // consume between the mint check and the read (a benign race the tray
  // path shares) — an empty/short/non-digit value then becomes "no
  // answer" instead of putting a non-code on the wire. The next query
  // mints a fresh epoch.
  if (!isSixDigits(code)) return {};
  return code + "\n";
}

bool PairingCodeQueryService::isValidResponse(const std::string& response) {
  if (response.size() != 7 || response[6] != '\n') return false;
  return isSixDigits(response.substr(0, 6));
}

}  // namespace remotewindows::app