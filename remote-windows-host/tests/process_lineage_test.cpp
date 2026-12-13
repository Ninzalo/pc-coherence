// FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13 (H-FOUND): portable
// process-lineage tests — the bounded descendant-scope decision
// (core/process_lineage.hpp, fake-TREE pattern cf.
// tests/zero_frame_watchdog_test.cpp's fake clock) + the
// WindowRegistry lineage anchor fallback (anchorSessionPrimaryWindow's
// post-exact-pid passes).
//
// DEFECT this guards (live-proven 2026-12-13, stock Win11 25H2 build
// 26200, host main head 877ce24 — full DIAG transcript at
// /Users/nnzlgg/.hermes/cache/delegation/live/deleg_74232e89/task-0.log):
//   LAUNCH_RESULT state=started @04:02:03Z, session
//     aec7568e-96a9-4937-8b38-244d278daa1b, app_id app-6e46d62681892514
//     — ZERO host events for that session over ~24 min (~700 scan
//     batches);
//   2026-12-13T04:02:04Z capture.gate_rejected session=""
//     reason="session_empty" visible="true" width="1280" height="665";
//   session-1 EnumWindows probe: Notepad pid 6628 owns hwnd 0x604DE
//     rect 76,76,1356,741 (= 1280x665 exact) — the window-owner pid
//     differs from the session's activation pid (the packaged
//     broker/bootstrapper pattern; the actual pids were never logged
//     pre-fix — the launch.session + owner_pid diagnostics settle the
//     sub-reason on the next live run).
//
// Portable: no Win32 — the process tree is a FAKE map behind the
// injectable seam; events/scans are scripted (the same seam the
// Win32 adapter drives in production). The Win32 adapter
// (win32/catalog/Win32ProcessTree.cpp) is NOT RUN on macOS by design
// (the Windows runner is its compile gate).

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "core/process_lineage.hpp"
#include "core/window_registry.hpp"

using namespace remotewindows;

namespace {

// ---- fake process tree (the injectable seam) ----

// A ProcessTreeProvider over a fixed pid->parent map + a call counter
// (the per-batch caching contract: ONE snapshot per reconcile batch,
// never per window).
struct FakeTree {
  core::ProcessTreeMap map;
  int calls = 0;
  core::ProcessTreeProvider provider() {
    return [this]() {
      ++calls;
      return map;
    };
  }
};

// ---- registry helpers (the window_registry_test pattern) ----

// A full first-sight observation (what a Win32 CREATE event carries).
core::NativeWindowInfo makeInfo(const std::string& hwnd, uint32_t pid) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.pid = pid;
  i.tid = pid * 10;
  i.has_title = true;
  i.title = "T";
  i.has_class = true;
  i.window_class = "App";
  i.has_geometry = true;
  i.x = 10;
  i.y = 20;
  i.width_px = 100;
  i.height_px = 50;
  i.dpi_scale_percent = 100;
  i.has_visibility = true;
  i.visible = true;
  i.has_state = true;
  i.enabled = true;
  i.minimized = false;
  i.maximized = false;
  return i;
}

core::WindowEvent ev(core::WinEventKind k, core::NativeWindowInfo i) {
  core::WindowEvent e;
  e.kind = k;
  e.info = std::move(i);
  return e;
}

// The record for an hwnd (test convenience).
core::WindowRecord recFor(core::WindowRegistry& reg, const std::string& hwnd) {
  auto r = reg.findByHwnd(hwnd);
  EXPECT_TRUE(r.has_value());
  return r.value_or(core::WindowRecord{});
}

// Test pids: P = the activation pid, C = its direct child (the
// broker->UI pattern), G = grandchild; U/Q = an unrelated tree; Z = a
// pid with no parent entry at all.
constexpr uint32_t kP = 1000;
constexpr uint32_t kC = 1001;
constexpr uint32_t kG = 1002;
constexpr uint32_t kU = 2001;
constexpr uint32_t kQ = 2002;
constexpr uint32_t kZ = 3000;

// ===================================================================
// Pure decision: buildProcessLineageScope over a fake parent map.
// ===================================================================

