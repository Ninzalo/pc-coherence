# Windows Host — Release Notes

## v0.1.0 (MVP)

**Scope.** The Windows Host is a LAN remote-desktop host for a Windows 11
Pro PC, run in the interactive user session (tray app). It discovers and
launches applications from a Start-Menu catalog (allow-listed
`ShellExecuteExW` launcher), tracks main and auxiliary windows
(SetWinEventHook + reconciliation scan), captures and encodes window
video (Windows.Graphics.Capture → in-box Media Foundation H.264
encoder), streams it to paired macOS Clients over the PROTOCOL §9 media
channel (TCP 47988, AES-256-GCM, keyframe-first), receives mouse/keyboard
input (SendInput to the focused window), handles window actions
(activate/minimize/restore/stop_streaming/request_close with safe-close
semantics), per-window resize (size-only, never moves the window),
per-window frame-rate targets, and typed SLEEP/SHUTDOWN power actions
behind the SE_SHUTDOWN_NAME gate — all gated by a one-time-code pairing
(PROTOCOL §6: an unpaired client can do nothing). The macOS peer is the
macOS Client (sibling tree `remote-windows-client/`; its packaging is a
separate release half).

**Protocol.** PROTOCOL contract **v0.1.0** — canonical schema
`protocol/remote_windows.proto`, sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
(verified at release; the Client holds a pinned, checksum-verified
snapshot). No protocol change in this release.

**Build configuration.** The product release configuration is
**RelWithDebInfo** — the pinned runner invocation
(`cmake -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
-DCMAKE_MAKE_PROGRAM=C:/Programs/ninja/ninja.exe`) is what the release
runner builds, and the staged `rwh-host.exe` is the RelWithDebInfo
binary. (RelWithDebInfo = full optimizations + debug info; it is the
configured product release config for this project — plan §11 builds the
Host in Debug and Release, and the runner pins RelWithDebInfo as the
release build. Recorded here honestly: this is NOT a bare
`CMAKE_BUILD_TYPE=Release` binary.)

**Build commands (exact).**

Portable core + network (any C++20 toolchain, e.g. the Mac mini):

```
cmake -S remote-windows-host -B remote-windows-host/build
cmake --build remote-windows-host/build -j
ctest --test-dir remote-windows-host/build --output-on-failure
```

Windows (MSVC + Windows SDK — the only environment for the full app; the
pinned runner on DESKTOP-PC, repo
`remote-windows-host/tools/windows-runner.sh` →
`C:\rwh\rwh-runner.ps1`, allow-listed actions only):

```
remote-windows-host/tools/windows-runner.sh build         # configure + build (RelWithDebInfo)
remote-windows-host/tools/windows-runner.sh unit-tests    # ctest full suite
remote-windows-host/tools/windows-runner.sh selftest      # rwh-host.exe --selftest
remote-windows-host/tools/windows-runner.sh package       # stage release artifact + SHA256 manifest
```

Toolchain on DESKTOP-PC (from the runner `status` report at the
release-verification SHA):

```
TOOLCHAIN_PLACEHOLDER
```

**Artifact manifest.** The `package` action stages exactly these files
into `C:\rwh\release\<40-hex-sha>\` (nothing else) and emits a
machine-readable `RWH artifact=<name> sha256=<hash>` line for each (the
full verbatim report is quoted in `docs/STATUS.md`, RW-H-024 entry):

| File | SHA256 |
|---|---|
| rwh-host.exe | EXE_SHA256_PLACEHOLDER |
| README.md | 2b7efc22ccd7c23e49199759cbbe1c0474e872ac816c4fbe516dfdeb4bf6d0a5 |
| SECURITY.md | cc1bd83b920138a18be70c9457abf1297311c885754546c6a049356108920b45 |
| TROUBLESHOOTING.md | 3a8414838d7bbf5eb0168ef8387cd44314331e83e74ebac691c9f51554f46de1 |
| RELEASE_NOTES.md | (this file — self-hash is not embeddable; see the runner `RWH artifact=RELEASE_NOTES.md sha256=…` line in `docs/STATUS.md`) |

Release-verification SHA (task branch checked out on the runner,
`git rev-parse HEAD` confirmed): `RELEASE_SHA_PLACEHOLDER` (branch
`agent/H-FOUND/RW-H-024`).

**Ports / network posture.** LAN-only. TCP **47987** = signaling +
control (pairing-gated), TCP **47988** = encrypted media (AES-256-GCM).
No internet dependency on the start/pair/stream path (no DNS, no HTTP,
no telemetry, no update checks — the Host is a pure TCP server and never
dials out). Recommended firewall rule: allow inbound 47987/47988 from
private/LAN ranges only (10/8, 172.16/12, 192.168/16), default-deny
elsewhere — see `SECURITY.md`.

**Known limitations (honest, v0.1.0 MVP).**

- **Real WGC-capture E2E is NOT verified headless** — WGC consent is a
  one-time USER action at the PC (per-image, session-0-incompatible; see
  `TROUBLESHOOTING.md` §4). Live capture → H.264 → §9 media → VideoToolbox
  decode → display over the real LAN is a HUMAN-gated acceptance item
  (this is the source of any real-world FPS/latency figures).
- **Multi-window display verification is HUMAN-gated** — z-order, dialogs
  above parents, modality, and DPI-aware geometry on a real macOS display
  have not been visually accepted.
- **Real sleep/shutdown is NOT run** — the typed SLEEP/SHUTDOWN path is
  unit-verified (mock executor; the real OS action is behind the
  SE_SHUTDOWN_NAME gate and a separate HUMAN-gated acceptance item).
- **Named-app launch acceptance is HUMAN-gated** — launching a real Start
  Menu app, verifying it runs, its windows are captured/shared, and
  dismissal works.
- **MacBook Client compatibility smoke is NOT run** — the MacBook is the
  Client's secondary supported target (Mac mini is primary); pending a
  separate smoke.
- The **signaling/control channel (47987) is plaintext** (pairing
  handshake HMAC-authenticated, media AES-256-GCM; TLS upgrade of 47987
  is the documented next hardening step — `SECURITY.md`, ADR-0001).
- No code signing / notarization in this MVP release.
