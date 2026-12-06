# pc-coherence — Human-Gated Acceptance Actions (USER-ACTIONS)

**Current state (updated 2026-12-06 — the re-run now targets the 9b8cca4 encode-crash-fix image; 2026-12-05 LATEST-VERSION-FINAL docs pass below).**
The docs pass landed on main via branch
`agent/DOCS/LATEST-VERSION-FINAL` — **MERGED (FF) @
`0e4193ee78a6a0ac148774f8565a05ecd59a0e69`** (INTEGRATION, 2026-12-05;
exact FF from pre-merge main `7ce7ffcb00c8a6b452fe59418b785b991113e98b`;
4 docs files, zero source files; re-verification evidence: the
CURRENT STATE sections of both trees' `docs/STATUS.md`). This
file's re-run procedure was unchanged by that merge and remains the
single source of truth. Written at pre-merge main
`7ce7ffcb00c8a6b452fe59418b785b991113e98b` (== origin/main, clean
tree). The 2026-12-05 session merged 7 tasks and the 2026-12-06
session merged the encode-crash fix (table below); this file's
"Re-run procedure" is the SINGLE SOURCE OF TRUTH for the re-run
against the NEW staged image (host exe
`C:\rwh\release\9b8cca4d803228fbcf5c1d74f595091d642c3bbe\rwh-host.exe`,
sha256 `96e4377afa88f12e45854adc5a97fb615e0283d17bc24b8c26ae354ea43dda30`,
3,149,824 bytes — the encode-crash-fix build; the PREVIOUS image,
sha256 `d3c81209c23641b737881ed313c89d06deae61c66040ced000a3fbebfbe902a3`,
CRASHED `0xC0000374` (STATUS_HEAP_CORRUPTION) on the 2026-12-06 live
E2E and is SUPERSEDED — do NOT launch it; client inner binary sha256
`c2688605e59f9be7693f3a6bbb169efd87d9324f15ee7ca73e7c57377a45c24e` —
UNCHANGED, the fix is host-only).
The state recorded in the previous revision of this file (main
`02249801ae410ad8d734856cde14915c8e52f340` / `33c5bf430d2a7dbae73aa3111af7ce8ffb4315e1`,
baselines 322/2366, host exe sha256
`66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be`,
client binary sha256
`0b921911d7952538ffbf160becb485c72e141383ef44ae62feeda96be24ba80b`,
protocol sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`)
is SUPERSEDED by this section; the per-item history in this file and
the dated entries in the trees' `docs/STATUS.md` remain the historical
record.

## 2026-12-05/06 sessions — merges on main (branch head → integration record)

| # | Task (role) | Branch head (code + entry) | Integration record |
|---|---|---|---|
| 1 | HI-BOX-ENC-FIX (H-MEDIA) — D3D12/encoder start-failure diagnostics (per-call HRESULT), candidate fallback (AVC DX12 → QSV), file-log detail, started-but-dead encoder honesty | `6e7fef44b4e60165379f99c3c4e121d43d64c4ef` | `b8d64398507f46844d7ba8749c9d1a03c3f3ca9c` |
| 2 | FR-12 CONTRACT — protocol schema 0.1.0 → 0.2.0 (`close_app`/`close_app_result`, kinds 29/30), snapshot synced | `b4a22a48e08c3518024e48f0dd3086732cf5b95a` | `193263b843ac3073d092cb9035a709af31f15d4b` |
| 3 | FR-12 HOST — `core/app_close_service`, graceful `WM_CLOSE`, launch-registry scoped, `IProcessWaiter` | `255b06ae73a75a9f8ae9818270226fd2b87e75d5` | `e8ffff474504927755d28848478db7cce7188d3a` |
| 4 | FR-12 CLIENT — `AppCloseModel`, Close column (2nd column), shared vectors (client tree) | `413ab9eee26056813a13344682aa603ac69c4f26` | `723d410f11bdb961111633ddb653bd50adf70099` |
| 5 | DOCS — favorites + shutdown user-confirmation docs (live E2E 2026-12-04/05) | `02249801ae410ad8d734856cde14915c8e52f340` | `33c5bf430d2a7dbae73aa3111af7ce8ffb4315e1` |
| 6 | SLEEP FIX (H-POWER) — first-power-request wrong denial (pre-call-state misread); portable `core/power_privilege_decision.hpp` + 7 tests | `e04ff2ce6b3d50756477520694524f9d32650251` | `e5c6cf36fd532918b91b40d591bb3298a85d7ee9` |
| 7 | HI-BOX CLIENT FIXES (C-WINDOWS) — close-button teardown-on-ok for MAIN video windows (idempotent); `.resizable` + contentMinSize 560×240 + wrapping fps/resize hints (client tree) | `a14328390c269df04db71ac6252581fe6a50c905` (code; branch head `12e196a2e94fb9d19ce3e34941b0717d56ec4e82`) | `7ce7ffcb00c8a6b452fe59418b785b991113e98b` |
| 8 | HI-BOX-ENCODE-CRASH-FIX (H-MEDIA) — destructor leak-gate (D3D12 device pair leaks with a leaked MFT), empty-diagnostic closure, zero-geometry guard, resume-path keyframe race fix | `9b8cca4d803228fbcf5c1d74f595091d642c3bbe` (branch head; code commit `aa54041cff1fa44625069311706fdc14918f55fa`) | `109b3987b9d59278d8331dcdea704505066d1007` (= current main) |

Every SHA in the table resolves via
`git rev-parse --verify <sha>^{commit}` at main.

Verified baselines (CURRENT image = code head
`9b8cca4d803228fbcf5c1d74f595091d642c3bbe`; main
`109b3987b9d59278d8331dcdea704505066d1007` carries it docs-only):

- Windows Host, macOS-portable core: **364/364** ctest (verified at
  `9b8cca4d803228fbcf5c1d74f595091d642c3bbe`, run TWICE — 364 = 362
  prior-head baseline + 2 new portable tests; HISTORY: 362/362 at
  `e04ff2ce6b3d50756477520694524f9d32650251`).
- Windows Host, Windows runner (DESKTOP-PC) at
  `9b8cca4d803228fbcf5c1d74f595091d642c3bbe`: `RWH status=build_ok`,
  ctest **412 reported / 405 executed** (the 7 = by-design session-0
  live-capture skips) / `RWH status=tests_ok`, `RWH selftest_exit=0` /
  `RWH status=selftest_ok`; staged artifact
  `C:\rwh\release\9b8cca4d803228fbcf5c1d74f595091d642c3bbe\rwh-host.exe`
  + `RWH status=package_ok` (2026-12-06). HISTORY (superseded image):
  build_ok / 409 reported / 402 executed / selftest_ok at
  `e04ff2ce6b3d50756477520694524f9d32650251`.
- macOS Client (at `a14328390c269df04db71ac6252581fe6a50c905`,
  docs-only `7ce7ffcb00c8a6b452fe59418b785b991113e98b` on top; client
  tree UNCHANGED since — the encode-crash fix is host-only):
  **2515/2515** checks (26 suites) + full clean `swift build -c
  release` exit 0 (baseline carries to the current image).
- Protocol schema **0.2.0**: sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  byte-identical in both trees (UNCHANGED by the encode-crash fix;
  re-verified 2026-12-06 at the merged head);
  golden vectors: the 25-vector bundle (16 valid + 9 invalid
  top-level envelope vectors) exercised by the host's golden-vector
  suite, plus 2 media vectors in `test-vectors/media/`; the client
  pinned snapshot `shasum -a 256 -c SHA256SUMS` → **30/30 OK**.

Current artifacts (these are THE current-state references — they
replace every older artifact hash in this file):

- **Windows Host (NEW image — the encode-crash-fix build; carries the
  ENC-FIX, FR-12 host, sleep fix AND the encode-crash fix):**
  `C:\rwh\release\9b8cca4d803228fbcf5c1d74f595091d642c3bbe\rwh-host.exe`,
  sha256
  `96e4377afa88f12e45854adc5a97fb615e0283d17bc24b8c26ae354ea43dda30`
  (3,149,824 bytes — the SAME byte count as the superseded image, so
  the HASH is the discriminator; staged + independently
  `Get-FileHash`-verified on the PC 2026-12-06 by the ops child,
  runner `RWH status=package_ok`; the runner's `package` stages
  `C:\rwh\build\rwh-host.exe` + 4 checkout docs, no rebuild).
  SUPERSEDED (HISTORY — do NOT launch): the previous image
  `C:\rwh\release\e04ff2ce6b3d50756477520694524f9d32650251\rwh-host.exe`
  (sha256 `d3c81209…`, 3,149,824 bytes) CRASHED `0xc0000374`
  (STATUS_HEAP_CORRUPTION, ntdll) ~6 s after the first
  `capture.encoder_start_failed detail=""` on the 2026-12-06 live E2E
  (WER dump `C:\Users\Ninzalo\AppData\Local\CrashDumps\rwh-host.exe.13096.dmp`,
  73 MB, preserved). Root cause — a latent MFT/D3D12 lifetime bug
  (the destructor released the shared D3D12 device while a leaked MFT
  async worker could reference it) + a resume-path requestKeyframe/
  recycle thread race — is FIXED in the 9b8cca4 image; Host
  `docs/STATUS.md` carries the full entry + merge record.
  Staged doc copies (Windows CRLF — their hashes differ from the
  Mac-tree hashes, expected; the repo tree is authoritative):
  `README.md` sha256
  `29088ef8d50dd7553a3cb99380d8b04b89bab8998c7be3501411068f85ec9dbf`,
  `RELEASE_NOTES.md` sha256
  `b5c72090dc28ee927596cde5c379fb6d784f5836d497558676c07273dc3f8dfc`,
  `SECURITY.md` sha256
  `4bcf739ca7790215f4d46e03e430143057efe39a28891e6395996a21ada3dbcf`
  (all three UNCHANGED between the two code heads — git-verified — so
  the 2026-12-05-recorded hashes carry over to the new staging);
  `TROUBLESHOOTING.md` CHANGED between the heads (§9 appended) so its
  2026-12-05-recorded staged hash
  `3dac1ba85f52271e7b846bdbef2c39ca3620c310404a7efb2bd7d7c29b4c76f6`
  is STALE for the new staging (the new staged copy was not re-hashed
  in this docs pass; the repo tree is authoritative).
- **macOS Client:**
  `remote-windows-client/dist/RemoteWindows.app` — rebuilt from main
  `7ce7ffcb00c8a6b452fe59418b785b991113e98b` (release, ad-hoc signed,
  `codesign --verify --strict` clean); the STABLE identifier is the
  inner binary `Contents/MacOS/RemoteWindowsApp` sha256
  `c2688605e59f9be7693f3a6bbb169efd87d9324f15ee7ca73e7c57377a45c24e`;
  `dist/RemoteWindows-7ce7ffcb00c8a6b452fe59418b785b991113e98b.app.zip`
  sha256
  `0fb6d5ac24984a3a203398469febb6f8efc732c5ecebafdba558953ea5a5ec42`
  (the zip is NOT byte-reproducible across re-archives — embedded
  mtime; the inner-binary hash is canonical).

Everything below requires a HUMAN at a physical machine: the agent
cannot answer the WGC consent prompt (session-0-incompatible), cannot
see pixels on a display, cannot read the PC tray, and cannot trigger
real power/display-state transitions. **Until the re-run below is
done, the current version is "agent-verified, human-unconfirmed on
this image."**

---

## Re-run procedure (SINGLE SOURCE OF TRUTH — the 9b8cca4 image)

Execution order: (a)–(f) are setup, (g) is the E2E checklist, (h) is
the end state. **[H] = human console step** (physical PC),
**[A] = agent-executable** (Mac-side UI + log verification).

1. **(a) [H] POWER-CYCLE — NOT needed for the CURRENT boot; STANDING
   REMEDY for future soft boots.** D3D12 on the CURRENT 2026-12-06
   boot is VERIFIED ALIVE: a direct probe (`C:\rwh\d3d12check`,
   compiled on the PC) returned all adapters S_OK (Intel 0x8086/0x7D67,
   NVIDIA RTX 5080 0x10DE/0x2C02, WARP, default feature level 12_0),
   and the 2026-12-06 live session reached the encoder (the crash was
   INSIDE the encoder), proving D3D12 worked on this boot — so SKIP
   the power-cycle for this re-run. STANDING REMEDY (for FUTURE soft
   boots): D3D12 on this PC has been restored ONLY by a physical power
   cycle — the encoder was dead after the 2026-12-04 SOFT
   shutdown/boot (`D3D12CreateDevice` fails `0x80004002` while the
   GPU/driver report healthy — the 2026-12-04 finding; the 2026-12-04/05
   live session ran on a soft-booted PC and EVERY launched app failed
   with `capture.share_failed reason="internal_error"`, zero frames).
   A soft power-off/boot does NOT restore it; there is NO WoL on this
   PC (user declined), so use the physical power button. Nuance
   (2026-12-06): a Fast Startup hybrid resume happened to suffice on
   that boot, but a true cold boot via Windows **Restart** is the
   reliable path. Wait for the desktop (if the wired link lost its IP,
   the on-logon `netfix_wired` task restores it — Host
   `docs/TROUBLESHOOTING.md` §8; the D3D12 remedy itself is §9).
2. **(b) [H] AT THE PC'S CONSOLE (the interactive user session — NOT
   over SSH): launch the NEW host image (the 9b8cca4 encode-crash-fix
   build — do NOT launch the superseded e04ff2ce image, which CRASHED
   0xC0000374 on the 2026-12-06 live E2E):**
   `Start-Process "C:\rwh\release\9b8cca4d803228fbcf5c1d74f595091d642c3bbe\rwh-host.exe"`.
   Verify you launched the right image:
   `Get-FileHash C:\rwh\release\9b8cca4d803228fbcf5c1d74f595091d642c3bbe\rwh-host.exe -Algorithm SHA256`
   → `96E4377AFA88F12E45854ADC5A97FB615E0283D17BC24B8C26AE354EA43DDA30`
   (3,149,824 bytes — the same byte count as the superseded image, so
   the HASH is the discriminator). The console is REQUIRED: the WGC
   consent prompt (step d) can only be answered in the interactive
   session (session 0 cannot), and the host has NO auto-start — after
   a reboot, nothing restarts it.
3. **(c) [H] FIREWALL:** allow inbound TCP **47987** (signaling/control)
   + **47988** (media) for the NEW exe (the 9b8cca4 build) on the
   **private** network — and on **public** too if public access is
   wanted (the user allowed public on the previous image). The NEW exe
   is a NEW program path, so Windows will likely show a FRESH firewall
   prompt on first listen — allow it. A blocked 47988 is the single
   most common "no video" cause — Host `docs/TROUBLESHOOTING.md` §2.
4. **(d) [H] WGC CONSENT (MAY prompt):** on the FIRST app capture with
   this NEW image (the 9b8cca4 build — a NEW image, so a FRESH consent
   prompt is likely) Windows MAY show the screen-capture consent prompt
   for `rwh-host.exe` — **click Allow at the console if it appears**.
   Not certain: with the previous image the same-session capture passed
   without a consent-store entry. Consent is per-IMAGE — a grant to an
   older exe (or a test binary) does NOT cover this image (Host
   `docs/TROUBLESHOOTING.md` §4/§6).
5. **(e) [A] MAC CLIENT:** open
   `remote-windows-client/dist/RemoteWindows.app` (inner binary
   `c2688605…` — the stable identifier; current package rebuilt from
   main `7ce7ffcb00c8a6b452fe59418b785b991113e98b`) and click
   **Connect** on the remembered `DESKTOP-PC` row.
6. **(f) [H read / A enter] PAIRING:** tray menu on the PC → "Show
   pairing code…" → read the 6-digit code **at the PC tray** (visible
   only there) → enter it in the client. The code is SECRET
   (single-use, 300 s TTL, 3 failed attempts → 60 s lockout — Host
   `docs/TROUBLESHOOTING.md` §3) — it must NEVER be written anywhere in
   the repo, docs, chat, or commits.
7. **(g) E2E checklist** — each step with its expected signal:
   1. **Connect + pair** [A] → `Connection: Paired`, `Video channel:
      open` (the label refreshes when the channel opens).
   2. **Video — UGREEN NAS** [A] → open UGREEN NAS on the PC (client
      catalog **Launch**, or at the PC console) → its window opens in
      the Mac client → EXPECT VIDEO. Signal: host.log has NO
      `capture.share_failed`; Mac client stats show **Host fps > 0**.
   3. **Video — NVIDIA App, then Clash Verge** [A] → same for the other
      two 2026-12-04 no-video victims. If ANY still fails, the
      ENC-FIX diagnostics are in host.log: the WARN
      `capture.encoder_start_failed` line IMMEDIATELY PRECEDING
      `capture.share_failed` carries the per-candidate d3d12
      adopt/detail string (e.g. `avc_dx12: d3d12_create_device_failed
      0x…; qsv: …` — bare `d3d12_unavailable` only in the
      truly-ambiguous case) — Host `docs/TROUBLESHOOTING.md` §9.
   4. **Close button** [A] → click the video window's close button →
      the Mac window MUST close locally (host: `stop_streaming` ok;
      client teardown on ok for MAIN windows, idempotent against a
      late `window_remove`) — the app KEEPS RUNNING on the PC
      (stop-streaming-only by design).
   5. **Close-app (FR-12)** [A] → the app catalog table's **Close
      column (2nd column)** on an open + paired app → the PC app closes
      GRACEFULLY (a normal `WM_CLOSE` — the app may show its own
      unsaved-data dialog AT THE PC; there is NO force-terminate in
      v1) → the row flips to idle and the window disappears (the
      existing `app_status` CLOSED sweep is the "app is gone" signal).
   6. **Resizable window** [A] → the client video window resizes
      (minimum 560×240) and the **Frame Rate hint text WRAPS** within
      the column instead of dragging the window wide.
   7. **Favorites star** [A] → regression smoke (user-verified
      2026-12-05) — star an app in the catalog, toggle the
      **Favorites** filter (favorites ∩ search; client-local, per host).
   8. **Sleep — LAST live power test** [A] → power UI → **sleep** →
      EXPECT `session.power action="sleep" state="accepted"` in
      host.log. (The 2026-12-04 bug logged `privilege_denied` on the
      FIRST power request of every host process; the fix is already
      live-verified on the Windows runner —
      `Win32PowerSmoke.FirstCallNotWronglyDenied` = Passed at
      `e04ff2ce6b3d50756477520694524f9d32650251`, real token, not
      skipped — this step confirms the full client-driven path
      end-to-end.) → then verify the PC is UNREACHABLE (ping/ssh).
   9. **Shutdown** [H non-cancellation / A verification] → wake the PC
      (power button) → power UI → **shutdown** → a **10-SECOND
      CANCELABLE DIALOG APPEARS AT THE PC CONSOLE — DO NOT click
      cancel** (it completes on its own) → verify the PC is
      UNREACHABLE.
8. **(h) PC END STATE: OFF** after the shutdown step. (The Mac mini
   stays ON.)

Done = the E2E checklist (g) has run end-to-end on this image. Items
1–6 below are the per-item records (several are satisfied BY this
re-run; item 6 — second Mac — is independent).

---

## 1. One-time WGC consent for the production `rwh-host.exe`

- **STATUS (2026-12-06):** PENDING for the current image (the 9b8cca4
  encode-crash-fix build — sha256
  `96e4377afa88f12e45854adc5a97fb615e0283d17bc24b8c26ae354ea43dda30`) —
  re-run step (d). The prompt MAY NOT appear: with the previous image
  the same-session capture passed without a consent-store entry; if it
  does appear, click Allow once. Consent is per-IMAGE and the image
  rotated AGAIN at the ENCODE-CRASH-FIX merge (`9b8cca4…`) after the
  SLEEP-FIX merge (`e04ff2ce6b3d50756477520694524f9d32650251`): a
  grant to any older image — including the SUPERSEDED `d3c81209…`
  image (sha256
  `d3c81209c23641b737881ed313c89d06deae61c66040ced000a3fbebfbe902a3`),
  the `66f6aeca…` image (sha256
  `66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be`),
  or the `dec3167d…` image — or to a test binary does NOT cover the
  new image.
- **WHAT.** Grant the one-time Windows.Graphics.Capture consent for the
  production `rwh-host.exe` image, on DESKTOP-PC, in the INTERACTIVE
  user session (not over SSH).
- **WHY.** WGC consent is per executable IMAGE and
  session-0-incompatible (Host `docs/TROUBLESHOOTING.md` §4/§6): a
  consent given to a test binary does NOT cover the production exe,
  and the prompt can only be answered at the PC's desktop.
- **HOW.** Re-run step (d): launch an app from the client; when
  Windows asks for screen-capture consent for `rwh-host.exe`, ALLOW it.
  The grant is one-time and remembered for that image.
- **EXPECTED.** The prompt appears once (if at all); after Allow, the
  app window streams video (a later `rwh-host.exe --selftest` run in
  the user session would show a LIVE-CAPTURE segment instead of the
  honest-skip).
- **UNLOCKS.** Items 3–5 (real-capture + input evidence), and any
  future run of this production image (consented until the image
  rotates again).

## 2. Real cross-machine WGC E2E (Mac mini → DESKTOP-PC over the LAN)

- **STATUS (2026-12-05):** PENDING THE RE-RUN. A headless probe run was
  done during the 2026-12-03/04 live session: 0 decoded frames — BY
  DESIGN at the time (the host's share-gate never re-evaluated
  visibility and WGC had no periodic frame request — both fixed +
  merged in the `6b9e7dba0276f3de8edeced6f495a30ff389ad2f` video fix);
  the 2026-12-04 all-fail state was the D3D12 encoder (ENC-FIX merged,
  but D3D12 itself only recovers after the physical power-cycle — re-run
  step (a)). The probe remains available for machine-readable evidence
  and should decode real frames once an app window is shared after the
  re-run.
- **WHAT.** The full real chain: WGC capture → Media Foundation H.264
  encode → §9 media channel (TCP 47988, AES-256-GCM) → VideoToolbox
  decode, verified headlessly by the probe (non-loopback).
- **WHY.** Machine-readable decode evidence (frame counts, FPS,
  errors) of the real LAN chain — the UI re-run shows pixels, the
  probe numbers the pipeline.
- **HOW.**
  1. Host running in the PC's user session (re-run step (b)) with an
     app window shared (re-run steps (e)–(g)2–3).
  2. On the Mac mini, from the repo root:
     ```
     cd remote-windows-client
     swift run RemoteWindowsMediaProbe <DESKTOP-PC-LAN-address> \
       --pairing-code <6-digit code> --host-name DESKTOP-PC
     ```
     The 6-digit code: PC tray → "Show pairing code…" (TTL 300 s;
     3 failed attempts → 60 s lockout — Host
     `docs/TROUBLESHOOTING.md` §3; the code is secret — never written
     to the repo). The probe pairs over 47987, opens 47988, decodes
     for the default 30 s window (`--duration N` to change), and
     prints a secret-free JSON decode report. Alternative:
     `--session-key-hex <64-hex>` skips signaling/pairing entirely
     (see `--help`).
  3. Ensure the Windows firewall allows inbound 47987+47988 from the
     LAN (re-run step (c); Host `docs/TROUBLESHOOTING.md` §2 — a
     blocked 47988 is the single most common "no video" cause).
- **EXPECTED.** Exit 0 + JSON `decodedFrameCount ≥ 1`,
  `decodeErrorCount: 0` (real pixels, real H.264, real GCM channel).
- **UNLOCKS.** Citable real-world FPS/latency figures.

## 3. Real UI on a display

- **STATUS (2026-12-05):** PENDING THE RE-RUN on this image. All prior
  blockers are FIXED and merged: the below-fold / unscrollable main
  window + the media label stuck until the channel opened (UI fix @
  `b2ef690a38c07829d7059487bffcdf0dd146a46f`), the host-side "0 live
  frames" defect (video fix @
  `6b9e7dba0276f3de8edeced6f495a30ff389ad2f`), the encoder start-failure
  diagnostics + fallback (ENC-FIX @
  `6e7fef44b4e60165379f99c3c4e121d43d64c4ef`), and the two
  HI-BOX-CLIENT defects — the close button that did nothing visible
  (teardown-on-ok for MAIN windows) and the non-resizable,
  fps-hint-dragged-wide window (`.resizable` + min 560×240 + wrapping
  hints) (@ `a14328390c269df04db71ac6252581fe6a50c905`). The re-run
  procedure above IS this item.
- **WHAT.** Launch the packaged macOS Client on a display-connected
  Mac, pair with the PC, and watch the live video in the macOS window.
- **WHY.** The build machine is headless — the full UI has never been
  run by an agent (the release smoke only proves launch + resource
  resolution). This is the plan's human-in-the-box test.
- **HOW.**
  1. On the Mac mini (the build box), the current package is
     ALREADY in place: `remote-windows-client/dist/RemoteWindows.app`
     (inner binary `Contents/MacOS/RemoteWindowsApp` sha256
     `c2688605e59f9be7693f3a6bbb169efd87d9324f15ee7ca73e7c57377a45c24e`;
     zip `RemoteWindows-7ce7ffcb00c8a6b452fe59418b785b991113e98b.app.zip`
     sha256
     `0fb6d5ac24984a3a203398469febb6f8efc732c5ecebafdba558953ea5a5ec42` —
     not byte-reproducible across re-archives, inner binary is
     canonical). Rebuild if you want a fresh package:
     `sh remote-windows-client/tools/package_app.sh` → `STATUS
     package_ok`.
  2. Launch: `open remote-windows-client/dist/RemoteWindows.app`,
     then follow the re-run procedure steps (e)–(g) (Connect on the
     remembered DESKTOP-PC row → fresh code from the PC tray → Paired
     → Applications → Launch → WGC consent if prompted → video → the
     full checklist).
  3. Interact: click into remote windows, type, move the mouse; check
     multi-window presentation (z-order, dialogs above parents,
     modality); scroll the main window (Applications is below the fold
     on short screens); exercise the favorites filter (check
     "Favorites" → the table shows favorites ∩ search; star a row to
     add it — client-local, per host) (verified 2026-12-04/05 — see
     client STATUS.md features list); use the catalog's Close column
     (2nd column) on an open app (FR-12 graceful close); resize the
     video window (min 560×240; the fps hint wraps).
- **EXPECTED.** Live video visible in the macOS window (the "Video
  channel" line reaches `video.channel.open`); keyboard/mouse input
  round-trips to the focused remote window.
- **UNLOCKS.** Visual acceptance of the whole chain (capture → encode
  → channel → decode → display → input back).

## 4. Real-machine power + display-state spot checks (on the PC)

- **STATUS (2026-12-05):** PENDING — now covered BY the re-run: step
  (g)8 (sleep, LAST live power test) + step (g)9 (shutdown with the 10 s
  cancelable dialog — DO NOT cancel). The PC is currently ON (re-verified
  2026-12-05) — but the re-run starts with a full power-cycle anyway
  (step (a), D3D12 recovery).
- **WHAT.** idle → resume, and display sleep → wake while a session is
  (and is not) connected; the client-driven sleep + shutdown requests.
- **WHY.** The suites cover the logic (bounded reconnect, session
  isolation, no auto-retry); real hardware power/display transitions
  are exactly what no automated run has exercised.
- **HOW.** On the PC: (a) with NO session connected: sleep the PC,
  wake it, check the host is back (tray icon; `netstat -ano |
  findstr :47987` shows the listener); (b) with an ACTIVE session
  connected from the Mac: sleep the display, wake it, and watch the
  client; (c) the client-driven path IS re-run step (g)8–9: power UI
  → SLEEP (expect `action="sleep" state="accepted"`; the 2026-12-04
  first-call `privilege_denied` bug is fixed at
  `e04ff2ce6b3d50756477520694524f9d32650251`), verify
  unreachability, wake (power button), power UI → SHUTDOWN (the
  10 s CANCELABLE dialog at the console — DO NOT cancel), verify
  unreachability. After a full reboot the PC may be unreachable until
  the on-logon `netfix_wired` task restores the wired IP (Host
  `docs/TROUBLESHOOTING.md` §8).
- **EXPECTED.** Capture/session reconnects cleanly after wake (the
  client shows an honest reconnect / re-pair, never a hang); NO zombie
  host process (`Get-Process rwh-host` shows one healthy instance).
- **UNLOCKS.** Real-hardware confirmation of the power/display-state
  recovery paths.

## 5. (optional) Real-machine input round-trip with a named app

- **STATUS (2026-12-05):** PARTIALLY DEMONSTRATED — during the
  2026-12-03/04 live run the Mac mouse DID move the PC mouse (input_event
  routing verified live); the full named-app TYPING check: exercise it
  during the re-run — once re-run step (g)2–3 shows video, click into
  the remote window and type a test string.
- **WHAT.** Type/click through the client into a specific Windows app
  on the PC.
- **WHY.** The `input_event` path is unit/wire-verified; landing
  input in a real target window (and named-app launch) is
  human-gated.
- **HOW.** Use the re-run: pick a catalog app — **UGREEN NAS
  recommended** (in the catalog; its window tracking was verified
  working; NOTE: the Windows 11 Notepad is a UWP/MSIX app and is NOT
  in the catalog — see Known limitations) — Launch it (re-run step
  (g)2) or open it at the PC console, then click the remote window to
  focus it and type a test string; try the client's catalog launch for
  that app and dismiss it.
- **EXPECTED.** Keystrokes/clicks LAND in the target app. Capability
  honesty: the host advertises `input_event` only when it routes it —
  if you observe the client offering input, confirm it reaches the
  target window (a client offering input that never lands is a
  capability-honesty defect — report it).
- **UNLOCKS.** Named-app acceptance (HUMAN:APPS) + real input-loop
  confirmation.

## 6. (optional) Second-Mac / other-hardware spot check

- **STATUS (2026-12-05):** PENDING.
- **WHAT.** Install + launch the client on another Mac (a second
  Apple Silicon Mac, if available).
- **WHY.** The client is arm64 (Apple Silicon, CLT-built); the Mac
  mini is the primary build/test box and other Macs are secondary
  supported targets whose smoke was NOT run.
- **HOW.** Copy
  `dist/RemoteWindows-7ce7ffcb00c8a6b452fe59418b785b991113e98b.app.zip`
  (or the `.app`) to the other Mac, unzip, launch. Gatekeeper note:
  on ANOTHER Mac, an ad-hoc-signed app from an unidentified
  developer is blocked until right-click → Open (no Developer ID /
  notarization in v0.1.0). The Intel build is EXPLICITLY OUT OF SCOPE
  for v0.1.0 — the binary is Mach-O thin arm64, so an Intel Mac cannot
  run it; if no other Apple Silicon Mac is available, skip this item.
- **EXPECTED.** On the other Apple Silicon Mac: the app installs,
  launches, and can pair (re-run flow).
- **UNLOCKS.** Secondary-target compatibility confirmation.

---

## Known limitations (v0.1.0)

- **UWP/MSIX apps are absent from the catalog.** The catalog walks
  Start-Menu `.lnk` shortcuts only (`win32/catalog/StartMenuSource.cpp:124-164`
  — the walk parses only `.lnk` files, :159): 84 classic apps on
  DESKTOP-PC (forensically verified 2026-12-04). UWP/MSIX apps (e.g.
  the Windows 11 Notepad — `Microsoft.WindowsNotepad` IS installed on
  the PC) do not appear and cannot be launched from the client.
- **Bootstrapper-style apps may not produce a video window.** Window
  tracking correlates a window to the launch session by EXACT
  launcher pid (`core/window_registry.cpp:450`,
  `correlateWithSession`) — an app whose launcher process differs
  from its UI process (bootstrapper/helper pattern) gets no
  `window_announce`, hence no video window (input works for the
  windows that DO announce).
- **Remote app close is GRACEFUL-ONLY (by design).** FR-12 (protocol
  0.2.0, 25 kinds): the catalog's **Close column (2nd column)** sends a
  paired `close_app`; the host posts a normal `WM_CLOSE` to the main
  window of an app IT launched + tracks — launch-registry scoped
  (`app_id` + optional `application_session_id`, never a pid/hwnd/path/
  command), and the app decides how to quit (its unsaved-data dialog
  stays AT THE PC). **NO force-terminate in v1** (the plan forbids
  force-closing applications by default; force is a documented FUTURE
  extension only). The video window's close button is a DIFFERENT path:
  on a MAIN window it performs `stop_streaming` only (the client
  tears down the presentation locally — the app keeps running on the
  PC; a late `window_remove` is an idempotent no-op).
- **WGC consent is per-image.** Any future host rebuild (a new
  `rwh-host.exe` image) needs a fresh one-time consent grant at the PC's
  console.
- **The host has NO auto-start.** Verified 2026-12-04 (no HKCU/HKLM
  `CurrentVersion\Run` entry and no scheduled task for rwh-host) — it
  is started manually with the command in re-run step (b); after a PC
  reboot, nothing restarts it.

## PC state (as of this update)

DESKTOP-PC is **ON** (re-verified over SSH 2026-12-06) — it served the
2026-12-04/05 live E2E sessions (host.log 2026-12-04 08:40–18:29Z) and
the 2026-12-06 live session, in which the SUPERSEDED e04ff2ce-era
image CRASHED (`0xc0000374` STATUS_HEAP_CORRUPTION — WER dump
preserved; see the artifacts section). The NEW staged image is in
place (staged + independently `Get-FileHash`-verified 2026-12-06):
`C:\rwh\release\9b8cca4d803228fbcf5c1d74f595091d642c3bbe\rwh-host.exe`
(sha256 `96e4377afa88f12e45854adc5a97fb615e0283d17bc24b8c26ae354ea43dda30`,
3,149,824 bytes). The crashed host process is gone (there is NO
auto-start) and the NEW image has NOT been launched for the re-run yet
— step (b) does that at the console. D3D12 is VERIFIED ALIVE on the
CURRENT boot (probe — all adapters S_OK; step (a)), so the next re-run
does NOT need a power-cycle this time; it is the console launch of the
staged image (step (b)) + the one-time WGC consent IF prompted (step
(d)) + a fresh firewall prompt IF it appears (step (c); the new exe
path = first listen). **END STATE after the re-run: the PC is OFF**
(re-run step (h)). The Mac mini stays ON. The 2026-12-04 shutdown event
itself (shutdown command + output, ssh-fail + ping verification,
auto-start check) remains recorded in
`remote-windows-host/docs/STATUS.md` (its dated closeout entry).

---

## Reporting evidence back

Paste the machine-readable outputs (the probe/selftest JSON verbatim,
`Get-FileHash` output, the host.log audit lines, the UI status-line
strings) and screenshots of the video window into the project (chat or
the repo). **Do NOT paste the 6-digit pairing code or any session
key** — they are secret (one-time code; derived key) and must never be
written into docs, chat, or commits (Client `docs/TROUBLESHOOTING.md`
§8).

**Honest limitation.** Until the re-run above is done on this image,
the current version is **"agent-verified, human-unconfirmed on this
image"**: every automated baseline is green at the current code head
`9b8cca4d803228fbcf5c1d74f595091d642c3bbe` (main
`109b3987b9d59278d8331dcdea704505066d1007` carries it docs-only), the
sleep fix is live-verified on the Windows runner (`Win32PowerSmoke
|.FirstCallNotWronglyDenied` = Passed at
`e04ff2ce6b3d50756477520694524f9d32650251` — history; the fix is an
ancestor of the current image), and the user verified favorites + the
10 s cancelable shutdown dialog live on 2026-12-04/05 (the user
CANCELLED that shutdown — it did not complete) — but no agent-run has
ever produced real WGC pixels on a real display (the 2026-12-06 live
session on the SUPERSEDED image crashed inside the encoder,
`0xc0000374`, before completing), and the live E2E for this image
(video on UGREEN NAS / NVIDIA App / Clash Verge, close button,
close-app, sleep, completed shutdown) is QUEUED behind the human
console re-run (steps (b)–(g); NO power-cycle needed for the current
boot — D3D12 verified alive, step (a) is the standing remedy for
future soft boots).