TEST(ProcessLineageDecision, ConfigDefaultsPinned) {
  // The bounds are the mis-attribution guard — pin them (house pattern
  // cf. the zero-frame watchdog config-pinning test).
  core::ProcessLineageConfig cfg;
  EXPECT_EQ(cfg.max_depth, 4u);
  EXPECT_EQ(cfg.max_nodes, 64u);
  // first + node bounds keep the per-batch walk trivially bounded.
  EXPECT_LE(cfg.max_depth * cfg.max_nodes, 256u);
}

TEST(ProcessLineageDecision, EmptyMapYieldsEmptyScope) {
  const core::ProcessTreeMap empty;
  auto s = core::buildProcessLineageScope(kP, empty, {});
  EXPECT_TRUE(s.depth_of.empty());
  EXPECT_EQ(s.nodes_visited, 0u);
  EXPECT_FALSE(s.depth_capped);
  EXPECT_FALSE(s.node_capped);
}

TEST(ProcessLineageDecision, RootZeroYieldsEmptyScope) {
  // pid 0 is never a real session root (the launch flow rejects
  // pid 0 before session registration).
  const core::ProcessTreeMap m = {{kC, kP}};
  auto s = core::buildProcessLineageScope(0, m, {});
  EXPECT_TRUE(s.depth_of.empty());
}

TEST(ProcessLineageDecision, DirectChildIsDepthOneDescendant) {
  const core::ProcessTreeMap m = {{kC, kP}, {kG, kC}};
  auto s = core::buildProcessLineageScope(kP, m, {});
  ASSERT_EQ(s.depth_of.count(kC), 1u);
  EXPECT_EQ(s.depth_of.at(kC), 1u);  // direct child = depth 1
  EXPECT_EQ(s.depth_of.at(kG), 2u);
  // The root itself is NEVER in its own scope (the exact-pid path's
  // domain).
  EXPECT_EQ(s.depth_of.count(kP), 0u);
  EXPECT_FALSE(s.depth_capped);
  EXPECT_FALSE(s.node_capped);
}

TEST(ProcessLineageDecision, MultiLevelChainWithinDepth) {
  // P -> C -> G -> GG (depth 3, within the cap of 4).
  const core::ProcessTreeMap m = {{kC, kP}, {kG, kC}, {1003, kG}};
  auto s = core::buildProcessLineageScope(kP, m, {});
  EXPECT_EQ(s.depth_of.at(kC), 1u);
  EXPECT_EQ(s.depth_of.at(kG), 2u);
  EXPECT_EQ(s.depth_of.at(1003u), 3u);
  EXPECT_FALSE(s.depth_capped);
}

TEST(ProcessLineageDecision, DepthCapStopsDeepChain) {
  // A 10-deep chain hanging off the root: only depths 1-4 are in
  // scope; the cap is recorded (the census the bounds tests + cap
  // diagnostics read).
  core::ProcessTreeMap m;
  m[kP] = 0;  // the root's own parent is irrelevant
  m[101] = kP;  // the chain hangs off the root
  for (uint32_t pid = 102; pid <= 110; ++pid) m[pid] = pid - 1;
  core::ProcessLineageConfig cfg;  // max_depth = 4
  auto s = core::buildProcessLineageScope(kP, m, cfg);
  EXPECT_EQ(s.depth_of.count(101u), 1u);  // depth 1
  EXPECT_EQ(s.depth_of.count(104u), 1u);  // depth 4 (the cap)
  EXPECT_EQ(s.depth_of.count(105u), 0u);  // depth 5 — beyond the cap
  EXPECT_EQ(s.depth_of.count(110u), 0u);
  EXPECT_EQ(s.depth_of.size(), 4u);
  EXPECT_EQ(s.nodes_visited, 4u);
  EXPECT_TRUE(s.depth_capped);
  EXPECT_FALSE(s.node_capped);
}

