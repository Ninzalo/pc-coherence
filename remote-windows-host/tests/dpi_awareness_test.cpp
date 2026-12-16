// DPI-AWARENESS FIX (host): source-shape pins for the Per-Monitor v2
// application manifest embedded into the rwh-host EXECUTABLE.
//
// Defect class (D1b/D1d/D1h, 2026-12-16): the Windows Host process is
// DPI-UNAWARE — no manifest, no SetProcessDpiAwareness, en-US.rc is
// STRINGTABLE-only. On a >100% display GetWindowRect / GetSystemMetrics
// return DPI-VIRTUALIZED LOGICAL values, violating the physical-pixel
// contracts the capture/input/resize paths already specify: the WGC pool
// clamps delivered surfaces to the logical max (the Notepad/Calculator
// crop), toSendInputAbsolute normalizes a physical numerator by a
// virtualized-logical VirtualScreen extent (mouse lands ~1.5x off), and
// SetWindowPos virtualizes the resize (a tautological no-op). Real DPI
// virtualization is NOT runtime-reproducible portably (it needs the
// >100%-DPI device), so per the house TDD method (pc-coherence skill) the
// discriminator is a SOURCE-SHAPE PIN that reads the production text —
// cf. the P1 pins in capture_pipeline_test.cpp. The REAL acceptance is
// on-device (the batched PC cycle); these pins guard the declaration's
// presence + scope, not its runtime effect.
//
// Suite: DpiAwareness
//   RwhHostEmbedsPerMonitorV2Manifest        — Test 1, the discriminator
//   DeclarationScopedToRwhHostExecutableOnly — Test 2, scope guard
//   ProtectedGeometryContractsUnchanged      — Test 3, no-change guard

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

// Read a whole text file from the remote-windows-host tree root
// (RWH_TEST_HOST_SRC_DIR, set in tests/CMakeLists.txt — house pattern cf.
// capture_pipeline_test.cpp / tray_status_format_test.cpp).
std::string ReadHostSource(const std::string& rel_path) {
  const std::string path = std::string(RWH_TEST_HOST_SRC_DIR) + "/" + rel_path;
  std::ifstream f(path);
  EXPECT_TRUE(f.good()) << "cannot open " << path;
  if (!f.good()) return std::string();
  return std::string((std::istreambuf_iterator<char>(f)),
                     std::istreambuf_iterator<char>());
}

}  // namespace

// ---------------------------------------------------------------------------
// Test 1 — SOURCE-SHAPE PIN (the discriminator; FAILS pre-fix).
//
// The rwh-host executable must embed an application manifest declaring
// Per-Monitor v2 DPI awareness (plus the dpiAware true fallback for
// pre-Anniversary-Update loaders). Pre-fix NO manifest exists, so this pin
// FAILS for the right reason — the process is DPI-unaware and the
// physical-pixel geometry contract is broken. The integrator's behavioral
// partial revert (remove the /MANIFEST:EMBED link option, keep the manifest
// file so the suite still compiles) flips this pin RED again.
// ---------------------------------------------------------------------------
TEST(DpiAwareness, RwhHostEmbedsPerMonitorV2Manifest) {
  // (a) The manifest FILE exists ...
  const std::string manifest_rel = "app/resources/rwh-host.manifest";
  const std::filesystem::path manifest_path =
      std::filesystem::path(RWH_TEST_HOST_SRC_DIR) / manifest_rel;
  ASSERT_TRUE(std::filesystem::exists(manifest_path))
      << "the rwh-host executable embeds NO application manifest ("
      << manifest_path.string() << " not found): the process is DPI-unaware, "
      << "so GetWindowRect/GetSystemMetrics return DPI-virtualized LOGICAL "
      << "values and the physical-pixel geometry contract is broken (mouse "
      << "landing, announce/crop sizing, resize — D1b/D1d/D1h)";

  // (b) ... and declares Per-Monitor v2 + the dpiAware true fallback.
  const std::string manifest = ReadHostSource(manifest_rel);
  EXPECT_NE(manifest.find("<assembly"), std::string::npos)
      << "manifest lacks the <assembly root element";
  EXPECT_NE(manifest.find("manifestVersion=\"1.0\""), std::string::npos)
      << "manifest lacks manifestVersion=\"1.0\"";
  EXPECT_NE(manifest.find("PerMonitorV2"), std::string::npos)
      << "manifest lacks the PerMonitorV2 dpiAwareness declaration";
  EXPECT_NE(manifest.find("schemas.microsoft.com/SMI/2016/WindowsSettings"),
            std::string::npos)
      << "manifest lacks the SMI/2016 WindowsSettings namespace (the "
      << "dpiAwareness element's namespace)";
  EXPECT_NE(manifest.find(">true</dpiAware>"), std::string::npos)
      << "manifest lacks the dpiAware true fallback (for pre-"
      << "Anniversary-Update loaders)";
  EXPECT_NE(manifest.find("schemas.microsoft.com/SMI/2005/WindowsSettings"),
            std::string::npos)
      << "manifest lacks the SMI/2005 WindowsSettings namespace (the "
      << "dpiAware element's namespace)";

  // (c) The rwh-host target EMBEDS it via the linker manifest options.
  const std::string cmake = ReadHostSource("CMakeLists.txt");
  EXPECT_NE(cmake.find("/MANIFEST:EMBED"), std::string::npos)
      << "CMakeLists.txt does not embed a manifest into rwh-host (no "
      << "/MANIFEST:EMBED link option)";
  EXPECT_NE(cmake.find("/MANIFESTINPUT:"), std::string::npos)
      << "CMakeLists.txt does not feed a manifest to rwh-host (no "
      << "/MANIFESTINPUT link option)";
  EXPECT_NE(cmake.find("rwh-host.manifest"), std::string::npos)
      << "CMakeLists.txt does not reference rwh-host.manifest";
  // The manifest options must be scoped to the rwh-host target.
  const size_t embed_pos = cmake.find("/MANIFEST:EMBED");
  ASSERT_NE(embed_pos, std::string::npos);
  const size_t tlo = cmake.rfind("target_link_options(", embed_pos);
  ASSERT_NE(tlo, std::string::npos)
      << "/MANIFEST:EMBED is not inside a target_link_options(...) call";
  const std::string ctx = cmake.substr(tlo, 60);
  EXPECT_NE(ctx.find("rwh-host"), std::string::npos)
      << "the manifest is not scoped to the rwh-host executable target";
}