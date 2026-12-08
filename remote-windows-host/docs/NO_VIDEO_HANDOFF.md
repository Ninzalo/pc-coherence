# NO-VIDEO Investigation & Handoff (pc-coherence)

**Date:** 2026-12-07 · **Image under test:** V4 `f6b8179` · **Author:** orchestrator (Hermes)
**Companion to:** `STATUS.md` (ledger) and the `pc-coherence` / `pc-coherence-e2e-run` skills.

This document is the single durable handoff for the "box has no video"
investigation. It captures the deployed state, the full root-cause chain that
was fixed, the current end-to-end verdict, the remaining blockers with concrete
next steps, and all operational knowledge a future session (agent or human)
needs to resume. **Read this before touching the no-video path.**

---

## STATUS: RESOLVED (2026-12-08) — VIDEO FLOWING, proven by the decisive V7 E2E re-run

**VERDICT: VIDEO FLOWING: YES.** The "box has no video" investigation is
RESOLVED. The decisive V7 E2E re-run (delegation `deleg_a696fd9a`) PASSED
every stage — including RENDER, the stage V6 failed. Everything below this
banner is the historical record as of 2026-12-07 (V4 `f6b8179`): it is kept
intact for the root-cause chain and operational knowledge, but its
"VIDEO FLOWING: NO" verdict (§0) and its §4 blocker list are SUPERSEDED by
this section.

### Proof — decisive V7 E2E re-run (2026-12-08, delegation `deleg_a696fd9a`)

Setup: the Windows Host was recovered from a runtime wedge (restart; fresh
host PID 9296 — see "Host wedge recovery" below), the rebuilt V7 macOS
Client (binary sha256
`fb4c6813494524fa1c2a561b37d57e9f6a34ca1a4f68f0359c1f5dc4bcf176e9`, built
from main `3d43f2a`) was re-paired with a fresh masked code, and Character
Map was launched via the client catalog. All stages PASS:

- **RENDER (the stage V6 failed): PASS.** The video window shows live
  Character Map content — **NON-BLANK** (meanLum **204**, **3330 distinct
  colors**, vs the V6 blank baseline meanLum 39.00 / 1 distinct color);
  **CORRECT COLORS** (body meanRGB 200/205/208 — neutral greys/whites with
  black glyphs, NO green/magenta YUV-misread cast); **LIVE** (temporal
  pixel diffs **6.5–7%** between captures; a frozen frame would be ~0%).
- Client decode ~45 fps (sustained 47–52 pre-resize), Queue 0, Latency
  2–3 ms.
- VideoPresentation os_log **CLEAN** — ZERO render/texture-wrap/present
  failures (the silent per-frame drop that blanked V6 is gone; render()
  never hit an early-return).
- Delivery healthy: media_stats `packets_sent` ≈ `frames_stored`
  (delta ≤ 2), `obsolete_drops` FROZEN (929, drops_delta 0),
  `delivered_fps` 40–48, streams 1.
- Pairing PASS (fresh code, "Connection: Paired" + "Video channel: Open");
  capture PASS (`window.announced` + `capture.share_ok`); encode PASS
  (encoder "H264 Encoder MFT", keyframes incrementing).
- Interaction: "Resize Remote Window" verified on BOTH sides (client UI
  note "Remote window resized to 452 x 401 px" + host `session.resize
  ok=true`), 1.74% video pixel change.

### The full fix chain (each layer fixed + proven; all on main)

- **V3** — hidden-helper-window stole the capture anchor (capture never
  started): visible-preferred anchoring + even-geometry normalization +
  capture-admission observability. Integration `aae58b3`.
- **V4** — WGC cadence redraw omitted RDW_INVALIDATE (1 frame over 47,003
  requests): async `RDW_INVALIDATE|RDW_ALLCHILDREN` cadence. Integration
  `f6b8179`.
- **V5** — hardware AVC DX12 encoder broken on this platform (Win 11 Pro
  26H2 build 26300.10075 + RTX 5080): software-first H264 MFT + seq-reset
  starvation fix. Integration `ce0a7fb`.
- **V6** — host delivery starvation (20 ms poll + one frame/tick + blocking
  sendAll, no timeBeginPeriod): event-driven push loop; client decode
  0.5 → 45.5 fps. Integration `1814204`.
- **V7** (the last layer) — the client texture wrap passed (0,0,0) dims to
  `CVMetalTextureCache` → `kCVReturnPixelBufferNotMetalCompatible` (-6684)
  → nil texture → render() silently dropped every frame (BLANK), plus
  VideoToolbox emitted 420v misread by the bgra8Unorm shader (wrong
  colors). Fixed with real `CVPixelBufferGetWidth/Height` dims + 32BGRA VT
  output + os_log on every render() early-return. Integration `3d43f2a`
  (code head `8d92021`).

### Host wedge recovery (context — NOT a V7 defect)

