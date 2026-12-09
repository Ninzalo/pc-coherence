#ifndef RWH_CORE_LAUNCH_GATE_HPP
#define RWH_CORE_LAUNCH_GATE_HPP

// HI-BOX-CATALOG-PACKAGED-APPS (#9): the PORTABLE launch-gate decision
// behind Win32Launcher::launch (FR-02, plan rule 9). Portable (no
// platform headers) so the AUMID allow-list discipline is unit-testable
// on any host; the Win32 adapter is the compile gate on the runner.
//
// Issue #9: packaged (AppX) apps were structurally invisible in the app
// catalog AND the launcher's allow-list refused every non-.lnk target,
// so a legitimate catalog-sourced packaged app could never launch.
//
// The gate is a pure decision on the catalog-resolved LaunchRequest
// (the wire carries ONLY app_id; the target + type come from a
// host-built catalog record — AGENTS rule 5: no arbitrary remote command
// execution). Verdicts:
//   PACKAGED + well-formed AUMID   -> kAllowPackagedActivation
//   any type + ".lnk" target       -> kAllowShortcut (the .lnk contract
//            is unchanged; the adapter still enforces existence +
//            allowed roots)
//   everything else                -> kDeny (type<->target consistency:
//            an AUMID under WIN32_SHORTCUT is refused, and so is any
//            non-AUMID target under PACKAGED).
//
// isWellFormedAppUserModelId is the SAME predicate PackagedAppSource
// uses to filter its enumeration — one rule, two uses, so a target the
// source would never emit can never pass the gate either.

#include <string>

#include "core/catalog_service.hpp"  // LaunchRequest

namespace remotewindows::core {

// AUMID shape: "PackageFamilyName!RelativeAppId" — exactly one '!', both
// sides non-empty, printable ASCII only, and none of the path/URI/shell
// metacharacters a forged target would need. Defense in depth: the value
// only ever reaches ActivateApplication, never a shell or the
// filesystem, but the gate stays minimal.
inline bool isWellFormedAppUserModelId(const std::string& s) {
  if (s.empty() || s.size() > 256) return false;  // generous AUMID cap
  const size_t bang = s.find('!');
  if (bang == std::string::npos) return false;          // needs a '!'
  if (bang == 0 || bang + 1 >= s.size()) return false;  // both sides non-empty
  if (s.find('!', bang + 1) != std::string::npos) return false;  // exactly one
  for (const char ch : s) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c < 0x20 || c >= 0x7f) return false;  // control / non-ASCII
    // Path separators, drive/URI colons, wildcards, and shell/URI
    // metacharacters: an AUMID is none of these. Rejecting them keeps
    // the activation surface minimal (defense in depth — the value only
    // ever reaches ActivateApplication, never a shell or the filesystem).
    if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
        c == '"' || c == '<' || c == '>' || c == '|')
      return false;
  }
  return true;
}

enum class LaunchGateVerdict {
  kDeny = 0,
  kAllowShortcut = 1,
  kAllowPackagedActivation = 2,
};

inline LaunchGateVerdict decideLaunchTarget(const LaunchRequest& req) {
  // PACKAGED requests activate ONLY via a well-formed AUMID — the shape
  // a host-built packaged catalog record carries. A path, URI, or any
  // other target under PACKAGED is refused (type<->target consistency).
  if (req.type == protocol::AppType::PACKAGED) {
    return isWellFormedAppUserModelId(req.launch_target)
               ? LaunchGateVerdict::kAllowPackagedActivation
               : LaunchGateVerdict::kDeny;
  }
  // Every other type keeps the .lnk contract (the adapter still enforces
  // existence + allowed roots — platform checks the portable gate cannot
  // make). An AUMID under WIN32_SHORTCUT/USER_ADDED is denied: the
  // allow-list is per-type, never a shape free-for-all.
  const std::string& t = req.launch_target;
  if (t.size() >= 4) {
    std::string suffix = t.substr(t.size() - 4);
    for (char& c : suffix)
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    if (suffix == ".lnk") return LaunchGateVerdict::kAllowShortcut;
  }
  return LaunchGateVerdict::kDeny;
}

}  // namespace remotewindows::core

#endif  // RWH_CORE_LAUNCH_GATE_HPP