TEST(ProcessLineageDecision, NodeCapStopsWideTree) {
  // A 100-child root: the walk stops at max_nodes (64), in pid order
  // (deterministic), and the cap is recorded. Accepted degradation:
  // the 65th+ child stays unattributed (the pre-fix gap for that
  // app) instead of an unbounded walk. Child pids start at 1001 —
  // the root pid (1000) is never its own descendant.
  core::ProcessTreeMap m;
  for (uint32_t pid = 1001; pid <= 1100; ++pid) m[pid] = kP;
  core::ProcessLineageConfig cfg;  // max_nodes = 64
  auto s = core::buildProcessLineageScope(kP, m, cfg);
  EXPECT_EQ(s.depth_of.size(), 64u);
  EXPECT_EQ(s.nodes_visited, 64u);
  EXPECT_TRUE(s.node_capped);
  EXPECT_FALSE(s.depth_capped);
  // Deterministic pid order: the first 64 pids (1001..1064) are in,
  // the rest out.
  EXPECT_EQ(s.depth_of.count(1001u), 1u);
  EXPECT_EQ(s.depth_of.count(1064u), 1u);
  EXPECT_EQ(s.depth_of.count(1065u), 0u);
  EXPECT_EQ(s.depth_of.count(1100u), 0u);
}

TEST(ProcessLineageDecision, CycleInParentMapTerminates) {
  // A reused-pid parent map can contain parent CYCLES. The visited
  // set + node cap guarantee termination regardless of map shape.
  // Root INSIDE a 3-cycle: 101 -> 102 -> 103 -> 101.
  const core::ProcessTreeMap m = {{101, 103}, {102, 101}, {103, 102}};
  auto s = core::buildProcessLineageScope(101, m, {});
  // Children of 101 = {102} (parent_of[102]=101); children of 102 =
  // {103}; children of 103 = {101} — visited, skipped. Terminates.
  EXPECT_EQ(s.depth_of.count(102u), 1u);
  EXPECT_EQ(s.depth_of.count(103u), 1u);
  EXPECT_EQ(s.depth_of.count(101u), 0u);  // the root is never in scope
  EXPECT_LE(s.nodes_visited, 64u);
}

TEST(ProcessLineageDecision, UnrelatedSubtreeExcluded) {
  // The mis-attribution guard at the decision level: a window owned
  // by an UNRELATED pid (a child of a different root) is NEVER in the
  // scope.
  const core::ProcessTreeMap m = {{kC, kP}, {kU, kQ}, {kZ, 0}};
  auto s = core::buildProcessLineageScope(kP, m, {});
  EXPECT_EQ(s.depth_of.count(kC), 1u);
  EXPECT_EQ(s.depth_of.count(kU), 0u);
  EXPECT_EQ(s.depth_of.count(kQ), 0u);
  EXPECT_EQ(s.depth_of.count(kZ), 0u);
  EXPECT_EQ(s.depth_of.size(), 1u);
}

// ===================================================================
// Registry: the lineage anchor fallback (anchorSessionPrimaryWindow).
// ===================================================================

