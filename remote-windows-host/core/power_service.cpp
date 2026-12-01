
#include "core/power_service.hpp"

namespace remotewindows::core {

PowerService::PowerService(Config cfg)
    : controller_(std::move(cfg.executor), cfg.privilege) {}

protocol::SystemPowerResult PowerService::handleRequest(
    protocol::PowerAction action, bool paired) {
  PowerRequest req;
  req.paired = paired;
  req.authorized = paired;  // v0.1.0: pairing is the power authorization
  switch (action) {
    case protocol::PowerAction::SLEEP:
      req.action = PowerAction::SLEEP;
      break;
    case protocol::PowerAction::SHUTDOWN:
      req.action = PowerAction::SHUTDOWN;
      break;
    default:
      // UNSPECIFIED (or any future value) -> the controller's enum gate
      // rejects it as "invalid_enum" without any side effect.
      req.action = PowerAction::UNSPECIFIED;
      break;
  }
  std::string error_code, safe_message;
  const PowerOutcome outcome =
      controller_.request(req, error_code, safe_message);
  protocol::SystemPowerResult out;
  out.action = action;
  switch (outcome) {
    case PowerOutcome::ACCEPTED:
      out.state = protocol::PowerResultState::ACCEPTED;
      break;
    case PowerOutcome::DENIED:
      out.state = protocol::PowerResultState::DENIED;
      break;
    default:
      out.state = protocol::PowerResultState::FAILED;
      break;
  }
  out.error_code = error_code;
  out.safe_message = safe_message;
  return out;
}

uint32_t PowerService::requestCount() const {
  return controller_.requestCount();
}

}  // namespace remotewindows::core
