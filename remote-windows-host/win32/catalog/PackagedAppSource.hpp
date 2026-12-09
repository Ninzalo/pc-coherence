#ifndef RWH_WIN32_CATALOG_PACKAGEDAPPSOURCE_HPP
#define RWH_WIN32_CATALOG_PACKAGEDAPPSOURCE_HPP

// HI-BOX-CATALOG-PACKAGED-APPS (#9): packaged (AppX) app catalog source
// (FR-01). WIN32-only: the shell AppsFolder via Shell.Application COM.
// Implements core::CatalogSource; unit-tested only on the Windows runner
// (NOT RUN on macOS).
//
// Issue #9: Notepad/Calculator are PACKAGED apps whose Start Menu
// presence is VIRTUAL (the shell AppsFolder), not .lnk files, so the
// .lnk-only StartMenuSource could never list them. This source
// enumerates the AppsFolder and emits one CatalogRecord per packaged
// app: display name + AUMID (launch_target), source "packaged"
// (priority 20 — wins a dedupe overlap against the start_menu source).
//
// Mechanism (chosen after measuring the alternatives on this host):
//   CoCreateInstance(CLSID_ShellApplication, IID_IShellDispatch)
//     -> IShellDispatch::NameSpace(VT_BSTR "shell:AppsFolder")
//     -> Folder::Items -> FolderItems::get_Count / Item(VARIANT(i))
//     -> FolderItem::get_Name (display name) + get_Path (the AUMID).
// SHGetKnownFolderItem(FOLDERID_AppsFolder) is NOT usable here (measured
// E_NOINTERFACE on this SDK), and the PackageManager/AppModel route
// needs the WinRT windowsapp dependency; the Shell.Application typed
// dispatch is in-box (ole32/shell32/oleaut32), needs no new dependency,
// and its Path property IS the AUMID. CLSID_ShellApplication is absent
// from every SDK header (verified 10.0.26100.0), so it is declared
// locally from the registry value (HKCR\Shell.Application\CLSID) — same
// local-declaration pattern as SLGP_LONGPATH in Win32Launcher.cpp.
//
// Only AUMID-shaped entries are emitted (core::isWellFormedAppUserModelId
// — the SAME predicate the launcher gate uses): the AppsFolder also holds
// .lnk-backed and shell-special items whose Path is a filesystem path or
// URI, and those belong to the start_menu source, not here.

#ifdef _WIN32

#include <string>
#include <vector>

#include "core/catalog_service.hpp"

namespace remotewindows::win32 {

class PackagedAppSource : public core::CatalogSource {
 public:
  std::vector<core::CatalogRecord> scan() override;
};

}  // namespace remotewindows::win32

#endif  // _WIN32

#endif  // RWH_WIN32_CATALOG_PACKAGEDAPPSOURCE_HPP