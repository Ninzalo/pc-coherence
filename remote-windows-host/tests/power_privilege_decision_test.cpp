
// FR-08 / ADR-0004: the PORTABLE decision component behind the
// SE_SHUTDOWN_NAME power gate (core/power_privilege_decision.hpp).
// The Windows adapter (win32/power/Win32PrivilegeChecker) collects raw
// facts only; this suite drives the decision with deterministic raw
// inputs on any host — no token APIs, no time dependence.
//
// THE REGRESSION (2026-12-04 user E2E): the old adapter read the
// pPreviousPrivileges/ReturnLength outputs of AdjustTokenPrivileges —
// the PRE-call state — as "the updated privilege list", so a token
// that HOLDS SeShutdownPrivilege but has it DISABLED (the normal state
// before first use) was reported privilege_denied on the FIRST power
// request of every host process; the first call's enable side effect
// then made the SECOND request pass. host.log verbatim:
//   09:14:43Z session.power action="sleep" state="denied"
//     error="privilege_denied"            (that process's 1st request)
//   09:15:44Z session.power action="sleep" state="denied"
//     error="privilege_denied"            (next process's 1st request)
//   09:18:01Z session.power action="shutdown" state="accepted"
//                                          (that process's 2nd request)
// Both actions share the same gate (core/power_policy.cpp); the only
// difference was call order — there is no sleep/shutdown asymmetry in
// the API layer. The first-call scenario is encoded below as raw
// facts: enable step succeeded + post-call state enabled => PASS.

#include <gtest/gtest.h>

#include <string>

#include "core/power_privilege_decision.hpp"

using namespace remotewindows::core;

namespace {

// Facts for THE first-call scenario: the enable step
// (AdjustTokenPrivileges) returned TRUE, and the post-call
// GetTokenInformation read confirms the privilege now enabled. Under
// the OLD decision (which read the PRE-call state carried by
// pPreviousPrivileges), the same sequence was denied — the test
// therefore encodes the NEW decision and is the regression guard.
PrivilegeCheckFacts firstCallHeldButDisabledFacts() {
  PrivilegeCheckFacts f;
  f.token_api_ok = true;
  f.adjust_succeeded = true;  // the privilege is on the token; enabling
                              // it (or finding it enabled) is authoritative
  f.reverify_ok = true;       // post-call read succeeded
  f.reverify_present = true;
  f.reverify_enabled = true;  // post-call state: ENABLED
  return f;
}

}  // namespace

// (a) THE REGRESSION — first power request per process with the
// privilege present-but-disabled in the pre-call snapshot, enable step
// succeeded, post-call state enabled => the check PASSES. Under the
// old decision (reading the pre-call state) this exact facts set
// failed with "privilege_denied" — 2026-12-04 E2E, sleep denied
// 09:14:43Z / 09:15:44Z while shutdown was accepted 09:18:01Z on the
// second request.
TEST(PowerPrivilegeDecision, FirstCallHeldButDisabledNowPasses) {
  std::string err;
  EXPECT_EQ(decidePrivilegeCheck(firstCallHeldButDisabledFacts(), err),
            PrivilegeCheckVerdict::kPass);
  EXPECT_TRUE(err.empty());
}

// (b) ERROR_NOT_ALL_ASSIGNED (1300) on a failed enable step => the
// typed denial — unchanged contract (the privilege is genuinely absent
// from this token).
TEST(PowerPrivilegeDecision, NotAllAssignedIsTypedDenial) {
  PrivilegeCheckFacts f;
  f.adjust_succeeded = false;
  f.adjust_error = kErrorNotAllAssigned;
  std::string err;
  EXPECT_EQ(decidePrivilegeCheck(f, err), PrivilegeCheckVerdict::kDenied);
  EXPECT_EQ(err, "privilege_denied");
  EXPECT_EQ(kErrorNotAllAssigned, 1300u);  // the winerror.h value, pinned
}

// (c) Any OTHER Win32 error on a failed enable step => an internal
// failure with the OS code — NOT "privilege_denied" ("cannot
// determine" must not be conflated with "denied").
TEST(PowerPrivilegeDecision, OtherAdjustErrorIsInternalNotDenied) {
  for (const uint32_t code : {87u, 1301u, 1314u}) {
    PrivilegeCheckFacts f;
    f.adjust_succeeded = false;
    f.adjust_error = code;
    std::string err;
    EXPECT_EQ(decidePrivilegeCheck(f, err), PrivilegeCheckVerdict::kInternal)
        << "code " << code;
    EXPECT_EQ(err, "privilege_error:" + std::to_string(code));
    EXPECT_NE(err, "privilege_denied");
  }
}

// (d) Re-verification contradiction: the enable step reported success
// but the post-call token state shows the privilege NOT enabled =>
// fail closed with the internal code (never a pass, never a denial).
TEST(PowerPrivilegeDecision, ReverifyContradictionFailsClosed) {
  PrivilegeCheckFacts f;
  f.adjust_succeeded = true;
  f.reverify_ok = true;
  f.reverify_present = true;
  f.reverify_enabled = false;  // contradicts the success above
  std::string err;
  EXPECT_EQ(decidePrivilegeCheck(f, err), PrivilegeCheckVerdict::kInternal);
  EXPECT_EQ(err, "privilege_error:reverify");
  EXPECT_NE(err, "privilege_denied");
}

// Defense-in-depth is one-directional: a FAILED post-call re-read is
// not a contradiction — the primary decision (the
// AdjustTokenPrivileges result) stands.
TEST(PowerPrivilegeDecision, ReverifyReadFailureDoesNotOverridePass) {
  PrivilegeCheckFacts f;
  f.adjust_succeeded = true;
  f.reverify_ok = false;  // the post-call GetTokenInformation failed
  std::string err;
  EXPECT_EQ(decidePrivilegeCheck(f, err), PrivilegeCheckVerdict::kPass);
  EXPECT_TRUE(err.empty());
}

// Token API failure before the enable step (OpenProcessToken /
// LookupPrivilegeValueW) => internal failure with the OS code — the
// token state is unknown, which is not a denial.
TEST(PowerPrivilegeDecision, TokenApiFailureIsInternalNotDenied) {
  PrivilegeCheckFacts f;
  f.token_api_ok = false;
  f.token_api_error = 5u;  // ERROR_ACCESS_DENIED
  std::string err;
  EXPECT_EQ(decidePrivilegeCheck(f, err), PrivilegeCheckVerdict::kInternal);
  EXPECT_EQ(err, "privilege_error:5");
  EXPECT_NE(err, "privilege_denied");
}

// The pre-call snapshot itself is NOT part of the decision: with an
// identical successful enable step, the verdict does not depend on any
// pre-call state (the old code's only information source besides the
// failed read). Encoded as: adjust success + no re-verify data at all
// still passes.
TEST(PowerPrivilegeDecision, PreCallStateIsNotAnInput) {
  PrivilegeCheckFacts f;  // all defaults except adjust success
  f.adjust_succeeded = true;
  std::string err;
  EXPECT_EQ(decidePrivilegeCheck(f, err), PrivilegeCheckVerdict::kPass);
  EXPECT_TRUE(err.empty());
}
