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

// Extract the body of the function whose definition starts with
// `signature` (brace-matched). The pinned bodies carry no braces inside
// comments or string literals (verified at pin time — keep it that way).
// House pattern cf. capture_pipeline_test.cpp.
std::string ExtractFunctionBody(const std::string& text,
                                const std::string& signature) {
  const size_t sig = text.find(signature);
  if (sig == std::string::npos) return std::string();
  const size_t open = text.find('{', sig);
  if (open == std::string::npos) return std::string();
  int depth = 0;
  for (size_t i = open; i < text.size(); ++i) {
    if (text[i] == '{') {
      ++depth;
    } else if (text[i] == '}') {
      --depth;
      if (depth == 0) return text.substr(open + 1, i - open - 1);
    }
  }
  return std::string();
}

size_t CountOccurrences(const std::string& haystack,
                        const std::string& needle) {
  size_t n = 0;
  size_t pos = haystack.find(needle);
  while (pos != std::string::npos) {
    ++n;
    pos = haystack.find(needle, pos + needle.size());
  }
  return n;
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

  // (c) The rwh-host target EMBEDS it via the linker manifest options,
  //     scoped to the rwh-host executable target. Anchor on the actual
  //     target_link_options(rwh-host ...) CALL and assert both manifest
  //     options live inside it — searching FORWARD from the call, so a
  //     prose mention of the option names in a comment ABOVE the call
  //     cannot false-negative the scoping check.
  const std::string cmake = ReadHostSource("CMakeLists.txt");
  const size_t tlo = cmake.find("target_link_options(rwh-host");
  ASSERT_NE(tlo, std::string::npos)
      << "CMakeLists.txt has no target_link_options(rwh-host ...) call — "
      << "the manifest is not wired into the rwh-host executable target";
  const size_t call_end = cmake.find(')', tlo);
  ASSERT_NE(call_end, std::string::npos);
  const std::string call = cmake.substr(tlo, call_end - tlo + 1);
  EXPECT_NE(call.find("/MANIFEST:EMBED"), std::string::npos)
      << "the target_link_options(rwh-host ...) call lacks /MANIFEST:EMBED";
  EXPECT_NE(call.find("/MANIFESTINPUT:"), std::string::npos)
      << "the target_link_options(rwh-host ...) call lacks /MANIFESTINPUT:";
  EXPECT_NE(call.find("rwh-host.manifest"), std::string::npos)
      << "the target_link_options(rwh-host ...) call does not reference "
      << "rwh-host.manifest";
}

// ---------------------------------------------------------------------------
// Test 2 — SCOPE GUARD (passes pre-fix BY DESIGN; regression guard).
//
// The DPI declaration must live in the rwh-host EXECUTABLE target ONLY —
// NEVER leak into a rwh_win32_* / rwh_core shared library or shared header.
// The test executables compile/link those sources; a declaration there would
// change test-binary behavior on >100%-DPI runners and break the portable
// suite's fixed-box VirtualScreen assumptions (sub-plan binding scope
// constraint). This guard walks the shared source tree (core/, win32/,
// network/, media/, app/) and asserts ZERO declaration tokens. The ONLY
// legal homes of the declaration — app/resources/rwh-host.manifest (the
// executable's .manifest resource, pinned by Test 1) and the rwh-host
// target_link_options in CMakeLists.txt (.txt build wiring) — are NOT
// .cpp/.hpp/.h shared sources, so they are naturally outside this scan.
// ---------------------------------------------------------------------------
TEST(DpiAwareness, DeclarationScopedToRwhHostExecutableOnly) {
  static const char* kForbiddenTokens[] = {
      "dpiAware",               // <dpiAware> + <dpiAwareness> (substring)
      "PerMonitorV2",           // the operative declaration value
      "SetProcessDpiAwareness", // the runtime API (+ ...Context)
      "DPI_AWARENESS_CONTEXT",  // the awareness-context enum
      "RT_MANIFEST",            // the manifest resource type
      "MANIFESTINPUT",          // the linker manifest-input option
      "/MANIFEST:EMBED",        // the linker manifest-embed option
  };
  const std::filesystem::path root(RWH_TEST_HOST_SRC_DIR);
  int scanned = 0;
  for (const char* dir : {"core", "win32", "network", "media", "app"}) {
    const std::filesystem::path d = root / dir;
    if (!std::filesystem::exists(d)) continue;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(d)) {
      if (!entry.is_regular_file()) continue;
      const std::string ext = entry.path().extension().string();
      if (ext != ".cpp" && ext != ".hpp" && ext != ".h" && ext != ".hh" &&
          ext != ".cc" && ext != ".cxx" && ext != ".c")
        continue;
      ++scanned;
      const std::string rel =
          std::filesystem::relative(entry.path(), root).string();
      const std::string text = ReadHostSource(rel);
      for (const char* tok : kForbiddenTokens) {
        EXPECT_EQ(text.find(tok), std::string::npos)
            << rel << " (shared source) contains the DPI declaration token '"
            << tok << "' — the declaration must live in the rwh-host "
            << "executable target ONLY (manifest + CMake link options), never "
            << "in shared lib/header code the test executables link";
      }
    }
  }
  // Non-vacuity: the guard actually walked the shared tree (≈138 source
  // files today); the threshold catches a broken directory walk.
  EXPECT_GT(scanned, 50)
      << "the scope guard scanned only " << scanned
      << " shared source files — the directory walk is broken";
}

