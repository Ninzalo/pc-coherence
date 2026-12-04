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
release-verification SHA, plus the pinned VS toolchain):

```
RWH host=DESKTOP-PC
RWH cmake=cmake version 4.5.1
RWH ninja=1.13.2
RWH git=git version 2.54.0.windows.1
```

(Windows compiler: VS Build Tools 2026 18.8, MSVC 14.51, Windows SDK
10.0.26100.0 — the runner's pinned toolchain; the runner imports the
VS x64 dev environment per run via VsDevCmd.)

**Artifact manifest.** The `package` action stages exactly these files
into `C:\rwh\release\<40-hex-sha>\` (nothing else) and emits a
machine-readable `RWH artifact=<name> sha256=<hash>` line for each (the
full verbatim report is quoted in `docs/STATUS.md`, RW-H-024 entry).
The SHA256 values below are of the STAGED files as reported by the
runner (the Windows checkout stages CRLF line endings for the docs);
the runner's per-file `RWH artifact=...` lines are the canonical
machine-readable manifest (plan §18.5).

| File | SHA256 (staged, per runner `package` report) |
|---|---|
| rwh-host.exe | 66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be |
| README.md | 29088ef8d50dd7553a3cb99380d8b04b89bab8998c7be3501411068f85ec9dbf |
| SECURITY.md | 98e8b702f7a83eb491e82a7ff24805cdcf21f97a4d7f82cddcb3c270af5bb680 |
| TROUBLESHOOTING.md | a208d3ba7af41978fdcc9d8f2e3e5038c568829dc0bdbef954518255de1e1e65 |
| RELEASE_NOTES.md | 01ee86ac9644de0828aed00ee006b6a84d90d1b035484ff6e1d755aeb7f5f4fe (the staged `6b9e7db` snapshot of this file; this file was further updated by the 2026-12-04 closeout — see the addendum below) |

Note: the exe image rotated at the FLAKE-CAP merge (`9364cf3`,
production C++ change in `core/capture_session_manager.*`) — the
`14a58c8`-era staged builds were byte-identical
`da06e4987551dab86bdf54cfa091304b931e8f1dbdcd188c193db99b2de0e60e`,
recorded in `docs/STATUS.md` (RW-H-024/025) — and AGAIN at the
HI-BOX-VIDEO-FIX merge (production C++ change in
`core/capture_session_manager.*` + `win32/capture/WgcCaptureSource.*`):
the `29a7a07`-staged image was `dec3167d…` (historical record), the
CURRENT (2026-12-04) staged artifact is the
`C:\rwh\release\6b9e7dba0276f3de8edeced6f495a30ff389ad2f` package —
exe sha256 `66f6aeca…` above, re-verified on disk via `Get-FileHash`
on 2026-12-04 (evidence in `docs/STATUS.md`, the closeout entry).
The doc-file hashes above hold at BOTH the `29a7a07` and `6b9e7db`
stagings (only the exe rotated between them).

Release-verification SHA: `14a58c8fbc9d6556fa22101c230cf44f16cb5caa`
(branch `agent/H-FOUND/RW-H-024`, checked out on the runner with
`git rev-parse HEAD` confirmed) — at this SHA the full allow-listed
sequence `build` → `unit-tests` → `selftest` → `package` is green
(evidence in `docs/STATUS.md`, RW-H-024 entry). A docs-only follow-up
commit (this notes file's final values + STATUS evidence) re-verified
the staged `rwh-host.exe` byte-identical via a `package` re-run at the
final branch head.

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

## Post-v0.1.0 — human-in-the-box fixes (2026-12-03/04, MERGED to main)

The first real-hardware run (2026-12-03/04, DESKTOP-PC ↔ Mac mini)
surfaced three in-box defects; all three are fixed and MERGED (full
evidence in each tree's `docs/STATUS.md`):

- **HI-BOX-UI-FIX @ `b2ef690a38c07829d7059487bffcdf0dd146a46f`**
  (Client): main-window content now scrolls in an `NSScrollView`
  (the Applications catalog was below the fold, unreachable) + the
  media status label refreshes when the media channel opens.
- **HI-BOX-VIDEO-FIX @ `6b9e7dba0276f3de8edeced6f495a30ff389ad2f`**
  (Host): the capture share-gate is re-evaluated on EVERY visibility
  transition (hidden→visible windows are now shared — before the fix
  they stayed permanently blank, zero frames, no WGC consent prompt);
  a WGC periodic frame request (dedicated RedrawWindow-cadence thread)
  makes static windows emit frames at the target rate (WGC delivers
  frames on content change only); resume-time surface-start failures
  are now logged (`capture.resume_failed`). This ROTATED the
  production image: the current staged `rwh-host.exe` is `66f6aeca…`
  (manifest above) — its one-time WGC consent grant (per-image) is a
  PENDING HUMAN action.
- **HI-BOX-FAV-01 @ `a0bdc1dbcb14603eb0cdbc40a3703849b34f24c4`**
  (Client): per-host Favorites filter + per-row star toggle in the
  Applications catalog (client-local, per-host persistence, +49 test
  checks → 2366/0).

**Current-state artifacts (2026-12-04, main
`82c450cd98e605a8ec99f8d8a80c755cd0bf017e`):** Host —
`C:\rwh\release\6b9e7dba0276f3de8edeced6f495a30ff389ad2f\rwh-host.exe`
sha256
`66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be`;
Client — `dist/RemoteWindows.app/Contents/MacOS/RemoteWindowsApp`
sha256
`0b921911d7952538ffbf160becb485c72e141383ef44ae62feeda96be24ba80b` +
`dist/RemoteWindows-82c450cd98e605a8ec99f8d8a80c755cd0bf017e.app.zip`
sha256
`91e4954ece457fee307da0d8bc0737a3b9e4460a241ccc120c6a4f24f3c711cf`.
DESKTOP-PC was shut down on 2026-12-04 (explicit user request); the
human re-run (the last open acceptance item) is PENDING — the
step-by-step procedure is in `USER-ACTIONS.md` at the repo root.