The FIRST V7 E2E attempt was BLOCKED by a host runtime wedge. The old host
(PID 12844) was alive/healthy but its window scanner froze (zero
window/capture events for ~58 min) with a leaked WGC session, following a
close_app storm (close_refused/close_failed). Recovered by restarting the
SAME V6 image in place (no rebuild) as PID 9296; scanner recovery proven
(startup sweep tied the charmap window by exact 452x401 geometry). The
wedge's ROOT CAUSE is PRESERVED BUT UNFIXED at
`C:\rwh\diag\v6-wedged-host-stderr-preserved-20261208.log` + the wedge
window of `host.log` — it could recur if close_app is exercised.

### OPEN follow-ups (non-blocking; recorded, NOT fixed)

1. **Host wedge root cause** (close_app storm → leaked WGC session →
   window-scanner freeze) — evidence preserved for analysis, NOT fixed;
   could recur if close_app is exercised. Owner: H-NET/H-FOUND (Windows
   Host).
2. **Client auto-adjust frame-rate target runaway** — target ran
   200 → 240 (the cap) against a ~45 fps pacer on a static window. Benign
   (the client was NOT stalled: Queue 0, Latency 2–3 ms) but worth a
   policy review. Owner: C-PERF/C-WINDOWS (macOS Client).
3. **One transient `capture.encoded_error` reason="encoder_wedged_leaked"**
   — self-healed in ~2 s via the known MFT 10 s-no-output hard-stall path
   (`win32/video/h264_encoder_mf.cpp`); monitor for recurrence. Owner:
   H-FOUND (Windows Host).

---

## 0. BOTTOM LINE (read this first)

> **SUPERSEDED (2026-12-08):** everything in this section is the historical
> 2026-12-07 V4 record. The investigation is RESOLVED — video now flows
> end-to-end; see the RESOLVED banner at the top of this document.

- **VIDEO FLOWING END-TO-END: NO** (as of the 2026-12-07 V4 E2E).
- **The V4 cadence fix IS PROVEN WORKING at the capture level.** WGC now
  delivers frames (`arrived=24228`, `frame_req=15821`, every drop stage zero).
  The original no-video root cause (cadence never invalidated the window →
  `arrived=1` over `frame_req=47003`) is **definitively fixed and disproven**.
- **The failure has MOVED DOWNSTREAM** from capture to the **encoder**:
  an *environmental* GPU/D3D12 failure (`encode_failed 0x887A0005`
  DXGI_ERROR_DEVICE_REMOVED ~35 s into streaming, then permanent
  `0x887A0020` DXGI_ERROR_DRIVER_INTERNAL_ERROR). The software-encoder
  fallback surface also delivered **0 frames to the client** (a second,
  client-side stream-state issue — see §4).
- **A host memory leak** compounds it: working set ballooned ~20 MB → ~1.65 GB
  during the encoder-stall phase and **plateaued at ~1.63 GB (not freed)** —
  a recurrence of the stuck-growth pattern, worse than the prior ~1.1 GB.
- **User directive in force:** "after the e2e test document everything you need
  for the future work and stop." Work was stopped here. No V5 fix, no reboot,
  no driver work was performed. The next steps below are for *future* work.

---

## 1. CURRENT DEPLOYED STATE (verified 2026-12-07, end of E2E)

### PC `DESKTOP-PC` (192.168.100.139, SSH user `Ninzalo`, key `~/.ssh/id_ed25519_pc`)
- Windows 11 Pro, **26H2 build 26300.10075 (Insider, flighting FX:124117A5)**;
  `HiberbootEnabled=0`; network profile `TP-Link_4A18` / Public. **PC is ON.**
- **Running host:** `rwh-host.exe` **PID 3808**, Console **session 1**, started
  2026-12-07 22:24:31 local (19:24:31 UTC). TCP `0.0.0.0:47987` + `:47988`
  LISTENING on 3808. Catalog **86 entries / revision 89**.
- **Running image:** `C:\rwh\release\f6b81794ebe3477f1575ac9cf1a9b4a7c6077531\rwh-host.exe`
  — sha256 `05051bfce2b98da18a99c87f533fc7cefdcd5cfc4ac7f73307cb4a489622c793`,
  3,206,656 B (RUNSHA-verified against the running process).
- **Host working set:** plateaued ~**1.63 GB** after the E2E encoder-stall phase
  (leak — see §4.3). Not currently growing monotonically.
- **Paired** with the Mac client (peer `192.168.100.156`, client pid 62588);
  client shows "Connection: Paired / Host: DESKTOP-PC / Video channel: Open";
  video window present but **blank**. Pairing epoch rotated at the 22:24:31
  launch; code TTL 300 s single-use.
- `charmap.exe` left **running** (PID 12944, session 1). UGREEN NAS not running.
- **Firewall rules (all Enabled):** `RWH-Host-b979d0c` (LocalPort Any shape),
  `RWH-Host-659e81f` (47987 47988), `RWH-Host-aae58b3` (47987 47988),
  `RWH-Host-f6b8179` (47987 47988 — current). All program-scoped to their
  staged exe; no address widening.
