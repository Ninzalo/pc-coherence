// HI-BOX-CATALOG-PACKAGED-APPS (#9): Win32 packaged-app catalog source +
// launcher AUMID gate.
//
// Compiled and run ONLY on the Windows runner (guarded off _WIN32 so it
// never compiles on macOS). Hermetic by construction: enumeration is
// READ-ONLY (Shell.Application COM over shell:AppsFolder — no app is
// launched, no registry/settings mutated); the launcher tests feed ONLY
// malformed/forged targets that the gate refuses BEFORE any activation
// call, plus one well-formed-but-NONEXISTENT AUMID whose activation
// fails typed (launch_failed) — so no real app is ever started and the
// session-0 runner can never hang on a packaged activation (the exact
// failure mode win32_launcher_test.cpp documents for the real Notepad
// alias, which lives in an interactive session).

#if !defined(_WIN32)
#error "packaged_app_source_test.cpp is a Windows-only test"
#endif

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "app/Win32Env.hpp"
#include "core/catalog.hpp"
#include "core/catalog_service.hpp"
#include "core/launch_gate.hpp"
#include "win32/catalog/PackagedAppSource.hpp"
#include "win32/catalog/Win32Launcher.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
using core::makeAppId;

namespace {

constexpr const char* kNotepadPfn = "Microsoft.WindowsNotepad_8wekyb3d8bbwe";
constexpr const char* kCalcPfn = "Microsoft.WindowsCalculator_8wekyb3d8bbwe";
// Well-formed but NONEXISTENT: passes the gate's shape check, fails
// activation with a typed error (no such package). Never a real app.
constexpr const char* kNonexistentAumid =
    "Microsoft.RwhNonexistentTestPackage_8wekyb3d8bbwe!App";

core::LaunchRequest makeRequest(const std::string& target,
                                proto::AppType type) {
  core::LaunchRequest req;
  req.app_id = makeAppId("gate-test", target);
  req.launch_target = target;
  req.type = type;
  return req;
}

}  // namespace

TEST(PackagedAppSource, EnumeratesInstalledPackagedAppsWithWellFormedAumids) {
  win32::PackagedAppSource src;
  const auto recs = src.scan();
  // The shell AppsFolder is non-empty on any Windows 10/11 install with
  // packaged apps (this runner: 131 items, verified read-only). An empty
  // scan means enumeration is broken in this context — fail loudly
  // rather than skip (the runner provably can enumerate).
  ASSERT_FALSE(recs.empty())
      << "shell AppsFolder enumeration returned no records";
  for (const auto& r : recs) {
    EXPECT_EQ(r.source, "packaged");
    EXPECT_EQ(r.priority, 20u);
    EXPECT_FALSE(r.display_name.empty());
    EXPECT_FALSE(r.identity_key.empty());
    EXPECT_TRUE(core::isWellFormedAppUserModelId(r.launch_target))
        << "non-AUMID target leaked into the packaged source: "
        << r.launch_target;
    EXPECT_TRUE(r.available);
    EXPECT_TRUE(r.icon_ref.empty());  // host-local placeholder, never a path
  }
}

TEST(PackagedAppSource, EnumeratesNotepadAndCalculator) {
  // The Issue #9 apps. Installation oracle (read-only, verified on this
  // runner 2026-12-09): Get-AppxPackage lists
  //   Microsoft.WindowsNotepad_8wekyb3d8bbwe     (11.2609.11.0, Store)
  //   Microsoft.WindowsCalculator_8wekyb3d8bbwe  (11.2607.0.0, Store)
  // and the shell registers each one's AUMID-bearing entry in AppsFolder.
  win32::PackagedAppSource src;
  const auto recs = src.scan();
  ASSERT_FALSE(recs.empty());
  bool notepad = false, calc = false;
  for (const auto& r : recs) {
    if (r.launch_target.rfind(kNotepadPfn, 0) == 0) notepad = true;
    if (r.launch_target.rfind(kCalcPfn, 0) == 0) calc = true;
  }
  EXPECT_TRUE(notepad) << "packaged Notepad missing from the catalog source";
  EXPECT_TRUE(calc) << "packaged Calculator missing from the catalog source";
}

TEST(Win32LauncherPackaged, ForgedPathUnderPackagedTypeIsUnauthorized) {
  // AGENTS rule 5 (no arbitrary remote command execution): a path (not an
  // AUMID) under a PACKAGED type is refused BEFORE any activation call.
  // The wire carries only app_id; the host resolves app_id -> catalog
  // entry -> target, and a forged target never reaches the OS.
  win32::Win32Launcher launcher;
  const auto out =
      launcher.launch(makeRequest("C:\\Windows\\System32\\cmd.exe",
                                  proto::AppType::PACKAGED));
  EXPECT_FALSE(out.ok);
  EXPECT_EQ(out.error_code, "unauthorized");
}

TEST(Win32LauncherPackaged, MalformedAumidIsUnauthorized) {
  // A PACKAGED target that is not a well-formed AUMID (no '!', path-ish,
  // URI-ish) is refused by the gate before activation.
  win32::Win32Launcher launcher;
  const std::vector<std::string> bad = {
      "not-an-aumid", "C:\\start\\notepad.lnk",
      "shell:AppsFolder\\Microsoft.WindowsNotepad_8wekyb3d8bbwe!App"};
  for (const std::string& s : bad) {
    const auto out = launcher.launch(makeRequest(s, proto::AppType::PACKAGED));
    EXPECT_FALSE(out.ok) << "gate allowed a malformed AUMID: " << s;
    EXPECT_EQ(out.error_code, "unauthorized") << "for: " << s;
  }
}

TEST(Win32LauncherPackaged, AumidUnderShortcutTypeIsUnauthorized) {
  // Type<->target consistency: an AUMID under WIN32_SHORTCUT is refused
  // (the allow-list is per-type, never a shape free-for-all).
  win32::Win32Launcher launcher;
  const auto out =
      launcher.launch(makeRequest(kNonexistentAumid, proto::AppType::WIN32_SHORTCUT));
  EXPECT_FALSE(out.ok);
  EXPECT_EQ(out.error_code, "unauthorized");
}

TEST(Win32LauncherPackaged, WellFormedNonexistentAumidFailsTypedNotUnauthorized) {
  // The discriminator for Issue #9's launcher half: a well-formed,
  // catalog-shaped AUMID passes the gate (it is NOT "unauthorized") and
  // reaches activation, which fails TYPED because no such package is
  // installed. The pre-fix gate refused ALL non-.lnk targets, so a
  // legitimate catalog-sourced packaged app could never even be
  // attempted. The AUMID here is deliberately nonexistent, so this test
  // never launches a real app and cannot hang the session-0 runner.
  win32::Win32Launcher launcher;
  const auto out =
      launcher.launch(makeRequest(kNonexistentAumid, proto::AppType::PACKAGED));
  EXPECT_FALSE(out.ok);
  EXPECT_NE(out.error_code, "unauthorized")
      << "a well-formed catalog AUMID was refused by the allow-list gate";
  EXPECT_EQ(out.error_code, "launch_failed");
}