# pc-coherence v0.1.0 — Human-Gated Acceptance Actions (USER-ACTIONS)

**Current state (updated 2026-12-05, user-confirmation docs
integration).** main
`02249801ae410ad8d734856cde14915c8e52f340` (== origin/main, clean
tree). This session's chain: `1ffe88ef2e8873db8b40a5bb2ed94bb55f671e3a`
→ `45755796c772914ea1bcc61857d8fdd4c7d68237` (HI-BOX-VIDEO-FIX merged
to main @ `6b9e7dba0276f3de8edeced6f495a30ff389ad2f` + integration
record) → `82c450cd98e605a8ec99f8d8a80c755cd0bf017e` (HI-BOX-FAV-01
merged @ `a0bdc1dbcb14603eb0cdbc40a3703849b34f24c4` + integration
record). The 2026-12-03 state recorded in the previous revision of
this file (main `66ec87a…`, baselines 317/2317, host exe
`dec3167d…`, client `b99a9f51…`) is SUPERSEDED by this section; the
per-item history in this file and the dated entries in the trees'
`docs/STATUS.md` remain the historical record.

Verified baselines at current main:

- Windows Host, macOS-portable core: **322/322** ctest (317 baseline
  + 5 video-fix tests).
- Windows Host, Windows runner (DESKTOP-PC): **368/368** + `selftest`
  passed (full allow-listed `build` → `unit-tests` → `selftest` →
  `package` at the merged video-fix SHA
  `6b9e7dba0276f3de8edeced6f495a30ff389ad2f`).
- macOS Client: **2366/2366** checks (26 suites; 2317 + 49 favorites)
  + full clean `swift build -c release` exit 0 + loopback probe
  60/0/0.
