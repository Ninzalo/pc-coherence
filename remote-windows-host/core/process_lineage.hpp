#ifndef RWH_CORE_PROCESS_LINEAGE_HPP
#define RWH_CORE_PROCESS_LINEAGE_HPP

// FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13 (H-FOUND): portable
// process-lineage decision for packaged-app (AppX/UWP) window
// attribution — the house pattern of core/zero_frame_watchdog.hpp +
// core/power_privilege_decision.hpp: pure injected-fact arithmetic,
// deterministic, fake-testable on any host, NO platform calls. The
// Win32 adapter (win32/catalog/Win32ProcessTree.cpp) is a thin raw
// fact collector (CreateToolhelp32Snapshot pid->parent map) behind
// the injectable seam; it is NOT RUN on macOS by design (the Windows
// runner is its compile gate).
//
// DEFECT (live-proven 2026-12-13, stock Win11 25H2 build 26200): a
// packaged Notepad launched via IApplicationActivationManager::
// ActivateApplication ends its window NEVER attributed to the launch
// session — the session registers primary_pid = the ACTIVATION pid,
// but the WINDOW-OWNER pid differs (broker/bootstrapper pattern; the
// 24-minute zero-event span over ~700 scan batches proves the
// exact-pid anchor heuristic could never match). The window is
// rejected at the share gate with the stable token "session_empty"
// and the client sees an 'app closed with errors'-class behavior.
//
// The decision: a window owned by a bounded DESCENDANT process of the
// session's activation pid may anchor the session by LINEAGE evidence
// (activation target -> child/UI process pattern). This is NOT the
// PID-only correlation ADR-0006 forbids: the evidence is the process
// TREE relation (descendant of the activation target within bounded
// depth/node count), and attribution still requires the registry's
// existing IndependentTopLevel + non-zero-geometry + visibility/skip
// rules to hold for the descendant-owned window. A mis-attributed
// window is worse than the gap — the bounds and the anchor-only
// scope (anchorless sessions only, one anchor per session) are the
// guard.

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <vector>

