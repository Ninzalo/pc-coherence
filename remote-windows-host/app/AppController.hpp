#ifndef RWH_APP_APPCONTROLLER_HPP
#define RWH_APP_APPCONTROLLER_HPP

// Windows Host application lifecycle (H-FOUND shell + H-NET session layer):
// structured logging, signaling-server start/stop (FR-10), session
// authorization + pairing state machine over the channel (FR-13,
// RW-H-004), tray presence, and a headless --selftest smoke path for the
// build/test runner.
//
// The pairing handshake is fully wired: HELLO -> HELLO +
// PAIRING_CHALLENGE -> PAIRING (code + nonce echo) -> PAIRING_RESULT,
// then the post-pairing control exchange. RW-H-009 wires the real Win32
// catalog + launch services into the GUI app (Start Menu source,
// allow-listed ShellExecuteExW launcher, OpenProcess probe) and extends
// the selftest with a fake-backed catalog + launch exchange.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace remotewindows::app {

struct Options {
  // Listen address for the real server ("" -> 0.0.0.0, the LAN interface
  // per FR-10). The selftest always binds 127.0.0.1.
  std::string addr;
  uint16_t port = 47987;  // product signaling port (plan section 18.6)
  bool selftest = false;
  // Diagnostic: window-creation bisect (see runProbeTray).
  bool probe_tray = false;
  // HI-BOX-PAIRING-CODE-QUERY: query the running host's current
  // pairing code over the localhost-only named pipe and print it to
  // stdout (pure query-and-exit; never starts the server/tray).
  bool get_pairing_code = false;
};

struct SelftestResult {
  bool passed = false;
  std::string stage;    // "start" | "exchange" | "none" on pass
  std::string error;
  uint16_t port = 0;
  std::string reply_kind;  // last reply kind received by the test client
  std::size_t envelopes = 0;
  // RW-H-004: full-handshake report fields (machine-readable English).
  std::string pairing;    // "none" | "accepted" | "rejected"
  std::string reply_kinds;  // ';'-joined reply kinds in arrival order
  // RW-H-009: fake-backed catalog + launch exchange report fields.
  // The selftest NEVER launches a real process (in-memory fakes only).
  std::size_t catalog_entries = 0;  // entries in the received app_catalog
  std::string launch;          // "none" | "started" | "failed"
  std::string launch_unknown;  // "missed" | "rejected"
  // RW-H-014: media channel exchange (PROTOCOL §9, fake-backed).
  std::string media_handshake;         // "none" | "accepted"
  std::string media_handshake_reject;  // "none" | "rejected"
  std::string media_keyframe;          // "none" | "received" | "missing"
  std::size_t media_packets = 0;
};

class AppController {
 public:
  // GUI mode: logging + signaling server + tray icon + message loop.
  int runGui(const Options& opts);
  // Headless mode (used by the Windows build/test runner): starts the real
  // signaling server on 127.0.0.1:<port>, performs the full pairing
  // handshake with an in-process client (HELLO -> HELLO ->
  // PAIRING_CHALLENGE -> PAIRING_RESULT(accepted) -> APP_CATALOG_REQUEST
  // -> APP_CATALOG(3 fake-backed entries) -> LAUNCH_APP(started) ->
  // LAUNCH_APP(unknown_app_id)), prints a machine-readable JSON report
  // to stdout. Returns 0 on pass. The catalog/launch services are backed
  // by in-memory fakes — the selftest NEVER launches a real process.
  int runSelftest(const Options& opts);
  // Diagnostic (tray-exit investigation 2026-11-24): walk the real
  // GUI-init sequence (logger, session handler, signaling server,
  // console-control handler) and at each step register a fresh window
  // class + create a message-only window, logging ok / null:<err> to the
  // host log. Identifies which init step breaks in-process window
  // creation (a standalone probe process succeeds; TrayController::run
  // fails with GetLastError()==0). Windows-only.
  int runProbeTray(const Options& opts);
  // HI-BOX-PAIRING-CODE-QUERY: pure query-and-exit. Connects to the
  // running host's localhost-only pairing-code pipe, prints ONLY the
  // current 6-digit code to stdout, exits. NEVER starts the tray /
  // signaling / media server. On failure (host not running, no answer,
  // bad format) prints a secret-free reason to stderr and returns
  // non-zero. The code is secret material: stdout ONLY — never logged,
  // never written to a file (AGENTS rule 9).
  int runGetPairingCode(const Options& opts);
};

}  // namespace remotewindows::app

#endif