TEST(PackagedLineageRegistry, AnchorSweepClaimsDescendantWindow) {
  // (a) THE FIX: a window owned by a CHILD of the activation pid IS
  // attributed via the per-batch anchor sweep. Pre-fix (stubbed
  // decision): the window stays unattributed forever — the live
  // 24-minute zero-event span.
  FakeTree tree;
  tree.map = {{kC, kP}};
  core::WindowRegistry reg;
  reg.setProcessTreeProvider(tree.provider());
  reg.registerSession("S1", kP);

  // The window arrives via the reconciliation scan (the production
  // recovery path) — tracked, but NOT attributable by the exact-pid
  // heuristic (the owner pid differs from the activation pid).
  reg.reconcile({makeInfo("0x100", kC)}, reg.eventSequence());
  EXPECT_TRUE(recFor(reg, "0x100").app_session_id.empty());

  // The launch flow's per-batch deterministic anchor sweep claims it.
  std::vector<core::RegistryNotification> out;
  EXPECT_TRUE(reg.anchorSessionPrimaryWindow("S1", out));

  auto rec = recFor(reg, "0x100");
  EXPECT_EQ(rec.app_session_id, "S1");
  EXPECT_EQ(static_cast<int>(rec.role), static_cast<int>(core::WindowRole::Main));

  // The claim rides a Reannounce carrying the session (the emitter /
  // share-gate path keys on it).
  bool saw_reannounce = false;
  for (const auto& n : out) {
    if (n.kind == core::RegistryNotificationKind::Reannounce &&
        n.window_id == rec.window_id && n.record.app_session_id == "S1")
      saw_reannounce = true;
  }
  EXPECT_TRUE(saw_reannounce);

  // The lineage attribution is recorded for the app layer's
  // window.lineage_attributed log (session, window, activation pid,
  // owner pid, depth — never titles), once, and the drain empties.
  auto att = reg.drainLineageAttributions();
  ASSERT_EQ(att.size(), 1u);
  EXPECT_EQ(att[0].session_id, "S1");
  EXPECT_EQ(att[0].window_id, rec.window_id);
  EXPECT_EQ(att[0].activation_pid, kP);
  EXPECT_EQ(att[0].owner_pid, kC);
  EXPECT_EQ(att[0].depth, 1u);
  EXPECT_TRUE(reg.drainLineageAttributions().empty());

  // Cardinality: the session has its anchor — the sweep is a no-op
  // afterwards (one session anchors at most its primary window).
  std::vector<core::RegistryNotification> out2;
  EXPECT_FALSE(reg.anchorSessionPrimaryWindow("S1", out2));
}

TEST(PackagedLineageRegistry, UnrelatedPidNeverAttributed) {
  // (b) THE MIS-ATTRIBUTION GUARD: a window owned by an UNRELATED pid
  // — including a same-geometry decoy — is NEVER attributed, across
  // many batches + sweeps. A mis-attributed window is worse than the
  // gap.
  FakeTree tree;
  tree.map = {{kC, kP}, {kU, kQ}};  // C is the app's child; U is not
  core::WindowRegistry reg;
  reg.setProcessTreeProvider(tree.provider());
  reg.registerSession("S1", kP);

  // Decoy windows: owned by U (and by Z, a pid with no parent entry
  // at all) — the SAME geometry every makeInfo carries (the decoy is
  // indistinguishable by shape, only by lineage).
  for (int batch = 0; batch < 3; ++batch) {
    reg.reconcile({makeInfo("0xDEAD", kU), makeInfo("0xBEEF", kZ)},
                  reg.eventSequence());
    std::vector<core::RegistryNotification> out;
    EXPECT_FALSE(reg.anchorSessionPrimaryWindow("S1", out));
    EXPECT_TRUE(out.empty());
  }
  EXPECT_TRUE(recFor(reg, "0xDEAD").app_session_id.empty());
  EXPECT_TRUE(recFor(reg, "0xBEEF").app_session_id.empty());
  EXPECT_TRUE(reg.drainLineageAttributions().empty());
}

TEST(PackagedLineageRegistry, ExactPidAnchoringUnchangedNoProvider) {
  // (d-i) The pre-fix behavior with the seam UNSET (default): the
  // exact-pid window anchors via the sweep's exact-pid passes; the
  // descendant window stays unattributed (no provider = no lineage =
  // the pre-fix behavior). The window is tracked BEFORE the session
  // registers — the pre-existing-instance case the per-batch sweep
  // exists for (a window first sighted AFTER the session registers is
  // anchored at first-sight by correlateWithSession's exact-pid
  // heuristic instead; both paths are UNCHANGED by this fix). This
  // test passes PRE- and POST-fix identically (a guard, not a fix
  // test).
  core::WindowRegistry reg;  // NO provider
  reg.reconcile({makeInfo("0x100", kP), makeInfo("0x200", kC)},
                reg.eventSequence());
  EXPECT_TRUE(recFor(reg, "0x100").app_session_id.empty());
  reg.registerSession("S1", kP);
  std::vector<core::RegistryNotification> out;
  EXPECT_TRUE(reg.anchorSessionPrimaryWindow("S1", out));
  EXPECT_EQ(recFor(reg, "0x100").app_session_id, "S1");
  EXPECT_TRUE(recFor(reg, "0x200").app_session_id.empty());
}