// ---------------------------------------------------------------------------
// Test 3 — NO-CHANGE GUARD (passes pre-fix BY DESIGN; regression guard).
//
// The DPI fix RESTORES the physical-pixel contract; it must NOT rewrite the
// math (sub-plan binding do-not-change list; D1h verified every consumer
// unaffected). These pins assert the protected surfaces are byte-stable:
// input mapping math (mapPoint / toSendInputAbsolute / logicalToPhysical),
// the VirtualScreen provider, frame-pool sizing, the encoder declared
// geometry, the resize bounds + clamp, and the P4a ack echo (a SEPARATE
// packet — must NOT be bundled here). They pass pre-fix by design (the fix
// touches none of them) and guard against future accidental edits. The
// existing behavioral tests (input_router_test, resize_service_test,
// stream_geometry_test) cover the runtime side and run in the full suite.
// ---------------------------------------------------------------------------
TEST(DpiAwareness, ProtectedGeometryContractsUnchanged) {
  // (a) Input mapping math — core/input_router.cpp (the D3 comment
  //     co-change is allowed; the MATH is frozen).
  const std::string router = ReadHostSource("core/input_router.cpp");
  const std::string l2p =
      ExtractFunctionBody(router, "int32_t logicalToPhysical(");
  ASSERT_FALSE(l2p.empty()) << "logicalToPhysical definition not found";
  EXPECT_NE(l2p.find("static_cast<double>(logical) *"), std::string::npos);
  EXPECT_NE(l2p.find("static_cast<double>(dpi_percent) / 100.0"),
            std::string::npos);
  EXPECT_NE(l2p.find("std::llround(physical)"), std::string::npos);

  const std::string tsia =
      ExtractFunctionBody(router, "int32_t toSendInputAbsolute(");
  ASSERT_FALSE(tsia.empty()) << "toSendInputAbsolute definition not found";
  EXPECT_NE(tsia.find("static_cast<double>(screen_physical_px - "
                      "vscreen_origin_px) * 65535.0 /"),
            std::string::npos);
  EXPECT_NE(tsia.find("static_cast<double>(vscreen_extent_px - 1)"),
            std::string::npos);
  EXPECT_NE(tsia.find("if (rounded > 65535) return 65535;"),
            std::string::npos);

  const std::string map =
      ExtractFunctionBody(router, "void InputRouter::mapPoint(");
  ASSERT_FALSE(map.empty()) << "mapPoint definition not found";
  EXPECT_NE(map.find("rec.x + logicalToPhysical(logical_x, "
                     "rec.dpi_scale_percent)"),
            std::string::npos);
  EXPECT_NE(map.find("rec.y + logicalToPhysical(logical_y, "
                     "rec.dpi_scale_percent)"),
            std::string::npos);
  EXPECT_NE(map.find("toSendInputAbsolute(screen_x, vs.x, vs.width)"),
            std::string::npos);
  EXPECT_NE(map.find("toSendInputAbsolute(screen_y, vs.y, vs.height)"),
            std::string::npos);

  // (b) VirtualScreen provider — app/AppController.cpp (the MATH must not
  //     change; post-fix the metrics are PHYSICAL).
  const std::string appc = ReadHostSource("app/AppController.cpp");
  EXPECT_EQ(CountOccurrences(appc, "vs.x = GetSystemMetrics(SM_XVIRTUALSCREEN);"),
            1u);
  EXPECT_EQ(CountOccurrences(appc, "vs.y = GetSystemMetrics(SM_YVIRTUALSCREEN);"),
            1u);
  EXPECT_EQ(
      CountOccurrences(appc, "vs.width = GetSystemMetrics(SM_CXVIRTUALSCREEN);"),
      1u);
  EXPECT_EQ(
      CountOccurrences(appc, "vs.height = GetSystemMetrics(SM_CYVIRTUALSCREEN);"),
      1u);
  EXPECT_NE(appc.find("if (vs.width <= 0 || vs.height <= 0)"),
            std::string::npos);

  // (c) Frame-pool sizing — win32/capture/WgcCaptureSource.cpp.
  const std::string wgc = ReadHostSource("win32/capture/WgcCaptureSource.cpp");
  EXPECT_NE(wgc.find("SizeInt32 maxDim{static_cast<int32_t>(s.max_w),"),
            std::string::npos);
  EXPECT_NE(wgc.find(
                "s.pool = Direct3D11CaptureFramePool::CreateFreeThreaded("),
            std::string::npos);
  EXPECT_NE(wgc.find("surface->max_w = req.width_px;"), std::string::npos);
  EXPECT_NE(wgc.find("surface->max_h = req.height_px;"), std::string::npos);

  // (d) Encoder declared geometry — core/capture_session_manager.cpp.
  const std::string csm = ReadHostSource("core/capture_session_manager.cpp");
  EXPECT_NE(csm.find(
                "enc->start(record.width_px, record.height_px, cfg.fps_hint)"),
            std::string::npos);

  // (e) Resize bounds / clamp + the P4a ack echo — core/resize_service.cpp
  //     /.hpp (the ack echo stays a SEPARATE packet; pinning it here keeps
  //     it from being bundled into this fix silently).
  const std::string rs = ReadHostSource("core/resize_service.cpp");
  EXPECT_NE(rs.find("std::clamp(req.client_width_px, min_w, max_w)"),
            std::string::npos);
  EXPECT_NE(rs.find("std::clamp(req.client_height_px, min_h, max_h)"),
            std::string::npos);
  EXPECT_NE(rs.find("r.actual_width_px = w;"), std::string::npos);
  EXPECT_NE(rs.find("r.actual_height_px = h;"), std::string::npos);
  const std::string rsh = ReadHostSource("core/resize_service.hpp");
  EXPECT_NE(rsh.find("floor_min_width_px(64)"), std::string::npos);
  EXPECT_NE(rsh.find("ceiling_max_width_px(38400)"), std::string::npos);
}