- **Checkout:** `C:\rwh\pc-coherence` detached @ `f6b8179`, clean. `C:\rwh\build`
  holds the c51b18c/f6b8179 binaries (cmake 4.5.1 + ninja 1.13.2; VS 2026
  BuildTools; SDK 26100). cmake/ninja are NOT on the default ssh PATH
  (`C:\Programs\cmake\bin`, `C:\Programs\ninja`) — the runner PS handles env.
- **Logs / evidence:**
  - `C:\Users\Ninzalo\AppData\Local\RemoteWindows\host.log` (UTC structured).
  - `C:\rwh\rwh-host-stderr.log` (`[wgc]` / `[h264-enc]` lines).
  - `C:\rwh\diag\v3_host_stderr_preserved.log` (6,418 B — the prior V3 host's
    stderr, preserved before truncation; shows the `0x887A0020` / QSV
    `smoke_queue_full` / software-MFT-fallback chain).
  - `C:\rwh\diag\media_f6b8179-out.log` (the GREEN deploy media-test run).
  - `C:\rwh\diag\wgc_probe.cpp`, `run_diag2.ps1/.bat` + out-logs (DIAG probes).

### Mac repo `/Users/nnzalo/pc-coherence`
- **main == origin/main == `f6b81794ebe3477f1575ac9cf1a9b4a7c6077531`** (V4
  merge record), clean, single worktree.
- Client app `/Users/nnzalo/Applications/RemoteWindows.app`
  (bundle `com.pc-coherence.remotewindows`); client tree **unchanged by V4**
  (zero client edits), so the existing build is current.
- **In-flight by someone else — DO NOT TOUCH:** remote branch
  `agent/C-WINDOWS/HI-BOX-CLIENT-FIXES`.

### Image hashes (for any future deploy/rollback)
| Tag | Commit | rwh-host.exe sha256 | Size | Note |
|---|---|---|---|---|
| **V4 (current)** | `f6b8179` | `05051bfc…9622c793` | 3,206,656 B | running |
| V3 | `aae58b3` | `AAFC6D4A…AD18B376F95` | 3,206,656 B | anchor+geometry fixes |
| encoder-fix | `659e81f` | `4ADBFE92…DEEAEAB6` | 3,190,784 B | sync-MFT fallback |
| old | `b979d0c` | `79A189EB…079E358E2` | 3,166,208 B | |
| **BANNED** | — | `d3c81209c23641b737881ed313c89d06deae61c66040ced000a3fbebfbe902a3` | — | **crashed 0xC0000374 on 2026-12-06 — NEVER launch** |

Stale stable path `7410B398…` — do not use.

---

## 2. E2E VERDICT (2026-12-07, V4 `f6b8179`, Character Map)

Full child transcript: `~/.hermes/cache/delegation/live/deleg_709b1657/task-0.log`.

- **Pairing:** PASS. host.log chain `session.hello` → `session.pairing
  accepted="true"` → `session.catalog entries="86" revision="89"` →
  `media.handshake_accept` → steady heartbeats. Client "Video channel: Open";
  media socket ESTABLISHED.
- **Launch:** Character Map `app-58fe1de16f6f4f31`, `session.launch
  state="started"`; charmap.exe running (PID 12944).
- **Observability chain (visible main `c5e43d96`, 465x538):**
  `window.announced` → `capture.encoder_selected "Microsoft AVC DX12 Encoder"`
  → `capture.share_ok`; hidden 5x5 helpers correctly `capture.gate_rejected
  reason="not_visible"`. (No explicit `capture.anchor` event this run — the
  anchor succeeded implicitly via share_ok on the visible main.)
- **THE CADENCE FIX IN PRODUCTION — `[wgc] stop` table VERBATIM:**
  `arrived=24228 wait_ok=24228 null=0 size_skip=0 qi_fail=0 copy_fail=0
  emitted=24228 handler_err=0 frame_req=15821`. **V3 signature GONE.**
- **frame_rate measured:** `2.115686` then `0.966658` (frames flowed) then
  `0.000000` after the encoder died. (NOT the V3 permanent-0.000000-from-start.)
- **ENCODER FAILURE:** `19:43:52Z WARN capture.encoded_error
  reason="encode_failed 0x887A0005"` (DXGI_ERROR_DEVICE_REMOVED), ~35 s into
  streaming, single event; encoder output ceased.
- **CLIENT:** "Target 160 fps - **Host 0.0 fps - Decode 0.0 fps** - Queue 0" —
  ZERO frames reached the client/decoder. Video window **BLANK** in every
  capture (5627 and recreated 5650); two-capture comparison blank in each pair.