TEST(PackagedLineageRegistry, ExactPidWinsOverDescendant) {
  // (d-ii) With the seam SET: the exact-pid window STILL wins the
  // anchor over a descendant-owned window — the exact-pid passes run
  // before the lineage passes in every sweep, even when the descendant
  // window's hwnd sorts FIRST in the registry's iteration order
  // ("0x100" < "0x200"). Passes PRE- and POST-fix identically (the
  // exact-pid claim IS the pre-fix behavior; the lineage passes must
  // never preempt it).
  FakeTree tree;
  tree.map = {{kC, kP}};
  core::WindowRegistry reg;
  reg.setProcessTreeProvider(tree.provider());
  // Track BOTH windows before the session registers (the sweep's
  // pre-existing-instance case) so the session is anchorless when the
  // sweep runs and the exact-vs-lineage priority is what decides.
  reg.reconcile({makeInfo("0x100", kC), makeInfo("0x200", kP)},
                reg.eventSequence());
  reg.registerSession("S1", kP);
  std::vector<core::RegistryNotification> out;
  EXPECT_TRUE(reg.anchorSessionPrimaryWindow("S1", out));
  EXPECT_EQ(recFor(reg, "0x200").app_session_id, "S1");
  EXPECT_EQ(static_cast<int>(recFor(reg, "0x200").role),
            static_cast<int>(core::WindowRole::Main));
  // The descendant window is NOT stolen for the session (the session
  // has its anchor; the lineage passes require an anchorless session).
  EXPECT_TRUE(recFor(reg, "0x100").app_session_id.empty());
  // No lineage attribution happened (the exact path claimed it).
  EXPECT_TRUE(reg.drainLineageAttributions().empty());
}

TEST(PackagedLineageRegistry, NoProviderDescendantNeverAttributed) {
  // The seam is opt-in: unset (default) = the pre-fix behavior — a
  // descendant window is NEVER attributed, no matter how many batches
  // and sweeps run.
  core::WindowRegistry reg;  // NO provider
  reg.registerSession("S1", kP);
  for (int batch = 0; batch < 3; ++batch) {
    reg.reconcile({makeInfo("0x100", kC)}, reg.eventSequence());
    std::vector<core::RegistryNotification> out;
    EXPECT_FALSE(reg.anchorSessionPrimaryWindow("S1", out));
  }
  EXPECT_TRUE(recFor(reg, "0x100").app_session_id.empty());
  EXPECT_TRUE(reg.drainLineageAttributions().empty());
}

