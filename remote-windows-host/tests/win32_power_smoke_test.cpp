
// RW-H-015 (H-POWER, FR-08): Windows-only smoke test of the REAL Win32
// power adapters.
//
// SAFETY CONTRACT: this test constructs the real Win32PrivilegeChecker
// and Win32PowerAction and calls the privilege check — a token query on
// the TEST process plus AdjustTokenPrivileges on the test process token
// only. NO power action is triggered: the machine is never slept or shut
// down by this test. It NEVER calls sleep()/shutdown() or invokes the
// bound executor (a real call would act on the machine that is running
// it, including the build/test runner). The full request flow (accepted
// / privilege-denial / no-retry / only-enum) is covered by the portable
// power_adapter_test with a mocked power action.

#include <gtest/gtest.h>

#include <string>

#ifndef _WIN32
#error "win32_power_smoke_test must only compile on Windows"
#endif

// Portable core headers must precede the Win32 environment include
// (include-order rule, see app/Win32Env.hpp); gtest.h is portable.
#include "app/Win32Env.hpp"
#include "win32/power/Win32PrivilegeChecker.hpp"
#include "win32/power/Win32PowerAction.hpp"

using namespace remotewindows;

namespace {

// One bounded, side-effect-free call into the real gate. The outcome
// depends on the runner account's privileges (unknown in this context)
// — so assert the typed contract, not a specific outcome: either granted
// (empty error) or denied with a stable, machine-readable code.
TEST(Win32PowerSmoke, PrivilegeCheckTypedContract) {
  win32::Win32PrivilegeChecker checker;
  std::string err;
  const bool granted = checker.hasShutdownPrivilege(err);
  if (granted) {
    EXPECT_TRUE(err.empty());
  } else {
    // Insufficient privilege surfaces as the stable typed denial
    // (ERROR_NOT_ALL_ASSIGNED -> "privilege_denied"); a token API
    // failure surfaces as "privilege_error:<win32 code>".
    ASSERT_FALSE(err.empty());
    const bool denied = (err == "privilege_denied");
    const bool token_err = err.rfind("privilege_error:", 0) == 0;
    EXPECT_TRUE(denied || token_err) << "unexpected code: " << err;
  }
}

TEST(Win32PowerSmoke, PowerActionConstructsAndBindsExecutor) {
  // Construction + seam binding only. The executor returned here is
  // NEVER invoked in this test (invoking it would run a real power
  // action on this machine — the mock executor covers that flow).
  win32::Win32PowerAction action;
  const core::PowerExecutor exec = action.executor();
  EXPECT_TRUE(static_cast<bool>(exec.execute));
}

}  // namespace
