
// Windows Host entry point (H-FOUND, plan section 4.1).
//
//   rwh-host [--port N] [--addr A]
//     GUI mode: tray icon + LAN signaling server (default port 47987).
//   rwh-host --selftest [--port N]
//     Headless smoke test for the build/test runner: real server on
//     127.0.0.1 + real in-process HELLO/pairing-challenge exchange,
//     machine-readable JSON report on stdout. Exit 0 on pass.
//   rwh-host --get-pairing-code
//     Query mode (HI-BOX-PAIRING-CODE-QUERY): connect to the running
//     host's localhost-only pairing-code pipe, print ONLY the 6-digit
//     code to stdout, exit. Never starts the tray/signaling/media
//     server. The code is secret material: stdout ONLY — never logged,
//     never written to a file (AGENTS rule 9). Exit non-zero with a
//     secret-free stderr reason if the host is not running.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "app/AppController.hpp"

namespace {
void printUsage() {
  std::fprintf(stderr,
               "usage: rwh-host [--port N] [--addr A] | "
               "rwh-host --selftest [--port N] | "
               "rwh-host --get-pairing-code\n");
}
}  // namespace

int main(int argc, char** argv) {
  remotewindows::app::Options opts;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--port" && i + 1 < argc) {
      opts.port = (uint16_t)std::strtoul(argv[++i], nullptr, 10);
    } else if (a == "--addr" && i + 1 < argc) {
      opts.addr = argv[++i];
    } else if (a == "--selftest") {
      opts.selftest = true;
    } else if (a == "--probe-tray") {
      opts.probe_tray = true;
    } else if (a == "--get-pairing-code") {
      opts.get_pairing_code = true;
    } else {
      printUsage();
      return 2;
    }
  }
  remotewindows::app::AppController controller;
  return opts.selftest          ? controller.runSelftest(opts)
         : opts.probe_tray      ? controller.runProbeTray(opts)
         : opts.get_pairing_code ? controller.runGetPairingCode(opts)
                                 : controller.runGui(opts);
}