TEST(PackagedLineageRegistry, SkipRulesApplyToLineageCandidates) {
  // (e) The existing skip rules still apply to lineage candidates —
  // the sweep's 3-pass structure is inherited unchanged:
  //  - zero geometry: NEVER anchors (every pass requires a real
  //    client area);
  //  - hidden-only: anchors via the documented pass-2 fallback (the
  //    same semantics as the exact-pid path);
  //  - hidden + visible: the VISIBLE one anchors (pass 0 precedes the
  //    fallback);
  //  - cloaked-only: anchors via pass 1 (a cloaked candidate beats no
  //    anchor — the exact-pid pass semantics);
  //  - child control: NEVER anchors (surface rule).
  FakeTree tree;
  tree.map = {{kC, kP}};

  // Zero geometry + child control: never attributed.
  {
    core::WindowRegistry reg;
    reg.setProcessTreeProvider(tree.provider());
    reg.registerSession("S1", kP);
    auto unsized = makeInfo("0x0", kC);
    unsized.has_geometry = false;
    auto child = makeInfo("0xC", kC);
    child.is_child_window = true;
    reg.reconcile({unsized, child}, reg.eventSequence());
    std::vector<core::RegistryNotification> out;
    EXPECT_FALSE(reg.anchorSessionPrimaryWindow("S1", out));
    EXPECT_TRUE(recFor(reg, "0x0").app_session_id.empty());
    EXPECT_TRUE(recFor(reg, "0xC").app_session_id.empty());
  }
  // Hidden-only descendant: the documented hidden-only fallback.
  {
    core::WindowRegistry reg;
    reg.setProcessTreeProvider(tree.provider());
    reg.registerSession("S1", kP);
    auto hidden = makeInfo("0xH", kC);
    hidden.visible = false;
    reg.reconcile({hidden}, reg.eventSequence());
    std::vector<core::RegistryNotification> out;
    EXPECT_TRUE(reg.anchorSessionPrimaryWindow("S1", out));
    EXPECT_EQ(recFor(reg, "0xH").app_session_id, "S1");
  }
  // Hidden + visible descendants: the visible one anchors.
  {
    core::WindowRegistry reg;
    reg.setProcessTreeProvider(tree.provider());
    reg.registerSession("S1", kP);
    auto hidden = makeInfo("0xH", kC);
    hidden.visible = false;
    // "0xH" sorts BEFORE "0xV" — the pass structure must still take
    // the visible one (pass 0 skips the hidden candidate).
    reg.reconcile({hidden, makeInfo("0xV", kC)}, reg.eventSequence());
    std::vector<core::RegistryNotification> out;
    EXPECT_TRUE(reg.anchorSessionPrimaryWindow("S1", out));
    EXPECT_EQ(recFor(reg, "0xV").app_session_id, "S1");
    EXPECT_TRUE(recFor(reg, "0xH").app_session_id.empty());
  }
  // Cloaked-only descendant: pass 1 (a cloaked candidate beats no
  // anchor — the exact-pid pass semantics, mirrored).
  {
    core::WindowRegistry reg;
    reg.setProcessTreeProvider(tree.provider());
    reg.registerSession("S1", kP);
    auto cloaked = makeInfo("0xK", kC);
    cloaked.has_cloaked = true;
    cloaked.cloaked = true;
    reg.reconcile({cloaked}, reg.eventSequence());
    std::vector<core::RegistryNotification> out;
    EXPECT_TRUE(reg.anchorSessionPrimaryWindow("S1", out));
    EXPECT_EQ(recFor(reg, "0xK").app_session_id, "S1");
  }
}

TEST(PackagedLineageRegistry, OneWindowAttributesToAtMostOneSession) {
  // Cardinality: a window owned by a process that is a descendant of
  // TWO sessions' activation pids (a nested tree) attributes to the
  // FIRST session that claims it — the lineage passes never steal an
  // already-attributed window (not even for another session whose
  // activation pid is also an ancestor).
  FakeTree tree;
  tree.map = {{kC, kP}, {kP, 999}};  // C -> P -> 999 (nested)
  core::WindowRegistry reg;
  reg.setProcessTreeProvider(tree.provider());
  reg.registerSession("S1", kP);   // C is depth 1 of S1
  reg.registerSession("S2", 999);  // C is depth 2 of S2
  reg.reconcile({makeInfo("0x100", kC)}, reg.eventSequence());

  std::vector<core::RegistryNotification> out1;
  EXPECT_TRUE(reg.anchorSessionPrimaryWindow("S1", out1));
  EXPECT_EQ(recFor(reg, "0x100").app_session_id, "S1");

  // S2's sweep must NOT steal the window from S1.
  std::vector<core::RegistryNotification> out2;
  EXPECT_FALSE(reg.anchorSessionPrimaryWindow("S2", out2));
  EXPECT_EQ(recFor(reg, "0x100").app_session_id, "S1");
  // Exactly one attribution total.
  EXPECT_EQ(reg.drainLineageAttributions().size(), 1u);
}

