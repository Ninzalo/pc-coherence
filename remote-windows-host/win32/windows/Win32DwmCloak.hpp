#ifndef RWH_WIN32_WINDOWS_WIN32DWMCLOAK_HPP
#define RWH_WIN32_WINDOWS_WIN32DWMCLOAK_HPP

// HI-BOX-WGC-CLOAK-FIX (H-WINDOWS): the DWM cloak-state query shared
// by the window source (the record's cloak derivation) and the window
// control (un-cloak on share). A DWM-cloaked window reports
// IsWindowVisible()=TRUE but is NOT composited — WGC delivers 0 frames
// against it (the arrived=0 defect: a remotely-launched window was
// anchored cloaked and stayed blank). INTERNAL capture-composition
// fact — never crosses the wire (no protocol field).
//
// WIN32 ONLY (rwh_win32_windows; NOT RUN on macOS by design —
// AGENTS.md).

#ifdef _WIN32

// Win32 environment FIRST (pins Win10, undefs colliding SDK macros),
// THEN dwmapi.h (DwmGetWindowAttribute / DWMWA_CLOAKED) — the same
// include-order rule Win32WindowSource.cpp documents for Win32Env.
#include "app/Win32Env.hpp"
#include <dwmapi.h>

namespace remotewindows::win32 {

// True when the window's DWM cloak state is non-zero (DWMWA_CLOAKED).
// Query failure (DWM unavailable / invalid handle) returns FALSE —
// unknown is treated as NOT cloaked (the pre-fix semantics): a DWM
// hiccup must never make every window look cloaked and poison anchor
// selection. DWMWA_CLOAKED is DECLARED by this SDK's <dwmapi.h>
// (verified byte-level on the runner 2026-12-11: "[get] Gets the
// cloaked state of the window") — the symbol is used directly, no
// local value pin. The call is a non-blocking attribute read (it sends
// NO messages to the window's owner thread — not the wedge class the
// bounded title read defends against).
bool DwmWindowIsCloaked(HWND hwnd);

}  // namespace remotewindows::win32

#endif  // _WIN32
#endif  // RWH_WIN32_WINDOWS_WIN32DWMCLOAK_HPP