- **FALLBACK:** after close/recreate, `capture.encoder_selected` fell back to
  software `"H264 Encoder MFT"` (`avc_dx12: d3d12_create_device_failed
  0x887A0020; qsv: smoke_queue_full` x2; `smoke ok`) + `share_ok` — but the
  recreated surface **STILL delivered 0 frames** to the client.
- **CONSENT:** PASS — `[wgc] start err=none`, no `consent_required`, no PC
  consent prompt (`graphicsCapture*\NonPackaged=Allow` in force).
- **Interaction proof:** NOT FEASIBLE (blank window → no glyphs to click).
- **Secondary:** close → `stop_streaming state="ok"` + window closed, BUT the
  client **auto-recreated** the video window (5650) while charmap ran. Resize
  NOT-RUN (post-recreation confused state). Favorites star AXPresent but the
  column is **clipped off the right edge** at 612 px width (UI finding).
  Crash-watch PASS (no new host dumps; PID 3808 + client stable).
- **Deploy-time contrast:** the interactive media test
  (`WgcCaptureH264.LiveWgcEncodeToMediaChannel`) was **GREEN** right after the
  clean host restart (`encoded_total=56`, hardware AVC DX12, `arrived=61`) —
  but the **production path recurred** with `0x887A0005` ~35 s in. So a clean
  host restart alone did NOT durably unblock the encoder.

---

## 3. ROOT-CAUSE CHAIN FIXED (the full investigation)

Each layer was diagnosed, fixed (TDD where possible), integrated, deployed, and
re-verified. Commit SHAs are on main.

1. **Encoder dead (sync-MFT hard-fault).** The in-box Microsoft AVC DX12 /
   software H264 MFTs hard-faulted (SEH 0xc0000005) under "pull while feeding".
   Fix: sync-MFT fallback path. Commits `0b43cb3` (fix) + `521d987` (gate test
   sync-aware burst); merged `659e81f`. Software `H264 Encoder MFT` adopted;
   encoder gate 6/6. File: `win32/video/h264_encoder_mf.cpp`.
2. **netfix / "unidentified network".** Fixed + deployed (docs `670f124`);
   adapter stays connected with a correct IP; no disable-enable loop.
3. **Anchor theft by hidden helper windows.** UGREEN/Edge/psr own hidden
   non-zero-geometry (1097x562) helper windows; the session-anchor heuristic
   claimed the FIRST top-level window with no visibility check, so a hidden
   helper anchored and `explicitShareGate` rejected it **silently**. Fix: anchor
   prefers `visible && !minimized` + end-of-batch re-anchor sweep with
   demote/promote Reannounces. Commit `9309e14` (V3). Files:
   `core/window_registry.cpp/.hpp`.
4. **Capture-admission observability.** Gate rejections were silent;
   `window.announced` logged only the uuid. Fix: structured why-tokens
   (`explicitShareGateRejection`: wrong_kind/session_empty/not_visible/minimized/
   not_own_surface) + announced geometry fields. **No window titles logged**
   (house rule). Commit `40dac2b` (V3). File: `app/AppController.cpp`.
5. **Odd geometry rejected by 4:2:0 MFTs.** UGREEN visible main 913x607
   (odd×odd) was rejected (`negotiate_failed`). Fix: even/aligned geometry
   normalization + declared geometry/sample dims + drop oversized frames.
   Commit `18a37f2` (V3). Files: `core/encoder_geometry.hpp` (NEW),
   `core/nv12_convert.hpp`, `win32/video/h264_encoder_mf.cpp`.
6. **WGC cadence never invalidated the window (THE no-video root cause).**
   `WgcCaptureSource.cpp` cadence called `RedrawWindow(RDW_UPDATENOW|RDW_ERASE)`
   **without `RDW_INVALIDATE`** — RDW_UPDATENOW only processes the EXISTING
   update region; a freshly painted window has an EMPTY one → no WM_PAINT → WGC
   (content-change-driven) emitted only the initial composite. Live signature:
   `arrived=1` over `frame_req=47003`, `measured=0.000000` forever. The corrupt
   flags predate V3 (cadence unchanged since HI-BOX-VIDEO-FIX) — **no production
   run had EVER produced arrived>1.** Fix: async `RDW_INVALIDATE|RDW_ALLCHILDREN`
   (policy in NEW `core/cadence_redraw.hpp` `kCadenceRedrawFlags`; call site
   `WgcCaptureSource.cpp:720`; SDK-ABI static_asserts). Chosen over the sync
   variant (P2: `RDW_UPDATENOW` cross-thread block avg 5.8 ms / max 14.7 ms =
   teardown hazard). Commit `3f290cd` (V4). **PROVEN in production** (§2).
