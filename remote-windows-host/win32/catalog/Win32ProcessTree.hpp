#ifndef RWH_WIN32_CATALOG_WIN32PROCESSTREE_HPP
#define RWH_WIN32_CATALOG_WIN32PROCESSTREE_HPP

// FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13 (H-CATALOG): the Win32
// process-tree FACT COLLECTOR behind the portable core::ProcessTreeProvider
// seam (core/process_lineage.hpp). WIN32-only: ONE
// CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS) enumeration. Unit-tested
// only via the portable fake-tree suite (tests/process_lineage_test.cpp);
// this adapter is NOT RUN on macOS by design (the Windows runner is its
// compile gate — house rule).
//
// Why it exists (the defect): a packaged (AppX) app launched via
// IApplicationActivationManager::ActivateApplication registers the session
// with the ACTIVATION pid, but on Win11 25H2 the visible window is owned
// by a CHILD (broker/bootstrapper) process — the exact-pid anchor
// heuristic could never match, so the window was rejected at the share
// gate with "session_empty" for ~24 minutes (~700 scan batches; live
// evidence 2026-12-13: Notepad window-owner pid 6628 vs the session's
// activation pid). This collector feeds the registry's bounded
// descendant-scope lineage fallback: a window owned by a bounded
// DESCENDANT of the activation pid may anchor the session by LINEAGE
// evidence (NOT the PID-only correlation ADR-0006 forbids).
//
// Ownership: win32/catalog/ (H-CATALOG per the AGENTS.md table) — the
// process tree is a LAUNCH-domain fact (the activation pid is the scope
// root; the tree exists because a packaged launch produced a broker pid),
// the same domain as Win32Launcher / Win32ProcessProbe /
// Win32ProcessWaiter. It is consumed by core/window_registry (H-FOUND)
// through the portable seam; the platform collector and the portable
// decision stay cleanly split.

#ifdef _WIN32

#include <cstdint>
#include <map>

#include "core/process_lineage.hpp"

namespace remotewindows::win32 {

// SnapshotProcessTree(): a fresh pid -> parent pid snapshot. ONE
// CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS) enumeration + a
// Process32FirstW/Process32NextW walk. READ-ONLY: no process handles
// retained, no message sends, no process manipulation (graceful-only).
// Returns an EMPTY map on snapshot failure — conservative: an empty map
// means NO lineage attribution (the exact-pid path is unchanged), never
// a mis-attribution. pid 0 (System Idle) is never recorded as a parent
// or a child. The registry calls this AT MOST ONCE PER reconcile() batch
// (the map is cached; the per-window lineage check is a bounded
// in-memory lookup — never a per-window enumeration; the wedge-hazard
// bound).
core::ProcessTreeMap SnapshotProcessTree();

}  // namespace remotewindows::win32

#endif  // _WIN32

#endif  // RWH_WIN32_CATALOG_WIN32PROCESSTREE_HPP