
// RW-H-015 (H-POWER, FR-08): the SYSTEM_POWER_REQUEST adapter, with a
// MOCKED power action — no test in this file (or any portable test) can
// reach a real SetSuspendState / InitiateSystemShutdownExW. The contract
// tests:
//   - accepted:         sufficient privilege (mock) -> PowerAction
//                        invoked once -> SYSTEM_POWER_RESULT accepted
//   - privilege-denial: insufficient SE_SHUTDOWN_NAME (mock) -> typed
//                        denied result, no escalation, PowerAction NOT
//                        invoked
//   - no-auto-retry:    a failed request is NOT retried (exactly one
//                        PowerAction attempt)
//   - only-enum:        a non-SLEEP/SHUTDOWN value is rejected with a
//                        typed error, PowerAction NOT invoked

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/power_privilege.hpp"
#include "core/power_service.hpp"
#include "core/protocol_types.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;

namespace {

// Recording mock of the OS power layer (the core::PowerExecutor seam).
// It records every invocation; nothing here can act on a machine.
struct MockPowerAction {
  int calls = 0;
  std::vector<core::PowerAction> actions;
  bool succeed = true;
  std::string failure_code = "api_failed";
  core::PowerExecutor executor() {
    MockPowerAction* self = this;
    core::PowerExecutor ex;
    ex.execute = [self](core::PowerAction a, std::string& e) {
      ++self->calls;
      self->actions.push_back(a);
      if (!self->succeed) {
        e = self->failure_code;
        return false;
      }
      return true;
    };
    return ex;
  }
};

// Mock of the SE_SHUTDOWN_NAME gate. `grant` models the token holding
// (true) or not holding (false) the privilege. The mock — like the real
// implementation — has NO escalation path: it reports and never prompts
// (no UAC, no runas).
struct MockPrivilegeChecker : public core::PrivilegeChecker {
  bool grant = true;
  int checks = 0;
  bool hasShutdownPrivilege(std::string& e) override {
    ++checks;
    if (grant) return true;
    e = "privilege_denied";  // the stable code for ERROR_NOT_ALL_ASSIGNED
    return false;
  }
};

core::PowerService makeService(MockPowerAction& mock,
                               MockPrivilegeChecker& priv,
                               bool with_gate = true) {
  core::PowerService::Config cfg;
  cfg.executor = mock.executor();
  cfg.privilege = with_gate ? &priv : nullptr;
  return core::PowerService(cfg);
}

}  // namespace

// --------------------------------------------------------------- accepted

TEST(PowerAdapter, AcceptedSleepInvokesActionOnce) {
  MockPowerAction mock;
  MockPrivilegeChecker priv;
  core::PowerService svc = makeService(mock, priv);
  const proto::SystemPowerResult r =
      svc.handleRequest(proto::PowerAction::SLEEP, /*paired=*/true);
  EXPECT_EQ(r.state, proto::PowerResultState::ACCEPTED);
  EXPECT_EQ(r.action, proto::PowerAction::SLEEP);
  EXPECT_TRUE(r.error_code.empty());
  EXPECT_EQ(mock.calls, 1);
  ASSERT_EQ(mock.actions.size(), 1u);
  EXPECT_EQ(mock.actions[0], core::PowerAction::SLEEP);
  EXPECT_EQ(priv.checks, 1);
}

TEST(PowerAdapter, AcceptedShutdownInvokesActionOnce) {
  MockPowerAction mock;
  MockPrivilegeChecker priv;
  core::PowerService svc = makeService(mock, priv);
  const proto::SystemPowerResult r =
      svc.handleRequest(proto::PowerAction::SHUTDOWN, /*paired=*/true);
  EXPECT_EQ(r.state, proto::PowerResultState::ACCEPTED);
  EXPECT_EQ(r.action, proto::PowerAction::SHUTDOWN);
  EXPECT_TRUE(r.error_code.empty());
  EXPECT_EQ(mock.calls, 1);
  ASSERT_EQ(mock.actions.size(), 1u);
  EXPECT_EQ(mock.actions[0], core::PowerAction::SHUTDOWN);
}

// -------------------------------------------------------- privilege denial

