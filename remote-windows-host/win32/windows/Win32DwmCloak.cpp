#include "win32/windows/Win32DwmCloak.hpp"

#ifdef _WIN32

namespace remotewindows::win32 {

bool DwmWindowIsCloaked(HWND hwnd) {
  if (!hwnd) return false;
  // DWMWA_CLOAKED ([get], read-only): a non-zero value is the cloak
  // state — the window is IsWindowVisible=TRUE but NOT composited
  // (WGC: 0 frames). The un-cloak path (restore + foreground
  // escalation) lives in Win32WindowControl::uncloak.
  DWORD cloaked = 0;
  const HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked,
                                           sizeof(cloaked));
  if (FAILED(hr)) return false;  // unknown = not cloaked (pre-fix semantics)
  return cloaked != 0;
}

}  // namespace remotewindows::win32

#endif  // _WIN32