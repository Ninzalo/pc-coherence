# Windows Host — Troubleshooting

Symptom → cause → action. This file is part of the release package (the
runner `package` action stages it next to `rwh-host.exe`). It contains no
secrets, no pairing codes, and no credentials — pairing codes are shown
only on the Host screen and never stored in any document.

## 1. Build runner / SSH connectivity (Mac mini → DESKTOP-PC)

The Windows build/test runner is driven over OpenSSH from the Mac mini:
`ssh -i ~/.ssh/id_ed25519_pc Ninzalo@192.168.100.139` (DESKTOP-PC,
Windows 11 26H2). The PC IP is DHCP — if it moves, re-discover it (ARP /
LAN sweep) before touching anything else.

- **The connection dies with exit 255, sometimes AFTER a complete,
  correct report.** This is a known transient of the transport, not a
  runner failure. Treat a run as successful only when the expected
  `RWH status=..._ok` line was observed verbatim in the output; retry the
  same action up to 5 times (3 s between attempts). A run whose report is
  missing or truncated is NOT a pass — never infer PASS from silence.
- **Default remote shell is cmd.exe.** Chain remote commands with `&`,
  never `;` (cmd treats `;` as a literal character). Multi-statement
  PowerShell must be sent as
  `powershell -NoProfile -EncodedCommand <base64 of UTF-16LE>` — plain
  `-Command "..."` strings break on `|`, `;`, `>`.
- **Remote PowerShell output is mixed with huge CLIXML/progress noise.**
  Filter before reading: `tr -d '\r' | grep -aE '^RWH |tests passed|selftest'`.
  The report is the `RWH key=value` lines on stdout; everything else is
  noise.
- **The PC sleeping = unreachable.** If SSH times out repeatedly and the
  ping sweep finds no host, the PC is likely asleep — wake it locally
  (there is no WoL configured for this PC).
- **The runner itself has two built-in safety nets** (so a hung step can
  never hang the SSH session forever): a 25-minute global action watchdog
  (`RWH watchdog_minutes=25` line in every report) and `ctest --timeout
  300` per test. A watchdog-fired run emits NO `RWH status=..._ok` line —
  it is an honest non-PASS.

## 2. Host not reachable from the Client (ports 47987 / 47988)

The Host binds 0.0.0.0 on TCP **47987** (signaling + control) and TCP
**47988** (encrypted media). Both are LAN-scoped by design — see
`docs/SECURITY.md` for the full posture (pairing gate, source-IP
allow-list, plaintext-signaling limitation).

- **Check the firewall first.** The recommended rule allows inbound
  TCP 47987+47988 ONLY from private/LAN ranges (10.0.0.0/8,
  172.16.0.0/12, 192.168.0.0/16), default-deny elsewhere (the Host never
  dials out). The documented rule (LAN scope only — do not widen it):
  ```
  netsh advfirewall firewall add rule name="RemoteWindows Host" dir=in action=allow protocol=TCP localport=47987,47988 remoteip=10.0.0.0/8,172.16.0.0/12,192.168.0.0/16 program="<host exe path>"
  ```
  Verify with `netstat -ano | findstr :47987` / `:47988` (match the
  exact port; `findstr :22` style partials also match 22000 etc.) and
  confirm the listening process is the Host.
- **The Host must be running in the user's interactive session** (tray
  app), not in session 0 — see §6.
- **The Host logs a structured `host.lan_posture` line at startup**
  stating the bind, the pairing-gated control channel, the AES-256-GCM
  media channel, and the active source-IP allow-list — read it in
  `%LOCALAPPDATA%\RemoteWindows\host.log` (§5).
- **Source-IP allow-list (after pairing):** once a client has paired,
  only connections from that trusted source IP (or while the pairing
  window is open) are admitted; an untrusted peer is dropped at accept
  time (counted in the log, no worker spawned). A client that changed IP
  (DHCP renewal) after pairing is rejected until it re-pairs.

## 3. Pairing flow (code not accepted / pairing fails)

Pairing is a one-time 6-digit code shown on the Host screen:

1. The Host tray menu → **"Show pairing code..."** displays the current
   one-time code in a message box (the code is displayed ONLY there —
   never logged, never persisted; this is FR-13 / AGENTS rule 9).
2. The client connects to TCP 47987 and receives the
   `pairing_challenge` (host nonce); it presents the code; the host
   verifies and replies `pairing_result`.
3. **Code TTL is 300 s** from generation; **3 failed attempts → a 60 s
   lockout** (further attempts get `locked` until it elapses, then the
   attempt counter resets). Stable error codes the client can see:
   `invalid_code`, `expired`, `locked`, `not_paired`.
4. The code is **single-use and auto-rotates**: after a successful
   pairing, or after the TTL expires, the next "Show pairing code..."
   shows a FRESH code (rotation on consume/expiry). If a client presents
   a previously-used code it gets `expired` — open the tray menu again
   and use the new code.