TEST(PowerAdapter, PrivilegeDeniedNoActionNoEscalation) {
  MockPowerAction mock;
  MockPrivilegeChecker priv;
  priv.grant = false;  // insufficient SE_SHUTDOWN_NAME (mocked)
  core::PowerService svc = makeService(mock, priv);
  const proto::SystemPowerResult r =
      svc.handleRequest(proto::PowerAction::SHUTDOWN, /*paired=*/true);
  EXPECT_EQ(r.state, proto::PowerResultState::DENIED);
  EXPECT_EQ(r.error_code, "privilege_denied");
  EXPECT_EQ(mock.calls, 0);   // the PowerAction is NEVER invoked
  EXPECT_EQ(priv.checks, 1);  // the gate ran exactly once; it reports and
                              // never escalates (no UAC/runas path exists
                              // in either the mock or the real checker)
}

TEST(PowerAdapter, PrivilegeDeniedAppliesToSleepToo) {
  MockPowerAction mock;
  MockPrivilegeChecker priv;
  priv.grant = false;
  core::PowerService svc = makeService(mock, priv);
  const proto::SystemPowerResult r =
      svc.handleRequest(proto::PowerAction::SLEEP, /*paired=*/true);
  EXPECT_EQ(r.state, proto::PowerResultState::DENIED);
  EXPECT_EQ(r.error_code, "privilege_denied");
  EXPECT_EQ(mock.calls, 0);
}

// ------------------------------------------------------------ no auto-retry

TEST(PowerAdapter, FailedRequestNotRetried) {
  MockPowerAction mock;
  MockPrivilegeChecker priv;
  mock.succeed = false;  // the OS call fails (timeout-class result)
  core::PowerService svc = makeService(mock, priv);
  const proto::SystemPowerResult r =
      svc.handleRequest(proto::PowerAction::SHUTDOWN, /*paired=*/true);
  EXPECT_EQ(r.state, proto::PowerResultState::FAILED);
  EXPECT_EQ(r.error_code, "api_failed");
  // Exactly one PowerAction attempt: a failed/timed-out request is never
  // auto-retried (duplicate power actions are dangerous; PROTOCOL §10 /
  // ADR-0004).
  EXPECT_EQ(mock.calls, 1);
  EXPECT_EQ(svc.requestCount(), 1u);
}

// ------------------------------------------------------------- only-enum

TEST(PowerAdapter, OnlyEnumRejectedTyped) {
  MockPowerAction mock;
  MockPrivilegeChecker priv;
  core::PowerService svc = makeService(mock, priv);
  const proto::SystemPowerResult r =
      svc.handleRequest(proto::PowerAction::UNSPECIFIED, /*paired=*/true);
  EXPECT_EQ(r.state, proto::PowerResultState::DENIED);
  EXPECT_EQ(r.error_code, "invalid_enum");
  EXPECT_EQ(mock.calls, 0);  // no PowerAction, no privilege side effects
  EXPECT_EQ(priv.checks, 0);
}

// ------------------------------------------------------- session gating

TEST(PowerAdapter, UnpairedDeniedBeforeActionAndGate) {
  MockPowerAction mock;
  MockPrivilegeChecker priv;
  core::PowerService svc = makeService(mock, priv);
  const proto::SystemPowerResult r =
      svc.handleRequest(proto::PowerAction::SLEEP, /*paired=*/false);
  EXPECT_EQ(r.state, proto::PowerResultState::DENIED);
  EXPECT_EQ(r.error_code, "not_paired");
  EXPECT_EQ(mock.calls, 0);
  EXPECT_EQ(priv.checks, 0);  // pairing gates run before the privilege
                              // gate (no privilege-state leak to unpaired
                              // clients)
}

TEST(PowerAdapter, NoGateKeepsLegacyBehavior) {
  // A null PrivilegeChecker (legacy wiring) skips the gate; the rest of
  // the contract (enum validation, one attempt, typed results) holds.
  MockPowerAction mock;
  MockPrivilegeChecker priv;
  core::PowerService svc = makeService(mock, priv, /*with_gate=*/false);
  const proto::SystemPowerResult r =
      svc.handleRequest(proto::PowerAction::SLEEP, /*paired=*/true);
  EXPECT_EQ(r.state, proto::PowerResultState::ACCEPTED);
  EXPECT_EQ(mock.calls, 1);
  EXPECT_EQ(priv.checks, 0);
}
