# pc-coherence v0.1.0 — Human-Gated Acceptance Actions (USER-ACTIONS)

**Status of the agent-executable program (recorded 2026-12-03).** The
v0.1.0 release program is complete, merged, and verified at main
`66ec87a23fd50d2dcf18171ec1df4a56673aadf3` (== origin/main, clean
tree; the final-acceptance records are the top entries of
`remote-windows-host/docs/STATUS.md` and
`remote-windows-client/docs/STATUS.md`). Verified baselines: Windows
Host macOS-portable core 317/317 ctest (RelWithDebInfo) + Windows
runner on DESKTOP-PC 363/363 + `selftest_ok` (verbatim `RWH` lines at
code head `9364cf3a55381a3fe349092bfdb5bb81b99ed780`); macOS Client
2317/2317 checks (25 suites) + full clean `swift build -c release`
exit 0 + loopback probe 60/0/0 + package manifest 15/15 (product
binary `Contents/MacOS/RemoteWindowsApp` sha256
`b99a9f517a7afdedfd0663e5642036adeb8c2ba9954e195ed0e3f89c91f36a62`,
ad-hoc signed, `codesign --verify --strict` exit 0); the flake class
is RESOLVED at the root (3 members, regression-pinned); canonical
protocol sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
unchanged across the whole program.

Everything below requires a HUMAN at a physical machine: the agent
cannot answer the WGC consent prompt (session-0-incompatible), cannot
see pixels on a display, and cannot trigger real power/display-state
transitions. **Until items 1–3 are done, v0.1.0 is "agent-verified,
human-unconfirmed on real hardware."**

---

## 1. One-time WGC consent for the production `rwh-host.exe`

- **WHAT.** Grant the one-time Windows.Graphics.Capture consent for
  the production `rwh-host.exe` image, on DESKTOP-PC, in the
  INTERACTIVE user session (not over SSH).
- **WHY.** WGC consent is per executable IMAGE and
  session-0-incompatible (Host `docs/TROUBLESHOOTING.md` §4/§6): a
  consent given to a test binary does NOT cover the production exe,
  and the prompt can only be answered at the PC's desktop. Everything
  the agent ran lives in session 0, so the production image is still
  unconsented and the session-0 `MediaE2E` test honest-skips by
  design.
- **HOW.**
  1. At the PC's desktop (the user's session), verify the copy you
     run is the release binary — sha256
     `dec3167d921ef29ff9d5df5213133564e0ca542f67b6aa5a70a32636e43778d6`
     (`Get-FileHash <path>`). Canonical locations:
     `C:\rwh\release\29a7a07b06fb9d0adda6938672de5dc32a9c4446\rwh-host.exe`
     (the staged release at main `29a7a07`) or
     `C:\rwh\build\rwh-host.exe` (the runner build dir — the same
     `dec3167d…` image; use it if the staged release dir is not
     present). Consent is per-IMAGE (per exact file), so consent
     whichever copy you run. NOTE: the image rotated at the FLAKE-CAP
     merge (`9364cf3`, production C++ change in
     `core/capture_session_manager.*`) — the pre-FLAKE-CAP builds were
     byte-identical `da06e498…`, recorded in the host STATUS history
     (RW-H-024/025); consent is per-image, so the grant is for THIS
     staged copy.
  2. Launch it:
     `C:\rwh\release\29a7a07b06fb9d0adda6938672de5dc32a9c4446\rwh-host.exe --selftest`
     (or the same exe via the established schtasks
     interactive-session pattern).
  3. When Windows asks for screen-capture consent for rwh-host.exe,
     ALLOW it. The grant is one-time and remembered for that image.
- **EXPECTED.** The selftest JSON shows a LIVE-CAPTURE segment (not
  the honest-skip) and `passed: true`.
- **UNLOCKS.** Items 2–3 (real-capture evidence), and any future
  session-0 run of the production image (it is consented from then on).

## 2. Real cross-machine WGC E2E (Mac mini → DESKTOP-PC over the LAN)

- **WHAT.** The full real chain: WGC capture → Media Foundation H.264
  encode → §9 media channel (TCP 47988, AES-256-GCM) → VideoToolbox
  decode, verified headlessly by the probe (non-loopback).
- **WHY.** This is the plan's final E2E acceptance gate. All media
  evidence so far is either loopback (in-process fake server +
  synthetic H.264 fixture) or session-0; real pixels / real encoder
  output / real GCM channel / real network are human-gated on item 1.
- **HOW.**
  1. Start the production host in the PC's user session (double-click
     `rwh-host.exe`; the tray icon appears).
  2. On the Mac mini, from the repo root:
     ```
     cd remote-windows-client
     swift run RemoteWindowsMediaProbe <DESKTOP-PC-LAN-address> \
       --pairing-code <6-digit code> --host-name DESKTOP-PC
     ```
     The 6-digit code: PC tray → "Show pairing code…" (TTL 300 s;
     3 failed attempts → 60 s lockout — Host `docs/TROUBLESHOOTING.md`
     §3; TTL 300 s / 3 attempts / 60 s = production config).
     The probe pairs over 47987, opens 47988, decodes for the
     default 30 s window (`--duration N` to change), and prints a
     secret-free JSON decode report. Alternative:
     `--session-key-hex <64-hex>` skips signaling/pairing entirely
     (see `--help`).
  3. Ensure the Windows firewall allows inbound 47987+47988 from the
     LAN (Host `docs/TROUBLESHOOTING.md` §2 — a blocked 47988 is the
     single most common "no video" cause).