7. **Encoder pump gap.** Outputs were pumped only on a subsequent feed /
   `MF_E_NOTACCEPTING` / keyframe / stop; the manager worker NEVER pumped an
   empty gate, so a sparse stream's IDR stayed inside the MFT (zero packets).
   Fix: bounded idle pump — worker cv `wait_for(250 ms)` + `pumpOutputs(50 ms)`
   on the empty-gate path, via new `IVideoEncoder::pumpOutputs` default-no-op
   seam; sole-encoder-thread + no-pull-while-feeding invariants preserved.
   Commit `a0fac68` (V4). Files: `core/capture_session_manager.cpp`,
   `core/capture_encoder.hpp`, `app/PacedMfH264Encoder.hpp`,
   `win32/video/h264_encoder_mf.hpp`.
8. **encode_failed carried no HRESULT (undiagnosable).** Fix: log
   `"encode_failed 0x%08X"` (ProcessInput HRESULT). Commit `84753c5` (V4).
   File: `win32/video/h264_encoder_mf.cpp:1841`. **Proved its value** — it
   surfaced the previously-silent `0x887A0005` that is now the diagnosis anchor.

**Diagnosis tooling that worked:** the DIAG child's standalone WGC cadence-variant
probe (`C:\rwh\diag\wgc_probe.cpp`) reproduced the production failure exactly
(P1 production flags: 204 calls all TRUE, 0 frames, charmap CPU 0.0 ms/10 s) and
proved the fix variants on the live target (P2 sync+children 352 frames/10 s;
P3 InvalidateRect 337 frames/10 s). The repo's own hermetic WGC test repaints
from the OWNING thread with the invalidating flags — which is why tests passed
while production never flowed (the cadence path was untested until V4's
`WgcCaptureCadence.ProductionCadenceDrivesFrames`).

---

## 4. REMAINING BLOCKERS + CONCRETE NEXT STEPS (for future work)

### 4.1 PRIMARY — environmental GPU/D3D12 encoder failure
`encode_failed 0x887A0005` (DXGI_ERROR_DEVICE_REMOVED) ~35 s into production
streaming; the DX12 encoder is then **permanently broken** — on surface
recreation `D3D12CreateDevice` fails outright `0x887A0020`
(DXGI_ERROR_DRIVER_INTERNAL_ERROR). The deploy-time media test was GREEN after a
clean restart, but **production recurred** — so a host restart alone is NOT a
durable fix. This is environmental, NOT the cadence (cadence proven) and NOT a
code defect in the V4-touched files (the identical signature predates V4; the
V4 fixes changed nothing about it).
**Next steps (in order of preference):**
- (a) **GPU driver reset or full reboot** of DESKTOP-PC — requires human or
  explicit orchestrator sanction (the user said *stop*, so this was NOT done).
  A reboot is the cleanest test of "is this driver-state vs hardware?".
- (b) **Determine cause:** is the device removal triggered by the ~1.6 GB memory
  leak / encoder-stall cycle (§4.3), or is it a pure driver/OS issue on Insider
  26H2/26300? Check the System event log for TDR / display-driver events around
  the failure (prior runs found NONE in 2 h — argues against a classic TDR).
- (c) **Driver posture:** NVIDIA RTX 5080 driver `32.0.16.2147` (2026-11-28,
  recent OTA); Intel DCH `32.0.101.6127` (2024-10-11, STALE — QSV is dead at
  driver level, `smoke_queue_full`). Consider NVIDIA driver update/rollback;
  QSV revival needs the Intel driver (not required if the software encoder works).
- (d) **Code option (was deliberately NOT done in V4):** extend the encoder
  fallback to recover from `DEVICE_REMOVED`-after-start. WARNING: this touches
  the measured-fragile wedge/leak/recycle logic (HI-BOX-ENC-FIX / HI-BOX-ENCODE-
  CRASH-FIX history, SEH 0xc0000005). Only attempt with the full encoder test
  suite + interactive gate as guardrails.

### 4.2 Software-encoder fallback surface delivered 0 frames to the client
After the DX12 encoder died, the host correctly fell back to the software
`H264 Encoder MFT` (`smoke ok` + `share_ok`), but the recreated surface **still
sent 0 frames** to the client (Host 0.0 fps, Decode 0.0 fps, blank window).
Observed client state after recreation: the frame-rate **Window dropdown pointed
at the 5x5 helper** (`de7c2390`) instead of the main charmap window, and
frame_rate polling **stopped**. This smells like a **client-side stream
re-establishment bug** (window re-subscription / stream_id routing after a
video-window close→recreate cycle).
**Next step:** diagnose the client stream-state path —
`remote-windows-client/Sources/RemoteWindowsApp/AppController.swift`
(window_announce registration ~1961/1992/2035, streamID = first 2 bytes of
sha256(window_id) LE routing, `VideoSurfaceView.swift:110-116` last-frame
retention). NOTE: client tree is **C-* role owned** (C-FOUND / C-WINDOWS) —
route via an interface change request, not opportunistic edits. Also note the
in-flight `agent/C-WINDOWS/HI-BOX-CLIENT-FIXES` branch may already address part
of this — coordinate before duplicating.