5. On success the host derives the session key
   (`sha256("rwh-pairing-v1|" + code + "|" + host_name)`,
   `core/pairing.cpp:76-84`) and keeps it **in memory only**: the
   per-connection member `session_key_` (`app/SessionAuth.hpp:200`) is
   handed to the in-memory `PairedKeyStore` (`app/SessionAuth.cpp:586-594`;
   the store is a refcounted `std::map` with **no disk writes of any
   kind** — `app/PairedKeyStore.hpp:9-12`). Pairing state is
   per-process: a host restart clears every paired key, and a restarted
   host starts a fresh pairing epoch (new code). No pairing material is
   ever written to disk (the host's only on-disk state is the log, §5).
   All gated control (input, resize, power, launch, frame rate) is DENIED
   `not_paired` until a client has paired (PROTOCOL §6).

Common causes: code older than 5 minutes (open the tray menu for a fresh
one), more than 3 wrong entries within the window (wait out the 60 s
lockout), or the Host not actually running in the interactive session.

## 4. WGC capture consent (no video / `ConsentRequired`)

Windows.Graphics.Capture consent is **per executable image and
session-0-incompatible**:

- Each distinct binary (the production `rwh-host.exe`, each test exe)
  needs its OWN one-time consent grant; a consent given to a test binary
  does not cover the production exe.
- The consent prompt is a USER ACTION at the PC: it appears on the
  interactive desktop and cannot be answered, simulated, or completed
  from session 0 (the sshd/ctest context) or remotely. It is NEVER
  automated by the runner or any script.
- Until consent is granted, capture of a window returns the typed
  `ConsentRequired` state (never a hang — the host bounded-polls the
  access request and gives up). Grant it once by running the production
  `rwh-host.exe` in the user session and answering the OS prompt; after
  the first grant the state is remembered for that image.
- If capture stops mid-session with `SourceClosed` (window destroyed /
  session ended), the host's session manager re-creates the surface on
  later registry news (bounded attempts) — a one-off occurrence is
  normal; a persistent one means the source window is actually gone.

## 5. Logs

- **Host log:** `%LOCALAPPDATA%\RemoteWindows\host.log` (appended,
  structured `level event fields` lines; e.g. `host.lan_posture` at
  startup, `host.pairing_epoch`, `session.input`, `session.window_action`,
  `session.power` — stable fields only, no pairing codes, no window
  titles, no PII).
- **LIVE-PROCESS CAVEAT (read this before concluding "it didn't
  happen"):** a running daemon's file log is stdio **full-buffered** —
  the last lines you tail from a LIVE process may be missing until the
  buffer flushes or the process exits. A missing log line is NOT proof
  the step didn't happen. Stop the process (or wait for a flush) before
  reading absence as evidence; or verify the per-line flush behavior in
  the code first.
- **Pairing keys:** IN MEMORY only — never written to disk (the derived
  session key lives in `app/SessionAuth.hpp:200` /
  `app/PairedKeyStore.hpp:9-12`; the code never logs it, and a host
  restart clears all pairing state). There is no pairing file on disk to
  find, back up, or delete.
- **Runner / build logs (DESKTOP-PC):** ctest log at
  `C:\rwh\build\Testing\Temporary\LastTest.log` (last test line tells you
  where a run stopped); runner reports are the `RWH key=value` lines
  captured at the Mac mini end.

## 6. Session 0 vs interactive session (why remote "GUI checks" differ)

Everything launched over SSH (sshd) runs in **session 0**, a
non-interactive session:

- **No tray icon:** session 0 has no notification area —
  `Shell_NotifyIconW(NIM_ADD)` fails (E_FAIL, code 2147500037). A tray
  icon can NEVER be verified over SSH. Remote process health = process
  alive + port listening + app log. Tray/desktop rendering is verified
  by one user action in the interactive session (double-click the exe /
  run it from the Start Menu).
- **No live WGC capture:** the consent prompt (§4) and the desktop itself
  are unavailable in session 0 — live-capture evidence must come from
  the user's desktop session. Consent-gated tests honestly SKIP under
  the runner (session 0); a SKIP there is by design, not a failure.
- **GUI test expectations are context-aware:** in session 0
  `IsWindowVisible` is always false and `SW_MINIMIZE`/`SW_RESTORE` are
  no-ops that emit only LOCATIONCHANGE/REORDER (no STATECHANGE). Tests
  assert per context — an absolute visibility assertion failing in
  session 0 is expected, not a bug.
- The **production Host is an interactive-session tray app**: double-click
  `rwh-host.exe` (or the staged release copy) on the desktop; the first
  run needs the one-time WGC consent (§4).

## 7. Hung runner / stuck build or test

Prevention is built in: the 25-minute watchdog (§1) and `ctest --timeout
300` (a hung test is killed and reported as a clean failure). If a run
still looks stuck:

1. **Read-only first — never blind-kill.**
   - Mac side: look at the last real output line of the wrapper call.
   - PC side (read-only): tail
     `C:\rwh\build\Testing\Temporary\LastTest.log` — the last COMPLETED
     test (a file still ending in an OLDER run's "End testing" means the
     current run finished zero tests); list the suspects with
     `Get-CimInstance Win32_Process | Where-Object { $_.Name -match 'ctest|ninja|cmake|rwh-host' }`
     to see the hung test exe and any orphaned children.
2. **Kill in this order:** the hung test exe FIRST
   (`taskkill /PID <pid> /F`), then ctest, then the local (Mac) runner
   job. Killing ctest first can leave the test exe orphaned.
3. Known hang class (fixed, for context): tests that real-LAUNCH a
   process from session 0 must target a plain Win32 image — a UWP
   App-Execution-Alias stub (e.g. 24H2's `System32\notepad.exe`) hands
   activation to the app model, which never completes for a non-
   interactive session (indefinite block, no child process visible).

## 8. Wired adapter: no IP, or stuck on "Unidentified network" (PC unreachable / left Public after reboot)

Two boot-time wired-link failure modes, both automated by the
**`netfix_wired`** scheduled task (ONLOGON, runs as Ninzalo with
**RunLevel=Highest** — the adapter toggle and `Set-NetIPInterface` need
elevation; without it the task runs on a standard token and silently
no-ops): `C:\Users\Ninzalo\netfix\fix-wired.ps1` (log
`C:\Users\Ninzalo\netfix\netfix.log`).

- **No IP:** wait up to 90 s for a real IP on "Ethernet 3" (a
  169.254.* APIPA address counts as failure), then disable/enable
  toggle up to 3 rounds (the manual fix).
- **"Unidentified network":** the port holds a correct IP but NLR never
  identified the network at boot (the adapter comes up before the
  network is ready and NLR does not retry), so Windows labels it
  "Unidentified network" and leaves it on the Public profile. The
  script detects this (`Get-NetConnectionProfile` name matching
  `*Unidentified*`, or no profile at all) and runs the same
  disable/enable toggle to force re-identification.

Either way it then sets PERSISTENT metrics Ethernet 3=20 / Wi-Fi=60
(wired preferred, Wi-Fi fallback when the cable is out) and verifies
the default route via the wired port. If the PC is still unreachable
after boot, check that log + `ipconfig /all` next time it is reachable,
and run the task manually (`schtasks /Run /TN netfix_wired`) to confirm
it works. "Wi-Fi 2"/"Wi-Fi 3" are phantom adapters — never target them.

## 9. No video on EVERY window: `d3d12_unavailable` / `capture.share_failed` internal_error

**Symptom.** Every launched app's window fails with
`capture.share_failed reason="internal_error"` and zero frames. The
pipeline starts the encoder FIRST (before the capture/consent gate), so
WGC consent is never even reached in this state; host.log shows a WARN
`capture.encoder_start_failed` line immediately preceding each
`capture.share_failed`.

**Cause (DESKTOP-PC, measured 2026-12-04).** D3D12 device creation
fails after a soft reboot — `D3D12CreateDevice` returns
`0x80004002` (E_FAIL) while the GPU/driver report healthy (RTX 5080,
Win11 26H2, driver 621.47; no TDR, no pending reboot, d3d12.dll
present); the post-reboot MFT-activation state is also unstable. The
candidate fallback (HI-BOX-ENC-FIX) then tries Intel Quick Sync, which
on this PC negotiates and starts but produces zero frames (dead
NO_SAMPLE state) — so the session runs on a started-but-dead encoder
until D3D12 is restored. There is NO CPU software H.264 encoder in
v0.1.0.

**Remedy: a PHYSICAL POWER-CYCLE of the PC.** A soft shutdown/boot does
NOT restore D3D12 (established by the 2026-12-04 finding: after the
soft reboot the encoder stayed dead, and the 2026-12-04/05 live
session on the soft-booted PC failed on every launched app). No WoL is
configured on this PC (user declined) — use the physical power
button. The host has NO auto-start: after the cycle, launch the staged
image at the console (USER-ACTIONS.md re-run steps (a)–(b)).

**Diagnostics (HI-BOX-ENC-FIX — a run is now fully diagnosable from
host.log alone).** Every D3D12-setup step reports the failing call +
HRESULT: `d3d12_create_device_failed 0x%08X`,
`dxgi_device_manager_failed 0x%08X`, `dxgi_reset_device_failed
0x%08X` (bare `d3d12_unavailable` is kept only for the
truly-ambiguous case: no manager AND no captured HRESULT). The detail
reaches the FILE log via the WARN `capture.encoder_start_failed` line
(e.g. `avc_dx12: d3d12_create_device_failed 0x80004002; qsv:
start_of_stream=0x...`) immediately preceding `capture.share_failed`;
stderr carries the `selected=` / `adopt failed candidate= detail=`
adopt lines. Mid-stream encoder errors log as WARN
`capture.encoded_error` (a session running on a started-but-dead
encoder shows e.g. `reason="mft_error_00000000"` instead of silence).
To triage: grep `share_failed` in host.log → the preceding
`encoder_start_failed` carries the per-candidate detail.