- **EXPECTED.** Exit 0 + JSON `decodedFrameCount ≥ 1`,
  `decodeErrorCount: 0` (real pixels, real H.264, real GCM channel).
- **UNLOCKS.** The plan's final E2E acceptance gate; real-world
  FPS/latency figures become citable.

## 3. Real UI on a display

- **WHAT.** Launch the packaged macOS Client on a display-connected
  Mac, pair with the PC, and watch the live video in the macOS
  window.
- **WHY.** The build machine is headless — the full UI has never been
  run (the release smoke only proves launch + resource resolution).
  This is the plan's human-in-the-box test: the agent stops before
  it.
- **HOW.**
  1. On a Mac with a display, from a checkout at the final SHA (or
     post-merge main):
     `sh remote-windows-client/tools/package_app.sh` → `STATUS
     package_ok`, `dist/RemoteWindows.app` (the per-file manifest is
     canonical; `Contents/MacOS/RemoteWindowsApp` sha256
     `b99a9f517a7afdedfd0663e5642036adeb8c2ba9954e195ed0e3f89c91f36a62`).
  2. Launch: `open remote-windows-client/dist/RemoteWindows.app`.
  3. In the app: enter the PC's LAN address (port 47987) → Connect →
     enter the 6-digit code from the host tray ("Show pairing code…").
  4. Interact: click into remote windows, type, move the mouse; check
     multi-window presentation (z-order, dialogs above parents,
     modality).
- **EXPECTED.** Live video visible in the macOS window (the "Video
  channel" line reaches `video.channel.open`); keyboard/mouse input
  round-trips to the focused remote window.
- **UNLOCKS.** Visual acceptance of the whole chain (capture → encode
  → channel → decode → display → input back).

## 4. Real-machine power + display-state spot checks (on the PC)

- **WHAT.** idle → resume, and display sleep → wake while a session
  is (and is not) connected.
- **WHY.** The suites cover the logic (bounded reconnect, session
  isolation, no auto-retry); real hardware power/display transitions
  are exactly what no automated run has exercised.
- **HOW.** On the PC: (a) with NO session connected: sleep the PC,
  wake it, check the host is back (tray icon; `netstat -ano |
  findstr :47987` shows the listener); (b) with an ACTIVE session
  connected from the Mac: sleep the display, wake it, and watch the
  client; (c) optional: drive the client's power UI (typed SLEEP
  behind the confirmation dialog that names the PC) and let it do
  the real OS action. After a full reboot the PC may be unreachable
  until the on-logon `netfix_wired` task restores the wired IP (Host
  `docs/TROUBLESHOOTING.md` §8).
- **EXPECTED.** Capture/session reconnects cleanly after wake (the
  client shows an honest reconnect / re-pair, never a hang); NO
  zombie host process (`Get-Process rwh-host` shows one healthy
  instance).
- **UNLOCKS.** Real-hardware confirmation of the power/display-state
  recovery paths.

## 5. (optional) Real-machine input round-trip with a named app

- **WHAT.** Type/click through the client into a specific Windows app
  (e.g. Notepad) on the PC.
- **WHY.** The `input_event` path is unit/wire-verified; landing
  input in a real target window (and named-app launch) is
  human-gated.
- **HOW.** On the PC, launch (or already have open) Notepad; in the
  client, click the Notepad remote window to focus it, type a test
  string; try the client's catalog launch for a Start-Menu app and
  dismiss it.
- **EXPECTED.** Keystrokes/clicks LAND in the target app. Capability
  honesty: the host advertises `input_event` only when it routes it
  — if you observe the client offering input, confirm it reaches the
  target window (a client offering input that never lands is a
  capability-honesty defect — report it).
- **UNLOCKS.** Named-app acceptance (HUMAN:APPS) + real input-loop
  confirmation.

## 6. (optional) Second-Mac / other-hardware spot check

- **WHAT.** Install + launch the client on another Mac (a second
  Apple Silicon Mac, if available).
- **WHY.** The client is arm64 (Apple Silicon, CLT-built); the Mac
  mini is the primary build/test box and other Macs are secondary
  supported targets whose smoke was NOT run.
- **HOW.** Copy `dist/RemoteWindows-<40-hex-sha>.app.zip` (or the
  `.app`) to the other Mac, unzip, launch. Gatekeeper note: on
  ANOTHER Mac, an ad-hoc-signed app from an unidentified developer is
  blocked until right-click → Open (no Developer ID / notarization in
  v0.1.0). The Intel build is EXPLICITLY OUT OF SCOPE for v0.1.0 —
  the binary is Mach-O thin arm64, so an Intel Mac cannot run it; if
  no other Apple Silicon Mac is available, skip this item.
- **EXPECTED.** On the other Apple Silicon Mac: the app installs,
  launches, and can pair (item 3 flow).
- **UNLOCKS.** Secondary-target compatibility confirmation.

---

## Reporting evidence back

Paste the machine-readable outputs (the probe/selftest JSON verbatim,
`Get-FileHash` output, the UI status-line strings) and screenshots of
the video window into the project (chat or the repo). **Do NOT paste
the 6-digit pairing code or any session key** — they are secret
(one-time code; derived key) and must never be written into docs,
chat, or commits (Client `docs/TROUBLESHOOTING.md` §8).

**Honest limitation.** Until items 1–3 are done, v0.1.0 is
**"agent-verified, human-unconfirmed on real hardware"**: every
automated baseline is green at main
`66ec87a23fd50d2dcf18171ec1df4a56673aadf3`, but no agent-run has ever
produced real WGC pixels on a real display.
