// HI-BOX-CATALOG-PACKAGED-APPS (#9): portable launch-gate decision tests
// (core/launch_gate.hpp) — the AUMID allow-list discipline behind
// Win32Launcher::launch.
//
// Issue #9: packaged (AppX) apps — Notepad, Calculator — were
// STRUCTURALLY INVISIBLE in the host app catalog (StartMenuSource
// enumerates only *.lnk; their Start Menu presence is the virtual shell
// AppsFolder) AND the launcher's allow-list refused every non-.lnk
// target, so a legitimate catalog-sourced packaged app could never
// launch.
//
// These tests pin the two portable halves of the fix: (a) the gate
// decision (PACKAGED + well-formed AUMID -> activation; everything else
// keeps the .lnk contract or is denied), and (b) the LaunchService
// wire-safety contract (only app_id crosses the wire; the target comes
// solely from a host-built catalog record). Runs on any host (Mac
// suite); the Win32 enumeration/activation adapters are compile-gated on
// the Windows runner (packaged_app_source_test.cpp).

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/catalog.hpp"
#include "core/catalog_service.hpp"
#include "core/launch_gate.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
using core::makeAppId;

namespace {

constexpr const char* kNotepadAumid =
    "Microsoft.WindowsNotepad_8wekyb3d8bbwe!App";
constexpr const char* kCalcAumid =
    "Microsoft.WindowsCalculator_8wekyb3d8bbwe!App";

core::LaunchRequest makeRequest(const std::string& target,
                                proto::AppType type) {
  core::LaunchRequest req;
  req.app_id = makeAppId("gate-test", target);
  req.launch_target = target;
  req.type = type;
  return req;
}

core::CatalogRecord makePackagedRecord(const std::string& display,
                                       const std::string& identity,
                                       const std::string& aumid) {
  core::CatalogRecord rec;
  rec.display_name = display;
  rec.identity_key = identity;
  rec.launch_target = aumid;
  rec.source = "packaged";
  rec.priority = 20;
  rec.available = true;
  rec.app_id = makeAppId(identity, aumid);
  return rec;
}

// In-memory fake source (house pattern, cf. catalog_service_test.cpp).
class FakeSource : public core::CatalogSource {
 public:
  std::vector<core::CatalogRecord> records;
  int scan_calls = 0;
  std::vector<core::CatalogRecord> scan() override {
    ++scan_calls;
    return records;
  }
};

// Records the requests it receives; returns a configurable outcome.
class FakeLauncher : public core::AppLauncher {
 public:
  core::LaunchOutcome next{true, "", "", 4242};
  int call_count = 0;
  core::LaunchRequest last;
  core::LaunchOutcome launch(const core::LaunchRequest& req) override {
    ++call_count;
    last = req;
    return next;
  }
};

// Minimal probe (handleLaunch does not probe; only sweep() does).
class FakeProbe : public core::ProcessProbe {
 public:
  bool isAlive(uint32_t /*pid*/) override { return true; }
};

}  // namespace

// ---- the gate decision: packaged apps launchable, and only via a
// well-formed AUMID that a catalog source could have produced ----

TEST(LaunchGate, PackagedRequestWithWellFormedAumidIsAllowedForActivation) {
  // The Issue #9 crux: the pre-fix gate refused EVERY non-.lnk target
  // ("unauthorized"), so a legitimate catalog-sourced packaged app could
  // never launch even though the catalog could now list it.
  EXPECT_EQ(core::decideLaunchTarget(
                makeRequest(kNotepadAumid, proto::AppType::PACKAGED)),
            core::LaunchGateVerdict::kAllowPackagedActivation);
  EXPECT_EQ(core::decideLaunchTarget(
                makeRequest(kCalcAumid, proto::AppType::PACKAGED)),
            core::LaunchGateVerdict::kAllowPackagedActivation);
}

TEST(LaunchGate, PackagedRequestWithForgedOrMalformedTargetIsDenied) {
  // AGENTS rule 5 (no arbitrary remote command execution): a PACKAGED
  // request whose target is NOT a well-formed AUMID is refused — no
  // path, no URI scheme, no shell metacharacter ever reaches
  // ActivateApplication.
  EXPECT_EQ(core::decideLaunchTarget(makeRequest(
                "C:\\Windows\\System32\\cmd.exe", proto::AppType::PACKAGED)),
            core::LaunchGateVerdict::kDeny);
  EXPECT_EQ(core::decideLaunchTarget(makeRequest(
                "shell:AppsFolder\\Microsoft.WindowsNotepad_8wekyb3d8bbwe!App",
                proto::AppType::PACKAGED)),
            core::LaunchGateVerdict::kDeny);
  EXPECT_EQ(core::decideLaunchTarget(
                makeRequest("ms-app://explorer", proto::AppType::PACKAGED)),
            core::LaunchGateVerdict::kDeny);
  const std::vector<std::string> bad = {
      "", "!leading", "trailing!", "two!!bangs", "no-bang-here",
      "back\\slash!App", "col:on!App", "pipe|char!App", "quote\"!App",
      "ctrl\u0001char!App", std::string(257, 'x') + "!App"};
  for (const std::string& s : bad) {
    EXPECT_EQ(
        core::decideLaunchTarget(makeRequest(s, proto::AppType::PACKAGED)),
        core::LaunchGateVerdict::kDeny)
        << "gate accepted a malformed packaged target: " << s;
  }
}

