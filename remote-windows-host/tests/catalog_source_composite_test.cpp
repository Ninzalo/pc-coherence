// HI-BOX-CATALOG-PACKAGED-APPS (#9): portable composite catalog-source
// tests (core/catalog_source_composite.hpp) — merge + dedup + typing +
// revision flow for the StartMenuSource (.lnk) + PackagedAppSource
// (AppX) composite.
//
// Issue #9: packaged apps were STRUCTURALLY INVISIBLE because the
// catalog had a single .lnk-only source. The composite keeps the .lnk
// source and adds the packaged source; each app must appear EXACTLY ONCE
// with the correct app_type, and the revision-stamp flow must be
// preserved (adding packaged apps yields a new, larger catalog).
//
// Runs on any host (Mac suite) over in-memory fakes — no platform
// headers. The Win32 enumeration adapter is compile-gated on the
// Windows runner (packaged_app_source_test.cpp).

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

#include "core/catalog.hpp"
#include "core/catalog_service.hpp"
#include "core/catalog_source_composite.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
using core::makeAppId;

namespace {

constexpr const char* kNotepadAumid =
    "Microsoft.WindowsNotepad_8wekyb3d8bbwe!App";
constexpr const char* kCalcAumid =
    "Microsoft.WindowsCalculator_8wekyb3d8bbwe!App";
constexpr const char* kPaintAumid = "Microsoft.Paint_8wekyb3d8bbwe!App";

// Production-faithful record builder: app_id is LEFT EMPTY (real sources
// — StartMenuSource, PackagedAppSource — leave it empty;
// CatalogStore::addOrUpdate derives it via makeAppId).
core::CatalogRecord makeRecord(const std::string& display_name,
                               const std::string& identity_key,
                               const std::string& launch_target,
                               const std::string& source, uint32_t priority,
                               bool available = true) {
  core::CatalogRecord r;
  r.display_name = display_name;
  r.identity_key = identity_key;
  r.launch_target = launch_target;
  r.source = source;
  r.priority = priority;
  r.available = available;
  r.icon_ref = "";
  return r;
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

const core::CatalogRecord* findByIdentity(
    const std::vector<core::CatalogRecord>& recs, const std::string& id) {
  for (const auto& r : recs)
    if (r.identity_key == id) return &r;
  return nullptr;
}

}  // namespace

TEST(CompositeCatalogSource, MergesBothSourcesEachAppExactlyOnce) {
  FakeSource lnk, packaged;
  lnk.records = {
      makeRecord("Paint", "paint", "C:\\start\\paint.lnk", "start_menu", 10),
      makeRecord("Wordpad", "wordpad", "C:\\start\\wordpad.lnk", "start_menu",
                 10),
  };
  packaged.records = {
      makeRecord("Notepad", "notepad", kNotepadAumid, "packaged", 20),
      makeRecord("Calculator", "calculator", kCalcAumid, "packaged", 20),
      // Overlap: an app present in BOTH sources (a Store app that also
      // pins a .lnk). Packaged (priority 20) wins over start_menu (10).
      makeRecord("Paint", "paint", kPaintAumid, "packaged", 20),
  };
  core::CompositeCatalogSource composite({&lnk, &packaged});
  const auto merged = composite.scan();

  // Each app exactly once; no duplicate identity_keys.
  ASSERT_EQ(merged.size(), 4u);
  std::set<std::string> identities;
  for (const auto& r : merged) identities.insert(r.identity_key);
  EXPECT_EQ(identities.size(), merged.size());

  // The .lnk source is KEPT: a .lnk-only app survives untouched.
  const auto* wordpad = findByIdentity(merged, "wordpad");
  ASSERT_NE(wordpad, nullptr);
  EXPECT_EQ(wordpad->source, "start_menu");
  EXPECT_EQ(wordpad->launch_target, "C:\\start\\wordpad.lnk");

  // Packaged-only apps are present (the fix: they were structurally
  // absent from the .lnk-only catalog).
  const auto* notepad = findByIdentity(merged, "notepad");
  ASSERT_NE(notepad, nullptr);
  EXPECT_EQ(notepad->source, "packaged");
  EXPECT_EQ(notepad->launch_target, kNotepadAumid);

  // The overlap resolves to the packaged record (higher priority wins),
  // exactly once.
  const auto* paint = findByIdentity(merged, "paint");
  ASSERT_NE(paint, nullptr);
  EXPECT_EQ(paint->source, "packaged");
  EXPECT_EQ(paint->launch_target, kPaintAumid);
  EXPECT_EQ(paint->priority, 20u);
}

TEST(CompositeCatalogSource, SnapshotTypesPackagedAndPreservesRevisionFlow) {
  FakeSource lnk, packaged;
  lnk.records = {
      makeRecord("Wordpad", "wordpad", "C:\\start\\wordpad.lnk", "start_menu",
                 10),
  };
  packaged.records = {
      makeRecord("Notepad", "notepad", kNotepadAumid, "packaged", 20),
      makeRecord("Calculator", "calculator", kCalcAumid, "packaged", 20),
  };
  core::CompositeCatalogSource composite({&lnk, &packaged});
  core::CatalogService svc(&composite);

  const auto snap = svc.snapshot();
  EXPECT_GE(snap.catalog_revision, 1u);
  ASSERT_EQ(snap.entries.size(), 3u);

  int packaged_count = 0, shortcut_count = 0;
  for (const auto& e : snap.entries) {
    switch (e.type) {
      case proto::AppType::PACKAGED: ++packaged_count; break;
      case proto::AppType::WIN32_SHORTCUT: ++shortcut_count; break;
      default: break;
    }
    EXPECT_FALSE(e.app_id.empty());
    EXPECT_TRUE(e.available);
    // icon_ref is a host-local reference, never an executable path
    // (proto AppEntry comment); the MVP leaves it empty.
    EXPECT_TRUE(e.icon_ref.empty());
  }
  EXPECT_EQ(packaged_count, 2);  // Notepad + Calculator typed PACKAGED
  EXPECT_EQ(shortcut_count, 1);  // Wordpad typed WIN32_SHORTCUT

  // The packaged source ADDS apps the .lnk source alone could never see:
  // a .lnk-only catalog has just Wordpad.
  core::CompositeCatalogSource lnk_only({&lnk});
  core::CatalogService lnk_svc(&lnk_only);
  EXPECT_EQ(lnk_svc.snapshot().entries.size(), 1u);

  // Revision-stamp flow preserved: a forced rescan yields a new revision.
  const uint32_t rev1 = snap.catalog_revision;
  const auto snap2 = svc.snapshot(/*force_rescan=*/true);
  EXPECT_GT(snap2.catalog_revision, rev1);
}

TEST(CompositeCatalogSource, EmptyAndNullSourcesAreSafe) {
  core::CompositeCatalogSource empty({});
  EXPECT_TRUE(empty.scan().empty());

  FakeSource src;
  src.records = {
      makeRecord("Wordpad", "wordpad", "C:\\start\\wordpad.lnk", "start_menu",
                 10),
  };
  core::CompositeCatalogSource with_nulls({nullptr, &src, nullptr});
  EXPECT_EQ(with_nulls.scan().size(), 1u);
}