### 4.3 Host memory leak (~1.6 GB retained)
Host WS ~20 MB → ~1.65 GB during the encoder-stall phase (19:43–19:52), then
**plateaued ~1.63 GB and was NOT freed** after the surface stopped. Recurrence
of the stuck-growth pattern, worse than the prior ~1.1 GB (the V3 host PID 10596
was also stuck ~1.075–1.1 GB and had to be force-killed). Likely tied to the
encoder-stall / WGC-session lifecycle (frames emitted into a dead encoder may be
retained; or a WGC session / frame pool is not disposed on surface teardown).
**Next step:** profile host memory under (i) encoder failure and (ii) repeated
surface stop/recreate; check `WgcCaptureSource` teardown + the frame-pool /
`CopyResource` staging buffers + any per-frame retention in the encoder path.
This may be the *cause* of §4.1(b) — investigate together.

### 4.4 Client auto-adjust runaway
With the queue empty (0 frames delivered), the client's auto-adjust policy
ramped the frame-rate **target 60 → 235 fps over ~9 minutes** (raising target as
the queue drains), increasing cadence pressure on a stream that could not
deliver. Target reset to 60 only after window recreation.
**Next step (client, C-* role):** cap the auto-adjust target or back it off on
sustained zero delivery, so a stalled stream does not amplify pressure.

### 4.5 Close-button auto-recreation (observed behavior)
Clicking the video window's close sent `stop_streaming state="ok"` and the window
(5627) DID close — the historical "Close sends stop_streaming while the Mac
window stays" defect was NOT observed in its original form. BUT the client
**auto-recreated** a Character Map video window (5650) while charmap was still
running. Recorded as observed behavior; decide whether recreation-after-close is
intended (if not, client C-* role).

### 4.6 Resize / mft_error retest (NOT done)
The historical `mft_error_00000000`-on-resize defect was **NOT re-tested** (the
stream was in a post-recreation confused state). V3 had shown `session.resize
560x420 ok=true` with no mft_error, but on an idle encoder. **Retest once a
healthy flowing stream exists** (after §4.1/§4.2 are resolved).