TEST(LaunchGate, ShortcutRequestsKeepTheLnkContract) {
  // The .lnk path is unchanged: a .lnk target is allowed through to the
  // adapter's existence + allowed-roots checks; everything else under a
  // non-PACKAGED type is denied.
  EXPECT_EQ(core::decideLaunchTarget(makeRequest(
                "C:\\start\\notepad.lnk", proto::AppType::WIN32_SHORTCUT)),
            core::LaunchGateVerdict::kAllowShortcut);
  EXPECT_EQ(core::decideLaunchTarget(makeRequest(
                "C:\\start\\NOTEPAD.LNK", proto::AppType::WIN32_SHORTCUT)),
            core::LaunchGateVerdict::kAllowShortcut);  // case-insensitive
  // Type<->target consistency: an AUMID under WIN32_SHORTCUT is denied
  // (the allow-list is per-type, never a shape free-for-all).
  EXPECT_EQ(core::decideLaunchTarget(
                makeRequest(kNotepadAumid, proto::AppType::WIN32_SHORTCUT)),
            core::LaunchGateVerdict::kDeny);
  EXPECT_EQ(core::decideLaunchTarget(makeRequest(
                "C:\\Windows\\System32\\cmd.exe", proto::AppType::WIN32_SHORTCUT)),
            core::LaunchGateVerdict::kDeny);
  // USER_ADDED (future source) keeps the .lnk contract too.
  EXPECT_EQ(core::decideLaunchTarget(
                makeRequest("C:\\start\\my.lnk", proto::AppType::USER_ADDED)),
            core::LaunchGateVerdict::kAllowShortcut);
}

// ---- AUMID shape: the predicate the PackagedAppSource filter AND the
// gate share — one rule, two uses ----

TEST(LaunchGate, WellFormedAumidAcceptsRealShapes) {
  EXPECT_TRUE(core::isWellFormedAppUserModelId(kNotepadAumid));
  EXPECT_TRUE(core::isWellFormedAppUserModelId(kCalcAumid));
  EXPECT_TRUE(core::isWellFormedAppUserModelId("a!b"));
  EXPECT_TRUE(core::isWellFormedAppUserModelId(
      "Microsoft.WindowsCalculator_8wekyb3d8bbwe!WindowsCalculatorApp"));
}

TEST(LaunchGate, WellFormedAumidRejectsEverythingElse) {
  EXPECT_FALSE(core::isWellFormedAppUserModelId(""));
  EXPECT_FALSE(core::isWellFormedAppUserModelId("!"));
  EXPECT_FALSE(core::isWellFormedAppUserModelId("!App"));   // empty PFN side
  EXPECT_FALSE(core::isWellFormedAppUserModelId("pf!"));    // empty app side
  EXPECT_FALSE(core::isWellFormedAppUserModelId("a!b!c"));  // exactly one '!'
  EXPECT_FALSE(core::isWellFormedAppUserModelId("C:\\x!App"));      // backslash
  EXPECT_FALSE(core::isWellFormedAppUserModelId("shell:x!App"));    // URI colon
  EXPECT_FALSE(core::isWellFormedAppUserModelId("a*b!App"));
  EXPECT_FALSE(core::isWellFormedAppUserModelId("a?b!App"));
  EXPECT_FALSE(core::isWellFormedAppUserModelId("a\u00e9b!App"));  // non-ASCII
  EXPECT_FALSE(
      core::isWellFormedAppUserModelId(std::string(257, 'x') + "!App"));
}

// ---- LaunchService wire-safety: only app_id crosses the wire ----

TEST(LaunchGate, PackagedCatalogEntryResolvesToAumidActivation) {
  // The full portable launch path: a PACKAGED catalog record (as
  // PackagedAppSource produces) resolves app_id -> LaunchRequest with the
  // AUMID target + PACKAGED type, and the gate allows it for activation.
  // The host maps app_id -> catalog entry -> target; the wire never
  // carries a target.
  FakeSource source;
  source.records = {makePackagedRecord("Notepad", "notepad", kNotepadAumid)};
  core::CatalogService catalog(&source);
  FakeLauncher launcher;
  FakeProbe probe;
  core::LaunchService launch(catalog, &launcher, &probe);

  const auto result = launch.handleLaunch(source.records.front().app_id);
  EXPECT_EQ(result.state, proto::LaunchState::STARTED);
  EXPECT_EQ(result.error_code, "");
  EXPECT_EQ(launcher.call_count, 1);
  EXPECT_EQ(launcher.last.launch_target, kNotepadAumid);
  EXPECT_EQ(launcher.last.type, proto::AppType::PACKAGED);
  EXPECT_EQ(core::decideLaunchTarget(launcher.last),
            core::LaunchGateVerdict::kAllowPackagedActivation);
}

TEST(LaunchGate, RawAumidOrUnknownAppIdIsUnknownAndNeverReachesLauncher) {
  // AGENTS rule 5: a raw AUMID (or any forged/unknown string) used as
  // app_id is not a catalog key -> unknown_app_id, and the launcher is
  // NEVER called. There is no code path that lets the wire inject an
  // arbitrary AUMID or command.
  FakeSource source;
  source.records = {makePackagedRecord("Notepad", "notepad", kNotepadAumid)};
  core::CatalogService catalog(&source);
  FakeLauncher launcher;
  FakeProbe probe;
  core::LaunchService launch(catalog, &launcher, &probe);

  const auto byRawAumid = launch.handleLaunch(kNotepadAumid);
  EXPECT_EQ(byRawAumid.state, proto::LaunchState::FAILED);
  EXPECT_EQ(byRawAumid.error_code, "unknown_app_id");
  EXPECT_EQ(launcher.call_count, 0);

  const auto byForgedId = launch.handleLaunch("app-0000000000000000");
  EXPECT_EQ(byForgedId.state, proto::LaunchState::FAILED);
  EXPECT_EQ(byForgedId.error_code, "unknown_app_id");
  EXPECT_EQ(launcher.call_count, 0);
}