namespace remotewindows::core {

// Process-tree map: pid -> parent pid. 0 = no parent / root / unknown
// (the Win32 snapshot reports th32ParentProcessID; pid 0 is the System
// Idle Process and is never a real parent or a session root).
using ProcessTreeMap = std::map<uint32_t, uint32_t>;

// The injectable process-tree seam. Returns a fresh pid->parent
// snapshot. The Win32 adapter implements it with ONE
// CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS) enumeration (no
// handles retained, no process manipulation — read-only). Portable
// tests inject a fake map.
//
// CONTRACT (same class as WindowRegistry::setLivenessProbe): the
// provider runs UNDER the registry mutex, inside reconcile() — it
// must be cheap (one process enumeration; no message sends), must not
// throw, and must NOT call back into the registry. The registry calls
// it AT MOST ONCE PER reconcile() BATCH and caches the map: the
// per-window lineage check is a bounded in-memory lookup, never a
// process enumeration (a per-window snapshot walk is a wedge-class
// hazard).
using ProcessTreeProvider = std::function<ProcessTreeMap()>;

// Bounds for the descendant-scope walk. BOTH are hard work bounds:
// a runaway tree walk per scan batch is a wedge-class hazard, and a
// reused-pid parent map can contain parent CYCLES (a pid reused
// while its recorded parent is still alive) — the visited set plus
// the node cap guarantee termination regardless of map shape.
struct ProcessLineageConfig {
  // Max BFS depth (generations below the activation pid). A direct
  // child is depth 1. The packaged-activation pattern is
  // activation target -> (planner/broker) -> UI process = depth 1-2;
  // 4 allows two intermediate hops with margin. Deeper chains are not
  // the activation pattern and would widen the mis-attribution
  // surface. The 2026-12-13 sub-reason (broker vs. pre-existing
  // instance vs. activation-semantics change) is UNPROVEN — the
  // launch.session + owner_pid diagnostics settle it on the next
  // live run; depth 4 is the bounded hypothesis.
  uint32_t max_depth = 4;
  // Hard cap on descendants visited per scope build (the scope is
  // built at most once per session per batch). A packaged app's
  // process tree (broker + UI + helpers) is typically < 10 nodes; 64
  // gives ~6x margin. A pathological wide tree (a browser: 50+
  // children) stops at the cap — accepted degradation: deeper
  // descendants stay unattributed (the pre-fix gap for that app)
  // instead of an unbounded walk.
  uint32_t max_nodes = 64;
};

// The bounded descendant scope of one activation pid.
struct ProcessLineageScope {
  // Descendant pid -> depth (1 = direct child of the root). The root
  // itself is NEVER included (a window owned by the activation pid is
  // the EXACT-pid case — the registry's pre-existing anchor heuristic
  // owns that path; lineage is the fallback for everything else).
  std::map<uint32_t, uint32_t> depth_of;
  // Descendants visited (== depth_of.size(); census for the bounds
  // tests + the cap logging).
  uint32_t nodes_visited = 0;
  // Census flags: the walk stopped at a bound before exhausting the
  // tree. A capped scope still attributes everything it found — the
  // flags record WHY the scope may be incomplete (diagnostics: a cap
  // hit on a launch whose window stayed unattributed localizes the
  // bound as the cause).
  bool depth_capped = false;
  bool node_capped = false;
};

// Build the bounded descendant scope of `root_pid` over `parent_of`.
// Pure function — deterministic (the children map is built in pid
// order; the walk is breadth-first, level order), cycle-safe (visited
// set + node cap), no platform calls. root_pid == 0 yields an empty
// scope (pid 0 is never a real session root; the launch flow rejects
// pid 0 before session registration).
inline ProcessLineageScope buildProcessLineageScope(
    uint32_t root_pid, const ProcessTreeMap& parent_of,
    const ProcessLineageConfig& cfg) {
  ProcessLineageScope scope;
  if (root_pid == 0) return scope;

  // Children adjacency, built in pid order (std::map iteration is pid
  // ordered, so each children vector is sorted) — the determinism the
  // node-cap test pins (the first max_nodes children in pid order win).
  std::map<uint32_t, std::vector<uint32_t>> children;
  for (const auto& [pid, parent] : parent_of) {
    if (parent != 0) children[parent].push_back(pid);
  }

  // Cycle safety: a reused-pid parent map can contain parent CYCLES
  // (a pid reused while its recorded parent is still alive). The
  // visited set makes every node enterable once; the node cap bounds
  // the walk regardless of map shape. The root is seeded visited — it
  // is NEVER a descendant of itself (a window owned by the activation
  // pid is the exact-pid case, not the lineage case).
  std::set<uint32_t> visited;
  visited.insert(root_pid);
  std::vector<uint32_t> frontier;
  frontier.push_back(root_pid);
  uint32_t depth = 0;

  while (!frontier.empty()) {
    // Depth bound: stop BEFORE descending past max_depth. A non-empty
    // frontier here means the tree continued past the bound — record
    // the cap (the scope still attributes everything it found).
    if (depth >= cfg.max_depth) {
      scope.depth_capped = true;
      break;
    }
    ++depth;
    std::vector<uint32_t> next;
    for (uint32_t pid : frontier) {
      auto cit = children.find(pid);
      if (cit == children.end()) continue;
      for (uint32_t child : cit->second) {
        // Node bound: stop at max_nodes descendants per scope build
        // (the scope is built at most once per session per batch).
        if (scope.depth_of.size() >= cfg.max_nodes) {
          scope.node_capped = true;
          break;
        }
        if (!visited.insert(child).second) continue;  // cycle / seen
        scope.depth_of[child] = depth;
        ++scope.nodes_visited;
        next.push_back(child);
      }
      if (scope.node_capped) break;
    }
    if (scope.node_capped) break;
    frontier.swap(next);
  }
  return scope;
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_PROCESS_LINEAGE_HPP