### 4.7 Favorites star clipping (UI finding)
The per-row Favorites (star) button (AX #26) is **clipped off the right edge** of
the 612 px-wide catalog window — only Name / Close / Status + a scrollbar render.
AXPress was delivered but the toggled state is not visually confirmable. **Needs
horizontal scroll or a wider window** (client UI, C-* role).

### 4.8 Observability gap (carried, did not bite)
The host source-IP admission-reject path (`signaling_server.cpp` acceptLoop)
logs nothing, so a rejected peer is indistinguishable from "never connected".
Pairing succeeded this run. **Next step (host, H-FOUND):** log admission rejections.

### 4.9 Stale docs to converge
`USER-ACTIONS.md` (~169, ~417) and the `STATUS.md` Pending-USER block still carry
old netfix / power-cycle / image-identity guidance from when deploys required
human action. Deploys are now done autonomously. **Converge these docs** (future
docs task) so they do not mislead.

---

## 5. OPERATIONAL KNOWLEDGE (how everything was done — reuse these)

### SSH / shell
- `ssh -i ~/.ssh/id_ed25519_pc Ninzalo@192.168.100.139`; **default shell cmd.exe**
  — wrap PowerShell as `powershell -NoProfile -Command "…"` inside single quotes.
- Avoid nested-quote traps (`$var`, `@{…}` get mangled through ssh→cmd→powershell);
  prefer short single statements, cmd-native (`tasklist`, `netstat -ano`,
  `findstr`, `reg query`, `qwinsta`, `certutil`, `Get-FileHash`), or
  `-EncodedCommand` (UTF-16LE base64) for multi-statement.
- Do NOT use `&` as a foreground separator in the Hermes `terminal` tool (split
  into separate calls). Retry transient SSH ≤5x/3 s. **rc=255 with a complete
  verbatim report is a benign CLIXML artifact.** `wevtutil qe` can fail "RPC
  server unavailable" → prefer `Get-WinEvent`.

### Interactive-session (session 1) execution — the proven pattern
Session-0 processes CANNOT see session-1 windows (EnumWindows artifact); WGC /
encoder / anything observing or creating windows MUST run in **session 1**.
Pattern: one-shot `schtasks` task (`/SC ONCE /TR <bat>`, LogonType Interactive,
RunAs Ninzalo) → **pure-ASCII CRLF bat** (scp'd, NOT echoed; SHA256-verify
local==remote) → `Start-Process … -RedirectStandardError … -WindowStyle Hidden`;
**delete the task immediately after launch** (process survives); verify absence.

### Deploy procedure (proven across 3 deploys)
1. Build at `C:\rwh\pc-coherence` checkout (runner `prepare -Sha <full>` +
   `build`; emits `RWH sha=…` + `RWH status=build_ok`).
2. `package` → stages `C:\rwh\release\<full-sha>\` (rwh-host.exe + 4 docs);
   `RWH status=package_ok` + artifact sha256 lines.
3. **Independent** `Get-FileHash` of the staged exe == manifest (case-insensitive).
4. Firewall `RWH-Host-<sha7>`: Inbound/Allow/Any, TCP, **LocalPort must be an
   array literal `@('47987','47988')`** (a `"47987,47988"` string fails "The port
   is invalid"), Program-scoped to the staged exe. Leave old rules intact.
5. **Preserve** the old host's stderr log before the launch bat truncates it.
6. **Stop the old host:** there is NO quit CLI (`--help` is usage-only; source
   allow-list `--port/--addr/--selftest/--probe-tray/--get-pairing-code`).
   Graceful `taskkill /PID` is **REFUSED by the OS** for this tray app ("can only
   be terminated forcefully") → `taskkill /F /PID` is sanctioned for our OWN host.
   Verify PID gone + ports released.
7. Launch the new image via the schtasks Interactive wrapper.
8. **Prove liveness:** new PID + ExecutablePath + session 1 (Get-CimInstance
   SessionId, `tasklist /V` Console, `qwinsta`) + ports LISTENING on the new PID
   + fresh host.log startup block (`catalog.ready`/`host.pairing_epoch`/
   `host.start`/`host.pairing_code_pipe`/`host.media_start`/`host.lan_posture`/
   `tray.icon`) + **RUNSHA** (Get-FileHash on the RUNNING image path == manifest).
9. Pairing-code mechanism **masked**: run staged exe `--get-pairing-code`
   (named pipe `\\.\pipe\rwh-pairing-code`); confirm rc=0 + 6-digit; report only a
   masked sha256 prefix; **NEVER write the code value anywhere**.
10. Consent **read-only** (`reg query`; write NOTHING, click NOTHING).
11. Cleanup: delete every task + temp script, **absence-verified**; keep release
    dirs + firewall rules + diag artifacts.

### Runner / tests
- `tools/windows-runner.sh` actions: `prepare` / `build` / `package` /
  `unit-tests` / `selftest` (emits `RWH …` status lines). Full Windows suite at
  V4 head: **457/457** (session-0 consent-gated WGC/media tests skip BY DESIGN).
- Interactive tests (run on the PC in session 1, NOT on Mac):
  - **Real-cadence WGC:** `win32_wgc_capture_test.exe` →
    `WgcCaptureCadence.ProductionCadenceDrivesFrames` (the test that closes the
    "cadence was never tested" gap; two-phase settle+measure growth≥10).
  - **Media end-to-end:** `win32_wgc_capture_test.exe --wgc-media` →
    `WgcCaptureH264.LiveWgcEncodeToMediaChannel` (WGC → PacedMfH264 →
    LatestFrameStore → MediaServer → in-process client). GREEN signature:
    `encoded_total>0` (e.g. 56), `au=1 keyframes=1` (test window goes quiet after
    ~56 frames — `obsolete_drops` high is expected, not a defect).
  - **Encoder gate:** `win32_h264_encoder_test` (synthetic frames; software MFT
    adoption; `EncodeSyntheticFrames`).
- **Win32 targets are NOT RUN on macOS (house rule)** — record as NOT RUN, never
  PASS. Mac gates: host `ctest` (V4 baseline **404/404**) + client `swift test`
  (**2515 checks / 26 suites / 0 failures**).

### Consent / pairing / GPU
- Consent (read-only): `appCapture` ABSENT; `graphicsCaptureProgrammatic
  \NonPackaged=Allow`; `graphicsCaptureWithoutBorder\NonPackaged=Allow`. WGC
  starts **ungated** (no prompt). Per-image consent *may* prompt on first
  production media use (unlikely given NonPackaged=Allow).
- Pairing: code TTL **300 s single-use**; **epoch rotates at every host launch**
  → the client must re-pair with a fresh code after each deploy.
- GPU: NVIDIA RTX 5080 `32.0.16.2147` (2026-11-28); Intel DCH `32.0.101.6127`
  (2024-10-11, stale — QSV dead). HRESULT vocabulary: `0x887A0005`
  DXGI_ERROR_DEVICE_REMOVED; `0x887A0020` DXGI_ERROR_DRIVER_INTERNAL_ERROR;
  `0xC0000374` heap corruption (banned-image crash); `0x80004002` E_NOINTERFACE;
  `0xC00D6D72` NEED_MORE_INPUT; `0xC00D36B5` NOTACCEPTING.

### E2E pitfalls (see also the `pc-coherence-e2e-run` skill)
- **UGREEN NAS is NOT a video vehicle** — it launches to tray/login-wait after a
  cold boot (no top-level window). Use **Character Map** (`charmap.exe`; catalog
  search "character") — a clean single-window app.
- The client window can open **OFF-SCREEN** (negative x on a left secondary
  display). Screenshot + vision-verify the layout BEFORE any coordinate click;
  **locate the Sleep (#8) and Shut Down (#9) buttons and NEVER click them**.
  osascript System Events repositioning fails `-1719` (terminal lacks assistive
  access) — reposition via the cua-driver window tools if needed.
- Catalog table rows are NOT exposed as clickable AX elements — use window-relative
  **coordinate clicks** and vision-verify the row highlight before Launch.
- The **`[wgc] stop` counter table is the decisive capture-liveness evidence**:
  high `frame_req` with `arrived≈1` = cadence/WGC failure (NOT encoder);
  `arrived` growing with `frame_req>0` and zero drop stages = capture healthy.
- V3/V4 observability vocabulary: `capture.anchor`, `window.announced`
  (surface_kind/visible/minimized/width/height), `capture.gate_rejected` reason
  tokens (session_empty/not_visible/minimized/not_own_surface), `capture.share_ok`,
  `capture.encoder_selected`, `capture.encoded_error`. Startup sweeps emit MANY
  `gate_rejected reason="session_empty"` lines — expected noise until a client
  session exists.
- Never log window titles/contents/typed text/pairing codes/secrets (house rule;
  V3/V4 log only window id / surface_kind / visible / minimized / width / height
  / counters / HRESULTs).

---

## 6. PIPELINE / REPO STATE

- **main == origin/main == `f6b81794ebe3477f1575ac9cf1a9b4a7c6077531`** (V4 merge
  record). History: `f6b8179` ← `c51b18c` ← `e4e5d5e` ← `84753c5` ← `a0fac68` ←
  `3f290cd` ← `0e97851` ← `aae58b3` (V3 merge) ← `549496d` ← `18a37f2` ← `40dac2b`
  ← `9309e14` ← `659e81f` (encoder-fix merge) ← `521d987` ← `0b43cb3` ← `670f124`.
- Merged branches: `HI-BOX-ENCODER-SYNC-FALLBACK` (`659e81f`),
  `HI-BOX-NO-VIDEO-FIX-V3` (`aae58b3`), `HI-BOX-NO-VIDEO-FIX-V4` (`f6b8179`).
- Protocol contract UNCHANGED throughout: canonical
  `remote-windows-host/protocol/remote_windows.proto` sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`; client
  pinned snapshot 30/30 OK. VERSION 0.2.0.
- Ownership: all V3/V4 edits were H-FOUND-line (core/*) or module-owner paths
  touched under explicit fix-scope authorization (win32/capture, win32/video,
  app/PacedMfH264Encoder.hpp) — ruled in-ownership by the V3/V4 integrations via
  the H-FOUND capture/encoder-fallback lineage. **Client-side next steps (§4.2,
  §4.4, §4.5, §4.7) are C-* role owned — use interface change requests.**

---

## 7. UNVERIFIED / OPEN QUESTIONS

- Whether a **reboot / GPU driver reset** durably clears `0x887A0005`/`0x887A0020`
  (the media test was GREEN post-restart but production recurred → restart alone
  may be insufficient; deeper driver/OS issue suspected). NOT tested (user said stop).
- Whether the **software-encoder 0-frames-to-client** is a client stream-state bug
  or an encoder-output issue (needs a healthy flowing stream to diagnose).
- Whether the **~1.6 GB leak** is encoder-stall-related or WGC-session-lifecycle-
  related (investigate together with §4.1(b)).
- **Favorites star** actual behavior (clipped, visually unverifiable).
- **Resize / mft_error** retest with a flowing stream.
- **QSV revival** (stale Intel driver; not needed if the software encoder works).
- **NVIDIA `activate=8000FFFF`** fault (distinct, uninvestigated).
- The exact internal error sequence of `encode_failed` x9 (deterministic count,
  consistent with the paced batch-feed structure; not fully traced).

---

## 8. HOW TO RESUME (suggested order for future work)

1. **Stabilize the encoder environment** (§4.1): reboot or driver-reset the PC
   (with sanction), then re-run the interactive media test
   (`--wgc-media`, ~75 s) to confirm `encoded>0`. If it recurs in production
   again, pursue §4.1(b)/(c)/(d).
2. **Fix the client stream-state** (§4.2) so the software-encoder fallback (and
   any recovered hardware encoder) actually delivers frames after a
   close/recreate cycle — coordinate with `agent/C-WINDOWS/HI-BOX-CLIENT-FIXES`.
3. **Re-run the decisive E2E** (this run's child as the template): pair, launch
   Character Map, confirm `[wgc]` arrived growing + client Host/Decode fps > 0 +
   NON-BLANK video window + interaction-driven pixel change.
4. **Then** the secondary items: memory leak (§4.3), auto-adjust cap (§4.4),
   resize retest (§4.6), favorites UI (§4.7), docs convergence (§4.9).

*End of handoff.*