TEST(PackagedLineageRegistry, ReanchorMigratesHiddenLineageAnchorToVisibleDescendant) {
  // The end-of-batch re-anchor sweep extends to lineage candidates: a
  // hidden descendant window that claimed the anchor (the documented
  // hidden-only fallback) hands over to a composited descendant window
  // exactly as a hidden exact-pid anchor does — without this, the V3
  // hidden-anchor class would resurface through the lineage path.
  FakeTree tree;
  tree.map = {{kC, kP}};
  core::WindowRegistry reg;
  reg.setProcessTreeProvider(tree.provider());
  reg.registerSession("S1", kP);

  // Phase 1: the hidden descendant is the only candidate — it anchors
  // via the pass-2 fallback.
  auto hidden = makeInfo("0xH", kC);
  hidden.visible = false;
  reg.reconcile({hidden}, reg.eventSequence());
  std::vector<core::RegistryNotification> out;
  EXPECT_TRUE(reg.anchorSessionPrimaryWindow("S1", out));
  EXPECT_EQ(recFor(reg, "0xH").app_session_id, "S1");

  // Phase 2: a visible descendant window appears (the scan carries
  // BOTH windows — a scan miss without a liveness probe removes). The
  // end-of-batch re-anchor sweep migrates the anchor: demote FIRST,
  // promote SECOND (the documented ordering).
  auto vis = makeInfo("0xV", kC);
  auto n = reg.reconcile({hidden, vis}, reg.eventSequence());

  auto recH = recFor(reg, "0xH");
  auto recV = recFor(reg, "0xV");
  EXPECT_EQ(recV.app_session_id, "S1");
  EXPECT_EQ(static_cast<int>(recV.role), static_cast<int>(core::WindowRole::Main));
  // The old anchor KEEPS its session membership; only its role changes.
  EXPECT_EQ(recH.app_session_id, "S1");
  EXPECT_NE(static_cast<int>(recH.role),
            static_cast<int>(core::WindowRole::Main));

  // Demote-then-promote ordering in the notification stream.
  int idx_demote = -1, idx_promote = -1;
  for (size_t i = 0; i < n.size(); ++i) {
    if (n[i].kind != core::RegistryNotificationKind::Reannounce) continue;
    if (n[i].window_id == recH.window_id) idx_demote = static_cast<int>(i);
    if (n[i].window_id == recV.window_id) idx_promote = static_cast<int>(i);
  }
  ASSERT_GE(idx_demote, 0);
  ASSERT_GE(idx_promote, 0);
  EXPECT_LT(idx_demote, idx_promote);
}

TEST(PackagedLineageRegistry, ProviderCalledOncePerReconcileBatch) {
  // The caching contract: ONE provider call per reconcile() batch —
  // never per window (a per-window snapshot walk is the wedge-class
  // hazard this fix's bounds exist to prevent). Event-only batches do
  // NOT refresh (they reuse the last scan's map — process lineage is
  // stable on the scan cadence; the per-batch anchor sweep + the next
  // scan guarantee convergence).
  FakeTree tree;
  tree.map = {{kC, kP}};
  core::WindowRegistry reg;
  reg.setProcessTreeProvider(tree.provider());
  reg.registerSession("S1", kP);

  reg.reconcile({makeInfo("0x1", kC), makeInfo("0x2", kP),
                 makeInfo("0x3", kZ)},
                reg.eventSequence());
  EXPECT_EQ(tree.calls, 1);

  // Event-only batches: no refresh.
  reg.applyEvent(ev(core::WinEventKind::NameChange,
                    makeInfo("0x1", kC)));
  EXPECT_EQ(tree.calls, 1);

  reg.reconcile({makeInfo("0x1", kC)}, reg.eventSequence());
  EXPECT_EQ(tree.calls, 2);
}

TEST(PackagedLineageRegistry, EventFlowConvergesAtFirstScan) {
  // A window first sighted via an EVENT batch (before any scan) is
  // not lineage-attributable yet (the map refreshes per SCAN batch);
  // the first reconcile populates the map and the very next sweep
  // attributes it — convergence within one scan cadence.
  FakeTree tree;
  tree.map = {{kC, kP}};
  core::WindowRegistry reg;
  reg.setProcessTreeProvider(tree.provider());
  reg.registerSession("S1", kP);

  reg.applyEvent(ev(core::WinEventKind::Create, makeInfo("0x100", kC)));
  std::vector<core::RegistryNotification> out;
  EXPECT_FALSE(reg.anchorSessionPrimaryWindow("S1", out));  // no map yet

  reg.reconcile({makeInfo("0x100", kC)}, reg.eventSequence());
  EXPECT_TRUE(reg.anchorSessionPrimaryWindow("S1", out));  // converged
  EXPECT_EQ(recFor(reg, "0x100").app_session_id, "S1");
}

}  // namespace