- Canonical protocol sha256
  `e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
  unchanged (both trees).

Current artifacts (these are THE current-state references — they
replace every older artifact hash in this file):

- **Windows Host (NEW image, carries the video fix):**
  `C:\rwh\release\6b9e7dba0276f3de8edeced6f495a30ff389ad2f\rwh-host.exe`,
  sha256
  `66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be`
  (verified on disk 2026-12-04; the `94a9d979baae99e6a7412125205541a1b1a0b199`
  staging dir holds a code-identical image). The OLD image
  `dec3167d921ef29ff9d5df5213133564e0ca542f67b6aa5a70a32636e43778d6`
  (staged under `C:\rwh\release\29a7a07…`) is no longer the release
  artifact — it is what the PC was running until the 2026-12-04
  shutdown.
- **macOS Client:** `remote-windows-client/dist/RemoteWindows.app` —
  product binary `Contents/MacOS/RemoteWindowsApp` sha256
  `0b921911d7952538ffbf160becb485c72e141383ef44ae62feeda96be24ba80b`
  (ad-hoc signed, `codesign --verify --strict` clean);
  `dist/RemoteWindows-82c450cd98e605a8ec99f8d8a80c755cd0bf017e.app.zip`
  sha256
  `91e4954ece457fee307da0d8bc0737a3b9e4460a241ccc120c6a4f24f3c711cf`
  (the zip hash is not reproducible across archive re-creations — the
  per-file manifest in
  `remote-windows-client/docs/RELEASE_NOTES.md` is canonical).

Everything below requires a HUMAN at a physical machine: the agent
cannot answer the WGC consent prompt (session-0-incompatible), cannot
see pixels on a display, and cannot trigger real power/display-state
transitions. **Until the re-run below is done, v0.1.0 is
"agent-verified, human-unconfirmed on real hardware."**

---

## Re-run procedure (the one human run that satisfies items 1, 3, 5)

The two prior blockers — the Applications catalog below the fold
(UI fix, merged) and the host never starting capture for
hidden-then-shown / static windows (video fix, merged) — are FIXED
and MERGED. This single run now exercises the whole chain:

1. **POWER-CYCLE DESKTOP-PC** (the PC is currently ON — it served
   the 2026-12-04/05 live E2E — but the D3D12 encoder is dead until
   a physical power cycle: a soft shutdown/boot does NOT restore
   it; no WoL is configured, so use the physical power button).
   Wait for the desktop (if the wired link lost its IP, the
   on-logon `netfix_wired` task restores it — Host
   `docs/TROUBLESHOOTING.md` §8).
2. **AT THE PC'S CONSOLE (the interactive user session — NOT over
   SSH): start the new host image:**
   `Start-Process "C:\rwh\release\6b9e7dba0276f3de8edeced6f495a30ff389ad2f\rwh-host.exe"`
   The console is REQUIRED: the WGC consent grant (step 9) can only
   be completed in the interactive session — session 0 (sshd) cannot
   answer the prompt. There is NO auto-start mechanism on the PC —
   this manual command is how the host starts (after any reboot,
   nothing restarts it). Verify you launched the right image:
   `Get-FileHash` on the exe → `66f6aeca…` (above).
3. **Wait for the tray icon** in the notification area; the host
   listens on TCP 47987 (signaling/control) + 47988 (media).
4. **On the Mac mini:** open
   `remote-windows-client/dist/RemoteWindows.app` (current binary
   `0b921911…`, above) and click **Connect** on the remembered
   `DESKTOP-PC` row.
5. **Open the host's tray menu → "Show pairing code…"** — a FRESH
   6-digit code appears on the PC screen (a new host process = a new
   pairing epoch; codes are single-use, 300 s TTL, 3 failed attempts
   → 60 s lockout — Host `docs/TROUBLESHOOTING.md` §3).
6. **Enter the code on the Mac.** → `Connection: Paired`,
   `Video channel: open` (the label now refreshes when the channel
   opens — UI fix).
7. **Scroll to the Applications section** (the main window content
   scrolls now — UI fix). The search field, the **Favorites**
   filter, and the **star column** are present (verified
   2026-12-04/05 — see client STATUS.md features list). Optional:
   star an app (client-local favorite, per host — first use = add an
   app via the star button).
8. **Pick an app — UGREEN NAS recommended** (it is in the catalog
   and its window tracking was verified working in the 2026-12-03/04
   run) → **Launch**.
9. **THE WGC CONSENT PROMPT APPEARS ON THE PC** (first capture for
   this image — consent is per-image and was never granted for ANY
   image: the
   HKCU\...\CapabilityAccessManager\ConsentStore\appCapture registry
   key does not exist). **Click Allow (one-time).**
10. **The app's window video appears on the Mac** (hidden-then-shown
    windows now get shared; static windows now emit frames at the
    target rate — video fix).
11. **Type into the app from the Mac** (input round-trip: click the
    remote window, type a test string).

Done = items 1, 3, 5 satisfied. (Item 4 — power/display spot checks —
and item 6 — second Mac — are independent.)

---

## 1. One-time WGC consent for the production `rwh-host.exe`

- **STATUS (2026-12-04):** STILL PENDING — it will appear on the
  FIRST app launch with the NEW image (`66f6aeca…`): re-run step 9.
  (Consent was never granted for ANY image: the registry key
  HKCU\...\CapabilityAccessManager\ConsentStore\appCapture does not
  exist on the PC after the 2026-12-03/04 run.)
- **WHAT.** Grant the one-time Windows.Graphics.Capture consent for
  the production `rwh-host.exe` image, on DESKTOP-PC, in the
  INTERACTIVE user session (not over SSH).
- **WHY.** WGC consent is per executable IMAGE and
  session-0-incompatible (Host `docs/TROUBLESHOOTING.md` §4/§6): a
  consent given to a test binary does NOT cover the production exe,
  and the prompt can only be answered at the PC's desktop.
- **HOW.** Re-run step 9: launch an app from the client; when
  Windows asks for screen-capture consent for rwh-host.exe, ALLOW
  it. The grant is one-time and remembered for that image. NOTE:
  consent is per-IMAGE (per exact file) — the image rotated at the
  HI-BOX-VIDEO-FIX merge (`6b9e7db…`); a grant to the old
  `dec3167d…` image (or any test binary) does NOT cover the new
  image.
- **EXPECTED.** The prompt appears once; after Allow, the app window
  streams video (a later `rwh-host.exe --selftest` run in the user
  session would show a LIVE-CAPTURE segment instead of the
  honest-skip).
- **UNLOCKS.** Items 3–5 (real-capture + input evidence), and any
  future run of this production image (consented until the image
  rotates again).

## 2. Real cross-machine WGC E2E (Mac mini → DESKTOP-PC over the LAN)

- **STATUS (2026-12-04):** SUPERSEDED by the re-run. A headless probe
  run was done during the 2026-12-03/04 live session: 0 decoded
  frames — BY DESIGN at the time (the host's share-gate never
  re-evaluated visibility and WGC had no periodic frame request —
  both fixed + merged in `6b9e7db…`). The probe remains available
  for machine-readable evidence and should decode real frames once
  an app window is shared after the re-run.
- **WHAT.** The full real chain: WGC capture → Media Foundation H.264
  encode → §9 media channel (TCP 47988, AES-256-GCM) → VideoToolbox
  decode, verified headlessly by the probe (non-loopback).
- **WHY.** Machine-readable decode evidence (frame counts, FPS,
  errors) of the real LAN chain — the UI re-run shows pixels, the
  probe numbers the pipeline.
- **HOW.**
  1. Host running in the PC's user session (re-run step 2) with an
     app window shared (re-run steps 7–10).
  2. On the Mac mini, from the repo root:
     ```
     cd remote-windows-client
     swift run RemoteWindowsMediaProbe <DESKTOP-PC-LAN-address> \
       --pairing-code <6-digit code> --host-name DESKTOP-PC
     ```
     The 6-digit code: PC tray → "Show pairing code…" (TTL 300 s;
     3 failed attempts → 60 s lockout — Host
     `docs/TROUBLESHOOTING.md` §3). The probe pairs over 47987,
     opens 47988, decodes for the default 30 s window
     (`--duration N` to change), and prints a secret-free JSON decode
     report. Alternative: `--session-key-hex <64-hex>` skips
     signaling/pairing entirely (see `--help`).
  3. Ensure the Windows firewall allows inbound 47987+47988 from the
     LAN (Host `docs/TROUBLESHOOTING.md` §2 — a blocked 47988 is the
     single most common "no video" cause).
- **EXPECTED.** Exit 0 + JSON `decodedFrameCount ≥ 1`,
  `decodeErrorCount: 0` (real pixels, real H.264, real GCM channel).
- **UNLOCKS.** Citable real-world FPS/latency figures.

## 3. Real UI on a display

- **STATUS (2026-12-04):** PENDING THE USER'S RE-RUN. The two prior
  blockers are FIXED and merged: the below-fold / unscrollable main
  window + the media label stuck until the channel opened (UI fix @
  `b2ef690a38c07829d7059487bffcdf0dd146a46f`), and the host-side
  "0 live frames" defect (video fix @
  `6b9e7dba0276f3de8edeced6f495a30ff389ad2f`). The re-run procedure
  above IS this item.
- **WHAT.** Launch the packaged macOS Client on a display-connected
  Mac, pair with the PC, and watch the live video in the macOS
  window.
- **WHY.** The build machine is headless — the full UI has never
  been run (the release smoke only proves launch + resource
  resolution). This is the plan's human-in-the-box test.
- **HOW.**
  1. On the Mac mini (the build box), the current package is
     ALREADY in place: `remote-windows-client/dist/RemoteWindows.app`
     (product binary sha256
     `0b921911d7952538ffbf160becb485c72e141383ef44ae62feeda96be24ba80b`;
     zip
     `RemoteWindows-82c450cd98e605a8ec99f8d8a80c755cd0bf017e.app.zip`
     sha256
     `91e4954ece457fee307da0d8bc0737a3b9e4460a241ccc120c6a4f24f3c711cf`).
     Rebuild if you want a fresh package:
     `sh remote-windows-client/tools/package_app.sh` → `STATUS
     package_ok`.
  2. Launch: `open remote-windows-client/dist/RemoteWindows.app`,
     then follow re-run steps 3–11 (Connect on the remembered
     DESKTOP-PC row → fresh code → Paired → Applications → Launch →
     WGC consent → video → input).
  3. Interact: click into remote windows, type, move the mouse;
     check multi-window presentation (z-order, dialogs above
     parents, modality); scroll the main window (Applications is
     below the fold on short screens); exercise the favorites filter
     (check "Favorites" → the table shows favorites ∩ search; star a
     row to add it — client-local, per host) (verified
     2026-12-04/05 — see client STATUS.md features list).
- **EXPECTED.** Live video visible in the macOS window (the "Video
  channel" line reaches `video.channel.open`); keyboard/mouse input
  round-trips to the focused remote window.
- **UNLOCKS.** Visual acceptance of the whole chain (capture → encode
  → channel → decode → display → input back).

## 4. Real-machine power + display-state spot checks (on the PC)

- **STATUS (2026-12-04):** PENDING. (The PC is currently OFF — shut
  down 2026-12-04 at the user's request; this item starts with a
  power-on anyway.)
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

- **STATUS (2026-12-04):** PARTIALLY DEMONSTRATED — during the
  2026-12-03/04 live run the Mac mouse DID move the PC mouse
  (input_event routing verified live); the full named-app TYPING
  check is PENDING — re-run step 11 is exactly that check.
- **WHAT.** Type/click through the client into a specific Windows app
  on the PC.
- **WHY.** The `input_event` path is unit/wire-verified; landing
  input in a real target window (and named-app launch) is
  human-gated.
- **HOW.** Use the re-run: pick a catalog app — **UGREEN NAS
  recommended** (in the catalog; its window tracking was verified
  working; NOTE: the Windows 11 Notepad is a UWP/MSIX app and is NOT
  in the catalog — see Known limitations) — Launch it (step 8), then
  click the remote window to focus it and type a test string (step
  11); try the client's catalog launch for that app and dismiss it.
- **EXPECTED.** Keystrokes/clicks LAND in the target app. Capability
  honesty: the host advertises `input_event` only when it routes it
  — if you observe the client offering input, confirm it reaches the
  target window (a client offering input that never lands is a
  capability-honesty defect — report it).
- **UNLOCKS.** Named-app acceptance (HUMAN:APPS) + real input-loop
  confirmation.

## 6. (optional) Second-Mac / other-hardware spot check

- **STATUS (2026-12-04):** PENDING.
- **WHAT.** Install + launch the client on another Mac (a second
  Apple Silicon Mac, if available).
- **WHY.** The client is arm64 (Apple Silicon, CLT-built); the Mac
  mini is the primary build/test box and other Macs are secondary
  supported targets whose smoke was NOT run.
- **HOW.** Copy
  `dist/RemoteWindows-82c450cd98e605a8ec99f8d8a80c755cd0bf017e.app.zip`
  (or the `.app`) to the other Mac, unzip, launch. Gatekeeper note:
  on ANOTHER Mac, an ad-hoc-signed app from an unidentified
  developer is blocked until right-click → Open (no Developer ID /
  notarization in v0.1.0). The Intel build is EXPLICITLY OUT OF
  SCOPE for v0.1.0 — the binary is Mach-O thin arm64, so an Intel
  Mac cannot run it; if no other Apple Silicon Mac is available, skip
  this item.
- **EXPECTED.** On the other Apple Silicon Mac: the app installs,
  launches, and can pair (re-run flow).
- **UNLOCKS.** Secondary-target compatibility confirmation.

---

## Known limitations (v0.1.0)

- **UWP/MSIX apps are absent from the catalog.** The catalog walks
  Start-Menu `.lnk` shortcuts only (`win32/catalog/StartMenuSource.cpp:124-164`
  — the walk parses only `.lnk` files, :159): 84 classic apps on
  DESKTOP-PC (forensically verified 2026-12-04). UWP/MSIX apps (e.g.
  the Windows 11 Notepad — `Microsoft.WindowsNotepad` IS installed
  on the PC) do not appear and cannot be launched from the client.
- **Bootstrapper-style apps may not produce a video window.** Window
  tracking correlates a window to the launch session by EXACT
  launcher pid (`core/window_registry.cpp:450`,
  `correlateWithSession`) — an app whose launcher process differs
  from its UI process (bootstrapper/helper pattern) gets no
  `window_announce`, hence no video window (input works for the
  windows that DO announce).
- **There is no remote app close (by design).** The protocol (23
  kinds) has NO app-close kind: the plan forbids force-closing
  applications by default (FR-12, "Do not force-close applications
  by default (`forceAppsClosed = false`)" — plan line 374), and the
  host's `request_close` is auxiliary-window-only (safe `WM_CLOSE`);
  the client's close button on a MAIN window performs
  `stop_streaming` — the app keeps running on the PC.
- **WGC consent is per-image.** Any future host rebuild (a new
  `rwh-host.exe` image) needs a fresh one-time consent grant at the
  PC's console.
- **The host has NO auto-start.** Verified 2026-12-04 (no HKCU/HKLM
  `CurrentVersion\Run` entry and no scheduled task for rwh-host) —
  it is started manually with the command in re-run step 2; after a
  PC reboot, nothing restarts it.

## PC state (as of this update)

DESKTOP-PC is **ON** — powered back on after the 2026-12-04
user-requested shutdown, it served the 2026-12-04/05 live E2E
sessions (host.log 2026-12-04 08:40–18:29Z). The `rwh-host.exe`
process is **NOT running** at the time of this writing — it exited
after the 18:29Z session; the user relaunched it manually at the PC
console for that run (there is NO auto-start). The next re-run
starts with a full **POWER-CYCLE**: the D3D12 encoder is dead on
this PC until a physical power cycle (a soft shutdown/boot does NOT
restore it), then the console launch of the new staged image (re-run
step 2) + the one-time WGC consent if prompted (step 9). The Mac
mini stays ON. The 2026-12-04 shutdown event itself (shutdown
command + output, ssh-fail + ping verification, auto-start check)
remains recorded in
`remote-windows-host/docs/STATUS.md` (top closeout entry).

---

## Reporting evidence back

Paste the machine-readable outputs (the probe/selftest JSON verbatim,
`Get-FileHash` output, the UI status-line strings) and screenshots of
the video window into the project (chat or the repo). **Do NOT paste
the 6-digit pairing code or any session key** — they are secret
(one-time code; derived key) and must never be written into docs,
chat, or commits (Client `docs/TROUBLESHOOTING.md` §8).

**Honest limitation.** Until the re-run above is done, v0.1.0 is
**"agent-verified, human-unconfirmed on real hardware"**: every
automated baseline is green at main
`82c450cd98e605a8ec99f8d8a80c755cd0bf017e`, but no agent-run has ever
produced real WGC pixels on a real display.
