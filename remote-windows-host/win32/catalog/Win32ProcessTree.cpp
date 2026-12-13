#include "win32/catalog/Win32ProcessTree.hpp"

#ifdef _WIN32

#include "app/Win32Env.hpp"  // <windows.h> pin + SDK macro undefs
#include <tlhelp32.h>        // CreateToolhelp32Snapshot / Process32FirstW

namespace remotewindows::win32 {

core::ProcessTreeMap SnapshotProcessTree() {
  core::ProcessTreeMap map;
  // ONE snapshot enumeration per call. The registry calls this at most
  // once per reconcile() batch and caches the result, so a busy machine
  // (~hundreds of processes) pays one short walk every scan cadence —
  // never a per-window enumeration. READ-ONLY: the snapshot handle is
  // closed here; no process handles are retained and no process is
  // touched (graceful-only — no TerminateProcess / manipulation anywhere
  // in this path).
  const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) {
    // Conservative: an empty map means NO lineage attribution (the
    // exact-pid anchor path is unchanged), never a mis-attribution.
    return map;
  }
  PROCESSENTRY32W pe;
  pe.dwSize = sizeof(pe);
  if (Process32FirstW(snap, &pe)) {
    do {
      // pid 0 (System Idle) is never a real parent or a session root; a
      // process whose recorded parent is 0 is a root, not a child (it
      // contributes no edge). A reused-pid parent map can contain
      // CYCLES — the registry's bounded walk (visited set + node cap,
      // core/process_lineage.hpp) is cycle-safe regardless of map shape.
      if (pe.th32ProcessID != 0 && pe.th32ParentProcessID != 0) {
        map[pe.th32ProcessID] = pe.th32ParentProcessID;
      }
    } while (Process32NextW(snap, &pe));
  }
  CloseHandle(snap);
  return map;
}

}  // namespace remotewindows::win32

#endif  // _WIN32