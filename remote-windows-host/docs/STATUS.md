# Windows Host — STATUS

> **NO-VIDEO INVESTIGATION HANDOFF (2026-12-07, image `f6b8179` / V4):**
> end-to-end video is still NOT flowing, but the WGC-cadence root cause is FIXED
> and PROVEN in production (`arrived=24228`, `frame_req=15821`, zero drop
> stages). The failure has moved downstream to an environmental GPU/D3D12
> encoder fault (`encode_failed 0x887A0005` → `0x887A0020`), a client
> stream-state issue after video-window recreation, and a ~1.6 GB host memory
> leak. Full root-cause chain, current state, remaining blockers, concrete next
> steps, and all operational knowledge: **`NO_VIDEO_HANDOFF.md`** (this
> directory. Read it before touching the no-video path.

## P8a HOST packet-loss / retransmit observability — P8a-INT INTEGRATION merge record — FF-merged @ 7ba62e24fb70d3a81e9ef58ba933865f42b3f96d (base a6e6bfb50135f3656da2385ef45d733ea354800f; 3 additive single-parent commits — RED b4294094380fab8227ada9add2af570e17f97332 + GREEN 3467894d4c9c6dbb67bb47bfac76ea9e437f86f7 + closing docs 7ba62e24fb70d3a81e9ef58ba933865f42b3f96d; branch `fix/p8a-host-telemetry` left on origin at 7ba62e24fb70d3a81e9ef58ba933865f42b3f96d, NOT deleted). Independent review verdict: **CONFIRMED** (integrator = P8a-INT child — the implementer never merged their own change; house rule honored). SCOPE EXACTLY 7 HOST FILES (+582/-3): CMakeLists.txt (ONLY the `network/tcp_connection_stats.cpp` addition to the `rwh_network` lib), docs/STATUS.md, network/media_server.{hpp,cpp}, NEW network/tcp_connection_stats.{hpp,cpp}, tests/media_server_test.cpp — ZERO files under remote-windows-client/ and remote-windows-host/protocol/ (`git diff` over both = 0 lines); canonical proto sha256 IDENTICAL base vs tip (48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f). No secrets / pairing codes / keys / window titles in added lines (counters / rates / NA markers only; added-line scan clean). House rule 4 satisfied: STATUS.md updated in the SAME commit as the behavior change (GREEN 3467894d4c9c6dbb67bb47bfac76ea9e437f86f7 carries both). Seam pattern matches the existing hooks (`setTcpConnectionStats` BEFORE `start()`, same contract as `setSourceIpAdmission` / `setKeyframeRequestHook`; a null argument keeps the current seam). stream_sent BOUNDED: `kMaxPerStreamStats` = 8 entries + `stream_sent_capped` marker + per-entry capacity break; window_id > 64 chars skipped (the `streams=` count still covers it); stats buffer 384 -> 1536 with explicit capacity checks at EVERY append and a computed worst case ~1.25 KB (fits with margin — no truncation, no overflow); `conn->streams` is a `std::map` (deterministic order) and push-loop-worker-local (no lock needed — the same worker performs the sends). Anti-conflation verified: the four distinct counter families remain distinct (obsolete_drops / client gaps (P8b) / tcp_retransmits / client integrity (P8b)) — no merged "packet loss" number anywhere (the only "packet loss" strings in the diff are the anti-conflation rule text itself); `delivered_fps` KEEPS its name; `packet_counter` NOT repurposed (the new `ConnStream::sent` is a separate field); `PerformanceStats.dropped_frames` untouched; silent-skip classes (duplicate re-polls, pre-keyframe skips) stay uncounted. History additive: a6e6bfb50135f3656da2385ef45d733ea354800f verified ancestor of the head (`git merge-base --is-ancestor`), 3 single-parent commits, no merge commits, no rewrites, no force-push.

**RED independently re-confirmed by the integrator** at the branch's RED commit b4294094380fab8227ada9add2af570e17f97332 (throwaway worktree; nothing committed; discarded after): the suite COMPILES — the RED commit carries the seam API surface (ITcpConnectionStats + FakeTcpConnectionStats + setTcpConnectionStats + the unavailable default) so T1/T2 compile with ZERO behavior (BUILD_RC=0) — and the full run fails EXACTLY the two discriminators at RUNTIME: `99% tests passed, 2 tests failed out of 529` — #398 `MediaServerTest.MediaStatsEventCarriesTransportAndPerStreamCounters` (stream_sent. / stream_sent.test-win= / tcp_retransmits= / tcp_retransmits=NA all absent) + #399 `MediaServerTest.DeliberateObsoleteDropsCountedSeparatelyFromTransport` (stream_sent.test-win= / tcp_retransmits=0 / tcp_retransmits_delta=0 absent AND the seam never queried — queryCount 0, lastPeerIp "" vs "127.0.0.1"); 527 pass. Verbatim failure blocks captured in the integration report.

**GREEN independently verified by the integrator at the EXACT branch head 7ba62e24fb70d3a81e9ef58ba933865f42b3f96d** (clean tree): `cmake --build remote-windows-host/build -j` BUILD_RC=0 + `ctest --test-dir remote-windows-host/build --output-on-failure` -> **100% tests passed out of 529** (34.90 s); T1 (#398) / T2 (#399) / T3 (`MediaStatsEventReportsDeliveryCounters`) individually re-run PASS. The merged head is byte-identical to the tested tree (FF).

**MSVC compile gate + PC suite — evidence SHA-tied at 3467894d4c9c6dbb67bb47bfac76ea9e437f86f7** (implementer's closing record — the section below): scratch-worktree gate on the PC (the house runner cannot gate branch SHAs — hardcoded origin/main refspec — and C:\rwh\build is the DEPLOYED dir the live host runs from; scratch worktree + scratch build dir, deployed host untouched, PID 13100 fingerprint identical before/after): CONFIGURE_RC=0, BUILD_RC=0 (249/249 targets incl. every Win32 test exe), ctest GATE_RC=0 — 595/595 passed (100%) with 6 pre-existing live-GPU/live-window environmental skips, incl. T1/T2/T3 PASSING on Windows. The integrator VERIFIED 7ba62e24fb70d3a81e9ef58ba933865f42b3f96d is docs-only vs 3467894d4c9c6dbb67bb47bfac76ea9e437f86f7 (`git diff --name-only` = docs/STATUS.md ONLY), so the SHA-tied gate evidence is valid for the merged revision; the MSVC gate was NOT re-run by the integrator (the diff review revealed no Windows-build concern: portable C++20 only, no Win32 files, no new dependencies). Win32 app targets: NOT RUN on macOS (house rule 2).

**T4 NOT-OBSERVABLE verdict scrutinized and ACCEPTED.** The honest `tcp_retransmits=NA` marker (NEVER zero-filled) is the correct Lane B handling per design §5, and the T4 probe evidence is internally consistent with the design note's own fallback rule (§4.4: "the honest fallback is to report the transport lane as NOT OBSERVABLE — never zero-fill"): GetPerTcpConnectionEStats is callable non-elevated (rc=0) in session 1 but returns unrelated memory unless SetPerTcpConnectionEStats(EnableCollection=TRUE) is called first, and that Set is ERROR_ACCESS_DENIED (rc=5) for the non-elevated session-1 host process; an elevated session-0 probe proved the counters exact (a 1 MiB send moved DataBytesOut by exactly 1048576; retransmits 0 on clean LAN). The **PATH-vs-DATA correction is SOUND**: the retransmit counters PktsRetrans/BytesRetrans live in TCP_ESTATS_PATH_ROD_v0 (PATH class), NOT the Data class the design note §4.1 assumed — confirmed against Windows SDK 10.0.26100.0 headers; the design note's assumption is superseded. The seam future-proofs Lane B: a real Win32 impl is a drop-in `setTcpConnectionStats` injection with NO MediaServer / event-format change (the event already carries the tcp_retransmits fields; the unavailable default is the only real impl today, so NO app/ wiring change was needed).

**Open items (accepted, non-blocking):** (1) Lane B stays NOT OBSERVABLE in production until an elevated runner / future build makes eStats collection usable — Area 4 rests on Lane A (+ P8b client Lane C) with the T4 evidence on record, exactly as design §10 risk 1 anticipated. (2) Live Area-4 evidence collection happens at the final authorized E2E gate (host stream_sent deltas + tcp_retransmits or honest NA + client gaps/frames_received os_log), not in this packet. (3) P8b (client delivery/integrity telemetry) remains a separate packet per design §9.

All SHA citations in this record derived programmatically from `git rev-parse` and swept/verified (house docs-citation-integrity rule).

## P8a HOST packet-loss / retransmit observability — IMPLEMENTED on branch `fix/p8a-host-telemetry` (RED `b429409` + GREEN `3467894d4c9c6dbb67bb47bfac76ea9e437f86f7`; branch pushed to origin for a separate integrator — NOT merged by the implementer, main untouched); P8a (owner H-NET, Windows Host, PORTABLE-CORE-ONLY — per the approved design note `p8_packet_loss_design.md` §9 + FIX_PLAN Area 4): the host side of packet-loss / retransmit observability — two new observability lanes on the existing Fix-3 `media_stats` event (zero client / protocol / Win32-app changes). **Lane A — per-stream sent counters (multi-stream E2E attribution):** NEW `ConnStream::sent` (per-connection, per-stream count of §9.4 packets actually handed to TCP — incremented in `sendPacket` on success; DISTINCT from `packet_counter` (the §9.4 GCM nonce driver — NOT repurposed) and from the server-global `packets_`), emitted per stream as `stream_sent.<window_id>=<n>` (cumulative per connection epoch; the harness diffs across events). BOUNDED: at most `kMaxPerStreamStats` (8) entries + `stream_sent_capped=<total>` marker; the stats buffer resized 384 → 1536 bytes so the worst case fits with margin (design note §9 — the 384 fit the Fix-3 fields only). Design-note item 8 resolved: multi-stream attribution no longer needs total-level-only balance. **Lane B — TCP retransmit seam (transport, host send side) — NOT OBSERVABLE on the production host (T4 probe verdict, honest):** NEW `network/tcp_connection_stats.{hpp,cpp}` — the `ITcpConnectionStats` seam (injected via `setTcpConnectionStats` EXACTLY like `setSourceIpAdmission` / `setKeyframeRequestHook`) + the unavailable default + a test fake. `media_stats` carries `tcp_retransmits(+delta)` / `tcp_segments_sent(+delta)` when the seam reports available, else the honest `tcp_retransmits=NA` marker — NEVER a fabricated zero (design §5 Lane B). T4 READ-ONLY probe on the runner PC (2026-12-18, Win11 build 26300.10253, SDK 10.0.26100.0; live host process untouched, scratch cleaned): `GetPerTcpConnectionEStats` is callable non-elevated (rc=0) in session 1, but its ROD buffers contain unrelated memory (pointers + UTF-16 strings; values change randomly between calls) UNLESS per-connection eStats collection was enabled first via `SetPerTcpConnectionEStats(EnableCollection=TRUE)` — and that Set is DENIED (`ERROR_ACCESS_DENIED` rc=5) for the non-elevated session-1 (asInvoker) process the host runs as (session 0 elevated: counters work and track traffic exactly — a 1 MiB send moved `DataBytesOut` by exactly 1048576; retransmits 0 on clean LAN). Exact SDK names confirmed: the retransmit counters (`PktsRetrans`/`BytesRetrans`) live in `TCP_ESTATS_PATH_ROD_v0` (the PATH class), NOT the Data class the design note assumed; `TCP_TABLE_OWNER_PID_ALL` (the design note's `TcpTableOwnerPidClass` is a Wine/mingw-style name, not the SDK enum); `MIB_TCP_STATE_ESTAB == 5`. Consequence: the Win32 eStats impl is intentionally NOT shipped (design §10 risk 1 resolved by the probe); the unavailable default is the only real impl and Lane B is documented NOT OBSERVABLE until an elevated runner or a future build makes it usable. **Anti-conflation (binding rules honored):** the four distinct named families remain — obsolete drops (`obsolete_drops`, app FR-06) / client `gaps` (P8b) / `tcp_retransmits` (transport, this packet) / client integrity errors (P8b) — no merged "packet loss" number anywhere; `delivered_fps` KEEPS its name (documented as a SEND rate); `PerformanceStats.dropped_frames` untouched (defined-but-unwired — left alone); silent-skip classes (duplicate re-polls, pre-keyframe skips) stay uncounted (design item 10). **Tests (TDD; the RED commit carries measured pre-fix evidence):** T1 `MediaStatsEventCarriesTransportAndPerStreamCounters` (string-only assertions — no compile dependency on the new APIs: new fields present + `tcp_retransmits=NA` with the default seam (never a fabricated zero) + secret-free (session key absent; every byte printable — FakeAead's 0xA5 tag bytes would fail any payload leak)); T2 `DeliberateObsoleteDropsCountedSeparatelyFromTransport` (the proven batch-burst overwrite fault — real `LatestFrameStore`, genuine FR-06 gap drops — + the injected fake seam: `obsolete_drops > 0` AND `tcp_retransmits=0`/`tcp_retransmits_delta=0` (transport reports its OWN zero on clean loopback) AND the E2E wire balance (wire-received == `packetsSent()`) AND the seam consulted with the real per-connection identity); T3 additive extension of `MediaStatsEventReportsDeliveryCounters` (new fields present alongside the intact Fix-3 fields). RED (Mac, this host, `b429409`): 527/529 ctest pass — the ONLY failures are T1+T2, both RUNTIME (fields absent): `[ FAILED ] MediaServerTest.MediaStatsEventCarriesTransportAndPerStreamCounters` + `[ FAILED ] MediaServerTest.DeliberateObsoleteDropsCountedSeparatelyFromTransport`. GREEN (Mac, this host, this commit): 529/529 ctest pass (100%), incl. T1/T2/T3. Win32/host targets: NOT RUN on macOS (house rule 2). MSVC compile gate + PC suite RUN at the branch head (3467894d) after this commit — evidence (closing docs commit): the house runner's `prepare` can only fetch `main` (hardcoded refspec in windows_runner.ps1) and the runner's build dir C:\rwh\build is the DEPLOYED dir the live host runs from (PID 13100 runs C:\rwh\build\rwh-host.exe — locked, must not be touched), so the gate ran on a scratch worktree clone at C:\rwh\diag\p8a\src (exact branch head, HEAD SHA verified) + scratch build dir C:\rwh\diag\p8a\build, mirroring the runner's invocation (Ninja + RelWithDebInfo + VsDevCmd x64 + ctest per-test 300 s timeout): CONFIGURE_RC=0, BUILD_RC=0 (249/249 targets incl. every Win32 test exe), ctest GATE_RC=0 — 595/595 passed (100%) with 6 pre-existing live-GPU/live-window environmental skips (WgcCapture*/SustainedDelivery/MediaE2E — headless runner session), incl. T1 (#398) + T2 (#399) + T3 (#396) PASSING on Windows. Win32 eStats part: N/A (T4 verdict — impl intentionally not shipped; the seam defaults to unavailable). Scratch worktree + build + temp scripts deleted after the gate; deployed host untouched (PID 13100 alive, C:\rwh\build\rwh-host.exe SHA256 3EF615FF928C2771E40225DD4FCE1A530C3036C114E56AAE78B3D3E24CACCDE5 identical to the pre-gate fingerprint, 4798x listening). **Protocol: untouched** (design note §7 — host-internal log surface only; the §9.4 header already carries `frame_seq` + keyframe flag; canonical proto sha256 unchanged; nothing routed to CONTRACT). **Ownership:** `network/` (H-NET) + `tests/media_server_test.cpp` + this record; NO `app/` production wiring change (the seam defaults to unavailable in production — `AppController.cpp` needs no edit; a future elevated runner can inject the Win32 impl without touching `MediaServer`). No secrets / payloads / window titles in the event (counters / rates / NA markers only).

## FIX-P6-RESUME-ON-REFUSAL INTEGRATION merge record — FF-merged @ 59c8b30435e49b89183899c68e9336504c9ddb2a (base 013a7f2a9596d1cab47199c32fc2a7836f3a5e72; 2 additive commits — RED 32fb8a66668d473d4f45f323ce6816dfd71249fb + fix 59c8b30435e49b89183899c68e9336504c9ddb2a; branch `fix/p6-graceful-close-packaged` left on origin at 59c8b30, NOT deleted); the catalog Close returned `close_refused` for suspended / lifecycle-degraded PACKAGED (UWP) apps (Ideal E2E Area 9 hard FAIL): the refusing layer was an honest bounded exit-wait (D1c — the four historical close-path fixes FIX-CLOSEAPP-WAIT / FIX-CLOSEAPP-DECISION-WAIT / FIX-CLOSEAPP-PACKAGED-PID / FIX-PROCESSWAITER-SYNCHRONIZE are present and were NOT reissued or contradicted), the defect is UPSTREAM: the close path had NO resume/activate step, so a degraded app that never pumps the posted WM_CLOSE was never given a chance to close (p6_probe.md Phase B behavioral repro: a backgrounded packaged Calculator ignored WM_CLOSE ~14 s while answering WM_NULL instantly). P6 (owner H-APPS, Windows Host, PORTABLE-CORE-ONLY — zero Win32 / client / protocol changes): resume-on-REFUSAL — when the FIRST bounded attempt ends WITHOUT an observed process exit, for the PACKAGED class (structurally: NO retained process handle — the same discriminator FIX-CLOSEAPP-PACKAGED-PID uses; App Model suspension is NOT OS-queryable, p6_probe §1.1), run ONE bounded resume-then-close second attempt: (1) ONE `IWindowControl::activate` on the registry-resolved session window (the EXISTING seam AppCloseService already holds via `control_` — no new seam; result ADVISORY, no retry loop), (2) a bounded settle slice (ONE existing `exit_poll_interval_ms` through the exit-wait seam — a resumed app processes the ALREADY-QUEUED first WM_CLOSE; if it exits here the close is verified without a re-post), (3) a re-post of the close, (4) the IDENTICAL bounded exit-wait (extracted verbatim into `boundedExitWait`) a second time. Budgets UN-INFLATED (close_wait_ms 300 / exit_wait_budget_ms 4000 / exit_poll_interval_ms 200 unchanged — the probe's budget finding forbids inflation; the settle reuses the existing poll interval — no new budget knob); healthy closes NEVER see the resume step (the block is gated on `exit != Exited` — budget protection: healthy packaged closes consume ~3.9-4.5 s of the ~4.3 s budget, p6_probe Phase C); handle-retained CLASSIC launches can NEVER reach the resume block (FIX_PLAN acceptance); activate/re-post targets are re-resolved through the LIVE registry immediately before each action (new private `resolveSessionWindow`) — never a blind post to a stale/recycled HWND; when the window is gone the window actions are skipped but the bounded second exit-wait still runs (process observation is window-independent); a genuinely stuck / modal / unsaved app still returns a bounded, HONEST `close_refused` after both attempts; NO force-terminate anywhere (TerminateProcess/DestroyWindow absent — plan-forbidden).

**Independent review verdict: CONFIRMED.** SCOPE EXACTLY 3 HOST FILES (+582/-67, `git diff 013a7f2..59c8b30 --numstat`): core/app_close_service.cpp (+214/-48), core/app_close_service.hpp (+41/-1), tests/app_close_service_test.cpp (+327/-18). ZERO files under remote-windows-client/, protocol/, remote-windows-host/win32/, core/window_control.hpp, app/ — zero other-owner paths (ownership H-APPS); portable-core-only: mechanism B reuses the EXISTING IWindowControl::activate seam (core/window_control.hpp, UNCHANGED — no new virtuals, no adapter changes). NO secrets (diff scan: no pairing keys/certs/tokens), NO window-title/pid/handle/message-text logging added (hygiene per app_close_service.cpp:13-16 + SessionAuth.cpp:690-703 intact — the diff adds NO log statements), NO en-US.rc / Localizable change (rule 3 intact — no new user-facing strings; the error codes close_refused/close_failed are unchanged). HISTORY additive: 013a7f2 verified ancestor of 59c8b30 (`git merge-base --is-ancestor`); exactly 2 single-parent commits (32fb8a6 -> 59c8b30), no merge commits, no rewrites/force-push (the branch sat on origin at the same SHA throughout).

**PIN CO-CHANGE ASSESSMENT (5 existing pins, all co-changed IN the FIX commit, justified in place):** their harness sessions retain NO process handle (FakeLauncher default), so under the fix they legitimately see the bounded second attempt — close posts 1 -> 2 (both at the UNCHANGED 300 ms decision slice), exit-wait slices <= 20 -> <= 41 (20 + 1 settle + 20), total <= 4000 -> <= 8200 ms (two budgets + one settle slice; PER-ATTEMPT budgets unchanged). Every pin STILL asserts its refusal OUTCOME unchanged (close_refused + !ok + non-empty safe_message); the FIX-CLOSEAPP-PACKAGED-PID pid-targeting assertion (every wait on the real app pid) is PRESERVED; two pins GAINED strengthened assertions (the second post's wait_ms == 300). No assertion removed or weakened — the MINIMAL necessary consequence of the fix (P4a dpi pin-(e) co-change precedent), NOT scope creep. Affected pins: CloseRefusedWhenProcessSurvivesTheWait, CloseRefusedWhenWindowDecisionRefused, StuckProcessIsRefusedAfterBoundedPolling, StuckWindowIsRefusedAfterBoundedExitPolling, PackagedAppStuckRealProcessIsRefusedAfterBoundedBudget.

**TESTS NON-VACUOUS:** the 4 discriminators (PackagedRefusedCloseAttemptsResumeThenSecondBoundedClose, PackagedResumeSettleObservesExitIsOk, PackagedResumeActivateFailureStillRefusesHonestly, PackagedResumeSkipsWindowActionsWhenWindowGone) exercise the REAL AppCloseService::handle resume-on-refusal logic — the fakes (FakeWindowControl activate recording + configurable result, PackagedBlindWaiter virtual exit time + registry Destroy-event scripting) only script the SEAM OUTCOMES; the 2 guards (HealthyPackagedCloseNeverTriggersResume, ClassicStuckCloseNeverTriggersResume) prove healthy/classic closes never invoke the resume step (activates empty, ONE close post, single bounded budget). Discrimination confirmed by the RED re-confirm below (exactly the 4 discriminators fail pre-fix for the right reason; the 2 guards pass both pre- and post-fix).

**RECORDED DECISIONS (implementer + integrator, auditable):**
1. **PRODUCT (foreground):** a brief transient foreground change on the host IS acceptable for a deliberate, user-initiated Close (the user explicitly asked to close that app) but NOT acceptable as a side effect of any passive/background close path. The activate step only ever fires for a close the user explicitly initiated AND that already failed once — healthy closes never see a foreground change (guard-tested).
2. **MECHANISM-A FOLLOW-UP (QUEUED, NOT part of P6):** `IApplicationActivationManager::ActivateApplication` on the app's AUMID is the cleaner long-term path (probe: hr=0 3/3 from a non-foreground context, NO foreground steal, not subject to the foreground lock that blocked B) — but it needs a CROSS-OWNER H-CATALOG/H-APPS interface seam: LaunchSession carries NO AUMID; the AUMID lives in CatalogRecord.launch_target (PackagedAppSource: FolderItem::Path IS the AUMID). Two seam shapes: (a) extend LaunchSession with launch_target + launch class at handleLaunch, or (b) inject an IAppActivator-style seam into AppCloseService resolved Win32-side via CatalogService::find. Reaching the AUMID opportunistically would be an out-of-ownership edit — NOT done.
3. **MECHANISM-B RELIABILITY CAVEAT:** SetForegroundWindow MAY be foreground-locked from the host process (the probe's harness observed gle=1407 with the AttachThreadInput escalation failing). The activate result is therefore ADVISORY — one bounded attempt, no retry loop, the bounded second attempt proceeds regardless (pinned by PackagedResumeActivateFailureStillRefusesHonestly). Whether mechanism B actually resumes a degraded app FROM THE HOST'S CONTEXT is NOT proven on-device (NOT RUN — deferred to the P6 live gate); if B fails live, ESCALATE to mechanism A.
4. **~8.8 s WORST-CASE BUDGET NOTE (flagged by the implementer, adjudicated ACCEPT by the orchestrator, independently re-derived by the integrator):** the two bounded attempts double the worst-case BLOCKED time for a genuinely stuck packaged close from ~4.3 s to ~8.8 s (300 + 4000 first attempt + activate + 200 ms settle + 300 + 4000 second attempt). Per-attempt budgets are UN-INFLATED (probe honored); the increase applies ONLY to the previously-refused path (healthy closes untouched, guard-tested); ~8.8 s is BOUNDED (satisfies FIX_PLAN "bounded honest refusal") and is inherent to giving a resumed app a fair second chance (a resumed app may need ~4 s like a healthy close, so sharing the first budget risks not actually fixing resumable apps).

**RED independently re-confirmed by the integrator at 32fb8a6 (the pre-fix state — the 4 discriminators + 2 guards + fake activate recording are present, production carries ZERO resume logic: `grep -c FIX-P6` == 0 in both app_close_service.cpp and .hpp):** the suite COMPILES (BUILD_RC=0 — a compile failure is NOT a RED), full run: `99% tests passed, 4 tests failed out of 527` — EXACTLY the 4 discriminators fail for the right reason; the 521 baseline + the 2 guards pass (523 passed; test #302 HealthyPackagedCloseNeverTriggersResume and #304 ClassicStuckCloseNeverTriggersResume both Passed). Verbatim failure blocks:
```
Test #299: AppCloseService.PackagedRefusedCloseAttemptsResumeThenSecondBoundedClose ...***Failed
tests/app_close_service_test.cpp:1105: Failure
Expected equality of these values:
  h.control.activates.size()
    Which is: 0
  1u
    Which is: 1
[  FAILED  ] AppCloseService.PackagedRefusedCloseAttemptsResumeThenSecondBoundedClose

Test #300: AppCloseService.PackagedResumeSettleObservesExitIsOk ...***Failed
tests/app_close_service_test.cpp:1150: Failure — Value of: r.ok — Actual: false / Expected: true
tests/app_close_service_test.cpp:1151: Failure — Value of: r.error_code.empty() — Actual: false / Expected: true
tests/app_close_service_test.cpp:1152: Failure — Value of: r.safe_message.empty() — Actual: false / Expected: true
tests/app_close_service_test.cpp:1154: Failure — h.control.activates.size() Which is: 0 vs 1u Which is: 1
[  FAILED  ] AppCloseService.PackagedResumeSettleObservesExitIsOk

Test #301: AppCloseService.PackagedResumeActivateFailureStillRefusesHonestly ...***Failed
tests/app_close_service_test.cpp:1187: Failure — h.control.activates.size() Which is: 0 vs 1u Which is: 1
[  FAILED  ] AppCloseService.PackagedResumeActivateFailureStillRefusesHonestly

Test #303: AppCloseService.PackagedResumeSkipsWindowActionsWhenWindowGone ...***Failed
tests/app_close_service_test.cpp:1259: Failure — waiter.waits.size() Which is: 20 vs 41u Which is: 41
[  FAILED  ] AppCloseService.PackagedResumeSkipsWindowActionsWhenWindowGone

99% tests passed, 4 tests failed out of 527
The following tests FAILED:
	299 - AppCloseService.PackagedRefusedCloseAttemptsResumeThenSecondBoundedClose (Failed)
	300 - AppCloseService.PackagedResumeSettleObservesExitIsOk (Failed)
	301 - AppCloseService.PackagedResumeActivateFailureStillRefusesHonestly (Failed)
	303 - AppCloseService.PackagedResumeSkipsWindowActionsWhenWindowGone (Failed)
```
Restore: `git checkout fix/p6-graceful-close-packaged` (59c8b30) — tree verified byte-identical BEFORE the merge (`git diff 59c8b30` EMPTY; `git status` clean apart from the untracked .hermes/ scratch dir) — the RED state was never committed.

**GREEN at the merged head (clean tree, 59c8b30):** `cmake --build remote-windows-host/build -j` BUILD_RC=0 + `ctest --test-dir remote-windows-host/build --output-on-failure`: **527/527 passed, 0 failed** (baseline at main 013a7f2: 521/521; +6 P6 cases), total time 21.74 s. The 6 P6 cases PASS individually; the 5 co-changed pins PASS individually.

**MSVC gate: NOT a prerequisite for P6 (differs from P4a).** P6 is portable-core-only: ZERO Win32 files changed, the portable suite (527/527) compiles and passes on macOS, and the core changes are portable C++20 with no seam/Win32/resource changes (the existing IWindowControl::activate seam is UNCHANGED — no new virtuals, no adapter edits) — MSVC-specific compile risk is minimal. The full host MSVC build on the PC + live Win32 behavior (does mechanism B actually resume a degraded app from the host's context under the foreground lock?) are verified in the BATCHED PC CYCLE / P6 live gate.

**Merge:** `git checkout main` (main == origin/main == 013a7f2, clean) -> `git merge --ff-only fix/p6-graceful-close-packaged` — clean FAST-FORWARD, NO merge commit (main advanced 013a7f2 -> 59c8b30) -> `git push origin main` (013a7f2..59c8b30) -> this record commit -> origin/main re-verified after `git fetch` (59c8b30 an ancestor of origin/main; history linear; branch preserved on origin). This record commit touches ONLY remote-windows-host/docs/STATUS.md.

**NOT RUN (honest — never reported as passed):** on-device suspended/degraded packaged-app close (the P6 live gate: behavioral suspension proof via the validated pump-probe + CPU-delta signatures BEFORE the fix, verified `ok=true` + process exit AFTER — p6_probe §6.4; no OS-queryable suspension API exists, p6_probe §1.1); whether mechanism B resumes a degraded app from the HOST's context under a foreground lock (live gate; escalate to mechanism A if it fails); the full host MSVC build on the PC; PC deploy; the Client's close_app wait tolerance of a ~8.8 s host response on the refused path (BATCHED-CYCLE verification item — P6 is host-side; if the Client times out live, that is a separate client-side adjustment; no explicit close_app timeout was found in the client source at this head); behavioral suspension proof (same as the live gate); Win32/host CMake targets on macOS — NOT RUN (they do not compile on macOS; recorded as NOT RUN per AGENTS.md); the Windows PC was not touched (Mac-side only).

## FIX-P4A-RESIZE-ACK-TRUTHFULNESS INTEGRATION merge record — FF-merged @ 6b85d3dfea7397bb6cb36b6244f3f16858d713a1 (base f4022a00b192e10ecd17caeb219837b01ba5df05; 2 additive commits — RED 559478f14fd21ec1b7836a249fb4e448adc3dfc8 + fix 6b85d3dfea7397bb6cb36b6244f3f16858d713a1; branch `fix/p4a-resize-ack-truthfulness` left on origin at 6b85d3d, NOT deleted per the DPI/P5 precedent); the resize ack was a TAUTOLOGICAL ECHO — `WindowResizeService::handle` reported the post-clamp REQUEST in actual_width_px/actual_height_px and never re-read the window (D1d secondary finding; the DPI fix explicitly reserved the ack echo as a SEPARATE packet — d1h_dpi_consumer_audit.md row 28 / D6). P4a (owner H-WINDOWS, Windows Host): the IWindowResizeControl seam gains a pure-virtual `queryAppliedSize(hwnd_key, out_w, out_h)`; after a successful resizeWindow the service RE-READS the actually-applied rect through the seam and reports THAT on the ack, with a documented fallback to the clamped request if the re-read fails (a successful resize is never turned into a reported failure; the re-announce remains the client's authoritative geometry source per RW-H-017); the Win32 adapter queryAppliedSize is a bare GetWindowRect re-read. Coordinate space is PHYSICAL px (post-DPI-fix) — the same space the wire request and the client's actual_* field live in — with NO DPI conversion introduced (a conversion would re-virtualize and re-break the DPI fix — documented as a hard prohibition in both the seam and the adapter), so the merged FIX-HOST-DPI-AWARENESS coordinate behavior is untouched; clamp math, the 64/38400 floor-ceiling, the SIZE-ONLY SWP flags, the protocol, and the client are all UNCHANGED.

**Independent review verdict: CONFIRMED.** SCOPE EXACTLY 7 HOST FILES (+322/-20, `git diff f4022a0..6b85d3d --name-only`): core/resize_service.hpp (seam + documented ack-truthfulness contract), core/resize_service.cpp (the re-read orchestration + fallback), win32/windows/Win32WindowResize.hpp/.cpp (queryAppliedSize = bare GetWindowRect re-read; malformed-token short-circuit before any Win32 call), tests/resize_service_test.cpp (4 new P4a cases + the fake's applied-rect scripting), tests/win32_window_resize_smoke_test.cpp (queryAppliedSize malformed-token pins), tests/dpi_awareness_test.cpp (pin-(e) co-change). ZERO remote-windows-client files, ZERO protocol/ files, ZERO other-owner paths (ownership H-WINDOWS: core/resize_service + win32/windows + their tests). NO secrets (diff scan: every "token" hit is the hwnd-key/handle-token sense — never credentials), NO window titles or contents logged (no GetWindowText anywhere in the diff), NO en-US.rc / Localizable change (rule 3 intact — no new user-facing strings; the ack fields are wire numbers). HISTORY additive: f4022a00b192e10ecd17caeb219837b01ba5df05 verified ancestor of 6b85d3dfea7397bb6cb36b6244f3f16858d713a1 (`git merge-base --is-ancestor`); exactly 2 single-parent commits (559478f -> 6b85d3d), no merge commits, no rewrites/force-push. FIX vs D1d: the ack now reports the RE-READ applied rect, not the clamped-request echo; the failed-re-read fallback to the clamped request is documented in handle() and in the hpp contract; physical-px coordinate space with NO DPI conversion. The dpi_awareness_test pin-(e) co-change is a REQUIRED, justified update: the DPI fix deliberately pinned the OLD echo shape (`r.actual_width_px = w;` / `r.actual_height_px = h;` PRESENT) with a comment reserving the ack echo for a separate packet ("the ack echo stays a SEPARATE packet; pinning it here keeps it from being bundled into this fix silently") — P4a IS that packet; the updated pin now guards the post-P4a contract (re-read through the seam AFTER the platform resize; ack carries the re-read rect; the echo shape GONE) while the clamp-math pins (the two std::clamp lines) and the floor/ceiling pins (floor_min_width_px(64) / ceiling_max_width_px(38400)) are BYTE-IDENTICAL (verified: the extracted pin lines diff empty between f4022a0 and 6b85d3d). TESTS NON-VACUOUS: the 4 P4a cases exercise the REAL WindowResizeService::handle re-read + ack-construction logic and the REAL SessionAuth dispatch (the fake only supplies the applied-rect override / re-read failure — the service logic under test is real, not mocked); discrimination confirmed by the RED re-confirm below (each case fails when the orchestration is absent).

**RED independently re-confirmed by the INTEGRATOR (house rule — not the implementer): METHOD = checkout of the RED commit 559478f14fd21ec1b7836a249fb4e448adc3dfc8 itself** (the task-sanctioned equivalent shortcut: 559478f already IS the pre-fix state — the seam + Win32 impl + all 4 tests exist there and only resize_service.cpp's re-read orchestration is absent; the dpi pin is still the old echo-shape version at 559478f, so it PASSES there; a resize_service.cpp-only partial revert at 6b85d3d would instead fail 5 tests — the 4 P4a cases PLUS the new pin-(e), which requires the re-read shape). At 559478f, clean tree: `cmake --build remote-windows-host/build -j` BUILD_RC=0 (a compile failure is NOT a RED — the suite COMPILES and RUNS), `ctest --test-dir remote-windows-host/build --output-on-failure`: **517/521 passed — EXACTLY the 4 P4a cases FAILED, for the right reason** (the ack echoes the clamped request — 800/600 and 1600/1200 instead of the applied 400/300 and 1500/1100; `applied_reads.size()` 0 vs 1 in every case — the re-read NEVER ran). Verbatim failing output:

```
Test project /Users/nnzlgg/pc-coherence/remote-windows-host/build
    Start 245: ResizeService.AckReportsReReadAppliedRectWhenWindowKeepsItsSize
1/4 Test #245: ResizeService.AckReportsReReadAppliedRectWhenWindowKeepsItsSize ......***Failed    0.00 sec
Running main() from /Users/nnzlgg/pc-coherence/remote-windows-host/vendor/googletest/googletest/src/gtest_main.cc
Note: Google Test filter = ResizeService.AckReportsReReadAppliedRectWhenWindowKeepsItsSize
[==========] Running 1 test from 1 test suite.
[----------] Global test environment set-up.
[----------] 1 test from ResizeService
[ RUN      ] ResizeService.AckReportsReReadAppliedRectWhenWindowKeepsItsSize
/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:463: Failure
Expected equality of these values:
  r.actual_width_px
    Which is: 800
  400u
    Which is: 400

/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:464: Failure
Expected equality of these values:
  r.actual_height_px
    Which is: 600
  300u
    Which is: 300

/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:467: Failure
Expected equality of these values:
  h.control.applied_reads.size()
    Which is: 0
  1u
    Which is: 1

[  FAILED  ] ResizeService.AckReportsReReadAppliedRectWhenWindowKeepsItsSize (0 ms)
[----------] 1 test from ResizeService (0 ms total)

[----------] Global test environment tear-down
[==========] 1 test from 1 test suite ran. (0 ms total)
[  PASSED  ] 0 tests.
[  FAILED  ] 1 test, listed below:
[  FAILED  ] ResizeService.AckReportsReReadAppliedRectWhenWindowKeepsItsSize

    Start 246: ResizeService.AckReportsReReadAppliedRectUnderClampAndPlatformSnap
2/4 Test #246: ResizeService.AckReportsReReadAppliedRectUnderClampAndPlatformSnap ...***Failed    0.00 sec
[ RUN      ] ResizeService.AckReportsReReadAppliedRectUnderClampAndPlatformSnap
/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:485: Failure
Expected equality of these values:
  r.actual_width_px
    Which is: 1600
  1500u
    Which is: 1500

/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:486: Failure
Expected equality of these values:
  r.actual_height_px
    Which is: 1200
  1100u
    Which is: 1100

/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:490: Failure
Expected equality of these values:
  h.control.applied_reads.size()
    Which is: 0
  1u
    Which is: 1

[  FAILED  ] ResizeService.AckReportsReReadAppliedRectUnderClampAndPlatformSnap (0 ms)

    Start 247: ResizeService.AppliedRectReReadFailureFallsBackToClampedRequest
3/4 Test #247: ResizeService.AppliedRectReReadFailureFallsBackToClampedRequest ......***Failed    0.00 sec
[ RUN      ] ResizeService.AppliedRectReReadFailureFallsBackToClampedRequest
/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:508: Failure
Expected equality of these values:
  h.control.applied_reads.size()
    Which is: 0
  1u
    Which is: 1

[  FAILED  ] ResizeService.AppliedRectReReadFailureFallsBackToClampedRequest (0 ms)

    Start 252: ResizeDispatch.PairedResizeAckReportsReReadAppliedRectNotEcho
4/4 Test #252: ResizeDispatch.PairedResizeAckReportsReReadAppliedRectNotEcho ........***Failed    0.00 sec
[ RUN      ] ResizeDispatch.PairedResizeAckReportsReReadAppliedRectNotEcho
/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:683: Failure
Expected equality of these values:
  r->actual_width_px
    Which is: 800
  400u
    Which is: 400

/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:684: Failure
Expected equality of these values:
  r->actual_height_px
    Which is: 600
  300u
    Which is: 300

/Users/nnzlgg/pc-coherence/remote-windows-host/tests/resize_service_test.cpp:688: Failure
Expected equality of these values:
  h.control.applied_reads.size()
    Which is: 0
  1u
    Which is: 1

[  FAILED  ] ResizeDispatch.PairedResizeAckReportsReReadAppliedRectNotEcho (0 ms)

0% tests passed, 4 tests failed out of 4

The following tests FAILED:
	245 - ResizeService.AckReportsReReadAppliedRectWhenWindowKeepsItsSize (Failed)
	246 - ResizeService.AckReportsReReadAppliedRectUnderClampAndPlatformSnap (Failed)
	247 - ResizeService.AppliedRectReReadFailureFallsBackToClampedRequest (Failed)
	252 - ResizeDispatch.PairedResizeAckReportsReReadAppliedRectNotEcho (Failed)
```

Full-suite RED summary line (same run, all 521): `99% tests passed, 4 tests failed out of 521`. Elision note: every assertion-failure block (file:line + Expected equality + actual-vs-expected), every FAILED summary line, and the ctest failure list above are VERBATIM and complete; the elided lines are only per-test gtest banner/tear-down boilerplate (`[==========] Running...`, `[----------] Global test environment...`, `[ RUN ]` banners repeated per test, `1 FAILED TEST` counters). Restore: `git checkout 6b85d3d` + tree verified byte-identical (`git diff 6b85d3d` EMPTY, 0 bytes; `git status` clean apart from the untracked .hermes/ scratch dir) BEFORE the merge — the RED state was never committed.

**GREEN at the merged head (clean tree, 6b85d3d):** `cmake --build remote-windows-host/build -j` BUILD_RC=0 + `ctest --test-dir remote-windows-host/build --output-on-failure`: **521/521 passed, 0 failed** (baseline at main f4022a0: 517/517; +4 P4a cases), total time 22.35 s. The 4 P4a cases PASS individually: ResizeService.AckReportsReReadAppliedRectWhenWindowKeepsItsSize, ResizeService.AckReportsReReadAppliedRectUnderClampAndPlatformSnap, ResizeService.AppliedRectReReadFailureFallsBackToClampedRequest, ResizeDispatch.PairedResizeAckReportsReReadAppliedRectNotEcho — and the updated guard DpiAwareness.ProtectedGeometryContractsUnchanged PASSES (clamp-math + floor/ceiling pins + the new re-read/echo-gone/seam pins).

**MSVC compile gate: PASS (prerequisite — NOT re-run by the integrator; referenced from deleg_0160fc4e):** fresh full MSVC build of 6b85d3d on the PC (configure_rc=0, build_rc=0, 248/248 steps, 0 errors); a full-repo survey found EXACTLY TWO IWindowResizeControl implementations (Win32WindowResize + the test fake FakeResizeControl — re-verified Mac-side at 6b85d3d: git grep returns exactly those two class declarations) and BOTH define queryAppliedSize, so the zero-error build proves none was missed; PC suite 587 tests = 581 Passed + 6 Skipped (documented session-0 WGC-consent-gated) + 0 Failed; all resize tests + all 3 DPI pins pass; the live host was undisturbed (fingerprint pre==post); scratch cleaned.

**Merge:** `git checkout main` (main == origin/main == f4022a0, clean) -> `git merge --ff-only fix/p4a-resize-ack-truthfulness` — clean FAST-FORWARD, NO merge commit (main advanced f4022a0 -> 6b85d3d) -> `git push origin main` (f4022a0..6b85d3d) -> origin/main re-verified at 6b85d3dfea7397bb6cb36b6244f3f16858d713a1 after `git fetch origin --prune`; branch `fix/p4a-resize-ack-truthfulness` left on origin at 6b85d3d, NOT deleted. This record commit touches ONLY remote-windows-host/docs/STATUS.md.

**NOT RUN (honest — never reported as passed):** on-device resize acceptance at 150% scaling (a deliberately-different-size resize must change the host window's physical rect and the ack must match the actually-applied rect — the D1d FIX SHAPE verification target; needs a live 150% display) — deferred to the batched PC/E2E cycle; real-window behavior (WM_WINDOWPOSCHANGING veto / platform constraint snap on a REAL window; the GetWindowRect physical re-read under PerMonitorV2) — NOT RUN (the portable suite's fake seam scripts the override; the Win32 smoke test only exercises malformed-token short-circuits, never a live window — by design); PC deploy — NOT RUN (the batched PC cycle owns deployment); Win32/host CMake targets on macOS — NOT RUN (they do not compile on macOS; recorded as NOT RUN per AGENTS.md); the GUI was not run; the Windows PC was not touched (Mac-side only).

## FIX-HOST-DPI-AWARENESS INTEGRATION merge record — FF-merged @ 5046d91870258c054955e894af9be798c11f3778 (base 8b8f491ec7d0e983936314a1b8fa200be3b4c824; 4 commits on top of base — e584dc7 RED test, 8488ee5 wiring attempt 1 (raw /MANIFESTINPUT target_link_options — MSVC gate FAIL #1), 15a2f99 wiring attempt 2 (RT_MANIFEST .rc resource — MSVC gate FAIL #2), 5046d91 WORKING wiring; the two intermediate gate-FAIL commits are DELIBERATELY retained in history per the no-rewrite/no-force-push house rule — this record explains the arc; branch `fix/host-dpi-awareness` left on origin for the record, not deleted); the fix embeds a Per-Monitor v2 DPI application manifest into the Windows Host executable (rwh-host.exe) ONLY, restoring the physical-pixel geometry contract — the shared root cause behind mouse landing ~1.5x off (D1b), Notepad/Calculator announce/crop sizing (P3a), and resize no-op (D1d); D1h audit (d1h_dpi_consumer_audit.md): NO product consumer FUNCTIONALLY BREAKS under PerMonitorV2 — all four flows (capture/input/resize/PrintWindow) IMPROVE; the declaration is scoped to the rwh-host EXECUTABLE only — NEVER a rwh_win32_*/rwh_core shared lib or shared header (the test executables link those and must stay DPI-unaware so the portable suite's fixed-box VirtualScreen assumptions hold); WORKING MECHANISM (5046d91): app/resources/rwh-host.manifest declared as a SOURCE of the rwh-host add_executable target (CMakeLists.txt:210) — CMake classifies .manifest sources as SourceKindManifest, the Ninja generator feeds them to `cmake -E vs_link_exe --manifests <abs path>`, vs_link_exe seeds embed.manifest from the user manifest (mt.exe), compiles it (rc.exe -> manifest.res, a single RT_MANIFEST id-1 resource), links, and MERGES the linker-generated default asInvoker trustInfo with the user manifest into ONE embedded manifest — CMake's own RunCMake-tested route (Tests/RunCMake/BuildDepends/C-Exe-Manifest.cmake); the old rwh-host.manifest.rc (15a2f99) is DELETED at this head; en-US.rc untouched (STRINGTABLE-only; the tray test reads it as text)

**Independent review verdict: CONFIRMED.** SCOPE EXACTLY 8 FILES (+466/-12, `git diff 8b8f491..5046d91`): CMakeLists.txt (rwh-host target block: +1 manifest SOURCES line + explanatory comment — the only change), app/resources/rwh-host.manifest (NEW), tests/CMakeLists.txt (registration + comment), tests/dpi_awareness_test.cpp (NEW, 3 pins), + 4 comment-only co-changes (core/capture_source.hpp, core/input_router.cpp, app/window_emitter.cpp, win32/capture/WgcCaptureSource.cpp). input_router.cpp MATH BYTE-IDENTICAL — the whole-branch diff over it is comment lines only (empty non-comment diff). protocol byte-identical: `git diff 8b8f491..5046d91 -- remote-windows-host/protocol/` EMPTY (0 bytes). en-US.rc byte-identical (empty diff). NO secrets (diff + commit-message scans clean), NO window-title/user-facing-text changes (no Localizable touch — rule 3 intact), NO history rewrite (8b8f491 verified ancestor of 5046d91; the branch is exactly 4 additive commits; no force-push), no harness/scratch leakage (the throwaway revert was restored byte-identical before any commit; this record commit touches ONLY docs/STATUS.md). Manifest scoping: the ONLY references to rwh-host.manifest in CMakeLists.txt are the add_executable(rwh-host ...) SOURCES entry (line 210) + a comment (line 220) — no shared lib/header carries the declaration (runtime-pinned by tests/dpi_awareness_test.cpp Test 2). Tests NON-VACUOUS: the discriminator anchors on the actual add_executable(rwh-host ...) call body (rejecting the ".rc" filename prefix substring trap of the rejected rwh-host.manifest.rc); the scope guard carries a non-vacuity threshold (scanned > 50 shared sources); the no-change guard pins the real math tokens (logicalToPhysical / toSendInputAbsolute / mapPoint / VirtualScreen provider / frame-pool sizing / encoder geometry / resize bounds + clamp / P4a ack-echo kept a SEPARATE packet)

**RED independently re-confirmed at EXACTLY 5046d91** (binding INTEGRATION step; HEAD == 5046d91 == origin branch head, clean tree; throwaway BEHAVIORAL partial revert — the `app/resources/rwh-host.manifest` SOURCES line removed from the rwh-host add_executable, the .manifest file + tests KEPT so the suite COMPILES — BUILD_RC=0, a compile failure is NOT a RED; ctest -R DpiAwareness -> #492 FAILS for the right reason, guards #493/#494 PASS by design; exit code 8):

```
Test project /Users/nnzlgg/pc-coherence/remote-windows-host/build
    Start 492: DpiAwareness.RwhHostEmbedsPerMonitorV2Manifest
1/3 Test #492: DpiAwareness.RwhHostEmbedsPerMonitorV2Manifest ..........***Failed    0.01 sec
Running main() from /Users/nnzlgg/pc-coherence/remote-windows-host/vendor/googletest/googletest/src/gtest_main.cc
Note: Google Test filter = DpiAwareness.RwhHostEmbedsPerMonitorV2Manifest
[==========] Running 1 test from 1 test suite.
[----------] Global test environment set-up.
[----------] 1 test from DpiAwareness
[ RUN      ] DpiAwareness.RwhHostEmbedsPerMonitorV2Manifest
/Users/nnzlgg/pc-coherence/remote-windows-host/tests/dpi_awareness_test.cpp:163: Failure
Value of: manifest_source_wired
  Actual: false
Expected: true
the add_executable(rwh-host ...) SOURCES list does not declare app/resources/rwh-host.manifest as a target source — the manifest is not wired into the rwh-host executable via the mechanism CMake+Ninja+MSVC honors (SourceKindManifest -> vs_link_exe --manifests -> one merged RT_MANIFEST resource), so the process is DPI-unaware

[  FAILED  ] DpiAwareness.RwhHostEmbedsPerMonitorV2Manifest (0 ms)
[----------] 1 test from DpiAwareness (0 ms total)

[----------] Global test environment tear-down
[==========] 1 test from 1 test suite ran. (0 ms total)
[  PASSED  ] 0 tests.
[  FAILED  ] 1 test, listed below:
[  FAILED  ] DpiAwareness.RwhHostEmbedsPerMonitorV2Manifest

 1 FAILED TEST

    Start 493: DpiAwareness.DeclarationScopedToRwhHostExecutableOnly
2/3 Test #493: DpiAwareness.DeclarationScopedToRwhHostExecutableOnly ...   Passed    0.03 sec
    Start 494: DpiAwareness.ProtectedGeometryContractsUnchanged
3/3 Test #494: DpiAwareness.ProtectedGeometryContractsUnchanged ........   Passed    0.00 sec

67% tests passed, 1 tests failed out of 3

Total Test time (real) =   0.06 sec

The following tests FAILED:
	492 - DpiAwareness.RwhHostEmbedsPerMonitorV2Manifest (Failed)
Errors while running CTest
```

(git restore -> tree clean, HEAD == 5046d91, CMakeLists.txt byte-identical to the committed blob — shasum 031e2d4ea6f356ad450f69ced6fb2f7a64859be6 both sides; DPI pins re-run 3/3 PASSED), host portable Mac suite **517/517 passed (100%)** at 5046d91, RE-RUN BY THE INTEGRATOR (cmake --build + ctest, 22.81 s) — baseline **514** re-measured fresh at 8b8f491 by the implementer before branching + 3 new DPI pins (#492 DpiAwareness.RwhHostEmbedsPerMonitorV2Manifest discriminator, #493 DeclarationScopedToRwhHostExecutableOnly scope guard, #494 ProtectedGeometryContractsUnchanged no-change guard); the pins read the production TEXT (CMakeLists/.manifest) at runtime — no Win32 build needed on macOS. Win32 targets NOT RUN on macOS (house rule). **MSVC compile-gate arc (the gate earned its keep — two consecutive catches BEFORE merge):** FAIL #1 @ 8488ee5 — raw target_link_options `/MANIFEST:EMBED` + `/MANIFESTINPUT` are NOT parsed by CMake into vs_link_exe's --manifests list -> mt.exe c10100a7 (empty manifest-input) -> link failed, no RT_MANIFEST in the image; FAIL #2 @ 15a2f99 — the RT_MANIFEST .rc resource compiles cleanly (rc.exe, -I app/resources) but adds a SECOND id-1 RT_MANIFEST resource colliding with the default asInvoker manifest vs_link_exe itself generates and appends -> CVTRES CVT1100 duplicate resource -> LNK1123 -> no exe. **FINAL working wiring PC-PROVEN @ 5046d91** (harness progress-log entry '2026-12-16 ~23:55'; the PC was deliberately NOT touched in this integration): fresh PC scratch from the pushed head — CMake 4.5.1, Ninja 1.13.2, MSVC 14.52.37025 / CL 19.52.37029 x64, SDK 10.0.26100.0, VsDevCmd -arch=x64, -G Ninja, RelWithDebInfo: CONFIGURE_RC=0, BUILD_RC=0, 248/248 steps, rwh-host.exe LINKED (3,509,248 B); the merged build artifact CMakeFiles/rwh-host.dir/embed.manifest is a SINGLE `<assembly>` carrying trustInfo(asInvoker) + windowsSettings(dpiAware=true, dpiAwareness=PerMonitorV2); byte-occurrence scan of the final exe: `<assembly=*** PerMonitorV2=*** dpiAware true=*** asInvoker=***; the build.ninja link edge has non-empty --manifests and NO rwh-host.manifest.rc.res. **CAVEAT: `dumpbin /manifest` DOES NOT EXIST in this MSVC 14.52 toolset (LNK4044 unrecognized option)** — the gate docs' dumpbin criterion is unmeetable; the byte-level + merged-artifact evidence is the accepted proof basis (equivalent-or-stronger), and BUILD_RC=0 independently proves at most one id-1 RT_MANIFEST (cvtres rejects duplicates — gate FAIL #2 demonstrated). The FF-merge does not change the tree, so the merged main tree == the proven 5046d91 tree; NO PC rebuild was performed for this integration. The live host is provably untouched — this integration was Mac-side git + portable suite ONLY (per the orchestrator's 2026-12-17 10:53 pre-resume verification: live host rwh-host.exe PID 8504, image F4F7C553... INTACT after the 10:49 reboot, task WindowsHost Running). **Ownership adjudications:** CMakeLists.txt rwh-host target block + app/resources/* = H-FOUND app-shell domain (file-level ownership; the manifest is executable-target build wiring, not protocol/core); the 4 co-change files are comment-only cross-dir updates scoped by the fix sub-plan (input_router.cpp MATH byte-identical; WgcCaptureSource.cpp = H-MEDIA capture comment; window_emitter.cpp + capture_source.hpp = geometry-comment co-changes) — no interface-change request needed; tests = new portable source-shape pins (house pattern cf. the P1 pins in capture_pipeline_test.cpp). **Deviations:** (1) the branch retains the two intermediate gate-FAIL commits (8488ee5, 15a2f99) in history — retained per the no-rewrite/no-force-push house rule; the arc is recorded here; (2) during the PC-proof iteration an explanatory comment inside rwh-host.manifest contained the literal '--manifests' ('--' is illegal inside an XML comment -> mt.exe c1010070) — reworded at 5046d91; the manifest XML BODY was never touched; (3) the dumpbin criterion was replaced by byte-level + merged-artifact proof (toolset limitation, above). **NOT RUN (never recorded as passed — deferred to the batched PC cycle):** on-device DPI acceptance (mouse landings at 150%, Notepad/Calculator crop, resize at 100% AND 150%, WGC frame==physical rect, PrintWindow 1:1, mixed-DPI monitors, encode/bitrate load at ~2.25x pixels), P1 live acceptance, the runner unit-tests action, and the PC deploy of the new rwh-host.exe. Merge record: this docs(host) commit touches ONLY remote-windows-host/docs/STATUS.md (P1 precedent 8b8f491 format); the record commit SHA is self-referential — see main's git log immediately after 5046d91 (and the integration report).

## FIX-P1-INSTREAM-KEYFRAME INTEGRATION merge record — FF-merged @ f2e2243a490b2063156204c1d5528a3fd83d460a (base a2e1e717cb64545bf8c2aed799f45a83c1825e02; single commit on top of base; branch `fix/p1-instream-keyframe` left on origin for the record); independent review CONFIRMED (fix-shape APPROVED: the paced wrapper's `requestKeyframe()` now delegates to `inner_->requestKeyframe()` — an IN-STREAM IDR — instead of `recycle(kRecycleDrainMs)`, the 2026-12-10 storm trigger (~25 full MFT recycles/min, ~93 MB + ~14 threads per generation -> `encoder_recycle_exhausted` on a HEALTHY share; D1a CONFIRMED 2026-12-16: `encode_failed`=0 / `encoder_stalled`=0 / `encoder_wedged`=0 across 78,357 log lines — the recycles WERE the failure, not the recovery); the backend `win32/video/h264_encoder_mf.cpp::requestKeyframe()` now PREFERS `ICodecAPI::SetValue(CODECAPI_AVEncVideoForceKeyFrame, VT_UI4=1)` — probe-verified 2026-12-16 on the live software MFT (`mfh264enc.dll` 10.0.26100.9818, session 0): S_OK, key CONSUMED (readback 0), IDR on the NEXT input AU with in-band SPS+PPS, no stream break (fed=delivered=120, 0 hard errors), GOP re-anchors — with the existing bounded FLUSH fallback retained (probe-verified same result); the attribute-store `mft_attrs_->SetUINT32(CODECAPI_AVEncVideoForceKeyFrame)` call is REMOVED (probe-proven SILENT NO-OP: S_OK but key ignored); the `stream_fresh_` skip is KEPT (a fresh stream's next output is already an IDR); NO MFT release anywhere; `encoder_recycle_max` UNTOUCHED at 3 (pinned by `EncoderRecycleBudgetDefaultsPinned`); D1a re-aim observability: `capture.encoder_recycled` now carries a `trigger=` field (`meerror` / `recreate` / `other` post-P1; `gap_keyframe`/`stall` are forensic values that must NOT fire) plus NEW `capture.keyframe_requested` (requests=, frame_seq=) and `capture.keyframe_instream` (result=codecapi|flush|unavailable) INFO lines — structured logs only, window UUID + counts/tokens, never payload or window titles (rule 9)); SCOPE EXACTLY 8 FILES (app/AppController.cpp, app/PacedMfH264Encoder.hpp, core/capture_encoder.hpp, core/capture_session_manager.cpp/.hpp, tests/CMakeLists.txt, tests/capture_pipeline_test.cpp, win32/video/h264_encoder_mf.cpp; +869/-165); `git diff a2e1e717cb64545bf8c2aed799f45a83c1825e02..f2e2243a490b2063156204c1d5528a3fd83d460a` over `remote-windows-host/protocol/` AND `remote-windows-client/` EMPTY (0 bytes — no protocol change, no client change, no network/ change; client byte-unchanged — no client suite needed); protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified at review AND at the merged head; no harness/scratch leakage; no secrets/PII/window titles), **RED independently re-confirmed at the EXACT branch head** (binding INTEGRATION step; HEAD == f2e2243a490b2063156204c1d5528a3fd83d460a == origin branch head, clean tree; throwaway BEHAVIORAL partial revert — the new API surface KEPT (gap_keyframe_requests_ counter, onKeyframeRequested/onKeyframeInstream sink signatures, trigger-field signature, all 6 new tests) so the suite COMPILES — the build was clean (a compile failure is NOT a RED); ONLY the behavior reverted: the manager keyframe handler back to the pre-fix exhaustion-budget consumption + `resetStallAccountingForRecycle`, the wrapper `requestKeyframe` back to `recycle(kRecycleDrainMs)`, the backend `requestKeyframe` back to the attribute-store SetUINT32 no-op; ctest filter `CapturePipeline.KeyframeRequestsResolveInStreamWithoutExhaustion:CapturePipeline.P1KeyframeRequestResolvesInStreamNotRecycle` -> **EXACTLY the 2 discriminators FAILED** (2 tests, 2160 ms total, 0 passed, 2 failed), for the right reasons — behavioral: the in-stream seam counter does not increment (drive 2 exhausts the session instead); source-shape pins: recycle PRESENT (1 vs 0) / delegation ABSENT (0 vs 1) / ICodecAPI ABSENT (npos) / attribute-store no-op PRESENT (1 vs 0); verbatim failing output:
```
Running main() from /Users/nnzlgg/pc-coherence/remote-windows-host/vendor/googletest/googletest/src/gtest_main.cc
Note: Google Test filter = CapturePipeline.KeyframeRequestsResolveInStreamWithoutExhaustion:CapturePipeline.P1KeyframeRequestResolvesInStreamNotRecycle
[==========] Running 2 tests from 1 test suite.
[----------] Global test environment set-up.
[----------] 2 tests from CapturePipeline
[ RUN      ] CapturePipeline.KeyframeRequestsResolveInStreamWithoutExhaustion
/Users/nnzlgg/pc-coherence/remote-windows-host/tests/capture_pipeline_test.cpp:2736: Failure
Value of: waitFor([&] { return factory.current("kf-instream-1")->keyframe_requests.load() > before; }, 2000)
  Actual: false
Expected: true
drive 2: a delivery-layer gap episode must resolve with one in-stream request at the encoder seam

[  FAILED  ] CapturePipeline.KeyframeRequestsResolveInStreamWithoutExhaustion (2158 ms)
[ RUN      ] CapturePipeline.P1KeyframeRequestResolvesInStreamNotRecycle
/Users/nnzlgg/pc-coherence/remote-windows-host/tests/capture_pipeline_test.cpp:2780: Failure
Expected equality of these values:
  CountOccurrences(body, "recycle(kRecycleDrainMs)")
    Which is: 1
  0u
    Which is: 0
P1: a gap-episode keyframe request must NOT recycle (the 2026-12-10 storm: ~25 full MFT recycles/min, ~93 MB + ~14 threads per generation -> encoder_recycle_exhausted on a HEALTHY share; D1a CONFIRMED 2026-12-16)

/Users/nnzlgg/pc-coherence/remote-windows-host/tests/capture_pipeline_test.cpp:2786: Failure
Expected equality of these values:
  CountOccurrences(body, "inner_->requestKeyframe()")
    Which is: 0
  1u
    Which is: 1
P1: the wrapper must delegate to the inner encoder's in-stream requestKeyframe exactly once

/Users/nnzlgg/pc-coherence/remote-windows-host/tests/capture_pipeline_test.cpp:2797: Failure
Expected: (backend_body.find("ICodecAPI")) != (std::string::npos), actual: 18446744073709551615 vs 18446744073709551615
P1: the backend must prefer ICodecAPI (probe-verified on the live software MFT: S_OK + IDR on the next input AU)

/Users/nnzlgg/pc-coherence/remote-windows-host/tests/capture_pipeline_test.cpp:2809: Failure
Expected equality of these values:
  CountOccurrences( backend_body, "mft_attrs_->SetUINT32(CODECAPI_AVEncVideoForceKeyFrame")
    Which is: 1
  0u
    Which is: 0
P1: the attribute-store SetUINT32(ForceKeyFrame) call is a probe-proven silent no-op and must be removed

[  FAILED  ] CapturePipeline.P1KeyframeRequestResolvesInStreamNotRecycle (1 ms)
[----------] 2 tests from CapturePipeline (2160 ms total)

[----------] Global test environment tear-down
[==========] 2 tests from 1 test suite ran. (2160 ms total)
[  PASSED  ] 0 tests.
[  FAILED  ] 2 tests, listed below:
[  FAILED  ] CapturePipeline.KeyframeRequestsResolveInStreamWithoutExhaustion
[  FAILED  ] CapturePipeline.P1KeyframeRequestResolvesInStreamNotRecycle

 2 FAILED TESTS
```
(git restore -> tree clean, HEAD == f2e2243a490b2063156204c1d5528a3fd83d460a -> filter re-run: **2/2 PASSED**, 452 ms; NOTE: line numbers differ from the implementer's TDD-time RED capture because the test file grew during TDD — failure messages/values identical), host portable Mac suite **514/514 passed (100%)** at the branch head, RE-RUN BY THE INTEGRATOR (cmake --build + ctest, 22.34 s) AND re-confirmed at the merged head (22.54 s); baseline **509/509 re-measured EMPIRICALLY** by the implementer at a2e1e717cb64545bf8c2aed799f45a83c1825e02 (git stash/rebuild/ctest); drift +5 explained: 6 new tests (`KeyframeRequestsResolveInStreamWithoutExhaustion`, `P1KeyframeRequestResolvesInStreamNotRecycle`, `MeerrorRecycleEmissionsShareExhaustionBudget`, `EncoderRecycledEventCarriesTriggerThroughChain`, `KeyframeEpisodeHooksReachTheAppSink`, `EncoderRecycleBudgetDefaultsPinned`) minus 1 replaced (`KeyframeDrivenRecycleBoundEndsStream` pinned the PRE-P1 contract — keyframe requests recycled; superseded by `KeyframeRequestsResolveInStreamWithoutExhaustion`); Win32 targets NOT RUN on macOS (house rule). **MSVC compile gate PASS** (separate child, PC scratch dir, at the exact branch head — the PC was deliberately NOT touched in this integration): full default target set built, 246/246 ninja steps, 0 errors, every changed TU freshly compiled (AppController.cpp, capture_session_manager.cpp, h264_encoder_mf.cpp, capture_pipeline_test.cpp), `rwh-host.exe` linked (scratch exe sha256 375DA9A4FEFFA5E4FB1E01D5799786B3A2981A6465D34B281E4739955B3C800C, deleted after capture), ALL 65 test executables linked incl. the Win32-only ones, 2 warnings total both pre-existing and outside the changed files; live host provably untouched (PID 8940, `C:\rwh\build\rwh-host.exe` sha256 F4F7C553DF54B11F6E84D02B53D892F451E0EA54EC9DD20FC4E679CB39A468AA identical pre/post — the currently deployed image, listeners 47987/47988 up, task `WindowsHost` Running, scratch deleted). **Ownership adjudications** (house rule: file-level ownership wins over the coarse directory table; AGENTS.md NOT edited): (1) `app/PacedMfH264Encoder.hpp` — H-MEDIA encoder-lifecycle territory, ACCEPTED: `git log --follow` shows `fix(encoder)` precedent ON THIS EXACT FILE (`aa54041` "eliminate the 0xc0000374 crash path", `a7c464d` "H.264 start failure diagnostics") plus encoder-lifecycle `fix(capture)`/`fix(video)` commits (`0bbeffe` MFT wedge + stall accounting, `f3e8a19` software-first encoder, `a0fac68` bounded idle pump); the coarse table assigns app/ to "H-* module owners" and the encoder wrapper's module owner is H-MEDIA — the implementer's verdict is CONFIRMED by history. (2) `core/capture_session_manager.cpp/.hpp` — the coarse table assigns core/ to H-FOUND/H-NET, but the file's history is H-MEDIA media-pipeline work (`b239d03` HI-BOX-HOST-MEM-LEAK keyframe-recycle bound — the very P0 this packet revisits, `0bbeffe` stall accounting, `99581aa`/`b80c7c2` encoder-stall watchdog, `ca0bcad` fix(media) keyframe request on gap-drop); file-level precedent wins — ACCEPTED as H-MEDIA media-pipeline files inside the H-FOUND-assigned core/ (recorded per house rule). (3) `app/AppController.cpp` — 44-commit history spanning fix(core)/fix(capture)/feat(app)/fix(dispatch); this change touches ONLY the `resume_log_sink` log-forwarding (trigger field + the 2 new INFO lines), additive observability wiring consistent with the file's mixed history (cf. `1dc8802` fix(dispatch) phase wiring, `ca0bcad` fix(media) keyframe wiring in the same file) — ACCEPTED as additive sink wiring. **Deviation rulings:** DEVIATION (4) **ACCEPTED — documented behavior change**: post-P1 the keyframe handler no longer consumes the exhaustion budget and its `resetStallAccountingForRecycle` was removed (the old P0 HI-BOX-HOST-MEM-LEAK fold premise is VOID — keyframe requests no longer recycle — and resetting would mask a real stall); consequence: the stall path's remedy is now an in-stream IDR, so a TRULY wedged encoder no longer recovers per-stall via recycle — it exhausts after `encoder_recycle_max` (3) stalls in the window (BOUNDED TERMINATION PRESERVED), avoiding the ~93 MB/generation leak; session-level recreate still provides a fresh MFT; verified `checkEncoderStall` + the `stall_recycles` budget accounting are otherwise UNCHANGED and regression-guarded (`EncoderStallRecycleBoundEndsStream`, `EncoderStallSlowRecycleCadenceStillExhausts` pass in the 514/514). DEVIATION (2) **VERIFIED**: the pre-fix `encodeFrame` catch(...) does stop+reset WITHOUT recycling (confirmed at a2e1e717cb64545bf8c2aed799f45a83c1825e02), so the MEError fold covers the real MEError recycle path (dead() branch, "meerror") + the batch envelope ("recreate") + a defensive "other" catch-all — no double-count. Review finding (NON-BLOCKING, cosmetic): `tests/capture_pipeline_test.cpp:2988` comment references a test name that does not exist (`P1EncoderRecycledLogCarriesTrigger` — 0 hits tree-wide; the app-layer log line is pinned indirectly via the manager-seam test + the AppController sink); did not block the merge. **NOT-RUN (explicit; never recorded as passed):** (1) runner unit-tests action — NOT RUN; (2) PC deploy — NOT RUN; (3) live acceptance — NOT RUN: 60+ s Notepad/NVIDIA App share with ZERO `encoder_recycled` per gap episode (`capture.keyframe_requested`/`capture.keyframe_instream` lines instead) and no terminal `share_stopped`. All three are DEFERRED to the batched PC cycle. **Batched PC gate signature (PENDING the batch):** on the deployed image, a delivery-layer gap episode on a healthy share must log `capture.keyframe_requested` + `capture.keyframe_instream result=codecapi` (or `flush`) and ZERO `capture.encoder_recycled` lines for that episode; a 60+ s Notepad/NVIDIA App share must show no terminal `share_stopped`; CAVEAT: if `encoder_recycled` still fires per gap episode on the new image, the deployed image does not contain f2e2243a490b2063156204c1d5528a3fd83d460a — re-check the build. Closes the 2026-12-10 `encoder_recycle_exhausted` storm class at the source (D1a CONFIRMED + probe-verified capability). No force-push, no history rewrite anywhere; FF-merge only.

## LIVE-GATE-CLOSEAPP-PACKAGED-2026-12-14 — focused PC gate on image `F4F7C553` (built from main @ `040fa9e8491091a79885c72942abca2d9cc1e901`): the close_app PACKAGED chain is LIVE-PROVEN END-TO-END — packaged Calculator `close_app` returns **ok=1 at 3833 ms** (the real app pid's ~3.8 s late-close observed INSIDE the 4 s budget on a WAITABLE handle), closing the Gate 2 FAIL of LIVE-GATE-BATCH-2026-12-13 Part 4 (record `9f6c517e3c2e091ddbede7fb6d00e4c5f23c78d9`); Gate 0 MSVC compile PASS (the new static_asserts clean); deploy verified; classic close + streams + P2 flip-flop regressions PASS

**Prechecks.** Mac main = `040fa9e8491091a79885c72942abca2d9cc1e901` (= `origin/main`, clean; contains the SYNCHRONIZE seam fix `7c8aa32804e906b2a8c78f624f25cc1e7182d2a3` <- RED `eb9382e8720048a32609c0ed5fd0e4dbf97ba78e` <- record `1b5c323d2c4224cf858e11be399a6ea3fcd8dd12`, and the pid resolution `6087dc2d2fea100259e727d4c2319c3c32c0705e`). PC checkout `C:\rwh\pc-coherence` advanced `bde8bb9bda4b35ed4abe03912509bd441d11987e` -> `040fa9e` (fetch + checkout, clean tree; the checkout had NOT taken the docs-only gate record — the fetch moved `origin/main` `9f6c517..040fa9e` and the checkout advanced with it). Previous deployed host: PID 9408 session 1 (restarted 00:07:35 local after the previous cycle's 11556 — same image), image `527BA9C9ED574F32F7E4B13499D79B65D9ACAA7458958BE226A640E8C5FF2683` (3,503,616 B, from `bde8bb9` — pre-SYNCHRONIZE-fix), backed up to `C:\rwh\diag\rwh-host-bde8bb9.exe` (Get-FileHash re-verified == 527BA9C9...) BEFORE replacement. Fix markers confirmed on the PC checkout at 040fa9e: `core/exit_wait_access.hpp` present; `win32/catalog/Win32ProcessWaiter.cpp` carries both `static_assert`s + consumes `core::kExitWaitProcessAccessMask` at the `OpenProcess` call. Protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`; `git diff 9f6c517..040fa9e` over `protocol/` + `remote-windows-client/` EMPTY.

**Gate 0 — MSVC compile (the static_assert gate).** Clean rebuild on DESKTOP-PC via the runner (`clean` + `build`, instrumented bat, log `C:\rwh\diag\build.log`): START_MARKER 0:30:55.57, `RWH sha=040fa9e8491091a79885c72942abca2d9cc1e901`, `RWH status=cleaned`, `RWH status=build_ok`, `EXITCODE=0`, DONE_MARKER 0:32:34.91 (~99 s). `[30/246] Win32ProcessWaiter.cpp.obj` compiled — BOTH new `static_assert`s (portable `kProcessQueryLimitedInformation`/`kSynchronize` bits vs the SDK macros) passed: a constant/OS drift would be a COMPILE error by design, and the build is clean. `[36/246] app_close_service.cpp.obj` + the app_close_service_test objects + link also clean. ZERO `error C`/`error LNK`/`fatal error`; only the two pre-existing warnings (`tcp_socket.cpp(33)` C4172, SDK `xutility` C4244). **New image sha256 `F4F7C553DF54B11F6E84D02B53D892F451E0EA54EC9DD20FC4E679CB39A468AA`, 3,503,616 bytes** (mtime 00:31:21 local).

**Deploy.** Old host stopped (graceful `taskkill` refused — tray app; `/F` pre-authorized for our own host; ports released). Launch attempts: the FIRST one-shot Interactive task was a SILENT NON-START (known failure mode — task reported success, no process, no marker, no crash dump); the SECOND DOUBLE-FIRED (PIDs 16520 + 5764 — the known schtasks double-fire; the second instance logged `host.pairing_code_pipe_failed ... CreateNamedPipeW failed (Win32 error 231)` @21:33:46Z). Both killed; re-launched ONCE via the proven instrumented-bat + one-shot task path: **host PID 10284, Console session 1**, marker `PID=10284 SESSION=1 TS=2026-12-14T00:34:20+03:00`; listeners TCP 47987 + 47988 (owned by 10284); startup block @21:34:20Z clean: `catalog.ready entries=105 revision=105 duration_ms=267`, `host.start port=47987`, `host.pairing_code_pipe` (NO `_failed`), `host.media_start port=47988`, `tray.icon`. Running-image identity: `Get-FileHash` of the running process image = `F4F7C553...` == the new build (RUNSHA). House rule: desktop `Windows Host.lnk` target = `C:\rwh\build\rwh-host.exe` EXISTS=True (the canonical path now serves the new image); autostart task `WindowsHost` Ready/Interactive-only, untouched. Pairing: fresh code via `--get-pairing-code`, passed ONLY via `RWH_PAIRING_CODE` ([REDACTED], never persisted); pair accepted t=198 ms, paired t=212 ms.

**Gate — close_app PACKAGED (the point of this cycle): PASS — the chain is complete and live-proven.** Fresh Calculator (`Microsoft.WindowsCalculator_8wekyb3d8bbwe!App`, app_id `app-887e15b0dbc5d2a6`, session `8e4ffb52-201e-47a1-9c1c-14e1a0bbbdad`, window `c35afc2d-7333-424a-8203-1e92f62bd31d` 1024x800 visible, `launch.session activation_pid=12048`; every `gate_rejected` line for that window carries `owner_pid=12048` — the anchored window's owner IS the real CalculatorApp.exe, CoreWindow shape, confirming the pid-resolution link). UWP grab smoke also in-run: `[wgc] initial_grab window_id=c35afc2d result=ok size=1024x800 seq=0` (x2 — original + recreated surface), stop census `arrived=0 frame_req=4875 emitted=1 handler_err=0` (the grabbed frame passed the encoder), harness `FIRST_FRAME keyframes=1 t_ms=23948`, `frame_ticks[c35afc2d]=1`. **The close: `CLOSE_APP_SEND t=209297` -> `CLOSE_APP_RESULT t=213130 ok=1 error_code=(empty)` — 3833 ms**, INSIDE the predicted ~2.5-4.5 s window: the exit-wait observed the real app pid's late-close on a WAITABLE handle within the 4 s budget (contrast the pre-fix signature `close_refused` @~320 ms, record 9f6c517). Host-side corroboration: `session.close_app app-887e15b0dbc5d2a6 state=ok` @21:39:59Z; `capture.unshare_queued remove_reason=closed` @21:39:58Z + `capture.window_released` @21:40:01Z; `[wgc] stop err=none` with the full clean teardown stage chain (stop_enter -> cadence_join -> frame_wait -> event_detach -> session_close -> pool_close -> stop). Harness `WINDOW_REMOVE reason=closed` t=213086 (44 ms BEFORE the result — the process-exit observation led the window-removal propagation, as designed). **Real-pid confirmation:** the wait targeted pid 12048 = the real CalculatorApp.exe (window owner of the anchored window; NOT a broker/AFH) — and the original process is GONE after the close (tasklist shows only the relaunched instance). **Relaunch on the SAME host PID works:** `LAUNCH_RESULT state=started` t=263606 (session `b8b219f1-6e20-4c17-a89d-0370ed605f46`), `launch.session activation_pid=10556`, CalculatorApp.exe 10556 running (START=00:40:49), `window.announced` for the new session's helper window, no host restart. Harness `RELAUNCH_OK t=265797 frames=1` — CAVEAT (harness artifact, recorded): the harness's `waitNewAnnounce` matched Notepad's DPI re-announce (window `32b2fcc2`) rather than the relaunched Calculator's hidden helper window (`e37c7d5b`) — the relaunch itself is proven host-side (launch.session + running process + announced window). **No `close_refused` @~320 ms signature occurred; no suspended-instance ambiguity** (the app exited naturally inside the budget — the honest post-budget refusal case for a never-processing suspended instance was not exercised and is orthogonal).

**Smoke / regressions (light battery).** (a) CLASSIC close_app (charmap, app_id `app-58fe1de16f6f4f31`): `CLASSIC_CLOSE_APP_RESULT ok=1 error_code=(empty) elapsed_ms=199` — the retained-handle path is unchanged (prompt close). (b) STREAMS: charmap window `3b1b24a3` stop census `arrived=4648 emitted=4648` (`frame_ticks=4763`, `keyframe_counts=80`); Notepad window `32b2fcc2` `arrived=2015+81 emitted` (`frame_ticks=4805`, `keyframes=162`) — classic capture/encode healthy, NO regression; the UWP grab branch also delivered its first frame (`initial_grab result=ok` + `frame_ticks=1`) — BOTH smoke branches satisfied. (c) P2 DPI flip-flop: PASS — target = most-frame-ticks window (`32b2fcc2`, ticks 2676), `dpi_seq=150->100->150`, `keys_sent=4`, `DPI_FLIP_FLOP channel=open close_reason=none pass=1 ticks_after=2944`; ZERO `authenticationFailed` (host.log count=0 over the run window). Client `decoded>=1` remains DEFERRED (Mac harness VT decoder environmental crash; `--no-decode`; host-side evidence primary per the recorded gate signature).

**Battery facts.** Harness RWHE2EHarness (Mac-local scratch; repo untouched), `--no-decode`, peer 192.168.100.156; catalog 105 entries revision 105; `CHANNEL_CLOSED reason=clean` t=266005; total ~266 s; `input_sent=12`. Pairing code [REDACTED] (never persisted). No window titles extracted/logged anywhere (registry UUID window_id only).

**Cleanup / leave-good.** Harness test apps terminated: charmap closed by the classic-close test; Notepad 12524 + relaunched Calculator 10556 — graceful `taskkill` REFUSED ("can only be terminated forcefully"), `/F` used for these harness-launched test apps ONLY. Scratch schtasks ALL deleted (`rwh_build_gate8`, `rwh_deploy_gate8`, `rwh_deploy_gate8b`, `rwh_deploy_gate8c` — create/run/delete; no `rwh_*` tasks remain); scratch scripts deleted (`rwh_lnk_check_gate8.ps1`, `build-run-gate8.bat`). Production host PRESERVED running on the new image (PID 10284, sha `F4F7C553...`, listeners 47987/47988, session 1); `WindowsHost` autostart Ready/Interactive-only untouched. PC left ON — NO power actions. Backups preserved: `rwh-host-bde8bb9.exe` (527BA9C9... verified), `rwh-host-0805bf5.exe`, `rwh-host-364b0e5.exe`, `rwh-host-877ce24-backup.exe`.

## FIX-PROCESSWAITER-SYNCHRONIZE INTEGRATION merge record — FF-merged @ 1b5c323d2c4224cf858e11be399a6ea3fcd8dd12 (base 9f6c517e3c2e091ddbede7fb6d00e4c5f23c78d9; 3 commits: RED test eb9382e8720048a32609c0ed5fd0e4dbf97ba78e, fix 7c8aa32804e906b2a8c78f624f25cc1e7182d2a3, STATUS record 1b5c323d2c4224cf858e11be399a6ea3fcd8dd12); independent review CONFIRMED (fix-shape APPROVED: the exit-wait pid-fallback `OpenProcess` in win32/catalog/Win32ProcessWaiter.cpp now uses `static_cast<DWORD>(core::kExitWaitProcessAccessMask)` = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE (0x00101000) from the NEW portable header core/exit_wait_access.hpp — raw-bit constants kProcessQueryLimitedInformation=0x001000 + kSynchronize=0x00100000 (windows.h named constants unavailable on macOS; house pattern cf. core/cadence_redraw.hpp); the seam CONSUMES the constant (single source of truth) and static_asserts BOTH portable bits against the SDK macros at the call site (`PROCESS_QUERY_LIMITED_INFORMATION == core::kProcessQueryLimitedInformation`, `SYNCHRONIZE == core::kSynchronize`) so the constant and the OS cannot drift; RETAINED-HANDLE/CLASSIC PATH UNCHANGED — the `if (process_handle)` branch is checked FIRST and is byte-identical (classic apps keep the authoritative SEE_MASK_NOCLOSEPROCESS handle); BUDGET/SEMANTICS UNCHANGED — core/app_close_service.* untouched (diff EMPTY: 300 ms decision + <=4000 ms exit-wait in 200 ms slices, <=20 calls, first-observed-exit, stuck refuses); Win32ProcessProbe UNCHANGED (point-in-time GetExitCodeProcess query, NOT a wait — correctly needs no SYNCHRONIZE); NO protocol change, no new dependencies; SCOPE EXACTLY 6 FILES: NEW core/exit_wait_access.hpp + NEW tests/exit_wait_access_test.cpp (4 guards: MaskIncludesSynchronize = THE regression discriminator, MaskIncludesQueryLimitedInformation, MaskIsExactlyQueryLimitedOrSynchronize, BitValuesMatchWin32Abi) + tests/CMakeLists.txt registration + win32/catalog/Win32ProcessWaiter.{cpp,hpp} + docs/STATUS.md; `git diff` over protocol/ and remote-windows-client/ EMPTY (client byte-unchanged — no client suite needed); no harness/scratch leakage; no secrets/PII/window titles (raw bit constants only); CROSS-OWNER ADJUDICATION: the new portable constant lands in core/ (H-FOUND per the ownership table) while the seam/branch is H-CATALOG — ACCEPTED as a minimal ADDITIVE interface: NO existing core/ file modified (the only core/ change is the NEW header), precedent core/process_lineage.hpp (H-FOUND, consumed by the H-CATALOG win32/catalog/Win32ProcessTree.cpp adapter) and core/cadence_redraw.hpp (consumed by H-MEDIA); because the seam consumes the constant + static_asserts it, guarding the constant guards the seam), protocol byte-identical sha256 48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f re-verified at review AND at the merged head (content hash; git diff over protocol/ EMPTY), **RED independently re-confirmed at the branch head** (clean tree, HEAD == 1b5c323d2c4224cf858e11be399a6ea3fcd8dd12 == origin branch head; ONLY the constant's value in core/exit_wait_access.hpp reverted to the PRE-FIX defective QLI-only value `kExitWaitProcessAccessMask = kProcessQueryLimitedInformation` (0x1000, SYNCHRONIZE bit dropped), branch test file KEPT; rebuilt; ctest: **509 tests, 507 passed, 2 failed — EXACTLY the 2 discriminators**, verbatim: `ExitWaitAccess.MaskIncludesSynchronize` (tests/exit_wait_access_test.cpp:33 `Expected: (kExitWaitProcessAccessMask & kSynchronize) != (0u), actual: 0 vs 0`) + `ExitWaitAccess.MaskIsExactlyQueryLimitedOrSynchronize` (:47 `kExitWaitProcessAccessMask Which is: 4096` vs `kProcessQueryLimitedInformation | kSynchronize Which is: 1052672`); the 2 QLI/ABI pin guards stayed GREEN as claimed; constant restored -> **509/509**; NOTE the Win32 seam's static_assert is PC-side (win32/catalog does NOT compile on macOS) so the Mac RED is purely the runtime guard-test assertions), host portable Mac suite **509/509 at the branch head AND 509/509 at the merged head** (505 baseline + 4 new guards), Win32/PC targets NOT RUN on macOS (house rule) — the PC MSVC compile gate and the PC live gate are required BATCHED steps (NOT run here; the PC was deliberately not touched in this integration), doc correction in this commit: the FIX child record's heading status updated from "branch PUSHED — NOT MERGED" to MERGED (FF). **Batched PC gate signatures (PENDING the batch):** (1) MSVC compile — clean rebuild must compile win32/catalog/Win32ProcessWaiter.cpp with the two new static_asserts (a drift would be a compile error, by design); (2) LIVE gate — `close_app` on packaged Calculator (Microsoft.WindowsCalculator_8wekyb3d8bbwe!App) -> `CLOSE_APP_RESULT ok=1` (error_code empty) within ~2.5-4.5 s of CLOSE_APP_SEND (the exit-wait observes the real app pid's ~3 s late-exit on a WAITABLE handle), then WINDOW_REMOVE + process exit + RELAUNCH on the same host PID; classic-app close (charmap/Notepad) stays ok/prompt (retained-handle path unchanged); a genuinely stuck/suspended-never-exiting app still refuses within <=~4.3 s (honest post-budget refusal); **CAVEAT (carried from the merge-record pattern): if a live run STILL shows close_refused @~320 ms WITH a correct real-app pid, the SYNCHRONIZE bit did not take effect — re-check the deployed image contains 7c8aa32804e906b2a8c78f624f25cc1e7182d2a3 and that the seam consumes core::kExitWaitProcessAccessMask.** This integration COMPLETES the close_app packaged chain: real-pid resolution (FIX-CLOSEAPP-PACKAGED-PID, 6087dc2d2fea100259e727d4c2319c3c32c0705e — wait on the REAL app pid, not the broker) + this waitable-handle seam fix -> packaged Calculator close_app observes the real ~3 s exit inside the 4 s budget and returns ok=1; together with FIX-UWP-INITIAL-COMPOSITE-GRAB, packaged Calculator is now VISIBLE (grab), CLOSEABLE (real-pid exit-wait), and the close is OBSERVABLE (waitable handle). Closes LIVE-GATE-BATCH-2026-12-13 Part 4 Gate 2. Branch 1b5c323d2c4224cf858e11be399a6ea3fcd8dd12 left on origin for the record (not deleted).

## FIX-PROCESSWAITER-SYNCHRONIZE — close_app packaged-class false negative FULLY closed: the bounded exit-wait seam's pid-fallback `OpenProcess` now includes `SYNCHRONIZE` (`PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE` = 0x00101000), so the pid-fallback handle is WAITABLE and the packaged app's real ~3 s late-exit is observed INSIDE the 4 s budget -> `ok=1` instead of a blind `close_refused` @~320 ms (completes the close_app packaged chain: real-pid resolution 6087dc2 + this waitable-handle seam fix; closes the LIVE-GATE-BATCH-2026-12-13 Part 4 Gate 2 FAIL) — FIX child (TDD), branch `agent/H-CATALOG/FIX-PROCESSWAITER-SYNCHRONIZE`, base `9f6c517e3c2e091ddbede7fb6d00e4c5f23c78d9`, RED `eb9382e8720048a32609c0ed5fd0e4dbf97ba78e`, fix `7c8aa32804e906b2a8c78f624f25cc1e7182d2a3`, branch PUSHED + MERGED (FF) @ 1b5c323d2c4224cf858e11be399a6ea3fcd8dd12 — see the INTEGRATION merge record above, 2026-12-13

**Defect (live, PROVEN).** LIVE-GATE-BATCH-2026-12-13 Part 4, Gate 2 (record `9f6c517e3c2e091ddbede7fb6d00e4c5f23c78d9`, image `527BA9C9`, production host PID 11556): `close_app` on packaged Calculator (`Microsoft.WindowsCalculator_8wekyb3d8bbwe!App`, app_id `app-887e15b0dbc5d2a6`) returned `close_refused` at **323 ms** EVEN THOUGH the pid was CORRECT (the FIX-CLOSEAPP-PACKAGED-PID window-owner-pid resolution works — the anchored/tracked window's owner pid IS the real CalculatorApp.exe, CoreWindow shape, per the gate's DISCRIMINATOR verdict) and the process was ALIVE (the app actually exited ~+3 s later — `capture.unshare_queued`/`registry_remove` at +3 s). The packaged-pid fix (6087dc2) resolved the pid; this is a SEPARATE defect one layer down — in the process-wait seam itself. User-visible class = "app closes but the host reports an error."

**Root cause (PROVEN A/B on DESKTOP-PC session 1 — NOT re-derived).** `win32/catalog/Win32ProcessWaiter.cpp` pid-fallback `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, ...)` (0x1000) — NO `SYNCHRONIZE` (0x00100000). A process handle opened WITHOUT SYNCHRONIZE cannot be waited on: `WaitForSingleObjectEx` fails INSTANTLY (`WAIT_FAILED` rc=0xFFFFFFFF within 0-5 ms of each call), and the seam maps `WAIT_FAILED -> StillRunning`. The bounded exit-wait loop (200 ms poll / 4000 ms budget / <=20 calls) therefore burned its ENTIRE budget in ~20 ms -> `close_refused` @~320 ms even with the correct real-app pid. **A/B evidence (identical live packaged pid, session-1 context):** `OpenProcess(0x1000)` -> handle OK but `WaitForSingleObject(200)` -> `WAIT_FAILED` @0-5 ms x3; `OpenProcess(0x00101000)` (QLI|SYNCHRONIZE) -> `WAIT_TIMEOUT` (258) @~200 ms x3 (a proper blocking wait); control (the host's OWN pid, 0x1000) -> the same instant `WAIT_FAILED` (proving it is the ACCESS MASK, not anything packaged-specific). With SYNCHRONIZE present, the app's ~3 s exit sits INSIDE the 4 s budget -> `ok=1` @~3 s.

**Why the portable suite missed it (the test gap).** The close_app suite (`tests/app_close_service_test.cpp`) injects a FAKE `IProcessWaiter` (`PackagedBlindWaiter`), which cannot observe the REAL seam's `OpenProcess` access mask — the suite passed 505/505 with this bug present. A fake models the seam's DECISION contract (which pid/handle/timeout it is called with), not its Win32 resource acquisition (the access mask the real handle is opened with).

**Fix shape (minimal — ONE access-mask bit + a portable guard).** The pid-fallback `OpenProcess` now uses `core::kExitWaitProcessAccessMask` = `PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE` (0x00101000), a NEW portable constant in `core/exit_wait_access.hpp` (raw-bit values, house pattern cf. `core/cadence_redraw.hpp`). The Win32 call site `static_assert`s the portable bits against the SDK macros (`PROCESS_QUERY_LIMITED_INFORMATION`, `SYNCHRONIZE`) so the constant and the OS agree (cf. `win32/capture/WgcCaptureSource.cpp`). UNCHANGED by design: the retained-handle path (classic apps — authoritative, adequate access); the bounded budget/semantics (300 ms decision + <=4000 ms exit-wait in 200 ms slices, first-observed-exit, stuck refuses — `core/app_close_service.*` untouched); `Win32ProcessProbe::isAlive` (point-in-time `GetExitCodeProcess` query, NOT a wait — correctly needs no SYNCHRONIZE); no protocol change; no new dependencies (OpenProcess/WaitForSingleObject/SYNCHRONIZE are core Win32 OS APIs).

**Test-gap closure (portable guard — the task's PREFERRED approach).** NEW `tests/exit_wait_access_test.cpp` (4 tests) pins the mask on the Mac suite: `MaskIncludesSynchronize` (THE regression — fails if SYNCHRONIZE is ever dropped again), `MaskIncludesQueryLimitedInformation`, `MaskIsExactlyQueryLimitedOrSynchronize` (pins the whole 0x00101000 decision), `BitValuesMatchWin32Abi`. Because the Win32 seam now CONSUMES the constant (single source of truth) and static_asserts it against the SDK macros, guarding the constant guards the seam. LIMITATION (documented, not hidden): the portable guard pins the MASK; the definitive proof that a LIVE handle is waitable is the batched PC-side real-handle test / live gate below — a Mac test cannot open a real process handle.

**TDD evidence (seam-then-flip).** Branch off base `9f6c517e...` (verified == `origin/main` at task start). Commit 1 RED `eb9382e`: introduced the seam (`core/exit_wait_access.hpp`) carrying the PRE-FIX defective value (QLI only) + the guard test, so the test fails GENUINELY (the mask lacks SYNCHRONIZE) — the production Win32 seam was untouched at that commit. **2 FAILED of 4** guard tests, verbatim — `ExitWaitAccess.MaskIncludesSynchronize` (`:33 Expected: (kExitWaitProcessAccessMask & kSynchronize) != (0u), actual: 0 vs 0`) + `ExitWaitAccess.MaskIsExactlyQueryLimitedOrSynchronize` (`:47 kExitWaitProcessAccessMask Which is: 4096` vs `kProcessQueryLimitedInformation | kSynchronize Which is: 1052672`); the 2 QLI/ABI pin tests pass by construction. Suite at RED: 509 tests, 507 passed, 2 failed (the ONLY failures are the 2 new discriminators — nothing else regressed). Commit 2 GREEN `7c8aa32`: flipped the constant to QLI|SYNCHRONIZE + wired the Win32 seam to consume it + added the call-site static_asserts -> **509/509 passed**.

**Suite (Mac, this branch at GREEN).** `cmake --build remote-windows-host/build -j && ctest --test-dir remote-windows-host/build --output-on-failure`: **509/509 passed, 0 failed** (505 baseline + 4 new; 27.84 s). Protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified (`git diff` over `protocol/` + `remote-windows-client/` EMPTY at the branch head). Diff scope EXACTLY 6 files: NEW `core/exit_wait_access.hpp` + NEW `tests/exit_wait_access_test.cpp` + `tests/CMakeLists.txt` (register the guard) + `win32/catalog/Win32ProcessWaiter.{cpp,hpp}` (the fix) + this record. **Win32 seam: NOT RUN** (does not compile on macOS — house rule; the PC MSVC compile gate is BATCHED). **PC live: NOT RUN** (batched per task; the PC was untouched).

**Documented behavior note (NOT fixed here — a distinct class).** A genuinely SUSPENDED packaged instance may never process a posted `WM_CLOSE` (observed: a relaunched suspended Calculator instance ignored WM_CLOSE for 10+ min). For such an instance an honest post-budget `close_refused` is CORRECT behavior, DISTINCT from this seam bug (which made a LIVE, exiting app refuse). The live-gate close_app scenario has the app exiting ~3 s (within budget) -> this seam fix makes that case `ok=1`. Do NOT resume/activate suspended instances in this task.

**Expected LIVE signature for the next batched PC gate (PENDING — the PC runner was NOT touched in this fix; per the batching rule the verification is explicitly NOT RUN pending the batch).** `close_app` on packaged Calculator -> `CLOSE_APP_RESULT ok=1` (error_code empty) within ~2.5-4.5 s of `CLOSE_APP_SEND` (the exit-wait now observes the real app pid's ~3 s late-close using a WAITABLE handle), then `WINDOW_REMOVE` + process exit + RELAUNCH on the same host PID works. Classic-app close (charmap/Notepad) stays ok/prompt (retained-handle path unchanged). A genuinely stuck/suspended-never-exiting app still refuses within <=~4.3 s. Pre-fix signature was `close_refused` @~320 ms; if a live run STILL shows it WITH a correct real-app pid, the SYNCHRONIZE bit did not take effect — re-check the deployed image contains 7c8aa32 and the seam consumes `core::kExitWaitProcessAccessMask`.

**Cross-reference.** This COMPLETES the close_app packaged chain: real-pid resolution (FIX-CLOSEAPP-PACKAGED-PID, 6087dc2 — wait on the REAL app pid, not the broker) + this seam fix (the pid-fallback handle is WAITABLE) -> packaged Calculator close_app observes the real ~3 s exit within the 4 s budget and returns `ok=1`. Together with FIX-UWP-INITIAL-COMPOSITE-GRAB, packaged Calculator is now VISIBLE (grab), CLOSEABLE (real-pid exit-wait), and the close is OBSERVABLE (waitable handle).

**House-rule checks + ownership footprint.** Conventional Commits (`test`/`fix`/`docs`); no secrets, no window titles/PII in any new surface (the guard uses raw bit constants only); no new dependencies; `docs/STATUS.md` updated in the same change (this record). Branch pushed to `origin/agent/H-CATALOG/FIX-PROCESSWAITER-SYNCHRONIZE`; NOT merged — a separate INTEGRATION child reviews/merges per house rule. Ownership: the seam `win32/catalog/Win32ProcessWaiter.{cpp,hpp}` is H-CATALOG; the NEW portable constant `core/exit_wait_access.hpp` is a minimal ADDITIVE interface in `core/` (H-FOUND per the ownership table; precedent: `core/process_lineage.hpp` H-FOUND consumed by the H-CATALOG `win32/catalog/Win32ProcessTree.cpp` adapter, and `core/cadence_redraw.hpp` consumed by H-MEDIA) — NO existing `core/` file was modified, footprint documented here.

## LIVE-GATE-BATCH-2026-12-13 (Part 4) — batched PC cycle on image `527BA9C9` (built from main @ `bde8bb9bda4b35ed4abe03912509bd441d11987e`): Gate 0 MSVC compile PASS (first compile of the grab + close_app Win32 actors); deploy verified; **Gate 1 UWP initial-composite grab PASS**; **Gate 2 close_app packaged FAIL — root cause PROVEN: the `Win32ProcessWaiter` pid-fallback seam opens without `SYNCHRONIZE`, so every wait slice fails instantly (`WAIT_FAILED` -> `StillRunning`) and the bounded budget drains in ~20 ms -> `close_refused` @323 ms even with the correct real-app pid**; Gate 3 regressions PASS (classic streaming guard, P2 DPI flip-flop, lineage; crop NOT RUN); client `decoded>=1` deferred (Mac VT-decoder crash)

**Prechecks.** Mac main = `bde8bb9bda4b35ed4abe03912509bd441d11987e` (= `origin/main`, clean; merge record on top of `6087dc2d2fea100259e727d4c2319c3c32c0705e` <- `d9a5ac18bf06dcfd0005c730852de98c01812b27` <- `ededd3ff585d2d563eb97bf4b72df7cc2eeb56f0` <- `7eb6fc6b16c5b019b60cb9c05fa0e6cef8267cd1`). PC checkout `C:\rwh\pc-coherence` advanced `0805bf5` -> `bde8bb9` (fetch + checkout, clean tree). Previous image `F901943AAE18997FB02DF37A3D94706829F600AF20D019C0CE458404F811BC15` (3,491,840 B, host PID 12128) backed up to `C:\rwh\diag\rwh-host-0805bf5.exe` (Get-FileHash verified) BEFORE replacement. Protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`.

**Gate 0 — MSVC compile (CRITICAL; first compile of the new Win32 actors).** Clean rebuild on DESKTOP-PC via the runner (`clean` + `build`, instrumented bat, log `C:\rwh\diag\build.log`): START_MARKER 23:17:44.70, `RWH sha=bde8bb9bda4b35ed4abe03912509bd441d11987e`, `RWH status=cleaned`, `RWH status=build_ok`, `EXITCODE=0`, DONE_MARKER 23:19:22.92 (~98 s; MSVC 19.52.37029.0). The never-before-compiled-on-macOS actors compiled CLEAN: `[89/244] WgcCaptureSource.cpp.obj` (PrintWindow/CreateDIBSection/gdi32 grab actor), `[38/244] app_close_service.cpp.obj` (packaged-pid fix), `[122/244]`+`[202/244]` app_close_service_test, `[137/244]`+`[223/244]` initial_composite_grab_test, `[173/244] Linking rwh-host.exe`. ZERO `error C`/`error LNK`/`fatal error`; only pre-existing warnings (`tcp_socket.cpp(33)` C4172, SDK `xutility` C4244). **New image sha256 `527BA9C9ED574F32F7E4B13499D79B65D9ACAA7458958BE226A640E8C5FF2683`, 3,503,616 bytes.**

**Deploy.** Old host stopped (graceful `taskkill` refused — tray app; `taskkill /F` pre-authorized for our own host). New image launched via the PROVEN single-launch path (instrumented bat + one-shot Interactive schtasks `rwh_deploy_gate7`, task deleted; no double-fire): **host PID 11556, Console session 1**, marker `PID=11556 SESSION=1 TS=2026-12-13T23:20:24+03:00`; listeners TCP 47987 + 47988 (owned by 11556); startup block correct: `catalog.ready entries=105 revision=105 duration_ms=273`, `host.pairing_epoch`, `host.start port=47987`, `host.pairing_code_pipe` (NO `_failed`), `host.media_start port=47988`, `tray.icon`. Pairing: fresh code via `--get-pairing-code`, passed ONLY via `RWH_PAIRING_CODE` ([REDACTED], never persisted); pair accepted t=201 ms, paired t=206 ms. House rule: desktop `Windows Host.lnk` target = `C:\rwh\build\rwh-host.exe` EXISTS=True (verified via `rwh_lnk_check.ps1`); autostart task `WindowsHost` Ready/Enabled -> canonical path, untouched.

**Gate 1 — UWP initial-composite grab (FIX-UWP-INITIAL-COMPOSITE-GRAB): PASS.** Fresh Calculator (`Microsoft.WindowsCalculator_8wekyb3d8bbwe!App`, app_id `app-887e15b0dbc5d2a6`, window `f2af93ec-8573-4052-811e-3e32971b9167`, session `9fbc188e-3289-42b7-81a7-a99ccbdf984c`): host stderr `[wgc] initial_grab window_id=f2af93ec-8573-4052-811e-3e32971b9167 result=ok size=1024x800 seq=0` (fired twice — original surface + stage-2 recreated surface, each ~1.58 s after start, within the 1.5 s grace + dispatch); stop census `arrived=0 wait_ok=0 frame_req=979 emitted=1 handler_err=0` — the grabbed frame passed the encoder (`emitted=1`); harness `FIRST_FRAME keyframes=1 t_ms=24151`; report `frame_ticks[f2af93ec]=1`, `keyframe_counts[f2af93ec]=1` (pre-fix baseline: `arrived=0`, `packets_delta=0`, `FIRST_FRAME_TIMEOUT 90s decoded=0`). Host `media_stats` `packets_sent` increased across the run (`frames_stored` 5207 -> 7570+, `packets_sent` ≈ `frames_stored`-2). Classic-streaming guard held: NO `initial_grab` for any window already delivering frames (charmap `28079e83-…`, Notepad `1d2ef04b-…` never grabbed). **Client `decoded>=1` DEFERRED** — the Mac harness hardware VT decoder hard-crashes on the first real H264 frame (AppleAVD/`vtDecompressionDuctCreate`); battery run `--no-decode`; host-side `initial_grab`+`emitted`+`frame_ticks` are the primary proof per the recorded gate signature. Zero-frame watchdog ran its normal bounded course (`re_activate` 15.0 s -> `refresh_session` 30.0 s -> `give_up` — unchanged semantics; the grab complements it).

**Gate 2 — close_app packaged (FIX-CLOSEAPP-PACKAGED-PID): FAIL — `close_refused` @323 ms (pre-fix signature persists) despite the fix. ROOT CAUSE PROVEN (A/B on DESKTOP-PC, session 1): the `win32/catalog/Win32ProcessWaiter.cpp` pid-fallback opens with `PROCESS_QUERY_LIMITED_INFORMATION` (0x1000) — NO `SYNCHRONIZE` (0x00100000) — so `WaitForSingleObjectEx` on that handle fails INSTANTLY (`WAIT_FAILED` rc=0xFFFFFFFF in 0-5 ms per call), and the seam maps `WAIT_FAILED -> StillRunning` ("WAIT_FAILED (error) both report StillRunning"). The bounded loop (poll 200 ms, budget 4000 ms, max_calls 20) therefore burns its call budget in ~20 ms and returns `close_refused` @~320 ms even though `wait_pid` was CORRECT and the process was ALIVE.** Evidence: `CLOSE_APP_SEND t=208300` -> `CLOSE_APP_RESULT t=208623 error_code=close_refused ok=0` (harness EV); host.log `session.close_app app-887e15b0dbc5d2a6 state=failed result=close_refused` @20:27:01Z. The app ACTUALLY exited ~+3 s later (`capture.unshare_queued f2af93ec registry_remove` @20:27:04Z; helper `496d0326-…` `remove_reason=closed` @20:27:04Z) -> false-negative refusal. RELAUNCH on the same host PID works (`LAUNCH_RESULT state=started session 313d9319-…` t=259042; CalculatorApp.exe 9328 ran). **DISCRIMINATOR verdict: CoreWindow shape** — the anchored/tracked window's owner pid is the REAL CalculatorApp.exe (7684 = `launch.session activation_pid`; `gate_rejected owner_pid=7684`; the relaunched equivalent window owned by CalculatorApp.exe 9328, NOT AFH 1936). The task's 4.3 s-AFH case did NOT occur; the ~320 ms case did. **A/B proof (identical live packaged pid, session-1 context):** `OpenProcess(0x1000)` -> handle OK but `WaitForSingleObject(200)` -> `WAIT_FAILED` @0-5 ms ×3; `OpenProcess(0x00101000)` (QLI|SYNCHRONIZE) -> `WAIT_TIMEOUT` (258) @~200 ms ×3 (correct blocking wait); control (host pid 11556, 0x1000) -> same instant `WAIT_FAILED` (access-mask issue, NOT packaged-specific). With a working seam, the app's real ~3 s exit sits INSIDE the 4 s budget -> `ok=1` @~3 s would have returned (the fix's design is sound; the seam bug defeats it). Note: the portable RED/GREEN suite used a FAKE waiter (`PackagedBlindWaiter`) — fake-based tests cannot catch a real-seam access-mask defect. The prior cycle's "OpenProcess(broker) fails" diagnosis described the symptom but mislocated the failure: this cycle the session's activation pid WAS the real app (7684), `OpenProcess` SUCCEEDED in the session-1 context (replica probe), and the WAIT failed (SYNCHRONIZE). Side observation: the relaunched Calculator instance (9328) ignored a directly-posted WM_CLOSE for 10+ minutes (suspended UWP instance — messages queued, never processed; graceful close of a SUSPENDED instance cannot succeed — an honest `close_refused` after the budget is then the correct outcome, distinct from this seam bug). **Follow-ups (NOT implemented this cycle, per task):** (1) add `SYNCHRONIZE` to the seam's OpenProcess access mask (`win32/catalog/Win32ProcessWaiter.cpp`: `PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE`); (2) add a seam-level real-handle test class (fakes cannot catch this defect class); (3) the OPTIONAL H-CATALOG follow-up (retain a real handle at launch, `Win32Launcher.cpp:267`) remains open but is NOT the needed fix for this failure mode.

**Gate 3 — regressions.** (a) CLASSIC streaming guard: **PASS** — charmap (`app-58fe1de16f6f4f31`, window `28079e83-7863-4a95-a613-efade3ce075a`): frames FLOW (`arrived=5144 wait_ok=5144 emitted=5144` stop census; `frame_ticks=5253`, `keyframe_counts=88`); NO `initial_grab` fired for it (guard held); classic `close_app` `ok=1` `error_code=` empty `elapsed_ms=193` (retained-handle path prompt, unchanged). (b) P2 DPI flip-flop: **PASS** — `DPI_FLIP_FLOP channel=open pass=1 ticks_before=2481 -> ticks_after=2770` (window `1d2ef04b-…`, `dpi_seq=150->100->150`, `keys_sent=4`); media channel STAYED OPEN across the flip (`channel=open`, `close_reason=none` at flip completion); ZERO `authenticationFailed` (host.log count=0 over the run window). (c) crop: **NOT RUN** (no crop phase in this battery — recorded as NOT RUN, never as passed). Notepad lineage attribution: **PASS** — `window.lineage_attributed window=c0643c5d-… session=1d9bd12c-… app-6e46d62681892514 activation_pid=11572 owner_pid=4284 depth=1` @20:25:38Z (packaged Notepad: activation pid ≠ window-owner pid; bounded descendant resolved).

**Battery facts.** Harness RWHE2EHarness (Mac-local scratch; extended this cycle with a Phase 8.5 classic close_app regression — scratch only, repo untouched), `--no-decode`, peer 192.168.100.156; catalog 105 entries; `CHANNEL_CLOSED reason=clean` t=261510; total ~261.5 s. Pairing code [REDACTED] (never persisted). No window titles extracted/logged anywhere (registry UUID window_id only).

**Cleanup / leave-good.** Harness test apps terminated: charmap closed by the classic-close test; Calculator 9328 + Notepad 4284 — graceful `taskkill` REFUSED ("can only be terminated forcefully"), `/F` used for these harness-launched test apps ONLY. Scratch probes deleted (`rwh_wmclose_probe.bat`, `rwh_waitreplica.bat`, diagnostic ps1s); ALL scratch schtasks deleted (`rwh_deploy_gate7`, `rwh_wmclose_probe`, `rwh_waitreplica` — create/run/delete; no `rwh_*` tasks remain). Production host PRESERVED running on the new image (PID 11556, sha `527BA9C9…`, listeners 47987/47988); `WindowsHost` autostart Ready/Enabled untouched. PC left ON — NO power actions. Backups preserved: `rwh-host-0805bf5.exe` (F901943A…, verified), `rwh-host-364b0e5.exe`, `rwh-host-877ce24-backup.exe`.

## FIX-CLOSEAPP-PACKAGED-PID — close_app packaged-class (UWP) false negative FIXED: the bounded exit-wait now waits on the REAL app process — the window-owner pid resolved from the session's tracked window (Win32: GetWindowThreadProcessId) — instead of the blind broker pid; packaged Calculator flips `close_refused` @~321ms -> `ok` at its real ~3s late-exit (closes the LIVE-GATE-BATCH-2026-12-13 close_app FAIL; complements FIX-UWP-INITIAL-COMPOSITE-GRAB — packaged Calculator is now both VISIBLE (grab) and CLOSEABLE (real-pid exit-wait)) — FIX child (TDD), branch `agent/H-APPS/FIX-CLOSEAPP-PACKAGED-PID`, base `ededd3ff585d2d563eb97bf4b72df7cc2eeb56f0`, RED `56a67bf099d5f2ab009e822512059beceef1a716`, fix `d9a5ac18bf06dcfd0005c730852de98c01812b27`, branch PUSHED + MERGED (FF) @ 6087dc2d2fea100259e727d4c2319c3c32c0705e — see the INTEGRATION merge record above, 2026-12-13

## FIX-CLOSEAPP-PACKAGED-PID INTEGRATION merge record — FF-merged @ 6087dc2d2fea100259e727d4c2319c3c32c0705e (base ededd3ff585d2d563eb97bf4b72df7cc2eeb56f0; 3 commits: RED test 56a67bf099d5f2ab009e822512059beceef1a716, fix d9a5ac18bf06dcfd0005c730852de98c01812b27, STATUS record 6087dc2d2fea100259e727d4c2319c3c32c0705e); independent review CONFIRMED (fix-shape APPROVED: the wait_pid resolution is ADDITIVE and sits immediately before the bounded exit-wait loop in core/app_close_service.cpp ONLY — `uint32_t wait_pid = sess.pid; if (sess.process_handle == nullptr && target->pid != 0) wait_pid = target->pid;` — the single seam call changed from waitExit(sess.pid, ...) to waitExit(wait_pid, ...); the ADDITIVE GUARD IS AIRTIGHT: (a) a retained handle is checked FIRST inside the production seam (win32/catalog/Win32ProcessWaiter.cpp:15 — `if (process_handle) h = handle` before the pid fallback), so with a handle retained the passed pid is inert and the CLASSIC path is provably unchanged (the ClassicRetainedHandlePathUnchangedWaitsOnHandle test pins this and passes pre-fix by construction); (b) no handle + target->pid != 0 -> wait on the window-owner pid (the packaged class: the real app process, e.g. CalculatorApp.exe, not the broker); (c) no handle + target->pid == 0 -> falls back to sess.pid (existing behavior — no crash, no hang; an unobserved exit still never reports ok); TIMING verified in code: `target` is a WindowRecord VALUE SNAPSHOT from registry_->all() resolved BEFORE control_->requestClose, so the window-owner pid was captured WHILE THE WINDOW STILL EXISTED and survives its destruction during the decision slice or exit-wait; the window-owner pid is consumed through the EXISTING injected seams (the registry snapshot the service already takes + IProcessWaiter::waitExit's existing pid parameter) — WindowRecord.pid is pre-existing H-WINDOWS API (core/window_registry.hpp), NO new interface, NO cross-owner edit — PURE H-APPS adjudication APPROVED; SCOPE EXACTLY 4 FILES (core/app_close_service.{hpp,cpp} +46/-1 production, tests/app_close_service_test.cpp +313 test-only-in-56a67bf, docs/STATUS.md); `git diff --name-only` over protocol/ + remote-windows-client/ EMPTY (client byte-unchanged — no client suite needed); no harness/scratch leakage; no secrets/PII/window titles (test pids/hwnds are synthetic constants; app names in docs are test targets, never window titles); BUDGET/SEMANTICS UNCHANGED (decision slice close_wait_ms=300 + exit_wait_budget_ms=4000 in exit_poll_interval_ms=200 slices, <=20 slices, first-observed-exit return, stuck app still refuses <=~4.3s — the loop body, bounds, and call-count guard are byte-identical apart from the pid argument); the LIVENESS PROBE is deliberately UNCHANGED (conservative — the fix is scoped to the exit-wait only, adjudicated CORRECT: a dead/unopenable broker must never yield a false not_running, and the probe still consults sess.pid/handle as before); NO protocol change, no new seams, no new dependencies), protocol byte-identical sha256 48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f re-verified at review AND at the merged head (content hash; git diff over protocol/ EMPTY), **RED independently re-confirmed at the branch head** (clean tree, HEAD == 6087dc2d2fea100259e727d4c2319c3c32c0705e == origin branch head; the PRODUCTION file core/app_close_service.cpp checked out from base ededd3ff585d2d563eb97bf4b72df7cc2eeb56f0 while KEEPING the branch test file; rebuilt; **3 FAILED of 33 in app_close_service_test — EXACTLY the 3 packaged discriminators**, verbatim: `AppCloseService.PackagedAppWaitsOnWindowOwnerPidAndExitsWithinBudgetIsOk` (:928 `Value of: r.ok Actual: false`; :935 x20 `w.pid Which is: 6232` vs `PackagedCloseHarness::kRealPid Which is: 12912` — the exit-wait addressed to the BROKER on every slice = BLIND); `AppCloseService.PackagedAppFastCloseUsesCapturedWindowOwnerPid` (:968 r.ok false; :973 w.pid 6232 vs 12912); `AppCloseService.PackagedAppStuckRealProcessIsRefusedAfterBoundedBudget` (:1003 x20 w.pid 6232 vs 12912 — refusal backed by the blind broker, not the real pid); the classic guard `AppCloseService.ClassicRetainedHandlePathUnchangedWaitsOnHandle` stayed GREEN as claimed (passes pre-fix by construction — the retained-handle regression guard); production file restored -> **505/505**), host portable Mac suite **505/505 at the branch head AND 505/505 at the merged head** (501 baseline + 4 new; app_close_service_test 33/33 = 29 AppCloseService.* + 4 CloseAppDispatch.*), Win32/PC targets NOT RUN on macOS (house rule) — the PC MSVC compile gate and the PC live gate are required BATCHED steps (NOT run here; the PC was deliberately not touched in this integration), doc correction in this commit: the FIX child record's heading status updated from "NOT MERGED — pending INTEGRATION review" to MERGED (FF))

**Batched PC compile gate + live-gate signature (PENDING — the PC runner was NOT touched in this integration; per the batching rule the runner verification is explicitly NOT RUN pending the batch):** the batched PC cycle must (1) run the MSVC compile gate (the Win32 app targets do not compile on macOS — house rule); (2) re-verify deploy integrity FIRST (checkout HEAD + exe sha256 + clean tree) before adjudicating any gate; (3) gate signature: `close_app` on packaged Calculator (`Microsoft.WindowsCalculator_8wekyb3d8bbwe!App`) -> `CLOSE_APP_RESULT ok=1` (error_code empty) at ~2.5-4.5 s after CLOSE_APP_SEND (the app's real ~3 s late-close observed by the exit-wait on the REAL app pid — pre-fix signature was `close_refused` @~321 ms; if a live run STILL shows that, the window-owner pid resolution did not fire — re-check that the session's tracked/anchored window carries the REAL app pid and revert the wait_pid hunk of d9a5ac18bf06dcfd0005c730852de98c01812b27 to confirm the blind spot is otherwise unchanged); then WINDOW_REMOVE reason=closed + process exit; a classic-app close (Notepad/charmap) stays ok and prompt (retained-handle path byte-identical); a genuinely stuck app still refuses at <= ~4.3 s. **CARRIED-FORWARD OPEN QUESTION for the live gate (flagged by the FIX child):** the live DIAG observed BOTH pid shapes for packaged Calculator — the CoreWindow owned by CalculatorApp.exe AND the top-level ApplicationFrameWindow owned by ApplicationFrameHost.exe (AFH); this fix waits on the pid of the window the session TRACKS/ANCHORS. Confirm at the gate that the anchored window's owner pid is the REAL CalculatorApp.exe pid (CoreWindow shape); IF the anchored window is the ApplicationFrameWindow instead, the exit-wait would wait on AFH's pid (which does NOT exit with the app) and a ~4.3 s refusal is the discriminator — then the OPTIONAL H-CATALOG follow-up applies (retain a real process handle or resolve the real app pid at launch, win32/catalog/Win32Launcher.cpp:267). The portable test pins the contract either way: wait on the tracked window's owner pid.

**Defect (live, proven).** LIVE-GATE-BATCH-2026-12-13 (gate record `12899f67e86fa706a88ba8669aecefdffcc83436`, image `0805bf5`, production host PID 12128): `close_app` on packaged Calculator (`Microsoft.WindowsCalculator_8wekyb3d8bbwe!App`, app_id `app-887e15b0dbc5d2a6`, activation/broker pid 6232) returned `close_refused` at **321 ms** (300 ms decision slice + ~21 ms blind exit-wait) EVEN THOUGH the app ACTUALLY exited ~3 s later (`WINDOW_REMOVE reason=unavailable` at +2968 ms — the exact UWP late-close the FIX-CLOSEAPP-DECISION-WAIT fall-through targets). The gate's 5-link provenance chain proves the decision fix IS running on the deployed image — so this is NOT a regression of that fix; it is the structural handle gap underneath it. User-visible class = "app closes but the host reports an error."

**Root cause (code-traced at base).** The PACKAGED (UWP) launch path retains NO process handle — `win32/catalog/Win32Launcher.cpp:267`: "No process handle: ActivateApplication does not hand one out" — and the launch session's pid is the transient broker/bootstrapper (`core/catalog_service.cpp` retains whatever the launcher hands back). The bounded exit-wait in `core/app_close_service.cpp` therefore called `IProcessWaiter::waitExit(sess.pid=<broker>, sess.process_handle=nullptr, slice)`; the production seam (`win32/catalog/Win32ProcessWaiter.cpp`) falls back to `OpenProcess(broker)`, which FAILS instantly (the broker is reaped), and `if (!h) return StillRunning;` makes EVERY slice report StillRunning — the exit-wait is BLIND for the packaged class: it can never observe the real app's exit, so the budget always drains to `close_refused`. The REAL app pid IS discoverable from the announced window: `GetWindowThreadProcessId` on the tracked window returns the real CalculatorApp.exe pid (live DIAG observed e.g. 12912/15692), NOT the broker — and the window registry ALREADY records it (`WindowRecord.pid` via `win32/windows/Win32WindowSource.cpp:174-176` -> `core/window_registry.cpp` `rec.pid = info.pid`).

**Fix shape (minimal, portable-core only, ADDITIVE).** In `core/app_close_service.cpp` ONLY: immediately before the bounded exit-wait loop, resolve the pid to wait on — a retained process handle stays AUTHORITATIVE (the seam waits on the handle): the classic launch path is byte-identical; with NO retained handle (the packaged class) and a known window-owner pid (`target->pid != 0`), the exit-wait is addressed at the WINDOW-OWNER pid — the real app process; with no handle and no known window-owner pid, it falls back to `sess.pid` (existing behavior — no crash, no hang; an unverified exit still never reports ok). TIMING (constraint ii): `target` is the registry VALUE SNAPSHOT resolved BEFORE `requestClose` — so the window-owner pid is captured WHILE THE WINDOW STILL EXISTS and survives the window's destruction during the decision slice (fast close) or during the exit-wait (UWP late close). No protocol change, no client change, no new seams, no new dependencies; the liveness probe is deliberately UNCHANGED (conservative by design — a dead/unopenable broker never yields a false `not_running`; the mission scopes the exit-wait only).

**Ownership (pure H-APPS — NO cross-owner change).** `core/app_close_service.{hpp,cpp}` is the close-service owner's path (the two prior close_app fixes landed in the same file). The window-owner pid is ALREADY exposed by the H-WINDOWS registry (`WindowRecord.pid`) and the launch-session shape is ALREADY produced by H-CATALOG — the fix consumes both through the EXISTING injected seams (the registry snapshot the service already takes + `IProcessWaiter`). No interface change request needed. `win32/catalog/Win32Launcher.cpp` (retain a real handle for the packaged class) and the AFH-vs-CoreWindow pid question (below) are OPTIONAL follow-ups, NOT touched here.

**Budget shape (UNCHANGED).** Decision slice <= `close_wait_ms` (300 ms) + exit-wait <= `exit_wait_budget_ms` (4000 ms, 200 ms slices, <=20 slices, first-observed-exit return) = unified <= ~4.3 s worst case. Calculator class: the real process exit at ~2.3-3.3 s is now OBSERVABLE inside the budget -> `ok=true` at the first slice that sees it (~2.5-4.5 s). Genuinely stuck app: `close_refused` at <= ~4.3 s (honest — the stuck test asserts the refusal is backed by waiting on the REAL pid, bounded). Prompt classic closes stay prompt (no added latency).

**TDD evidence.** Branch off base `ededd3ff...` (verified == `origin/main` at task start). Commit 1 RED `56a67bf` (tests ONLY — production untouched at that commit, so the failures are the genuine pre-fix behavior): **3 FAILED of 4** new tests, verbatim — `AppCloseService.PackagedAppWaitsOnWindowOwnerPidAndExitsWithinBudgetIsOk` (`:928 Value of: r.ok Actual: false Expected: true` = pre-fix `close_refused`; `:935` x20 `w.pid Which is: 6232` vs `PackagedCloseHarness::kRealPid Which is: 12912` — the exit-wait addressed to the BROKER on every slice; `:941` waits 20 vs 13; `:942` waited_ms 0 vs 2600 — zero virtual wait on the real pid, i.e. BLIND); `AppCloseService.PackagedAppFastCloseUsesCapturedWindowOwnerPid` (`:968 r.ok Actual: false`; `:973 w.pid 6232 vs 12912`); `AppCloseService.PackagedAppStuckRealProcessIsRefusedAfterBoundedBudget` (`:1003 w.pid 6232 vs 12912` — the refusal was backed by the blind broker, not the real pid). The 4th new test `AppCloseService.ClassicRetainedHandlePathUnchangedWaitsOnHandle` PASSES pre-fix BY CONSTRUCTION (classic retained-handle regression guard). New test infrastructure: `PackagedBlindWaiter` fake (models the production seam's blind spot at the injected `IProcessWaiter` seam — handle authoritative; a pid that is not the real app with no handle = BLIND StillRunning; records every (pid, handle, timeout) call so a test can prove WHICH process the exit-wait targeted), `PackagedCloseHarness` (session registered with the BROKER pid + anchored window owned by the REAL app pid — the live-gate shape, built with the EXISTING registry APIs: `registerSession` + `setSessionAnchor`, which does not validate the anchor pid), `ClassicHandleHarness` (session pid + retained handle). Commit 2 GREEN `d9a5ac1`: the 3 RED tests PASS — the exit-wait is observed on the REAL pid (12912), NEVER the broker (13 slices @200 ms for the 2500 ms virtual exit; 3 slices for the 450 ms fast-close exit; bounded 20-slice refusal for the stuck case); `app_close_service_test` **33/33 PASSED** (29 `AppCloseService.*` + 4 `CloseAppDispatch.*`).

**Suite (Mac, this branch at GREEN).** `cmake --build remote-windows-host/build -j && ctest --test-dir remote-windows-host/build --output-on-failure`: **505/505 passed, 0 failed** (501 baseline + 4 new; 27.93 s). Protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified (content hash per `tools/export_protocol.sh`; `git diff` over `protocol/` + `remote-windows-client/` EMPTY at the branch head). Diff scope: `core/app_close_service.{hpp,cpp}` + `tests/app_close_service_test.cpp` + this record ONLY. **Win32 app targets: NOT RUN** (do not compile on macOS — house rule; the PC MSVC compile gate is BATCHED). **PC live: NOT RUN** (batched per task; the PC was untouched).

**Expected LIVE signature for the next batched PC gate.** `close_app` on packaged Calculator -> `CLOSE_APP_RESULT ok=1` (error_code empty) at ~2.5-4.5 s after `CLOSE_APP_SEND` (the app's real ~3 s late-close observed by the exit-wait on the REAL app pid); then `WINDOW_REMOVE reason=closed` + process exit + RELAUNCH on the same host PID unchanged. A classic-app close (Notepad/charmap) stays ok and prompt. A genuinely stuck app still refuses at <= ~4.3 s. Pre-fix signature was `close_refused` @~321 ms; if a live run STILL shows it, the window-owner pid resolution did not fire (re-check that the session's tracked/anchored window carries the REAL app pid — the FIX-PACKAGED-LINEAGE-ATTRIBUTION anchor shape — and revert the `wait_pid` hunk of `d9a5ac1` to confirm the blind spot is otherwise unchanged).

**Open question for the live gate (flagged, not re-derived here).** The live DIAG observed BOTH pid shapes for packaged Calculator: the CoreWindow `0x11054A` owned by CalculatorApp.exe (pid 14960, the E5 cap_pre target) AND the top-level ApplicationFrameWindow owned by ApplicationFrameHost.exe (pid 1936, E13b/E16b). This fix waits on the pid of the window the session TRACKS/ANCHORS (the announced CoreWindow per the gate's ANNOUNCE EV: `window_id=9cf6f555-... role=main visible=1`, tracked for the whole session). If the live gate shows the anchored window maps to the AFH frame instead, the exit-wait would wait on AFH's pid (which does NOT exit with the app) — the fallback refinement would then be the OPTIONAL H-CATALOG follow-up (retain a real process handle or resolve the real app pid at launch). The portable test pins the contract either way: wait on the tracked window's owner pid.

**House-rule checks.** Conventional Commits (`test`/`fix`/`docs`); no secrets, no window titles/PII in any new surface (test pids/hwnds are synthetic constants; result shapes unchanged); no new dependencies; an unobserved exit is NEVER ok (missing/failed waiter -> `close_refused`, conservative — `MissingWaiterNeverReportsOk` unchanged); `docs/STATUS.md` updated in the same change (this record). Branch pushed to `origin/agent/H-APPS/FIX-CLOSEAPP-PACKAGED-PID`; NOT merged — a separate INTEGRATION child reviews/FF-merges per house rule.

## FIX-UWP-INITIAL-COMPOSITE-GRAB INTEGRATION merge record — FF-merged @ 7eb6fc6b16c5b019b60cb9c05fa0e6cef8267cd1 (base 12899f67e86fa706a88ba8669aecefdffcc83436; 3 commits: RED test 86c5ebfeb9da3fde9cf0f78fb220c45f50d9d4a9, fix 699d790268e9937bb7bdeaf82b8a8150daf71f46, STATUS record 7eb6fc6); independent review CONFIRMED (fix shape APPROVED: the decision seam `core/initial_composite_grab.hpp` is PURE/portable/fake-clock-testable — injected monotonic times only, no platform calls, no internal clock — with the decision order verified in code: (1) one-shot latch fired -> kNone, (2) `frames_arrived >= 1` -> kNone, (3) `now < start + 1.5s grace` -> kNone, (4) else latch grabbed=true -> kGrabNow; the CLASSIC-STREAMING REGRESSION GUARD is present in the seam AND re-checked adapter-side three times — `initialGrabTick` zero-work early-out, `runInitialGrab` phase-1 re-validation under `impl_->mu`, and phase-3 re-check after the grab — so a window already delivering WGC frames is NEVER grabbed); one-shot per surface generation (`grab_state` lives on the Surface, driven solely by the cadence thread, same single-threaded-by-design discipline as the watchdog state; a stage-2 session refresh builds a NEW surface with a fresh latch, bounded by the manager's `max_recreate_attempts`); the `PrintWindow(hwnd, hdc, PW_RENDERFULLCONTENT)` grab EXECUTES on the dedicated escalation worker (stage 0, same bounded escalation queue) and the PrintWindow call itself runs on a DETACHED thread with a bounded 5 s wait (wedge-class discipline — a hung DWM cannot wedge the shared worker) and on timeout is abandoned with a BOUNDED GDI leak mirroring `leakSurface` (one DIB/DC per hang, one grab per surface generation; heap-shared `InitialGrabPixels` prevents a UAF of the caller's stack); the grabbed top-down BGRA frame feeds the EXISTING capture->encode->stream path as the first frame via `IFrameConsumer::onCapturedFrame` with seq reserved under `impl_->mu` on the SAME `s.seq.fetch_add` counter as the WGC frame handler (monotonic across grab+WGC — cross-checked against the WGC handler), emitted OUTSIDE `impl_->mu` (lock-order rule), alpha forced opaque (the 32bpp DIB alpha is undefined), geometry = request geometry consistent with the WGC delivery crop; the zero-frame watchdog's give-up semantics are UNCHANGED (`watchdogTick`/give-up untouched — the diff adds only the stage-0 dispatch branch + the `initialGrabTick` call after `watchdogTick`; the grab complements, never replaces, the watchdog); NO protocol change; queue-full drop is degraded-but-bounded and logged (the latch guarantees <= 1 enqueue attempt per surface generation — no spin)), scope exactly 7 files (NEW `core/initial_composite_grab.hpp` + NEW `tests/initial_composite_grab_test.cpp` + `win32/capture/WgcCaptureSource.{cpp,hpp}` + root `CMakeLists.txt` gdi32 link + `tests/CMakeLists.txt` test registration + `docs/STATUS.md`; `git diff --name-only` over `protocol/` + `remote-windows-client/` EMPTY — client byte-unchanged; no harness/scratch leakage; no secrets/PII/window titles — logs carry the registry UUID window_id only, app names in docs are test targets, never window titles), protocol byte-identical sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified at review AND at the merged head, **gdi32 adjudication APPROVED** — `gdi32.lib` is a Windows OS import library shipped with the Windows SDK (same class as the already-linked `user32`/`dwmapi`/`d3d11`/`dxguid`/`windowsapp`), NOT a new external/third-party dependency, so `remote-windows-host/AGENTS.md` rule 8 ("no new external dependencies without a DEPENDENCIES.md entry") does NOT require a DEPENDENCIES.md entry, RED independently re-confirmed at the branch head (clean tree; the seam checked out from the RED commit `86c5ebf` — the seam-then-flip always-`kNone` stub; the branch test file is byte-identical between `86c5ebf` and `7eb6fc6` — empty diff verified; rebuilt; **498/501 — EXACTLY the 3 discriminator tests FAILED**, verbatim: `initial_composite_grab_test.cpp:84` decide kNone vs expected kGrabNow + `:85` st.grabbed Actual false Expected true (`GrabFiresExactlyAtTheGraceDeadline`); `:122` decide kNone vs kGrabNow (`GrabIsOneShotAndNeverReFires`); `:147` grabs 0 vs 1 + `:148` st.grabbed Actual false Expected true (`NoSpinUnderAnInstantlyReturningSeam`); the 2 pin/guard tests — `ArrivedFramesNeverGrab` + `DefaultConfigPinsTheJustifiedGrace` — pass under the stub by construction, as claimed; seam restored from `7eb6fc6` -> 501/501; NOTE: the FIX child's quoted RED block above truncates test 1 to the `:85` latch assertion — the full RED also shows the `:83-84` EXPECT_EQ failure; same result, same 3 tests, no discrepancy), host portable Mac suite **501/501 at the branch head AND 501/501 at the merged head** (496 baseline + 5 new `initial_composite_grab_test`), Win32/PC targets NOT RUN on macOS (house rule) — the PC MSVC compile gate for the `WgcCaptureSource` PrintWindow/gdi32 actor and the PC runner are BATCHED with the deploy (required batched step, NOT run here; the PC was deliberately not touched in this integration), the batched live-gate signature is recorded below; doc correction in this commit: the FIX child record's heading status updated from "UNMERGED — pending INTEGRATION review" to MERGED (FF)

**Batched PC compile gate + live-gate signature (PENDING — the PC runner was NOT touched in this integration; per the batching rule the runner verification is explicitly NOT RUN pending the batch):** the batched PC cycle must (1) run the MSVC compile gate for the `WgcCaptureSource` PrintWindow/gdi32 actor (the Win32 app targets do not compile on macOS — house rule); (2) re-verify deploy integrity FIRST (checkout HEAD + exe sha256 + clean tree) before adjudicating any gate; (3) gate signature: fresh Calculator launch -> host log `[wgc] initial_grab window_id=<uuid> result=ok size=... seq=...` + host `media_stats packets_sent >= 1` for the Calculator window + harness `frame_ticks`/`keyframe_counts >= 1` for that window -> client shows a correct STATIC Calculator image (vs the current `FIRST_FRAME_TIMEOUT 90s decoded=0`); interaction frames increase after input (Part 0c). CLIENT `decoded >= 1` is DEFERRED to a client with a working VT decoder — the Mac harness's hardware VT decoder hard-crashes on the first real H264 frame (AppleAVD/`vtDecompressionDuctCreate` — separate Mac-environmental follow-up), so HOST-side `packets_sent`/`frame_ticks` are the primary live proof. Regression guard in the same gate: a classic Win32 target (Notepad/charmap) must keep streaming exactly as before (never grabbed — `arrived>=1` disarm).

**Cross-reference (complementary, STILL PENDING — not implemented here, not part of this merge):** the SEPARATE close_app packaged fix — resolve the real app pid from the announced window via `GetWindowThreadProcessId` instead of `OpenProcess(activation_pid=broker)` — remains the open structural gap for the packaged-class exit-wait blind spot (LIVE-GATE-BATCH-2026-12-13 close_app FAIL: close_refused @321ms; the packaged launch path retains no process handle and the broker exits instantly). It is a DIFFERENT defect (process-exit resolution) from this capture-level fix (first-frame delivery) and stays routed as its own task. **UPDATE (2026-12-13): IMPLEMENTED — see the FIX-CLOSEAPP-PACKAGED-PID record above** (branch `agent/H-APPS/FIX-CLOSEAPP-PACKAGED-PID`, pending INTEGRATION review).

## FIX-UWP-INITIAL-COMPOSITE-GRAB — a background-launched UWP window whose WGC delivers arrived=0 still emits a correct STATIC first frame (one-shot `PrintWindow(PW_RENDERFULLCONTENT)` initial-composite grab) + interaction-driven updates via the existing WGC path — FIX child, branch `agent/H-MEDIA/FIX-UWP-INITIAL-COMPOSITE-GRAB` (base `12899f67e86fa706a88ba8669aecefdffcc83436`, RED `86c5ebfeb9da3fde9cf0f78fb220c45f50d9d4a9`, fix `699d790268e9937bb7bdeaf82b8a8150daf71f46`, branch PUSHED + MERGED (FF) @ 7eb6fc6b16c5b019b60cb9c05fa0e6cef8267cd1 — see the INTEGRATION merge record above, 2026-12-13)

**Defect (live evidence, 2026-12-13, stock Win11 25H2 build 26200, image `0805bf5`, production host PID 12128):** a background-launched UWP/XAML window (Calculator via `ActivateApplication` AO_NONE) delivered ZERO WGC frames for the whole session — `arrived=0 emitted=0 frame_req=5030`, all drop-counters 0, final census `cloaked=false visible=true` — so the client hit `FIRST_FRAME_TIMEOUT 90s decoded=0` (the user-visible symptom of the UWP zero-frame family). A media stream WAS registered (`capture.share_ok` + `media_stats streams=1`) — NOT a registration gap, NOT client-side. CONTROLS: classic Win32 targets (Notepad/charmap) in the same build stream continuously (`arrived=42240 emitted=42240`; prior DIAG battery non-UWP controls `arrived=55539`/`12965`) — WGC infra, frame pool, encoder all work; the failure is UWP/XAML-specific. The encoder is NOT the bottleneck (see the refutation record below).

**Root cause (PROVEN 2026-12-13 session-1 probe battery; supersedes the WATCHDOG record's medium-confidence DIAG verdict):** a background-launched UWP app is SUSPENDED by the UWP lifecycle (0% CPU) and composites EXACTLY ONCE (the launch composite). XAML/DirectComposition does NOT repaint on host-cadence invalidation (`RedrawWindow RDW_INVALIDATE` is a no-op: 263-444 ticks → 0-1 frames); WGC delivers frames ONLY on real content change (input). The app wakes only to process input, then re-suspends. The gap is CAPTURE-level WGC zero-delivery, and delivery is STATE-DEPENDENT — NOT a simple "session created after the one-time composite" timing issue: a fresh WGC session created LATE is primed with the current composition when the window is cloaked (`arrived=1 at_ms=23`) or during a cloak 1→0 transition (`arrived=1 at_ms=18`), but delivers 0 when foreground+uncloaked-steady (`arrived=0 cadence_ticks=168`), and the production host's session (background, `cloaked=false` after the un-cloak worker) delivered arrived=0 across two session generations. The `DWMWA_CLOAKED` state flaps spontaneously, so cloak state cannot gate a deterministic fix. Production's WGC session therefore never reliably gets the initial composite → the client's first-frame timeout fires with nothing emitted → a deterministic one-shot composition grab is REQUIRED.

**Part 0 findings (2026-12-13, session-1 probe `rwh_grab.exe`, suspended+cloaked CoreWindow `0x1A0216`, Calculator pid 7240):**
- (a) TIMING: the simple "session created after the composite" hypothesis is REFUTED in simple form — a late fresh WGC session IS primed when cloaked or during a cloak transition (`arrived=1`), but delivers 0 when foreground+uncloaked-steady and in production (background+uncloaked). Delivery is state-dependent + the cloak state flaps → WGC cannot be relied on to catch the initial composite → a one-shot grab is required.
- (b) GRAB METHOD: `PrintWindow(hwnd, hdc, PW_RENDERFULLCONTENT)` on the suspended, cloaked CoreWindow captures a legible Calculator UI (vision-verified; `nonblack=313483 distinct=19 size=1024x800`). `PrintWindow` flags=0 → blank; screen `BitBlt` → wrong content (desktop + probe console); `GetWindowDC` → fails. The ApplicationFrameHost shell window captures only the app placeholder → the CoreWindow is the capture target (production agrees: announce size 1024x800 = the CoreWindow window-rect; the AFH window is 1039x808).
- (c) INTERACTION: interaction frames DO flow through WGC when input actually reaches the window (fg + injected input → `frames_arrived` 1→3). Production's injected inputs not raising arrived = the input never landed (the window was not foreground), NOT a WGC miss. So the post-grab UX is "static image + interaction-driven updates" via the EXISTING WGC path — no redundant re-grab machinery added.
- Geometry (decisive for grab consistency): the display is at 150% scale; the CoreWindow logical 1024x800 = physical 1536x1200; the production host is DPI-unaware (announces virtualized 1024x800). The pwfull grab content origin (26,13) EXACTLY matches the WGC frame content origin (26,13), and both are cropped (not scaled) to their region → `PrintWindow(PW_RENDERFULLCONTENT)` renders physical content 1:1 top-left-anchored, cropped to the DIB = the SAME crop the WGC delivery path produces. Grabbing at the request geometry is therefore geometrically consistent with the streamed frames.

**Fix shape (H-MEDIA win32/capture; portable decision + thin win32 actor — house pattern cf. `core/zero_frame_watchdog.hpp`):**
- NEW portable decision component `core/initial_composite_grab.hpp`: raw facts in (injected monotonic clock, surface-start stamp, WGC `frames_arrived`), typed action out — `kNone` / `kGrabNow`. Decision order: (1) one-shot latch already fired → `kNone`; (2) `frames_arrived >= 1` → `kNone` (a window already delivering WGC frames is NEVER grabbed — the classic-streaming regression guard); (3) `now < start + grace` (1.5 s) → `kNone` (a healthy-but-slow window disarms the grab — `arrived>=1` before the deadline; justified by the probe-verified 18-26 ms first frames + the 55539/12965 non-UWP controls); (4) else latch `grabbed=true` → `kGrabNow`. Fake-clock testable on any host.
- `WgcCaptureSource` (win32/capture): the cadence thread DECIDES (`initialGrabTick` — same host + same zero-work discipline as `watchdogTick`; zero-work when `arrived>=1` or already grabbed — a few atomic loads) and hands off via the SAME bounded escalation queue (stage 0). The dedicated escalation worker EXECUTES (`runInitialGrab` — the PrintWindow call runs on a DETACHED thread with a bounded 5 s wait; a hung DWM must not wedge the shared worker, the wedge-class discipline; on timeout the grab is abandoned with a bounded GDI leak, mirrors `leakSurface` — one grab per surface generation, so the leak bound is one DIB/DC per hang) and feeds the grabbed frame into the EXISTING capture→encode→stream path as the first frame via `IFrameConsumer::onCapturedFrame`.
- The grab is one-shot per surface generation (the decision latches; a stage-2 session refresh builds a NEW surface with a fresh latch) and fires ONLY while `arrived==0`. Classic continuous streaming (Notepad/charmap) is NEVER grabbed. NO protocol change (the grabbed frame flows through the existing keyframe path; `protocol/` byte-identical, proto sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` verified before and after). The zero-frame watchdog's give-up semantics are UNCHANGED (the grab complements the watchdog; it does not replace it).
- The frame is built with the SAME layout the WGC frame handler produces: `CapturedFrame{window_id, seq (reserved under `impl_->mu`, monotonic across grab+WGC), timestamp_us, width/height = request geometry, format=Bgra8, pixels (top-down BGRA, tight w*h*4)}`, emitted OUTSIDE `impl_->mu` (the manager may call back into the adapter — the lock-order rule; the consumer pointer is valid for the call: AppController's explicit teardown stops the escalation worker BEFORE the capture manager is destroyed — the `runStage2Refresh` contract). Alpha forced opaque (the 32bpp DIB's alpha is undefined; the WGC B8G8R8A8 path delivers opaque content).
- `gdi32` added to `rwh_win32_capture`'s PUBLIC link libs (a core Windows import lib for the PrintWindow grab — CreateDIBSection/CreateCompatibleDC/SelectObject/DeleteDC/DeleteObject; same class as the already-linked `user32`/`dwmapi`/`d3d11`; `user32` for PrintWindow/GetDC/ReleaseDC is already linked transitively via the `rwh-host` executable link line). No new external dependencies.
- Logs: bounded/structured only — `[wgc] initial_grab window_id=<uuid> result=<ok|aborted|timeout|failed|dropped> ...` (registry UUID, counts, sizes, timestamps; NEVER window titles, NEVER pixels).

**PROVEN UWP limitation (recorded so client/UX expectations are set):** UWP/packaged windows deliver a correct STATIC image at share time (this fix) + interaction-driven updates while the user interacts (Part 0c: WGC delivers frames on real content change) — NOT continuous Notepad-like streaming. The app suspends when idle (0% CPU); this is INHERENT to the UWP lifecycle model and cannot be fixed host-side. Sustained UWP streaming is inherently impossible; the best achievable UX is "static image + interaction-driven updates," which this fix delivers.

**PART-0 REFUTATION CONTEXT (recorded so the encoder sparse-stream-flush task is NEVER re-issued):** the encoder low-latency / sparse-stream-flush fix (`2dd29f3cb9a33a7d4b04030671a54ad6f2570857`, `MF_LOW_LATENCY=TRUE` on every candidate, `h264_encoder_mf.cpp:1177`) is ALREADY merged, deployed (ancestor of image `0805bf5`), and WORKS — any frame that arrives is emitted immediately (window `27c902f9 arrived=1 emitted=1`; Notepad/charmap continuous; `low_latency hr=00000000` live). The UWP zero-frame defect is CAPTURE-level `arrived=0` (WGC never delivers the initial composite — a state-dependent delivery gap), NOT encoder lookahead buffering. The prior FIX-UWP-SPARSE-STREAM-FLUSH child's Part 0 refuted its own premise (the encoder fix was already deployed) — do NOT re-issue that task; the encoder is correct.

**Cross-reference (complementary, NOT implemented here):** the SEPARATE close_app packaged fix — resolve the real app pid from the announced window via `GetWindowThreadProcessId` instead of `OpenProcess(activation_pid=broker)` — is a complementary fix for the packaged-class exit-wait blind spot (the LIVE-GATE-BATCH-2026-12-13 close_app FAIL). It is out of scope for this capture-level fix and is NOT implemented here.

**TDD evidence (RED — the decision body stubbed to the pre-fix always-`kNone` behavior = seam-then-flip; suite committed against the stub, fix commit restores the body):**
```
[  FAILED  ] InitialCompositeGrab.GrabFiresExactlyAtTheGraceDeadline
initial_composite_grab_test.cpp:85: Failure
Value of: st.grabbed
  Actual: false
Expected: true
the one-shot latch must set when the grab fires
[  FAILED  ] InitialCompositeGrab.GrabIsOneShotAndNeverReFires
initial_composite_grab_test.cpp:122: Failure
Expected equality of these values:
  decideInitialCompositeGrab(st, f, cfg)
    Which is: 4-byte object <00-00 00-00>
  InitialGrabAction::kGrabNow
    Which is: 4-byte object <01-00 00-00>
[  FAILED  ] InitialCompositeGrab.NoSpinUnderAnInstantlyReturningSeam
initial_composite_grab_test.cpp:147: Failure
Expected equality of these values:
  grabs
    Which is: 0
  1
initial_composite_grab_test.cpp:148: Failure
Value of: st.grabbed
  Actual: false
Expected: true
```
(The 2 pin/guard tests — `ArrivedFramesNeverGrab` (a window already delivering WGC frames is NEVER grabbed = the classic-streaming regression guard) + `DefaultConfigPinsTheJustifiedGrace` — pass under the stub by construction: the pre-fix behavior is "do nothing.") Fix restored → `initial_composite_grab_test` GREEN 5/5.

**Suites (Mac, 2026-12-13):** `cmake --build remote-windows-host/build -j` clean; `ctest --test-dir remote-windows-host/build --output-on-failure`: **501/501 passed, 0 failed** at the branch head (496 baseline + 5 new `initial_composite_grab_test`). RED state: 498/501 (the 3 decision tests failed). Protocol sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified before and after (byte-identical). **PC/Win32 runner verification: NOT RUN** — the Win32 app targets do not compile on macOS (house rule; the Windows runner is the compile gate for the adapter) and the PC runner was deliberately NOT touched (the live host PID 12128 must not be disturbed); pending the BATCHED PC deploy + live-gate cycle.

**Pending live-gate signature (batched; harness decode caveat):** fresh Calculator launch → the host EMITS >=1 packet at share time via the one-shot grab (host `media_stats packets_sent` / `[wgc] initial_grab ... result=ok` log line shows a first frame emitted for the Calculator window; harness `frame_ticks`/`keyframe_counts` >=1 for the Calculator window) → the client shows a correct STATIC Calculator image (vs current `FIRST_FRAME_TIMEOUT 90s decoded=0`). CAVEAT: the Mac harness's hardware VT decoder hard-crashes on the first real H264 frame (AppleAVD/`vtDecompressionDuctCreate` — separate Mac-environmental follow-up), so the batched gate verifies via HOST-side `packets_sent`/`frame_ticks` (encoder/capture layer) as the primary live proof, with client `decoded>=1` deferred to a client with a working decoder. Since interaction frames flow (Part 0c), the signature also includes frames increasing after input. Marked PENDING — the PC runner was not touched in this task.

## LIVE-GATE-BATCH-2026-12-13 — batched PC deploy of the `0805bf5` image + live gate of the two merged fixes (close_app DECISION + P2 media-counter) + regressions + autostart: DEPLOY PASS · close_app FAIL (packaged-class exit-wait BLIND — structural launch-path gap, NOT a code regression of the decision fix) · P2 DPI flip-flop PASS (cipher-layer; decode bypassed — Mac VT env crash) · regression PASS · autostart PASS (2026-12-13)

**Scope:** deployed the image rebuilt from main `0805bf572e4f46ca8d9ca7c193828ab063f6213d` (contains FIX-CLOSEAPP-DECISION-WAIT `2b30a25a1b800fc2d41b2960125e54dc300954a0` host-side + FIX-MEDIA-COUNTER-DESYNC `0fe6f53ae87b44c73bba1bd4e88006349c47b154` client-side) to DESKTOP-PC (192.168.100.139) and ran the live gate battery. Protocol byte-identical: sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified (content hash, not a git object). The PC suite was deliberately NOT re-run (MediaE2E #554 is a deterministic latent PRE-RANGE failure — see known issues; the decision fix is unit-tested on Mac 496/496; the live gate below is the host sanity check). Harness: RWHE2EHarness (scratch build; `RemoteWindowsCore` diff vs production EMPTY) run with `--no-decode` (decode bypassed — Mac VT hardware-decoder crash, see Gate 2 deviation), battery duration 224.1s.

**A. DEPLOY — PASS.** PC checkout `C:\rwh\pc-coherence` was at `364b0e50a68023a9e1d1202a944ab63f8350317b` (clean/build-only); `git fetch origin` → `origin/main` = `0805bf5...` → `git reset --hard origin/main` → HEAD_AFTER = `0805bf5...`, clean. Rebuilt on the PC via the established detached one-shot-schtasks pattern (`C:\rwh\diag\build-run.bat`): build.log shows the compile gate for the decision fix PASSED — `[2/80] Building CXX object CMakeFiles\rwh_core.dir\core\app_close_service.cpp.obj` ... `[18/80] Linking CXX executable rwh-host.exe` ... `RWH status=build_ok`, `EXITCODE=0`, `DONE_MARKER Sun 12/13/2026 17:41:28.41` (app_close_service is portable; builds clean). Fresh exe: sha256 `F901943AAE18997FB02DF37A3D94706829F600AF20D019C0CE458404F811BC15`, 3,491,840 bytes — DIFFERS from the old `8D320E78...` as required (content hash verified by Get-FileHash on the PC against the running exe). Old host PID 6852 stopped (graceful taskkill refused — tray app — then /F, pre-authorized, our process); old logs preserved (`host-stdout-gate3-prev.log`, `host-stderr-gate3-prev.log`, `build-364b0e5-prev.log`), fresh 364b0e5 exe preserved at `C:\rwh\diag\rwh-host-364b0e5.exe`. **Deploy incident (resolved):** the first schtasks launch double-fired — PID 11352 (14:42:09Z, `host.pairing_code_pipe` OK) + PID 9544 (14:42:11Z, `host.pairing_code_pipe_failed error="CreateNamedPipeW failed (Win32 error 231)"` — pipe held by 11352); both killed, launch marker deleted, clean SINGLE launch via the instrumented `C:\rwh\rwh_launch_host.bat` + one-shot Interactive schtasks (task deleted after). Gate host **PID 12128, session 1 (Console)**, launch marker `PID=12128 SESSION=1 TS=2026-12-13T17:43:31.3398848+03:00`; listeners TCP 47987+47988 (both owned by 12128); running-exe Get-FileHash == `F901943A...` (re-verified post-cleanup). New startup block, verbatim:
> `2026-12-13T14:43:31Z INFO event="catalog.ready" entries="105" revision="105" duration_ms="270"` · `event="host.pairing_epoch" host="DESKTOP-PC"` · `event="host.start" addr="0.0.0.0" port="47987"` · `event="host.pairing_code_pipe"` · `event="host.media_start" port="47988"` · `event="host.lan_posture" banner="LAN posture: ..."` · `event="tray.icon"`

scanner_liveness healthy throughout (scan_seq 1556→2423 advancing, `dropped="0"` at every 30s tick). **PAIR:** fresh single-use code via `--get-pairing-code` on the RUNNING host (REDACTED; secret file deleted post-run); harness `PAIRING_SUBMIT accepted=1` t=182ms, `PAIRED expected_host_name= host_name=DESKTOP-PC` t=382ms, `CATALOG entries=105 revision=105`.

**B. Gate 1 — FIX-CLOSEAPP-DECISION-WAIT: FAIL — the live signature was NOT achieved, BUT this is NOT a code regression of the decision fix; it is a structural gap in the packaged launch path that makes the fix's bounded exit-wait BLIND for the packaged class.** close_app on packaged Calculator returned `close_refused` at **321ms** after CLOSE_APP_SEND — the ~345ms refusal signature the task flagged as a regression marker reappeared (verbatim):
> `EV t_ms=196131 type=CLOSE_APP_SEND app_id=app-887e15b0dbc5d2a6 session_id=none` · `EV t_ms=196132 type=CLOSE_APP_SENT ok=1` · `EV t_ms=196452 type=CLOSE_APP_RESULT app_id=app-887e15b0dbc5d2a6 error_code=close_refused ok=0 safe_message=The application did not close within the expected time` · `EV t_ms=199099 type=WINDOW_REMOVE reason=unavailable window_id=9cf6f555-ab2c-4e54-8bb1-2f4839681cef`

Host side: `2026-12-13T15:29:15Z INFO event="session.close_app" peer="192.168.100.156:57274" kind="close_app" state="paired" app_id="app-887e15b0dbc5d2a6" state="failed" result="close_refused"`; launch session `e0c78f7d-4b04-4be0-b82a-f0a4de16b4f8` activation_pid=6232 (15:26:01Z). (`CLOSE_APP_SEND session_id=none`: the harness passed no session id — no app_status event arrived; the host resolved by app_id per PROTOCOL §11 where the session id is optional, so this did NOT affect the outcome.)

**Provenance chain (5 links, ALL verified — the fixed binary IS running):** (1) Mac: `2b30a25` is an ancestor of HEAD `0805bf5` (merge-base YES); (2) PC checkout HEAD = `0805bf5...` after the reset; (3) the source marker `// FIX-CLOSEAPP-DECISION-WAIT (2026-12-13): a Refused window` is present in the PC checkout's `core\app_close_service.cpp`; (4) build.log recompiled `app_close_service.cpp.obj` and linked `rwh-host.exe` (`status=build_ok`, `EXITCODE=0`); (5) the running PID 12128 exe path = `C:\rwh\build\rwh-host.exe`, hash `F901943A...` == the fresh build (≠ old `8D320E78...`).

**Root cause (code-traced at `0805bf5`):** in the fixed `AppCloseService::close`, `close_refused` can ONLY be produced AFTER the bounded exit-wait loop (`app_close_service.cpp:240-242`); the pre-fix Refused early-return shape is GONE. The 321ms ≈ the 300ms decision slice (`close_wait_ms(300)`) + a ~21ms exit-wait footprint — proving the fall-through DID execute but `Win32ProcessWaiter::waitExit` returned `StillRunning` INSTANTLY on every slice (~1ms × 20 slices ≈ 21ms, vs the 4000ms budget). Per `Win32ProcessWaiter.cpp`, that happens ONLY when no waitable handle exists (`if (!h) return StillRunning;`). The packaged launch path (`Win32Launcher.cpp` `launchPackaged`, `IApplicationActivationManager::ActivateApplication`) retains NO process handle — source comment at `:267`: *"No process handle: ActivateApplication does not hand one out."* — and the pid fallback `OpenProcess(activation_pid=6232)` failed instantly (the packaged broker pid was either already reaped by close time or access-restricted; indeterminate from the available evidence). The app DID close ~3s later — `WINDOW_REMOVE reason=unavailable` at +2968ms, host `capture.unshare_queued ... remove_reason="unavailable"` 15:29:17Z + `capture.window_released` 15:29:20Z — exactly the UWP-class late close the decision fix was supposed to convert to `ok=true`, but the exit-wait had nothing to wait on. **Conclusion:** the decision fix's code is present, correct, and executing (the fall-through is proven by the ~21ms blind-loop footprint; the Mac `app_close_service_test` suite covers the fall-through logic incl. the refused-but-process-exits case). What FAILS is the fix's LIVE premise for the packaged class: the launch path must retain a waitable process handle (or resolve the real window-owner pid via lineage) for the exit-wait to observe the exit. Note: this run's Notepad DID get `window.lineage_attributed ... owner_pid="5692" depth="1"`, but Calculator's main window never produced a lineage_attributed line (only `capture.gate_rejected ... owner_pid="6232"` on a hidden window) — so the owner-pid path would not have saved it either without a launch-path change. **This is a structural gap in the packaged launch path (H-LAUNCH/H-APPS territory), NOT a regression of the merged decision fix. FOLLOW-UP REQUIRED:** packaged launch should retain a process handle or resolve the window-owner pid so the exit-wait is not blind; until then `ok=true` is unreachable live for the packaged UWP class. **Relaunch on the SAME host PID (no restart) verified:** `LAUNCH_RESULT app_id=app-887e15b0dbc5d2a6 session_id=d1f57acb-bdb8-4c41-af9c-13d89db14dac state=started` t=221823 + host `launch.session ... activation_pid="13988"` 15:29:42Z + a new window announce (`800f83b8-...` 132x37 hidden — the UWP hidden startup window; the relaunched Calculator's main window did not fully appear within the harness observation window, consistent with the UWP zero-frame/slow-start family). `RELAUNCH_OK` was emitted but its window_id attribution (`e214a0f6` = Notepad) is a harness artifact (`waitNewAnnounce` takes the `.last` announce); the relaunch itself on the same host PID is verified.

**C. Gate 2 — FIX-MEDIA-COUNTER-DESYNC (P2): PASS (cipher-layer) — the DPI flip-flop no longer kills the media channel; the pre-fix `authenticationFailed` channel-death signature is fully refuted at the layer where the fix operates.** With a decode-bypass deviation (below). The harness Phase 6.5 scenario (added by the P2-fix child, scratch-tree only) targeted the window with the MOST frame ticks — Notepad `e214a0f6-bd32-4bd1-9744-935ea04e952e` (1878 ticks at flip time) — NOT the 0-1-frame UWP Calculator, per the gate plan's validation note. DPI flip-flop 150→100→150 via re-announce, 2s pump per flip + 8s settle with keystrokes (verbatim):
> `EV t_ms=183865 type=DPI_FLIP_FLOP_TARGET source=most_frame_ticks ticks=1878 window_id=e214a0f6-bd32-4bd1-9744-935ea04e952e` · `EV t_ms=183865 type=DPI_FLIP_FLOP_START decoded=0 dpi=150 ticks=1878 window_id=e214a0f6-...` · four same-connection surface re-announces `ANNOUNCE ... dpi=100` (t=183865) / `dpi=150` (t=185915) / `dpi=100` (t=191582) / `dpi=150` (t=193764) on window `e214a0f6-...` · `EV t_ms=196131 type=DPI_FLIP_FLOP channel=open close_reason=none decode_mode=bypassed decoded_after=0 decoded_before=0 dpi_seq=150->100->150 keys_sent=4 pass=*** ticks_after=2145 ticks_before=1878 window_id=e214a0f6-...`

Report: `dpi_flip_flop.pass=*** `channel=open`, `close_reason=none`, `ticks_before=1878 → ticks_after=2145` (+267 decrypted frames ACROSS the flip sequence); final `frame_ticks`: Notepad 3008, charmap 2939; `keyframe_counts`: 102/50 (the host's periodic IDR re-establishment working as designed). **ZERO `authenticationFailed` / `CHANNEL_CLOSED` for the ENTIRE run** (harness log + host log tail scan; the only `CHANNEL_CLOSED` is the harness's own orderly shutdown `reason=clean` at t=224072). The pre-fix signature (`CHANNEL_CLOSED reason=authenticationFailed(<streamId>)` 3-24ms after the flip — observed live 4x pre-fix: 42722/60779/42632/62227) did NOT reappear. **Mechanism note (why the cipher layer is the valid observation point here):** `frameTicks` increments in `channel.onFrame` ONLY after successful AES-GCM decryption and BEFORE the VT dispatch; the flip changes the surface key → `MediaStreamState.register` re-runs — which is EXACTLY the counter-preserving upsert the P2 fix changed (merge record `0805bf5`: "MediaStreamState.register returns the existing StreamEntry UNCHANGED on a same-connection re-announce — packetCounter + cipher + frame tracking preserved"). Ticks increasing across the flip = the GCM counter survived 4 surface-change re-announces = the channel-death mechanism is dead. **Deviation (decode bypass):** the Mac hardware VT decoder HARD-CRASHES the harness on the first real H264 frame (prior battery's run: harness PID 26703 self-terminated inside `vtDecompressionDuctCreate ... codec avc1 (HW)` / AppleAVD session creation; no .ips/jetsam — a Mac-environmental issue, unrelated to the P2 fix). This run used the scratch-harness-only `--no-decode` mode (`decode_mode=bypassed` recorded in the EV line + report); the `decoded_after>decoded_before` sub-criterion was therefore NOT exercised (decoded stayed 0). The production client sources are UNCHANGED (harness Core diff vs production EMPTY; only scratch-tree harness edits). The decoded-frame sub-criterion should be re-exercised on a client whose VT decoder works (or after the Mac VT issue is resolved) — recorded as a FOLLOW-UP, not a gate failure: the channel-death signature the fix targets is fully refuted at the layer where it occurs.

**D. REGRESSION — PASS (with observations).**
- **Frames flow (host side):** `media.media_stats` verbatim: `2026-12-13T15:29:40Z INFO event="media.media_stats" detail="frames_stored=85357 packets_sent=11855 packets_delta=152 obsolete_drops=0 drops_delta=0 keyframes_sent=350 delivered_fps=75.8 streams=2"` and `2026-12-13T15:29:42Z ... packets_sent=11935 ... delivered_fps=39.8 streams=2`; `capture.share_ok` ×3 in the run window (9cf6f555 Calculator 15:26:01Z, e214a0f6 Notepad 15:28:12Z, c4d98262 charmap 15:28:37Z); harness `first_frame_ms`: Notepad 133479, charmap 160931. (The `[wgc] stop arrived` lines live in the stderr capture, which is EMPTY for this launch — the instrumented bat's redirect files are 0 bytes for the final clean launch; the host's own file logger + media_stats + share_ok + harness ticks are the frame-flow evidence. The prior battery's `[wgc]` evidence remains in the preserved `-prev` logs.)
- **Crop spot-check: NOT OBSERVABLE this run** (decode bypassed → no client-side delivered dims; no per-frame dim/`crop` events in the host log run window). Announced dims recorded: Notepad 1280x665, charmap 490x425 (from the ANNOUNCE lines). The prior battery verified delivered == announced + even-height padding (1280x665→1280x666, 490x425→490x426) on the same host/app class, and the media/encoder path is UNCHANGED by this range (the P2 fix is client-only) — recorded as a deviation, not a failure.
- **No spontaneous window_remove:** the harness `removes` = exactly ONE entry — `{reason: unavailable, window_id: 9cf6f555...}` — the intentional close_app Calculator. Notepad, charmap, and the hidden windows survived the whole run. (The `capture.unshare_queued remove_reason="closed"` events at 15:35:06-15:35:37Z are POST-run, for unrelated system windows after the harness ended — not observed-window removals.)
- **Encoder counters clean:** ZERO `encoder_recycled` / `encoder_wedged_leaked` / `encoder_recycle_exhausted` in the run window (15:26-15:32); the only matches in the log tail are 2026-12-12 (pre-range, the prior battery's epoch — already recorded there). `capture.autostart_failed`/`capture.encoder_start_failed` ×5 each in the run window — ALL on hidden/zero-geometry windows (4f88ebfe 0x0, bec233e5 zero_geometry, 5d5f257d zero_geometry, 93cf2dca 7x7 dialog `negotiate_failed=C00D36B4/C00D3702`, 447381ea pre-run 14:46) — benign: hidden/0-size windows cannot produce frames; same class as the UWP zero-frame family, not a regression.
- **scanner_liveness healthy:** scan_seq advancing 1556→2423 across the run, `dropped="0"` at every 30s tick (15:20:11Z→15:34:45Z); the post-run plateau at 2423 (15:34:45Z→15:43:47Z) with no active shares is idle behavior consistent with the pre-run plateau (15:20-15:21 at 1556).
- **No `join_timeout`:** zero hits in the harness output + host log run window.
- **Input path alive:** host `session.input ... route="injected"` ×6 during the Calculator observation (15:27:53-15:28:06Z); harness `INPUT_SENT` ×5 (vk 49-53) + flip-flop settle keys (keys_sent=4).
- **dispatch_slow observation (not a gate criterion):** `capture.dispatch_slow` ×8 in the run window (2047-2202ms, 15:29:12-15:29:44Z — clustered around the close_app + relaunch burst). NOT the known ~20.5s first-launch scan stall (P3, pre-warm fix pending); these are ~2s event/scan dispatch delays during the close/relaunch activity. Recorded as an observation.

**UWP zero-frame — RECORDED as a known open defect baseline (NOT gated; pivot pending).** Packaged Calculator window `9cf6f555-ab2c-4e54-8bb1-2f4839681cef` (1024x800, dpi=150, primary): `FIRST_FRAME_TIMEOUT timeout_s=90` at t=92515; `decoded=0` across the full 90s wait + 40s observation + 5 input injections (`OBSERVE_END decoded_before_input=0 input_sent=5 window_removes_for_primary=0`); host side: `capture.share_ok` at 15:26:01Z (share started) but the Calculator contributed NO frames (media_stats `streams=2` = Notepad+charmap only). Same 0-frame state as the prior battery on 364b0e5 — UNCHANGED by this range, as expected (the pivot is pending). The relaunched Calculator (session `d1f57acb`, activation_pid=13988) announced only a hidden 132x37 startup window within the observation window — same UWP slow-start/zero-frame family.

**E. AUTOSTART — PASS (verified, UNCHANGED).** The standing `\WindowsHost` task exists and is intact: `TaskName: \WindowsHost`, `Status: Ready`, `Scheduled Task State: Enabled`, `Task To Run: C:\rwh\build\rwh-host.exe` (which NOW holds the fresh `F901943A...` image), `Run As User: Ninzalo`, `Logon Mode: Interactive only`, `Stop Task If Runs X Hours and X Mins: Disabled` (ExecutionTimeLimit=PT0S hardening intact), `Last Run Time: 12/13/2026 1:09:37 PM` (the prior battery's /Run verification), `Last Result: 1` (the task-launched instance PID 6852 from that verification was stopped during this deploy — the task DEFINITION is intact + Enabled + correct action path). NOT modified; no logoff/logon. Note: the current gate host (12128) was launched via the instrumented bat + one-shot schtasks (deleted), not via the WindowsHost task — the task's action path points at the same exe, which is what this gate verifies.

**F. CLEANUP — RESIDUE_CLEARED.** Harness-launched test apps stopped via taskkill /F on their SPECIFIC pids (CalculatorApp 13988, Notepad 5692, charmap 13852 — all launched by this run's harness; verified gone by tasklist recheck). Orphan scheduled task `rwh_census_run` deleted (a leftover from a prior diagnostic child; was Ready, scheduled 23:59). NO orphan `rwh_*` schtasks remain (only the standing `WindowsHost`). Preserved: `C:\rwh\rwh_launch_host.bat`, diag logs (`host-stdout-gate3-prev.log`, `host-stderr-gate3-prev.log`, `build-364b0e5-prev.log`, `build.log`, `launch-marker-gate3.txt`), preserved exes (`rwh-host-364b0e5.exe` 3,491,840 B, `rwh-host-877ce24-backup.exe` 3,405,312 B). Mac-side: the single-use pairing secret file deleted. The PC is LEFT with the NEW-image host running (PID 12128, session 1, listeners 47987+47988, hash `F901943A...` re-verified post-cleanup). NO power actions. RESIDUE_CLEARED.

**Known issues (carried into this record):**
1. **UWP zero-frame — KNOWN OPEN DEFECT, pivot pending.** Baseline above: 0 frames on packaged Calculator (share_ok but streams exclude it; client decoded=0 across 90s+40s). Unchanged by this range.
2. **MediaE2E #554 — deterministic latent PRE-RANGE failure.** Full PC suite deliberately NOT re-run this cycle (the decision fix is unit-tested on Mac 496/496; the live gate is the host sanity check). Do NOT misread a suite failure as a merged-range regression.
3. **`vtDecodeOutputIsBGRAMatchingThePresentationShader` 30s timeout flake** — pre-existing, noted by the P2 integrator, unrelated to this range.
4. **NEW (this gate): packaged-class close_app exit-wait BLIND.** `launchPackaged` retains no process handle (`Win32Launcher.cpp:267`), so the decision fix's bounded exit-wait cannot observe packaged-app exits → `close_refused` persists for the packaged UWP class DESPITE the fix being present and executing. FOLLOW-UP: packaged launch should retain a process handle or resolve the window-owner pid (lineage) for the exit-wait.
5. **NEW (this gate): Mac harness VT hardware-decoder crash** on the first real H264 frame (prior battery) — forced the `--no-decode` bypass for the P2 gate; the decoded-frame sub-criterion is deferred to a client with a working VT decoder.
6. **~20.5s first-launch `capture.dispatch_slow kind=scan` stall (P3, pre-warm fix pending)** — did NOT appear this run; the observed ~2s `dispatch_slow` ×8 were clustered around the close/relaunch burst (observation only).
7. **Exact bad_alloc statement unresolved (pre-range).**

Token sweep: all 40-hex tokens in this record are git-verified (`2b30a25a1b800fc2d41b2960125e54dc300954a0`, `0fe6f53ae87b44c73bba1bd4e88006349c47b154`, `364b0e50a68023a9e1d1202a944ab63f8350317b`, `a67092f7fb1e49d751b992b7fa2695689083a8de`, `8724ea555526464f6aacb7d8cf10a748e247cd7f`, `5976aaf96a1c4774d629942bb67b86789ab68d04`, `5d28a39ff04393af4dc03eb1c4e7d4ee9da9e572`, `3cd33c1ceeacbb2e4154858516f1076fcbb980a2`, `877ce24faa525b4a62655092158f45474d6e8792`, `d1a5b5fce9ca427763ffc442561642992e0e40a6`, `0805bf572e4f46ca8d9ca7c193828ab063f6213d`); the 64-hex tokens are CONTENT hashes (exe sha256 `F901943A...`/`8D320E78...`, protocol `48d844c6...`) verified separately by Get-FileHash/sha256sum, not git objects. No secrets/pairing codes/window titles in this record.

## FIX-CLOSEAPP-DECISION-WAIT — INTEGRATION MERGE RECORD: MERGED (FF) @ `2b30a25a1b800fc2d41b2960125e54dc300954a0` (2026-12-13)

**MERGED (FF) to main @ `2b30a25a1b800fc2d41b2960125e54dc300954a0`** (base `a67092f7fb1e49d751b992b7fa2695689083a8de`, unchanged on origin at fetch time — `git fetch` + `rev-parse` confirmed main had NOT moved) — independent INTEGRATION review + re-verification; branch head == merged head (fast-forward, no merge commit). The fix record (defect, live evidence, root cause, TDD evidence) is the section BELOW this record. Branch `agent/H-APPS/FIX-CLOSEAPP-DECISION-WAIT` pushed to origin and LEFT in place for the record; main pushed. Commits: `94bc9820e2e496cf4765280a3272054a1efde1f2` (test RED), `5cf4d14cee7124bece88ecebc88412fee26ba98b` (fix), `2b30a25a1b800fc2d41b2960125e54dc300954a0` (docs fix record).

**Scope CONFIRMED (full diff `a67092f...2b30a25`):** exactly 4 files — `core/app_close_service.hpp`, `core/app_close_service.cpp`, `tests/app_close_service_test.cpp`, `docs/STATUS.md`. Nothing in `protocol/`, `remote-windows-client/`, `win32/`, `app/`, or any other core owner. Protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified at the branch head (64-hex content hash, verified separately from the 40-hex commit sweep). No secrets/PII/window titles in any new surface (grep sweep clean; result shapes unchanged; the only app name cited is the stock packaged Calculator from the live gate record). All 9 distinct 40-hex tokens in the diff swept and `git rev-parse --verify <sha>^{commit}` OK.

**Design adjudications (all APPROVED):**
- **(a) Fall-through via the existing `IProcessWaiter::waitExit` seam — APPROVED.** The Refused decision now falls through to the pre-existing bounded exit-wait loop (the authoritative "did the app actually exit?" check, PROTOCOL §11: ok = the app exited); process exit subsumes window death, and `IWindowControl` exposes no window-alive probe seam besides `requestClose` itself (re-posting WM_CLOSE is a side effect — unsuitable for re-polling), so no cross-owner (H-WINDOWS/win32) change is needed. Code-verified at the branch head: the `Refused` early-return is gone; `Failed` still early-returns `close_failed` ABOVE the fall-through (terminal — nothing was ever sent to the app).
- **(b) `WindowActionService` REQUEST_CLOSE untouched — APPROVED.** `core/window_control.cpp:179` keeps its OWN `Config::close_wait_ms` (default 300, `window_control.hpp:149-154`) and its different contract: a Refused aux-window close reports FAILED immediately because there the registry's `window_remove` is the authoritative ASYNC close signal. The diff confirms `window_control.*` is not touched. `AppCloseService` is constructed in `app/AppController.cpp:1480` without an explicit Config — defaults propagate UNCHANGED (300/4000/200).
- **(c) No `close_wait_ms` raise — APPROVED.** Decision slice stays 300 ms (requestClose returns the moment the window dies, so prompt closes pay zero added latency — guarded by `FastCloseRemainsPromptNoAddedLatency`); raising it would stack decision (≤4 s) + exit (≤4 s) to a ~8 s worst case. Unified worst case for BOTH decision outcomes: 300 ms + 4000 ms ≤ ~4.3 s.
- **(d) Graceful-only v1 intact — APPROVED.** No force-terminate anywhere; an unobserved exit is NEVER ok (missing waiter → `close_refused`; `MissingWaiterNeverReportsOk` unchanged). Budget bounds never exceeded: the exit-wait loop is bounded by BOTH the wall-clock budget AND the call count (ceil(4000/200)=20 slices max, each ≤200 ms — an instantly-returning seam cannot spin); no unbounded waits or spins anywhere on the new path.
- **Existing-test semantics:** 2 of the 21 pre-existing `AppCloseService` tests legitimately updated for the new contract — `CloseRefusedWhenWindowDecisionRefused` (refusal now backed by the full bounded exit-wait: `EXPECT_FALSE(waits.empty())` replaces `EXPECT_TRUE(waits.empty())`; refusal outcome itself unchanged) and `SafeMessagesAreUserSafeProse` (its close_refused case now requires a stuck process, else the exit-wait would resolve ok). The other 19 + all 4 `CloseAppDispatch` tests untouched and passing.

**RED independently re-confirmed (house standard, at the exact branch head `2b30a25` with a clean tree):** the two production files reverted to the pre-fix base (`git checkout a67092f... -- core/app_close_service.hpp core/app_close_service.cpp`, branch tests kept), rebuild, run `app_close_service_test`: **EXACTLY 4 FAILED of 29** — verbatim: `[  FAILED  ] AppCloseService.CloseRefusedWhenWindowDecisionRefused`, `[  FAILED  ] AppCloseService.WindowRefusedButProcessExitsWithinBudgetIsOk`, `[  FAILED  ] AppCloseService.StuckWindowIsRefusedAfterBoundedExitPolling`, `[  FAILED  ] AppCloseService.AlreadyExitedProcessResolvesRefusedPromptly` — all four failing for the right reason (the exit-wait never consulted on the Refused path; e.g. `timed.timeouts.size()` 0 vs 13). Production files restored from `2b30a25` (`git checkout 2b30a25... --` same two files; tree clean afterwards): **29/29 PASSED**. Matches the fix record's claimed RED set exactly.

**Suites (Mac, `cmake --build remote-windows-host/build -j && ctest --test-dir remote-windows-host/build --output-on-failure`):** branch head `2b30a25`: **496/496 passed, 0 failed** (28.85 s; 492 baseline + 4 new). Merged head (post-FF, re-run): **496/496 passed, 0 failed** (28.20 s). **Win32 app targets: NOT RUN** (do not compile on macOS — house rule). **PC live: NOT RUN** — the PC was untouched; runner compile gate + live re-gate are BATCHED with the other pending host work per the standing batch rule.

**Expected LIVE signature for the next batched PC gate:** `close_app` on packaged Calculator → `CLOSE_APP_RESULT ok=1` (error_code empty) at ~2.5-4.5 s after `CLOSE_APP_SEND` (window survives the 300 ms decision slice; process exit at ~2.3-3.3 s observed inside the 4000 ms exit budget → ok at the first slice that sees it); `WINDOW_REMOVE reason=closed` + the app_status `closed` sweep unchanged. A genuinely stuck app (modal dialog left unanswered) → `close_refused` at ≤ ~4.3 s. A REAPPEARING ~345 ms `close_refused` on the Calculator class = DECISION-PATH REGRESSION (re-confirm by reverting the fall-through hunk of `5cf4d14cee7124bece88ecebc88412fee26ba98b`). The FIX-CLOSEAPP-WAIT exit-wait is NOW REACHABLE for the Calculator class — merge record `8724ea5`'s caveat is RESOLVED by this change.

**House-rule checks:** Conventional Commits (`test`/`fix`/`docs` + this `docs(host)`); no secrets; docs/STATUS.md updated in the same change (this record); the FIX child did not merge its own work (separate INTEGRATION child reviewed, re-confirmed RED, FF-merged, pushed). Tree left clean.

## FIX-CLOSEAPP-DECISION-WAIT — close_app window-DECISION false negative FIXED: a packaged UWP window closing 2-3 s after WM_CLOSE now falls through to the bounded process-exit wait (the FIX-CLOSEAPP-WAIT exit-wait was UNREACHABLE for it — resolves merge record `8724ea5`'s caveat) — FIX child (TDD), branch `agent/H-APPS/FIX-CLOSEAPP-DECISION-WAIT`, base `a67092f7fb1e49d751b992b7fa2695689083a8de`, NOT MERGED — pending INTEGRATION review (2026-12-13)

**Defect (live, proven today).** LIVE-REGATE-BATTERY-2026-12-13 (gate record `a67092f7fb1e49d751b992b7fa2695689083a8de`): `close_app` on packaged Calculator (UWP class, window closes ~2-3 s after WM_CLOSE) returned `close_refused` at **345 ms** (`EV t_ms=362894 type=CLOSE_APP_SEND app_id=app-887e15b0dbc5d2a6` → `EV t_ms=363239 type=CLOSE_APP_RESULT ... error_code=close_refused`), while the close itself SUCCEEDED — `WINDOW_REMOVE reason=closed` at +3314 ms, process exit verified (tasklist), relaunch on the same host PID worked. This is exactly the caveat case of the FIX-CLOSEAPP-WAIT merge record `8724ea555526464f6aacb7d8cf10a748e247cd7f` ("a future ~380 ms refusal would come from the window-DECISION path ... which this fix intentionally does not touch"). It occurred; user-visible class = "apps close with errors" false negatives.

**Root cause (code-traced at base).** `AppCloseService::handle` → `control_->requestClose(target->hwnd, config_.close_wait_ms)` (`close_wait_ms`=300); `Win32WindowControl::requestClose` posts WM_CLOSE and polls `IsWindow` every 20 ms up to 300 ms; the UWP window survives past 300 ms → `WindowCloseOutcome::Refused` → the Refused branch at `core/app_close_service.cpp:142-150` EARLY-RETURNED `close_refused` BEFORE the bounded process-exit wait loop (`:178-215`, FIX-CLOSEAPP-WAIT) could run. 345 ms ≈ the 300 ms decision slice + overhead. The exit-wait is correct but unreachable for slow-closing windows.

**Fix shape (minimal, H-APPS scope).** In `core/app_close_service.cpp` ONLY: a `Refused` window decision is no longer terminal — it FALLS THROUGH to the existing bounded process-exit wait, the authoritative "did the app actually exit?" check (PROTOCOL §11: `ok` = the app exited). Process exits within the exit budget → `ok=true`; process genuinely alive after the full budget → `close_refused` (honest). `Failed` stays terminal (nothing was sent). No change to `close_wait_ms` (300) — prompt closes stay prompt; no `Win32WindowControl`, `IWindowControl`, `IProcessWaiter`, `WindowActionService`, protocol, or client change; no new dependencies; no force-terminate (graceful-only v1 intact).

**Ownership analysis (why no H-WINDOWS change).** The task preferred `core/app_close_service.{hpp,cpp}` and forbade opportunistic cross-owner edits. ALL callers of `requestClose`/`close_wait_ms` (grepped): (1) `core/app_close_service.cpp` (this fix); (2) `core/window_control.cpp:179` — `WindowActionService` REQUEST_CLOSE aux path, which has its OWN `Config::close_wait_ms` and KEEPS its fast-refusal semantics (there the registry's `window_remove` is the authoritative async close signal — a different contract); (3) tests only. `IWindowControl` exposes NO window-alive probe seam besides `requestClose` itself (re-posting WM_CLOSE is a side effect — unsuitable for re-polling); `IProcessWaiter::waitExit` IS the existing authoritative seam and process exit subsumes window death. The fall-through design therefore needs no win32/window_control change at all. `AppCloseService` is constructed in `app/AppController.cpp` without an explicit Config — defaults propagate and are UNCHANGED (300/4000/200).

**Budget shape (unified, documented).** Decision slice ≤ `close_wait_ms` (300 ms, unchanged — `requestClose` returns the moment the window dies, so prompt closes pay no added latency) + exit-wait ≤ `exit_wait_budget_ms` (4000 ms, 200 ms slices, ≤20 slices, first-observed-exit return) = **unified ≤ ~4.3 s worst case for BOTH decision outcomes**. Genuinely stuck window (modal dialog never answered): `close_refused` at ≤ ~4.3 s (was ~300 ms — a deliberate trade: refusal latency buys the false-negative class's elimination, and a dialog ANSWERED on the PC within the budget now resolves `ok=true` too). Calculator class: process exit observed ~2.3-3.3 s → `ok=true` at ~2.3-3.3 s, inside the ~4 s target. Why NOT raise `close_wait_ms` instead: it would stack decision (≤4 s) + exit (≤4 s) to a ~8 s worst case and block the worker on the decision slice for a close the fall-through already resolves via the authoritative check.

**TDD evidence.** Branch `agent/H-APPS/FIX-CLOSEAPP-DECISION-WAIT` off base `a67092f7fb1e49d751b992b7fa2695689083a8de` (verified ancestor of HEAD). Commit 1 RED `94bc9820e2e496cf4765280a3272054a1efde1f2` (tests ONLY — production untouched at that commit, so the failures are the genuine pre-fix behavior): **4 FAILED of 29** — `AppCloseService.WindowRefusedButProcessExitsWithinBudgetIsOk` (Refused + process exits at 2500 ms virtual → expects `ok`; pre-fix: `close_refused`, `timed.timeouts.size()` 0 vs 13), `AppCloseService.StuckWindowIsRefusedAfterBoundedExitPolling` (expects the exit-wait consulted + bounded refusal; pre-fix: `waits.empty()`), `AppCloseService.AlreadyExitedProcessResolvesRefusedPromptly` (expects `ok` on the first slice; pre-fix: `close_refused`, timeouts 0 vs 1), `AppCloseService.CloseRefusedWhenWindowDecisionRefused` (UPDATED: the exit-wait is now consulted; pre-fix failed `EXPECT_FALSE(waits.empty())`). All four fail for the RIGHT reason (the exit-wait never consulted on the Refused path). Commit 2 GREEN `5cf4d14cee7124bece88ecebc88412fee26ba98b`: `app_close_service_test` **29/29 PASSED**. Guards passing by construction: `FastCloseRemainsPromptNoAddedLatency` (Closed path: one `requestClose` @300 ms + one exit slice), `SafeMessagesAreUserSafeProse` (its `close_refused` case now requires a stuck process).

**Suite (Mac, this branch at GREEN).** `cmake --build remote-windows-host/build -j && ctest --test-dir remote-windows-host/build --output-on-failure`: **496/496 passed, 0 failed** (492 baseline + 4 new; 28.78 s). Protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified after the fix. Diff scope: `core/app_close_service.{hpp,cpp}` + `tests/app_close_service_test.cpp` + this record ONLY — no `protocol/`, no `remote-windows-client/`, no win32. **Win32 app targets: NOT RUN** (do not compile on macOS — house rule; the Windows runner is the compile gate). **PC live: NOT RUN** (batched per task; the PC was untouched).

**Expected LIVE signature for the next batched PC gate.** `close_app` on packaged Calculator → `CLOSE_APP_RESULT ok=1` (error_code empty) at ~2.5-4.5 s after `CLOSE_APP_SEND` (WM_CLOSE posted immediately; the window survives the 300 ms decision slice; the process exit at ~2.3-3.3 s is observed inside the 4000 ms exit budget → ok at the first slice that sees it); `WINDOW_REMOVE reason=closed` + the app_status `closed` sweep unchanged. A genuinely stuck app (modal dialog left unanswered) → `close_refused` at ≤ ~4.3 s. The FIX-CLOSEAPP-WAIT exit-wait is NOW REACHABLE for the Calculator class — merge record `8724ea5`'s caveat is RESOLVED by this change. If a live run still shows a ~345 ms `close_refused`, the decision path regressed (re-confirm by reverting the fall-through hunk of `5cf4d14`).

**House-rule checks.** Conventional Commits (`test`/`fix`/`docs`); no secrets, no window titles/PII in any new surface (result shapes unchanged); no new dependencies; an unobserved exit is NEVER ok (missing waiter → `close_refused`, conservative — `MissingWaiterNeverReportsOk` unchanged); `docs/STATUS.md` updated in the same change (this record). Branch pushed to `origin/agent/H-APPS/FIX-CLOSEAPP-DECISION-WAIT`; NOT merged — a separate INTEGRATION child reviews/FF-merges per house rule.

## LIVE-REGATE-BATTERY-2026-12-13 — batched PC deploy + live re-gate of the three merged host fixes + logon autostart: DEPLOY PASS · close_app PARTIAL (documented caveat case) · watchdog PASS (outcome b) · lineage PASS · regression PASS · autostart PASS (2026-12-13)

**Scope:** deployed the fresh image built at `364b0e50a68023a9e1d1202a944ab63f8350317b` (sha256 `8D320E78EEF3864C403109960E22194032FD3495063349FBD0B0C45406368E86`, 3,491,840 bytes — a CONTENT hash verified by Get-FileHash on the PC against the running exe, not a git object) to DESKTOP-PC (192.168.100.139), ran the live re-gate battery for the three merged fixes — FIX-CLOSEAPP-WAIT (`3cd33c1ceeacbb2e4154858516f1076fcbb980a2`), FIX-UWP-ZERO-FRAME-WATCHDOG (`5976aaf96a1c4774d629942bb67b86789ab68d04`), FIX-PACKAGED-LINEAGE-ATTRIBUTION (`5d28a39ff04393af4dc03eb1c4e7d4ee9da9e572`) — plus regressions and host logon autostart (user requirement F-2). Pre-range baseline: the old image 877ce24 (`877ce24faa525b4a62655092158f45474d6e8792`, sha256 `6F29EAC97B6A6E882965706D35AF97423D33F880C50B04F0448206084BE73B01` — content hash, preserved as rollback `C:\rwh\diag\rwh-host-877ce24-backup.exe`). The PC suite was deliberately NOT re-run (MediaE2E #554 is a deterministic latent PRE-RANGE failure — see known issues; do NOT misread a suite failure as a merged-range regression; it passed 554/555 on the fresh build in the prior cycle). Harness: RWHE2EHarness against production client-side sources, real protocol (pair / launch_app / close_app / media decode), battery duration 460.3s.

**A. DEPLOY — PASS.** Old host PID 7788 stopped (graceful taskkill refused — "can only be terminated forcefully" — then /F, pre-authorized, our process). Copied `C:\rwh\diag\rwh-host-364b0e5.exe` → `C:\rwh\build\rwh-host.exe`; copied-file hash == `8D320E78...` verified. Launched via the instrumented `C:\rwh\rwh_launch_host.bat` + one-shot Interactive schtasks (task deleted after launch). Gate host **PID 2768, session 1**, launch marker `PID=2768 SESSION=1 TS=2026-12-13T12:45:12.8120792+03:00`; listeners TCP 47987+47988; running-exe Get-FileHash == `8D320E78...` (3,491,840 bytes). New startup block, verbatim:
> `2026-12-13T09:45:13Z INFO event="catalog.ready" entries="105" revision="105" duration_ms="292"` · `event="host.pairing_epoch" host="DESKTOP-PC"` · `event="host.start" addr="0.0.0.0" port="47987"` · `event="host.pairing_code_pipe"` · `event="host.media_start" port="47988"` · `event="tray.icon"`

scanner_liveness healthy throughout. **PAIR:** fresh single-use code via `--get-pairing-code` on the running host (REDACTED); harness `PAIRING_SUBMIT accepted=1` t=194ms, `SIGNAL_STATE state=paired` t=200ms, `PAIRED expected_host_name=DESKTOP-PC host_name=DESKTOP-PC` t=394ms, `CATALOG entries=105 revision=105`.

**B. Gate 1 — FIX-CLOSEAPP-WAIT: PARTIAL — the documented caveat case occurred; the fix's exit-wait path was NOT exercised.** close_app on packaged Calculator returned `close_refused` at **345ms**, NOT the primary signature `ok=true` within ~2-4s:
> `EV t_ms=362894 type=CLOSE_APP_SEND app_id=app-887e15b0dbc5d2a6` · `EV t_ms=363239 type=CLOSE_APP_RESULT app_id=app-887e15b0dbc5d2a6 error_code=close_refused ok=0 safe_message=The application did not close within the expected time`

**Diagnosis (code-traced at `364b0e5`):** the refusal comes from the window-DECISION path, exactly as the merge record `8724ea555526464f6aacb7d8cf10a748e247cd7f` caveat predicted ("a future ~380ms refusal would come from the window-DECISION path (requestClose at close_wait_ms=300) which this fix intentionally does not touch"). `AppCloseService::close` calls `requestClose(hwnd, close_wait_ms=300)`; `Win32WindowControl::requestClose` posts WM_CLOSE and polls `IsWindow` for up to 300ms; the UWP Calculator window survives past 300ms (it takes ~2-3s to close) → `WindowCloseOutcome::Refused` → the Refused branch at `app_close_service.cpp:142-150` EARLY-RETURNS `close_refused` BEFORE the bounded exit-wait loop (`:178-215`) is reached. 345ms ≈ the 300ms decision wait + overhead. **Consequence for the fix's scope:** the bounded exit-wait only decides AFTER the window closed within the decision wait; for packaged Calculator (window close > 300ms) it is unreachable, so `ok=true` cannot be demonstrated live for this app class unless the decision-path `close_wait_ms` is also raised — a SEPARATE change, deliberately out of this fix's scope. The fix is neither confirmed nor refuted by this run; its own path is covered by the 25/25 `app_close_service_test` unit suite. **End-to-end close lifecycle nonetheless verified correct:** `WINDOW_REMOVE reason=closed` t=366208 (+3314ms after close send); host `capture.unshare_queued remove_reason=closed` 09:53:38Z + `capture.window_released` 09:53:40Z; original activation pid 2448 gone (tasklist); and **RELAUNCH on the SAME host PID (no restart)** succeeded: `LAUNCH_RESULT session=7fb182d0-a04b-427e-9541-915910c4bb36 state=started` t=413607, `ANNOUNCE window=613fca64-... 1024x800 dpi=150` t=415154, `RELAUNCH_OK` t=460343.

**C. Gate 2 — FIX-UWP-ZERO-FRAME-WATCHDOG: PASS (outcome (b) — the full bounded sequence ran to give_up with the final census; the class is now fully instrumented).** Calculator window `91dd9df1-4c0b-4353-8fb6-380ab22979af` delivered zero frames; the watchdog executed its complete sequence (verbatim from the instrumented stderr capture `C:\rwh\diag\host-stderr-gate3.log`):
> `[wgc] zero_frame_watchdog window_id=91dd9df1-... action=re_activate stage=1 arrived=0 frame_req=455 elapsed_ms=15030 cloaked=false visible=true iconic=false ts_us=25522018965`
> `[wgc] zero_frame_escalation window_id=91dd9df1-... stage=1 attempt=0 foreground=ok ts_us=25522021814`
> `[wgc] zero_frame_escalation window_id=91dd9df1-... stage=1 attempt=1 foreground=ok ts_us=25522235192`
> `[wgc] zero_frame_watchdog window_id=91dd9df1-... action=refresh_session stage=2 arrived=0 frame_req=909 elapsed_ms=30038 cloaked=false visible=true iconic=false ts_us=25537026304`
> `[wgc] zero_frame_escalation window_id=91dd9df1-... stage=2 refresh=requested via=source_closed_bounded_recreate reason=zero_frames ts_us=25537027891`
> `[wgc] zero_frame_watchdog window_id=91dd9df1-... action=give_up stage=3 arrived=0 frame_req=389 elapsed_ms=12814 cloaked=false visible=true iconic=false ts_us=25552046020`

Timeline from ts_us deltas: stage-1 re_activate at +15.03s (the first threshold), TWO bounded stage-1 attempts (both `foreground=ok`), stage-2 refresh_session at +30.04s via `source_closed_bounded_recreate`, give_up at **+45.06s** from capture start (capture started ts_us≈25506988000; the `elapsed_ms=12814` on the give_up line is measured from the refreshed session). **The final census `cloaked=false visible=true iconic=false` settles the re-cloak question: at give-up the window was NOT cloaked, WAS visible, NOT iconic — yet `arrived=0`.** The zero-frame class is therefore NOT a cloak/state problem; it is the documented UWP/XAML static-composition limitation (a static XAML window with no in-process content change produces no WGC frames). The watchdog did everything within its bounds and gave up cleanly — exactly outcome (b) of the two-outcome signature = PASS. Client-side corroborates: `FIRST_FRAME_TIMEOUT timeout_s=90` with `decoded=0`; `[wgc] stop ... arrived=0 ... frame_req=9613` at close (plus the intermediate stage-2 refresh stop `arrived=0 frame_req=976`).

**D. Gate 3 — FIX-PACKAGED-LINEAGE-ATTRIBUTION: PASS — Notepad attributed via depth-1 lineage; the broker/bootstrapper sub-reason is SETTLED.** Packaged Notepad launched; its window owner is a **depth-1 descendant** of the activation pid, the lineage path anchored it (`fallback="false"` — not the exact-pid fallback), announced, shared, and delivered video (verbatim):
> `2026-12-13T09:50:34Z INFO event="launch.session" session="9e76d20c-b05f-49a9-849f-76ee468de80c" app_id="app-6e46d62681892514" activation_pid="1704"`
> `2026-12-13T09:50:34Z INFO event="capture.anchor" session="9e76d20c-..." window="4e12d8b5-8b45-45c2-8483-2f422a3e2004" visible="true" minimized="false" cloaked="false" fallback="false"`
> `2026-12-13T09:50:34Z INFO event="window.lineage_attributed" window="4e12d8b5-..." session="9e76d20c-..." app_id="app-6e46d62681892514" activation_pid="1704" owner_pid="17220" depth="1"`

`activation_pid=1704` (the broker/bootstrapper) ≠ `owner_pid=17220` (the actual Notepad.exe, confirmed by tasklist) at `depth=1` — well within the bounds (depth≤4, nodes≤64). Client-side: `ANNOUNCE window=4e12d8b5 1280x665`, `SINK_FIRST_FRAME 1280x666`, **5389 frames decoded at ~56-60fps** over the 90s observation (`keyframe_counts=180`), and **NO `session_empty` for this session** — the pre-fix gap is closed. **No mis-attribution** (the attributed window IS the actual Notepad window; dims match; frames flowed). The `owner_pid` diagnostic on `capture.gate_rejected` works (e.g. `owner_pid="2448"` for the Calculator session, `owner_pid="12368"` for the relaunched Calculator). This settles the UNPROVEN broker/bootstrapper sub-reason from the fix record: the packaged-activation window owner is a direct child of the activation pid; the bounds do NOT need revisiting for this app class.

**E. REGRESSION — PASS (known P2 observed + recorded; not a gate failure).**
- **charmap (classic Win32, window `472b8996-...`, session `5a948718-...`, activation_pid 17908):** host frames flowed — `[wgc] stop ... arrived=128 ... frame_req=65` then `arrived=162 ... frame_req=85` (arrived>0 within seconds of launch). Client decoded 40 frames before the media channel died (P2 below); the low client count is explained by the channel death, NOT a charmap regression.
- **Crop spot-check:** delivered frame dims == announced dims modulo even-dimension encoder padding — Notepad announced 1280x665 → delivered 1280x666; charmap announced 490x425 → delivered 490x426 (+1px height where the announced height is odd; the H264 4:2:0 even-dimension normalization). No sub-rect / client-rect crop.
- **Window survival:** the ONLY removal is the intentional close_app one (`removes=[91dd9df1/closed]`); Notepad, charmap, and the relaunched Calculator all survived the observation window (no spontaneous window_remove).
- **Encoder counters clean:** ZERO `encoder_recycled` / `encoder_wedged_leaked` / `encoder_recycle_exhausted` in the gate epoch (the only matches in the log tail are 2026-12-12, pre-epoch).
- **scanner_liveness healthy** (scan_seq advancing, `dropped="0"`); **no `join_timeout`**; **no `capture.dispatch_slow` in the gate epoch** — the known ~20.5s first-launch scan stall did NOT appear this run.
- **Known P2 observed live:** `CHANNEL_CLOSED reason=authenticationFailed(42722)` at harness t=278056ms, immediately after charmap's DPI flip-flop re-announce (dpi 150→100→150). It killed the media channel for the remainder of the run (charmap client decode truncated to 40; the relaunch got `frames=0` because the channel was already closed — the relaunch's video signature is therefore INCONCLUSIVE, not failed; the relaunch's announce + no-restart behavior IS verified). Same trigger class as the recorded P2 counter-reset race (previously observed as 60779/62227); the exact code differs (42722) — flagged for the P2 follow-up. NOT a regression of the merged range (the client-side media path is unchanged by the range). **[RESOLVED 2026-12-13 by the client-side fix `agent/C-MEDIA/FIX-MEDIA-COUNTER-DESYNC` (MERGED (FF) @ `0fe6f53ae87b44c73bba1bd4e88006349c47b154`, integration merge record in remote-windows-client/docs/STATUS.md): `MediaStreamState.register` is now a counter-preserving idempotent upsert — the client no longer resets its GCM receive counter on a same-connection surface-change re-announce. The HOST was protocol-correct (its per-connection counter does not reset on an in-connection geometry recreate, PROTOCOL §9.4/§9.5) and is UNCHANGED. Full fix record + RED/GREEN evidence: remote-windows-client/docs/STATUS.md → FIX-MEDIA-COUNTER-DESYNC; RWHE2EHarness gained the DPI flip-flop live-gate scenario (Phase 5.5, `dpi_flip_flop` report field). Live verification batched with the next gate run.]**

**F. AUTOSTART (user requirement F-2) — PASS.** Mechanism: `schtasks /Create /TN WindowsHost /TR C:\rwh\build\rwh-host.exe /SC ONLOGON` (created WITHOUT elevation; Run As `DESKTOP-PC\Ninzalo`, Logon Mode Interactive only, RunLevel Limited). Hardened: "Stop Task If Runs X Hours and X Mins: **Disabled**" (ExecutionTimeLimit=PT0S — the 72h default would have killed the host after three days). **Behavior verified:** stopped the gate host (PID 2768), `schtasks /Run /TN WindowsHost` → new host **PID 6852, session 1 (Console)**, running-exe hash `8D320E78...` (3,491,840 bytes), listeners 47987+47988 owned by 6852, fresh startup block verbatim:
> `2026-12-13T10:09:37Z INFO event="catalog.ready" entries="105" revision="105" duration_ms="272"` · `event="host.pairing_epoch" host="DESKTOP-PC"` · `event="host.start" addr="0.0.0.0" port="47987"` · `event="host.pairing_code_pipe"` · `event="host.media_start" port="47988"` · `event="tray.icon"`

Task state at record time: **Running** (Last Result 267009 = 0x41301, task currently running). The PC is LEFT with the new-image host running. Operational note: the task runs the exe DIRECTLY (no bat), so the task-launched instance has no stdout/stderr redirection — the standing instrumented `C:\rwh\rwh_launch_host.bat` remains for diagnostic launches that need the `[wgc]` stderr capture.

**G. CLEANUP — RESIDUE_CLEARED.** Test apps closed (CalculatorApp 12368, Notepad 17220, charmap 17908 — taskkill fallback, pre-authorized for harness-launched apps after the harness disconnected); NO orphan `rwh_*` schtasks (only the standing `WindowsHost`); temp scripts/tasks deleted; `C:\rwh\rwh_launch_host.bat` + logs (`host-stdout-gate3.log`, `host-stderr-gate3.log`, `launch-marker-gate3.txt`) + both preserved exes (`rwh-host-364b0e5.exe`, `rwh-host-877ce24-backup.exe`) kept. NO power actions.

**Known issues (carried into this record):**
1. **MediaE2E #554 — deterministic latent PRE-RANGE failure.** DIAG verdict: reproduced identically with the old-image host running; test file byte-identical `877ce24...364b0e5`; the merged range is provably inert w.r.t. it; a throw in the pre-range encoder EOS-flush path on this PC's documented troubled MFT stack. Suite passed 554/555 on the fresh build. **Do NOT misread a suite failure as a merged-range regression.** Test-robustness follow-up pending. PC suite deliberately not re-run this cycle.
2. **~20.5s first-launch `capture.dispatch_slow kind=scan` stall (P3, pre-warm fix pending)** — did NOT appear in this run (no dispatch_slow in the gate epoch).
3. **DPI flip-flop `authenticationFailed` counter-reset race (P2 pending)** — observed live this run as `authenticationFailed(42722)` (previously recorded 60779/62227); same trigger class (re-announce immediately preceding). Killed the media channel mid-run. **[RESOLVED 2026-12-13 (client-side): fix branch `agent/C-MEDIA/FIX-MEDIA-COUNTER-DESYNC` MERGED (FF) @ `0fe6f53ae87b44c73bba1bd4e88006349c47b154` — the client GCM receive counter now persists across same-connection surface-change re-announces (host protocol-correct, unchanged); fix record + RED/GREEN evidence in remote-windows-client/docs/STATUS.md; live-gate DPI flip-flop signature added to RWHE2EHarness (Phase 5.5). Live verification batched with the next gate run.]**
4. **Exact bad_alloc statement unresolved (pre-range).**

## FIX-PACKAGED-LINEAGE-ATTRIBUTION — INTEGRATION MERGE RECORD: MERGED (FF) @ `5d28a39ff04393af4dc03eb1c4e7d4ee9da9e572` (2026-12-13)

**MERGED (FF) to main @ `5d28a39ff04393af4dc03eb1c4e7d4ee9da9e572`** (base `ec117536f7d69e3aa040ad326868320ff99accd2`) — independent INTEGRATION review + re-verification; branch head == merged head (fast-forward, no merge commit). The fix record (defect, live evidence, root cause, fix shape, TDD evidence) is the section BELOW this record.

**Independent review CONFIRMED:**
- Diff scope exactly the 10 named files: root `CMakeLists.txt` (+1, `win32/catalog/Win32ProcessTree.cpp` registered in `rwh_win32_catalog`) + `app/AppController.cpp` (+95, ~37 functional) + NEW `core/process_lineage.hpp` (+177) + `core/window_registry.{hpp,cpp}` (+79/+147) + `docs/STATUS.md` + `tests/CMakeLists.txt` (+15) + NEW `tests/process_lineage_test.cpp` (+578, 19 tests) + NEW `win32/catalog/Win32ProcessTree.{hpp,cpp}` (+58/+45); NOTHING in `protocol/`, `remote-windows-client/`, `win32/capture/`, `core/app_close_service.*`, `core/zero_frame_watchdog.hpp`, `core/capture_session_manager.*`, `win32/windows/`, other docs.
- **Adjudication (a) AppController +95 wiring: APPROVED.** All four points verified required + minimal + inside the existing `#ifdef _WIN32` production blocks (sink class :295-1108, runGui block :1122-1528) so the macOS build is INERT: `setProcessTreeProvider(&win32::SnapshotProcessTree)` (:1196-1212) — the registry exposes NO other process-tree seam (`setLivenessProbe` validates handles, not trees); `launch.session` diagnostic (:875-897) — `Win32Launcher` has NO logger and adding one would violate the `rwh_win32_catalog` -> `rwh_core` layering, and the launch triple (session id, app_id, activation pid) only converges in `syncLaunchSessions`; `owner_pid` on `capture.gate_rejected` (:847-863) — the gate log lives in AppController's ProductionWindowSink; `window.lineage_attributed` drain (:623-664) — lives on the dispatch worker, the corroborated-keeps drain pattern. `launch_logged_sessions_` is pruned with the session table (bounded).
- **Adjudication (b) lineage placement: APPROVED, with one noted deviation.** `correlateWithSession` LOGIC is identical to pre-fix (verified: diff ignoring comments = equal, 35 code lines both sides) — but the fix record's "byte-identical" claim is INEXACT: 10 lines of explanatory comment were added inside the function (window_registry.cpp, before `return {}`). No logic change; deviation recorded. Structural ordering verified in code: `anchorSessionPrimaryWindow` runs the exact-pid 3-pass loop FIRST (early `return true` on claim; a non-empty `anchor_window_id` short-circuits the whole function), the lineage 3-pass loop is appended AFTER it and is reachable only when every exact-pid pass found no candidate — in EVERY batch. The lineage passes add the cardinality guard `if (!rec.app_session_id.empty()) continue;` (one window attributes to <= one session; one session anchors <= one window) and inherit the same IndependentTopLevel + non-zero-geometry + 3-pass visible/cloaked/hidden skip rules + deterministic HWND iteration order. `reanchorHiddenSessionAnchors` candidate set extends to bounded descendants via `lineageDepthOf` (false without a provider — unset-seam behavior unchanged); a hidden lineage anchor migrates to a composited descendant exactly like a hidden exact-pid anchor.
- **Adjudication (c) adapter placement: APPROVED.** `win32/catalog/Win32ProcessTree.{hpp,cpp}` — the process tree is a LAUNCH-domain fact (the activation pid is the scope root; the tree exists because a packaged launch produced a broker pid), the same domain as Win32Launcher / Win32ProcessProbe / Win32ProcessWaiter (H-CATALOG per the AGENTS.md table). The entire adapter body is `#ifdef _WIN32`.
- **Adjudication (d) owner_pid on ALL gate_rejected reasons: APPROVED.** Diagnostic-only; a pid is a window identity number, NEVER a title (house rule); the existing per-(window, token) dedup keeps the volume bounded (first-sight once per window, not per scan); read alongside `launch.session`'s activation_pid it makes the packaged broker/bootstrapper pid divergence visible for EVERY rejection reason, not only session_empty.
- **Adjudication (e) root CMakeLists +1: APPROVED.** `win32/catalog/Win32ProcessTree.cpp` added to the `rwh_win32_catalog` source list inside the existing `if(WIN32)` block — build registration only; no link/library changes.
- Hard rules (new code): the Toolhelp32 walk is READ-ONLY — ONE `CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS)` per call, the snapshot handle is closed in-function, NO process handles retained, no message sends, no process manipulation / force-kill anywhere; an EMPTY map on snapshot failure is conservative (no lineage attribution; the exact-pid path unchanged — never a mis-attribution); pid 0 is never recorded as a parent or child. Bounds are HARD: `max_depth=4` + `max_nodes=64` are checked inside the BFS loops (process_lineage.hpp:146/:158); the visited set (root seeded) terminates cycles — the cycle test (`CycleInParentMapTerminates`) places the ROOT inside a 3-cycle (101->102->103->101) and asserts the root NEVER re-enters the scope, which the depth cap ALONE would not guarantee (a reused-pid cycle re-adds the root at depth 3). Provider-once-per-batch verified in code AND test (`ProviderCalledOncePerReconcileBatch`: 1 call after reconcile, still 1 after applyEvent, 2 after the next reconcile): `refreshLineageMap()` is called exactly once at the top of `reconcile()` under `mu_`; `lineageDepthOf` reads the cached map only — never the provider. Lock discipline: the provider call runs under `mu_` inside reconcile() — comparable in cost to the per-window work reconcile ALREADY does under the same lock for every scanned window (one short kernel snapshot walk over hundreds of processes vs. N map lookups + correlateWithSession + insertNew per batch); NO lock is held across anything longer (no sleep/message/IPC). The scope cache is bounded (256 sessions; clear-on-overflow eviction, cost = one bounded re-BFS) and the lineage-attribution drain buffer is bounded (256, oldest dropped — corroborated-keeps pattern). `registerSession` invalidates the scope cache ONLY when `primary_pid` CHANGES (re-registration with the same pid does not thrash it). Cardinality unchanged; skip rules inherited; ADR-0006 preserved (evidence = the bounded process-TREE relation, not pid-alone, not geometry/time-only — `UnrelatedPidNeverAttributed` + `UnrelatedSubtreeExcluded` + `ExactPidWinsOverDescendant` pin it); NO window titles in any new diagnostic (window uuid + session + app_id + pids + depth only); log volume bounded (launch.session once per session + pruned; gate_rejected deduped; lineage_attributed rare + drained).
- **RED independently re-confirmed** at stub `e570e0a` (decision body stubbed to the pre-fix empty scope): `ctest -R 'ProcessLineage|PackagedLineage'` = **11 FAILED / 19** — the SAME eleven tests as the fix record verbatim (#441 ProcessLineageDecision.DirectChildIsDepthOneDescendant, #442 MultiLevelChainWithinDepth, #443 DepthCapStopsDeepChain, #444 NodeCapStopsWideTree, #445 CycleInParentMapTerminates, #446 UnrelatedSubtreeExcluded, #447 PackagedLineageRegistry.AnchorSweepClaimsDescendantWindow, #452 SkipRulesApplyToLineageCandidates, #453 OneWindowAttributesToAtMostOneSession, #454 ReanchorMigratesHiddenLineageAnchorToVisibleDescendant, #456 EventFlowConvergesAtFirstScan); the 8 guard/config tests pass under the stub by construction. Restored -> branch head FULL suite **492/492 passed** (473 baseline + 19 new `process_lineage_test`) AND again at the merged main head **492/492 passed**.
- Protocol sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` UNCHANGED (verified at the branch head; the diff touches no `protocol/` or client file).
- **PC/Win32 runner verification: NOT RUN** — the Win32 app targets do not compile on macOS (house rule), so the NEW `Win32ProcessTree` adapter, the `WgcCaptureSource` watchdog adapter (~440 lines from `5976aaf`), and the AppController wiring have NO compile gate yet; the Windows runner is their compile gate. Pending the BATCHED PC deploy + live re-gate cycle, which covers ALL THREE merged fixes: FIX-CLOSEAPP-WAIT (merged @ `3cd33c1ceeacbb2e4154858516f1076fcbb980a2`, record `8724ea555526464f6aacb7d8cf10a748e247cd7f`) + FIX-UWP-ZERO-FRAME-WATCHDOG (merged @ `5976aaf96a1c4774d629942bb67b86789ab68d04`, record `ec117536f7d69e3aa040ad326868320ff99accd2`) + THIS lineage fix (merged @ `5d28a39ff04393af4dc03eb1c4e7d4ee9da9e572`). The PC was NOT touched in this task (live host PID 9220 undisturbed).
- **Pending live re-gate signatures (all three, one cycle):** (1) CLOSEAPP-WAIT: `close_app ok` within budget on packaged Calculator; (2) ZERO-FRAME-WATCHDOG: two-outcome — `arrived>=1` with the escalation logged OR the give-up census; (3) LINEAGE: Notepad attribution — `window.lineage_attributed session=<X> ... owner_pid=<W> depth=<1-2>` followed by `window.announced` + `capture.share_ok` for session X with NO MORE `session_empty`, and the pid diagnostics present (`launch.session ... activation_pid=<P>` with P != W, or the lineage line's activation_pid/owner_pid pair); degrade-to-gap NEVER mis-attributes (cap hit / no provider / empty map = unattributed, the pre-fix gap). **RESOLVED 2026-12-13 by the LIVE-REGATE-BATTERY-2026-12-13 record at the top of this file:** close_app PARTIAL (documented caveat case — window-DECISION refusal at 345ms, the fix's exit-wait not reached); watchdog PASS (outcome b, give-up census `cloaked=false visible=true iconic=false` arrived=0); lineage PASS (Notepad `window.lineage_attributed` owner_pid=17220 depth=1, 5389 frames decoded, no session_empty).
- Doc corrections in THIS commit (stale/incorrect lines only): the UWP merge record's "one more pending host fix NOT yet started (the packaged-app process-lineage attribution fix)" and the CLOSEAPP record's "two more pending host fixes" now that all three fixes are merged; plus the RW-H-011 task-branch SHA cited twice since 2026-11-27 with a corrupted full-SHA expansion (a previously FLAGGED non-resolving 40-hex token — a transcription error, NOT a lost commit) corrected to the real `f397e5329140243c102c1ef49bd8e13d46bf277a`, and that merge record's FLAGGED note updated to RESOLVED. Token sweep after these corrections: all 163 unique 37-40-hex doc-cited tokens git-verify; the only 64-hex token is the protocol sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` (content hash, verified by shasum, not a git object).

## FIX-PACKAGED-LINEAGE-ATTRIBUTION — packaged-app (AppX) window never attributed to its launch session: bounded process-lineage descendant correlation + pid-mismatch diagnostics — FIX child, branch `agent/H-FOUND/PACKAGED-LINEAGE-ATTRIBUTION` (base `ec117536f7d69e3aa040ad326868320ff99accd2`, RED `e570e0a`, fix `00da2ce`, MERGED (FF) @ `5d28a39ff04393af4dc03eb1c4e7d4ee9da9e572` via INTEGRATION, 2026-12-13)

**Defect (live evidence, 2026-12-13 DIAG battery, stock Win11 25H2 build 26200; full transcript `~/.hermes/cache/delegation/live/deleg_74232e89/task-0.log`):**
- Packaged Notepad launched via `IApplicationActivationManager::ActivateApplication` launches fine, but its window is NEVER attributed to the launch session -> never announced/shared (no video; the client sees an 'app closed with errors'-class behavior).
- `LAUNCH_RESULT state=started` @04:02:03Z, session `aec7568e-96a9-4937-8b38-244d278daa1b`, app_id `app-6e46d62681892514`; ZERO host events for that session over ~24 min (~700 scan batches).
- Verbatim: `2026-12-13T04:02:04Z ... capture.gate_rejected session="" reason="session_empty" visible="true" width="1280" height="665"` — the scanner SAW the window but could not attribute it.
- session-1 EnumWindows probe: Notepad pid 6628 owns hwnd=0x604DE rect 76,76,1356,741 (= 1280x665 exact).
- Packaged Calculator WAS attributed in the same runs — the mapping is unreliable, not wholly broken.

**Root cause (DIAG, HIGH confidence for the mechanism; sub-reason UNPROVEN):** the session registers `primary_pid` = the pid `ActivateApplication` returned (`win32/catalog/Win32Launcher.cpp` launchPackaged; registration `app/AppController.cpp` syncLaunchSessions when state==STARTED && sid non-empty && pid != 0), but the WINDOW-OWNER pid (6628) differs — Notepad uses a broker/bootstrapper pattern on 25H2 (sub-reason UNPROVEN: broker vs pre-existing instance vs activation-semantics change; the actual pids were never logged). `WindowRegistry::correlateWithSession` anchors a window ONLY on exact pid match (`rec.pid == s.primary_pid`) + IndependentTopLevel + non-zero geometry + cloak/visible skip rules, with NO lineage fallback; the per-batch anchor sweep re-scans every batch, so IF the pids matched the window would have anchored within seconds — 24 min of sweeps proving the mismatch. The ADR-0006 evidence path (`decideAssociation`: owner/root-owner chains + corroborated pid-set membership) cannot associate a standalone IndependentTopLevel window with no owner chain, and "PID alone never associates a window."

**Fix shape (H-FOUND; portable decision + thin win32 adapter behind an injectable seam):**
- NEW portable decision `core/process_lineage.hpp` (house pattern cf. `core/zero_frame_watchdog.hpp` + `core/power_privilege_decision.hpp`): pure injected-fact arithmetic — `buildProcessLineageScope(root_pid, pid->parent map, cfg)` -> a bounded descendant scope (pid->depth map + census flags). Deterministic (children built in pid order, breadth-first level order), cycle-safe (visited set + node cap), NO platform calls. The Win32 adapter `win32/catalog/Win32ProcessTree.cpp` is a thin READ-ONLY fact collector (ONE `CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS)` walk -> pid->parent map; no handles retained, no process manipulation, graceful-only), returning an EMPTY map on failure (no lineage attribution; the exact-pid path is unchanged — never a mis-attribution).
- **Lineage rules (ADR-0006-preserving):** a window owned by a bounded DESCENDANT of a session's activation pid may anchor that session — but ONLY in `anchorSessionPrimaryWindow` (the per-batch deterministic anchor sweep), ONLY after the exact-pid passes find NO candidate, and ONLY for an anchorless session. `correlateWithSession` is byte-identical to the pre-fix behavior (exact-pid heuristic + ADR-0006 evidence only), so an exact-pid window always wins the anchor over a descendant-owned window of the same session and first-sight ordering can never let a lineage candidate preempt the exact-pid path. This is NOT the PID-only correlation ADR-0006 forbids: the evidence is the PROCESS-TREE relation (descendant of the activation target within the bounds). Attribution still requires the existing IndependentTopLevel + non-zero-geometry + visibility/skip rules (the sweep's 3-pass composited/visible/hidden structure is inherited unchanged, and the end-of-batch re-anchor sweep migrates a hidden lineage anchor to a composited descendant window exactly as a hidden exact-pid anchor does). Cardinality unchanged: one session anchors at most one window; one window attributes to at most one session (the lineage passes never claim a window that already carries a session).
- **Bounds (justified):** `max_depth = 4` — the packaged-activation pattern is activation target -> (planner/broker) -> UI process = depth 1-2; 4 allows two intermediate hops with margin, and deeper chains are not the activation pattern (they would widen the mis-attribution surface). `max_nodes = 64` — a packaged app's process tree (broker + UI + helpers) is typically < 10 nodes, so ~6x margin; a pathological wide tree (a browser: 50+ children) stops at the cap — accepted degradation (deeper descendants stay unattributed, the pre-fix gap for that app) instead of an unbounded walk. Both are HARD work bounds; a reused-pid parent map can contain CYCLES, and the visited set + node cap guarantee termination regardless of map shape.
- **Caching (the wedge-hazard bound):** the provider is called AT MOST ONCE PER `reconcile()` batch — the map is cached under a lineage epoch and the per-session scope is built lazily (at most one bounded BFS per session per batch); the per-window lineage check is a bounded in-memory lookup, NEVER a per-window process enumeration. The scope cache is bounded (256 sessions; eviction costs one re-BFS) and the lineage-attribution drain buffer is bounded (256 entries, oldest dropped — the corroborated-keeps pattern), so an undrained registry cannot grow without bound.
- `protocol/` and `remote-windows-client/` byte-untouched (proto sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` verified before and after). No new external dependencies. No force-kill / process manipulation anywhere (read-only snapshot).

**Diagnostics added (structured, title-free, bounded — settle the UNPROVEN sub-reason on the next live run):**
- `launch.session` (ONCE per session, at registration): session id, app_id, ACTIVATION pid. The 2026-12-13 defect never logged the actual pids; this + the owner_pid lines make the broker/bootstrapper divergence visible.
- `capture.gate_rejected` first-sight (deduped per window+token as before — first-sight once per window, not per scan): now carries `owner_pid` (the window-owner pid). Read alongside `launch.session`'s activation_pid, the packaged pid mismatch is visible in host.log.
- `window.lineage_attributed` (per lineage claim, drained on the dispatch worker): window uuid, session id, app_id, activation_pid, owner_pid, lineage depth — the lineage evidence the fix requires to be logged. NEVER window titles.

**Wiring (minimal, flagged for integrator adjudication):** `app/AppController.cpp` — `setProcessTreeProvider(&win32::SnapshotProcessTree)` beside `setLivenessProbe`; the `launch.session` diagnostic + a first-sight dedup set (`launch_logged_sessions_`, pruned with the session table); `owner_pid` on `gate_rejected`; the `window.lineage_attributed` drain in `dispatchWorkerLoop` (the corroborated-keeps pattern). All sit inside the existing `#ifdef _WIN32` production block, so the macOS build is unaffected. `win32/catalog/Win32Launcher.{hpp,cpp}` are UNCHANGED: the launcher has no logger (adding one would violate the `rwh_win32_catalog` -> `rwh_core` layering) and already exposes the activation pid via `LaunchOutcome.pid`; the launch triple (session id, app_id, activation pid) only converges in AppController, so the diagnostic lives there. The new adapter is placed in `win32/catalog/` (H-CATALOG per the AGENTS.md table — the process tree is a LAUNCH-domain fact, the activation pid is the scope root, the same domain as Win32Launcher / Win32ProcessProbe / Win32ProcessWaiter) and is consumed by `core/window_registry` (H-FOUND) through the portable seam.

**TDD evidence (RED — the decision body stubbed to the pre-fix empty scope = the reverted fix hunk, verbatim; PROBE-VERIFIED against the FINAL test file: revert the hunk -> 11 FAILED -> restore -> 19/19 GREEN):**
```
[  FAILED  ] ProcessLineageDecision.DirectChildIsDepthOneDescendant
[  FAILED  ] ProcessLineageDecision.MultiLevelChainWithinDepth
[  FAILED  ] ProcessLineageDecision.DepthCapStopsDeepChain
[  FAILED  ] ProcessLineageDecision.NodeCapStopsWideTree
[  FAILED  ] ProcessLineageDecision.CycleInParentMapTerminates
[  FAILED  ] ProcessLineageDecision.UnrelatedSubtreeExcluded
[  FAILED  ] PackagedLineageRegistry.AnchorSweepClaimsDescendantWindow
[  FAILED  ] PackagedLineageRegistry.SkipRulesApplyToLineageCandidates
[  FAILED  ] PackagedLineageRegistry.OneWindowAttributesToAtMostOneSession
[  FAILED  ] PackagedLineageRegistry.ReanchorMigratesHiddenLineageAnchorToVisibleDescendant
[  FAILED  ] PackagedLineageRegistry.EventFlowConvergesAtFirstScan
11 FAILED TESTS
```
Verbatim sample: `process_lineage_test.cpp:144: Failure / Expected equality of these values: / s.depth_of.count(kC) / Which is: 0 / 1u`. The 8 guard/config tests pass under the stub by construction (exact-pid anchoring unchanged, an unrelated pid is NEVER attributed, provider caching, config pins) — they are the mis-attribution GUARDS, not fix tests. Requirement coverage: (a) a window owned by a child of primary_pid IS attributed post-fix, NOT pre-fix = `AnchorSweepClaimsDescendantWindow`; (b) an UNRELATED pid is NEVER attributed (same-geometry decoy) = `UnrelatedPidNeverAttributed`; (c) depth/node bounds honored + the cap is recorded = `DepthCapStopsDeepChain` / `NodeCapStopsWideTree`; (d) existing exact-pid anchoring unchanged (Calculator-class) = `ExactPidAnchoringUnchangedNoProvider` / `ExactPidWinsOverDescendant`; (e) the skip rules still apply to lineage candidates = `SkipRulesApplyToLineageCandidates`.

**Suites (Mac, 2026-12-13):** `cmake --build remote-windows-host/build -j` clean; `ctest --test-dir remote-windows-host/build --output-on-failure`: **492/492 passed, 0 failed** at the branch head (473 baseline + 19 new `process_lineage_test`). **PC/Win32 runner verification: NOT RUN** — the Win32 app targets (including the NEW `Win32ProcessTree` adapter + the AppController wiring) do NOT compile on macOS (house rule), so the Windows runner is their compile gate; the PC runner was deliberately NOT touched (the live host PID 9220 must not be disturbed). Pending the BATCHED PC deploy + live re-gate cycle, which covers THIS fix + FIX-UWP-ZERO-FRAME-WATCHDOG (merged @ `5976aaf`) + FIX-CLOSEAPP-WAIT (merged @ `3cd33c1`).

**Pending live re-gate (PENDING):** a fresh Notepad launch shows the window attributed via lineage — `window.lineage_attributed session=<X> ... owner_pid=<window-owner pid> depth=<1-2>` followed by the window announced + `capture.share_ok` for session X (NO MORE `session_empty`) — AND the diagnostic lines proving the mismatch are present (`launch.session ... activation_pid=<P>` together with `capture.gate_rejected ... owner_pid=<W>`, or on a post-fix build the `window.lineage_attributed` activation_pid/owner_pid pair with P != W). Marked **PENDING** — the PC runner was not touched in this task. **RESOLVED 2026-12-13 by the LIVE-REGATE-BATTERY-2026-12-13 record at the top of this file:** Notepad attributed via `window.lineage_attributed ... activation_pid=1704 owner_pid=17220 depth=1` + `capture.share_ok`, 5389 frames decoded at ~58fps, NO session_empty — PASS; the broker/bootstrapper sub-reason is settled (window owner is a depth-1 child of the activation pid).

## FIX-UWP-ZERO-FRAME-WATCHDOG — INTEGRATION MERGE RECORD: MERGED (FF) @ `5976aaf96a1c4774d629942bb67b86789ab68d04` (2026-12-13)

**MERGED (FF) to main @ `5976aaf96a1c4774d629942bb67b86789ab68d04`** (base `8724ea555526464f6aacb7d8cf10a748e247cd7f`) — independent INTEGRATION review + re-verification; branch head == merged head (fast-forward, no merge commit). The fix record (defect, live evidence, root cause, fix shape, TDD evidence) is the section BELOW this record.

**Independent review CONFIRMED:**
- Diff scope exactly `app/AppController.cpp` (+9, ONE functional line) + NEW `core/zero_frame_watchdog.hpp` (+219) + `docs/STATUS.md` + `tests/CMakeLists.txt` (+13) + NEW `tests/zero_frame_watchdog_test.cpp` (+354, 11 fake-clock tests) + `win32/capture/WgcCaptureSource.{hpp,cpp}` (+31/+406); NOTHING in `protocol/`, `remote-windows-client/`, `core/capture_crop.hpp`, `win32/windows/`, `win32/catalog/`, `core/capture_session_manager.*` (the manager was NOT edited — the existing public `onSourceError` seam was sufficient).
- **AppController wiring adjudication (flagged by the fix child): APPROVED.** Verified the member-construction-order claim: `win32::WgcCaptureSource capture_source` is declared at `app/AppController.cpp:1277` BEFORE `core::CaptureSessionManager capture_mgr` at :1297 (both in runGui's `#ifdef _WIN32` block), so reverse scope destruction destroys the manager FIRST — without the explicit stop, a late escalation worker could call `consumer->onSourceError` into a dying manager. The single functional line `capture_source.stopEscalationWorker()` sits at :1619 inside run()'s explicit teardown block, before the scope destroys either object; `~WgcCaptureSource` runs the same call first as a standalone-use backstop. The 9 added lines are one functional statement + explanatory comment — minimal and correct.
- Adapter hard-rule review (changed hunks of `WgcCaptureSource.cpp`): the DEDICATED escalation worker (spawned in the ctor, never the cadence/dispatch worker) EXECUTES; the cadence thread only DECIDES (`watchdogTick`) and hands off via a bounded deque (`kMaxPendingEscalations`=16, non-blocking push, overflow logged + dropped); the stage latch bounds enqueues to <=2/window/session; zero-work when arrived>=1 or the cadence is paused (one atomic load / bool); skips invisible/iconic/paused windows; all timers monotonic (`steady_clock` via `monotonicUs`); `watchdog_mu` is never nested with `impl_->mu` and never held across a Win32 call or the consumer call (`impl_->mu` released before `consumer->onSourceError` — WgcCaptureSource.cpp:1089-1105); stage-1 re-validates HWND+arrivals under `impl_->mu` then releases before IsWindow/ShowWindow/SetForegroundWindow (IsIconic-gated SW_RESTORE, 2 attempts 200 ms apart); the give-up path kills nothing (final census only, session kept); census lines carry the registry UUID window_id + structured fields only — NEVER window titles.
- Stage-2 claim VERIFIED in `core/capture_session_manager.cpp`: `SourceClosed` (:1384) is the ONLY error token that triggers the bounded coalesced recreate (attempt check `recreate_attempts < cfg.max_recreate_attempts` at :1412, coalesce window via `recreate_coalesce_ms`); `SourceUnavailable` (:1426) ends the session WITHOUT retry; `max_recreate_attempts = 3` at `core/capture_session_manager.hpp:128`. The internal retire inside `startSurface` (WgcCaptureSource.cpp:1410-1418, `requestStop()` — NOT the public `stopSurface`) confirms the watchdog state SURVIVES the stage-2 refresh; the public `stopSurface` erases it (re-share re-arms).
- **RED independently re-confirmed** at stub `529833a73450054c175d9487b3dfc0ec8064b557` (decision body = `return kNone`): 6/11 FAILED — the SAME six tests as the fix record (ctest #427 Stage1FiresExactlyAtTheFirstThreshold, #428 Stage2FiresAfterTheSecondBoundedWindow, #429 GiveUpFiresOnceAndNeverReArms, #434 CloakedStateIsCensusOnlyNeverGates, #435 NoSpinUnderAnInstantlyReturningSeam, #436 StalledClockCannotCascadeStages); the 5 skip/pin tests pass under the stub by construction. Verbatim sample: `zero_frame_watchdog_test.cpp:91: Failure / Expected equality of these values: / decideZeroFrameWatchdog(st, f, cfg) / Which is: 4-byte object <00-00 00-00> / ZeroFrameWatchdogAction::kReActivate / Which is: 4-byte object <01-00 00-00>`. Restored -> 11/11 GREEN.
- Mac suite: **473/473 passed** at the branch head `5976aaf96a1c4774d629942bb67b86789ab68d04` AND at the merged main head (baseline 462 + 11 new `zero_frame_watchdog_test`).
- Protocol sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` UNCHANGED (verified at the branch head; the diff touches no `protocol/` or client file).
- **PC/Win32 runner verification: NOT RUN** — the Win32 app targets do not compile on macOS (house rule), so the `WgcCaptureSource` adapter has NO compile gate yet; the Windows runner is its compile gate. Pending the BATCHED PC deploy + live re-gate cycle, which covers: THIS fix + FIX-CLOSEAPP-WAIT (merged @ `3cd33c1ceeacbb2e4154858516f1076fcbb980a2`, record `8724ea555526464f6aacb7d8cf10a748e247cd7f`) + the packaged-app process-lineage attribution fix (since merged FF @ `5d28a39ff04393af4dc03eb1c4e7d4ee9da9e572`, record above). The PC was not touched in this task.
- **Pending live re-gate signature (two-outcome, EITHER is informative):** (a) `arrived>=1` within seconds with the watchdog escalation logged (`[wgc] zero_frame_watchdog action=re_activate ...` + `[wgc] zero_frame_escalation stage=1 attempt=... foreground=...`), proving the escalation recovers the class live; OR (b) the give-up census proving a still-zero window with cloak state (`[wgc] zero_frame_watchdog action=give_up ... cloaked=... visible=... iconic=...` final census at ~45 s), settling the re-cloak question. **RESOLVED 2026-12-13 by the LIVE-REGATE-BATTERY-2026-12-13 record at the top of this file:** outcome (b) — full bounded sequence to give_up at ~45s, final census `cloaked=false visible=true iconic=false` arrived=0 (not a cloak/state issue; the UWP/XAML static-composition class); PASS.

## FIX-UWP-ZERO-FRAME-WATCHDOG — zero-frame watchdog for background-launched UWP/XAML windows (arrived=0): bounded two-stage escalation + cloak census — FIX child, branch `agent/H-MEDIA/UWP-ZERO-FRAME-WATCHDOG` (base `8724ea555526464f6aacb7d8cf10a748e247cd7f`, RED `529833a73450054c175d9487b3dfc0ec8064b557`, fix `d26657d1fe4f924580096222dc723368a6e8093f`, MERGED (FF) @ `5976aaf96a1c4774d629942bb67b86789ab68d04` via INTEGRATION, 2026-12-13)

**Defect (live evidence, 2026-12-13 DIAG battery, stock Win11 25H2 build 26200, image `877ce24`; full transcript `~/.hermes/cache/delegation/live/deleg_74232e89/task-0.log`):**
- Background-launched UWP/XAML windows (Calculator via `ActivateApplication` AO_NONE) delivered ZERO WGC frames despite a healthy capture session: `share_ok` fired, `[wgc] start` logged, the cadence thread ticked (~30-60 frame_req/s), yet `arrived` stayed 0 for 90+ s.
- Host log verbatim (`[wgc] stop` lines): window `67461b5e` `err=none size=1024x800 arrived=0 wait_ok=0 null=0 size_skip=0 qi_fail=0 copy_fail=0 emitted=0 handler_err=0 frame_req=5587`; window `541e31af` `arrived=0 ... frame_req=7734`; window `f0e451de` `arrived=4 ... frame_req=6713` (its 4 frames arrived ~20.5 s after announce, coincident with a 21 s startup stall).
- CONTROLS: non-UWP targets in the same build/run delivered `arrived=55539` and `arrived=12965` frames — WGC infra, frame pool, encoder all work; the failure is UWP/XAML-specific.
- The merged cloak fix executed correctly for all three windows (`window.uncloak` results: still_cloaked / uncloaked / already_composited) and `DWMWA_CLOAKED` at `[wgc] start` does NOT predict delivery on this build (evidence inverted: the still-cloaked window delivered 4 frames; the un-cloaked ones delivered 0).

**Root cause (DIAG verdict, medium confidence — the exact OS-level trigger is UNPROVEN):** the UWP delivery model (initial composite + in-process content change only; cross-process `RedrawWindow` invalidation is a documented no-op for UWP/XAML) meets a background-launched UWP window that never produces a capturable composite; production has no mechanism to force the initial composite. The existing null-frame path (`kNullFrameThreshold=30`) CANNOT catch this class: it runs INSIDE the `FrameArrived` handler, and a window that never delivers never fires the handler. So the fix is a class-immune watchdog + census instrumentation, NOT a guess at one trigger.

**Fix shape (H-MEDIA; portable decision + thin win32 adapter):**
- NEW portable decision component `core/zero_frame_watchdog.hpp` (house pattern cf. `core/power_privilege_decision.hpp`): raw facts in (injected monotonic clock, WGC arrival/request counters, `IsWindowVisible` / `IsIconic` / `DWMWA_CLOAKED`), typed action out — `kReActivate` / `kRefreshSession` / `kGiveUp` (terminal, never re-arm). Fake-clock testable on any host; the Win32 adapter is a thin raw-fact collector + actor.
- **Threshold justification (15 s first, two bounded 15 s stage windows):** healthy delivery starts within ~one frame interval (30 fps cadence = 33 ms; probe-verified first frame at 26 ms; the live non-UWP controls streamed 55539/12965 frames with no stall) — 15 s is ~450x the healthy first-frame time. The only observed legitimate stall is the ~20.5 s first-frame delay (run 1): at 15 s that window receives exactly ONE harmless stage-1 re-activation, and its 20.5 s arrival DISARMS the watchdog (`arrived>=1`) before the 30 s stage-2 deadline — a healthy-but-slow window never reaches a session refresh. True zero (run 2: 90+ s) completes the full sequence by 45 s (stage 1 @15 s, stage 2 @30 s, final census @45 s). The lower end of the sanctioned 8-15 s range (e.g. 8 s) would increase false-positive pressure on the 20.5 s stall (stage 2 at 16 s would refresh a surface about to deliver); the upper end would push detection toward the 90 s observation. House family: the manager's `encoder_stall_watchdog_ms` default is 10 s.
- **Thread placement (deliberate):** the CADENCE thread DECIDES (`watchdogTick` — per-surface, alive for the whole surface lifetime, NOT a WGC callback thread; the frame handler only bumps atomics; zero-work when `arrived>=1` — one atomic load). A DEDICATED escalation worker EXECUTES (`ShowWindow`/`SetForegroundWindow`/`AttachThreadInput` cross threads and can block on a hung owner — the wedge class — so they never run on the cadence thread; in-repo precedent: the app layer's un-cloak worker, "Called ONLY from the app layer's dedicated un-cloak worker — never the dispatch worker"). Hand-off is a bounded queue + cv notify (non-blocking push; overflow logged + dropped — the stage latch bounds enqueues to <=2 per window per session, so the bound only bites with many simultaneous zero-frame windows).
- **Stage 1** = stronger re-activation: `escalateForeground` (file-local copy of the un-cloak precedent's `SetForegroundWindow` -> `AttachThreadInput` foreground-lock escalation; `IsIconic`-gated `SW_RESTORE` — never un-maximize a user's window). NOT the activation manager: `win32/catalog/Win32Launcher.cpp` uses `IApplicationActivationManager::ActivateApplication(aumid, nullptr, AO_NONE, &pid)` exactly once at launch ("the activation surface is exactly 'launch this catalog app'"); re-activation through the shell would need an HWND->AUMID map the capture adapter does not have and would widen that documented surface. The foreground transition IS the activation signal that gives a background UWP window the reason to produce its first composite (DWM composites a foregrounded window — the mechanism the cloak fix relies on). Graceful-only: no force-kill, no window destruction, no process manipulation. Bounded: 2 attempts, 200 ms apart, on the dedicated worker only.
- **Stage 2** = capture-session refresh through the EXISTING bounded recycle path: `IFrameConsumer::onSourceError(window_id, SourceClosed)` -> the manager's coalesced recreate (bounded by `max_recreate_attempts`=3 + `recreate_coalesce_ms` + the bounded worker joins / leak model). NO hand-rolled teardown; NO `core/capture_session_manager` edit (the existing public seam was sufficient). After two failed escalations: give up, log the final census, KEEP the session (honest degradation, nothing killed).
- **State lifecycle:** the per-window state machine is SINGLE-THREADED BY DESIGN (the cadence thread is its sole driver; `watchdog_mu` only guards the map structure, never held across a Win32 call or the consumer call). The state SURVIVES the stage-2 refresh (the internal retire inside `startSurface` does not re-arm the sequence through the refresh it triggered) and is erased by the public `stopSurface` (a future re-share / geometry-driven restart is a NEW session: re-arm). Skips: `arrived>=1` (never escalate a delivering window), invisible, iconic (minimized — re-foregrounding would steal focus for an expected zero), paused cadence (fps==0 = explicit client pause: zero frames is the CONFIGURED state). The cloak state is CENSUS-ONLY (never gates the decision — the live evidence inverted the correlation).
- **Census log** (on every firing tick AND at give-up; structured fields only — the registry UUID `window_id`, NEVER window titles): `[wgc] zero_frame_watchdog window_id=<uuid> action=<re_activate|refresh_session|give_up> stage=<0-3> arrived=<n> frame_req=<n> elapsed_ms=<n> cloaked=<true|false> visible=<true|false> iconic=<true|false> ts_us=<n>`. Stage execution lines: `[wgc] zero_frame_escalation window_id=<uuid> stage=1 attempt=<n> foreground=ok|failed` / `stage=2 refresh=requested via=source_closed_bounded_recreate reason=zero_frames`. At most 3 census lines per window per capture session (the decision latches each stage). This settles the re-cloak question live on the next run.
- The existing un-cloak worker is UNTOUCHED (it executed correctly; the watchdog complements it). The crop path is untouched. `protocol/` and `remote-windows-client/` byte-untouched (proto sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` verified before and after). No new external dependencies.

**Wiring (minimal, flagged for integrator adjudication):** `app/AppController.cpp` — ONE line: `capture_source.stopEscalationWorker()` in `run()`'s explicit teardown, BEFORE the capture manager is destroyed by scope teardown (`capture_mgr` at :1297 is destroyed BEFORE `capture_source` at :1277 — reverse construction order), so a stage-2 escalation can never call into a dying consumer. `~WgcCaptureSource` runs the same call as a standalone-use backstop.

**TDD evidence (RED — decision body stubbed to the pre-fix no-escalation behavior = the reverted fix hunk, verbatim; suite committed against the stub, fix commit restores the body):**
```
[ RUN      ] ZeroFrameWatchdog.Stage1FiresExactlyAtTheFirstThreshold
zero_frame_watchdog_test.cpp:91: Failure
Expected equality of these values:
  decideZeroFrameWatchdog(st, f, cfg)
    Which is: 4-byte object <00-00 00-00>
  ZeroFrameWatchdogAction::kReActivate
    Which is: 4-byte object <01-00 00-00>
zero_frame_watchdog_test.cpp:92: Failure
Expected equality of these values:
  st.stage
    Which is: '\0'
  kZeroFrameStageReActivated
    Which is: '\x1' (1)
[  FAILED  ] ZeroFrameWatchdog.Stage1FiresExactlyAtTheFirstThreshold (0 ms)
...
45% tests passed, 6 tests failed out of 11
The following tests FAILED:
	427 - ZeroFrameWatchdog.Stage1FiresExactlyAtTheFirstThreshold (Failed)
	428 - ZeroFrameWatchdog.Stage2FiresAfterTheSecondBoundedWindow (Failed)
	429 - ZeroFrameWatchdog.GiveUpFiresOnceAndNeverReArms (Failed)
	434 - ZeroFrameWatchdog.CloakedStateIsCensusOnlyNeverGates (Failed)
	435 - ZeroFrameWatchdog.NoSpinUnderAnInstantlyReturningSeam (Failed)
	436 - ZeroFrameWatchdog.StalledClockCannotCascadeStages (Failed)
```
(The 5 skip/pin tests — arrivals>=1 never escalates, invisible/iconic/paused-cadence skipped, default config pins 15 s+15 s — pass under the stub by construction: the pre-fix behavior is "do nothing".) Fix restored -> `zero_frame_watchdog_test` GREEN 11/11.

**Suites (Mac, 2026-12-13):** `cmake --build remote-windows-host/build -j` clean; `ctest --test-dir remote-windows-host/build --output-on-failure`: **473/473 passed, 0 failed** at the branch head (462 baseline + 11 new `zero_frame_watchdog_test`). **PC/Win32 runner verification: NOT RUN** — the Win32 app targets do not compile on macOS (the Windows runner is the compile gate for the adapter) and the PC runner was deliberately NOT touched (the live host PID must not be disturbed); pending the BATCHED PC deploy + live re-gate cycle.

**Pending live re-gate (PENDING):** fresh Calculator launch (background, `ActivateApplication` AO_NONE) shows ONE of: (a) `arrived>=1` within seconds with the watchdog escalation logged (`zero_frame_watchdog action=re_activate ...` + `zero_frame_escalation stage=1 attempt=... foreground=...`), OR (b) the census proving a still-zero window with cloak state (`zero_frame_watchdog action=give_up ... cloaked=... visible=...` final census at ~45 s) — EITHER outcome is informative: (a) proves the escalation recovers the class live; (b) settles the re-cloak question with a full census transcript. Marked **PENDING** — the PC runner was not touched in this task. **RESOLVED 2026-12-13 by the LIVE-REGATE-BATTERY-2026-12-13 record at the top of this file:** outcome (b) observed — give_up census `cloaked=false visible=true iconic=false`; the class is fully instrumented; PASS.

## FIX-CLOSEAPP-WAIT — INTEGRATION MERGE RECORD: MERGED (FF) @ `3cd33c1ceeacbb2e4154858516f1076fcbb980a2` (2026-12-13)

**MERGED (FF) to main @ `3cd33c1ceeacbb2e4154858516f1076fcbb980a2`** (base `877ce24faa525b4a62655092158f45474d6e8792`) — independent INTEGRATION review + re-verification; branch head == merged head (fast-forward, no merge commit). The fix record (defect, live evidence, root cause, TDD evidence) is the section BELOW this record.

**Independent review CONFIRMED:** the process-exit wait is a bounded polling loop (slices of `exit_poll_interval_ms`=200 up to `exit_wait_budget_ms`=4000, early exit at the first observed `Exited`) bounded by BOTH the wall-clock budget AND the call count (ceil(budget/interval)=20 slices max, each <= 200 ms — an instantly-returning seam cannot spin); a zero-budget/zero-interval config degenerates to the legacy single check-once `waitExit(0)`; a genuinely stuck process is still refused after the full budget (honest `close_refused`); no force-kill anywhere (graceful-only v1 preserved); wire schema and error codes untouched — `protocol/` byte-identical, proto sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` verified before and after; structured logs only, no window titles; diff scope exactly `core/app_close_service.{hpp,cpp}` + `tests/app_close_service_test.cpp` + `docs/STATUS.md` (nothing in protocol/, remote-windows-client/, win32/, app/); `AppController.cpp` constructs the service with the default `Config`, so the new defaults apply automatically with no app-layer edit. The two updated legacy tests were reviewed critically: `CloseRefusedWhenProcessSurvivesTheWait` still asserts the `close_refused` OUTCOME (only the single-call shape assertion relaxed), and `CloseWaitBudgetIsNeverExceeded` keeps the window-decision `close_wait_ms`=300 assertion while pinning the new one-slice accounting (200 ms, early exit) — intent preserved, the stuck-process bound strengthened in `StuckProcessIsRefusedAfterBoundedPolling` (<= 20 calls, each <= 200 ms, total <= 4000 ms).

**RED independently re-confirmed (house standard):** the two core files reverted to the pre-fix base (tests kept — deterministic `TimedExitProcessWaiter` fake, 0 ms real time), rebuild, the three new tests filtered: **3 FAILED** with values identical to the fix record's verbatim evidence (`r.ok=false` at 1.2 s virtual exit; `timeouts.size()` 1 vs 6; `waited_ms` 300 vs 600; slice 300 vs 200 cap) — the live false-negative shape reproduced exactly. Fix restored -> `app_close_service_test` GREEN 25/25.

**Suites (Mac, 2026-12-13):** `cmake --build remote-windows-host/build -j` clean; `ctest --test-dir remote-windows-host/build --output-on-failure`: **462/462 passed, 0 failed** at the branch head AND again at the merged main head (459 baseline + 3 new). **PC/Win32 runner verification: NOT RUN** — the Win32 app targets do not compile on macOS and the PC runner was deliberately NOT touched in this integration (the live host PID 9220 must not be disturbed); it is pending the BATCHED PC deploy + live re-gate cycle, which will cover this fix together with two more host fixes (both since merged: FIX-UWP-ZERO-FRAME-WATCHDOG @ `5976aaf96a1c4774d629942bb67b86789ab68d04` and FIX-PACKAGED-LINEAGE-ATTRIBUTION @ `5d28a39ff04393af4dc03eb1c4e7d4ee9da9e572`) in one deploy/re-gate pass.

**Known caveat for the live re-gate:** if a future live re-gate still shows a ~380 ms `close_refused`, it comes from the window-DECISION path (`requestClose` at `close_wait_ms`=300 — the window still alive at +300 ms), which this fix intentionally does not touch; the exit-wait path fixed here only decides AFTER the window closed.

## FIX-CLOSEAPP-WAIT — close_app false negative on slow (UWP-class) process exit: bounded polling exit wait — FIX child, branch `agent/H-APPS/FIX-CLOSEAPP-WAIT` (base `877ce24faa525b4a62655092158f45474d6e8792`, MERGED (FF) @ `3cd33c1ceeacbb2e4154858516f1076fcbb980a2` via INTEGRATION, 2026-12-13)

**Defect (live evidence, 2026-12-13 E2E battery, stock Win11 25H2, image `877ce24`):**
- `close_app` for packaged Calculator returned `CLOSE_APP_RESULT error_code=close_refused ok=0 safe_message 'The application did not close within the expected time'` in ~380-390 ms in BOTH live runs.
- Host log verbatim: `2026-12-13T04:30:11Z INFO event=session.close_app app_id=app-887e15b0dbc5d2a6 state=failed result=close_refused`.
- The close ACTUALLY SUCCEEDED: `WINDOW_REMOVE reason=closed` at +2.3 s and +2.7 s after the refusal, `APP_STATUS state=closed`, the CalculatorApp process exit verified by tasklist, teardown clean (`[wgc] stop err=none`, `unshare_queued remove_reason=closed`, `window_released`), and a second launch worked without restarting the host.

**Root cause (code-traced by the 2026-12-13 DIAG child):** `AppCloseService::Config::close_wait_ms` defaults to 300 (ms) and the process-exit wait was a single `IProcessWaiter::waitExit` call spending only the close-wait REMAINDER (~300 ms), while UWP/packaged apps take ~2-3 s to exit after WM_CLOSE. The exit wait expired before the app exited → false-negative `close_refused`. The ~381-390 ms round trip matches the 300 ms wait plus overhead exactly.

**Fix (host-internal, core-only; H-APPS owns `core/app_close_service`):** the process-exit wait is now a BOUNDED POLLING loop — short slices (`Config::exit_poll_interval_ms`, default 200 ms) up to a bounded total budget (`Config::exit_wait_budget_ms`, default 4000 ms — covers the observed 2-3 s UWP exit latency with >= ~1.2 s margin; 3000 was too tight against the observed worst case, 5000 would lengthen the honest-failure block for no observed benefit). Success returns as soon as the process exit is observed (early exit — a typical close never pays the full budget). Every bound preserved: each seam call is capped at one slice (the seam contract "return within timeout_ms" holds per call); the loop is bounded by BOTH the wall-clock budget AND the call count (ceil(budget/interval) >= 1), so an instantly-returning seam cannot spin; an unobserved exit is NEVER ok; a process genuinely still alive after the full budget still reports `close_refused` (honest failure). No force-kill added (v1 graceful-only by design; the plan forbids force-closing applications). Wire schema and error codes unchanged — `protocol/` byte-identical (proto sha256 `48d844c6` before and after). No app-layer edit needed: `AppController` constructs the service with the default `Config`, so the new defaults apply automatically. The window-decision path (`requestClose`, `close_wait_ms`) is intentionally unchanged.

**TDD evidence (RED — fix hunk reverted, verbatim):** new tests use the default `Config` only, so they compile against the reverted fix hunk (a test failure, not a compile error):
```
[ RUN      ] AppCloseService.ProcessExitingAfterLegacyWaitStillSucceeds
app_close_service_test.cpp:533: Failure
Value of: r.ok
  Actual: false
Expected: true
app_close_service_test.cpp:539: Failure
Expected equality of these values:
  timed.timeouts.size()
    Which is: 1
  6u
    Which is: 6
[  FAILED  ] AppCloseService.ProcessExitingAfterLegacyWaitStillSucceeds (0 ms)
[ RUN      ] AppCloseService.EarlyExitReturnsPromptlyWithoutDrainingBudget
app_close_service_test.cpp:558: Failure
Value of: r.ok
  Actual: false
Expected: true
app_close_service_test.cpp:564: Failure
Expected equality of these values:
  timed.waited_ms
    Which is: 300
  600u
    Which is: 600
[  FAILED  ] AppCloseService.EarlyExitReturnsPromptlyWithoutDrainingBudget (0 ms)
[ RUN      ] AppCloseService.StuckProcessIsRefusedAfterBoundedPolling
app_close_service_test.cpp:588: Failure
Expected: (w.timeout_ms) <= (200u), actual: 300 vs 200
[  FAILED  ] AppCloseService.StuckProcessIsRefusedAfterBoundedPolling (0 ms)
[==========] 3 tests from 1 test suite ran. (0 ms total)
[  PASSED  ] 0 tests.
[  FAILED  ] 3 tests
```
Pre-fix the single ~300 ms wait expires before a 1.2 s virtual exit → the live false-negative shape (`r.ok=false`/`close_refused` despite a successful close). Fix restored → suite green.

**Suite (Mac, 2026-12-13):** `cmake --build remote-windows-host/build -j` clean; `ctest --test-dir remote-windows-host/build --output-on-failure`: **462/462 passed, 0 failed** (459 baseline + 3 new; `app_close_service_test` 25/25). Two existing tests that pinned the legacy single-wait shape were updated to the new bounded-polling accounting (`CloseRefusedWhenProcessSurvivesTheWait`, `CloseWaitBudgetIsNeverExceeded`) — their refusal/budget intent is preserved and strengthened. Win32 app targets NOT RUN (do not compile on macOS; the diff touches no win32/ files — the fix is portable core).

**Pending follow-up:** the live re-gate — `close_app` succeeding on packaged Calculator within the wait (no host restart) — is a pending follow-up for the batched live gate after integration. Caveat: if any part of the live refusal came from the window-DECISION path (window still alive at +300 ms → `requestClose` Refused before the exit wait starts), this fix does not change that path by design; the re-gate will confirm. **RESOLVED 2026-12-13 by the LIVE-REGATE-BATTERY-2026-12-13 record at the top of this file:** the caveat case occurred — `close_refused` at 345ms from the window-DECISION path (`requestClose` at `close_wait_ms`=300), the fix's exit-wait not reached (Refused early-returns before it); end-to-end close lifecycle (WINDOW_REMOVE reason=closed + process exit + relaunch w/o restart) verified; PARTIAL.

## HI-BOX-WGC-CLOAK-FIX — INTEGRATION MERGE RECORD: MERGED (FF) @ `85e76af5f6b95d86760fdc1b492ec3ea25045109` (2026-12-11)

**MERGED (FF) to main @ `85e76af5f6b95d86760fdc1b492ec3ea25045109`** — independent INTEGRATION review +
re-verification; branch head == merged head (fast-forward, no merge commit).
The fix record (root cause, the 4-commit fix, TDD evidence, ownership
adjudication, host-level frame evidence) is the section BELOW this record.

**Independent review (diff-verified, not self-reported):**
- 3-pass COMPOSITED-preferred anchor selection CONFIRMED: pass 0 =
  visible+!minimized+!cloaked, pass 1 = the V3 visible preference (a cloaked
  candidate still beats no anchor), pass 2 = the hidden/cloaked-only fallback
  PRESERVED — the fix can never anchor-less a session that had a candidate.
  `correlateWithSession`/`hasVisibleAnchorCandidate` skip cloaked candidates
  while a composited one is tracked; `reanchorHiddenSessionAnchors` moves a
  CLOAKED anchor onto a composited candidate (candidates must be composited).
- `uncloak()` CONFIRMED: bounded 3 attempts x 200 ms; `SW_RESTORE` is
  IsIconic-gated (a maximized window is NEVER un-maximized); reuses the
  file-local `setForeground` (SetForegroundWindow -> AttachThreadInput
  escalation = the bringToFront pattern); the cloak is re-checked between
  attempts and after the last; typed `UncloakOutcome`; deliberately NOT on
  the portable `IWindowControl` seam.
- The un-cloak worker is a DEDICATED thread (`ProductionWindowSink`); the
  dispatch worker only ENQUEUES (cross-thread ShowWindow/SetForegroundWindow
  is the wedge class); queue cap 64 drop-when-full; level-triggered
  convergence via the next Reannounce / gate re-assert; the un-cloak is
  enqueued BEFORE the share attempt.
- Cloak state is INTERNAL-ONLY: `NativeWindowInfo`/`WindowRecord` fields
  only; no wire field, no seq, silent merge (a cloak transition never emits
  an Update). `remote-windows-host/protocol/` + `remote-windows-client/` are
  BYTE-UNTOUCHED (0-byte diff; proto sha256 identical at main and branch;
  VERSION 0.2.0 unchanged; no test vectors) — no CONTRACT change.
- The `[wgc]` start-line `cloaked=` field is ADDITIVE-ONLY (appended to the
  existing diagLog extra string; zero capture behavior change; dwmapi was
  already linked for `rwh_win32_capture` at main — verified).
- No secrets; structured logs only (`window.uncloak` = hwnd token + stable
  outcome token; `cloaked=` on `window.announced` + `capture.anchor` — rule
  9, never window contents). No new external deps (dwmapi added to
  `rwh_win32_windows` only — in-box SDK import lib, cf. user32).
- Ownership: cross-owner (core/ + app/ = H-FOUND, win32/windows/ =
  H-WINDOWS, one additive H-MEDIA log line) — user-authorized; rationale in
  the fix record + the commit messages.
- Minor non-blocking notes: the `stopDispatch()` comment says pending
  un-cloaks are "discarded" but the worker actually DRAINS the queue after
  the stop flag (safe behavior, comment drift); the two new Win32DwmCloak
  files lack a trailing newline (cosmetic).

**Independent re-verification (2026-12-11):**
- **RED re-confirmed** (Mac, selection-logic flip reverted, seam kept):
  exactly 3 `AppSessionCloak` tests FAIL —
  `AnchorSessionPrimaryWindowPrefersCompositedCandidate`,
  `CloakedCandidateDoesNotClaimAnchorWhenCompositedTracked`,
  `ReanchorMovesCloakedAnchorToCompositedCandidate`; the fallback pin
  (`CloakedOnlyWindowStillAnchorsFallbackPreserved`) + the seam test
  (`WindowRecordCloak`) pass, as designed. Restored -> GREEN
  (`window_registry_test` 53/53). Recompile evidence present (Building CXX
  object window_registry.cpp + relink).
- **Mac ctest: 459/459 at the branch head AND 459/459 at the merged head**
  (0 failed, 0 skipped, ~22 s; includes the 5 new core cloak tests).
- **PC full suite at the branch head (= merged code head)**, isolated
  git-archive build (`C:\rwh\cloakfix-int-build`, fresh dir per the mtime
  trap; runner checkout, `C:\rwh\build`, and the live host PID 16644
  untouched; session 0, `ctest --timeout 300`): **525 tests, 0 failed,
  6 skipped, ctest_exit=0** — the 6 skips are exactly the consent-gated
  session-0 WGC tests (`WgcCapture.HermeticConsentGatedPipeline`,
  `WgcCaptureCadence.ProductionCadenceDrivesFrames`,
  `WgcCaptureH264.LiveWgcEncodeToH264`,
  `WgcCaptureH264.LiveWgcEncodeToMediaChannel`,
  `SustainedDelivery.SoftwareEncoderSustainsEncodingAndDelivery`,
  `MediaE2E.RealWindowToH264OverMediaChannel`); no other skip or failure.
  Recompile evidence: every changed TU shows a `Building CXX object` line
  (window_registry, Win32DwmCloak [new], Win32WindowControl,
  Win32WindowSource, WgcCaptureSource, AppController, both test TUs) +
  `Linking CXX executable rwh-host.exe` (fresh 237-target build).
- Changed-area, all PASS on the PC: `WindowRecordCloak` (1),
  `AppSessionCloak` (4), `UncloakTest` (1, Win32-only — run on the PC,
  NEVER a Mac PASS), `WindowRegistryLifecycle` (11).
- 525 = the prior 519 + 5 core cloak tests + `UncloakTest` (consistent with
  the fix record).

**Known verification gap for the live E2E gate (noted, NOT a merge
blocker):** the content-change frame AFTER a UIA-verified change is
UNPROVEN in the headless probe (UIA `QueryInterface(IInvokeProvider)` ->
E_NOINTERFACE on all 31 Calculator buttons; synthetic SendInput/keybd_event
does not reach the UWP XAML input logic in that context — probe-environment
artifacts, documented with exact evidence in the fix record below). The
production content-change path (genuine client input) is unaffected; the
LIVE E2E gate (real client + cua-driver, a later child) must prove the
content-change leg.

**Risks / follow-ups:** the un-cloak worker join in `stopDispatch()` is
unbounded-by-design (consistent with the dispatch worker's join; the
uncloak call itself is bounded 3 x 200 ms + the Win32 calls); a
`StillCloaked` outcome is logged (`window.uncloak result=still_cloaked`)
and level-triggered convergence retries on the next gate re-assert. NO
deploy and NO E2E gate run by the integration child — separate children
follow. All PC isolated-build artifacts deleted after the run.

## HI-BOX-WGC-CLOAK-FIX — the anchor no longer binds the session to a DWM-CLOAKED (non-composited) window; cloaked share targets are un-cloaked on the share path — MERGED (FF) to main @ `85e76af5f6b95d86760fdc1b492ec3ea25045109` — see the integration merge record above

**Defect (live, 2026-12-11):** a remotely-launched window was anchored
cloaked; WGC delivered 0 frames for 31 min (`arrived=0`, blank video).
Root cause (code-confirmed + session-1 probes): a DWM-cloaked window
(`DWMWA_CLOAKED != 0`) reports `IsWindowVisible=TRUE` but is NOT
composited — WGC delivers nothing against it. The registry derived
visibility SOLELY from `IsWindowVisible` (no cloak check anywhere in
`win32/` or `core/` — grep-confirmed: only comments in
`WgcCaptureSource.hpp:21`/`.cpp:14` noting the dead DWM window-id
path), and `WindowRegistry::anchorSessionPrimaryWindow` filtered only
on visible/minimized. Fresh NON-cloaked windows ALWAYS deliver the
initial composite (settle=1; `create_for_window`/`d3d11_create`/
`dxgi_to_wgc_device` all `hr=0x00000000`, consent=4), so a
visible+composited window cannot yield arrived=0 — the anchored
window's cloak state is the differentiator (both runs postdate the
2026-12-11 09:36 power cycle, so the reboot is NOT the differentiator;
D3D11 hardware path functional, NOT causal; `worker_parked` benign;
Windows Update out of scope per user directive and not implicated —
build 26300 UBR 10075 unchanged across both runs). UWP cadence
constraint honored: cross-process cadence does NOT drive UWP/XAML
frame delivery (property, not a bug — production `kCadenceRedrawFlags`
byte-identical across `b8ae905`/`c519201`); the fix makes the initial
composite + content-change frames ARRIVE by ensuring compositing.

**Fix (4 commits on the branch + this doc):**

1. `2f68ea4` fix(core) — `core/window_registry.{hpp,cpp}`:
   `NativeWindowInfo`/`WindowRecord` carry the cloak state (INTERNAL —
   no wire field; the protocol never carries cloak, no version bump).
   `anchorSessionPrimaryWindow` is now a 3-pass COMPOSITED-preferred
   claim (composited -> the V3 visible preference -> hidden/cloaked-only
   fallback — anchoring something still beats not anchoring);
   `correlateWithSession` skips cloaked candidates while a composited
   one is tracked; `reanchorHiddenSessionAnchors` moves a CLOAKED
   anchor to a composited candidate (exactly as for a hidden one);
   `hasVisibleAnchorCandidate` means composited.
2. `708a207` feat(win32) — `win32/windows/Win32DwmCloak.{hpp,cpp}`
   (new): `DwmWindowIsCloaked` — the non-blocking `DWMWA_CLOAKED`
   attribute read (`DWMWA_CLOAKED` is DECLARED by this SDK's
   dwmapi.h — verified byte-level on the runner 2026-12-11); unknown
   reads false (the pre-fix semantics). `Win32WindowSource` rides the
   cloak state on EVERY sighting (`MakeFullInfo` + the SHOW/HIDE
   handler). `Win32WindowControl::uncloak`: bounded un-cloak (3
   attempts: restore-if-minimized + the documented foreground
   escalation; `SW_RESTORE` is IsIconic-gated so a maximized window is
   never un-maximized). Hermetic `UncloakTest` (the test's OWN window).
3. `39ff170` feat(app) — `app/AppController.cpp`: a dedicated un-cloak
   worker (bounded queue, 64, drop-when-full — level-triggered
   convergence via the next Reannounce / gate re-assert); the dispatch
   worker ENQUEUES a cloaked gate target BEFORE the share attempt (the
   session starts regardless; once DWM composites the window, the
   initial composite + content-change frames arrive); the Win32 calls
   run on the dedicated worker (never the dispatch worker — the wedge
   class). `window.uncloak` structured log (hwnd token + outcome token
   — no window contents, rule 9). `capture.anchor` + `window.announced`
   carry the cloak state; the anchor fallback predicate includes
   cloaked.
4. `9939f08` feat(win32) — H-MEDIA, additive log ONLY: the `[wgc]`
   start line carries `cloaked=true|false` (future zero-delivery runs
   are self-diagnosing). No capture behavior change; no new dependency
   (dwmapi already linked for `rwh_win32_capture`).

**TDD (seam-then-flip, Mac-testable core):** the cloak fields +
insert/merge/scan plumbing landed first as the seam; the
`AppSessionCloak` suite was RED against it (3 of 4 failing verbatim:
`AnchorSessionPrimaryWindowPrefersCompositedCandidate`,
`CloakedCandidateDoesNotClaimAnchorWhenCompositedTracked`,
`ReanchorMovesCloakedAnchorToCompositedCandidate`; the cloaked-only-
fallback pin `CloakedOnlyWindowStillAnchorsFallbackPreserved` passed)
— the selection logic then flipped GREEN (17/17 in `window_registry_test`;
full Mac ctest 459/459 at the core commit). Win32 targets: NOT RUN on
macOS by design (AGENTS.md) — compile + test gate is the Windows
runner.

**Ownership adjudication (cross-owner, user-authorized):** the change
spans `core/window_registry*` (H-FOUND), `win32/windows/` (H-WINDOWS),
`app/` (H-FOUND), and one additive H-MEDIA log line. The single-writer
rule normally forbids editing another owner's paths; the user explicitly
and repeatedly directed this fix ('iterate the fixes until everything is
fixed', 'a remote fix exists', 'do not stop until I ask'). Deliberate,
authorized, minimal, well-commented; NO protocol change (cloak never
crosses the wire — no version bump, no test vectors).

**Verification (2026-12-11, branch head `34b7a25`; host DESKTOP-PC,
Win11 26H2 build 26300 UBR 10075):**

*Tests.* Mac portable ctest **459/459 (100%)** at the branch head
(includes the 5 new core cloak tests). PC full suite in the ISOLATED
build (`C:\rwh\cloakfix-build`, fresh dir per the git-archive mtime
trap; session 0 via ssh; `ctest --timeout 300`): **525 tests, 0
failed, 6 skipped, `CTEST_EXIT=0`** — the 6 skips are the consent-gated
WGC capture tests (session-0 has no desktop/consent; honest skips, not
failures). 525 = the prior 519 + 5 new core tests + `UncloakTest`.
Changed-area, all PASS on the PC: `WindowRecordCloak.*` (1),
`AppSessionCloak.*` (4 — the RED-first suite, now GREEN),
`UncloakTest.MalformedTokensAndOwnWindowCompositedState` (Win32-only —
run on the PC, NEVER a Mac PASS per AGENTS.md), `WindowRegistryLifecycle.*`
(11). Win32 targets compiled + tested on the PC only (isolated build,
evidence: every changed TU shows a `Building CXX object` line +
`Linking CXX executable rwh-host.exe`). The runner checkout
(`C:\rwh\pc-coherence`), `C:\rwh\build`, and the live host (PID 16644,
image `c519201`) were NOT touched; all PC artifacts deleted after.

*Host-level frame evidence (session-1 probes via schtasks Interactive,
`probe_cloak`, isolated tree, never committed; structured logs only).*
- **Root cause caught LIVE:** a freshly-launched Calculator (the host's
  own `IApplicationActivationManager::ActivateApplication` flow) was
  **cloaked at first sighting** — `cloak_raw=2` with
  `IsWindowVisible=1` — exactly the population the anchor could wrongly
  bind; it composited (`cloak_raw=0`) ~163 ms later as the launch
  completed. A desktop census confirmed the cloaked-but-visible
  population is real and present (11 of 18 visible top-level windows
  cloaked: explorer.exe ×8 `cloak=1`, TextInputHost / SystemSettings /
  ApplicationFrameHost `cloak=2`).
- **Frames ARRIVE through the PRODUCTION pipeline via the fix's
  ShowWindow mechanism:** a minimize→restore re-composite (the exact
  `SW_RESTORE` + foreground-escalation path `uncloak()` drives) pushed
  a frame end-to-end — `arrived=1 → emitted=1 → consumer=1` (the
  `onCapturedFrame` sink fired), reproduced across **3 independent
  runs** (probe v3/v4/v5). The `[wgc] start` line carried the new
  `cloaked=` field; `stopSurface` reported `err=none`.
- **Static-window baseline (documented 26H2/26300 behavior, NOT a
  bug):** a FRESH WGC session on a STATIC composited window delivers 0
  frames — the initial composite passes before the session starts and
  cross-process cadence does not drive UWP frames (the UWP cadence
  constraint). The first frame the session delivers arrives on the
  first content change / re-composite — which is what the fix ensures
  by making the window composited. `uncloak()` on an already-composited
  window is a safe no-op (`already_composited`).

*Documented probe-environment limitations (NOT fix defects; recorded
with exact evidence so the integration child is not misled).* The
task's "frame after a UIA-verified content change" leg could not be
completed in the headless schtasks probe context: (1) **UIA Invoke** —
`GetCurrentPattern(UIA_InvokePatternId)` succeeds on all 31 Calculator
buttons but `QueryInterface(IInvokeProvider)` returns `E_NOINTERFACE`
(0x80004002) on every one — a UIA pattern-marshaling limitation of the
probe's MTA/headless context, not a capture or fix issue; (2)
**synthetic keystrokes** — `SendInput` + `keybd_event` with the target
re-verified foreground immediately before injection (`foreground=1`,
`sent=2`) inject but do not reach the UWP app's XAML input logic (no
display change, no frame) — input delivery does not traverse to the
interactive UWP window from this context. The production host's real
content-change path (genuine client input injection / the app's own UI)
is unaffected by these headless-probe artifacts. The exact
"stubbornly-cloaked → un-cloaked → frames" end-to-end was likewise not
directly observable: DWM cloak cannot be forced from outside, and a
natural launch composites within ~163 ms (transient); the
minimize→restore re-composite is the ShowWindow-mechanism proxy that
proves the delivery path.

## HI-BOX-SPARSE-STREAM-FLUSH — a sparse / 1-frame stream now emits its access unit IMMEDIATELY (low-latency encoder mode) — INTEGRATION MERGE RECORD: MERGED (FF) @ `2dd29f3cb9a33a7d4b04030671a54ad6f2570857` (2026-12-11)

**MERGED (FF) to main @ `2dd29f3cb9a33a7d4b04030671a54ad6f2570857`** —
fast-forward from base `3ea72134e46fd59a3f3aef8616ecf6ece1b5e8d7`
(== origin/main pre-merge; `git merge --ff-only`, no merge commit;
`git diff <branch>..main` empty). 2 commits: `562e09d` test(win32) the
RED sparse-stream contract tests (+130, pure addition), `2dd29f3`
fix(win32) low-latency encode (+49/−7 cpp, +4/−3 hpp, +96 this doc).
4 files, +279/−10: `win32/video/h264_encoder_mf.{cpp,hpp}`,
`tests/win32_h264_encoder_test.cpp`, `docs/STATUS.md`. The full technical
record (mechanism, probe table, author's TDD evidence) is the fix child's
entry below — this record adds the independent-review verdict +
integration re-verification.

**Independent review (INTEGRATION child — NOT the author; every claim
re-verified against the code and live runs, not the self-report):**

- (a) Minimalism: the functional delta is exactly THREE lines in
  `setupMft` — `attrs->SetUINT32(MF_LOW_LATENCY, TRUE)` + HRESULT capture
  + the one-line stderr mirror. All other hunks are comments (3 cpp hunks
  + 1 hpp hunk reviewed line-by-line; the `feed_count = sync ? 24 : 8`
  line is untouched context). CONFIRMED.
- (b) Ordering + every-candidate coverage: the attribute is set right
  after `MF_TRANSFORM_ASYNC_UNLOCK` (h264_encoder_mf.cpp:1177), far
  before `SetOutputType` (:1319) / `SetInputType` (:1379, :1402);
  `setupMft` is the single setup path for BOTH the per-candidate smoke
  (`tryCandidate`, :1546) and the adopted production MFT (`start()`,
  :1027) -> every candidate gets it. Live-verified: every candidate
  logged `low_latency candidate=<name> hr=00000000` before negotiation.
  CONFIRMED.
- (c) Structured logging only: the mirror emits MFT name + HRESULT only
  (`[h264-enc] low_latency candidate=%s hr=%08X`) — no secrets, no frame
  contents, no user data; consistent with the existing `[h264-enc]`
  mirror family. CONFIRMED.
- (d) Error path: best-effort — the HRESULT is logged but NOT fatal; an
  MFT that refuses the attribute keeps pre-fix behavior and the retained
  24-frame sync smoke envelope still covers its lookahead; the null-attrs
  guard is unchanged. No new failure mode. CONFIRMED.
- (e) Scope: `git diff --name-status` main..branch = exactly the 4 files
  above; `core/`, `protocol/`, `network/`, `app/` and the ENTIRE client
  tree byte-identical (empty diff); canonical proto sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  identical on main and branch — no contract drift, no interface-change
  request needed. CONFIRMED.
- (f) Doc-citation sweep: every hex token in the fix child's STATUS text
  resolves (`447584f`, `562e09d` via `git rev-parse --verify`;
  `b8ae905`/`eb6af25e` are deploy-image/session ids, not git SHAs); no
  37-40-hex tokens. CONFIRMED.
- (g) Test quality: the two new tests exercise the REAL MfH264Encoder
  against the REAL in-box MFT (no mocks), bounded pump-poll waits (no
  fixed-sleep assertions; the 800 ms idle gap is scenario setup), honest
  GTEST_SKIP when no encoder is available in the session context, and
  assert the §9.5 first-packet contract (keyframe + in-band SPS/PPS +
  IDR), source_seq pass-through, post-gap annex-B validity, and non-dead
  stop. Pure addition. CONFIRMED.

**Ownership adjudication:** the change lives in
`win32/video/h264_encoder_mf.{cpp,hpp}` — the coarse AGENTS.md table
assigns `remote-windows-host/win32/` to the "H-* module owner";
`git log --follow` on the file shows an unbroken `fix(video)`/H-MEDIA
encoder history. File-level ownership wins: H-MEDIA territory, no
cross-owner edit, no `core/` seam. ACCEPT.

**Independent RED reproduction (INTEGRATION child — isolated
git-archive tree `C:\rwh\sparse-int`, session 0, SHA256-verified
uploads, never the runner checkout nor `C:\rwh\build`):** the two encoder
files were reverted to pre-fix `562e09d` (git-archive tarballs) while the
branch-head tests were kept, then a FRESH isolated build (162 TUs
compiled, including the encoder TU from the reverted 89,168-byte source
with 0 `MF_LOW_LATENCY` occurrences). Verbatim RED:
`[h264-test] sparse_initial outputs=0 elapsed_ms=2028` +
`win32_h264_encoder_test.cpp(714): error: Value of: got / Actual: false /
Expected: true` + `a 1-frame (sparse) stream produced NO access unit
within 2000 ms (outputs=0, encoder: H264 Encoder MFT, firstError: )` +
`[  FAILED  ] H264EncoderMf.SparseSingleFrameEmitsPromptly (24351 ms)`;
resume test: line 750 `the initial frame of a sparse stream produced no
access unit within 2000 ms (encoder: H264 Encoder MFT, firstError: )` +
`[  FAILED  ] ...SparseResumeAfterIdleGapEmitsPromptly (24175 ms)`;
`0% tests passed, 2 tests failed out of 2` (ctest exit 8). Matches the
author's RED values (elapsed 2050/2028, same source lines). Restore +
forced-recompile build (git-archive tarballs carry commit-time mtimes —
ninja initially skipped the recompile with "no work to do"; fresh mtimes
forced, and the build log shows the encoder TU + test TU rebuilt and both
executables relinked) -> verbatim GREEN:
`[h264-enc] low_latency candidate=H264 Encoder MFT hr=00000000` (the real
MFT honored the attribute) + `[h264-test] sparse_initial outputs=1
elapsed_ms=55` + `[h264-test] sparse_resume before=1 after=2
elapsed_ms=63` + `[       OK ]` both + encoder suite `100% tests passed
out of 8` (the four pre-existing encode tests now 22.74/25.44/22.82/24.87
s each — the lookahead-removal side effect reproduces; `OnDemandKeyframe`
still passes).

**Suite results (INTEGRATION child, both re-verified independently):**
- Mac portable ctest, branch head: **454/454 (100%)** (21.65 s). Merged
  head (main @ `2dd29f3`, same tree): **454/454 (100%)** (22.28 s).
  Win32 targets **NOT RUN** on macOS (they do not compile there — by
  design; recorded NOT RUN, never PASS).
- PC full suite, branch head, isolated git-archive build (fresh
  configure + build): `99% tests passed, 1 tests failed out of 519`
  (real 212.85 s), 6 honest session-0 **SKIPPED** — NOT PASS (no desktop/
  consent in session 0): `WgcCapture.HermeticConsentGatedPipeline`,
  `WgcCaptureCadence.ProductionCadenceDrivesFrames`,
  `WgcCaptureH264.LiveWgcEncodeToH264`,
  `WgcCaptureH264.LiveWgcEncodeToMediaChannel`,
  `SustainedDelivery.SoftwareEncoderSustainsEncodingAndDelivery`,
  `MediaE2E.RealWindowToH264OverMediaChannel`. The two new sparse tests
  RAN and PASSED in session 0 (the in-box software encoder works
  headless).
- The 1 failure is a classified PRE-EXISTING FLAKE hit, NOT a regression
  (house rule applied): `MediaServerTest.ContinuousFeedMonotonicSeq-
  DeliversEveryFrame` failed once in the full run —
  `media_server_test.cpp(732): server.packetsSent() Which is: 9` vs
  `10u` (86 ms) while the client-side `readPacket` loop had received all
  10 packets (a stale server-side diagnostic-counter read — a member of
  the documented async-counter-race class). Isolated rerun: **5/5
  iterations PASSED**. Structurally unrelated to this diff:
  `media_server_test` compiles only the portable app-layer sources
  (`PairedKeyStore.cpp`, `LatestFrameStore.cpp` + the portable media
  stack) and links NO encoder code; the test is portable and passed in
  both Mac runs today. Recorded and routed to the existing
  async-counter-race root-cause class; not a merge blocker.

**PC hygiene:** live host PID 20128 (image `b8ae905`, session 1, ports
47987/47988) alive and UNDISTURBED before/after every phase (LISTENING +
both client ESTABLISHED connections intact); `C:\rwh\pc-coherence`
(`b8ae905`, clean) and `C:\rwh\build\rwh-host.exe` (13:21, 3,325,440 B)
untouched; nothing installed, no ConsentStore writes, no debugger, no
process killed; PC left ON. ALL integration artifacts deleted afterwards
(`C:\rwh\sparse-int` incl. tarballs/scripts/logs, plus the fix child's
LEFTOVER `C:\rwh\sparse` probe/red-build residue — found present despite
the fix child's report of deletion; removed). Operational note for future
isolated runs: `git archive` tarballs carry commit-time mtimes — when
reverting/restoring sources into an EXISTING build dir, force fresh mtimes
(or use a fresh build dir) or ninja skips the recompile ("no work to do")
and silently tests the old objects.

**Caveats / follow-ups:** together with the already-merged initial-
composite fix (`447584f`), this completes the zero-frame/XAML-video fix
chain (capture half + encoder half). The fix is effective only once
DEPLOYED — the running host image `b8ae905` predates it. The LIVE
end-to-end confirmation (static XAML window -> visible video) is a
SEPARATE PENDING E2E GATE child — NOT run here and NOT claimed. The AFH
window-tracking enumeration-miss mechanism and the async-counter-race
flake class remain routed to their dedicated root-cause tasks.

**Symptom (production, image `b8ae905`, session `eb6af25e`, 2026-12-11):**
the streamed Calculator (UWP/XAML, AFH-hosted) window produced
`[wgc] ... arrived=1/emitted=1` yet `frames_stored=0` / `packets_sent=0`
for the whole stream lifetime — the client stayed blank. The capture side
was proven healthy by a diagnostic child (UIA-verified presses produce
content-change frames), and the initial-composite drop was already fixed
and merged (`447584f`). This entry closes the remaining half: the ENCODER
held the sparse input.

**Mechanism (PROVEN against the REAL in-box MFT — standalone probe, not
code-reading):** the in-box software `"H264 Encoder MFT"` (mfh264enc.dll,
SYNC transform) buffers ~18 inputs of lookahead before it emits its FIRST
access unit. A static window's whole stream is one frame (or a few
interaction frames separated by idle gaps), so nothing is ever emitted
until ~18 further inputs arrive or the stream is torn down. Measured with
`C:\rwh\sparse\sparse_probe.cpp` (one fresh MFT per process, session 0,
320x200@30, 2026-12-11):

| variant | feed | result |
|---|---|---|
| baseline | 1 frame | **0 outputs in 2000 ms** (`first_output_at_input=0`) |
| baseline | feed until output | first AU at **input 18** (2237 B, SPS+PPS+IDR) — the lookahead |
| `MF_LOW_LATENCY=TRUE` | 1 frame | **1 AU** (2640 B, SPS+PPS+IDR) within the poll; 1 input -> 1 output thereafter |
| `CODECAPI_AVEncCommonLowLatency` | 1 frame | 0 outputs — `IsSupported` S_FALSE, `SetValue` **E_NOTIMPL 0x80004001** |
| `CODECAPI_AVEncCommonRealTime` | 1 frame | 0 outputs — same E_NOTIMPL |
| `MFT_MESSAGE_COMMAND_DRAIN` after 1 frame | 1 frame | 1 AU (2237 B) BUT the next single input yields 0 again (the drain re-primes the lookahead) |
| baseline, 1 frame + 600 ms idle + 2nd frame | 2 frames | still **0 outputs** — a second sparse frame does NOT release the first |

So the ~18-input hold is exactly what the attribute removes; CODECAPI is
unimplemented on this MFT and drain-on-idle is strictly worse (it costs a
full re-prime per idle). The probe also confirmed the low-latency stream
keeps normal GOP behavior (the AU after a drain/next input was a P-frame,
no IDR churn).

**Fix (this branch, `win32/video/h264_encoder_mf.cpp` `setupMft`):**
`MF_LOW_LATENCY = TRUE` is set on the transform attributes for EVERY
candidate, BEFORE the media types (the documented order for an encoder
attribute), plus a one-line structured stderr mirror
(`[h264-enc] low_latency candidate=<name> hr=<hex>`) so a future field
diagnosis can see whether the adopted MFT honored it. Remote desktop
trades compression for latency, so collapsing the lookahead is the right
trade. No `core/` seam was needed — the change is entirely inside
`win32/video/` (no interface-change request). The 24-frame sync smoke
burst is kept as a conservative envelope (harmless under 1:1, still
honest if a future MFT ignores the attribute).

**TDD evidence (both tests in `tests/win32_h264_encoder_test.cpp`, run
against the REAL software MFT on this PC, session 0):**
- RED (pre-fix, test-only commit `562e09d`, verbatim):
  `[h264-test] sparse_initial outputs=0 elapsed_ms=2050 firstError=` +
  `win32_h264_encoder_test.cpp(714): error: Value of: got / Actual:
  false / Expected: true` + `[  FAILED  ]
  H264EncoderMf.SparseSingleFrameEmitsPromptly (24237 ms)`; and
  `win32_h264_encoder_test.cpp(750): error: Value of:
  waitForFramesTimed(*enc, sink, 1, kSparseEmitBoundMs, &first_elapsed) /
  Actual: false` + `the initial frame of a sparse stream produced no
  access unit within 2000 ms (encoder: H264 Encoder MFT, firstError: )` +
  `[  FAILED  ] H264EncoderMf.SparseResumeAfterIdleGapEmitsPromptly
  (24192 ms)`. Suite at the RED commit: `75% tests passed, 2 tests
  failed out of 8` (the 6 pre-existing H264EncoderMf cases green).
- GREEN (post-fix, verbatim): `[h264-enc] low_latency candidate=H264
  Encoder MFT hr=00000000` + `[h264-test] sparse_initial outputs=1
  elapsed_ms=55 firstError=` + `[       OK ]
  H264EncoderMf.SparseSingleFrameEmitsPromptly (22324 ms)` and
  `[h264-test] sparse_resume before=1 after=2 elapsed_ms=64 firstError=`
  + `[       OK ] H264EncoderMf.SparseResumeAfterIdleGapEmitsPromptly
  (3104 ms)` + `[  PASSED  ] 2 tests.` Suite: `100% tests passed out of
  8` (`ctest -R H264EncoderMf`).
- Side effect confirming the mechanism: the four pre-existing encode
  tests dropped from 73-126 s to 22-25 s each (they no longer have to
  feed ~18 frames to prime the lookahead), and `OnDemandKeyframe`
  (mid-stream flush -> IDR) still passes.

**Verification:** portable macOS ctest **454/454 (100%)** at branch head
(Win32 targets do NOT compile on macOS — **NOT RUN** there by design; the
diff touches only `win32/video/` + the Win32-only test file, so the
portable count is unchanged from baseline 454). PC (isolated git-archive
build `C:\rwh\sparse\red-src` / `C:\rwh\sparse\red-build`, never the
runner checkout or `C:\rwh\build`): `100% tests passed out of 519`
(`Total Test time (real) = 212.95 sec`), the 6 honest session-0 skips
unchanged (`WgcCapture.HermeticConsentGatedPipeline`,
`WgcCaptureCadence.ProductionCadenceDrivesFrames`,
`WgcCaptureH264.LiveWgcEncodeToH264`,
`WgcCaptureH264.LiveWgcEncodeToMediaChannel`,
`SustainedDelivery.SoftwareEncoderSustainsEncodingAndDelivery`,
`MediaE2E.RealWindowToH264OverMediaChannel`); the changed TU compiled
(`Building CXX object CMakeFiles\rwh_win32_video.dir\win32\video\
h264_encoder_mf.cpp.obj`). The live host `20128` was never touched and
all PC artifacts were deleted.

**Open (NOT this branch):** the fix is effective only once DEPLOYED (the
running host image `b8ae905` predates it); a live E2E gate for a static
XAML window is a separate child.

## HI-BOX-INITIAL-FRAME-DROP — the initial composite delivered DURING startSurface was silently dropped (pre-Running drop) — FIX CHILD: branch pushed, UNMERGED (2026-12-11)

**Symptom (production, image `b8ae905`, session `eb6af25e`, 2026-12-11):**
the streamed Calculator (UWP/XAML, AFH-hosted) window captured exactly ONE
frame (`[wgc] stop ... arrived=1 ... emitted=1 frame_req=126371`) over
~70 minutes / 126371 cadence invalidations, and `frames_stored=0` — the
client stayed blank. The zero-frame cadence root cause (XAML ignores
external WM_PAINT invalidation) was proven by the prior diagnostic child;
this entry closes the SECOND loss point on the same frame path.

**Mechanism (PROVEN — code + deterministic RED test):**
`WgcCaptureSource::startSurface` issues `StartCapture` synchronously (the
free-threaded WGC pool can deliver the initial composite on its OWN thread
while startSurface is still on the stack), and it runs OUTSIDE
`impl_->mu`. The manager's `state = Running` transition only happened AFTER
startSurface returned (`capture_session_manager.cpp` start + resume paths),
and `onCapturedFrame` silently drops every frame whose session is not
Running (`if (s.state != Running) return;` — no counter, no log). A frame
arriving inside that window was eaten with zero observability. For a static
XAML window the initial composite is the ONLY frame the window will ever
produce (content-change frames DO reach WGC — see the diagnosis record
below), so losing it made the stream permanently frameless.

**Fix (this branch, `core/capture_session_manager.cpp`, both paths):**
the Running transition (state + metrics.state + surface_started) is
pre-set BEFORE `startSurface` is called — in `startSession` (share path)
and in the registry-notify resume path (restore). Safety: a FAILED
startSurface never reaches `StartCapture` (it is the last step of
`startOnThread`; every failure path returns before it), so no frame can
arrive in the failure window; the error paths roll the pre-set state back
(SourceClosed -> Ended, hard fail -> Inactive + gate discard, resume fail
-> Paused). `surface_starts` still counts once per successful start.
Worker + encoder are created/spawned BEFORE startSurface on both paths,
so an early frame flows gate -> worker -> encoder like any other.

**TDD evidence:**
- RED (pre-fix, verbatim): `capture_pipeline_test.cpp:774: Failure ...
  fx.mgr->metrics(id).frames_received Which is: 0 / 1u Which is: 1` +
  `capture_pipeline_test.cpp:778: Failure Value of: waitFor([&] { return
  st->encoded.load() >= 1; }) Actual: false` — `[ FAILED ]
  CapturePipeline.FrameDeliveredDuringStartSurfaceIsNotDropped (5000 ms)`.
- GREEN (post-fix): `[ OK ]
  CapturePipeline.FrameDeliveredDuringStartSurfaceIsNotDropped (0 ms)`.
- Test seam: `FakeSource::scriptFrameDuringStart` delivers a frame through
  the consumer INSIDE startSurface (outside the fake's lock — the emit()
  discipline), deterministically reproducing the pool-delivery-during-start
  race.
- Suites: `capture_pipeline_test` 55/55; full portable ctest **454/454
  (100%)** on macOS (baseline 453 + this test). Win32 capture targets do
  NOT compile on macOS: **NOT RUN** (the diff touches only portable
  `core/` + tests; `win32/capture/` is byte-untouched).

**Diagnosis records carried by this branch (no code change):**
- UNKNOWN #1 SETTLED (definitive, session-1 probe + UIA): genuine
  CONTENT-CHANGE frames DO reach WGC for XAML/AFH windows. Fresh Calculator
  (AFH 17468, maximized so the probe's largest-visible selection picked it
  over a Settings sibling), `wgc_probe.exe` per-phase counts: settle=1
  (initial composite), P0=0, **P1=5 (first_ms=2379)**, P2=0, P3=0 — while
  ALL FIVE UIA Invoke presses were display-verified (0 -> 7 -> "7 +" -> 3
  -> 10, readback 2-5 ms). Control (prior zero-afh run, same AFH class,
  invalidation-only, zero presses): 0 frames across P0-P4. So XAML ignores
  external invalidation (cadence can never substitute for real content
  changes) but DOES recomposite on genuine content changes — the
  "show the share-time state + live-update on interaction" model is
  viable for UWP apps, PROVIDED the initial frame survives (this fix) and
  the encoder emits it (see caveat).
- UNKNOWN #2 caveat (NOT fixed here — H-MEDIA territory): the emitted
  initial frame reaching the encoder is still not sufficient for a STATIC
  window: the in-box software H264 MFT buffers ~18 inputs of lookahead
  before its first output AU (`win32/video/h264_encoder_mf.cpp` header
  comment), so a 1-frame stream delivers 0 packets until ~18 further
  inputs or teardown. In the production instance this is
  observationally EQUIVALENT to the pre-Running drop (both yield
  frames_stored=0, no stall event — the watchdog's feed-recency exemption
  hides a single-feed stream by design). This fix removes the silent
  manager-side loss and is required for the viable model; the sparse-stream
  encoder flush (or an equivalent) remains an open H-MEDIA item.

**Ownership note for the integrator:** the diff is `core/` (directory
table -> H-FOUND) + `tests/`; `core/capture_session_manager.cpp` file
history is the media-pipeline fix stream (the standing convention
adjudicates file-level ownership; the task packet pre-adjudicated `core/`
as H-FOUND territory for this fix). `win32/capture/`, `protocol/`, and the
client tree are byte-untouched. No secrets; structured logs only (no new
log lines — the fix is ordering-only).

## HI-BOX-INITIAL-FRAME-DROP — pre-Running frame drop (initial composite during startSurface) — INTEGRATION MERGE RECORD: MERGED (FF) @ `447584f6b61d5f036c414ceaff2789a29ec2b1a0` (2026-12-11)

**MERGED (FF) to main @ `447584f6b61d5f036c414ceaff2789a29ec2b1a0`** —
fast-forward from base `b8ae9059150674b91d20bc76aff39749dfd4b351`
(== origin/main pre-merge; `git merge --ff-only`, no merge commit). 1 commit
(`447584f` fix(core): accept the initial composite delivered during
startSurface), 3 files, +212/−25:
`core/capture_session_manager.cpp`, `tests/capture_pipeline_test.cpp`,
`docs/STATUS.md` (same commit). Merged tree == branch tree
(`git rev-parse main^{tree}` == `447584f^{tree}` == `82a0d83`), so the
verification below applies to the exact merged bytes. The bug, mechanism
and TDD record are the fix child's entry above; this record adds the
independent-review verdict + integration re-verification.

**Independent review (INTEGRATION child — NOT the author; claims checked
against the code and the adapter source, not the self-report):**

- (a) Minimalism: `git diff --name-status b8ae905..447584f` = exactly those
  3 files. `win32/`, `protocol/`, `app/`, `network/` and the ENTIRE client
  tree byte-untouched (no `win32/capture/` edit — the adapter is read-only
  evidence here). No new dependencies, no new log lines, no refactor.
  CONFIRMED.
- (b) Running pre-set IDENTICAL on both paths: share path
  `capture_session_manager.cpp:1002-1007` (under `impl_->mu`, released
  before the call) and registry-notify resume path `:1279-1281` (inside
  the existing `impl_->mu` block at `:1256`). Both write the same three
  fields (`surface_started`, `state`, `metrics.state`) BEFORE
  `startSurface` (`:1021`, `:1285` — both outside the manager lock, so the
  frame thread can take `impl_->mu`). CONFIRMED.
- (c) Safety argument VERIFIED in the adapter source: `startOnThread`
  registers the FrameArrived handler, then issues
  `s.session.StartCapture()` as its LAST statement
  (`win32/capture/WgcCaptureSource.cpp:663`) followed only by
  `return CaptureError::None`; every failure path is a typed return/throw
  BEFORE it (`:665-670`). `startSurface`'s return value is that same
  `start_err` (`:759` → `surfaceWorker` → bounded `start_cv` wait, `:1024`),
  so a FAILED start can never have delivered a frame. The pre-set is
  therefore never observable to `onCapturedFrame` in a failure window.
  CONFIRMED.
- (d) Worker + encoder exist before `startSurface`: encoder create (`:722`),
  `enc->start` (`:752`), `requestKeyframe` (`:817`) and the worker spawn
  (`:826`) all precede `:1021`; the resume path additionally requires
  `it->second->encoder` non-null (`:1260`) and the worker keeps running
  across a Pause (only the SURFACE is stopped) — so an early frame flows
  gate → worker → encoder like any other. CONFIRMED.
- (e) Error-path rollback complete, and identical to pre-fix state: share
  path `err != None` → `surface_started=false` + `SourceClosed`→Ended /
  hard fail→Inactive + `stop_worker` + `gate.discard()` + `notifyWorker` +
  join-or-leak (`:1028-1045`, `:1057-1075`); resume path `err != None` →
  `surface_started=false`, state Paused (its pre-fix value) + error_count +
  the existing `capture.resume_failed` sink report (`:1320-1330`).
  CONFIRMED.
- (f) `surface_starts` semantics preserved: incremented ONLY in the success
  branch (`:1049`, `:1299`), never on a rolled-back start. CONFIRMED.
- (g) No behavior change beyond ordering: the pre-set runs only when
  `start_surface` is true (share) / `do_start` is true (resume); the
  minimized+Pause "no surface yet" branch (`:1050-1055`) and every metrics
  field other than `state`/`surface_started` are untouched. CONFIRMED.
- (h) Docs/secrets: no secret-bearing files; both full SHA tokens in the
  new STATUS entry resolve (`git rev-parse --verify`); structured-log rule
  unaffected (no log lines added). CONFIRMED.

**Ownership adjudication: ACCEPT-with-note.** AGENTS.md's directory table
assigns `core/` to H-FOUND, but `git log --follow --
core/capture_session_manager.cpp` is 100% the media-pipeline fix stream
(every prior commit is `fix(capture)` / `fix(media)` / `fix(app,video)` —
the H-MEDIA/H-FOUND shared seam). Per the standing convention (file-level
ownership beats the coarse directory table) the change is ACCEPTED as
media-pipeline work in H-FOUND-assigned `core/`, with the note that future
`core/capture_session_manager.*` changes should keep the H-MEDIA review
path. AGENTS.md NOT edited (house rules are out of integration scope).

**RED reproduced INDEPENDENTLY (scratch worktree at `447584f`, fresh build
dir; ONLY `core/capture_session_manager.cpp` reverted to `b8ae905`, the new
test kept):** `./build/tests/capture_pipeline_test --gtest_filter=
'CapturePipeline.FrameDeliveredDuringStartSurfaceIsNotDropped'` FAILED
verbatim — `capture_pipeline_test.cpp:774: Failure / Expected equality of
these values: fx.mgr->metrics(id).frames_received Which is: 0 / 1u Which
is: 1` + `:778: Failure / Value of: waitFor([&] { return st->encoded.load()
>= 1; }) Actual: false` / `[ FAILED ] ... (5007 ms)`, `1 FAILED TEST`.
Restoring the file (`git checkout 447584f -- ...`, tree clean) and
rebuilding: `[ OK ] CapturePipeline.FrameDeliveredDuringStartSurfaceIsNotDropped
(8 ms)`. The fix is load-bearing for the test; the test is red-capable.

**Mac portable suite (branch head AND merged head):** fresh configure +
full build in the scratch worktree at `447584f` → `100% tests passed out of
454` (21.45 s), exit 0 (baseline 453 + 1 new). At the merged head (main
checkout, `core/capture_session_manager.cpp` force-recompiled —
`Building CXX object CMakeFiles/rwh_core.dir/core/capture_session_manager.cpp.o`
— then relinked) → `100% tests passed out of 454` (21.51 s), exit 0. Win32
capture/app targets do NOT compile on macOS: **NOT RUN** (never PASS).

**PC suite at the merged head (isolated, non-disturbing):**
`git archive 447584f remote-windows-host` → `C:\rwh\ifd-src` +
`C:\rwh\ifd-build` (tarball + pure-ASCII script SHA256-verified round-trip;
detached WMI run; log `C:\rwh\diag\ifd-run.log`): fresh full MSVC build
(`IFD configure_exit=0`, `IFD build_exit=0`, `[38/236] Building CXX object
CMakeFiles\rwh_core.dir\core\capture_session_manager.cpp.obj` — the changed
TU really compiled), then **`100% tests passed out of 517`** (`IFD
ctest_exit=0`, `IFD status=tests_ok`, `Total Test time (real) = 421.62
sec`; baseline 516 + 1 new portable test), with
`CapturePipeline.FrameDeliveredDuringStartSurfaceIsNotDropped ... Passed
0.02 sec` — the new test runs and passes on Windows too. The same 6
expected session-0 consent-gated skips as the baseline (WGC consent /
interactive-session-only encoder paths) — recorded SKIPPED, never PASS.
Cleanup verified: `ifd-src`, `ifd-build`, tarball, both scripts and the log
all DELETED; live host PID 20128 (console session 1, image `b8ae905`)
undisturbed throughout; runner checkout `C:\rwh\pc-coherence` left at
`b8ae905` (detached, untouched); `C:\rwh\build` untouched.

**Caveat (binding — do NOT read this merge as "XAML windows now stream"):**
this fix removes ONE silent loss point (the pre-Running drop). It does NOT
by itself make a STATIC XAML/UWP window produce video: the in-box software
H264 MFT buffers ~18 inputs of lookahead before its first output AU, so a
one-frame stream still yields zero packets. That sparse-stream flush is a
SEPARATE open H-MEDIA item; a live E2E gate is a separate child.

**Risk carried as a note (not a blocker):** during the `startSurface`
window the session is now observably `Running` to other threads — a
registry `Update` that reports a geometry change inside that window can now
take the Recreate path instead of returning early on the pre-fix
non-Running state. The window is one adapter call wide (sub-second), the
adapter serializes start/stop per window id under its own `impl_->mu`, and
the outcome converges to the next scan's normal recreate; no test or code
path depends on the old early-return. Monitor on the live gate.

## HI-BOX-WINDOW-REGISTRY-CORROBORATED-REMOVE — corroborated remove (IsWindow second opinion) + keep instrumentation — INTEGRATION MERGE RECORD: MERGED (FF) @ `7eba51bb7888aef1f0f199c145a79335765b9d2a` (2026-12-11)

**MERGED (FF) to main @ `7eba51bb7888aef1f0f199c145a79335765b9d2a`** —
fast-forward from base `e7d1ec479aff4e54f37355d7cbb0c5ab124db7ba`
(== origin/main pre-merge; `git merge --ff-only`, no merge commit;
`git diff <branch>..main` empty). 3 commits: `6be2570` test(core) contract
seam + RED regression (seam intentionally inert), `1df0044` fix(core)
corroborated remove + recovery tests, `7eba51b` feat(win32,app) IsWindow
liveness hook + AppController wiring + `window_keep_corroborated` logging.
8 files, +567/−3. The full technical record (bug, fix, recovery semantics,
TDD evidence, interface-change request) is the fix child's entry below —
this record adds the independent-review verdict + integration
re-verification.

**Independent review (INTEGRATION child — NOT the author; every claim
re-verified against the code, not the self-report):**

- (a) Probe-alive KEEP: reconcile()'s missed-destroy loop consults the
  probe BEFORE removal; probe-alive -> `continue` (no Remove notification,
  record stays tracked) — `core/window_registry.cpp` gone-loop. CONFIRMED.
- (b) Probe-dead removal: probe false -> `removeRecord(hwnd,
  "unavailable", out)` exactly as pre-fix. CONFIRMED.
- (c) Recovery/resync: a scan that SEES a kept window clears its
  keep-state (`corroborated_kept_hwnds_.erase(info.hwnd)` in the seen
  loop) and re-syncs through the normal merge path (Update, same
  window_id) — pinned by
  `KeptWindowReappearingInScanIsResyncedNotReannounced`. CONFIRMED.
- (d) Kept window removed when the probe turns dead — pinned by
  `KeptWindowRemovedWhenProbeTurnsDead`. CONFIRMED.
- (e) Keep-state cleanup on hwnd reuse: `removeRecord` erases the
  keep-state (Windows reuses handle values; a reused hwnd reports a
  FRESH keep episode) — pinned by `HwndReuseAfterRemovalLogsAFreshKeep`.
  CONFIRMED.
- (f) DESTROY events unaffected: the `applyEvent` destroy path is
  untouched by the diff (strong evidence removes regardless of the
  probe) — pinned by `DestroyEventRemovesRegardlessOfLiveProbe`.
  CONFIRMED.
- (g) Backward compat: no probe set -> the `if (liveness_probe_ && ...)`
  guard short-circuits -> pre-fix removal behavior unchanged for every
  non-Win32 caller. CONFIRMED.
- (h) `IsWindowKeyAlive` satisfies the probe CONTRACT (non-blocking
  handle validation, sends no messages; malformed/NULL/`0x0` tokens ->
  false = cannot corroborate -> removal proceeds). `HwndFromKey` parser
  is defensive (prefix + strtoull + trailing-garbage rejection; never a
  wild handle). CONFIRMED.
- (i) Bounded instrumentation: one drain entry per miss episode
  (keep-state set), drain buffer bounded 256 (oldest dropped).
  CONFIRMED.
- (j) Structured logs only: `window_keep_corroborated` carries window
  uuid + reason token ONLY (never window contents); `remove_reason` added
  to `capture.unshare_queued` ("closed" vs "unavailable" — resolves the
  diagnosis's hardcoded-trigger-label ambiguity; `remove_reason`
  pre-existed on the base — `window_registry.hpp:232`, `"closed"`/
  `"unavailable"` at base `window_registry.cpp:204/901`). CONFIRMED.
- (k) NO opportunistic edits: `protocol/`, `win32/capture/`,
  `core/capture_session_manager.cpp`, and the ENTIRE client tree are
  byte-untouched (`git diff --name-only e7d1ec4..7eba51b` = exactly the
  8 declared files). No secrets. Doc SHA sweep: both full SHA tokens in
  the new STATUS entry resolve (`git rev-parse --verify`). CONFIRMED.

**Ownership adjudication: ACCEPT-with-note.** The seam crosses
directory-table owners (`core/` -> H-FOUND table vs `window_registry.*`
file history RW-H-010/H-WINDOWS; `win32/windows/` -> H-WINDOWS; `app/`
shell -> H-FOUND). The author recorded the interface-change request in
STATUS.md (not an undocumented opportunistic edit); file-level ownership
wins per the standing convention. The new core API is ADDITIVE +
backward-compatible (default-unset probe = pre-fix behavior), the probe
contract is documented in the header, and the win32 API is a single
function with a local parser copy per the established
no-cross-target-dependency pattern. Future owners of
`core/window_registry.*` must keep the probe call under `mu_` and the two
keep-state cleanup points. AGENTS.md NOT edited.

**RED reproduced independently (scratch worktree at `6be2570`, seam
verified inert — `reconcile()` does NOT consult the probe at that
commit):** `Reconciliation.ScanMissWithLiveProbeKeepsWindow` FAILED with
the author's verbatim values — `window_registry_test.cpp:418`
(`(x.kind) != Remove` fails, "live window removed by scan-miss
reconcile"), `:421` (`reg.find(id).has_value()` false, "corroborated-live
window lost from registry"), `:425` (`keeps.size()` 0 vs 1u), `1 FAILED
TEST`. GREEN at the branch head: all 7 new portable tests PASS
(Reconciliation suite 13/13). The RED worktree was removed after the run.

**PC runner suite at the BRANCH HEAD (non-disturbing pattern — the live
host was NOT touched):** `git archive 7eba51b` -> `C:\rwh\corroborated-src`
+ `C:\rwh\build-corroborated` (tarball + pure-ASCII script SHA256-verified
round-trip; detached WMI run; log `C:\rwh\diag\corroborated-suite.log`):
fresh full MSVC build `RWH status=build_ok`; **`100% tests passed out of
516`** (508 baseline @ `f6e6ac2` + 7 portable + 1 Win32; the 6 expected
desktop-dependent session-0 skips unchanged — WGC/encoder consent-gated),
`Total Test time (real) = 421.43 sec` (cold fresh build dir — first-run
binaries; no per-test timeout kill, no flake), `RWH ctest_exit=0`,
`RWH status=tests_ok`. **`IsWindowKeyAliveTest.MalformedTokensAndRealWindowLiveness`
RAN AND PASSED (10 ms, session 0)** — the Win32 additions are no longer
compile-gated-only. Cleanup verified: `corroborated-src`,
`build-corroborated`, tarball, script, and log all DELETED; production
host PID 14184 still running (console session, undisturbed); runner
checkout `C:\rwh\pc-coherence` left at `e7d1ec4` (untouched); `C:\rwh\build`
untouched.

**Re-verification at the MERGED HEAD (clean rebuild, build dir wiped,
fresh configure):** Mac `ctest --output-on-failure` -> **100% tests passed
out of 453**, exit 0 (21.88 s; baseline 446 + 7 new portable tests). Win32
app targets NOT RUN on macOS (AGENTS.md hard rule 2 — recorded as NOT RUN,
never PASS). Tree identical to the branch head (`git diff
<branch>..main` empty).

**Caveats / follow-ups:**
- The live E2E gate is a SEPARATE child (NOT run here): the production
  `window_keep_corroborated` flow is UNCONFIRMED until a live UWP/AFH-hosted
  window is kept through a scan miss on the deployed image.
- The enumeration-miss MECHANISM (why the host process's EnumWindows
  misses live AFH windows other processes see) remains UNPROVEN — the fix
  is robust to it regardless (a kept window survives any number of
  persistent misses while IsWindow says alive).
- Production still runs image `e7d1ec4` (host PID 14184) — the fix takes
  effect only at DEPLOY (separate task; deploy was NOT performed here).
- Mac ctest at the RECORD COMMIT (this commit — docs-only diff; suite
  binaries identical to the verified post-merge head): re-run AFTER
  committing as the integration gate; the result is quoted in the
  integration report.

## HI-BOX-WINDOW-REGISTRY-CORROBORATED-REMOVE — registry removed PROVABLY-ALIVE windows (scan-miss "unavailable" removal, no recovery path) -> corroborated remove (IsWindow second opinion) + keep instrumentation — PUSHED UNMERGED (branch `agent/H-FOUND/HI-BOX-WINDOW-REGISTRY-CORROBORATED-REMOVE`, base `e7d1ec4`) [SUPERSEDED by the merge record above — MERGED @ 7eba51b]

**Status: PUSHED UNMERGED — awaiting INTEGRATION review + FF merge** (base
`e7d1ec479aff4e54f37355d7cbb0c5ab124db7ba` == origin/main at branch time;
commits: `6be2570` test(core) contract seam + RED regression,
fix(core) corroborated remove + recovery tests + this record — exact head
sha in the branch ref; the production wiring (win32 hook + app logging)
follows in the next commit and gains its addendum to this entry there).
Do NOT merge/deploy from this record; the INTEGRATION child verifies at
the branch head.

### The bug (prior-child diagnosis — built on, NOT re-diagnosed)

The host's window registry LOSES live top-level windows:

- A launched window is announced + shared (`capture.share_ok`), then
  within 1-21 s a reconcile scan removes it — `capture.unshare_queued
  trigger=registry_remove` (the label is hardcoded for BOTH the
  reconcile-"unavailable" path and Destroy win-events).
- The window is PROVABLY ALIVE: external EnumWindows probes in the same
  session enumerate it stably — AFH `ApplicationFrameWindow` hwnd
  `0x30250` stable on the same handle across 7 probes over ~20 min;
  3 external probe processes see it every second.
- DECISIVE: removed windows are NEVER re-detected — zero detections in
  hours of 2 s-cadence scans while external probes see the window every
  second. NO recovery path: once reconcile emitted Remove "unavailable"
  (`core/window_registry.cpp` missed-destroy loop), the client tore the
  window down and nothing re-announced it (the host's own scans keep
  missing it).
- UWP windows belong to ApplicationFrameHost (AFH), not the app process —
  the earlier "external destruction" theory was a MISDIAGNOSIS. Classic
  Win32 windows (charmap #32770) track fine; the miss hits AFH/XAML-hosted
  windows. A directly-launched window (no host session/capture) was also
  removed after ~1 s — NOT capture-related.
- The enumeration-miss MECHANISM (why the host process's EnumWindows
  misses live AFH windows other processes see) is UNPROVEN and
  deliberately NOT chased: the fixable bug is that the host removes
  provably-alive windows and never recovers them.

### The fix (core, portable — this commit)

**Corroborated remove:** `WindowRegistry` gains a liveness-probe seam
(`LivenessProbe`, `setLivenessProbe()`, `CorroboratedKeep`,
`drainCorroboratedKeeps()`; `core/window_registry.hpp`). When a probe is
set, a window a scan snapshot MISSES is not removed unconditionally: the
probe gets a second opinion FIRST. Probe-alive -> the window is KEPT (no
Remove notification; the client keeps the stream) and re-synced by the
next scan that does see it (normal merge path). Probe-dead -> Remove
"unavailable" exactly as before. No probe (default) -> pre-fix behavior
unchanged (every non-Win32 caller; all 446 baseline tests pass
unmodified).

**Recovery (no window lost forever):**
(a) a kept window that a later scan sees is re-synced (Update, same
window_id, fresh geometry applied); (b) a kept window whose probe later
reports dead (it really went away while scans kept missing it) is
removed THEN; (c) a window removed on a probe-dead miss that later
REAPPEARS in a scan is re-announced by the pre-existing missed-CREATE
path; (d) removeRecord clears the keep-state so a reused hwnd never
inherits stale keep-state; (e) an explicit DESTROY win-event removes
regardless of the probe (strong evidence — corroboration is scoped to
the scan-miss path).

**Instrumentation:** keeps are reported through
`drainCorroboratedKeeps()` — ONE entry per miss episode (a
persistently-missed alive window does not report per 2 s scan), bounded
(256 entries, oldest dropped; an undrained registry cannot grow without
bound). The app-layer drain + `window_keep_corroborated` log event lands
with the production-wiring commit below.

### TDD evidence

RED (seam commit `6be2570`; seam intentionally inert — verbatim Mac):

```
[ RUN      ] Reconciliation.ScanMissWithLiveProbeKeepsWindow
window_registry_test.cpp:418: Failure
Expected: (x.kind) != (core::RegistryNotificationKind::Remove), actual: 4-byte object <03-00 00-00> vs 4-byte object <03-00 00-00>
live window removed by scan-miss reconcile
window_registry_test.cpp:421: Failure
Value of: reg.find(id).has_value()
  Actual: false
Expected: true
corroborated-live window lost from registry
window_registry_test.cpp:425: Failure
Expected equality of these values:
  keeps.size()
    Which is: 0
  1u
    Which is: 1
[  FAILED  ] Reconciliation.ScanMissWithLiveProbeKeepsWindow (0 ms)
 1 FAILED TEST
```

GREEN (this commit; verbatim Mac):

```
[       OK ] Reconciliation.ScanMissWithLiveProbeKeepsWindow (0 ms)
[       OK ] Reconciliation.ScanMissWithDeadProbeStillRemoves (0 ms)
[       OK ] Reconciliation.KeptWindowReappearingInScanIsResyncedNotReannounced (0 ms)
[       OK ] Reconciliation.KeptWindowReportsOneKeepPerMissEpisode (0 ms)
[       OK ] Reconciliation.KeptWindowRemovedWhenProbeTurnsDead (0 ms)
[       OK ] Reconciliation.DestroyEventRemovesRegardlessOfLiveProbe (0 ms)
[       OK ] Reconciliation.HwndReuseAfterRemovalLogsAFreshKeep (0 ms)
[  PASSED  ] 7 tests.
```

Mac ctest at this commit: **453/453** (baseline 446 at `e7d1ec4` + 7
new portable tests; `window_registry_test` 48/48). Win32 targets NOT RUN
on macOS (AGENTS.md hard rule 2 — never reported as passed).

### Interface-change request (cross-owner — recorded per AGENTS.md, NOT an undocumented opportunistic edit)

The fix adds a portable injectable seam to `core/window_registry.*`
(window-registry feature; file history RW-H-010/H-WINDOWS, directory
table `core/` -> H-FOUND) consumed by `win32/windows/Win32WindowSource.*`
(table H-WINDOWS) + `app/AppController.cpp` (app shell, H-FOUND):

- NEW core API (additive, backward-compatible): `LivenessProbe` typedef,
  `WindowRegistry::setLivenessProbe()`, `WindowRegistry::CorroboratedKeep`,
  `WindowRegistry::drainCorroboratedKeeps()`. Default-unset = pre-fix
  behavior; no existing caller changes.
- Probe CONTRACT (documented in the header): runs under the registry
  mutex inside reconcile() — cheap, non-blocking, no throw, NO registry
  re-entry. IsWindow() satisfies it (handle validation; sends no
  messages). Future owners of core/window_registry.* must keep the probe
  call under mu_ and the keep-state cleanup points (scan-sees-window in
  reconcile; removeRecord).
- NEW win32 API (next commit): `win32::IsWindowKeyAlive(const
  std::string&)` — the IsWindow-backed probe (declared in
  Win32WindowSource.hpp; local HwndFromKey parser copy per the
  established no-cross-target-dependency pattern).
- NEW app behavior (next commit): probe wiring in AppController +
  `window_keep_corroborated {window, reason=scan_miss_iswindow_alive}`
  log event + `remove_reason` field on `capture.unshare_queued`
  (disambiguates the diagnosis's hardcoded-trigger-label confusion:
  "closed" = Destroy win-event vs "unavailable" = reconcile scan miss).

### Follow-ups

- (a) INTEGRATION child: review + FF merge + re-run Mac ctest + PC suite
  at the merged head (the win32 additions are NOT RUN on macOS).
- (b) Live E2E confirmation (separate child): launch a UWP/AFH-hosted
  app; confirm `window_keep_corroborated` appears and the window is NOT
  removed (no `unshare_queued trigger=registry_remove` for it) and the
  stream survives. NOT run here (live host PID 14184 / client 16280 and
  the diagnosis child's CalculatorApp/AFH/charmap processes left
  untouched).
- (c) The enumeration-miss mechanism itself remains UNPROVEN — out of
  scope; the fix is robust to it regardless (kept windows survive any
  number of persistent misses while IsWindow says alive).

### Production wiring addendum (win32 + app commit)

- `win32::IsWindowKeyAlive(const std::string&)`
  (`win32/windows/Win32WindowSource.cpp`): decodes the registry's
  opaque hwnd token (local `HwndFromKey` parser copy — the established
  no-cross-target-dependency pattern shared with Win32SendInput /
  Win32WindowControl) and returns `IsWindow(hwnd)`. Non-blocking handle
  validation (sends no messages) — satisfies the core probe contract.
  Malformed/NULL token -> false (cannot corroborate; the removal
  proceeds as before the fix).
- `app/AppController.cpp`: `window_registry.setLivenessProbe(&win32::
  IsWindowKeyAlive)` at construction; the dispatch worker drains
  `drainCorroboratedKeeps()` after each batch and logs
  `window_keep_corroborated {window=<uuid> reason=scan_miss_iswindow_alive}`
  per keep (window identity only — never window contents);
  `capture.unshare_queued` now carries `remove_reason` ("closed" vs
  "unavailable" — the diagnosis's hardcoded-trigger-label ambiguity is
  gone from host.log).
- Win32 test added:
  `IsWindowKeyAliveTest.MalformedTokensAndRealWindowLiveness`
  (`tests/win32_windows_registry_test.cpp` — hermetic: the test's own
  window, destroyed immediately). NOT RUN on macOS (Win32 target);
  PC-suite verification is follow-up (a).
- Mac ctest re-run at the wiring commit: 453/453 (the win32/app changes
  do not compile on macOS by design; the portable suite is unaffected).

## HI-BOX-DELIVERED-FRAME-GEOMETRY — #6 delivered-frame clipping + #7 cursor-mapping offset — INTEGRATION MERGE RECORD: MERGED (FF) @ `26fd00d328b046589ebdc19319a11c6b05e8987d` (2026-12-10)

**MERGED (FF) to main @ `26fd00d328b046589ebdc19319a11c6b05e8987d`**
(base `09e5567d69f4965cd0ed1412744fca313522ed85` == origin/main pre-branch;
exactly 3 commits — `92ea71af0b4f4d7d981c0ef0f6e104640c19d8a5`
(test(core): the streamed-geometry contract seam + #6/#7 tests),
`f6e6ac2b759d4e28bc55366b3bbeae586dcd5c22` (fix(win32): stream the WINDOW
rect — the WGC capture region — fixes #6 clipping + #7 input offset, + this
tree's STATUS entry), `26fd00d328b046589ebdc19319a11c6b05e8987d`
(docs(status): the PC-suite verification record); true fast-forward,
merge-base verified before merge (`git merge-base origin/main <branch>` ==
`09e5567...`); the branch ref
`agent/H-FOUND/HI-BOX-DELIVERED-FRAME-GEOMETRY` is KEPT. The child entry
below keeps its historical content; its "PUSHED UNMERGED — awaiting
INTEGRATION review + FF merge" marker is SUPERSEDED by this record.)

**Independent integration review (INTEGRATOR — every claim re-read against
the CODE at `26fd00d`, not the child's self-report; diffstat 6 files
+674/-28 matches the packet exactly):**

- **(a) The fix is real + minimal — CONFIRMED.**
  `win32/windows/Win32WindowSource.cpp` `MakeFullInfo` (`:148-220`): reads
  `GetWindowRect` (`:175-176`) + `GetClientRect` (`:182`) TOGETHER in ONE
  window-state update into `core::WindowRects`, and the record geometry
  comes from `core::streamedGeometry(rects)` (`:192-197`) = the WINDOW rect
  (`core/stream_geometry.hpp:102-104`). The record — which feeds the
  announce (`app/window_emitter.cpp:52-54`), the capture request
  (`core/capture_session_manager.cpp:992` `req.width_px = record.width_px`
  → `win32/capture/WgcCaptureSource.cpp:981` `surface->max_w`), the frame
  pool (`WgcCaptureSource.cpp:490-493` `CreateFreeThreaded maxDim`), the
  encoder declaration (`capture_session_manager.cpp:752`
  `enc->start(record.width_px, ...)`) and the input-mapping origin
  (`core/input_router.cpp:59-62` `mapPoint`) — is now the WINDOW rect ==
  the `CreateForWindow` capture region (`WgcCaptureSource.cpp:435`), so
  announce == capture-region == pool == delivered-frame == mapping-origin
  agree BY CONSTRUCTION. **ba1fbbb's crop shape is NOT re-landed:** grep at
  the merge head for `computeClientCrop` / `computeCapturePoolMax` /
  `capture_crop` finds ZERO code hits (only the historical revert record in
  this file); the diff contains no per-frame crop and no anchor rescale —
  the only "crop" mentions are comments explaining the fix is a consistent
  geometry, NOT a crop. The pool now EQUALS the capture region, so WGC
  never clamps (#6 fixed); the size-skip gate (`WgcCaptureSource.cpp:542-547`)
  stays as a backstop. The encoder receives frames matching its declared
  geometry (record = window rect = captured full-window frames; the
  pad-never-crop even-dimension normalization `core/encoder_geometry.hpp`
  is unchanged and handles odd window rects) — no geometry-mismatch feed,
  the ba1fbbb wedge mechanism is structurally absent. Minimal: production
  code = ONE new header (108 lines, mostly contract comments) + ONE hunk in
  `MakeFullInfo`; `input_router.cpp` (H-INPUT), `win32/capture/` (H-MEDIA),
  `capture_session_manager.cpp` and all encoder files are UNTOUCHED.
- **(b) Regression tests sound + non-vacuous — CONFIRMED.**
  `tests/stream_geometry_test.cpp` (3 cases, #403-#405):
  `IsTheWindowRectNotTheClientRect` (`:57-68`),
  `StreamedGeometryCoversTheCaptureRegion` (`:70-83`), and
  `FramePointMapsToItsOwnScreenPosition` (`:150-210`) which round-trips
  frame pixels — the non-client delta (7,31), the center, and the (465,437)
  corner #6 sliced off — through the REAL `InputRouter` + `WindowRegistry`
  + `toSendInputAbsolute`, mirroring the client's
  `RemoteInputMapper.clientAreaPoint` formula
  (`remote-windows-client/Sources/RemoteWindowsCore/Windows/RemoteInputMapper.swift:149-178`).
  Non-vacuous: the constants are the MEASURED Character Map geometry
  (window 466x438 vs client 452x401, delta (7,31)), and the round-trip
  exercises the production routing path. **Independent RED reproduction
  (INTEGRATOR, scratch worktree at `26fd00d`, seam flipped to the CLIENT
  rect, then removed):** 3/3 FAILED with the child's verbatim values —
  `g.x Which is: 107 / kWinX Which is: 100`, `g.width_px Which is: 452 /
  kWinW Which is: 466`, and round-trip norm offsets (e.g. `11611` vs
  `11372`, `21258` vs `19375` = the (7,31) delta in normalized space).
  GREEN post-fix: 3/3 at the branch head and the merge head. Win32
  `RecordGeometryIsTheWgcCaptureRegion`
  (`tests/win32_windows_registry_test.cpp:421-449`) asserts the record ==
  `GetWindowRect` with an `ASSERT_LT` client<window sanity guard
  (non-vacuous); NOT RUN on macOS (Win32 target) — the PC runner verified
  it at `f6e6ac2` (#467 PASSED; see the verification section below).
- **(c) Ownership — ACCEPT-with-note (finding stated explicitly for the
  record).** The tree table assigns `win32/windows/` → H-WINDOWS and
  `core/` → H-FOUND; the fix edited `win32/windows/Win32WindowSource.cpp`
  (an H-WINDOWS path per the table) on an H-FOUND-labeled branch and added
  `core/stream_geometry.hpp` (H-FOUND — matches the label). FILE-LEVEL
  ownership wins per the house adjudication rule (the directory table is
  coarse): `git log --follow` on `Win32WindowSource.cpp` shows the file's
  recent history is dominated by H-FOUND/dispatch work (`76c9a84` bounded
  title read — whose merge record at this file's H-FOUND integration
  EXPLICITLY recorded `win32/windows/Win32WindowSource.cpp (owner:
  H-FOUND)`, see the RW-H-011-era entry; `1dc8802`, `00fef07`, `6ea4591`),
  so the branch label matches the file's recorded de-facto owner. Beyond
  the adjudication: (i) the edit is the ROOT CAUSE itself (the geometry
  record), deliberate + tested, not an opportunistic drive-by; (ii) no
  conflict — children run one-at-a-time, no concurrent editor of the path;
  (iii) the child AVOIDED the genuinely cross-owner paths by fixing the
  record at its source (`input_router.cpp` H-INPUT and `win32/capture/`
  H-MEDIA both untouched — diff-verified); (iv) the genuinely cross-owner
  stale-comment items were recorded as interface-change requests, NOT
  edited (see below). NOT a FLAG; no AGENTS.md change (house-rule changes
  are out of integration scope).
- **(d) Client + protocol untouched — CONFIRMED.**
  `git diff 09e5567..26fd00d -- remote-windows-client/
  remote-windows-host/protocol/` is EMPTY (0 bytes); proto sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  re-hashed identical at the merge head. The announced-geometry SEMANTICS
  change (client rect → window rect) but the wire SCHEMA is unchanged and
  NO CLIENT CHANGE IS REQUIRED (verified against the client code):
  `RemoteWindowGeometry.fromRecord` scales the announced w/h by DPI for
  window placement (the client window now mirrors the FULL-window display
  size — consistent with the full-window frame, which the renderer
  aspect-fits); `RemoteInputMapper.clientAreaPoint` inverse-maps through
  the DELIVERED FRAME (`frameSize` + `contentFit`), NOT the announced
  geometry, so the mapping is frame-relative and consistent with the
  window-rect frame; `RemoteWindowResizeController` derives the requested
  size from the LOCAL content size + DPI
  (`RemoteWindowGeometry.remotePixelSize`), not the announced w/h. The
  stale "client-area" comments (`protocol/remote_windows.proto:262`,
  `core/input_router.cpp:50-52`, `app/window_emitter.cpp`,
  `core/capture_source.hpp:76`, client-tree comments) are recorded as
  interface-change requests for their owners — no functional impact.
- **(e) Phase 1-4 invariants preserved — CONFIRMED.** The diff touches
  exactly 6 files (stream_geometry.hpp NEW, Win32WindowSource.cpp, 2 test
  files, tests/CMakeLists.txt, docs/STATUS.md): the wedge cure (bounded
  title read, scanner liveness, the Phase 1-4 hook-thread work), the P0
  leak fix (encoder exhaustion bound), the encoder feed geometry, and the
  teardown chain are all BYTE-UNCHANGED — no capture_session_manager /
  WgcCaptureSource / encoder / input_router edit exists in the diff. The
  only production behavior change is the geometry the window record
  carries. No new dependencies.
- **(f) STATUS.md current in the same change — CONFIRMED.** The child
  entry is in the FIX commit `f6e6ac2` (+232 lines): symptom / measured
  geometry table / root cause (file:line) / why ba1fbbb was reverted / fix
  / regression tests (RED verbatim + GREEN) / verification / the
  post-deploy note (P0 leak CURED_UNDER_LOAD on `09e5567`; the confounded
  re-verification found the real defects — #5 close_refused, #7 cursor
  (SHARED with this fix), #9 Notepad windowless, #11 1-of-3 streams as
  SEPARATE follow-ups) / interface-change requests / follow-ups.
  `26fd00d` adds the PC-suite verification detail (docs-only). SHA-citation
  sweep on the added doc lines: every 37-40-hex token resolves
  (`git rev-parse --verify <sha>^{commit}`); secrets scan: clean.

**Ownership adjudication note (house rule):** the directory table assigns
`win32/windows/` → H-WINDOWS, but the file-level history + the prior
integration's explicit `(owner: H-FOUND)` record for this exact file make
H-FOUND the de-facto owner; the INTEGRATOR adjudicates from
`git log --follow` and records the verdict here (ACCEPT-with-note — see
claim (c)). AGENTS.md was NOT edited.

**Verification (INTEGRATOR — clean rebuilds at the exact SHAs, build dir
wiped, fresh configure + full build):**

- **Mac ctest at the BRANCH HEAD `26fd00d` (clean rebuild):**
  **100% tests passed out of 446**, exit 0 (20.97 s) — baseline 443 + the
  3 new `stream_geometry_test` cases (#403-#405, all GREEN). Win32 app
  targets NOT RUN on macOS (AGENTS.md — the Windows runner is their compile
  gate; it rebuilt `Win32WindowSource.cpp.obj` at `f6e6ac2`).
- **Mac ctest at the POST-MERGE HEAD (main @ `26fd00d`, tree identical to
  the branch head — `git diff <branch>..main` empty):** **100% tests passed
  out of 446** (21.31 s).
- **Mac ctest at the RECORD COMMIT (this commit — docs-only diff, suite
  binaries identical to the verified post-merge head):** re-run AFTER
  committing as the integration gate; the result is quoted in the
  integration report (this file cannot self-cite its own post-commit run).
- **PC suite: NOT re-run at this integration** (per the integration
  packet). The fix child verified the Windows runner at the last CODE
  commit `f6e6ac2` — `RWH ctest_exit=0`, `RWH status=tests_ok`,
  **100% tests passed out of 508** (502 passed + the 6 expected
  desktop-dependent session-0 skips; #353 load-flake PASSED first try;
  #467 `RecordGeometryIsTheWgcCaptureRegion` + #474
  `ProgrammaticResizeUpdatesRegistryGeometry` PASSED). `26fd00d` + this
  record + the record commit are docs-only, so the runner verification at
  the last code commit covers the branch (house rule); the deploy child
  re-verifies at the merged head if needed.

**Follow-ups (recorded):**

- (1) **LIVE E2E GATE (separate child):** confirm in production that #6 is
  resolved (the delivered frame is the FULL window — no right/bottom slice;
  the Character Map bottom controls visible) and #7 is resolved (clicks map
  to the correct remote point — a background click selects a glyph). This
  is the deciding experiment for the merged fix; unit-green + runner-green
  is not validated until the live run proves it.
- (2) **#5 / #9 / #11:** separate defects from the confounded re-verification
  (close_refused, Notepad windowless launch, 1-of-3 streams) — separate
  fix tasks, NOT addressed here.
- (3) **RemoteWindowResizeController border-sized resize (client tree,
  C-WINDOWS):** under the window-rect frame, the requested client size
  derives from the local content size (= the window display size) — a
  border-sized inaccuracy in the secondary resize flow.
- (4) **Interface-change requests (recorded in the child entry, NOT
  edited):** stale "client-area" comments in `protocol/remote_windows.proto`
  WindowAnnounce (CONTRACT), `core/input_router.cpp:50-52` mapPoint comment
  (H-INPUT), `app/window_emitter.cpp` buildAnnounce comment,
  `core/capture_source.hpp:76` (H-MEDIA), client-tree comments
  (C-WINDOWS/C-CONTRACT). No wire change; the client works unchanged.

**Live state:** untouched — this integration issued NO remote commands; the
live host PID 66732, paired client 35614, cua-driver 37106, the test apps
(charmap 83652, Notepad 99336, Calculator 119156) and the strays (Notepad
34084 + 9 charmap PIDs) were not touched or restarted. The PC checkout
`C:/rwh/pc-coherence` is left at the branch head `26fd00d` (not moved).

## HI-BOX-DELIVERED-FRAME-GEOMETRY — #6 delivered-frame clipping + #7 cursor-mapping offset: the STREAMED geometry IS the WGC capture region (the WINDOW rect), not the client rect — branch `agent/H-FOUND/HI-BOX-DELIVERED-FRAME-GEOMETRY` (base `09e5567d69f4965cd0ed1412744fca313522ed85` == origin/main pre-branch), PUSHED UNMERGED — awaiting INTEGRATION review + FF merge (2026-12-10) [SUPERSEDED by the merge record above — MERGED @ 26fd00d]

**Status: FIX child — branch pushed UNMERGED.** Two commits on the branch:
`92ea71a` (test(core): the RED contract seam + tests) and the fix commit
`fix(win32): stream the WINDOW rect (the WGC capture region) — fixes #6
clipping + #7 input offset`. The integration child reviews the diff,
FF-merges to `main`, and re-verifies at the MERGED head. This entry is
the FIX child's record (symptom / measured geometry / root cause / fix /
regression test / verification + the post-deploy note). Fulfils the
REVERT6-AND-LIVELOCK follow-up (#a): "Issue #6 is REOPENED ... a
dedicated re-fix task is REQUIRED ... Do NOT re-land the ba1fbbb crop
shape."

### Symptom (live E2E, image `09e5567`, Character Map window)

- **#6 clipping:** the streamed remote window shows the window's
  TOP-LEFT region with the client right (~14 px) + bottom (~37 px)
  SLICED off — glyphs cut mid-character; the bottom "Characters to
  copy" / Copy / Close controls (present in the real client area) are
  ABSENT. The frame's aspect ratio matches the announced size, so it is
  not an aspect distortion — it is a WRONG-REGION crop.
- **#7 cursor mapping:** clicks in the streamed window do NOT map to the
  same logical point as on the real PC (a background click produced no
  glyph selection; an escalated foreground click also produced none).

### Measured geometry (the ground truth)

| rect | origin (x,y) | size (w×h) |
|---|---|---|
| WINDOW (`GetWindowRect` — the WGC capture region) | window origin | **466×438** |
| CLIENT (`GetClientRect` + `ClientToScreen`) | +7, +31 | **452×401** |
| ANNOUNCED (the window record) | client origin | 452×401 |

The non-client delta is **(7, 31)**. The announced size IS the client
rect; WGC captures the FULL window.

### Root cause (file:line — ONE inconsistent geometry; #7 shares it)

The pipeline agreed on nothing: the record/announce said CLIENT, the
capture/pool/frame said WINDOW.

1. **Announce/record = CLIENT rect.** `win32/windows/Win32WindowSource.cpp`
   `MakeFullInfo` (pre-fix :158-171) reported `GetClientRect` +
   `ClientToScreen` (client size + client origin) as the record
   geometry. The registry copies it into `WindowRecord`;
   `app/window_emitter.cpp` `buildAnnounce` puts it on the wire (the
   proto documents "Source client-area geometry").
2. **Capture = FULL window.** `win32/capture/WgcCaptureSource.cpp:435`
   creates the WGC item with `IGraphicsCaptureItemInterop::
   CreateForWindow(hwnd)` — the FULL window rect (466×438), title bar +
   borders included.
3. **Pool = the record (client).** `WgcCaptureSource.cpp:981-982` sets
   the pool max from `req.width_px/height_px`; `:490-493` sizes the
   free-threaded frame pool `maxDim` from it.
   `core/capture_session_manager.cpp:992-993` builds the request from
   the record. So the pool (452×401) is SMALLER than the capture region
   (466×438).
4. **The clamp crop (#6).** WGC clamps every delivered surface to the
   pool max dimension, anchored at the window TOP-LEFT — the delivered
   frame is the window's top-left region (title bar + top of client);
   the client right/bottom is sliced. The size-skip gate
   (`WgcCaptureSource.cpp:542-548`) NEVER fires (the clamped surface
   never EXCEEDS the pool — `size_skip=0` across 117k+ live frames), so
   the stream "flowed" carrying the wrong region. The encoder is
   declared at the record geometry (`capture_session_manager.cpp:752`)
   and the clamped frame fits it (pad-never-crop), so nothing errored.
5. **The mapping offset (#7).** `core/input_router.cpp:47-63`
   `mapPoint`: `screen = record origin + logical*dpi/100`, record
   origin = the CLIENT origin. But the DELIVERED frame's (0,0) is the
   WINDOW's top-left (the client mapper `RemoteInputMapper.
   clientAreaPoint` inverse-maps through the frame). Every mapped click
   is therefore offset by the non-client delta (7,31) — clicks land at
   the wrong remote point. **#7 SHARES the #6 root cause:** one geometry
   (the record) disagreed with the frame it was mapping onto.

### Why ba1fbbb was reverted (the constraint honored)

The previous #6 fix (`ba1fbbb`, REVERTED by `9d9c0e9` / merged record
`b80c7c2`) cropped the frame to a client sub-rect, with the crop anchor
scaled by a FRESH `GetWindowRect` read at capture START — ~20 s AFTER
the announce's `GetClientRect` read at window CREATION. A window resize
in between mismatched the announce geometry vs the pool-derived capture
geometry (announced client 465×538 vs pool-derived winrect 466×438 — a
client area CANNOT be taller than its window rect) → the encoder was
fed frames whose geometry mismatched the declared size → the MF H.264
encoder WEDGED ~5-9 s in (P0; frozen at `frames_stored=92/
packets_sent=91` or `272/271`; delivery never recovered). It also never
fixed #6 (the delivered frame was STILL clipped). **This fix does NOT
re-land that crop shape:** no per-frame crop, the pool stays the
request geometry, `win32/capture/WgcCaptureSource.cpp` is UNTOUCHED
(verified — the branch diff has no win32/capture edit). The fix is a
CONSISTENT geometry (one window-state read), not a crop.

### The fix (the minimal geometry-consistency fix)

Make the whole contract the WINDOW rect (= the WGC capture region),
from ONE window-state read:

- **New portable seam `core/stream_geometry.hpp`:** `WindowRects` (the
  window + client rects as read together) + `streamedGeometry()` — the
  DECISION (the streamed geometry IS the window rect). House pattern
  cf. `core/encoder_geometry.hpp` (the decision factored out of the
  Win32-only adapter, unit-testable on macOS).
- **`win32/windows/Win32WindowSource.cpp` `MakeFullInfo`:** read
  `GetWindowRect` + `GetClientRect` TOGETHER (one window-state update —
  the announce-vs-capture consistency requirement), fill `WindowRects`,
  and take the record geometry from `streamedGeometry()` (the window
  rect). The record now IS the capture region.
- **Everything downstream derives from the record** (no further edits
  needed): the announce carries the window rect; the capture pool (sized
  from the record) now COVERS the full-window capture region (no clamp
  crop — #6 fixed); the encoder is declared at the record; the
  input-mapping origin (record x/y) is the frame's own top-left (no
  click offset — #7 fixed). They agree BY CONSTRUCTION.
- **Intended behavior confirmed:** the delivered frame is the FULL
  window (title bar included) — the user sees/moves the whole window,
  and the client-side input mapping (which inverse-maps through the
  delivered frame) is consistent with it. The client tree is UNCHANGED
  (its mapper/geometry/resize consumers work off the announced +
  delivered geometry; verified no client edit is required — the resize
  controller derives its requested size from the local drag + DPI, not
  the announced w/h).
- **Phase 1-4 invariants preserved:** the wedge cure (bounded title
  read, scanner liveness), the leak fix (encoder exhaustion bound), the
  teardown chain, and the bounded-leak philosophy are UNTOUCHED (the
  diff touches no capture_session_manager / WgcCaptureSource / encoder
  logic). No protocol change (the wire schema is identical; the
  x/y/width/height SEMANTICS shift from client to window rect —
  wire-compatible, the client works unchanged). No new deps.

### Regression tests (TDD RED-first)

- **Portable `tests/stream_geometry_test.cpp` (NEW, 3 cases):** the
  streamed geometry IS the window rect (not the client rect); it covers
  the capture region (the #6 clamp rationale); and a frame point
  round-trips to its OWN screen position through the REAL `InputRouter`
  (the #7 fix).
  - **RED (Mac, pre-fix seam wired to the client rect — verbatim):**
    `StreamedGeometry.IsTheWindowRectNotTheClientRect` — `g.x Which is:
    107 / kWinX Which is: 100`, `g.width_px Which is: 452 / kWinW Which
    is: 466`; `StreamedGeometry.StreamedGeometryCoversTheCaptureRegion`
    + `StreamedGeometryInputRoundTrip.FramePointMapsToItsOwnScreenPosition`
    FAILED (the norm offset by the non-client delta). **3/3 FAILED.**
  - **GREEN (post-fix):** **3/3 PASSED.**
- **Win32 `tests/win32_windows_registry_test.cpp`:** the focused
  `RecordGeometryIsTheWgcCaptureRegion` (the record geometry IS
  `GetWindowRect` — the capture region; pre-fix it carried
  `GetClientRect`, which is NOT the capture region for a caption window
  — RED on the Windows runner pre-fix, GREEN post-fix) + the two
  existing geometry assertions updated to the window-rect contract
  (`AnnouncesOwnTopLevelWithUuidIdentityAndGeometry`,
  `ProgrammaticResizeUpdatesRegistryGeometry`). The Windows runner is
  the compile gate for the Win32 targets (NOT RUN on macOS per
  AGENTS.md).

### Verification

- **Mac ctest (FULL clean rebuild — build dir wiped, fresh configure +
  full build):** **446/446 passed, exit 0** (22.17 s) — baseline 443 +
  the 3 new `stream_geometry_test` cases (#403-#405, all GREEN). Win32
  app targets NOT RUN on macOS (compile gate only).
- **PC runner (Windows) full suite at the branch head (`f6e6ac2`), via
  the standard detached runner (WMI launch + log polling, session 0,
  build dir `C:\rwh\build`, checkout `C:\rwh\pc-coherence`):**
  `RWH sha=f6e6ac2b759d4e28bc55366b3bbeae586dcd5c22`, `RWH
  ctest_exit=0`, `RWH status=tests_ok` — **100% tests passed out of
  508**: 502 passed + the 6 EXPECTED desktop-dependent session-0 skips
  (#475 `WgcCapture.HermeticConsentGatedPipeline`, #476
  `WgcCaptureCadence.ProductionCadenceDrivesFrames`, #477
  `WgcCaptureH264.LiveWgcEncodeToH264`, #478
  `WgcCaptureH264.LiveWgcEncodeToMediaChannel`, #485
  `SustainedDelivery.SoftwareEncoderSustainsEncodingAndDelivery`, #504
  `MediaE2E.RealWindowToH264OverMediaChannel`); **0 failed**. 508 =
  baseline 504 + 4 new (the 3 portable `stream_geometry_test` cases
  #403-#405 + the Win32 `RecordGeometryIsTheWgcCaptureRegion` #467).
  The #353 `MediaServerTest.ContinuousFeedMonotonicSeqDeliversEveryFrame`
  known load-flake **PASSED first try (0.09 s)** — the isolated+full
  rerun rule was NOT triggered. Compile gate CONFIRMED: the runner
  rebuilt `[1/11] ...rwh_win32_windows.dir\win32\windows\Win32WindowSource.cpp.obj`
  + `[3/11] ...stream_geometry_test.cpp.obj` (the Mac build does NOT
  compile `Win32WindowSource.cpp`, so the Windows runner is its compile
  gate). Win32 contract verdict: #467
  `RecordGeometryIsTheWgcCaptureRegion` PASSED (2.12 s) + #474
  `ProgrammaticResizeUpdatesRegistryGeometry` PASSED (2.14 s). Live
  host PID 66732 / client 35614 / cua-driver 37106 / test apps left
  untouched throughout.
- **RED reproduction for the integration child:** flipping
  `streamedGeometry()` back to the client rect (or `MakeFullInfo` back
  to `GetClientRect`) re-fails the contract tests — the tests are
  genuine regression guards.

### Post-deploy live verification (`09e5567`, the confounded-issue re-verification)

The P0 memory-leak fix (`HI-BOX-HOST-MEM-LEAK`, merged @ `5ce2257`) is
verified **CURED_UNDER_LOAD**: two ~15.5-min sampled windows under
induced load showed host private commit +941 MB ENTIRELY in discrete
~92-108 MB steps correlating 1:1 with 10 `encoder_recycled` events, FLAT
between steps, no time-based climb; `encoder_recycle_exhausted=0`;
`scanner_liveness` continuous. The same re-verification on the healthy
host found the REAL (non-memory) defects this work addresses + the
separate follow-ups: **#5** `close_app` close_refused (the Calculator
window released 4 s after announce before close), **#7** cursor-mapping
offset (SHARED with this #6 geometry — fixed here), **#9** Notepad
windowless launch reproduces on a healthy host (the Win11 packaged-
Notepad launch path), **#11** only 1 of 3 launched apps streams (a
consequence of #9 + the Calculator window-release). **This work addresses
#6 (+ #7).** #5/#9/#11 are SEPARATE follow-ups.

### Interface-change requests (cross-owner — NOT edited here, single-writer rule)

The fix changes the SEMANTICS of the announced geometry (client rect →
window rect); the wire schema is unchanged. These cross-owner comments
are now stale and should be updated by their owners (no functional
impact; the client works unchanged):

- `protocol/remote_windows.proto` (CONTRACT): the `WindowAnnounce`
  x/y/width_px/height_px comment says "Source client-area geometry" —
  now the WINDOW rect (the capture region). (No wire change.)
- `core/input_router.cpp:50-52` (H-INPUT): the `mapPoint` comment says
  the record carries the "client-area origin" — now the window-rect
  origin (= the frame's top-left). The CODE is correct unchanged
  (`screen = origin + logical*dpi`); only the comment is stale.
- `app/window_emitter.cpp` (app owner): the `buildAnnounce` comment says
  "Client-area geometry in physical pixels (the WGC capture surface)" —
  now the window rect (= the WGC capture surface).
- `core/capture_source.hpp:76` (H-MEDIA): the
  `CaptureSurfaceRequest.width_px/height_px` comment says "expected
  client-area size" — now the window-rect (capture-region) size.
- Client tree (C-WINDOWS/C-CONTRACT): `RemoteInputMapper.swift` /
  `RemoteWindowGeometry.swift` / `ProtocolTypes.swift` comments reference
  "client-area" / the client rect — now the window rect. (Minor
  follow-up: `RemoteWindowResizeController` derives the requested client
  size from the local content size, which under the window-rect frame is
  the window display size — a border-sized inaccuracy in the secondary
  resize flow.)

### Follow-ups

- (a) The integration child reviews the diff + FF-merges + verifies at
  the merged head (re-run the Mac ctest + the PC suite at the merged
  revision).
- (b) Live E2E confirmation (a separate child): the delivered frame is
  the full window (no right/bottom slice) + clicks map to the correct
  remote point (the #6/#7 live gate). NOT run here (the live host PID
  66732 / client 35614 / cua-driver 37106 were left untouched).
- (c) The interface-change requests above (stale cross-owner comments).
- (d) #5/#9/#11 (separate defects from the confounded re-verification).

## HI-BOX-HOST-MEM-LEAK — P0 Windows Host memory leak: keyframe-driven encoder recycles bypassed the exhaustion bound -> unbounded MFT COM-set leak under sustained streaming — MERGED (FF) @ 5ce2257c4a7701d6156bb18919d047676281113b (2026-12-10)

**MERGED (FF) to main @ `5ce2257c4a7701d6156bb18919d047676281113b`**
(base `bc4b391c7423e7e119d02846a4a33b53492579ec`, exactly 2 commits —
`b239d034a69c424eeb6bd38f3ee68f8def1127e4` (fix + regression test + this
record's child entry) and `5ce2257c4a7701d6156bb18919d047676281113b`
(verification record); true fast-forward, merge-base verified before
merge; the branch ref `agent/H-FOUND/HI-BOX-HOST-MEM-LEAK` is KEPT).
The child entry below keeps its historical content; its "LOCAL /
UNMERGED" marker is SUPERSEDED by this record.

**Independent integration review (INTEGRATOR — every claim re-read against
the CODE at `5ce2257`, not the child's self-report):**

- **(a) The fix is real — CONFIRMED.** keyframe_pending handler
  (`core/capture_session_manager.cpp:851-895`, inside the worker lambda
  started at `:826`): prunes `stall_recycles` older than
  `encoder_recycle_window_ms` (`:876-879`), EXHAUSTS via `exhaustEncoder`
  when `size() >= encoder_recycle_max` (`:880-884`), then pushes its own
  timestamp (`:885`). SHARED with the watchdog, not duplicated/divergent:
  `checkEncoderStall` prunes `:1470-1471`, exhausts `:1472-1475`, pushes
  `:1498` — identical window/bound arithmetic on the SAME vector (`:93`),
  same config fields. Worker-thread-only: the handler runs in the worker
  loop; `stall_recycles` is worker-thread-local (`:76-77`, `:870-871`);
  the producer (`requestKeyframe` `:605-618`) only sets the atomic
  `keyframe_pending` + notifies — no cross-thread vector access, no race.
  NOT reset on recycle: `resetStallAccountingForRecycle` (`:134-140`)
  resets ONLY feed/output accounting; `stall_recycles` survives
  (comments `:124-125`, `:892-893`). Consecutive-UNRECOVERED bound stays
  watchdog-only (`unrecovered_recycles` touched ONLY in `checkEncoderStall`
  `:1492-1497`). Bound-reachability: the leak path's measured cadence
  (~2.4 s/cycle, 25/min) makes 3-in-60 s REACHABLE (the watchdog's 30 s
  drain unreachability class does not apply here); the test scales window
  AND period proportionally (max=2, window=5 s, 25 ms drive).
- **(b) Regression test sound — CONFIRMED.**
  `tests/capture_pipeline_test.cpp` `CapturePipeline.KeyframeDrivenRecycleBoundEndsStream`
  drives `mgr.requestKeyframe` — the PRODUCTION entry point (`:605-618`,
  the same call `network/media_server.cpp:519-521` keyframe_hook_ makes);
  not vacuous (5 assertions: exhaustion error, Ended, bounded request
  count, unshare None, leakedSessionCount 0). Watchdog EXCLUDED from the
  test (drive <=3 s < the 10 s default `encoder_stall_watchdog_ms`), so
  exhaustion can only come from the keyframe path. RED-first genuine:
  pre-fix `requestKeyframe` was unbounded (diff shows the old code had no
  window accounting) so the exhaustion wait could never fire — reported
  6,041 ms RED vs 428 ms GREEN; re-measured GREEN 0.47 s at the merge head.
- **(c) No cross-owner edit — CONFIRMED.** Diff touches exactly 4 files
  (`git diff --name-only bc4b391..5ce2257`): `core/capture_session_manager.cpp`
  (+41/-2), `.hpp` (+14/-5), `tests/capture_pipeline_test.cpp` (+80),
  `docs/STATUS.md` (+138) — `core/` = H-FOUND per AGENTS.md, branch role
  matches. `network/media_server.cpp` (H-NET) NOT edited (0-byte diff);
  the interface-change request IS recorded in STATUS.md (drop stale
  `frame_seq < last_sent` silently + resync only for FORWARD gaps — would
  HEAL streams instead of bounding the leak by ending them).
- **(d) Client + protocol untouched — CONFIRMED.**
  `git diff bc4b391..5ce2257 -- remote-windows-client/ remote-windows-host/protocol/`
  EMPTY (0 bytes); proto sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  re-hashed unchanged at the merge head.
- **(e) Bounded-leak philosophy respected — CONFIRMED.** No hard release
  attempted (the SEH 0xc0000005 constraint stands); the fix makes the leak
  BOUNDED via the established `exhaustEncoder` backstop — not a band-aid
  (no commit-limit raise, no periodic restart). No safeguard weakened: the
  .cpp diff is exactly 2 hunks (`:85` field comment, `:850-896` handler);
  `checkEncoderStall`'s consecutive-unrecovered bound + cooldown and the
  Phase 1-4 wedge fixes are byte-unchanged. Residual (documented in the
  child entry): the MEError re-establish + async-envelope recycle sources
  remain unbounded in principle — unchanged by this merge.
- **(f) STATUS.md (rule 4, same commit as the fix `b239d03`) — CONFIRMED.**
  Symptom (measured PID 8772), allocation/free trace
  (`win32/video/h264_encoder_mf.cpp:739` wedged_leaked_), root cause, fix,
  RED-first regression test, verification (Mac 443/443; PC suite NOT RUN
  environment-BLOCKED, honest per rule 2; MSVC compile gate for the diff
  PASSED), confounded sweep results (#5/#9/#11 healthy-host re-run; #13
  screen-level menu-bar automation; #12 add->save not exercised), the H-NET
  interface-change request, AND the machine-urgency + post-deploy PC-suite
  re-run instruction. SHA-citation sweep on added lines: no unresolved
  37-40-hex tokens.
- **(g) End-in-pathological-loop is by design — CONFIRMED.** `exhaustEncoder`
  (`:1563-1586`) ends the session (Ended + error_count + gate discard +
  encoder stop) AND queues `terminated_windows` for the client
  notification (window_remove/share_stopped) — a client in the loop sees
  Ended + notification instead of continuing degraded; the true stream-heal
  is the recorded H-NET request, not silently dropped.

**Verification (integrator — incremental Mac build, no clean rebuild; the
fix child's full clean-rebuild 443/443 evidence stands):** branch head
`5ce2257`: clean incremental build, ctest **443/443** (27.38 s);
`CapturePipeline` 41/41; `KeyframeDrivenRecycleBoundEndsStream` 1/1
(0.47 s). Post-merge head = `5ce2257` (true FF — main fast-forwarded, no
merge commit): targeted ctest re-run **1/1** + `CapturePipeline` **41/41**.
Record commit: targeted ctest re-run after the record commit (docs-only
diff — test binaries unchanged). PC runner full suite: **NOT RUN —
environment-BLOCKED** (rule 2): the degraded evidence host PID 8772
(~196 GB private commit, commit exhaustion) blocks any build/test until
the DEPLOY child restarts it. **DEPLOY follow-up:** restart the host
(frees ~196 GB), then re-run the FULL PC suite at the merged main head via
the standard runner (`prepare -Sha` the merged head; baseline 503 + 1 new
= 504 expected, 6 desktop-dependent skips, #353 known load-flake rerun
rule). The PC checkout was left clean at b239d034 per the fix child.

**Follow-ups recorded:** (1) PC suite re-run at the merged head by the
DEPLOY child after the host restart (above); (2) H-NET interface-change
request for the true stream-heal (media_server stale-drop + forward-gap-only
resync) — routes to H-NET, NOT silently dropped; (3) confounded sweep
#5/#9/#11 healthy-host re-run + #12 add->save + #13 screen-level menu-bar
automation; (4) residual unbounded recycle sources (MEError re-establish,
async-envelope per-batch) documented in the child entry.

**Symptom (measured LIVE on the degraded evidence host PID 8772, image
`bc4b391`, 2026-12-10 ~13:20-13:30Z — read-only sampling, no debugger):**
private commit **111.5 GB and climbing at 2.27 GB/min** on a 64 GB machine
(sweep report caught it at 75.4 GB; it kept growing after the sweep ended),
**18,523 threads** (+352/min), 57,170 handles (+1,078/min). The media
pipeline collapsed with it: `delivered_fps` 46 -> 0.0-1.5, `obsolete_drops`
~30/s sustained (92,747 -> 94,697 in one 65 s window), `frames_stored`
~0.9 fps vs the 42 fps target. The scanner-wedge cure HELD (0 epoch ERRORs,
`scanner_liveness dropped=0`, no crash) — this is a SEPARATE defect.

**Localization (allocation/free trace, code + live evidence):**

1. **The leaked allocation:** every encoder recycle destroys one MFT
   generation. `MfH264Encoder::stop()` sets `wedged_leaked_ = true` on BOTH
   branches (`win32/video/h264_encoder_mf.cpp:739` — the clean EOS+drain
   branch included: releasing a caller-driven used MFT faults the host,
   SEH 0xc0000005 measured 2026-12-01), so the whole COM set + everything
   the MFT holds (lookahead input samples, internal state, worker threads)
   is NEVER freed. This is the DOCUMENTED bounded-leak model
   (`app/PacedMfH264Encoder.hpp` header): bounded ONLY by the recycle
   count.
2. **The unbounded recycle source:** `capture.encoder_recycled` fired
   **25x/min CONTINUOUSLY** (measured over a 60 s window: 25 recycles;
   1,096 total across the run) — while `encoder_stalled` /
   `encoder_recycle_exhausted` events were **ZERO** in the last 30 min.
   The exhaustion accounting (`stall_recycles` sliding window +
   `unrecovered_recycles`, `encoder_recycle_max=3` per 60 s) existed ONLY
   in `checkEncoderStall` (the watchdog). The **keyframe_pending path** —
   the worker-loop handler for client/gap-driven `requestKeyframe()` calls
   (`core/capture_session_manager.cpp`, worker loop) — called
   `encoder->requestKeyframe()` (== full recycle on the paced wrapper)
   with NO bound and NO cooldown. A client keyframe request is also the
   MediaServer gap-resync hook (`network/media_server.cpp` push loop,
   `keyframe_hook_`), so a self-sustaining loop is possible.
3. **The self-sustaining loop (why it never stops):** each recycle's fresh
   generation emits its stream-start IDR, the push loop sends it
   (`keyframes_sent` tracked recycles ~1:1 — 2,018 -> 2,041 in 65 s), and
   the drop-obsolete store slot then holds a frame that reads as a gap
   relative to `last_sent` (stale from the recycled generation's EOS-flush
   burst / pacer-dropped sequence), which RE-ARMS the gap episode ->
   keyframe hook -> recycle again. The loop ran at ~2.4 s/cycle for the
   whole hour.
4. **Per-generation cost (measured):** 2.267 GB/min / 25 recycles/min =
   **~93 MB per leaked MFT generation**, +14 threads, +43 handles per
   generation. (The software MFT's lookahead holds ~18-23 input NV12
   samples + internal encoder state + threads; at the streamed geometry
   that sums to ~93 MB.)

**Root cause:** the bounded-leak model tolerates one leaked MFT COM set per
bounded recycle sequence — but the keyframe-driven recycle path (client
gap-resync hook -> `CaptureSessionManager::requestKeyframe` -> worker ->
full recycle) BYPASSED the session's exhaustion bound entirely, so a
self-sustaining gap-episode loop recycled ~25x/min forever and the "bounded"
leak became unbounded (111 GB+ in ~1 h, paging, pipeline collapse).

**Fix (this branch):** the worker-loop keyframe_pending handler now rides
the SAME sliding-window exhaustion bound as the watchdog: every keyframe-
driven recycle pushes its timestamp into the shared `stall_recycles`
window; when `encoder_recycle_max` recycles fit `encoder_recycle_window_ms`
the session ENDS via the established `exhaustEncoder` backstop
(`encoder_recycle_exhausted` + Ended + client notification). Leak is
bounded per session lifecycle: at most `encoder_recycle_max` (+1 final
stop) COM sets instead of unbounded. The consecutive-UNRECOVERED bound
stays watchdog-only (keyframe recycles on a healthy stream recover
immediately). Files: `core/capture_session_manager.cpp` (worker loop +
field comment), `core/capture_session_manager.hpp` (config comment).
Ownership: `core/` = H-FOUND (this agent, per the AGENTS.md table).

**Regression test (TDD, RED-first):**
`CapturePipeline.KeyframeDrivenRecycleBoundEndsStream`
(`tests/capture_pipeline_test.cpp`) — drives the EXACT production entry
point (`mgr.requestKeyframe`, the same call the media gap hook makes)
repeatedly and asserts the session ends with `encoder_recycle_exhausted`
after at most `encoder_recycle_max` keyframe recycles. RED evidence:
pre-fix the test FAILED (6,041 ms — the exhaustion wait timed out; the
session recycled unbounded, exactly the live behavior). GREEN: 428 ms,
full `capture_pipeline_test` 54/54.

**Verification:**
- Mac ctest @ branch head: **443/443** (baseline 442 + 1 new; the fix is
  portable core — the Win32 MFT backend itself is NOT RUN on macOS per
  AGENTS.md).
- PC runner full suite at head: **NOT RUN — environment-BLOCKED** (honest
  non-PASS per rule 2; do NOT read the partial evidence below as a suite
  pass). The degraded evidence host (PID 8772) consumed the machine's
  commit: at handoff free system commit was **0.4-1.1 GB of a ~208 GB
  limit** with the host at **~196 GB private and climbing ~2.6 GB/min**
  (30k+ threads). The first detached runner attempt at b239d034
  (C:\rwh\diag\ut-b239d034....log) died mid-build under this pressure
  (configure 16:44:28 + partial build 16:44:30-32, no RWH status line,
  no crash event — allocation failure, not a code failure). What IS
  verified on the PC: **MSVC compiled both changed files cleanly**
  (capture_session_manager.cpp.obj + capture_pipeline_test.cpp.obj rebuilt
  16:44:30/31 in C:\rwh\build — the compile gate for this diff passed).
  The full link + 504-test suite must be re-run AFTER the deploy child
  restarts the host (frees ~196 GB commit) — recommended at the merged
  main SHA via the standard runner (baseline 503 + 1 new, 6
  desktop-dependent skips expected, #353 known load-flake rerun rule).
  The checkout C:\rwh\pc-coherence is left at branch head b239d034
  (clean) for the integration child. MACHINE URGENCY: with the leak
  ongoing and pagefile growth outrun, the PC is approaching total commit
  exhaustion — sshd/logins may start failing; the deploy child (or the
  user) should act soon.

**Interface-change request (H-NET, `network/media_server.cpp` — NOT edited
here per the single-writer rule):** the gap-episode logic requests a
resync keyframe for ANY `frame_seq != last_sent + 1` non-keyframe,
including frames OLDER than `last_sent` (stale in the drop-obsolete slot).
A stale older frame needs NO resync (the decoder already has newer
frames); requesting one re-arms the episode after every recycle and is the
loop's self-sustaining trigger. Recommended minimal change: drop stale
frames (`frame_seq < last_sent`) silently; request a resync keyframe only
for FORWARD gaps (`frame_seq > last_sent + 1`). This fix would HEAL the
stream (stay Running through episodes) instead of bounding the leak by
ending the session; the bound in this branch is the P0 leak backstop.

**Residual risk (documented, not fixed here):** the dead-MFT re-establish
inside `PacedMfH264Encoder::encodeFrame` (MEError -> recycle) and the
async-envelope per-batch recycle are also recycle sources; the envelope
path is by design (hardware MFT, documented one-COM-set-per-batch), and
the MEError path did NOT fire during the sweep (0 `encoded_error` events
in 30 min) — but it remains unbounded in principle. The shared-window
bound now at least caps the keyframe/watchdog paths.

**Verification-sweep results confounded by this leak (for the next gate
child):** #5/#9/#11 need a healthy-host re-run (the host was leaking and
the pipeline collapsed mid-sweep); #13 needs screen-level menu-bar
automation (not exercisable through the degraded host); #12 add->save was
not exercised. The scanner-wedge results (0 epoch ERRORs, dropped=0, no
crash) are UNAFFECTED and stand.

**Live host note:** PID 8772 (image `bc4b391`) remains DEGRADED at ~120 GB
private commit — it is the leak's evidence; NOT restarted, NOT killed
(this child does not deploy). The deploy child restarts it after this
branch merges. No debugger attached; no dumps deleted; PC left ON.

## HI-BOX-SCANNER-WEDGE-PHASE4 — scanner-wedge PHASE 4: correct bounded title read + hook-thread death never silent + scanner-dead watchdog — MERGED (FF) @ 98fae1c804b3e6d24d88cd5e3b63f703142f63a7 (2026-12-10)

**MERGED (FF) to main @ `98fae1c804b3e6d24d88cd5e3b63f703142f63a7`**
(base `91e9d954ed31f5d2a482691533a9caa4c498b4b1`, exactly 2 commits —
`76c9a84911a6695588b0a6435c963a0ef5ce0e2f` (correct bounded title read +
hook-thread robustness) and `98fae1c804b3e6d24d88cd5e3b63f703142f63a7`
(scanner-dead watchdog); true fast-forward, merge-base verified before
merge; the branch ref `agent/H-FOUND/HI-BOX-SCANNER-WEDGE-PHASE4` is KEPT).
The child entry below keeps its historical content; its "LOCAL / UNMERGED"
marker is SUPERSEDED by this record.

**Independent code review (INTEGRATOR — every claim re-read against the CODE
at `98fae1c`, not the child's self-report):**

- **(a) Truncation mechanism — CONFIRMED.** The reverted `1dc8802` hunk read
  `SendMessageTimeoutW`'s RETURN VALUE as data: `const DWORD_PTR len =
  SendMessageTimeoutW(hwnd, WM_GETTEXTLENGTH, ...)` then `int length =
  static_cast<int>(len);` — the return is a success BOOL (1), the real length
  was in `len_result` and was never read. Probe (`C:\rwh\diag\probe-title-read.cpp`,
  present on the PC runner, verified read-only: E1–E5 + FIX + danger sections)
  documents return=1/lpdwResult=18 for an 18-char title. The new read
  (`Win32WindowSource.cpp:69-93`) takes the result from `copied_result`
  (`:72,:76,:89` — "the REAL result") and uses the return ONLY as the
  success flag (`:77 if (ok == 0)`). Matches documented Win32 behavior
  (SendMessageTimeoutW returns BOOL; message result via lpdwResult).
- **(b) Correct bounded read — CONFIRMED.** ONE `SendMessageTimeoutW(WM_GETTEXT,
  SMTO_ABORTIFHUNG, 250ms)` (`:73-76`, `kTitleReadTimeoutMs=250` `:68`);
  buffer `max_chars+2` wchars with `wParam=max_chars+1` (`:71,:74`) — safe
  under either wParam reading; final clamp `:90`. Timeout → graceful EMPTY
  title (`:78-88 return std::wstring()`), once-per-hwnd log via
  `std::set<HWND> timeout_logged` (`:82-85`, hook-thread-only access
  documented `:65-66`). A timed-out title is empty, never partial/garbage.
  UAF safety: probe danger section proves a timed-out WM_GETTEXT is
  cancelled by the OS (delivered-after-pump=0); plus the hook thread only
  reads OTHER-process windows (address-space isolation) — second bound.
- **(c) Hook-thread robustness — CONFIRMED.** All three entry points guarded:
  WinEvent callback `try/catch` (`:355-366`, counted+logged
  `window_event_exception`, spam-capped at 20), initial_scan (`:376-381`,
  `initial_scan_exception`), kScanNowMsg RunScan (`:396-405`, counted+logged
  `scan_exception`, capped). Pump exit logged UNCONDITIONALLY at `:417-418`
  with `exit_reason` covering every path: `wm_quit` (`:387`),
  `getmessage_error` (`:391`), default `hook_failed` (`:336`, SetWinEventHook
  failure skips the loop). Catch blocks only count/log — no state mutation,
  the ~2s level-triggered reconcile converges missed events.
- **(d) Scanner-dead watchdog — CONFIRMED.** Worker switched to timed
  `pop_for` 2s poll (`AppController.cpp:471-483`); staleness check only on
  idle timeout (`:486-494`), `capture.scanner_dead` with `last_scan_seq` +
  `stale_ms` ONCE per episode (`scanner_dead_logged` `:480,:487,:493`), reset
  on every scan item (`:502-505`). Scan cadence 2000ms default
  (`Win32WindowSource.hpp:117`) << 60000ms threshold → no false positives in
  normal operation. Watchdog check is O(1) on the idle path — does not block
  item processing. `stop()` wakes a blocked `pop_for` promptly
  (`dispatch_queue.hpp:146-153` notify_all + predicate `:128-129`). 3
  portable tests (`dispatch_queue_test.cpp:190,205,221`) pin
  timeout/immediate/stop-wake; existing push/pop/stop/overflow/coalesce
  tests unchanged and green in the 442-test run.
- **(e) #459 + wedge test — CONFIRMED (test logic).** #459
  `AnnouncesOwnTopLevelWithUuidIdentityAndGeometry`
  (`win32_windows_registry_test.cpp:367`) unchanged; the new read returns the
  FULL title (probe FIX section proves the exact algorithm). NEW
  `TitleReadOfNonPumpingOwnerWindowIsBounded` (`:428`) is RED-by-construction:
  a window on an alive-but-not-pumping thread; the Sink records `SCAN n=`
  only AFTER a full enumeration incl. the bounded title read of that window
  (`:166-167` onScan → onEventRecorded; `RunScan` enumerates then emits), so
  with the old unbounded read the hook thread blocks in the first scan and no
  further SCAN line appears (wait times out); with the bounded read the scan
  completes. Not vacuous: the non-pumping window IS enumerated (top-level,
  `IsTopLevelTrackable` = non-child, `Win32WindowSource.cpp:140-143`) and its
  title read IS exercised (MakeFullInfo `:155`). PC evidence: #462 [OK]
  2186ms, #463 [OK] 3212ms (fix-child run; Win32-gated, NOT RUN on Mac).
- **(f) Hook-path audit — CONFIRMED (spot-check).** The only message-SENDING
  window APIs on the hook path were GetWindowTextLengthW/GetWindowTextW
  (cross-thread WM_GETTEXT* sends); now replaced by ONE bounded
  SendMessageTimeoutW. Spot-checked classifications in MakeFullInfo/HandleEvent
  (`:147-203`): GetWindowThreadProcessId, GetClientRect, ClientToScreen,
  GetDpiForWindow, IsWindowVisible/Enabled, IsIconic, IsZoomed,
  GetForegroundWindow, GetWindow/GetAncestor, GetClassNameW, GetWindowLongPtrW,
  EnumWindows — all local window-object/desktop reads, no message send to the
  owning thread.
- **(g) Rule-9 hygiene — CONFIRMED.** New log tokens carry window-ids/
  counters/stages/reasons only: `title_timeout hwnd=0x...` (`:84`),
  `window_event_exception event=%lu n=%llu` (`:363`), `scan_exception
  n=%llu` (`:402`), `scanner_thread_exited reason=%s` (`:417`),
  `capture.scanner_dead {last_scan_seq, stale_ms}` (`AppController.cpp:489-491`).
  No title text or window contents in any new log line.
- **(h) Phase 1-3 invariants — CONFIRMED.** `WgcCaptureSource.cpp` UNCHANGED
  (diff file list contains no wgc file); the bounded joins + deferred
  teardown + dispatch hand-off + encoder observability are untouched.
  `Win32WindowSource.cpp` IS changed (the fix target — intentional). No
  synchronous-contract regression: `stop_streaming` not in the diff; the
  dispatch worker's item processing remains UNBOUNDED by design (documented);
  stop() still ends the worker promptly.
- **(i) Pre-existing C4244 — CONFIRMED not branch-introduced.** The
  `class_ascii` construction line (`win32_windows_registry_test.cpp:384` at
  head) is byte-identical at base `91e9d95` (verified via git show; the branch
  only shifts it by the 2 added includes).
- **(j) STATUS.md rule 4 — CONFIRMED.** Both commits update STATUS.md in the
  same change (76c9a84 +137 lines, 98fae1c +25). Truncation mechanism
  recorded, INVARIANT stated ("hook thread's per-message work bounded by
  construction; any death logged within ~60s"), record-not-fixed items present.

**Verification (INTEGRATOR, Mac):** clean-rebuild ctest at branch head
`98fae1c`: **442/442 passed** (baseline 439 + 3 new pop_for tests; the 3
ran green individually). Post-merge head (identical tree, FF): **442/442**.
Record commit: **442/442**. Win32-gated targets (title read, wedge test,
watchdog log path) are NOT RUN on macOS — recorded honestly; the fix child's
PC full-suite run at head (503/503, #459 [OK] #462/#463 [OK]) is the Windows
evidence and the DEPLOY child re-runs the full suite at the final head.
Protocol untouched: `remote-windows-client/` + `remote-windows-host/protocol/`
diff EMPTY; both proto copies sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` unchanged.

**FOLLOW-UPS (recorded, not fixed here):**

1. **Acceptance remains the LIVE E2E gate.** The wedge fix is verified by
   unit tests + probe only; the decisive proof is the next live E2E on the PC
   (launch-burst churn through close, scanner_liveness heartbeat continuing,
   no `scanner_thread_exited` with a non-wm_quit reason).
2. **The exact `91e9d95` wedge trigger stays a HYPOTHESIS** until the next
   live E2E: the bounded title read removes the only unbounded send on the
   hook path (class-immune), but the 09:55:22Z freeze was localized to the
   hook thread, not proven to be the title read. The new
   `scanner_thread_exited` + `capture.scanner_dead` markers will localize any
   residual death from OUTSIDE without guessing.
3. **The scanner-dead watchdog is Win32-gated** (ProductionWindowSink is
   inside `#ifdef _WIN32`, `AppController.cpp:291-888`) — the
   `capture.scanner_dead` log path is exercised only by live E2E on the PC;
   only the portable `pop_for` semantics are unit-tested on Mac.
4. **Record-not-fixed (scope, carried from the child entry):** (a) 20.6s
   first-launch `capture.dispatch_slow` latency (returned, not a wedge —
   triage item); (b) `encoder_recycled`-without-`encoder_stalled` semantics
   (a `reason` field would disambiguate client-keyframe vs stall recycles —
   deferred); (c) issue #6 clipping (announced 465×538 vs captured 452×401,
   pre-existing); (e) the wedge is NOT close-phase-specific on this image
   (scanner died at LAUNCH churn; close exposed it).

## HI-BOX-SCANNER-WEDGE-PHASE4 — scanner-wedge PHASE 4: the 1-char title-truncation mechanism RESOLVED (probe-verified) + CORRECT bounded title read + hook-thread death never silent — LOCAL / UNMERGED (branch `agent/H-FOUND/HI-BOX-SCANNER-WEDGE-PHASE4`, base `91e9d95`) — SUPERSEDED by the MERGED record above

**The decisive live E2E on image `91e9d95` (host PID 14384, wedged-LIVE)
localized the residual wedge to the window-source HOOK THREAD** (the
`capture.scanner_liveness` heartbeat — emitted by the hook thread in
`onScan` every 15th scan — froze at 09:55:22Z and stayed silent 12.5+ min
through the close AND a second launch; the dispatch worker was demonstrably
ALIVE through 09:55:50Z, drained a 20.6 s `dispatch_slow` event + a 2.3 s
scan, both RETURNED, then went idle because the hook thread stopped
producing). The wedge window (09:55:22–09:55:50Z) was the **LAUNCH-burst
window churn** (charmap + transient 5×5 helper creates/destroys) — so on this
image the wedge is **NOT close-phase-specific**; close merely exposed it (the
destroy notification never reached the queue). The teardown layer
SELF-PROVED healthy (the first capture session ran the full clean chain
`stop_enter → 6×teardown_stage → [wgc] stop → couninitialize`).

### ROOT CAUSE of the 1-char title truncation — RESOLVED (probe-verified, not guessed)

The Phase-3 bounded `ReadWindowText` (commit `1dc8802`, reverted in `00fef07`)
truncated the announced title to `"R"` (PC test #459). The mechanism is
**code-confirmed** with a standalone in-process Win32 probe
(`C:\rwh\diag\probe-title-read.cpp`, built + run on the PC runner — no
debugger, per the wedged-live-host constraint):

- **`SendMessageTimeoutW`'s RETURN VALUE IS A SUCCESS FLAG** (`1` = sent &
  processed, `0` = timed-out/failed) — **NOT the message result.** The actual
  result (for `WM_GETTEXT`: the number of characters copied) is written to
  `*lpdwResult`.
- Probe evidence (window titled `RWH-Test-Main-7952`, 18 chars, owner thread
  pumping, read from a second thread):
  - `SendMessageTimeoutW(WM_GETTEXTLENGTH)` → **return `1`, `lpdwResult` `18`**
  - `SendMessageTimeoutW(WM_GETTEXT, wParam=2)` → **return `1`, copies 1 char**
  - plain `SendMessageW(WM_GETTEXT, 64)` → `18` (plain `SendMessageW` DOES
    return the message result — that is the difference that misled Phase-3)
  - `GetWindowTextLengthW`/`GetWindowTextW` → `18`
- **The reverted bug:** `int length = static_cast<int>(len);` read the RETURN
  value (`1`) as the length → `WM_GETTEXT(wParam=2)` copied 1 char → the
  announced title truncated to `"R"`. The `len == 0 && len_result == 0`
  timeout disambiguation was built on the same misreading.

**Any future attempt MUST read `*lpdwResult`, never the `SendMessageTimeoutW`
return value.** (Recorded here so the mistake is not repeated.)

### THE FIX (this branch) — correct bounded title read + hook-thread robustness

`remote-windows-host/win32/windows/Win32WindowSource.cpp` (owner: H-FOUND):

1. **`ReadWindowText` is now ONE bounded `SendMessageTimeoutW(WM_GETTEXT)`**
   with `SMTO_ABORTIFHUNG` + a 250 ms cap, reading the REAL result from
   `*lpdwResult` (probe section G confirms the exact algorithm returns the
   FULL 18-char title). Buffer protocol: `wParam = max_chars + 1`, a
   `max_chars + 2`-wchar buffer (safe under either reading of wParam), final
   clamp on the copied count. On timeout → graceful **EMPTY-title fallback**
   (display-only degradation; the registry + ~2 s reconcile converge — window
   notifications are level-triggered), reported once per hwnd to stderr
   (`[wsource] title_timeout`).
2. **Hook-thread robustness (covers the thread-DIED reading):** the WinEvent
   callback and the scan pump are wrapped so a throwing handler/scan can NOT
   silently kill the hook thread (counted + logged, `[wsource]
   window_event_exception` / `scan_exception`); the pump loop logs its exit
   reason unconditionally (`[wsource] scanner_thread_exited reason=wm_quit |
   getmessage_error | hook_failed`) — **a dead scanner is never silent.**

**Safety verified (probe section F):** a `WM_GETTEXT` sent via
`SendMessageTimeoutW` that TIMES OUT is **cancelled by the OS — it is NOT
delivered to the owner thread afterwards** (probe: delivered-after-pump = 0).
So freeing the title buffer on timeout is safe (no late-write use-after-free).
The product's hook thread also only reads OTHER-process windows
(EnumWindows top-levels; the host's own probe windows are message-only), where
the owner thread cannot write the caller's buffer at all (address-space
isolation) — a second independent bound on the hazard.

### HOOK-PATH AUDIT (every window API on the hook thread, classified)

`RunScan`/`HandleEvent`/the WinEvent callback touch: `EnumWindows`,
`IsTopLevelTrackable`→`GetWindowLongPtrW`, `GetWindowThreadProcessId`,
`GetClientRect`, `ClientToScreen`, `GetDpiForWindow`, `IsWindowVisible`,
`IsWindowEnabled`, `IsIconic`, `IsZoomed`, `GetForegroundWindow`,
`GetWindow`/`GetAncestor`, `GetClassNameW` — **all LOCAL window-object /
desktop reads (no message send to the owning thread)** — and
`ReadWindowText` (`GetWindowTextLengthW`/`GetWindowTextW` → WM_GETTEXT*),
**the ONLY message-SENDING window API on the hook path** (a cross-thread
`SendMessage` to the window's owner thread). Confirmed: the title read is the
sole sender; it is now bounded. (This matches the Phase-3 audit's surviving
candidate.)

### INVARIANT (stated per the task)

**The hook thread's per-message work is bounded by construction** — no
unbounded send (the title read is a 250 ms `SendMessageTimeoutW`), no
unbounded wait, no unlogged exit (the pump logs its exit reason; a throwing
handler/scan is caught + counted). A wedged or dead hook thread can no longer
silently kill the scanner; if it dies, host.log says so
(`[wsource] scanner_thread_exited`), and a hung window degrades ONE title to
empty (`[wsource] title_timeout`) instead of dead-stopping the scan.

### SCANNER-DEAD WATCHDOG (dispatch worker) — distinguishes hook-dead from worker-dead from OUTSIDE

The `capture.scanner_liveness` heartbeat lives ON the hook thread, so a
SILENT heartbeat cannot tell "hook dead" from "worker dead" from outside —
exactly the ambiguity the 2026-12-10 E2E hit. This phase moves a liveness
detector onto the DISPATCH WORKER (the thread guaranteed alive while the app
runs):

- `core/dispatch_queue.hpp` (owner: H-FOUND, portable): new **timed
  `pop_for(out, timeout)`** + `stopped()` — the worker no longer blocks
  forever in `pop()` with no way to see a silent producer. `stop()` still
  wakes a blocked `pop_for` promptly (`cv_.notify_all`).
- `app/AppController.cpp` `dispatchWorkerLoop` (owner: H-* module, Win32-
  gated): wakes every 2 s while idle; if **no scan item has arrived for
  60 s**, logs **`capture.scanner_dead`** ONCE per staleness episode with
  `last_scan_seq` + `stale_ms` (window-id/counter only — never title text).
  A scan item resets the watchdog. The next live E2E therefore reads
  `capture.scanner_dead` (hook dead) vs a growing `queued` in the heartbeat
  (worker wedged) vs a silent host (both dead) WITHOUT guessing.

Portable unit coverage: `pop_for` timeout / immediate-return / stop-wake are
tested in `tests/dispatch_queue_test.cpp` (Mac-runnable). The full
`capture.scanner_dead` log fires only on the Windows runner (the worker is
`#ifdef _WIN32`); it is exercised by the next live E2E.

### TESTS

- **#459 `AnnouncesOwnTopLevelWithUuidIdentityAndGeometry`** — the regression
  the revert cured; the new read returns the FULL title (probe section G
  proves the algorithm). MUST pass on the PC runner.
- **NEW `TitleReadOfNonPumpingOwnerWindowIsBounded`**
  (`win32_windows_registry_test.cpp`) — the wedge-class regression: a window
  whose owner thread is alive but NOT pumping. The Sink records a `SCAN n=..`
  line only AFTER a full enumeration (every per-window title read) returns;
  the test waits for the scan count to keep advancing after the non-pumping
  window exists. With the old unbounded read the hook thread blocks inside the
  first scan and no further SCAN line appears (RED); with the bounded read the
  scan completes (GREEN).

### RECORDED — NOT FIXED (scope; for triage)

- **(a) First-launch latency:** the 20.6 s `capture.dispatch_slow` event item
  (launch → `share_ok` ≈ 21 s vs the same-second `window.announced`) is a
  first-launch latency triage item (the share/start event carries the
  first-session re-anchor + encoder smoke). It RETURNED (not a wedge).
- **(b) `encoder_recycled` semantics:** 6 `capture.encoder_recycled` with ZERO
  `encoder_stalled`/`recovered` lines during the healthy video flow — these
  are almost certainly CLIENT-KEYFRAME-REQUEST recycles (the chokepoint hook
  covers `requestKeyframe == full recycle`), NOT stall recycles. A `reason`
  field (`client_keyframe`/`stall`/`me_error`/`batch`) on
  `capture.encoder_recycled` would disambiguate (deferred — not trivial here).
- **(c) Issue #6 clipping:** announced 465×538 vs captured 452×401 with
  bottom/right-clipped delivery (pre-existing, unchanged).
- **(d) Transient bursts are now visible** as `encoder_recycled` (the
  correlation works).
- **(e) The wedge is NOT close-phase-specific on this image** — the scanner
  died at LAUNCH churn; close exposed it.

### VERIFICATION

Mac portable ctest baseline 439/439 (the title-read fix + wedge test are
Win32-only; the portable layer is untouched). PC runner: full suite at head
(baseline 499 + the new wedge test; #350 known-load-flake isolated+full rerun
rule; the 6 desktop-dependent skips expected); #459 MUST pass. Win32-only
targets are NOT RUN on Mac. (Exact numbers in the branch's build log.)

## HI-BOX-CLOSE-FREEZE-PHASE3 — close-phase freeze PHASE 3: dispatch-layer hardening (hook thread NEVER runs the pipeline) + encoder lifecycle observability — MERGED (FF) @ fea3fe11c3b0e4e3d024366fdf147cc2fa127bfb (2026-12-10)

**MERGED (FF) to main @ `fea3fe11c3b0e4e3d024366fdf147cc2fa127bfb`**
(base `83023832482f62890721995847e779dc52a9b34a`, exactly 3 commits —
`1dc88029277e0884051bd645d526b0c4502756d2` (dispatch hand-off + encoder
observability), `00fef07f32478f5c35b496363f60acf46c001715` (revert of the
bounded title read — PC #459), `fea3fe11c3b0e4e3d024366fdf147cc2fa127bfb`
(docs verification); true fast-forward, merge-base verified before merge;
the branch ref `agent/H-FOUND/HI-BOX-CLOSE-FREEZE-PHASE3` is KEPT). The
child entry below keeps its historical content; its "LOCAL / UNMERGED"
marker is SUPERSEDED by this record.

**Independent code review (INTEGRATOR — every claim re-read against the CODE
at `1dc8802`/`00fef07`/`fea3fe1`, not the child's self-report):**

- **(a) DispatchQueue semantics — CONFIRMED.** `core/dispatch_queue.hpp`:
  FIFO event order = deque push_back/pop_front (`:98`, `:112-113`) — a
  Destroy can never be reordered after its Create (pinned by
  `DispatchQueue.FifoEventOrder`); scan coalescing = push scans `items_`
  from the BACK and replaces the newest pending scan IN PLACE (`:83-89`) —
  newest snapshot supersedes, no drop counted, events keep their relative
  order around it (`ScanCoalescingKeepsNewest`,
  `ScanCoalesceKeepsEventOrder`, `ScanCoalesceUnderFullQueue`); overflow =
  drop OLDEST + count (`items_.pop_front(); ++dropped_total_`, `:91-97`;
  `OverflowDropsOldestAndCounts`); stop wakes the blocked popper
  (`stopped_` under `mu_` + `cv_.notify_all()`, `:118-124`; pop predicate
  `stopped_ || !items_.empty()`, `:110`; `StopWakesBlockedPopper`);
  push-after-stop stays safe (the queue remains a valid locked container;
  pop returns false; `PushAfterStopIsSafe`). The capacity bound is REAL:
  `kDefaultCapacity = 256` (`:67`), ctor clamps 0→1 (`:69-70`), and the
  `size() >= capacity_` check precedes every non-coalescing push_back
  (`:91`). Mutex discipline: `push`/`pop` hold `mu_` ONLY for the
  container operation — no logging, no window API, no outward call under
  the lock (overflow logging happens in `pushWithOverflowLog` AFTER push
  returns, `AppController.cpp:432-451`).
- **(b) Hook thread ONLY enqueues — CONFIRMED.** `onWindowEvent`
  (`AppController.cpp:381-396`) builds a `DispatchItem` + pushes + returns;
  `onScan` (`:399-421`) pushes + the every-15th-scan heartbeat; no
  registry-apply/manager/emitter call remains on either. The ONE remaining
  hook-thread registry touch is `onScanStarted`'s `eventSequence()` (`:398`)
  — a cheap mutex-held sequence read, no outward calls (documented as
  intentional in the code comment). The residual hook-thread title read
  (`GetWindowTextLengthW`/`GetWindowTextW`, `Win32WindowSource.cpp:34,40`
  `ReadWindowText`) is the REVERTED-TO-BASELINE version — the net diff of
  `win32/windows/Win32WindowSource.cpp` between base and head is ZERO
  bytes — and its residual risk is DOCUMENTED (STATUS "Residual
  (unmitigated) candidate" + follow-up 2 below), not silently ignored.
- **(c) Dispatch worker runs the ENTIRE sink pipeline — CONFIRMED.**
  `dispatchWorkerLoop` (`AppController.cpp:456-483`) pops and runs
  `registry->applyEvent` / `registry->reconcile` → `handleNotifications`
  = `syncLaunchSessions` + `drainTerminatedStreams` + the
  `processNotification` loop (capture manager + emitter, `:485-489`).
  Grep confirms the worker loop is the ONLY caller of
  `handleNotifications` (`:461`, `:463`). Nothing wedgeable remains on the
  hook thread besides the documented residual title read (b).
- **(d) Worker lifecycle + dtor-join exposure — CONFIRMED (exposure = the
  pre-existing class, documented in code).** Ctor spawns the worker
  (`:359-361`); it is inert until items arrive, and items can only arrive
  after every public pointer is assigned AND `window_source.start()` ran
  (wiring `:1217-1245` precedes `start` `:1304` — verified). Teardown:
  explicit `window_sink.stopDispatch()` right after `window_source.stop()`
  (`:1414-1415`), BEFORE the signaling emitter / capture manager / registry
  are destroyed by scope teardown; the dtor's `stopDispatch()` (`:370`) is
  a defensive no-op when the explicit call ran. EXPOSURE VERDICT: if the
  worker is wedged on an item, the join blocks indefinitely — the code
  says so explicitly: "Item processing is UNBOUNDED by design (a wedged
  item blocks shutdown-join like every existing thread join in this
  codebase)" (`:453-455`). This is the SAME exposure class as the Phase-2
  teardown thread (Phase-2 record follow-up 4): pre-fix a pipeline wedge
  dead-stopped `window_source.stop()`'s hook-thread join; post-fix the same
  wedge dead-stops `stopDispatch()`'s worker join. No NEW exposure, no
  bound added; the scanner_liveness/dispatch_slow markers localize it.
- **(e) Coalesce/drop re-convergence via the scan — CONFIRMED.**
  `WindowRegistry::reconcile` re-emits both directions: "Missed CREATE: the
  scan is the recovery path" → `insertNew` → Announce
  (`window_registry.cpp:801-804`); "Missed DESTROY: tracked but absent from
  the scan" → `removeRecord("unavailable")` → Remove (`:897-900`). Scan
  cadence default 2000 ms (`Win32WindowSource.hpp:117`). A dropped Remove
  is re-detected by the next scan (window gone from the snapshot); a
  dropped announce is re-announced (window absent from the registry). Scan
  items carry their own `scan_started_at` baseline so the worker never
  reads the registry on the hook thread's behalf.
- **(f) The `00fef07` revert is byte-identical to baseline — CONFIRMED.**
  `git diff 8302383..fea3fe1 -- remote-windows-host/win32/windows/Win32WindowSource.cpp`
  is EMPTY (0 bytes) — no stray hunks; the bounded-title-read attempt is
  fully gone and the 1-char-truncation regression (#459) is closed. The
  revert mechanism (raw `WM_GETTEXT` via `SendMessageTimeoutW` vs
  `GetWindowTextW` buffer/count semantics) stays UNRESOLVED — recorded as
  a do-not-repeat constraint (follow-up 2).
- **(g) Encoder observability — CONFIRMED.** `onEncoderRecycled` fires at
  the paced wrapper's `recycle()` CHOKEPOINT
  (`PacedMfH264Encoder.hpp:356-377`, hook at `:376`) — grep confirms
  ZERO `->recycle(` call sites outside the wrapper, and EVERY recycle path
  rides it: (1) MEError re-establishment in `encodeFrame` (`:426`),
  (2) batch-envelope recycle (`:458`), (3) `requestKeyframe` (`:494`) —
  which covers BOTH the client keyframe request AND the manager's
  proactive stall recycle (the manager calls `encoder->requestKeyframe()`
  — `capture_session_manager.cpp:812`, `:840-850` deferred worker path).
  Fires even when `ensureInner()` failed (the recycle DID happen). Chain
  intact: wrapper → `CountingSink::onEncoderRecycled`
  (`capture_session_manager.cpp:162-163`; CountingSink IS the wrapper's
  `real_sink_`, `:716-717`) → `noteEncoderRecycled` (`:1596-1604`, outside
  the lock like its siblings) → `encoded_sink` = `resume_log_sink`
  (`AppController.cpp:1103`) → logs `capture.encoder_recycled`
  (`:1074-1080`). The `onEncoderRecovered` PRODUCTION override
  (`:1067-1073`) closes the wedge-residual-review-pattern item-3 monitoring
  gap (was a default no-op no app sink overrode). Thread contract:
  `recycle()` runs on the encoder worker thread (same contract as
  `onEncodedFrame`/`onEncoderError`). Rule 9: fields = window id only —
  never payload/OS text.
- **(h) Instrumentation semantics — CONFIRMED.** `capture.scanner_liveness`
  every 15th scan (~30 s at the 2 s cadence, `AppController.cpp:413`),
  fields `{scan_seq, queued, dropped}`; `capture.dispatch_overflow` WARN on
  the FIRST drop then every 50th (`:432-451`), fields `{dropped, queued}`;
  `capture.dispatch_slow` WARN >2000 ms (`:475`), fields `{kind, ms}`.
  The localization claims are derivable from the emitted fields alone:
  heartbeat STOPS ⇒ hook-thread wedge; heartbeat CONTINUES with GROWING
  `queued` ⇒ dispatch-worker wedge (a wedged item never returns —
  dispatch_slow only names steps that EVENTUALLY return); `dropped` > 0
  with stable `queued` ⇒ worker keeps up, desktop outpaced it.
- **(i) Safeguards unchanged — CONFIRMED.** The 9-file diffstat touches no
  safeguard code: the `capture_session_manager.cpp` diff is purely
  ADDITIVE (+18: CountingSink forward + `noteEncoderRecycled`) — the
  b80c7c2 exhaustion accounting, 89b3c85 teardown semantics, 7bc84ca WI2
  queue, 0bbeffe wedge fix, and 2c0d61b Phase-2 deferred teardown +
  markers are all intact (the Phase-2 marker tokens still occur: 5 hits in
  `capture_session_manager.cpp`, 25 in `WgcCaptureSource.cpp`; the diff's
  only "exhaust" match is an additive comment line). ORDERING CLAIM
  CONFIRMED: `capture.unshare_queued` is emitted inside
  `syncLaunchSessions` (`AppController.cpp:666-671`), which now runs ONLY
  on the dispatch worker — a destroy that never produces `unshare_queued`
  is a dispatch-layer block; one that produces it without
  `window_released` is a teardown-layer block.
- **(j) No synchronous-contract regression — CONFIRMED (the "no existing
  tests updated" claim is honest).** `ProductionWindowSink` is app-layer
  WIN32-only code (`rwh-host` target, `CMakeLists.txt:186-191` under
  `if(WIN32)`) — NO portable test exercises it; the tests that mention it
  (`capture_pipeline_test`, `resize_service_test`,
  `win32_windows_registry_test`) use their OWN test-local sinks driving the
  `WindowSourceSink` interface directly (the other mentions are comments
  "mirrors ProductionWindowSink"). No test depends on the pipeline running
  synchronously on the caller's thread. Shutdown ordering is explicit and
  correct (`stopDispatch` after `window_source.stop()`, before emitter /
  manager / registry destruction — `:1401-1415` + teardown-order comment).
  The Phase-2 teardown queue is unaffected (`requestUnshare` is still
  called from the worker via `syncLaunchSessions` — still deferred, still
  bounded); `stop_streaming` keeps its synchronous `unshareWindow`
  (signaling thread, not the scanner). Test counts reconcile: Mac
  439 = 432 + 7, PC 499 = 492 + 7 — zero existing tests modified.
- **Proto/client integrity — PASS.** `git diff 8302383..fea3fe1 --
  remote-windows-host/protocol remote-windows-client` EMPTY; proto sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  identical in host canonical + client pinned snapshot.
- **Doc SHA sweep — PASS.** The branch diff cites exactly two 40-hex SHAs
  (`3173afe...`, `8302383...`); both resolve via
  `git rev-parse --verify <sha>^{commit}`.

**Independent RED reproduction (INTEGRATOR — scratch worktree at base
`8302383`, ONLY `tests/dispatch_queue_test.cpp` + the
`tests/CMakeLists.txt` entry copied from the branch, fresh configure,
build of the test target — the queue unit RED is the honest portable RED;
the wedge CURE's acceptance is the live E2E gate, follow-up 1):**

```
Building CXX object tests/CMakeFiles/dispatch_queue_test.dir/dispatch_queue_test.cpp.o
.../tests/dispatch_queue_test.cpp:28:10: fatal error: 'core/dispatch_queue.hpp' file not found
   28 | #include "core/dispatch_queue.hpp"
      |          ^~~~~~~~~~~~~~~~~~~~~~~~~
1 error generated.
gmake: *** [Makefile:400: dispatch_queue_test] Error 2   (build exit=2)
```

**Integration verification (INTEGRATOR, Mac):**

- CLEAN rebuild at branch head `fea3fe1`: build dir wiped, fresh configure
  (Release), `cmake --build -j` exit 0 (zero compile errors; only
  pre-existing gtest char8_t / nv12_convert / duplicate-library warnings),
  FULL portable ctest: **439/439 passed, exit 0, 27.74 s** (baseline 432 +
  the 7 new `DispatchQueue` cases #112-#118 — all Passed). Post-merge
  clean rebuild + rerun at main head `fea3fe1`: **439/439 passed, exit 0,
  28.00 s**. NEW BASELINE: **Mac 439 / PC 499**. This merge-record commit
  is docs-only — test-equivalent per house rule. Win32-only targets
  (`rwh-host`, `Win32WindowSource.cpp`, `PacedMfH264Encoder.hpp`) are NOT
  RUN on macOS by design (root AGENTS.md) — the Windows runner is their
  compile gate.
- Windows-side evidence at `00fef07` (code head; `fea3fe1` is docs-only /
  code-identical) is CHILD-REPORTED: PC runner build_ok; full suite
  "100% tests passed out of 499" on the clean rerun; FIRST run 498/499 —
  `MediaServerTest.ContinuousFeedMonotonicSeqDeliversEveryFrame` (#350)
  flaked under load → passed in isolation + full rerun clean → RECORDED
  FLAKE per the known-flake rule; #459
  `Win32WindowsRegistryTest.AnnouncesOwnTopLevelWithUuidIdentityAndGeometry`
  passes in isolation post-revert (it FAILED at `1dc8802` — the cause of
  the revert). The integrator re-ran no PC commands (scope: Mac rebuild +
  merge only); the DEPLOY child re-runs the PC runner at the merged head.
  The DECISIVE acceptance is the live E2E gate (follow-up 1).

**FOLLOW-UPS (recorded at merge):**

1. **DEPLOY the merged head + run the LIVE E2E close-phase gate = the
   DECISIVE acceptance for this hardening.** Next children: close_app →
   (i) `capture.unshare_queued` + `capture.window_released` + `[wgc] stop`
   (or a residual marker per the extended matrix: `scanner_liveness`
   heartbeat STOPS ⇒ hook-thread wedge — prime suspect the residual
   `GetWindowText*` title read; heartbeat CONTINUES with growing `queued`
   ⇒ dispatch-worker wedge — `dispatch_slow` names the step), (ii)
   `window_remove` emitted + client video window tears down, (iii)
   `streams→0`, (iv) a subsequent launch announced ~1-2 s WITHOUT host
   restart + re-share flows. Scanner liveness is an INVARIANT: zero window
   events after a close = automatic FAIL.
2. **Residual UNMITIGATED candidate: the hook-thread title read
   (`GetWindowTextLengthW`/`GetWindowTextW`, `Win32WindowSource.cpp:34,40`)**
   — if the next E2E localizes a hook-thread wedge (heartbeat stops), this
   is the prime suspect (weakened by: charmap is a separate PROCESS and
   `GetWindowText*` against other-process windows uses an internal send
   timeout). The bounded-version regression mechanism (raw `WM_GETTEXT` via
   `SendMessageTimeoutW` truncated the announced title to 1 char where
   `GetWindowTextW` did not — buffer/count semantics difference) is
   UNRESOLVED: do NOT repeat the swap without resolving it.
3. Test-count baseline update: **Mac 439 / PC 499** (baseline +7 per
   tree). `MediaServerTest.ContinuousFeedMonotonicSeqDeliversEveryFrame`
   (#350) = recorded load flake (recurring CI noise; passed isolated + on
   full rerun at `00fef07`).
4. Dispatch-worker exposure (review verdict (d)): overflow drops under
   desktop overload are SAFE by design (level-triggered convergence
   backstop; the `dropped` counter is observable via
   `capture.dispatch_overflow` + `scanner_liveness`); the dtor-join for a
   WEDGED worker is UNBOUNDED — the same exposure class as the Phase-2
   teardown thread, documented in code (`AppController.cpp:453-455`), NOT
   a new exposure.
5. Transient delivery bursts (11 in ~1.5 min at image `8302383`,
   self-recovering 2-10 s, keyframe-resend-terminated) = delivery-cadence
   TRIAGE item — the next run correlates them with the now-wired
   `capture.encoder_recovered` / `capture.encoder_recycled` events.
6. #6 clipping re-fix still OPEN (465x538 announced vs 452x401 captured
   vs bottom/right-clipped delivered; the 137 px shortfall exceeds
   title-bar + borders).
7. The `onEncoderRecovered` monitoring gap is now CLOSED (production
   override wired, `AppController.cpp:1067-1073`) — remove it from open
   lists.
8. The wedged-live host PID 7208 (2026-12-10 evidence, image `8302383`)
   recovers via the deploy's in-place restart (sanctioned pattern) —
   PRESERVE its stderr `C:\rwh\diag\host-stderr-8302383.log` + host.log
   epoch first. The live session (host 7208 wedged-LIVE, client 35614,
   cua-driver 37106, charmap PIDs incl. 3744) was untouched by this
   integration.

## HI-BOX-CLOSE-FREEZE-PHASE3 — close-phase freeze PHASE 3: dispatch-layer hardening (hook thread NEVER runs the pipeline) + encoder lifecycle observability — LOCAL / UNMERGED (2026-12-10) — SUPERSEDED by the MERGED record above

**Branch:** `agent/H-FOUND/HI-BOX-CLOSE-FREEZE-PHASE3` (base main
`83023832482f62890721995847e779dc52a9b34a` — the Phase-2 integration head).
Fix child — NEVER merges; the integration child merges.

**The decisive live E2E (image `8302383`, host PID 7208, 2026-12-10) FAILED
with the block UPSTREAM of ALL Phase-2 instrumentation.** Phase-2 deferred the
CAPTURE TEARDOWN off the dispatch thread, but the dispatch thread itself
dead-stopped BEFORE any Phase-2 marker could fire.

### Dispatch-liveness timeline (from the LIVE wedged host's host.log epoch — read-only SSH greps)

| time (Z) | event | significance |
|---|---|---|
| 07:39:08 | `session.launch` charmap + `window.announced d79846bd` (465x538) SAME SECOND + `capture.unshare_queued ab1689cf trigger=registry_remove` (5x5 helper) | marker machinery PROVEN working |
| 07:39:28 | `capture.encoder_selected` + `capture.share_ok d79846bd` + 4x `gate_rejected` (new 0x0 windows b217e1a6/dfe3b196/588045c7/82f12a79) | **hook thread's LAST log** |
| 07:39:44–07:41:11 | 11 transient delivery bursts (self-recovering 2–10 s, keyframe-resend-terminated) | encoder churn — INVISIBLE in host.log (the gap this change closes) |
| 07:43:16 | `session.close_app state=ok` (charmap exited, window destroyed) | **ZERO dispatch output after this** — no `unshare_queued` (neither `registry_remove` NOR `session_gone`), no `window_released`, no `window_remove` |
| 07:43:17→19 | last flowing tick → frozen tick (`frames_stored=7937 packets_sent=7918 packets_delta=0 delivered_fps=0.0 streams=1`) | byte-identical at 07:51:40 (189+ frozen ticks) |
| 07:47:56 | second `session.launch state=started` + charmap.exe PID 3744 CONFIRMED created | **ZERO `window.announced`/capture/gate events in 4+ min** (first launch announced same-second) |

stderr `host-stderr-8302383.log` holds EXACTLY TWO `[wgc]` lines, both at
capture start: `[wgc] start d79846bd ... err=none size=452x401` and
`[wgc] worker_parked d79846bd ... ts_us=start+29µs` — NO stop, NO
`stop_enter`, NO close-window `worker_parked`, NO `teardown_stage`, NO
`join_timeout`. Host alive/Responding/66MB throughout; heartbeats + media_stats
continued (media/signaling threads healthy). Client video window 9271 never tore
down (no `window_remove` ever emitted). Crash-watch clean.

**Localization (evidence-derived):** `capture.unshare_queued` ABSENT for the
close ⇒ the dispatch never reached the queue step ⇒ the block is BEFORE
`requestUnshare`'s log — in the notification-reception/dispatch layer itself.
BOTH the destroy path (no `unshare_queued`) AND the announce path (second launch
unannounced) are dead ⇒ the single hook thread (which handles BOTH events and
scans) blocked, or the hook delivery itself died. The Phase-2 bounded-teardown
code was NEVER ENTERED — its markers cannot narrow further from outside. The
pre-fix #1 wedge signature is fully reproduced (unmatched `[wgc] start`, frozen
stats, zero window events, dead stream registered).

### Audit of the pre-marker dispatch path (every lock/wait/socket-write, both threads)

The hook thread ran the ENTIRE sink pipeline synchronously per message:
`PostThreadMessageW → pump → (hook callback → HandleEvent → MakeHwndInfo/
MakeFullInfo → sink->onWindowEvent)` and `(kScanNowMsg → RunScan → EnumWindows
+ MakeFullInfo per window → sink->onScan)`; the sink then ran
`registry->applyEvent/reconcile → syncLaunchSessions → drainTerminatedStreams →
processNotification loop (capture_mgr->onRegistryNotification → emitter->
onNotification → explicit-share gate → shareWindow/startSession)`.

Candidates tested against the timeline:

- **H2 (Phase-2 teardown thread stuck in ab1689cf's unshareWindow holding
  `teardown_mu`/`impl_->mu` that the dispatch path needs) — REFUTED as
  trigger.** All THREE `unshare_queued` events of the epoch (4451ac00 07:26:31,
  581302a5 + ab1689cf 07:39:08) were NEVER-SHARED windows (gate_rejected /
  never announced) → `unshareWindow` early-returns at the no-session check
  (`capture_session_manager.cpp:483`). The teardown thread did 3 no-op unshares
  and parked; it never entered the slow path, so it held no lock the dispatch
  path needed.
- **H3 (emitter `sendEnvelope` blocking on a full socket buffer — flagged by
  the Phase-2 audit, never addressed) — REFUTED.** The signaling worker stayed
  healthy through 07:47:56: it processed `close_app` (07:43:16) and the second
  `launch` (07:47:56) WITH replies, and logged inbound heartbeats every ~5 s
  through 07:56. Every reply rides the SAME per-connection `send_mutex_` the
  emitter's `broadcastToPaired` uses — a dispatch-thread block inside
  `sendAll`/`send_mutex_` would have stalled the worker's next reply send and
  frozen inbound processing. It did not.
- **Registry lock (`window_registry.cpp` single `mu_`) — cleared.** All
  operations are short critical sections with NO outward calls under the mutex
  (no sink/callback/`std::function` member in the registry) — it cannot be
  held indefinitely.
- **LaunchService lock (`catalog_service.cpp` `mu_`) — cleared.** `sessions()`
  is a map-copy snapshot; `sweep()` (called from the signaling thread's
  heartbeat path, `SessionAuth.cpp:508`) holds the mutex only across
  `GetExitCodeProcess`-class liveness checks (non-blocking). No indefinite
  holder.
- **Manager locks — cleared as permanent holders.** `teardown_mu` is held by
  `startSession` on the HOOK thread itself (self-deadlock impossible) and by
  the (idle — see H2) teardown thread; `impl_->mu` is short everywhere; the
  encoder worker's recycle paths are drain-budget-capped and the 11 bursts
  self-recovered by 07:41:11. `startSurface` is BOUNDED (`WgcCaptureSource.cpp
  :1025` `start_cv.wait_for` + `joinWorkerBounded("start_timeout")` at :1031).
- **The ONLY message-SENDING window API on the hook path — `GetWindowTextLengthW`/
  `GetWindowTextW` (`Win32WindowSource.cpp ReadWindowText`, called from
  `MakeFullInfo` and the NAMECHANGE event path) — the surviving unbounded
  wait.** For a cross-thread window these send `WM_GETTEXTLENGTH`/`WM_GETTEXT`
  to the OWNING thread; a window whose owner thread is ALIVE BUT NOT PUMPING
  blocks them FOREVER. The scan reads every top-level window's title every ~2 s;
  one such window dead-stops the hook thread — and with it BOTH the event path
  and the scan path (same thread), exactly matching the timeline (charmap was
  healthy — it was producing 45 fps frames until 07:43:17 — so the hung owner
  was some OTHER desktop window, plausibly one of the four 0x0 windows that
  appeared at 07:39:28 or a system window). **The exact stuck step is NOT
  provable from code + logs alone (no dumps permitted on the wedged-live
  host).** The bounded-title-read mitigation for THIS candidate was attempted
  and REVERTED (regression — see fix item 2); it remains a residual
  unmitigated candidate. The dispatch hand-off (item 1) is the class-immune
  hardening for the PIPELINE class, sound as an invariant regardless of which
  surviving candidate is real.

### The fix — scanner liveness becomes a DISPATCH-LAYER invariant

Phase-2 made the scanner liveness an invariant at the TEARDOWN layer (defer
capture teardown off the dispatch thread). Phase-3 makes it an invariant at
the DISPATCH layer itself: **the window-source hook thread NEVER executes
anything that can wedge.**

1. **Dispatch hand-off (`core/dispatch_queue.hpp` + `ProductionWindowSink`).**
   The sink now hands every notification to a dedicated DISPATCH WORKER thread
   through a BOUNDED queue (`core::DispatchQueue`, capacity 256). The hook
   thread ONLY enqueues (`onWindowEvent`/`onScan` push + return; `push()`
   never waits on anything that can wedge — the queue mutex is held only for
   the container operation, no outward calls under it). The worker runs the
   FULL pipeline unchanged (registry apply/reconcile + syncLaunchSessions +
   drainTerminatedStreams + the notification loop). Correctness of
   drop/coalesce: window notifications are LEVEL-TRIGGERED state — the ~2 s
   reconciliation scan is the convergence backstop, so (a) events keep FIFO
   order (a Destroy is never reordered after the Create it removes), (b) scans
   COALESCE (the newest full snapshot supersedes any pending scan — a scan is
   a snapshot, not a delta), (c) overflow drops the OLDEST item and COUNTS it
   (`capture.dispatch_overflow`). Teardown ordering: `stopDispatch()` runs
   right after `window_source.stop()` (producer stopped) and BEFORE the
   signaling emitter / capture manager / registry are destroyed by scope
   teardown (the worker processes items that call `emitter->...`).
2. **Bounded window-text reads — ATTEMPTED, THEN REVERTED (regression).**
   A `SendMessageTimeoutW`-based bounded `ReadWindowText` (250 ms for
   `WM_GETTEXTLENGTH`/`WM_GETTEXT`) was implemented but caused a CONFIRMED
   regression: PC test #459
   `Win32WindowsRegistryTest.AnnouncesOwnTopLevelWithUuidIdentityAndGeometry`
   deterministically truncated the announced title to 1 char (`rec.title`
   `=="R"` vs `"RWH-Test-Main-<pid>"`; fails in isolation too, not a load
   flake). Raw `WM_GETTEXT` via `SendMessageTimeoutW` is NOT equivalent to the
   proven `GetWindowTextLengthW`/`GetWindowTextW` path, and the exact mechanism
   is NOT confirmable without a debugger (prohibited on the wedged-live host).
   Per the STOP rule it was REVERTED to the proven baseline; `ReadWindowText`
   is back to `GetWindowTextLengthW`/`GetWindowTextW`. **Residual (unmitigated)
   candidate:** the hook-thread title read remains the one message-SENDING
   window API on the hook path — for a cross-thread window whose owner is
   alive-but-not-pumping it can still block. Mitigating context: charmap (the
   wedge-era window) is a separate PROCESS, and `GetWindowText*` against
   other-process windows uses an internal send timeout, so this candidate is
   weaker than it first appears. (The remaining window APIs —
   `IsWindowVisible`, `GetWindowRect`, `GetClientRect`, `GetClassNameW`,
   `GetWindowLongPtrW(GWL_STYLE)`, `EnumWindows`, `ClientToScreen`,
   `GetForegroundWindow` — are local structure reads, no cross-thread send.)
3. **Guarantee vs. unproven.** GUARANTEED: the dispatch WORKER (registry apply
   + syncLaunchSessions + drainTerminatedStreams + the notification/emitter
   loop + capture manager) no longer runs on the hook thread — a wedge in ANY
   of those steps can no longer dead-stop the event/scan path (the hook thread
   only enqueues and keeps pumping). UNPROVEN (needs the live E2E): which
   specific step wedged the Phase-2-era hook thread — the hardening is
   class-immune for the PIPELINE class, not a confirmed single-mechanism cure;
   and the hook-thread title read (item 2, reverted) remains a residual
   unmitigated candidate. The instrumentation below localizes ANY residual
   block on the next run.

### Instrumentation — the next live E2E localizes ANY residual block

- **`capture.scanner_liveness` (host.log, hook thread, every 15th scan ≈ 30 s):**
  `{scan_seq, queued, dropped}`. A heartbeat that STOPS localizes the hook
  thread (window-API/pump wedge); a heartbeat that CONTINUES with a GROWING
  `queued` localizes the dispatch worker (a sink-side step wedged); `dropped`
  > 0 with stable `queued` = the worker keeps up but the desktop outpaced it
  (overflow drops — level-triggered convergence).
- **`capture.dispatch_overflow` (host.log, WARN, first drop then every 50th):**
  `{dropped, queued}` — a growing counter localizes a wedged/slow dispatch
  worker.
- **`capture.dispatch_slow` (host.log, WARN, item processing > 2 s):**
  `{kind, ms}` — if a slow item eventually RETURNS, this localizes the slow
  step; a WEDGED item never returns (the heartbeat's growing `queued` covers
  that case).
- The Phase-2 teardown-chain markers (`capture.unshare_queued` →
  `capture.window_released` → `[wgc] teardown_stage` → `[wgc] join_timeout`)
  are UNCHANGED and now sit BEHIND the dispatch hand-off (a destroy that never
  produces `unshare_queued` is a dispatch-layer block; one that produces it
  without `window_released` is a teardown-layer block).

### `worker_parked` semantics — RESOLVED (per-surface-start, NOT once-gated)

`worker_parked` (`WgcCaptureSource.cpp:850`) is emitted at the surface
worker's IDLE-WAIT entry — once per surface START. The worker then blocks on
`stop_cv` until `requestStop` (`:851-852`): it is NOT in a re-park loop, so
"the worker never re-parked" is NOT a clue — the worker legitimately parks for
the whole stream (frames flow via the WGC frame-handler callback →
`onCapturedFrame` → session queue → encode worker; static-content cadence runs
on the dedicated cadence thread; the surface worker's only jobs are start +
keep-alive + teardown). ONE line for a ONE-session run is CORRECT and expected.
The Phase-2 diagnostic worked exactly as designed: `worker_parked` present +
NO `teardown_stage` ⇒ `requestStop` NEVER arrived ⇒ the block is UPSTREAM of
`requestStop` (the manager/dispatch side) — which is precisely where Phase-3
localized it. No emission change needed; the scanner_liveness heartbeat now
covers worker/pump liveness directly.

### Encoder lifecycle observability — the active blind spot CLOSED

The run's ~20 stderr `[h264-enc] selected=H264 Encoder MFT` + `smoke ok` pairs
had exactly ONE host.log counterpart (`capture.encoder_selected` — the
adoption report is gated to once per session, `PacedMfH264Encoder.hpp`
`adoption_reported_` CAS) and ZERO recycle/recovered events, so the 11
transient bursts could not be correlated with encoder churn from host.log
alone (the recorded `onEncoderRecovered` follow-up, now manifesting). Wired:

- **`capture.encoder_recovered` (INFO):** `IEncodedFrameConsumer::
  onEncoderRecovered` (hook existed, default no-op) now overridden in the
  production `resume_log_sink` — closes the stall→recycle→recovery loop (the
  manager fires it at most once per stall episode, `noteEncoded`).
- **`capture.encoder_recycled` (INFO):** NEW hook
  `IEncodedFrameConsumer::onEncoderRecycled`, fired at the paced wrapper's
  `recycle()` CHOKEPOINT (`PacedMfH264Encoder.hpp`) — covers EVERY recycle
  path (manager proactive stall recycle / client keyframe request, since
  `requestKeyframe` == full recycle while data is in flight / backend MEError
  re-establishment). Chain: wrapper → `CountingSink` →
  `CaptureSessionManager::noteEncoderRecycled` → `encoded_sink` →
  `resume_log_sink`. Fires on the encoder worker thread (the sink-callback
  thread contract); structured tokens only (rule 9).
- **Already wired (unchanged):** stall (`capture.encoded_error
  reason=encoder_stalled ...`), exhausted (`capture.encoded_error
  reason=encoder_recycle_exhausted` + `capture.stream_end_notified`), selected
  (`capture.encoder_selected`).

### Recorded, NOT fixed (scope discipline)

- **Transient bursts:** 11 episodes in the first ~1.5 min (07:39:44–07:41:11),
  then ~2 min clean; all self-recovering 2–10 s with keyframe-resend
  termination. The now-wired `encoder_recycled`/`encoder_recovered` events
  correlate these with encoder churn on the next run.
- **#6 clipping still OPEN:** announced 465x538 vs `[wgc] start` capture
  452x401 vs delivered content bottom/right-clipped (Copy/Close not visible);
  the 137 px height shortfall exceeds title-bar + borders.

### Acceptance criteria (next live E2E gate)

After ONE clean `close_app`: (i) evidence appears — `capture.unshare_queued` +
`capture.window_released` + `[wgc] stop` (or a residual marker per the
extended localization matrix); (ii) `window_remove` emitted + client video
window tears down; (iii) `streams`→0 within ~30–60 s; (iv) a subsequent launch
announced within ~1–2 s WITHOUT host restart + re-share flows. **Scanner
liveness at the DISPATCH layer is the invariant (zero window events after a
close = automatic FAIL).**

### Verification (at head `00fef07`)

- **Mac portable ctest: 439/439 PASS** (baseline 432 + 7 new
  `dispatch_queue_test` cases — FIFO event order, overflow drop-oldest + count,
  scan coalescing (newest wins), coalesce keeps event order, coalesce under a
  full queue, stop wakes a blocked popper, push-after-stop safe). TDD: the
  test was written RED first (missing `core/dispatch_queue.hpp` → compile
  fail), then GREEN. Re-verified at `00fef07` after the title-read revert (the
  revert touches only the Win32-only `Win32WindowSource.cpp` + this doc — no
  Mac effect). Win32-only targets (AppController.cpp, Win32WindowSource.cpp,
  PacedMfH264Encoder.hpp) are NOT RUN on macOS by design — the Windows runner
  is their compile gate.
- **PC runner build + unit-tests at head `00fef07`:** build `build_ok`; full
  suite unit-tests **499/499 `tests_ok`** on the clean rerun (baseline 492 + 7
  dispatch_queue). The FIRST full run was 498/499:
  `MediaServerTest.ContinuousFeedMonotonicSeqDeliversEveryFrame` (#350) flaked
  under load → passed in isolation on rerun AND the full rerun was clean →
  classified a RECORDED FLAKE per the KNOWN FLAKE RULE. The bounded-title-read
  regression test #459
  `Win32WindowsRegistryTest.AnnouncesOwnTopLevelWithUuidIdentityAndGeometry`
  PASSES in isolation after the revert (it FAILED at `1dc8802` — the cause of
  the revert). (Build tree `C:\rwh\build`, runner `C:\rwh\rwh-runner.ps1`.)

## HI-BOX-CLOSE-FREEZE-PHASE2 — close-phase freeze PHASE 2: deferred capture teardown off the dispatch thread (scanner-liveness invariant) + chain-localizing instrumentation — MERGED (FF) @ 3173afe8e45eeed0dbc88ba56b572d2b86a86e57 (2026-12-10)

**MERGED (FF) to main @ `3173afe8e45eeed0dbc88ba56b572d2b86a86e57`**
(base `448931828a0f647f3d1acf09761becbaca46ec42`, exactly 2 commits —
`2c0d61b815581d7652c7eb45f7e2395de8df3911` (code) +
`3173afe8e45eeed0dbc88ba56b572d2b86a86e57` (docs evidence); true
fast-forward, merge-base verified before merge; the branch ref
`agent/H-FOUND/HI-BOX-CLOSE-FREEZE-PHASE2` is KEPT). The child entry below
keeps its historical content; its "LOCAL / UNMERGED" marker is SUPERSEDED by
this record.

**Independent code review (INTEGRATOR — every claim re-read against the CODE
at `2c0d61b`/`3173afe`, not the child's self-report):**

- **(a) Queue design — CONFIRMED.** Dedicated mutex: `Impl` declares
  `teardown_queue_mu` SEPARATELY from `mu`/`teardown_mu`
  (`capture_session_manager.cpp:191-201`, comment: "Locked SEPARATELY …
  the queue push must NEVER wait on a lock a wedged teardown holds").
  `requestUnshare` (`:549-556`) takes `teardown_queue_mu` ONLY for the
  push + `notify_one` — no adapter/encoder/worker calls, no `teardown_mu`
  under it → can never block on a wedged teardown. `drainTeardownQueue`
  (`:565-585`) pops front + erases under the queue mutex (`:573-576`) and
  runs `unshareWindow` OUTSIDE it (`:582`) → the queue mutex is NEVER held
  during teardown execution. Each queued id is popped exactly once (single
  consumer, erase-at-pop).
- **(b) Teardown-thread lifecycle — CONFIRMED (claim: same dtor exposure
  as pre-deferral).** Ctor-spawned eagerly (`:220`, "so the FIRST queued
  teardown never races thread creation"); dtor sets the stop flag under
  the queue mutex (`:233`), notifies, and JOINS (`:236`) BEFORE the
  all-session sweep (`:252`) — the sweep is a superset (pending queue
  entries are covered; `unshareWindow` idempotent). Exposure check: a
  PERMANENTLY wedged in-flight `unshareWindow` (OS-internal step before
  any bounded join) blocks the dtor join — but pre-deferral the sweep
  itself called `unshareWindow` inline on the dtor thread (`:252`), so a
  wedge there hung the destructor identically: NO new exposure, NO bound
  added. Minor note: the dtor comment's "every wait inside unshareWindow
  is bounded" is true for the manager-side joins (`joinAndRelease`
  `:327-329`, `worker_join_timeout_ms`) but the adapter's `stopSurface`
  OS-internal steps are NOT manager-bounded — that is exactly the
  documented residual (teardown thread can wedge; scanner + client
  unaffected), not a behavioral concern.
- **(c) Both dispatch entry points defer; stop_streaming stays
  synchronous; no double-teardown race — CONFIRMED.** Remove branch:
  `requestUnshare(n.window_id)` (`capture_session_manager.cpp:1038`, was
  inline `unshareWindow`); vanished-session loop:
  `requestUnshare(rec.window_id)` + `capture.unshare_queued
  trigger=session_gone` (`app/AppController.cpp:543-547`);
  `stop_streaming` KEEPS the synchronous `unshareWindow` through
  `CaptureSessionStopperAdapter::stop` (`AppController.cpp:1010` — the
  service expects a sync result; the signaling thread is not the scanner).
  Race analysis: all paths converge on `unshareWindow`, serialized by
  `teardown_mu` (`:479`); a second caller for the same id finds no session
  → `None` (idempotent, `:483-484`); window ids are fresh UUIDs
  (`window_registry.cpp:237` makeUuid — no id reuse/ABA) and a destroyed
  window produces no further notifications → a queued unshare can never
  race a re-share. Duplicates idempotent.
- **(d) Instrumentation — CONFIRMED (rule-9 clean + matrix derivable).**
  host.log: `capture.unshare_queued {window, trigger=registry_remove}`
  (`AppController.cpp:417`), `{trigger=session_gone}` (`:543`), and
  `capture.window_released {window}` via the encoded sink's
  `onWindowReleased` (`:856`). stderr: `stop_enter` logged at
  `stopSurface` entry BEFORE the `impl_->mu` acquisition
  (`WgcCaptureSource.cpp:1096` vs the lock at `:1099` — verified by
  reading the code order); `worker_parked` at the worker's idle-wait
  ENTRY before `stop_cv.wait` (`:850`); `teardown_stage=<stage>` ×6
  (`:871/875/881/891/901/938` — cadence_join/frame_wait/event_detach/
  session_close/pool_close/couninitialize), surfaced independently of
  `join_timeout`. Tokens carry window id + stage + timestamp only — no
  window contents/typed text/secrets (rule 9). Every matrix cell is
  derivable from the emitted lines: clean → queued → released +
  `[wgc] stop`; queued-without-released ⇒ wedge inside `unshareWindow`;
  `stop_enter` ABSENT (with queued present) ⇒ block between manager queue
  and adapter; `stop_enter` present, no worker line ⇒ requestStop/join;
  `worker_parked` without `teardown_stage` ⇒ requestStop never arrived;
  `teardown_stage=X` without `[wgc] stop` ⇒ worker wedged at stage X.
- **(e) Phase-1 bounded joins intact (second layer) — CONFIRMED.** The
  entire diff's deletions in `capture_session_manager.cpp` are the ctor
  body line and the inline `unshareWindow` call in the Remove branch
  (numstat 91+/2-); `joinAndRelease` (`:327`, bounded by
  `worker_join_timeout_ms` `:329`), `leakSessionEntry`, and the worker-exit
  handshake are byte-unchanged; the `WgcCaptureSource.cpp` diff is purely
  ADDITIVE instrumentation (36+/0-) — `joinWorkerBounded`/`join_timeout`/
  `worker_exited` untouched.
- **(f) Safeguards unchanged — CONFIRMED.** The 6-file diffstat contains
  only the reviewed hunks; no watchdog, b80c7c2 exhaustion, 89b3c85
  teardown-semantics, 7bc84ca WI2-queue, or 0bbeffe wedge-fix code is
  touched or weakened (24 `stall_watchdog|exhaust|worker_join_timeout`
  sites present at head; the wedge-fix re-verification PASSED pre-close in
  the same live run — `0bbeffe` holds).
- **(g) The TWO updated tests — CONFIRMED legitimate, NOT weakened.**
  `ParentRetentionDialogDestroyStopsOnlyDialog`: synchronous
  `EXPECT_FALSE(fx.mgr->isShared(idd))` replaced by
  `ASSERT_TRUE(waitFor([&] { return !fx.mgr->isShared(idd); }))` with the
  stateOf/stopCount assertions PRESERVED — release is still REQUIRED, now
  bounded (the house bounded-wait idiom: persistent fact, 2 ms poll, 5 s
  cap, final `pred()` re-check — not a fixed sleep, not a removed
  assertion). `SourceClosedExhaustsBoundedAttempts`: same substitution for
  "Remove still cleans up". Both encoded the OLD inline contract (the
  teardown is now asynchronous BY DESIGN — the intended behavior change).
- **(h) The THREE new tests — CONFIRMED genuine.** `WedgingStopSource::
  stopSurface` enters (`entered_` flag) then sleeps 1 h forever — the
  wedged OS-internal step, the close-phase wedge class. Test 1 runs
  `requestUnshare` on a separate thread + `waitFor(..., 3000)`; on block
  it detaches + leaks and FAILs with the EXACT production symptom
  ("dispatch-thread dead-stop"); Test 2 drives the REAL production entry
  point `onRegistryNotification(Remove)`; both then assert
  `entered()` within 3000 ms (the deferred teardown RUNS — the queue does
  not drop it). Timing: healthy path observed 13-18 ms vs the 3000 ms
  bound (>100× margin); the failure path is deterministic (permanent
  wedge), not racy; the bounded-leak model (never destroy the manager)
  avoids the dtor-join hang by design. `DeferredUnshareExecutesFull
  Teardown` exercises the FULL healthy deferred teardown (adapter
  `stopCount>=1` + `!isShared` + state != Running). All five fix-touched
  tests pass in the integrator's clean runs.
- **Proto/client integrity — PASS.** `git diff 4489318..3173afe --
  remote-windows-host/protocol remote-windows-client` EMPTY; proto sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  identical in host canonical + client pinned snapshot.

**Independent RED reproduction (INTEGRATOR — scratch worktree at
`2c0d61b`, both seams flipped to pre-deferral inline semantics
(`requestUnshare` → `unshareWindow`; Remove branch → `unshareWindow`),
fresh build, both wedge tests):**

```
[  FAILED  ] CapturePipeline.RequestUnshareNeverBlocksDispatchThreadOnWedgedAdapter (3003 ms)
requestUnshare blocked on a wedged adapter teardown — the dispatch-thread dead-stop (HI-BOX-CLOSE-FREEZE-PHASE2)
[  FAILED  ] CapturePipeline.RemoveNotificationDefersTeardownOffDispatchThread (3012 ms)
onRegistryNotification(Remove) blocked on a wedged adapter teardown — the dispatch-thread dead-stop (HI-BOX-CLOSE-FREEZE-PHASE2)
[==========] 2 tests from 1 test suite ran. (6016 ms total)
[  PASSED  ] 0 tests.  [  FAILED  ] 2 tests
```

Matches the child's RED (3011/3003 ms) — the tests genuinely pin the
pre-fix dispatch-thread dead-stop.

**Integration verification (INTEGRATOR, Mac):**

- CLEAN rebuild at branch head `3173afe`: build dir wiped, fresh configure
  (RelWithDebInfo), `cmake --build -j8` exit 0 (zero compile errors; only
  pre-existing gtest char8_t/duplicate-library warnings), FULL portable
  ctest: **432/432 passed, exit 0, 27.78 s**. Post-merge re-run at main
  head `3173afe`: **432/432 passed, exit 0, 28.05 s**. NEW BASELINE:
  Mac 432 (was 429) / PC 492 (was 489). This merge-record commit is
  docs-only — test-equivalent per house rule. Win32-only targets NOT RUN
  on macOS by design (root AGENTS.md).
- Windows-side evidence at `2c0d61b` is CHILD-REPORTED (PC runner
  build_ok with compile gates for all three changed Win32 files; unit
  tests "100% tests passed out of 492", ctest_exit=0, log
  `C:\rwh\diag\ut-2c0d61b815581d7652c7eb45f7e2395de8df3911.log`; the
  5 fix-touched tests all Passed; flake rule NOT triggered). The integrator
  re-ran no PC commands (scope: Mac rebuild + merge only); the DEPLOY child
  re-runs the PC runner at the merged head. The DECISIVE acceptance is the
  live E2E gate below.

**FOLLOW-UPS (recorded at merge):**

1. **DEPLOY the merged head + LIVE E2E close-phase gate = the DECISIVE
   acceptance for this hardening.** Next children: close_app → (i)
   `[wgc] stop` OR a residual-wedge marker per the localization matrix,
   (ii) `window_remove` emitted + client video window tears down,
   (iii) `streams→0`, (iv) a subsequent launch announced within ~1-2 s
   WITHOUT host restart + re-share flows. Scanner liveness is an
   INVARIANT: zero window events after a close = automatic FAIL.
2. If a residual wedge occurs, the instrumentation NAMES the exact step
   (matrix in the child entry above): queued-without-released ⇒ inside
   `unshareWindow`; `stop_enter` absent ⇒ between manager queue and
   adapter; `worker_parked` without `teardown_stage` ⇒ requestStop never
   arrived; `teardown_stage=X` without `[wgc] stop` ⇒ worker wedged at X —
   that names the next narrower fix target.
3. Test-count baseline update: **Mac 432 / PC 492** (baseline +3 per tree).
4. Teardown-thread exposure: a PERMANENTLY wedged in-flight `unshareWindow`
   blocks the dedicated teardown thread (the stream may leak; scanner +
   client unaffected — the invariant holds); the dtor join exposure equals
   the pre-deferral code (the sweep called `unshareWindow` inline).
5. Transient delivery bursts RECURRED at higher frequency in the
   2026-12-10 run (~7 in 2.5 min, self-recovering 2-10 s, keyframe-resend
   terminated — the V6-class gap-cascade signature): delivery-cadence
   TRIAGE item, NOT fixed here.
6. #6 clipping re-fix still OPEN (announced 465x538 vs capture 452x401).
7. `onEncoderRecovered` production-override monitoring gap still OPEN
   (wedge-residual review pattern item 3).
8. The wedged-live host PID 12124 (2026-12-10 evidence) recovers via the
   deploy's in-place restart (sanctioned pattern) — the live session was
   untouched by this integration.

## HI-BOX-CLOSE-FREEZE-PHASE2 — close-phase freeze PHASE 2: deferred capture teardown off the dispatch thread (scanner-liveness invariant) + chain-localizing instrumentation — LOCAL / UNMERGED (2026-12-10) — SUPERSEDED by the MERGED record above

**Branch:** `agent/H-FOUND/HI-BOX-CLOSE-FREEZE-PHASE2` (base main
`448931828a0f647f3d1acf09761becbaca46ec42` = the Phase-1 integration merge).
**Status: LOCAL / UNMERGED** — a fix child never merges; the INTEGRATION
child reviews, re-verifies, and FF-merges at the branch head.

### The defect Phase 1 did NOT cover — decisive live evidence (image `4489318`)

Decisive E2E gate (host PID 12124, 2026-12-10): pairing 05:35:33Z, launch +
`window.announced` same second, `capture.share_ok` 05:37:09Z, video healthy
4+ min (packets_delta 87-96/2s, fps 43-47, ZERO stall/recycle events — the
`0bbeffe` wedge fix HOLDS), `close_app state=ok` 05:43:25Z. Then the freeze:
`media_stats` BYTE-FROZEN 9+ min (`streams=1 packets_delta=0
delivered_fps=0.0`, identical 05:43:28→05:52:33); second launch 05:50:53Z
(`session.launch state=started`, charmap.exe count 5→6 verified) → ZERO
window events in 55+s (first launch announced same-second) → **scanner
DEAD-STOPPED**; host alive/Responding, heartbeats continued.

**THE DECISIVE FACT:** the ENTIRE `[wgc]` content of the post-close stderr
(166,996 bytes, 9+ min) is EXACTLY ONE line — `[wgc] start window_id=50979b7e…
err=none size=452x401` — NO `[wgc] stop` (the worker's last-act line,
`WgcCaptureSource.cpp:910`) AND NO `[wgc] join_timeout … stage=` (Phase-1's
instrumentation). `diagLog` fflushes per line and the start line landed in
the file immediately at share time — the absence is MEANINGFUL: **the
bounded-join site was NEVER REACHED.** Phase 1 bounded the joins assuming the
caller reached them; the E2E proves the caller never got there. The block is
UPSTREAM of `stopSurface`.

### Chain audit — window-destroy → join site (every lock/wait/OS call)

1. **Win32WindowSource hook thread** (`win32/windows/Win32WindowSource.cpp`):
   out-of-context WinEvent → `PostThreadMessageW` → message pump →
   `HandleEvent` → `MakeHwndInfo` (format only — no window APIs, no locks) →
   `sink->onWindowEvent`. `Win32WindowSource::stop` (joins BOTH threads,
   `:376-390`) runs ONLY from the destructor — never during a close. The
   dispatch cannot block inside Win32WindowSource itself before the sink.
2. **ProductionWindowSink** (`app/AppController.cpp:353-368`):
   `registry->applyEvent` (registry `mu_`; all holders are short critical
   sections) → `handleNotifications`: `syncLaunchSessions` (LaunchService
   lock + registry; for vanished sessions — the close_app case — the
   pre-fix code called `capture_mgr->unshareWindow` INLINE at `:526`) →
   `drainTerminatedStreams` (`terminated_mu`; emitter broadcast — a
   blocking `sendEnvelope` on full socket buffers is a secondary candidate)
   → `processNotification` loop → `capture_mgr->onRegistryNotification`
   (`:409`) runs BEFORE `emitter->onNotification` (`:418`) — CONFIRMED: a
   blocked `onRegistryNotification` also suppresses `window_remove` (the
   client's frozen video window — exactly the live signature).
3. **CaptureSessionManager::onRegistryNotification**
   (`core/capture_session_manager.cpp:942+`): the Remove branch
   (`:946-951`) ran `unshareWindow` INLINE (pre-fix). The non-Remove path
   takes `teardown_mu` (`:963`) then `mu` (`:964`); `startSession` holds
   `teardown_mu` across `joinAndRelease` + encoder create/start +
   `startSurface`, and the FRAME-HANDLER thread reaches `startSession` via
   `onSourceError → restart` (`:1270`) — the ONLY cross-thread
   `teardown_mu` holder. A hang inside it pins `teardown_mu` for good → any
   dispatch-thread Remove blocks at `unshareWindow`'s `teardown_mu`
   acquisition (`:445`) — upstream of `stopSurface`, matching the evidence.
4. **unshareWindow** (`:444-506`): `teardown_mu` (`:445`) → `mu` (state=
   Inactive, stop_worker, gate.discard, notifyWorker under `worker_mu`) →
   `source.stopSurface` (`:459`) → [WGC: `impl_->mu` → `requestStop`
   (`stop_mu`) → `joinWorkerBounded` (`stop_mu` wait ≤5s → `join_timeout`
   line)] → `joinAndRelease` (`worker_mu` ≤5s; on timely worker exit →
   `encoder->stop()`) → erase-or-leak → `onWindowReleased`.
5. **WGC worker teardown** (`WgcCaptureSource.cpp:855-926`): `cadence_join`
   (`s.cadence.join()` `:856` — the worker's OWN cadence-thread join) →
   `frame_wait` (`frame_mu`) → `event_detach` (`pool.FrameArrived`) →
   `session_close` (`session.Close()` — COM) → `pool_close` (COM) →
   `[wgc] stop` line → `couninitialize` (COM) → `worker_exited` handshake
   (`stop_mu`, the worker's LAST act).

**Evidence-based deduction:** no `[wgc] stop` ⇒ the worker NEVER completed
teardown — it was parked at `stop_cv.wait` (`:843-844`; `requestStop` never
arrived). No `[wgc] join_timeout` ⇒ no joiner ever reached
`joinWorkerBounded` (it would fire within 5s; and a completed worker would
have logged `[wgc] stop`). The block is strictly upstream of `stopSurface`:
the prime candidate is the dispatch thread blocking on `teardown_mu` (held
by a wedged frame-handler-thread `startSession`); secondary candidates are an
OS call before `stopSurface` (registry/emitter/LaunchService) or a blocking
`sendEnvelope` in `drainTerminatedStreams`. **The exact step is NOT
provable from code + stderr alone** (no debugger/dumps permitted on the
wedged-live host) — hence the class-immune hardening below, sound as an
invariant regardless of which candidate is real.

### Mechanism — class-immune hardening (dispatch thread NEVER executes teardown)

`CaptureSessionManager::requestUnshare(window_id)` (NEW): queues the window
id and returns IMMEDIATELY — the queue mutex (`teardown_queue_mu`, separate
from `teardown_mu`) is taken ONLY for the push; it can never block on a lock
a wedged teardown holds. A DEDICATED teardown thread (ctor-spawned, dtor-
joined before the all-session sweep) runs the FULL `unshareWindow` per
queued id — with the Phase-1 bounded joins as the second layer. Both
dispatch-thread entry points now defer: `onRegistryNotification`'s Remove
branch and `syncLaunchSessions`' vanished-session loop. The
`stop_streaming` window-action path (signaling thread) keeps the
synchronous `unshareWindow` (the service expects a sync result; the signaling
thread is not the scanner thread).

**Ordering safety:** window ids are fresh UUIDs (`window_registry.cpp:237
makeUuid`) and a destroyed window produces no further notifications, so a
queued unshare can never race a re-share of the same id; duplicate queues
are idempotent (`unshareWindow` finds no session → no-op); unknown ids are
no-ops. The destructor's stop-then-join exposes the SAME wedge exposure as
the pre-deferral code (its sweep called `unshareWindow` inline) — no
regression.

**What the fix GUARANTEES (regardless of which step wedges):**
- the dispatch (window-source hook) thread is never inside the capture
  teardown → scanner liveness is an INVARIANT (zero window events after a
  close = automatic FAIL — now structurally impossible from a wedged capture
  teardown);
- `window_remove` reaches the client even in a wedge scenario (the emitter
  runs immediately after the queued Remove returns → the client's frozen
  video window tears down);
- the dead stream still gets torn down via the bounded path (worker/adapter
  joins ≤5s each), and `streams→0` within ms (healthy case) / ~10-12s (wedged
  case — the teardown thread releases within the bounds).

**What remains UNPROVEN until the next E2E:** which exact OS-internal step /
lock wedged in the 2026-12-10 run. If the wedge is a PERMANENT OS-internal
hang (not a lock), the teardown thread can wedge too — the dispatch thread,
scanner, client teardown, and host liveness all stay healthy; only the final
session erase (streams→0) would be delayed. The new markers below localize
any residual wedge to a single step.

### Instrumentation added — the next live run is decisive

host.log (structured, secret-free, window identity only):
- `capture.unshare_queued {window, trigger=session_gone|registry_remove}` —
  dispatch-thread entry (the teardown was seen + queued).
- `capture.window_released {window}` — teardown COMPLETED (via the encoded
  sink's `onWindowReleased`). queued-without-released ⇒ the teardown thread
  wedged inside `unshareWindow`.

`[wgc]` stderr (per-line flushed):
- `stop_enter` — `WgcCaptureSource::stopSurface` entry, BEFORE the
  `impl_->mu` acquisition: present-with-no-follow-up ⇒ block on the map
  mutex / `requestStop` / the bounded join; ABSENT (with
  `capture.unshare_queued` present) ⇒ block between the manager queue and
  the adapter.
- `worker_parked` — the worker's idle-wait ENTRY (`stop_cv.wait`):
  start + worker_parked + NO teardown_stage line ⇒ `requestStop` NEVER
  arrived (the block is upstream of `requestStop` — the manager/dispatch
  side), NOT the worker teardown.
- `teardown_stage=<stage>` ×6 per teardown (cadence_join / frame_wait /
  event_detach / session_close / pool_close / couninitialize) — the
  worker's position surfaced INDEPENDENTLY of `join_timeout` (the Phase-1
  markers only surfaced in the join_timeout line, which never fired). The
  LAST stage line present localizes the wedged step exactly.

Next-E2E reading guide: (a) clean close ⇒ `[wgc] stop` +
`capture.window_released` + streams→0; (b) worker-join wedge ⇒
`join_timeout … stage=`; (c) worker teardown wedge ⇒ the last
`teardown_stage` line; (d) `requestStop` never arrived ⇒ `worker_parked`
with no `teardown_stage` + `unshare_queued` without `stop_enter`; (e)
scanner death can no longer originate from a wedged capture teardown — if
window events still die after a close, the block is in a NON-teardown
dispatch step (registry / emitter / LaunchService), localized by elimination.

### Acceptance criteria — the NEXT live E2E gate (recorded per rule)

After ONE clean `close_app` on a shared app:
- (i) evidence appears — `[wgc] stop` (clean) OR `[wgc] join_timeout …
  stage=` OR a new upstream/stage marker localizing any residual block;
- (ii) `window_remove` emitted + CLIENT video window tears down;
- (iii) `streams→0`;
- (iv) a subsequent launch is announced within ~1-2s WITHOUT host restart
  and re-shares with video flowing.
**Scanner liveness is an INVARIANT: zero window events after a close =
automatic FAIL.**

### Tests — RED→GREEN (portable core)

- NEW `CapturePipeline.RequestUnshareNeverBlocksDispatchThreadOnWedgedAdapter`
  + `CapturePipeline.RemoveNotificationDefersTeardownOffDispatchThread`
  (`WedgingStopSource` — `stopSurface` entered and never returns, the
  close-phase wedge class): both ran RED against the inline seam with the
  EXACT production symptom (bounded-wait FAIL at 3011ms/3003ms — "blocked on
  a wedged adapter teardown — the dispatch-thread dead-stop") and GREEN after
  the flip (queue + dedicated thread; the deferred teardown provably RUNS —
  `entered` flag). The wedge tests LEAK manager+source by design
  (bounded-leak model, the `StuckEncoder` idiom): the manager destructor
  would join the permanently wedged teardown thread.
- NEW `CapturePipeline.DeferredUnshareExecutesFullTeardown` — semantics
  preservation: the healthy deferred path runs the FULL unshare (adapter
  stopSurface + session erase).
- UPDATED `CapturePipeline.ParentRetentionDialogDestroyStopsOnlyDialog` +
  `CapturePipeline.SourceClosedExhaustsBoundedAttempts` — their synchronous
  post-destroy assertions encoded the OLD inline contract; now bounded-wait
  for the asynchronous release (the intended behavior change).
- Mac portable ctest at the fix commit: **432/432 passed, exit 0** (26.67 s;
  baseline 429 + the 3 new Phase-2 tests; `capture_pipeline_test` 53/53 in
  isolation; Win32-only targets NOT RUN on macOS).
- PC runner (MSVC) at the fix commit `2c0d61b`: **build_ok** — all three
  changed Win32-only files compiled (`core/capture_session_manager.cpp`,
  `app/AppController.cpp`, `win32/capture/WgcCaptureSource.cpp`) and
  `rwh-host.exe` linked; **unit-tests `100% tests passed out of 492`**,
  `RWH ctest_exit=0` / `RWH status=tests_ok`, `Total Test time (real) =
  415.48 sec` (baseline 489 + the 3 new Phase-2 tests; the 5 fix-touched
  CapturePipeline tests all Passed — #118/#128 updated, #150/#151/#152 new;
  the same 6 desktop-dependent WGC/E2E tests Skipped as baseline;
  `MediaServerTest.ContinuousFeedMonotonicSeqDeliversEveryFrame` passed, so
  the known-flake rerun rule was NOT triggered). Evidence log
  `C:\rwh\diag\ut-2c0d61b815581d7652c7eb45f7e2395de8df3911.log`. (This docs
  follow-up commit is STATUS.md-only — no code change — so the tested code
  head and the evidence-log SHA remain `2c0d61b`.)

### Recorded, NOT fixed here (scope discipline)

- **Transient delivery bursts RECURRED at higher frequency** this run (~7
  bursts in 2.5 min vs 2 the previous run; each self-recovering 2-10s,
  terminating with keyframe resends — the V6-class gap-cascade signature;
  distinct from the wedge, which has none of these recovery dynamics).
  Delivery-cadence triage item.
- **The wedge-fix re-verification PASSED again** (`0bbeffe` holds: 4+ min
  healthy flow, zero stall/recycle events pre-close).
- **#6 clipping still open** (announced 465x538 vs captured 452x401; grid cut
  off, Copy/Close not visible).

## HI-BOX-CLOSE-SCAN-FREEZE-FIX — close-phase pipeline freeze: bounded WGC surface-worker joins + stop_cv lost-wakeup — MERGED (FF) @ 1ae978029f43e2fb6def6ea399472b7d8c6895e6 (2026-12-10)

**MERGED (FF) to main @ `1ae978029f43e2fb6def6ea399472b7d8c6895e6`**
(base `ab4fc019f7773bcbe82258cb50ab8f26fc9aabeb`, exactly 1 commit —
`1ae978029f43e2fb6def6ea399472b7d8c6895e6`, true fast-forward; merge-base
verified before merge; the branch ref
`agent/H-FOUND/HI-BOX-CLOSE-SCAN-FREEZE-FIX` is KEPT). The child entry below
keeps its historical content; its "LOCAL / UNMERGED" marker is SUPERSEDED by
this record.

**Independent code review (INTEGRATOR — every claim re-read against the CODE
at `1ae9780`, not the child's self-report):**

- **(a) All five former unbounded join sites bounded — CONFIRMED.**
  `joinWorkerBounded(Surface&, join_site)` (`WgcCaptureSource.cpp:711-733`):
  `stop_cv.wait_for` on `stop_mu` with predicate `worker_exited`, bound
  `kSurfaceWorkerJoinTimeoutMs = 5000` (`:158-166`, mirroring
  `CaptureManagerConfig::worker_join_timeout_ms = 5000`,
  `capture_session_manager.hpp:165`); on timeout `detach()` +
  `join_timeout` diag line + return false. Sites: `stopSurface` "stop"
  (`:1081`), startSurface retirement "retire" (`:991-992`), start-timeout
  "start_timeout" (`:1004`), start-error "start_error" (`:1032`),
  `~WgcCaptureSource` "shutdown" (`:363`). Every timeout path moves the
  Surface to `leakSurface` (never destroys it under the live worker) and
  RETURNS — no re-block: `stop_mu` is released BEFORE the join
  (`:719-720`), and the leak holder takes `impl_->mu` briefly with no
  callbacks under it.
- **(b) NO unbounded join remains — CONFIRMED.** Exhaustive grep of
  `.join()`/`.detach()` in the post-fix file: the only raw joins are
  `:731` (inside `joinWorkerBounded`, AFTER the exit handshake — returns
  promptly by construction) and `:856` (`s.cadence.join()`, the worker's
  OWN teardown joining its cadence thread — stage-marked `cadence_join`
  `:855`, not a caller-side join). All five caller-side surface-worker
  joins go through `joinWorkerBounded`.
- **(c) Worker exit handshake — CONFIRMED.** `worker_exited = true` set
  under `stop_mu` with `stop_cv.notify_all()` (`:922-926`) as the worker's
  LAST act, after `CoUninitialize` (`:913`) and after the `[wgc] stop`
  diag line (`:910`); only a comment block follows (`:927-937`). Mirrors
  `CaptureSessionManager`'s `worker_exited` discipline.
- **(d) requestStop() lock fix + lock-order safety — CONFIRMED.**
  `stopping.store(true)` + `notify_all()` now under `stop_mu` (`:321-323`).
  Lock-order audit over EVERY acquisition in the file: `stop_mu` is taken
  only at `:321` (requestStop), `:715` (joinWorkerBounded wait — released
  before join), `:843` (worker's own stop wait), `:923` (exit handshake,
  last act). `impl_->mu` is NEVER taken while holding `stop_mu` (the
  frame-handler comment block `:500-503` documents it never takes the
  adapter map lock; `leakSurface`/map sites take `impl_->mu` alone).
  `start_mu` (`:761`, `:997`) is never taken under `stop_mu`. The frame
  handler's error path releases `frame_mu` (scope exit) BEFORE
  `requestStop` (`:650`). No inversion — the claim holds.
- **(e) Frame-handler error path routed through requestStop() —
  CONFIRMED.** The former inline `stopping.store` + unlocked
  `notify_all` (`:646-650` pre-fix shape) is replaced by `s.requestStop()`
  carrying the `stop_mu`-paired notify; `error_stopping` + `reportOnce`-
  last ordering preserved.
- **(f) Stage markers — CONFIRMED.** `teardown_stage` tokens
  (`cadence_join`/`frame_wait`/`event_detach`/`session_close`/
  `pool_close`/`couninitialize`, null = `pre_teardown`) are stored at
  `:855/:857/:861/:869/:877/:912` and READ only in the `join_timeout`
  line (`:723-728`): `[wgc] join_timeout window_id=<id> join=<site>
  stage=<stage> ts_us=<n>` — ids/tokens/timestamps only, no window
  contents/typed text/secrets (rule 9). The pre-existing `[wgc] start`
  (`:771`) and `[wgc] stop` (`:890-911`) diagnostics are byte-unchanged.
- **(g) Destructor null-deref drive-by — CONFIRMED real + minimal fix.**
  Pre-fix (`git show main~1`): `victims.push_back(std::move(s));
  s->requestStop();` — `s` is null after the move; the call dereferenced
  it whenever a surface was live at destruction. Post-fix reorders
  requestStop BEFORE the move-out (`:353-354`) — two-line change.
- **(h) Other files UNCHANGED — CONFIRMED.** `git diff --name-only
  ab4fc01..1ae9780` = exactly 3 files (docs/STATUS.md,
  win32/capture/WgcCaptureSource.cpp, .hpp). `capture_session_manager.*`,
  `AppController.cpp`, `Win32WindowSource.*`, window_emitter, tests,
  protocol, client tree: zero diff. Proto sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  unchanged (standing contract check).
- **(i) Bounded-leak pattern consistency — CONFIRMED.** `leakSurface`
  (`:741-746`) is a faithful mirror of `CaptureSessionManager::
  leakSessionEntry` (`capture_session_manager.cpp:326-335`): never-destroyed
  holder, one entry per wedge event, brief map-lock with no callbacks.
  `joinWorkerBounded` mirrors `joinAndRelease`
  (`capture_session_manager.cpp:293-317`) shape-for-shape (wait_for on the
  worker's mutex + `worker_exited` predicate → detach + false on timeout →
  caller leaks). The manager-layer RED→GREEN test
  `CapturePipeline.StuckWorkerTeardownIsBoundedAndLeaks`
  (`capture_pipeline_test.cpp:2699`, `worker_join_timeout_ms=300`,
  GREEN asserts `leakedSessionCount()==1` + sink error
  `worker_join_timeout_leaked`) is unchanged and covers the pattern one
  layer up. The adapter layer itself is Win32-only: honest NOT-PORTABLE
  for a portable RED (house rule — no fabricated mock-hang test); the live
  E2E gate below decides.
- **Doc SHA sweep — PASS.** All 126 unique 40-hex tokens in the branch's
  STATUS.md entry resolve via `git rev-parse --verify`; the single 37-hex
  token (`f397e532...`) is pre-existing on main (known flagged RW-H-011
  line), not introduced by this branch. No secrets in the diff.

**Integration verification (INTEGRATOR, Mac):**

- CLEAN rebuild at branch head `1ae9780`: build dir wiped, fresh configure
  (RelWithDebInfo), `cmake --build -j18` exit 0 (no compile errors; only
  pre-existing duplicate-library linker warnings), FULL portable ctest:
  **429/429 passed, exit 0, 28.05 s**. This merge record commit is
  docs-only — test-equivalent to `1ae9780` per house rule; the final-head
  ctest re-run at the push gate confirmed 429/429 again (see commit
  history). Win32-only targets (rwh_win32_capture etc.) NOT RUN on macOS
  by design (root AGENTS.md).
- Windows-side evidence at this head is CHILD-REPORTED (PC runner
  build_ok with the `WgcCaptureSource.cpp` compile gate visible; full
  suite "100% tests passed out of 489", ctest_exit=0, log
  `C:\rwh\diag\ut-1ae9780.log`); the integrator re-ran no PC commands
  (task scope: Mac rebuild + merge only; live session untouched). The
  DECISIVE acceptance is the live E2E gate below.
- Protocol/client integrity: `git diff main..1ae9780 --
  remote-windows-host/protocol remote-windows-client` EMPTY.

**FOLLOW-UPS (recorded at merge):**

1. **LIVE E2E close-phase gate = the DECISIVE acceptance for this fix.**
   Next children: deploy the merged head, then E2E (pair → launch → share
   → `close_app` → verify (i) a `[wgc] stop` line (clean exit) OR
   `[wgc] join_timeout ... join=stop stage=<...>` (worker wedged again,
   now localized; caller released ≤5 s regardless), (ii) `window_remove`
   emitted, (iii) `streams→0`, (iv) subsequent launch announced with NO
   host restart. ALSO re-verify the wedge fix holds (video flows) since
   the deploy rotates the epoch.
2. If `[wgc] join_timeout` fires WITH a stage token, that stage names the
   next narrower fix target (the instrumentation was designed for exactly
   this).
3. Leaked Surface per wedge event: ~small, process-lifetime bounded —
   previously each wedge was a PERMANENT freeze; the leak is the strictly
   better outcome (bounded-leak model).
4. Close latency up to 5 s when a worker wedges (vs forever before).
5. The two transient ~4 s drop bursts seen in the last E2E (self-recovered
   via encoder re-selection) — monitor at the next E2E.
6. #6 clipping re-fix still OPEN (announced 465x538 vs capture 452x401).
7. `onEncoderRecovered` production-override monitoring gap still OPEN
   (wedge-residual review pattern item 3).

## HI-BOX-CLOSE-SCAN-FREEZE-FIX — close-phase pipeline freeze: bounded WGC surface-worker joins + stop_cv lost-wakeup fix — LOCAL / UNMERGED (branch `agent/H-FOUND/HI-BOX-CLOSE-SCAN-FREEZE-FIX`, base `ab4fc019f7773bcbe82258cb50ab8f26fc9aabeb`, 2026-12-10) — SUPERSEDED by the MERGED record above

**Defect (live evidence, image `ab4fc01`, host PID 17964, 2026-12-10):** after a
SINGLE successful `session.close_app` (04:02:08Z, charmap window destroyed), the
window-source pipeline froze permanently: (A) the dead media stream was never
torn down — `media_stats` frozen at `streams=1` / `packets_delta=0` /
`delivered_fps=0.0` for 8+ minutes, NO `window_remove` / `share_stopped` /
`stream_end` ever emitted, the client's video window stuck on a frozen frame;
(B) the scanner emitted ZERO events of ANY kind ever again — a second client
Launch (04:08:41Z, PID verified running) produced no `window.announced`, no
`gate_rejected`, no `capture.*` for 2.5+ minutes; only a host restart recovered
re-sharing. The `[wgc]` session LEAKED: exactly one `[wgc] start` line
(03:54:12Z) and NO `[wgc] stop` line in the entire log. Host stayed
alive/Responding (heartbeats continued) = pipeline freeze, not crash; crash-watch
clean. This is issue #1 recurring with a NEW trigger: the original #1 was a
close_refused storm (window never destroyed → `unshareWindow` never reached);
this is the NATURAL close path (window destroy → Remove → `unshareWindow`),
which no prior fix had bounded at the adapter layer.

**Mechanism (CONFIRMED — prime suspect verified with citations):** the
unbounded `worker.join()` in `WgcCaptureSource::stopSurface`
(`win32/capture/WgcCaptureSource.cpp:892` pre-fix) runs on the window-source
HOOK THREAD via `processNotification → onRegistryNotification →
unshareWindow → impl_->source.stopSurface` (`app/AppController.cpp:409`,
`core/capture_session_manager.cpp:459`). The WGC surface worker's teardown
(`surfaceWorker`: cadence join → frame_mu barrier → event detach →
`session.Close()` → `pool.Close()` → `CoUninitialize`) never completed —
the absent `[wgc] stop` line (the worker's last act before `CoUninitialize`)
proves it parked somewhere in those OS-internal steps against the
destroyed-window capture session. The unbounded join then froze the hook
thread for good: (B) every subsequent window event (the second launch's
CREATE, all reconciliation scans) sat unprocessed in its message queue —
zero events of any kind; (A) `window_remove` was never emitted because the
emitter call sits AFTER the blocking `onRegistryNotification` in
`processNotification` (`AppController.cpp:418` vs `:409`), and the session
entry was never removed from the manager map (`unshareWindow` stuck before
`joinAndRelease`/erase), so `sharedWindowIds()` kept returning it
(Inactive != Ended, `capture_session_manager.cpp:393`) → `streams=1` frozen.
HI-BOX-WEDGE-ENCODER-FIX (#1, `99581aa`) bounded the MANAGER worker join
(`joinAndRelease`, `capture_session_manager.cpp:471`) but the ADAPTER join —
called one line EARLIER (`:459`) — stayed unbounded; the wedge-residual
review had flagged exactly this residual as a distinct unevidenced class.
This incident is that follow-up materializing. Exact internal wedge step is
OS-internal and was uninstrumented (honest gap — see fix item 4).

**Fix (minimal, mirrors the established `joinAndRelease` bounded-leak
pattern one layer down):**
1. `joinWorkerBounded(Surface&, join_site)` — waits for the worker's exit
   handshake (`worker_exited`, set under `stop_mu` as the worker's LAST act
   after `CoUninitialize`) with a 5 s bound (`kSurfaceWorkerJoinTimeoutMs`,
   mirroring `worker_join_timeout_ms`); on timeout DETACHES and returns
   false. Applied at ALL FIVE former unbounded join sites: `stopSurface`
   ("stop" — the close-path freeze), `startSurface` retirement ("retire" —
   recreate path, same hook-thread class + the frame-handler restart path),
   start-timeout ("start_timeout"), start-error ("start_error"),
   `~WgcCaptureSource` ("shutdown").
2. Bounded-leak holder (`Impl::leaked_surfaces`, never destroyed — mirrors
   `CaptureSessionManager::leakSessionEntry`): a wedged worker references
   the Surface by pointer (worker thread + captured frame-handler ref), so
   it must NEVER be destroyed under it. One leaked surface per wedge event
   (bounded); `join_timeout` stderr line is the observability.
3. `requestStop` lost-wakeup fix: `stopping.store(true)` + `stop_cv.notify_all()`
   now happen UNDER `stop_mu` (the waiter's lock) — the FLAKE-CAP discipline
   already applied to `notifyWorker`. The pre-fix unlocked notify could be
   lost in the waiter's predicate-check → futex-block window, parking the
   worker forever (identical freeze signature). The frame-handler error path
   now routes through `requestStop` too. Lock-order audited: callers hold
   `impl_->mu`/`start_mu` → `stop_mu`; nothing takes `stop_mu` then
   `impl_->mu`/`start_mu` (the worker's exit handshake is its LAST act;
   `joinWorkerBounded` joins OUTSIDE `stop_mu`) — no inversion.
4. Teardown stage markers (`cadence_join` / `frame_wait` / `event_detach` /
   `session_close` / `pool_close` / `couninitialize`; null = `pre_teardown`)
   surfaced ONLY in the `join_timeout` line — the next live E2E localizes a
   wedged teardown step exactly if one occurs (structured-log-only per the
   instrument-not-guess rule; one line per wedge event, ids/tokens/timestamps
   only — never window contents).
5. Drive-by (same loop, same change): `~WgcCaptureSource` called
   `s->requestStop()` AFTER `std::move(s)` out of the map — a latent null
   dereference on the shutdown path whenever a surface was still live at
   destruction. Order fixed (requestStop before move-out).

**Acceptance mapping (next E2E gate):** (i) clean stop → `[wgc] stop` line,
or `[wgc] join_timeout join=stop stage=<step>` if the WGC teardown wedges
(equivalent evidence + exact step); (ii) `window_remove` emitted →
`unshareWindow` returns within the bound → `processNotification` reaches the
emitter; (iii) `streams→0` → session erased from the manager map →
`sharedWindowIds` excludes → `syncStreams` unregisters (89b3c85 semantics
preserved); (iv) scanner keeps tracking → hook thread released → subsequent
launches announced, no host restart for re-share; (v) ALL safeguards
untouched: stall watchdog, b80c7c2 exhaustion bound, 89b3c85 teardown,
7bc84ca WI2 queue, 0bbeffe wedge fix — the change is additive in the adapter
only (no manager/emitter/encoder edits).

**TDD honesty:** NO portable RED exists for this fix — the defect is a
genuine thread-hang against live WGC (OS-internal teardown step) in
Win32-only code (`WgcCaptureSource.cpp` does not compile on macOS), and a
fabricated fake-hang test would test a mock, not production (house rule).
The bounded-join + leak PATTERN is RED→GREEN proven in-repo one layer up
(`StuckWorkerTeardownIsBoundedAndLeaks`, `capture_pipeline_test.cpp:2699`,
from `99581aa` #1 — manager worker join); this change applies the identical
pattern to the adapter join. The lost-wakeup fix follows the FLAKE-CAP
`notifyWorker` precedent (same class, same fix shape). Verification gate:
live E2E after deploy (acceptance items i–iv above) + the `join_timeout`
stage line makes the next run decisive either way.

**Verified context recorded per task:** the prior P0 wedge fix (`0bbeffe`,
HI-BOX-MFT-STALL-FIX) is MERGED + DEPLOYED + LIVE-VERIFIED —
WEDGE_FIXED=YES: 43–46 fps sustained ~8 min, ZERO stall events, image
`ab4fc01` (2026-12-10). This close-phase freeze is a DISTINCT later-phase
defect exposed BY that success (the stream lived long enough to be closed
cleanly for the first time in production).

**Verification at this branch head:** Mac portable ctest 429/429 passed
(exit 0, 28.0 s) — baseline held (the change is Win32-only; portable suites
exercise the untouched core). Windows runner build + unit-tests at this head:
see the integration record (baseline 489/489; `RWH sha=` pins the head).
Win32-only targets NOT RUN on macOS by design (root AGENTS.md).

## HI-BOX-MFT-STALL-FIX — P0 video-wedge: 30 s recycle drain-freeze + stale-state watchdog kill loop — MERGED (FF) @ 7bc84ca30c6e9925aeb609ee5a01712295415586 (2026-12-10)

**MERGED (FF) to main @ `7bc84ca30c6e9925aeb609ee5a01712295415586`**
(base `3c5e0ec972bf54c2d056d9f4256231b95884a908`, exactly 2 commits —
`0bbeffe22fec3e0759a51739374ef5a07aab13b5` (MFT wedge fix: continuous
drain cap + per-generation stall-accounting reset) and
`7bc84ca30c6e9925aeb609ee5a01712295415586` (client teardown notification:
window_remove/share_stopped via manager handoff queue), true fast-forward —
merge-base verified before merge). The fix branch ref
`agent/H-FOUND/HI-BOX-MFT-STALL-FIX` is KEPT. The child entry below keeps
its historical content; its "LOCAL / UNMERGED" marker is SUPERSEDED by this
record.

**Independent code review (INTEGRATOR — both commits re-read against the
code, not the child's self-report):**

- **Part A (continuous drain cap) — CONFIRMED.** `kContinuousDrainMs=250`
  applies ONLY when `continuous_` is set
  (`app/PacedMfH264Encoder.hpp:340-341`); `continuous_` is set only from
  `enc->syncBackend()` in ensureInner (`:313`), true only for the sync/
  software MFT (`win32/video/h264_encoder_mf.hpp:253` `return sync_mft_`).
  Async/hardware envelope path: `effective_ms = timeout_ms` unchanged and
  the drain loop is byte-identical (`:343-355`) — behavior-identical. No
  deadlock/livelock: the loop stays deadline-bounded with `pumpUntil(100)`
  slices; the cap only shortens the spin. Watchdog safeguards untouched:
  `exhaustEncoder` not modified by 0bbeffe; the b80c7c2
  consecutive-unrecovered bound, the per-fire cooldown, and the 89b3c85
  teardown safeguard all keep their state (Part B does not reset it).
- **Part B (per-generation stall accounting reset) — CONFIRMED.**
  `resetStallAccountingForRecycle`
  (`core/capture_session_manager.cpp:129-135`) resets EXACTLY
  `enc_fed`/`enc_delivered`/`enc_last_output_us`/`enc_first_feed_us`/
  `last_feed_us` and NOT `stall_reported`/`unrecovered_recycles`/
  `stall_recycles`/`last_stall_fire_us`. Called at BOTH manager-triggered
  recycle sites: deferred keyframe hook (`:763-770`) and stall fire
  (`:1405-1413`). The `startSession` `requestKeyframe` (`:727`) is the
  FIRST generation's initial keyframe (counters already zero from
  startSession) — correctly not reset, so "both sites" is exact. The
  watchdog still fires identically on never-recovering sessions: the
  exhaustion checks run BEFORE the reset; the post-reset `ref==0` gate
  gives the fresh generation its fair window from its first feed; cooldown
  and both bounds (sliding-window + consecutive-unrecovered) preserved;
  `noteEncoded` still exchanges `stall_reported` on recovery (`:1455+`).
  Thread-safety: worker-thread only (H3 invariant — both call sites run on
  the worker; `enc_*` are atomics; `last_feed_us` is worker-only per the
  existing Session contract).
- **WI2 (client teardown notification) lifetime + safety — CONFIRMED.**
  Destruction order verified in code: `capture_mgr` declared at
  `app/AppController.cpp:919` (BEFORE `window_source` `:1033` and
  `window_emitter` ~`:1060`) → destroyed LAST under reverse construction
  order; `window_emitter` constructed after handler/server → destroyed
  FIRST. Teardown (`:1224-1228`) runs `window_source.stop()` explicitly
  BEFORE `server.stop()` and before any scope destruction;
  `Win32WindowSource::stop` joins BOTH the event thread and the scan thread
  (`win32/windows/Win32WindowSource.cpp:363-367`, `:380-387`) — the only
  caller of `drainTerminatedStreams` (handleNotifications ←
  onWindowEvent/onScan) cannot outlive the emitter. During real shutdown
  the client learns via signaling connection close. Notify-exactly-once:
  `drainTerminatedWindows` is returns-AND-clears under a dedicated
  `terminated_mu` (`capture_session_manager.cpp:420-429`). No double-notify
  with the existing window_remove paths: the emitter erases the window from
  `announced_` BEFORE broadcast (`app/window_emitter.cpp:84-96`), so a
  later natural Remove is a no-op for it. No deadlock in `exhaustEncoder`
  queueing: `terminated_mu` is acquired AFTER the `impl_->mu` scope has
  released (`:1439-1450`) — a leaf lock with no coupling to
  mu/teardown_mu/worker_mu; the drainer releases `terminated_mu` before
  calling the emitter. Reason path: the synthesized Remove carries
  `remove_reason="share_stopped"` → `windowRemovalReasonFromName` → the
  ALREADY-DEFINED `WindowRemovalReason::SHARE_STOPPED=4`
  (`core/protocol_types.hpp:46`, name at `core/protocol_types.cpp:45` —
  defined-never-emitted until now); client `handleWindowRemove` →
  `teardownPresentation` ignores the reason
  (`remote-windows-client/Sources/RemoteWindowsApp/App/AppController.swift:2240-2242`)
  — NO client change, NO new wire surface.
- **Scope — CONFIRMED.** Diff 3c5e0ec..7bc84ca = exactly 6 files, +343/-4,
  all in `remote-windows-host/`; `git diff --stat 3c5e0ec..7bc84ca --
  remote-windows-client remote-windows-host/protocol` is EMPTY.

**Integration re-verification (INTEGRATOR, independent of the child's run):**

- **Mac CLEAN rebuild + full ctest at branch head `7bc84ca`** (build dir
  wiped, fresh configure): build exit 0; `ctest --test-dir
  remote-windows-host/build --output-on-failure` → **429/429 tests passed,
  exit 0** (26.92 s). Win32 app targets do NOT compile on macOS — NOT RUN
  (house rule). The child's PC-runner evidence at the same head (build_ok +
  unit-tests 489/489, ctest_exit=0) is child-reported; runner re-verification
  rides with the live E2E child (no SSH for this integration).
- **INDEPENDENT RED reproduction (WI2)** — probe-verified: at head `7bc84ca`
  with ONLY the `exhaustEncoder` queueing block reverted (declaration +
  drain + test kept — applying ONLY the test diff to base cannot compile
  because `drainTerminatedWindows` does not exist at base):
  `CapturePipeline.EncoderStallExhaustedStreamLeavesRegistry` genuinely
  FAILS, verbatim:
  `capture_pipeline_test.cpp:2629: Failure — Expected:
  (std::find(ended.begin(), ended.end(), "stall-registry-1")) !=
  (ended.end()), actual: 8-byte object <00-00 00-00 00-00 00-00> vs 8-byte
  object <00-00 00-00 00-00 00-00>` + "encoder_recycle_exhausted must queue
  the window for client notification (drainTerminatedWindows) so the dead
  video window is torn down (HI-BOX-MFT-STALL-FIX work item 2)" →
  `[ FAILED ] ... (1127 ms)`, `0% tests passed, 1 tests failed out of 1`.
  Working tree restored + verified clean afterwards. WI1 honestly has NO
  portable RED (Part A is `#ifdef _WIN32`-only; Part B's behavioral delta
  is timing-fragile headlessly — rejected per the house flake rule); the
  four existing stall/recycle tests pass through the new reset code. The
  DEFINITIVE WI1 gate is the live E2E re-run below.
- **Protocol contract untouched:** both proto copies re-hashed at the merged
  head — `remote-windows-host/protocol/remote_windows.proto` ==
  `remote-windows-client/Protocol/Contract/remote_windows.proto` ==
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  (the standing contract hash).
- **Post-merge re-verify at the final code head `7bc84ca`** (this record
  commit is docs-only, test-equivalent): incremental build exit 0 + full
  ctest → **429/429 tests passed, exit 0** (27.16 s).

**STATUS HONESTY (reviewed):** the child's entries are honest — WI1 is
explicitly gated on the live E2E re-run (does NOT claim the P0 root is
resolved), WI2's ~2 s notify latency is flagged unmeasured-live, and the
WI1 no-portable-RED admission is accurate. All SHAs cited in this record
(`3c5e0ec`, `0bbeffe`, `7bc84ca`, `b80c7c2`, `89b3c85`) resolve via
`git rev-parse --verify`.

**Follow-ups (recorded, NOT fixed here):**

- **(a) LIVE E2E re-run = the DEFINITIVE WI1 gate.** Redeploy the merged
  image + re-run the wedge scenario (recycle under continuous feed). Part
  A/B behavioral claims (drain cap frees the feed path; the fresh
  generation survives its lookahead window; the client receives
  window_remove/share_stopped on exhaustion) are verified by unit tests +
  code review ONLY until that run lands. Next children after integration.
- **(b) `MediaServerTest.ContinuousFeedMonotonicSeqDeliversEveryFrame`
  transient flake** under full-suite load (child's first PC runner run;
  UNTOUCHED MediaServer code; passes isolated rerun + full rerun). NOT a
  regression — recorded per the house flake rule; if it recurs in a Mac
  full run, classify (isolated-green + rerun-failed-green ⇒ pre-existing).
- **(c) `onEncoderRecovered` production-override monitoring gap**
  (PRE-EXISTING, still open): no production app-layer sink overrides it, so
  recovery events never reach host.log (the test sink does override — tests
  pass). Predates this merge; wedge-residual review pattern item.
- **(d) WI2 notify latency:** the drain runs on the window-source thread's
  scan cadence (~2 s) — a terminal exhaustion notification can lag the
  exhaustion by up to one scan cycle. Unmeasured live; acceptable for
  teardown semantics.
- **(e) Part A intentional lookahead-output drop:** at a sync-MFT recycle
  the unreachable lookahead outputs die with the old MFT → a brief visual
  reset is EXPECTED; the fresh MFT's in-band IDR (SPS/PPS) resyncs the
  client. Designed trade: bounded worker spin vs guaranteed stream death.

## HI-BOX-MFT-STALL-FIX — P0 video-wedge: 30 s recycle drain-freeze + stale-state watchdog kill loop — LOCAL / UNMERGED (branch `agent/H-FOUND/HI-BOX-MFT-STALL-FIX`, base `3c5e0ec972bf54c2d056d9f4256231b95884a908`) (2026-12-10) — SUPERSEDED by the MERGED record above

**Status: LOCAL / UNMERGED** — fix child never merges. Branch pushed for
preservation; integration is a later child.

**Confirmed mechanism** (live counter evidence, host PID 19196, image
`3c5e0ec`, 2026-12-10 wedge epoch + code audit of the
`1814204..99581aa..89b3c85` capture/encode-path changes):

The software H264 Encoder MFT is NOT internally stalled — it delivered its
lookahead budget (fed=21, del=3, pend=18: exactly the ~18-frame software-MFT
lookahead). The wedge is the RECYCLE machinery around it:

1. **30 s drain freeze per recycle** — `app/PacedMfH264Encoder.hpp`
   `drainLocked()` spun the FULL `kRecycleDrainMs` (30 s) per recycle waiting
   for `pending == 0`, but in CONTINUOUS (sync-MFT) mode the pending outputs
   are UNREACHABLE without more input (the lookahead must be filled, and
   filling requires feeding, which requires the drain to finish — same worker
   thread). The worker (sole encoder thread) froze 30 s per recycle → the
   measured +1 feed per ~32 s crawl and the structurally unrecoverable fresh
   MFT (killed long before its ~19-input lookahead could fill).
2. **Stale-state watchdog kill loop** — `core/capture_session_manager.cpp`
   `checkEncoderStall()` judged the FRESH encoder generation against the
   PREVIOUS generation's accounting (enc_fed/enc_delivered/enc_last_output_us
   persisted across the manager-triggered recycle), so the next check re-fired
   on the stale state and recycled the fresh MFT before it could produce.
   del stayed frozen at the initial 3-output burst across 3 recycles →
   `encoder_recycle_exhausted` (the b80c7c2 consecutive-unrecovered bound,
   working as designed) → zombie stream (client teardown gap: separate work
   item).

The "pre-stall restart" anomaly (the `[h264-enc] selected`+`smoke ok` pair
positioned at 01:05:47, before the first `encoder_stalled` at 01:05:51) is a
**stdout-buffering artifact**: the Logger's structured timestamps are
generated at call time, but the `std::printf` stderr mirror is not flushed
per line, so the pair's POSITION in the stderr snapshot reflects flush time —
it is recycle #1's `ensureInner` (true time ≈ 01:05:50–51, right after
`encoder_wedged_leaked` 01:05:50), not a pre-stall restart.

**Fix (two parts, one commit):**

- **Part A** — `app/PacedMfH264Encoder.hpp` `drainLocked()`: in continuous
  (sync-MFT) mode the drain budget is capped at `kContinuousDrainMs` (250 ms)
  — pump whatever is READY NOW and move on; the unreachable lookahead outputs
  die with the old MFT and the fresh MFT's IDR (in-band SPS/PPS) resyncs the
  client. The async/hardware envelope path keeps the full drain (its pending
  is bounded by the 8-frame envelope and reachable). Kills the 30 s feed
  freeze → recycles are fast → a healthy fresh MFT is fed continuously and
  recovers within its lookahead.
- **Part B** — `core/capture_session_manager.{hpp,cpp}`:
  `resetStallAccountingForRecycle()` resets the watchdog feed/output
  accounting (enc_fed / enc_delivered / enc_last_output_us / enc_first_feed_us
  / last_feed_us) at BOTH manager-triggered recycle sites (the deferred
  keyframe hook + the `checkEncoderStall` fire) so the fresh generation gets
  its own fair window from its first feed. The EXHAUSTION accounting
  (stall_reported / unrecovered_recycles / stall_recycles /
  last_stall_fire_us) is deliberately NOT reset — the b80c7c2
  consecutive-unrecovered bound and the per-fire cooldown are preserved;
  recovery still fires (noteEncoded exchanges stall_reported on the fresh
  generation's first output). The 89b3c85 teardown safeguard is untouched.

**Ownership:** `core/capture_session_manager.*` = H-FOUND per the AGENTS.md
directory table (file history also H-FOUND — no adjudication needed);
`app/PacedMfH264Encoder.hpp` = the app-layer encoder wrapper (H-* module
owner; this child adopts that role for the wrapper's drain path — the change
is scoped to the sync-MFT continuous drain, no envelope/async behavior
touched).

**TDD honesty:** NO portable RED exists for either part — Part A lives in a
`#ifdef _WIN32`-only header (does not compile on macOS); Part B's behavioral
difference (fair window vs stale-state re-fire) is masked headlessly by the
watchdog's cooldown + feed-recency gates at any non-fragile timing (the
cooldown and the fair window are both `encoder_stall_watchdog_ms`, so the
re-fire cadence is identical unless the fresh generation's first feed is
deliberately delayed past the cooldown — a timing-fragile construction the
house root-cause-test-flake rule forbids). Fabricating a RED was rejected.
Verification gate: (1) the FULL portable suite + the four existing
stall/recycle tests (`EncoderStallWatchdogRecyclesProactively`,
`EncoderStallRecycleBoundEndsStream`,
`EncoderStallSlowRecycleCadenceStillExhausts`,
`EncoderStallExhaustedStreamLeavesRegistry`) — all pass through the new
reset code and pin the exhaustion/recovery safeguards; (2) the PC runner
build (compiles the Win32 wrapper) at the branch head; (3) the LIVE E2E
re-run (redeploy + wedge scenario) is the definitive gate — a later child.

**Build status at commit:** Mac portable build exit 0 (all targets);
`ctest --test-dir remote-windows-host/build --output-on-failure` →
**429/429 tests passed, exit 0** (baseline 429/429 at `3c5e0ec` — no
regressions). Win32 app targets do NOT compile on macOS — NOT RUN (house
rule); the PC runner build + unit-tests at the branch head are cited in the
task report.

**Work item 2 — client-side teardown-notification gap (second commit, same
branch):** the confirmed live defect — after `encoder_recycle_exhausted` the
HOST tears the stream down (streams 1→0 via the 89b3c85 `sharedWindowIds()`
ENDED filter, verified live), but the CLIENT's frozen video window persisted
2+ minutes showing "Connection: Paired" / "Video channel: Open" / row
"Started" — host.log had NO session-end/stream-unregistered/notify event, so
the client never learned the stream died.

*Trace + judgment (recorded):* the only client-visible window/stream
lifecycle channel is the signaling `window_remove`. The media channel has no
stream-unregistered control message, and `StreamStatus` is REPLY-only to
`frame_rate_request` (no push on stream end). The wire ALREADY defines
`WindowRemovalReason::SHARE_STOPPED = 4` (`core/protocol_types.hpp:46`, name
"share_stopped" `protocol_types.cpp:45`) and the client ALREADY handles it
(`AppController.swift handleWindowRemove` → `teardownPresentation` is
REASON-AGNOSTIC + idempotent) — but the reason was defined-never-emitted. The
fix is therefore host-side EMISSION only: **NO new wire surface, NO CONTRACT
version bump, NO client change, NO test-vector/pinned-snapshot sync.**

*Fix:*
- `core/capture_session_manager.{hpp,cpp}`: `exhaustEncoder()` now queues the
  terminally-ended window in a new mutex-guarded `terminated_windows` set; new
  public `drainTerminatedWindows()` returns AND clears it (notify exactly once
  per termination) — the `sharedWindowIds()` precedent (the manager exposes
  session state; the app layer acts on it).
- `app/AppController.cpp` `ProductionWindowSink`: new `drainTerminatedStreams()`
  (drained from `handleNotifications` — the window-source thread's ~2 s
  scan/event cadence) emits `window_remove`/`share_stopped` per window through
  the emitter's canonical Remove path (synthesized Remove notification →
  `onNotification` → announced_ check/erase → `buildRemove` →
  `broadcastToPaired`) + a structured `capture.stream_end_notified` INFO line.

*Thread-safety / lifetime rationale (why the handoff):* the exhaustion signal
originates on the capture WORKER thread, but `capture_mgr` is destroyed LAST
(scope teardown, reverse construction order) — AFTER the signaling emitter +
handler. Emitting `window_remove` directly from the worker callback would be a
shutdown use-after-free; the drain runs on the WINDOW-SOURCE thread — the only
thread guaranteed stopped (`window_source.stop()`) BEFORE the emitter is
destroyed — so the emission can never outlive the emitter. During a real
shutdown the client instead learns of the end via the signaling connection
close (`server.stop()`), so skipping a queued notify then is correct.

*Ownership:* `core/capture_session_manager.*` = H-FOUND (AGENTS.md directory
table); the `app/AppController.cpp` drain only FEEDS the existing RW-H-017
(H-WINDOWS) emitter, which is unchanged — this child adopts the app-layer role
for the drain. No `win32/`, `network/`, protocol, or client-tree paths touched.

*TDD (real RED→GREEN, portable — unlike work item 1's Win32-only Part A):*
extended the existing `EncoderStallExhaustedStreamLeavesRegistry` (drives a
never-recovering `StalledEncoderFactory` to exhaustion). RED (before the
`exhaustEncoder` population), verbatim:
`capture_pipeline_test.cpp:2629: Failure — Expected: (std::find(ended.begin(),
ended.end(), "stall-registry-1")) != (ended.end()) … encoder_recycle_exhausted
must queue the window for client notification (drainTerminatedWindows) so the
dead video window is torn down` → `[ FAILED ] … (1016 ms)`, `0% tests passed,
1 tests failed out of 1`. GREEN (after): full portable suite **429/429 passed,
exit 0** (27.31 s). The app-layer drain/emit (`AppController.cpp`) is WIN32-only
(NOT RUN on macOS — house rule); its compile gate is the PC runner build at the
branch head, cited in the task report.

## HI-BOX-ENCODER-FEED-FIX — P0 video-wedge: dead-stream teardown after encoder_recycle_exhausted + stall observability — MERGED (FF) @ 89b3c8573c840e51d62df88e337d6d203f4cf8e3 (2026-12-10)

**MERGED (FF) to main @ `89b3c8573c840e51d62df88e337d6d203f4cf8e3`**
(base `4ec69278cfc66ce44a4578e25608426d2a06ad84`, exactly 1 commit, true
fast-forward — merge-base verified before merge). The fix branch
`agent/H-FOUND/HI-BOX-ENCODER-FEED-FIX` ref is KEPT. The child entry below
keeps its historical content; its "LOCAL / UNMERGED" marker is SUPERSEDED by
this record.

**Integration re-verification (INTEGRATOR, independent of the child's run):**

- **Mac CLEAN rebuild + full ctest at the exact tip** (build dir wiped, fresh
  `cmake -DCMAKE_BUILD_TYPE=Release` configure, `-j 18`): build exit 0;
  `ctest --test-dir remote-windows-host/build --output-on-failure` →
  **429/429 tests passed, exit 0** (27.34 s). Win32 app targets do NOT
  compile on macOS — NOT RUN (house rule).
- **INDEPENDENT RED reproduction** (throwaway worktree at the tip, ONLY
  `core/capture_session_manager.cpp` reverted to `4ec6927`, new test kept):
  `CapturePipeline.EncoderStallExhaustedStreamLeavesRegistry` genuinely FAILS
  (exit 1), verbatim:
  `capture_pipeline_test.cpp:2613: Failure — Expected equality of these values:
  std::find(ids.begin(), ids.end(), "stall-registry-1") Which is: 8-byte
  object <30-55 D2-00 01-00 00-00> / ids.end() Which is: 8-byte object
  <48-55 D2-00 01-00 00-00> — an ENDED (exhausted) session must leave
  sharedWindowIds ...` → `[ FAILED ] ... (1053 ms)`. Worktree removed +
  pruned. Citation note: the child's entry quotes line 2599 for the same
  assertion; in the COMMITTED file the assertion is at line 2613 (the child
  measured a working state before its final comment lines landed). Same
  failure mechanism and message — no discrepancy in substance.
- **Protocol contract untouched:** both proto copies re-hashed at the tip —
  `remote-windows-host/protocol/remote_windows.proto` ==
  `remote-windows-client/Protocol/Contract/remote_windows.proto` ==
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  (the standing contract hash). Diff scope verified: exactly the 3 declared
  files, all in `remote-windows-host/`; client tree untouched.
- **Consumer audit (sharedWindowIds / IMediaSharedProvider):** the ONLY
  production consumer of `CaptureSessionManager::sharedWindowIds()` is
  `MediaServer::syncStreams` (`network/media_server.cpp:307-350`, called
  periodically from the push loop `:432` and at init `:102`) via
  `SharedWindowsProvider` (`app/AppController.cpp:1007-1012`); the FR-04
  branch (`:334-349`) unregisters exactly the ids ABSENT from the shared set
  — excluding `Ended` is the intended mechanism. `SelftestMediaShared`
  (`AppController.cpp:221`) returns a fixed list (unaffected). `isShared()`,
  `sharedCount()`, `metrics()` remain map-based (Ended sessions still visible
  to metrics/policy paths); the registry recreate path reads the map directly
  (`onRegistryNotification` `:918-926`, `:940-947`), NOT sharedWindowIds —
  unaffected; a recreated session is a fresh Running entry and re-enters the
  shared view normally. Test-tree providers are pass-throughs or own fakes.
  No consumer legitimately needs Ended sessions in the shared view.
- **Destructor join-path trace (safety-critical):** the destructor now
  collects ALL ids INCLUDING Ended directly from `impl_->sessions` under
  `impl_->mu`, then `unshareWindow` each — semantics IDENTICAL to pre-fix
  (the old `sharedWindowIds()` also returned every id). `joinAndRelease` is
  guarded by `worker.joinable() && !worker_joined` (`:249`) → exactly-once
  join (no `std::system_error` double-join; no missed join). An Ended session
  from `exhaustEncoder` is worker-EXITED with `worker_exited` set as the
  worker's last act under `worker_mu` (worker loop `:714` break → `:782-786`)
  → the bounded cv-wait returns immediately → `join()` → entry erased.
  Leaked sessions were MOVED OUT of `impl_->sessions` by `leakSessionEntry`
  (`:281-290`) → the destructor never re-collects them; their detached
  workers and never-destroyed `leaked_sessions` holder preserve 99581aa's
  bounded-leak/no-wedge invariants. Lock order unchanged
  (`teardown_mu → impl_->mu → worker_mu`; joins outside `impl_->mu`).
- **Counter token (rule 9 + lock safety):** `fed`/`delivered` are loaded at
  the top of `checkEncoderStall` (`:1248-1249`, atomics; worker thread is the
  sole feeder), `pend` derived; the event is structured integers only — no
  payload/window contents/typed text/secrets. The stable `encoder_stalled`
  prefix is preserved; the ONLY exact-match filter in the app layer is
  `reason != "start_failed"` (`AppController.cpp:788`), so the suffixed token
  reaches host.log verbatim. NO new lock acquisitions (the `noteEncoderError`
  → `impl_->mu` call existed at the same point pre-fix; `checkEncoderStall`
  runs on the worker with no locks held). 96-byte buffer is sufficient for
  worst-case widths (92 incl. NUL); `snprintf` truncates safely regardless.
- **onEncoderRecovered (child's lead (e), confirmed):**
  `core/capture_encoder.hpp:130` is a default no-op; the ONLY override in the
  tree is the test sink (`capture_pipeline_test.cpp:330`) — production never
  logs `capture.encoder_recovered`. A monitoring gap, NOT the wedge
  mechanism; recorded as follow-up (#c), deliberately not fixed here.
- **Split decision: KEPT COMBINED (one commit).** The destructor change is
  atomic with the `sharedWindowIds()` Ended filter: splitting would leave an
  intermediate commit whose destructor skips Ended sessions → destroying a
  joinable `std::thread` → `std::terminate` (a bisect-breaking commit). Plus
  AGENTS rule 4 requires the STATUS.md update in the same change, and the two
  changes intermix in the same files. Combined is correct here.
- **Ownership:** `core/capture_session_manager.cpp` sits in H-FOUND-assigned
  `core/` (AGENTS table) and its file history is the H-FOUND capture-session
  lineage (99581aa HI-BOX-WEDGE-ENCODER-FIX, b80c7c2 HI-BOX-LIVELOCK); this
  fix continues that lineage under `agent/H-FOUND/...`. No cross-owner edit.

**STATUS HONESTY (reviewed):** the child's entry is honest about scope — it
fixes the dead-stream TAIL (user-visible wedge signature: `streams=1` +
frozen counters after `encoder_recycle_exhausted`) and explicitly states the
encoder-side ROOT of the initial freeze is NOT fully confirmed headlessly.
It does NOT claim P0 "video not flowing" is resolved. Historical entries
intact (the child's diff was purely additive). All cited SHAs
(`4ec6927`, `b80c7c2`, `99581aa`, `ba1fbbb`, `7834dce`) resolve.

**Follow-ups (recorded, NOT fixed here):**

- **(#a) The encoder-side wedge ROOT is OPEN.** This merge removes the
  dead-stream tail, NOT the reason the recycle never re-flowed. Next step:
  a DIAGNOSTIC E2E on the redeployed image reading the new `fed/del/pend`
  counters on `encoder_stalled` events — `pend > 0` persisting across
  recycles ⇒ MFT-internal stall (feed reached the MFT, output never came
  back); `fed` frozen ⇒ feed-path death (worker stopped feeding). DO NOT
  treat P0 "video not flowing" as resolved until that evidence lands.
- **(#b) Teardown-fix live-verification** (`streamsRegistered -> 0` + client
  video window torn down after `encoder_recycle_exhausted`) rides with the
  same diagnostic E2E — unit-green is not live-validated.
- **(#c) `onEncoderRecovered` production override** = monitoring gap
  (`capture.encoder_recovered` never logged in production; default no-op at
  `capture_encoder.hpp:130`). Bounded follow-up task: wire the app-layer
  sink override (the `onEncoderAdopted` pattern).
- **(#d) PC runner re-verification at the merged head** (`prepare -Sha
  89b3c85...` → build + unit-tests + selftest) is the DEPLOY child's job —
  NOT run in this integration (no PC commands; the live session was
  untouched: host PID 11892 on DESKTOP-PC, Mac client PID 35614).
- **(#e) Log-parser prefix match:** external parsers doing EXACT match on
  `encoder_stalled` must switch to PREFIX match (the token now carries a
  ` fed=N del=M pend=K` suffix). In-repo grep found NO exact-match consumer
  (the only strict filter is `start_failed`, `AppController.cpp:788`; the
  three in-repo test assertions were switched to `hasErrorPrefix` by this
  fix) — recorded here for ops/external tooling.

## HI-BOX-ENCODER-FEED-FIX — P0 video-wedge: dead-stream teardown after encoder_recycle_exhausted + stall observability — LOCAL / UNMERGED (branch `agent/H-FOUND/HI-BOX-ENCODER-FEED-FIX`, base `4ec6927`) — SUPERSEDED by the MERGED record above

**Scope:** HOST tree only (`remote-windows-host/`), `core/capture_session_manager.cpp`
+ `tests/capture_pipeline_test.cpp` + this STATUS.md. Zero client-tree/protocol
edits. The 99581aa watchdog + bounded teardown + b80c7c2 exhaustion are KEPT
(not reverted).

**The wedge (established by the diagnosis, re-verified against the preserved
PC logs):** on image `4ec6927` (host PID 11892, log
`hostlog-epoch-11892-preserved.log`) video froze 2 s after `capture.share_ok`
at `frames_stored=2 packets_sent=1 keyframes_sent=1`; the encoder watchdog then
recycled 3× (`encoder_stalled` at ~33 s cadence, `encoder_wedged_leaked`) and
finally fired `encoder_recycle_exhausted` at 22:11:49Z — **but the dead stream
was NEVER torn down**: `streams=1` persisted with frozen counters for the rest
of the log and the client kept a frozen video window. `obsolete_drops` climbed
39→9994 (~30 fps) the whole time: capture kept delivering while the encoder
side was dead, and the push loop re-dropped the same frozen gap-AU every tick
(`media_server.cpp` push-loop obsolete-drop does not advance `last_sent`), which
also explains `packets_sent = frames_stored − 1`. NO HRESULT signatures
anywhere — a silent software-MFT stall, not the driver-removed/media-type class.
Freeze-point variance across runs (2/1, 92/91, 272/271) ⇒ a race, not geometry.

**Mechanism — CONFIRMED for the teardown defect (the deliverable fixed here):**
`exhaustEncoder` (`core/capture_session_manager.cpp`) sets the session `Ended`,
stops the encoder and errors out, but leaves the session in `impl_->sessions`.
`sharedWindowIds()` returned ALL session ids INCLUDING `Ended`, and that list is
the `IMediaSharedProvider` view the media server's `syncStreams` registers
streams from (`app/AppController.cpp` `SharedWindowsProvider`). `syncStreams`
(`network/media_server.cpp`) only unregisters a stream when its id is ABSENT
from the shared set — so an `Ended` session kept its stream registered forever:
`streamsRegistered()==1`, frozen counters, client holds a frozen window. The
session-entry is the wedge's user-visible tail; the encoder-side ROOT of the
initial freeze (why the recycle re-smokes but the stream never re-flowed) is
NOT fully confirmed headlessly — see Risks / next-step evidence.

**Fix 1 — dead-stream teardown (`fix(capture)`):** `sharedWindowIds()` now
EXCLUDES `Ended` sessions, so the media server's existing `syncStreams`
unregisters the dead stream (`streamsRegistered -> 0`) and the client's frozen
window is torn down through the EXISTING session-end path — **no new wire
messages**. The session stays in the map (`Ended`) for metrics + the
registry-driven recreate path. The manager destructor was made to collect ALL
session ids (INCLUDING `Ended`) directly from the map before `unshareWindow`,
so every worker thread is still joined (an `Ended` session is worker-EXITED but
NOT JOINED; destroying a `Session` with a joinable `std::thread` is
`std::terminate`) — this keeps the bounded-leak / no-wedge invariants intact.

**Fix 2 — stall observability (`chore(capture)`):** the `encoder_stalled`
event now carries the per-frame watchdog counters
(`encoder_stalled fed=N del=M pend=K`) so a future stall is NOT silent — fed /
delivered / pending answer "was the feed active and how much was in flight when
output stopped", the exact question the 2026-12-09 wedge could not answer.
Stable `encoder_stalled` prefix kept verbatim (house token convention, cf.
`encode_failed 0x%08X`); structured tokens only — never payload / window
contents / secrets (AGENTS rule 9). Tests match the token by prefix via a new
`EncodedSink::hasErrorPrefix` helper.

**TDD (RED→GREEN, real):** new test
`CapturePipeline.EncoderStallExhaustedStreamLeavesRegistry` drives a
`StalledEncoderFactory(recover_after=-1)` to `encoder_recycle_exhausted` and
asserts the `Ended` session LEAVES `sharedWindowIds()` (the media-provider
view) + is still cleanly releasable (`unshareWindow` OK, `leakedSessionCount()==0`).
RED pre-fix (verbatim): `capture_pipeline_test.cpp:2599: Failure — Expected
equality of these values: std::find(ids.begin(), ids.end(), "stall-registry-1")
Which is: 8-byte object <60-8E A2-04 01-00 00-00> / ids.end() Which is:
8-byte object <78-8E A2-04 01-00 00-00>` → `[ FAILED ]` (the Ended session
stayed in the shared set). GREEN post-fix: `[ OK ] EncoderStallExhausted-
StreamLeavesRegistry (1077 ms)`. The 3 pre-existing stall tests were updated to
`hasErrorPrefix` and still pass; full stall suite 4/4 green.

**Verification (measured):** Mac portable ctest at branch head: **429/429
passed, exit 0** (baseline 428 + 1 new test; `ctest --test-dir
remote-windows-host/build --output-on-failure`, 28.02 s). PC runner build +
unit-tests run separately at the same head (see branch report). Win32 app
targets do NOT compile on macOS — recorded NOT RUN here.

**Next-step evidence needed (encoder-side ROOT of the initial freeze):** the
teardown fix ends the dead stream, but the encoder-side reason the recycle
never re-flowed is not headlessly reproducible (real MF-encoder-only). The new
`fed/del/pend` counters on `encoder_stalled` + a redeploy of this branch are
the evidence the next live run will produce: if `pend` stays >0 across recycles
the feed reached the MFT but output never came back (MFT-internal stall); if
`fed` is frozen the worker stopped feeding (feed-path bug). That distinguishes
the two remaining hypotheses on the next live session.

## HI-BOX-REVERT6-AND-LIVELOCK — REVERT of ba1fbbb (#6 geometry: announce-vs-capture race wedged the encoder, P0) + encoder-stall recycle-bound reachability fix — MERGED (FF) @ b80c7c25e39c100b39ffbcc24308b87f002cff96 (2026-12-10)

**MERGED (FF) to main @ `b80c7c25e39c100b39ffbcc24308b87f002cff96`**
(HI-BOX-REVERT6-AND-LIVELOCK integration — INTEGRATION, 2026-12-10):
main fast-forwarded from `7834dce8cc306f2ed51964e85034dd98da2ce7ac`
(== origin/main pre-merge; `git merge-base --is-ancestor` verified, zero
conflicts, linear FF) to `b80c7c25e39c100b39ffbcc24308b87f002cff96`
(== branch head == origin/agent/H-FOUND/HI-BOX-REVERT6-AND-LIVELOCK) —
exact: TWO commits (`9d9c0e9` revert(capture): HI-BOX-GEOMETRY ba1fbbb —
announce-vs-capture race wedged the encoder (P0) and did not fix #6;
`b80c7c2` fix(capture): HI-BOX-LIVELOCK — encoder-stall recycle bound
unreachable at the production cadence (99581aa #3 watchdog livelock)),
HOST tree only, 8 files +237/−414: core/capture_crop.hpp (DELETED −142),
core/capture_session_manager.cpp (+31), core/capture_session_manager.hpp
(±13), docs/STATUS.md (+103), tests/CMakeLists.txt (−10),
tests/capture_crop_test.cpp (DELETED −164),
tests/capture_pipeline_test.cpp (+86), win32/capture/WgcCaptureSource.cpp
(−102 net) — zero client-tree/protocol edits (verified by
`git diff --name-only`; proto sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
IDENTICAL in both trees). The two LOCAL entries below are CONVERGED by
this record: their "LOCAL / UNMERGED" markers are SUPERSEDED; their
root-cause analyses stand.

**Revert completeness (integrator re-verified AT THE TIP, not the fix
child's report):** `git diff ba1fbbb~1 b80c7c2 --
win32/capture/WgcCaptureSource.cpp` is EMPTY (byte-identical restoration
of the pre-ba1fbbb state — pool sized from the request/announced geometry,
no per-frame crop, original frame handler); capture_crop.hpp +
capture_crop_test.cpp absent at the tip; ZERO code references to
capture_crop / computeClientCrop / computeCapturePoolMax /
scaleAnchorToSurface remain (git grep at tip — only the historical STATUS
entries mention them); tests/CMakeLists.txt: the #6 capture_crop_test
registration removed while the #9 catalog registrations (launch_gate_test,
catalog_source_composite_test, packaged_app_source_test — added by
f57c7d9) and the tray test are intact. Ownership adjudication: the revert
touches win32/capture/ (H-MEDIA per remote-windows-host/AGENTS.md) but is
a PURE restoration of a merged change — the empty diff above proves no
H-MEDIA-foreign logic was introduced; the livelock fix touches
core/capture_session_manager.{hpp,cpp}, whose file-level history is the
media-pipeline lineage (99581aa = the very #3 watchdog this fix repairs) —
file-level ownership wins over the coarse directory table (house rule);
recorded, not a blocker.

**Independent re-verification (integrator, at the exact tip `b80c7c2`).**
Mac host ctest RE-RUN with a CLEAN rebuild (build dir wiped; fresh
configure + full build + ctest --output-on-failure): **428/428 passed,
exit 0** (26.89 s; baseline 434 − 7 crop tests removed by the revert + 1
new test). The new test passes individually (#146
CapturePipeline.EncoderStallSlowRecycleCadenceStillExhausts, 1.92 s) and
the pre-existing watchdog tests pass UNCHANGED (#144
EncoderStallWatchdogRecyclesProactively 0.73 s, #145
EncoderStallRecycleBoundEndsStream 1.03 s — the sliding-window bound is
kept as the fast-cadence disjunct, so the original 99581aa behaviour is
unregressed). **INDEPENDENT RED REPRODUCTION** (throwaway worktree at the
tip; ONLY b80c7c2's core/ changes reverted to 7834dce, the new test kept;
capture_pipeline_test built): verbatim —
`capture_pipeline_test.cpp:2513: Failure / Value of: waitFor([&] { return
sink.hasError("stall-cadence-1", "encoder_recycle_exhausted"); }, 3000) /
Actual: false / Expected: true` — `[ FAILED ]
CapturePipeline.EncoderStallSlowRecycleCadenceStillExhausts (6504 ms)`
(exhaustion NEVER fires at the slow cadence against the unfixed
window-only bound — the test is a genuine regression guard; worktree
removed afterwards via `git worktree remove --force` + prune).

**Livelock-fix review verdict (integrator, file re-read at the tip):**
`Session::unrecovered_recycles` is WORKER-THREAD ONLY (checkEncoderStall
runs solely in the worker loop; the startSession reset sits under
impl_->mu at the encoder-generation boundary AFTER the previous worker was
joined or leaked — the same established pattern as the adjacent
stall_recycles/last_stall_fire_us fields, so no cross-generation leakage
and no race). stall_reported semantics traced: noteEncoded exchanges it to
false when output resumes (the delivery-restored signal), the watchdog
stores true at each fire — `load()==false` at a fire therefore means
delivery recovered since the last fire and the streak resets. Exhaustion
trace: fires 1–3 each recycle with the streak growing 1→3 (three
CONSECUTIVE recycles that did not restore delivery), fire 4 ends the
session with `encoder_recycle_exhausted` — cadence-INDEPENDENT, bounded at
exactly encoder_recycle_max recycles. The window bound is checked FIRST
and unchanged (fast-cadence leak-rate bound kept). No locks are acquired
by the new code (no lock-ordering impact); #1 bounded teardown
(joinAndRelease) and encoder-side kRecycleDrainMs untouched. Secret scan
of the merged diff: clean. All cited git SHAs sweep-verified to resolve
(`git rev-parse --verify <sha>^{commit}`). Windows runner: the fix child
reported build_ok + 488/488 at this exact tip; the integrator did NOT
re-run the runner (the task gate is the Mac ctest; the LIVE session —
host rwh-host.exe PID 7100 on DESKTOP-PC + Mac client PID 35614 — and the
PC checkout were left untouched; no PC commands were issued).

**Follow-ups:**
- (#a) **Issue #6 is REOPENED** (the client-area clipping RETURNS with
  this revert — ACCEPTED, since ba1fbbb never fixed it): a dedicated
  re-fix task is REQUIRED, addressing the announce-vs-capture geometry
  race root cause (client rect announced at window creation vs pool sized
  from GetWindowRect ~20 s later at capture START) with 168-DPI /
  startOnThread-wiring tests. Do NOT re-land the ba1fbbb crop shape.
- (#b) The livelock fix is verified via the simulation harness ONLY
  (RED→GREEN at test-scale arithmetic) — LIVE confirmation is pending the
  redeploy + E2E.
- (#c) NEXT children: PC redeploy of the new image (staged artifact at
  the merge head) + clean E2E video-flow proof (staged verdicts: capture
  / encode / delivery / render) + live encoder_recycle_exhausted
  behaviour confirmation on the recovered stream.

The final main head after THIS docs-only record differs from the verified
head `b80c7c2` only in docs/STATUS.md (no build inputs) — the 428/428 run
covers the final tree; the post-record re-run at the final head is
recorded in the integration report.

## HI-BOX-LIVELOCK — encoder-stall recycle bound UNREACHABLE at the production cadence (99581aa #3 watchdog livelock) — LOCAL / UNMERGED (2026-12-09) — SUPERSEDED by the MERGED record above

**LOCAL / UNMERGED** — branch `agent/H-FOUND/HI-BOX-REVERT6-AND-LIVELOCK`
(commit 2; base main `7834dce8cc306f2ed51964e85034dd98da2ce7ac`; fix child,
2026-12-09; the INTEGRATION child reviews/merges). Owner scope: core/
(H-FOUND). Companion to the HI-BOX-REVERT6 entry below (commit 1, the
`ba1fbbb` revert).

**THE LIVELOCK (proven 2026-12-09, diagnosis of the deployed `7834dce`
image):** `99581aa`'s #3 encoder-stall watchdog bounds the recycle loop
with `stall_recycles.size() >= encoder_recycle_max (3)` inside a sliding
window of `encoder_recycle_window_ms (60000)`. But EVERY recycle blocks
the worker ~30 s in `drainLocked` (`kRecycleDrainMs`,
app/PacedMfH264Encoder.hpp), so recycles fire at a ~32 s period: THREE
recycles span ~64 s > the 60 s window, the window only ever retains 2
timestamps, the bound of 3 is NEVER reached, `exhaustEncoder` NEVER
fires — and a stalled encoder that cannot be recovered zombifies forever
(session never ends, delivery never resumes). Live-log proof:
`encoder_recycle_exhausted=0` AND `encoder_recovered=0` across the entire
log, with a ~32-34 s stall/recycle cadence matching the 30 s drain.

**THE FIX (this commit — core/capture_session_manager.{hpp,cpp}, TDD):**
a CONSECUTIVE-UNRECOVERED-RECYCLE counter (`Session::unrecovered_recycles`,
WORKER-THREAD ONLY, reset per encoder generation in startSession). At each
watchdog fire: if `stall_reported` is NOT set (noteEncoded exchanges it on
recovery — the delivery-restored signal), the streak resets; otherwise it
grows. At `encoder_recycle_max` (3) consecutive recycles that did NOT
restore delivery the session ends with `encoder_recycle_exhausted` (the
registry-driven recreate path can retry within the existing
`max_recreate_attempts` bound). The counter is CADENCE-INDEPENDENT — the
~30 s drain can no longer make the bound unreachable. The sliding-window
bound is KEPT as the fast-cadence leak-rate bound (3 recycles in 60 s even
with recoveries between them still exhausts — the original 99581aa
intent); exhaustion now fires when EITHER bound trips. 99581aa's #1
bounded teardown (joinAndRelease) and the watchdog itself are UNCHANGED;
`kRecycleDrainMs` is encoder-side and untouched.

**TDD (RED → GREEN):** new test
`CapturePipeline.EncoderStallSlowRecycleCadenceStillExhausts`
(tests/capture_pipeline_test.cpp) reproduces the production arithmetic at
test scale (window 600 ms < 2 × the ~400 ms recycle period, max 3,
NEVER-recovering encoder). RED against the unfixed bound — verbatim:
`capture_pipeline_test.cpp:2513: Failure / Value of: waitFor([&] { return
sink.hasError("stall-cadence-1", "encoder_recycle_exhausted"); }, 3000) /
Actual: false / Expected: true` — `[ FAILED ]
CapturePipeline.EncoderStallSlowRecycleCadenceStillExhausts (6570 ms)`
(exhaustion NEVER fires at the slow cadence). GREEN after the fix —
`[       OK ] CapturePipeline.EncoderStallSlowRecycleCadenceStillExhausts
(2032 ms)`. Full capture_pipeline_test 49/49; Mac host ctest 428/428
(baseline 434 at 7834dce − 7 crop tests removed by the commit-1 revert +
1 new test). The existing `EncoderStallRecycleBoundEndsStream` (fast
cadence, window bound reachable) and `EncoderStallWatchdogRecyclesProactively`
(recovery path) still pass unchanged — the fix is strictly ADDITIVE to
exhaustion reachability.

## HI-BOX-REVERT6 — REVERT of ba1fbbb (#6 geometry: announce-vs-capture race wedged the encoder, P0) — LOCAL / UNMERGED (2026-12-09) — SUPERSEDED by the MERGED record above

**LOCAL / UNMERGED** — branch `agent/H-FOUND/HI-BOX-REVERT6-AND-LIVELOCK`
(base main `7834dce8cc306f2ed51964e85034dd98da2ce7ac`; fix child,
2026-12-09; the INTEGRATION child reviews/merges). Owner scope:
core/ + win32/capture (H-FOUND).

**REVERT of `ba1fbbb` (HI-BOX-GEOMETRY-AND-TRAY-FIX #6 — the client-area
crop / pool-extent change) is IN COMMIT 1 of this branch.** A systematic
root-cause diagnosis of the deployed Phase-1 image (main `7834dce`) PROVED
`ba1fbbb` introduced an ANNOUNCE-VS-CAPTURE GEOMETRY RACE: the client rect
is announced via GetClientRect at window CREATION, but the capture pool is
sized from GetWindowRect read ~20 s LATER at capture START
(win32/capture/WgcCaptureSource.cpp startOnThread); the window changes size
in between (announced client 465x538 vs pool-derived winrect 466x438 — a
client area CANNOT be taller than its window rect), so the encoder is fed
frames whose geometry mismatches the declared size and the MF H.264 encoder
STALLS. Consequences, both proven on multiple fresh host instances + a
clean re-test (fresh host, fresh pairing, one charmap):
(a) **P0 VIDEO REGRESSION** — the encoder wedges ~5-9 s into a stream
(e.g. freezes at frames_stored=92/packets_sent=91 or 272/271) and delivery
NEVER recovers: a zombie stream (packets_delta=0, delivered_fps=0.0
forever, obsolete_drops climbing). Deterministic regression vs the
pre-deploy ~45 fps baseline (old image `1814204` flowed fine with the same
app; the encoder files app/PacedMfH264Encoder.hpp +
win32/video/h264_encoder_mf.cpp are UNCHANGED in 1814204..7834dce — the
old self-consistent geometry (pool = request/announced geometry, delivered
as-is) flowed).
(b) `ba1fbbb` **did NOT actually fix issue #6** — the delivered frame is
STILL clipped (452x429 vs announced 465x538; bottom grid rows + Copy/Close
not visible) because of the same geometry race. `ba1fbbb` is therefore a
PURE REGRESSION: it broke video AND did not fix #6.

**Issue #6 is REOPENED** (the client-area clipping RETURNS with this
revert — ACCEPTED, since ba1fbbb never fixed it anyway). #6 will be
re-fixed properly in a SEPARATE dedicated task addressing the
geometry-race root cause (announce-vs-capture consistency) with 168-DPI /
startOnThread-wiring tests. Do NOT re-land the ba1fbbb crop shape.

The revert removes core/capture_crop.hpp + tests/capture_crop_test.cpp
(both added by ba1fbbb) and restores win32/capture/WgcCaptureSource.cpp to
its pre-ba1fbbb state (pool sized from the request/announced geometry, no
per-frame crop, original frame handler) — verified byte-identical to
`ba1fbbb~1`. No later commit depends on the removed files (git log
ba1fbbb..main over the three paths: only f57c7d9 #9 touched
tests/CMakeLists.txt, for the catalog tests — unrelated). Historical merge
records below are KEPT (this entry documents the revert on top of them).

## HI-BOX-CATALOG-PACKAGED-APPS (#9 packaged AppX apps in the catalog + AUMID launch path) — MERGED (FF) @ f57c7d9b0969f93d5d9d776c0740b01d65c97f14 (2026-12-09)

**MERGED (FF) to main @ `f57c7d9b0969f93d5d9d776c0740b01d65c97f14`**
(HI-BOX-CATALOG-PACKAGED-APPS integration — INTEGRATION, 2026-12-09):
main fast-forwarded from `ec4e2353b91928c80bfbcd4eeda43d9c0752b529`
(== origin/main pre-merge; merge-base == pre-merge main, zero conflicts,
linear FF) to `f57c7d9b0969f93d5d9d776c0740b01d65c97f14` (== branch head
== origin/agent/H-FOUND/HI-BOX-CATALOG-PACKAGED-APPS) — exact: ONE commit
(`f57c7d9` fix(catalog): enumerate packaged (AppX) apps + AUMID launch
path (#9)), HOST tree only, 13 files +1151/−15: CMakeLists.txt (+5/−1),
app/AppController.cpp (+12/−1), core/catalog_source_composite.hpp (NEW
+50), core/launch_gate.hpp (NEW +91), docs/STATUS.md (+99),
tests/CMakeLists.txt (+18/−3), tests/catalog_source_composite_test.cpp
(NEW +178), tests/launch_gate_test.cpp (NEW +233),
tests/packaged_app_source_test.cpp (NEW +147),
win32/catalog/PackagedAppSource.cpp (NEW +161),
win32/catalog/PackagedAppSource.hpp (NEW +53),
win32/catalog/Win32Launcher.cpp (+73), win32/catalog/Win32Launcher.hpp
(+31/−10) — zero client-tree/protocol edits (verified by
`git diff --name-only`). Owner scope per the commit body: H-FOUND
(core/) + H-CATALOG/H-* (win32/catalog/, app/) — the AGENTS.md table
assigns core/ to H-FOUND and win32//app/ to the H-* module owners;
consistent, no cross-owner opportunistic edits. The LOCAL entry below is
CONVERGED by this record: its "LOCAL / UNMERGED" marker is SUPERSEDED;
its root-cause analysis stands.

**Independent re-verification (integrator, at the exact head `f57c7d9`).**
Mac host ctest RE-RUN at the tip with a CLEAN rebuild (build dir wiped;
configure + full build + ctest): **434/434 passed, exit 0** (24.31 s;
baseline 424 + 10 new portable — LaunchGate x7, CompositeCatalogSource
x3, ctest #402-#411, each passing individually). The final main head
after THIS docs-only record differs from the verified head `f57c7d9` only
in docs/STATUS.md (no build inputs) — the 434/434 run covers the final
tree; the post-record re-run at the final head is recorded in the
integration report. Windows runner at this exact tip was run by the fix
child (build_ok; "100% tests passed out of 494", ctest_exit=0 — baseline
478 + 16, including PackagedAppSource.EnumeratesNotepadAndCalculator) —
the integrator did NOT re-run the runner (no specific doubt the Mac-side
review could not resolve; the Win32 enumeration/activation adapters are
compile-gated on the PC and the fixer's build_ok + 494/494 at the tip is
the compile+test evidence; the live host+client session and the PC
checkout were left untouched). Protocol contract byte-identical: sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` in BOTH
trees; secret scan of the diff: clean (zero matches). All cited git SHAs
sweep-verified to resolve (`git rev-parse --verify <sha>^{commit}`). The
fixer's transient doubled-path STATUS.md edit failure was confirmed
RECOVERED on the branch: the LOCAL/UNMERGED entry reads complete and
coherent end-to-end (no stray/duplicated text), and the full suite is
green at the head.

**AGENTS rule-5 SECURITY verdict: MERGE — the wire→catalog→gate→
activation trace holds; no code path lets a wire-supplied value reach an
OS activation/exec call without passing a host-built catalog record +
the gate.** Trace with file:line evidence (all re-read by the
integrator at the head):
(1) WIRE CARRIES ONLY app_id — `protocol/remote_windows.proto:205-207`
`message LaunchApp { string app_id = 1; }` (no other field exists);
`core/catalog_service.cpp:96-126` `LaunchService::handleLaunch` resolves
app_id -> `catalog_.find` -> `LaunchRequest{rec->app_id,
rec->launch_target, appTypeFromSource(rec->source)}` (:116-117), and an
unknown app_id returns `unknown_app_id` (:104-109) BEFORE the launcher is
touched. The launcher interface is invoked at EXACTLY ONE site in the
whole tree (`grep -rn 'launcher_->launch' core/ app/ win32/` ->
catalog_service.cpp:118 only); the selftest path (AppController.cpp:1376)
uses fake source/launcher/probe and never a real one.
(2) GATE — `core/launch_gate.hpp:69-90` `decideLaunchTarget`: PACKAGED +
well-formed AUMID -> kAllowPackagedActivation; ".lnk"-suffixed target ->
kAllowShortcut (the .lnk contract, unchanged); everything else -> kDeny.
`win32/catalog/Win32Launcher.cpp:102-113`: kDeny returns "unauthorized"
BEFORE any OS call (the switch is step 0, above utf8ToWide/existence/
roots checks); kAllowPackagedActivation -> launchPackaged; kAllowShortcut
falls through to the untouched .lnk path. Type<->target consistency is
enforced both ways: an AUMID under WIN32_SHORTCUT/USER_ADDED and a
path/URI under PACKAGED are both denied.
(3) ONE RULE TWO USES — `core::isWellFormedAppUserModelId`
(launch_gate.hpp:40-66) is the SAME predicate that filters
PackagedAppSource enumeration (PackagedAppSource.cpp:117-118) AND gates
the launch (launch_gate.hpp:72-75): a target the source could never emit
can never pass the gate. The predicate rejects empty/oversized/multiple
'!'/empty sides/control/non-ASCII and the path/URI/shell metacharacters
(`\ / : * ? " < > |`).
(4) ACTIVATION SURFACE — Win32Launcher.cpp launchPackaged:
`IApplicationActivationManager::ActivateApplication(aumid, NULL, AO_NONE,
&pid)` — NULL arguments + AO_NONE: no command/argument surface at all;
no process handle retained (liveness falls back to pid via
LaunchService::sweep -> ProcessProbe::isAlive — the same path a .lnk
launch whose shell reports no process takes). The AUMID passed to
ActivateApplication derives solely from `req.launch_target`, which
LaunchService fills solely from a host-built catalog record.
(5) SECURITY TESTS — all pass at the head and genuinely pin the
discipline: LaunchGate.RawAumidOrUnknownAppIdIsUnknownAndNeverReachesLauncher
(raw AUMID / forged app_id -> unknown_app_id, launcher.call_count==0 —
Mac #408), LaunchGate.PackagedRequestWithForgedOrMalformedTargetIsDenied
(#403: cmd.exe path, shell: URI, ms-app: URI, 11 malformed shapes ->
kDeny), and on the runner (Win32LauncherPackaged, hermetic — no real
activation): ForgedPathUnderPackagedTypeIsUnauthorized,
MalformedAumidIsUnauthorized, AumidUnderShortcutTypeIsUnauthorized,
WellFormedNonexistentAumidFailsTypedNotUnauthorized (a well-formed but
NONEXISTENT AUMID passes the gate and fails typed launch_failed — the
discriminator that proves the gate is type-consistent, not a shape
free-for-all).

**Catalog assessment (integrator). ENUMERATION: correct.** Shell.Application
COM over shell:AppsFolder: CoInitializeEx(MTA) with the
RPC_E_CHANGED_MODE guard (PackagedAppSource.cpp:70-71), CoCreateInstance
with the locally-declared registry-verified CLSID (the value is absent
from SDK headers — the local-declaration pattern has repo precedent,
SLGP_LONGPATH; the typed IIDs come from __uuidof so no SDK IID symbol
links), IShellDispatch::NameSpace(VT_BSTR) -> Folder::Items ->
get_Count/Item(VARIANT 1-based) -> FolderItem::get_Name/get_Path with
correct BSTR/Variant lifecycle (SysFreeString on the BSTRs, VariantClear
on the VT_I4 index and the VT_BSTR folder arg — no double-free; every
interface Released on all paths, :139-153). FolderItem::Path IS the
AUMID for packaged entries (runner-verified read-only: Notepad ->
Microsoft.WindowsNotepad_8wekyb3d8bbwe!App). The measured justification
for the mechanism (SHGetKnownFolderItem(FOLDERID_AppsFolder) ->
E_NOINTERFACE on this host; WinRT PackageManager adds a dependency;
Shell.Application is in-box) is documented in the header and consistent
with the code. oleaut32 added to the link line (CMakeLists.txt) for the
Variant/BSTR APIs — the Windows-only target list was updated
(tests/CMakeLists.txt foreach adds packaged_app_source_test).
**DEDUP: correct.** Deduping by identity_key (=normalizeIdentity(display
name), PackagedAppSource.cpp:125 — the SAME derivation as
StartMenuSource.cpp:231) is the right choice: makeAppId hashes
identity_key+launch_target, so an AUMID key would give the two sources'
records for the same app DIFFERENT app_ids and defeat cross-source dedup;
identity_key collapses an app present in BOTH sources to ONE record with
dedupeCatalog's priority rule (packaged 20 > start_menu 10,
catalog.cpp:36-56, order-preserving, `available` OR-ed). Legitimate
apps are not dropped: distinct display names keep distinct identity_keys;
the composite test pins each-app-exactly-once + the .lnk-only app
surviving + the overlap resolving to the packaged record.
**RISK 1 (icon_ref empty): ACCEPTED as a documented MVP placeholder —
identical to StartMenuSource's current behavior; the proto comment
forbids an executable path, and an empty host-local ref is safe. Follow-up
#a.** **RISK 2 (hermetic activation test): ACCEPTED as honest test design
—** real UWP activation cannot complete on the session-0 runner (the
failure mode win32_launcher_test.cpp already documents for the real
Notepad alias); the in-suite test asserts read-only enumeration + gate
refusals + typed failure for a nonexistent AUMID (8 ms, never hangs,
never launches a real app). Real activation is a post-deploy E2E
confirmation — follow-up #b. **RISK 3 (93 of 131 AppsFolder items not
enumerated): ACCEPTED —** shell objects, desktop-app ProgIDs, Uninstall
entries and web links cannot launch via the activation path and the gate
would refuse them anyway; desktop apps WITH a Start Menu .lnk remain
covered by StartMenuSource (kept unchanged below the gate switch), so no
.lnk-covered app regresses. Revisit only if a real app is found missing
that has neither a .lnk nor an activatable AUMID — follow-up #c.
**REVISION FLOW: preserved.** The composite is just another CatalogSource
(AppController.cpp:687-698); CatalogStore::addOrUpdate bumps the revision
per record and CatalogService::snapshot reports it — the composite test
pins a forced rescan yielding a strictly larger revision; adding packaged
apps simply yields a new, larger catalog.

**Follow-ups recorded:** (a) icon_ref is an empty MVP placeholder —
source icons from AppsFolder items in a later task; (b) REAL packaged-app
activation (launch Notepad/Calculator via the client and see them open)
is a POST-DEPLOY E2E confirmation — the session-0 runner cannot complete
UWP activation and the in-suite test is hermetic; (c) the 93
non-activatable AppsFolder items are intentionally excluded — revisit only
if a real app is found missing that has neither a .lnk nor an activatable
AUMID.

## HI-BOX-CATALOG-PACKAGED-APPS (#9 packaged AppX apps invisible in the catalog + unlaunchable) — LOCAL / UNMERGED (2026-12-09) [SUPERSEDED by the integration record above]

**LOCAL / UNMERGED** — branch `agent/H-FOUND/HI-BOX-CATALOG-PACKAGED-APPS`
(TDD fix child, 2026-12-09; the INTEGRATION child reviews/merges). Owner
scope: core/ + win32/catalog/ + app/ (H-FOUND / H-CATALOG catalog path).

**Symptom (2026-12-09, user):** the macOS Client's application list was
missing apps that exist on the PC — the user's example is Notepad
(Calculator similarly affected).

**Root cause (traced):** Notepad/Calculator are PACKAGED (AppX) apps
whose Start Menu presence on Windows 11 is VIRTUAL (the shell
AppsFolder), not .lnk files. The catalog's only source,
win32/catalog/StartMenuSource.cpp, enumerates *.lnk exclusively
(walkDir/parseLnk, :141-238) — a recursive *.lnk search of BOTH Start
Menu roots finds ZERO matches for notepad/calc while Get-AppxPackage
confirms both installed, so packaged apps were STRUCTURALLY INVISIBLE
(could never appear). Separately, win32/catalog/Win32Launcher.cpp
refused EVERY non-.lnk target ("unauthorized"), so even if a packaged
app were listed it could never launch. The protocol already carried
APP_TYPE_PACKAGED=2 (protocol/remote_windows.proto:52-57) but nothing
populated it.

**Fix (host tree only; NO protocol/client change):**
(1) core/catalog_source_composite.hpp (NEW) — merges N CatalogSources
and dedupes by identity_key via core::dedupeCatalog (order-preserving;
packaged priority 20 beats start_menu 10, so an app in BOTH sources
appears ONCE, typed by its winning source).
(2) win32/catalog/PackagedAppSource.{hpp,cpp} (NEW) — packaged-app
source: Shell.Application COM over shell:AppsFolder (IShellDispatch::
NameSpace -> Folder::Items -> FolderItems::Item(VARIANT) ->
FolderItem::get_Name/get_Path; Path IS the AUMID). Emits one
CatalogRecord per well-formed-AUMID entry (source "packaged", priority
20 -> APP_TYPE_PACKAGED on the wire). Chosen after measuring the
alternatives on this host: SHGetKnownFolderItem(FOLDERID_AppsFolder)
returns E_NOINTERFACE here, and the WinRT PackageManager route needs
the windowsapp dependency; Shell.Application is in-box, needs no new
dependency, and its Path property is the AUMID. CLSID_ShellApplication
is absent from every SDK 10.0.26100 header — declared locally from the
registry value (same pattern as SLGP_LONGPATH). Read-only PC evidence
(2026-12-09): AppsFolder holds 131 items, 38 with well-formed AUMIDs —
incl. Notepad (Microsoft.WindowsNotepad_8wekyb3d8bbwe!App) +
Calculator (Microsoft.WindowsCalculator_8wekyb3d8bbwe!App); the other
93 (shell objects, desktop-app ProgIDs, Uninstall entries, web links)
are correctly excluded — they cannot launch via the activation path.
(3) core/launch_gate.hpp (NEW) — the PORTABLE gate decision (unit-
testable on any host): PACKAGED + well-formed AUMID ->
kAllowPackagedActivation; ".lnk" target -> kAllowShortcut (the .lnk
contract is unchanged); everything else -> kDeny (type<->target
consistency). The SAME predicate (isWellFormedAppUserModelId) filters
the packaged source AND gates the launch — one rule, two uses.
(4) win32/catalog/Win32Launcher.{hpp,cpp} — PACKAGED branch ->
IApplicationActivationManager::ActivateApplication(aumid, NULL,
AO_NONE, &pid). The AUMID comes ONLY from a host-built catalog record.
(5) app/AppController.cpp — wires the composite (StartMenuSource +
PackagedAppSource) into CatalogService. The revision-stamp flow is
unchanged (the composite is just another CatalogSource; adding packaged
apps yields a new, larger revision).

**Security (AGENTS rule 5 — no arbitrary remote command execution):**
the wire carries ONLY app_id (LaunchApp{app_id}); LaunchService::
handleLaunch (core/catalog_service.cpp:96-126) resolves app_id ->
catalog record -> LaunchRequest{target, type}, and the launcher is
NEVER called for an unknown app_id ("unknown_app_id"). The launcher
gate refuses a non-AUMID target under PACKAGED and an AUMID under
WIN32_SHORTCUT/USER_ADDED BEFORE any OS call, and ActivateApplication
receives NULL arguments + AO_NONE (no command/argument surface). No
code path lets the wire inject an arbitrary AUMID or command. Pinned by
tests: forged path/URI/malformed AUMID -> unauthorized; raw AUMID used
as app_id -> unknown_app_id with launcher.call_count == 0.

**Known limitations:** icon_ref stays "" (MVP placeholder, same as
StartMenuSource — a later task); AppsFolder entries whose Path is not
an AUMID are deliberately NOT enumerated here (desktop apps that DO
have a Start Menu .lnk stay covered by StartMenuSource). Real packaged
activation is not asserted on the session-0 runner (UWP activation
never completes there — documented in tests/win32_launcher_test.cpp),
so the Win32 test is hermetic: read-only enumeration + gate refusals +
one well-formed but NONEXISTENT AUMID that fails typed (launch_failed).

**Regression pin (RED->GREEN):** tests/launch_gate_test.cpp (7,
portable), tests/catalog_source_composite_test.cpp (3, portable),
tests/packaged_app_source_test.cpp (6, Windows runner only). RED
verified against the unfixed code (test-first commit, squashed into the
fix commit per the one-commit rule): Mac launch_gate_test 4/7 (3 FAILED
— "Expected equality ... kDeny ... vs kAllowPackagedActivation";
"isWellFormedAppUserModelId ... Actual: false"), catalog_source_
composite_test 1/3 (2 FAILED — "merged.size() Which is: 2 vs 4u",
"snap.entries.size() Which is: 1 vs 3u"); PC packaged_app_source_test
2/6 (4 FAILED — "shell AppsFolder enumeration returned no records",
"a well-formed catalog AUMID was refused by the allow-list gate").
GREEN: Mac launch_gate_test 7/7 + composite 3/3 (exit 0). Mac full
suite at this commit: **434/434 passed, exit 0** (baseline 424 + 10 new
portable; 24.64 s). Windows runner: this child runs build+ctest at the
branch HEAD once (the PC checkout is restored afterwards) — results are
recorded in the branch report; the INTEGRATION child re-verifies at the
exact head. Protocol contract byte-identical (no protocol/client paths
touched).

## HI-BOX-GEOMETRY-AND-TRAY-FIX (#6 client-area crop of the WGC frame + #10 tray status numbers) — MERGED (FF) @ ba1fbbb999d4bea36e6bc240ca8418db8025834b (2026-12-09)

**MERGED (FF) to main @ `ba1fbbb999d4bea36e6bc240ca8418db8025834b`**
(HI-BOX-GEOMETRY-AND-TRAY-FIX integration — INTEGRATION, 2026-12-09):
main fast-forwarded from `a77dd373ee49accf009372c858107c6925db1dbe`
(== origin/main pre-merge; merge-base == pre-merge main, zero conflicts,
linear FF) to `ba1fbbb999d4bea36e6bc240ca8418db8025834b` (== branch head
== origin/agent/H-WINDOWS/HI-BOX-GEOMETRY-AND-TRAY-FIX) — exact: 2 commits
(`0e67583b918c063ac2ee7f91681e7a27463f792c` fix(app) #10 tray status real
numbers, `ba1fbbb999d4bea36e6bc240ca8418db8025834b` fix(capture) #6
client-area crop of the WGC frame), HOST tree only, 7 files +737/−10:
app/resources/en-US.rc (+7/−1), core/capture_crop.hpp (NEW +142),
docs/STATUS.md (+91), tests/CMakeLists.txt (+25),
tests/capture_crop_test.cpp (NEW +164), tests/tray_status_format_test.cpp
(NEW +216), win32/capture/WgcCaptureSource.cpp (+102/−10) — zero
client-tree/protocol edits. The two LOCAL entries below are CONVERGED by
this record: their "LOCAL / UNMERGED" markers are SUPERSEDED; their
root-cause analyses stand.

**Independent re-verification (integrator, at the exact head `ba1fbbb`).**
Mac host ctest RE-RUN at the tip: **424/424 passed, exit 0** (25.31 s;
baseline 414 + 3 tray + 7 crop). All 10 new tests registered and passing
individually (ctest #392-#401: TrayStatusFormat x3, CaptureCrop x7). The
final main head after THIS docs-only record differs from the verified head
`ba1fbbb` only in docs/STATUS.md (no build inputs) — the 424/424 run
covers the final tree; a post-record re-run at the final head is recorded
in the integration report. Windows runner at this exact tip was run by the
fix child (build_ok; "100% tests passed out of 478", ctest_exit=0 —
baseline 468 + 10) — the integrator did NOT re-run the runner (no specific
doubt the Mac-side review could not resolve; the Win32 adapter
WgcCaptureSource.cpp + en-US.rc are compile-gated on the PC and the
fixer's build_ok at the tip is the compile evidence; the live host+client
session was left untouched, PC checkout untouched). Protocol contract
byte-identical: sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` in BOTH
trees; `git diff --name-only` confirms no protocol/client paths touched.
Secret scan of the diff: clean (zero matches). All cited SHAs
sweep-verified to resolve (`git rev-parse --verify <sha>^{commit}`); the
fixer's STATUS entries cite no full SHAs (no corruption risk).

**#6 crop-geometry review verdict: MERGE — the crop math and the
WgcCaptureSource wiring are correct and mutually consistent.**
Crop math (core/capture_crop.hpp, re-derived by the integrator):
`computeCapturePoolMax` covers the FULL-window capture extent
(query x dpi/96, worst-case de-virtualization, +8px margin, floor at the
client dim; dpi==0 -> 96) so WGC cannot clamp the surface — the pre-fix
defect (pool max = request/client geometry -> top-left clamp) is
structurally eliminated; `scaleAnchorToSurface` scales the client-origin
anchor by the MEASURED surface/window-rect ratio per frame (zero
denominator/surface passes through — no division by zero);
`computeClientCrop` delivers the CLIENT sub-rect at the announced client
size, clamped inside the surface across a resize race (negative anchors
clamp to 0, zero client dims yield a zero-size crop the handler skips), so
the delivered frame never exceeds the encoder's declared size
(win32/video/h264_encoder_mf.cpp DROPS oversized frames, pads smaller
ones). Wiring (win32/capture/WgcCaptureSource.cpp): the pool max is
recomputed in startOnThread from GetWindowRect + ClientToScreen +
GetDpiForWindow BEFORE pool creation (the startSurface assignment is only
a fallback floor); the frame handler scales the anchor per frame and
crops with correct row-pitch/column offsets
(`src + (crop.y+y)*RowPitch + crop.x*4`); the pre-fix size gate is
retained for degradation; GetDpiForWindow has repo precedent
(win32/windows/Win32WindowSource.cpp:87). Charmap pin verified:
window 466x438 / client 452x401 @ (7,31) -> pool 474x446, crop (7,31,
452,401), 7+452<=466 and 31+401<=438.

**DPI-UNAWARE scaled-display limitation: ACCEPTED as a bounded,
documented limitation — recorded as follow-up #2, NOT a merge blocker.**
The host ships no manifest and no SetProcessDpiAwareness* call, so on a
scaled display the Win32 rect queries are VIRTUALIZED while WGC surfaces
are PHYSICAL. The self-calibrating measured-ratio anchor handles this:
the delivered frame stays at the announced (declared) size anchored at
the true client origin — no clipping of the delivered extent, encoder-safe
by construction. At 100% DPI (the verified LIVE config) query space ==
surface space and the crop is EXACT. A full-extent PHYSICAL client crop on
a scaled display would need a scaler or a future DPI-awareness manifest
change; the current behavior degrades gracefully (correct origin,
declared-size frame), never crashes and never oversizes.

**RED-via-stub faithfulness: ACCEPTED — the RED is genuine.** The pre-fix
WgcCaptureSource delivery decision is Win32-inline and not
macOS-compilable, so the #6 RED was verified against a stub modeling the
pre-fix decision (pool max = request geometry; surface delivered as-is =
top-left clamp). The stub is faithful to the pre-fix semantics — the diff
shows the pre-fix pool was `SizeInt32 maxDim{req.width_px, req.height_px}`
and the frame was delivered unmodified — and the RED fails for the RIGHT
reasons: "pool_w >= 466, actual: 452" (pool below the capture extent) and
crop.x/crop.y offsets 0 vs 7/31 (top-left clamp). The portable extraction
(core/capture_crop.hpp) is the house-pattern testable surface (cf.
cadence_redraw.hpp, encoder_geometry.hpp); the Win32 adapter's compile
evidence is the runner build_ok at the tip.

**Pool-max estimate: ACCEPTED as bounded degradation — recorded as
follow-up #3.** The pool max is a worst-case estimate (de-virtualization +
8px margin); an over-shoot only bounds allocation (WGC allocates surfaces
at their natural size). Should the capture extent ever exceed the
estimate, WGC would clamp again — degrading to the current behavior, never
a crash: the retained size gate skips oversized surfaces and the crop
clamp keeps every delivery <= the encoder's declared size.

**#10 tray-status review verdict: MERGE.** The committed en-US.rc blob was
verified by the integrator directly: IDS_STATUS_FORMAT is
"Windows Host running on port %u (connections: %u, pairing sessions: %u)"
(the transient doubled-path patch failure the fixer reported was a
redundant late edit — the %u fix IS in the commit). TrayController.cpp:96
passes exactly three (UINT) args — arity confirmed by reading the call
site. tests/tray_status_format_test.cpp reads the REAL en-US.rc as plain
text and pins (a) no positional %N, (b) exactly three wsprintf conversions
all %u, (c) the rendered numbers ("...port 47987 (connections: 1, pairing
sessions: 2)"). Sibling check RE-RUN by the integrator: repo-wide
wsprintf/wprintf scan finds EXACTLY two call sites — TrayController.cpp:96
(fixed) and :112 (IDS_PAIRING_CODE_FORMAT, `%s`, correct); no other
positional `%N` string is consumed by a wsprintf-family formatter. Clean.

**Follow-ups recorded (explicit):**
1. LIVE PIXEL-LEVEL CONFIRMATION of the #6 crop (POST-DEPLOY E2E): the
   session-0 runner cannot grant WGC consent (win32_wgc_capture_test skips
   honestly) and the live host+client session was deliberately NOT
   disturbed during integration — the end-user visual check that the
   remote window is no longer cropped (charmap: grid bottom + Copy/Close
   visible, right edge intact) is a post-deploy step on the next host
   restart from the PC console.
2. DPI-UNAWARE scaled-display full-PHYSICAL client crop: the current fix
   delivers the correct client origin at the declared size on any DPI
   (exact at 100% DPI — the live config); a full-extent physical crop on a
   scaled display needs a DPI-awareness manifest change (process becomes
   DPI-aware -> queries physical -> ratio 1) or a scaler stage. Bounded
   limitation, recorded per the verdict above.
3. Pool-max estimate bounded degradation: if a future capture extent ever
   exceeds the worst-case estimate (query x dpi/96 + 8px), WGC clamps
   again (degrades to pre-fix behavior, never a crash; size gate + crop
   clamp keep delivery encoder-safe). Revisit the margin/de-virtualization
   estimate only if size_skip counters appear under real resizes.

## HI-BOX-GEOMETRY-AND-TRAY-FIX (#6 cropped remote window) — LOCAL / UNMERGED (2026-12-09) — SUPERSEDED by the MERGED record above

**LOCAL / UNMERGED** — branch `agent/H-WINDOWS/HI-BOX-GEOMETRY-AND-TRAY-FIX`
(TDD fix child, 2026-12-09; the INTEGRATION child reviews/merges). Owner
scope: win32/capture + core/ (H-WINDOWS/H-FOUND capture path).

**Symptom (2026-12-09, live restoration, charmap window):** the macOS
Client showed a CROPPED remote window — the bottom (grid bottom +
Copy/Close buttons) and the right ~14px cut off. **Root cause (traced):**
Windows.Graphics.Capture's `CreateForWindow` captures the FULL window
(466x438, title bar included) while the pipeline's geometry contract is
the CLIENT area (452x401: the registry record → the encoder declaration
(core/capture_session_manager.cpp `enc->start`) → the window_announce
geometry → the client-space input mapping (core/input_router.cpp
`mapPoint`)). The WGC adapter sized its frame pool with the request
(client) geometry (win32/capture/WgcCaptureSource.cpp — `SizeInt32
maxDim{max_w, max_h}` = request geometry), so WGC clamped every
delivered surface to 452x401 anchored at the window's TOP-LEFT: the
frame carried the title bar + the top of the client area, cropping the
client's bottom/right. `size_skip=0` across 117k+ frames — the clamped
surface never exceeds the pool max (a static geometry mismatch, not a
resize race). **Fix:** (1) the pool max now COVERS the capture extent
(the full window, worst-case DPI-de-virtualized + margin —
core/capture_crop.hpp `computeCapturePoolMax`) so WGC cannot clamp the
surface; (2) each delivered frame is cropped to the CLIENT sub-rect at
the client origin within the capture (`computeClientCrop`), the anchor
scaling by the MEASURED surface/window-rect ratio per frame
(`scaleAnchorToSurface` — self-calibrating across DPI awareness without
any awareness API: the host ships no manifest / `SetProcessDpiAwareness*`
call, so on a scaled display the Win32 rect queries are VIRTUALIZED
while WGC surfaces are PHYSICAL), clamped inside the surface across a
resize race — the delivered frame stays <= the encoder's declared size
(win32/video/h264_encoder_mf.cpp DROPS oversized frames and pads
smaller ones), so the frame contract (announced client geometry,
encoder declaration, client-space input) is preserved. Title-bar-
inclusive capture is preserved at the SOURCE; the delivery is the
client area (the protocol's contract — NO protocol change). **Known
limitation:** a DPI-UNAWARE process on a scaled display cannot deliver
a full-extent PHYSICAL client crop at the (virtualized) declared size
without a scaler — the delivered frame stays at the declared size,
anchored at the true client origin (no clipping of the delivered
extent). **Regression pin (RED→GREEN):** tests/capture_crop_test.cpp
(portable, house pattern cf. cadence_redraw_test / encoder_geometry_test)
pins the charmap geometry, a second window size, 150% DPI unaware +
aware, borderless no-op, resize-race clamp, degenerate guards. RED
verified against the pre-fix delivery model (top-left clamp, pool max =
request geometry): 4/7 fail ("pool_w >= 466, actual: 452"; "crop.x
Which is: 0 ... 7"); GREEN: 7/7, exit 0. Mac full suite at this commit:
**424/424 passed, exit 0** (baseline 414 + 3 tray + 7 crop; 24.82 s).
Windows runner: this child runs build+ctest at the branch HEAD once (one
runner cycle covers both commits of this branch; the PC checkout is
restored afterwards) — results are recorded in the branch report; the
INTEGRATION child re-verifies at the exact head.

## HI-BOX-GEOMETRY-AND-TRAY-FIX (#10 tray status placeholders) — LOCAL / UNMERGED (2026-12-09) — SUPERSEDED by the MERGED record above

**LOCAL / UNMERGED** — branch `agent/H-WINDOWS/HI-BOX-GEOMETRY-AND-TRAY-FIX`
(TDD fix child, 2026-12-09; the INTEGRATION child reviews/merges). Owner
scope: app/resources (H-FOUND).

**Symptom (2026-12-09, live):** the tray status MessageBox rendered the
values EMPTY — "Windows Host running on port  (connections: , pairing
sessions: )". **Root cause:** `app/resources/en-US.rc` IDS_STATUS_FORMAT
used POSITIONAL `%1/%2/%3` (a .NET / Qt / StringCchPrintfExS convention)
while `TrayController::showStatus` (app/TrayController.cpp:96-97) formats
with `wsprintfW(text, format, (UINT)port, (UINT)connections,
(UINT)pairing_sessions)`. wsprintfW understands ONLY the documented
`%[flags][width][.precision][length]conversion` grammar (`%u/%d/%s/...`)
— it has NO positional specifiers. `"%1 ("` parses as width-1 + an
invalid conversion character → the values render empty (undefined
behavior). The underlying data (port, connection count, pairing-session
count) was correct and live. **Fix (minimal, lowest-risk — the resource
string):** the placeholders become `%u` ×3 (the call site already passes
three `(UINT)` args; no code change). **Sibling check:** en-US.rc is the
only string table; the only `wsprintfW` call sites are TrayController.cpp:96
(this format) and :112 (IDS_PAIRING_CODE_FORMAT — `%s`, correct); no
other positional-format strings are consumed by a non-.NET formatter.
**Regression pin (RED→GREEN):** tests/tray_status_format_test.cpp
(portable, reads the REAL en-US.rc — house pattern cf.
protocol_json_test) pins (a) no positional %N specifiers, (b) exactly
three wsprintf conversions, all `%u`, (c) a wsprintf-grammar formatter
renders the three UINT args into the real numbers. RED verified pre-fix
(3/3 fail: "malformed '%' sequence at offset 29"; output truncated at
"Windows Host running on port " — the exact live symptom); GREEN
post-fix (3/3, exit 0). Mac full suite at this commit: **417/417 passed,
exit 0** (baseline 414 + 3 new; 24.45 s). Windows runner: this child runs
build+ctest at the branch HEAD once (one runner cycle covers both commits
of this branch; the PC checkout is restored afterwards) — results are
recorded in the branch report; the INTEGRATION child re-verifies at the
exact head.

## HI-BOX-WEDGE-ENCODER-FIX (encoder-stall watchdog + bounded capture teardown) — MERGED (FF) @ 028b3f9d44683def8ead6fe08cd2e2d891b4cad0 (2026-12-09)

**MERGED (FF) to main @ `028b3f9d44683def8ead6fe08cd2e2d891b4cad0`**
(HI-BOX-WEDGE-ENCODER-FIX integration — INTEGRATION, 2026-12-09):
main fast-forwarded from `3bbe0aefcfe8ede0a796659933a8897e8355d301`
(== origin/main pre-merge; merge-base == pre-merge main, zero conflicts,
linear FF) to `028b3f9d44683def8ead6fe08cd2e2d891b4cad0` (== branch head
== origin/agent/H-FOUND/HI-BOX-WEDGE-AND-ENCODER-FIX) — exact: 2 commits
(`99581aa79c15db3d25330227bcc71a35920e3236` fix(capture) encoder-stall
watchdog + bounded teardown, `028b3f9d44683def8ead6fe08cd2e2d891b4cad0`
docs(host) the LOCAL entry below), HOST tree only, 5 files +930/−17:
core/capture_encoder.hpp (+12), core/capture_session_manager.cpp (+369),
core/capture_session_manager.hpp (+69/−17), docs/STATUS.md,
tests/capture_pipeline_test.cpp (+483) — zero client-tree/protocol/
Win32-layer edits. The LOCAL entry below is CONVERGED by this record: its
"LOCAL / UNMERGED" marker is SUPERSEDED; its root-cause analysis stands.

**Independent re-verification (integrator, at the exact head `028b3f9`).**
Mac host ctest RE-RUN at the tip: **414/414 passed, exit 0** (24.36 s;
baseline 410 + 4 new). Windows runner at this exact tip was run by the fix
child (build_ok; ctest_exit=0 / tests_ok; 468 tests, 0 failures; all 4 new
tests [OK]) — the integrator did NOT re-run the runner (no specific doubt
the Mac-side review could not resolve; the live host+client session was
left untouched, PC checkout untouched). Protocol contract byte-identical:
sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
in BOTH trees; `git diff --name-only` confirms no protocol/client paths
touched. Secret scan of the diff: clean. All cited SHAs sweep-verified to
resolve (`git rev-parse --verify <sha>^{commit}`). Ownership adjudication
(file-level history convention): `core/capture_session_manager.*` file
history is the media-pipeline fix lineage (V6 delivery, bounded idle pump,
FLAKE-CAP) inside the H-FOUND-assigned `core/` — file-level ownership
wins per the directory-table convention; recorded here, AGENTS.md NOT
edited (out of integration scope).

**Wedge-residual verdict: MERGE — #1 is adequately eliminated for the
evidenced P0 vector; the unbounded WGC-internal joins are a DISTINCT,
unevidenced residual class, recorded as follow-up #1 below.**

Scanner call-path trace (code evidence): the window scanner/hook thread
reaches capture teardown via Win32WindowSource → ProductionWindowSink::
onWindowEvent/onScan (app/AppController.cpp:353-358) →
handleNotifications → processNotification → capture_mgr->
onRegistryNotification (AppController.cpp:374) → unshareWindow
(core/capture_session_manager.cpp:848) or startSession/recreate. The
fixer's claim VERIFIED: every adapter stop/start call runs OUTSIDE
`impl_->mu` — unshareWindow `source.stopSurface` (:368, manager-lock scope
ends :364), startSession `source.stopSurface` (:531) /
`source.startSurface` (:775), pause-stop (:972), resume-start (:1019).
The WGC frame handler takes `frame_mu` (win32/capture/
WgcCaptureSource.cpp:473) and holds it across the D3D11 copy +
`consumer->onCapturedFrame` (:583); `onCapturedFrame` takes the manager
`impl_->mu` (capture_session_manager.cpp:1085-1098); surface-worker
teardown waits on `frame_mu` (WgcCaptureSource.cpp:739). The AB-BA
inversion variant is therefore STRUCTURALLY PREVENTED: the scanner thread
never holds `impl_->mu` while blocked in an adapter join, so the frame
handler can always acquire `impl_->mu`, finish, and release `frame_mu`.
RESIDUAL (fixer-flagged, integrator-confirmed): the WGC-internal joins
remain UNBOUNDED — `stopSurface` `victim->worker.join()`
(WgcCaptureSource.cpp:892), `startSurface` retired/timeout/failure joins
(:847, :858, :870). A WGC frame handler stuck for a NON-lock reason (e.g.
blocked in a D3D11/WinRT driver call while holding `frame_mu`) would still
block the scanner thread through those joins. Assessment: this is a
DISTINCT class from the evidenced Dec-8/09 wedge (the manager worker
stuck inside a hard-stalled MFT call — measured live, recurred twice),
which IS eliminated at the root (bounded join + detach + bounded-leak +
`worker_join_timeout_leaked` event; capture_session_manager.cpp:226-250,
worker_exited handshake :747-751; pinned by
StuckWorkerTeardownIsBoundedAndLeaks). No incident history exists for a
WGC frame handler hanging on a driver call (the documented GPU-degradation
class on this PC manifests as RETURNED HRESULT failures — 0x887A0005 /
0x887A0020 — which the handler catches at WgcCaptureSource.cpp:584-600;
TDR bounds true GPU hangs to seconds), and the #3 SourceClosed debounce
reduces the churn that drives repeated stop/start calls. Hence MERGE with
the WGC-join bounding recorded as an explicit follow-up.

**Heartbeat-omission assessment: ACCEPTED.** The bounded join removes the
evidenced dead-scanner mode at the root, and observability is now
event-driven: a wedge emits `worker_join_timeout_leaked` through the
established error channel (ResumeFailureSink → WARN capture.encoded_error
in host.log, AppController.cpp:775-782) BEFORE downstream corruption. The
periodic scanner-alive heartbeat is defense-in-depth observability, not a
fix; recorded as optional follow-up #2.

**Review findings (non-blocking, recorded for follow-up):**
1. `onEncoderRecovered` (core/capture_encoder.hpp:130, default no-op;
   fired at capture_session_manager.cpp:1310) is NOT overridden by the
   production app-layer sink chain — ResumeFailureSink (AppController.cpp:
   752) forwards only the hooks it overrides, so the recovery event
   currently reaches the default no-op and is NOT logged in production
   (the test EncodedSink DOES override it, so the tests cover it). The
   stall/exhausted/leaked events DO ride `onEncoderError`, which IS
   logged. Additive + harmless by design; the app-layer log line named in
   the header comment ("the app layer logs the INFO event
   capture.encoder_recovered") is not yet wired — follow-up #3.
2. Sustained-delivery regression (`RWH_SUSTAINED_DELIVERY=1`) at the
   merged head was NOT run by the integrator (live session; PC untouched)
   — carried as follow-up #4. The watchdog adds only a few atomic loads +
   an early-out per worker iteration in a healthy stream (checkEncoderStall
   early-outs on `fed == 0 || fed <= delivered`), expected zero throughput
   impact.

**Follow-ups recorded (explicit):**
1. Bound the WGC-internal joins — `WgcCaptureSource.cpp` stopSurface
   (:892) + startSurface retired/timeout/failure joins (:847, :858, :870)
   — with leak-on-timeout (the manager's bounded-leak model), OR move the
   whole capture teardown (stopSurface/startSurface/joinAndRelease) to a
   dedicated teardown worker thread so the scanner thread never blocks on
   ANY join. (Residual wedge vector; highest-risk Win32 layer — COM/D3D12
   crash history — warrants its own focused task + runner verification.)
2. Optional periodic scanner-alive heartbeat (defense-in-depth
   observability for any residual freeze mode).
3. Wire `onEncoderRecovered` in the app-layer sink chain (ResumeFailureSink
   override → INFO capture.encoder_recovered) so the recovery event reaches
   host.log (currently default no-op in production; test sink covers it).
4. Windows runner sustained-delivery regression (`RWH_SUSTAINED_DELIVERY=1`)
   at the merged head.

## HI-BOX-WEDGE-ENCODER-FIX (encoder-stall watchdog + bounded capture teardown) — LOCAL / UNMERGED @ 99581aa (2026-12-09) — SUPERSEDED by the MERGED record above

**LOCAL / UNMERGED** — branch `agent/H-FOUND/HI-BOX-WEDGE-AND-ENCODER-FIX`, base `3bbe0ae` (== origin/main at branch time), head `99581aa`. A separate INTEGRATION child reviews + FF-merges + supersedes this LOCAL marker with the MERGED record. Two intertwined host-side capture-lifecycle defects (the Dec-8/09 live wedge recurrences), both fixed in the PORTABLE capture-session manager — no Win32-layer change, no protocol change, no client-tree change.

**#3 — encoder-stall robustness.** The in-box software H264 MFT hard-stalls mid-stream (input accepted, zero output, no MEError); detection existed ONLY at stop() time (`encoder_wedged_leaked`), so a stalled stream stayed frozen until an EXTERNAL client keyframe request, and every recycle leaked a COM set (bounded-leak model) and fed the #1 churn. Fix: a mid-stream OUTPUT WATCHDOG in the session worker (frames fed but zero encoded output for `encoder_stall_watchdog_ms`, default 10 s == the stop() threshold → PROACTIVE recycle via requestKeyframe — the paced wrapper's full recycle), a recycle BOUND (`encoder_recycle_max` = 3 recycles within `encoder_recycle_window_ms` = 60 s → `encoder_recycle_exhausted` + session end instead of leaking forever), a SourceClosed restart DEBOUNCE (`recreate_coalesce_ms` — a resize churn burst no longer restarts surface+encoder on every error), and `encoder_stalled` / `encoder_recycle_exhausted` / `encoder_recovered` events on the established sink channel (no new protocol payload).

**#1 — scanner-thread wedge.** `unshareWindow`/recreate ran an UNBOUNDED `worker.join()` on the CALLING thread — in production the window scanner/hook thread. A worker stuck inside a hard-stalled MFT call froze the caller forever (Dec-8: no further window events, registry stale, media silent while the process kept serving). Fix: the join is TIME-BOUNDED (`worker_join_timeout_ms`, default 5 s) — on timeout the stuck worker is DETACHED and the session LEAKED (bounded-leak model, the same class as the wedged MFT; destroying it under a live encoder call is the 0xc0000005 / heap-corruption class), plus a `worker_join_timeout_leaked` event marks the wedge. The teardown caller is released within the bound instead of blocking forever.

**RED->GREEN** (simulated stuck/stalled components, `tests/capture_pipeline_test.cpp`): `EncoderStallWatchdogRecyclesProactively`, `EncoderStallRecycleBoundEndsStream`, `SourceClosedRestartCoalescesBurst` (#3) and `StuckWorkerTeardownIsBoundedAndLeaks` (#1). RED verified against the unfixed base `3bbe0ae` with equivalent stable-API-only probes: `Expected: (recycles()) > (base), actual: 1 vs 1` (no mid-stream watchdog) and a bounded 5000 ms wait TIMING OUT on the unbounded join (clean fail, no suite hang). GREEN: Mac host ctest **414/414** (baseline 410 + 4 new).

**Owner scope:** H-FOUND (`core/capture_session_manager.{hpp,cpp}`) + H-MEDIA (`core/capture_encoder.hpp` — additive `IEncodedFrameConsumer::onEncoderRecovered` default-no-op hook). The Win32 layers (WGC / MFT encoder / window scanner) are NOT modified — the bounded join + the worker-thread watchdog fix the wedge class at the manager level regardless of which thread drives teardown.

**Pending (INTEGRATION child):** Windows runner verification at the exact head (`build` + `unit-tests`; sustained-delivery regression via `RWH_SUSTAINED_DELIVERY=1` — the watchdog adds only a few atomic loads + an early-out per worker iteration in a healthy stream, expected zero throughput impact), then the FF-merge + this entry's supersession.

## V6 NO-VIDEO FIX (host-side delivery starvation) — MERGED (FF) @ b82d7fcedfb64cb70669031dd655f28f0b272e27 (2026-12-08)

**MERGED (FF) to main @ `b82d7fcedfb64cb70669031dd655f28f0b272e27`**
(HI-BOX-NO-VIDEO-FIX-V6 integration — INTEGRATION, 2026-12-08):
main fast-forwarded from `ce0a7fbc570954b1440cf42d6e26701ddf26a384`
(== origin/main pre-merge; merge-base == pre-merge main, zero
conflicts) to `b82d7fcedfb64cb70669031dd655f28f0b272e27` (== branch
head == origin/agent/H-NET/HI-BOX-NO-VIDEO-FIX-V6) — exact: 5
commits (`519603f` test(media) V6 starvation pins (RED), `b459866`
fix(media) event-driven push loop (Fix 1), `5003454` feat(media)
media_stats observability (Fix 3), `ca0bcad` fix(media) immediate
keyframe on gap-drop (Fix 2), `b82d7fc` docs(host) the STATUS entry
below), host-tree only, 10 files +760/−15: app/AppController.cpp
(WIN32-ONLY wiring), app/LatestFrameStore.{hpp,cpp},
core/capture_session_manager.{hpp,cpp}, docs/STATUS.md,
network/media_server.{hpp,cpp}, tests/capture_pipeline_test.cpp,
tests/media_server_test.cpp — zero client-tree/protocol/AGENTS.md/
USER-ACTIONS.md edits. The entry below is CONVERGED by this record:
its former "LOCAL / UNMERGED" markers are SUPERSEDED; its
root-cause analysis stands. INTEGRATION re-verified, not trusted
from the branch's claims:

**Independent review (all against the exact head `b82d7fc`).** Diff
scope == exactly the 10 files above (diff --stat verified); full
line-by-line read of the code diff. Fix 1 (event-driven push loop):
`IMediaFrameProvider` gains `frameGeneration()` + `waitForFrame()`
as DEFAULTED virtuals whose default IS the pre-V6 bounded sleep —
grep-verified only `LatestFrameStore` overrides them, so all other
implementors keep pre-V6 behavior. `LatestFrameStore::onEncodedFrame`
bumps `frame_generation_` under `mu_` (the waiter's predicate runs
under `mu_` — no lost wakeup) and notifies `frame_cv_` OUTSIDE the
lock; `pushLoop` captures the generation BEFORE reading `latest()`
(a frame stored during a blocking `sendAll` changes it → immediate
wake) and ends each iteration in `waitForFrame(gen, kPushTickMs)`;
`stop()` does NOT notify the cv, so worker-join latency stays
<= kPushTickMs (bounded wait is the safety net). Fix 2
(keyframe-on-gap): the gap branch fires `keyframe_hook_` only when
`!st.keyframe_requested` and `sendPacket` clears the flag on every
sent keyframe — same `ConnStream` reference on both paths (verified)
→ edge-triggered per gap episode, a persistent gap cannot flood the
encoder. `CaptureSessionManager::requestKeyframe` holds `impl_->mu`
for the WHOLE call including `notifyWorker` (lock order
impl_->mu → worker_mu — matches the documented FLAKE-CAP order; the
worker releases `worker_mu` before taking `impl_->mu`, no inversion),
sets `keyframe_pending` (in the worker's cv predicate — no lost
wakeup) and returns false for unknown/non-Running sessions; the
encoder call stays deferred to the session worker (H3 thread
affinity — pinned by RequestKeyframeIsDeferredToWorkerAndCounted).
AppController wiring is Win32-only: `capture_mgr` (line 875) is
declared BEFORE `media_server` (line 1079) and ~MediaServer joins the
push threads before destruction → the captured reference cannot
dangle. Fix 3 (media_stats): counters/rates ONLY (`frames_stored`,
`packets_sent`+delta, `obsolete_drops`+delta, `keyframes_sent`,
`delivered_fps`, `streams`) through the existing EventSink,
time-gated at kStatsIntervalMs=2000, non-blocking (fixed 384-byte
snprintf); the test pins secret-freeness (session key never appears).
V5 pins NOT regressed: the test diff is purely additive and
SeqResetBurstStarvesStreamMechanism +
ContinuousFeedMonotonicSeqDeliversEveryFrame pass. Secrets scan over
the full diff: 0 credential hits (the only matches are prose ABOUT
secret-freeness). Protocol: canonical sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
UNCHANGED (byte-verified at head AND pre-merge main); client pinned
snapshot `shasum -a 256 -c SHA256SUMS` = 30/30 OK. SHA-citation
sweep: every hex token in the V6 entry (7 tokens) resolves via
`git rev-parse --verify <sha>^{commit}`. `ca0bcad..b82d7fc` is
docs/STATUS.md ONLY (+111, diff-verified) — the PC code gates at
`ca0bcad` carry to the head; still re-verified at the exact head
below. **Ownership adjudication:** network/* = H-NET (AGENTS.md
table — the branch's owner, OK). core/capture_session_manager.*
gains the NEW public `requestKeyframe`: the AGENTS.md directory
table assigns core/ to H-FOUND/H-NET, but the file-level history
(`git log --follow`: 078ea4c capture-session pipeline, 2d27b1b
FLAKE-CAP, a0fac68 bounded idle pump, aa54041/a7c464d encoder
crash/diagnostics) is the media-pipeline/encoder lineage the fixer
flagged as H-MEDIA — per house convention file-level ownership wins
over the coarse table; the API is a minimal, necessary delivery-layer
seam reusing the EXISTING keyframe_requests mechanism, fully
test-pinned → ACCEPTED (history nuance recorded here).
app/LatestFrameStore.* + app/AppController.cpp are H-* module-owner
territory; the edits are minimal+necessary (store notify-on-store;
Win32-only hook wiring, MSVC-compile-gated on the PC build) and
nothing opportunistic was edited (V5 precedent: cross-path fixes on
one branch were integrated) → ACCEPTED. AGENTS.md NOT edited.

**Re-verify at the exact head (INTEGRATION's own runs, 2026-12-08).**
Mac: host ctest `100% tests passed out of 410` (21.62 s; V5 baseline
406 + the 4 new tests, all 4 individually re-run green); client
`swift run RemoteWindowsAppTests` = `TOTAL: 2515 checks across 26
suites, 0 failure(s)` (the `swift test` "no tests found" exit under
CLT is EXPECTED — executableTarget runner convention). Win32 app
targets: NOT RUN on macOS by design (AGENTS.md). DESKTOP-PC:
checkout fetched + detached @ `b82d7fc` (porcelain verified), runner
`build` at the exact head → `RWH status=build_ok`
(AppController.cpp recompiled — the Win32-only Fix-2 wiring is its
MSVC compile gate), the 4 new tests green via ctest at the head
(jitter 3.30 s / media_stats 2.08 s / gap-resync 0.43 s /
requestKeyframe-deferral 0.04 s), then the sustained-delivery gate
RE-RUN INTERACTIVELY by the integrator (one-shot schtasks
LogonType-Interactive via v6_sus_run.bat, SHA256-verified
local==remote `e9d1d899…6673`; task deleted + absence-verified; PC
checkout restored to clean detached `ce0a7fb`):
`RWH-SUS-DELIVERY duration=130389ms fed=2701 accepted=2701
encoded=2684 packets=2684 drops=0 keyframes=45 consumer_fps=30.0
sessions=1 encoder=H264 Encoder MFT first_kf=1 first_h264=1
seq_monotonic=1 ws_start_mb=7 ws_end_mb=94 verdict=PASS` —
INDEPENDENT GREEN reproducing the branch's GREEN at `ca0bcad`
(2684/2684/0/30.0 — identical numbers) and BETTER than the V5
baseline under the polling loop (2644 packets / 40 drops / 29.5
fps): PERFECT delivery, ONE MFT session, monotonic wire seq, the
software encoder adopted. The full 464/464 suite was NOT re-run
(optional per the integration order: the docs-only
`ca0bcad..b82d7fc` delta is diff-verified and the DECISIVE tests
were re-run at the exact head; the fixer's full-suite run at
`ca0bcad` stands as the 464/464 evidence). `media_stats` LIVE-log
confirmation: NOT RUN (requires a live client connection —
post-deploy E2E; the unit test proves the event + counters on both
platforms). Production host untouched throughout (rwh-host.exe
PID 3952 + charmap.exe PID 7892 alive, session 1; no deploy, no
E2E, no reboot, no ConsentStore writes).

The branch stays pushed; main pushed after the merge-record commit.

**Branch `agent/H-NET/HI-BOX-NO-VIDEO-FIX-V6`** (from main `ce0a7fb`
— **MERGED (FF) @ `b82d7fc…` (2026-12-08)**, the original "LOCAL /
UNMERGED" markers SUPERSEDED by the integration record above; NOT
deployed — the production host (PID 3952) still runs the PRE-V6
image from `C:\rwh\release\ce0a7fbc…\rwh-host.exe` (ExecutablePath
verified), so V6 is merged but NOT yet on the wire; PC checkout
restored clean @ `ce0a7fb`, production host PID 3952 + charmap PID
7892 untouched). Residual no-video blocker
AFTER V5: the host pacer emits ~46 AU/s into LatestFrameStore, but the
wire carried only ~0.5 keyframes/s (~33 KB IDR bursts every ~2 s; the
client decoded 0.5 fps — a blank window) — essentially every P-frame was
dropped HOST-SIDE. The client receive→framing→feed→VT-decode path is
clean (it faithfully decodes everything it receives): NOT a client bug,
NOT environmental.

**Mechanism (CONFIRMED — code reading + in-process RED jitter test).** Two
compounding host-side delivery defects:
1. POLLING MISS (primary): the push loop slept a FIXED 20 ms
   (`kPushTickMs`) BEFORE any work each tick, then polled `latest()` once
   and sent at most one frame per stream with a BLOCKING `sendAll`. No
   `timeBeginPeriod` exists anywhere in the repo, so under Windows'
   default timer resolution that sleep stretches; frames overwritten in
   the drop-obsolete latest-slot between blind polls create `frame_seq`
   gaps.
2. GAP-DROP CASCADE: on any `frame_seq` gap the gap branch dropped every
   non-keyframe (`obsolete_drops_++`) until the next SCHEDULED GOP
   keyframe (~2 s) — one missed poll starved the stream for ~2 s
   (keyframe-only delivery). Matches the pre-existing production
   signature `packets_sent=1 / obsolete_drops=1621 / client 0 fps`. V5's
   monotonic `frame_seq` + continuous feed removed the seq-RESET
   starvation but not these two; the V5 in-process sustained test stayed
   GREEN because its `sendAll` is fast (no real-network jitter) — the new
   jitter test reproduces the wire condition in-process.

**RED→GREEN (jitter test
`MediaServerTest.FastProducerFeedDeliversEveryFrameNoStarvation` — real
LatestFrameStore, 120 frames fed while the client does not read; the
producer outruns the push loop, simulating the jitter condition):**
- PRE-FIX (`519603f` tests-only RED): `packets_sent=2` of 120 fed,
  `obsolete_drops=33` — the production signature family, in-process.
- POST-FIX (`b459866`): `packets_sent=120`, `obsolete_drops=0`, wire
  `frame_seq` strictly increasing, first packet a keyframe.

**The fix (3 parts):**
1. EVENT-DRIVEN PUSH LOOP (`b459866`; network/media_server.{hpp,cpp} +
   app/LatestFrameStore.{hpp,cpp}): `IMediaFrameProvider` gained two
   DEFAULTED virtuals (`frameGeneration()`, `waitForFrame(since,
   timeout)`; the default IS the pre-V6 sleep — all 7 implementors keep
   compiling with unchanged behavior). LatestFrameStore bumps a generation
   + notifies a condition_variable on every store (notify OUTSIDE `mu_`;
   no lost wakeup); the push loop captures the generation BEFORE reading
   `latest()` and waits on it instead of sleeping blind — a frame stored
   during a blocking `sendAll` wakes the loop immediately. The wait stays
   BOUNDED by `kPushTickMs` and `stop()` does not notify the cv: join
   latency and the zero-stream re-sync path are unchanged.
2. IMMEDIATE KEYFRAME ON GAP (`ca0bcad`; network/media_server.{hpp,cpp} +
   core/capture_session_manager.{hpp,cpp} + app/AppController.cpp
   WIN32-ONLY wiring): the gap branch fires a `KeyframeRequestHook`
   (edge-triggered per gap episode via `ConnStream::keyframe_requested`,
   cleared when a keyframe is sent — a persistent gap cannot flood the
   encoder) wired to the NEW public thread-safe
   `CaptureSessionManager::requestKeyframe(window_id)`, which reuses the
   EXISTING keyframe_requests mechanism: `Session::keyframe_pending` +
   `notifyWorker` under `impl_->mu` (fixed lock order impl_->mu →
   worker_mu) — the encoder call stays deferred to the session worker
   (HI-BOX-ENCODE-CRASH-FIX H3) and is counted in
   `metrics.keyframe_requests`. False for unknown/non-Running windows.
   The starvation window collapses from ~2 s to ~1 frame.
3. DELIVERY OBSERVABILITY (`5003454`; network/media_server.{hpp,cpp}):
   periodic `media_stats` through the existing EventSink (production logs
   `media.media_stats`): `frames_stored`, `packets_sent(+delta)`,
   `obsolete_drops(+delta)`, `keyframes_sent`, `delivered_fps`,
   `streams` — counters/rates ONLY, never frame content/pixels/secrets.
   Cadence 2 s (the host Logger is append-only, no rotation). The
   starvation tell is now readable live: keyframes_sent tracking the ~2 s
   GOP while packets_sent stalls.

**Tests (TDD; RED commits carry measured pre-fix evidence):** `519603f`
(RED jitter + media_stats pins), `ca0bcad` adds
`GapDropRequestsKeyframeAndResyncsImmediately` (RED: compile failure — no
hook; GREEN: request on gap + correct window_id + edge-trigger no-spam
over ~15 ticks + wire resync ≤2 s) and
`CapturePipeline.RequestKeyframeIsDeferredToWorkerAndCounted` (RED: no
member; GREEN incl. H3 thread-affinity — the deferred request lands on
the encode thread, metrics counted, false for unknown + Paused).
Operational note for future test authors: test-local hook state is
heap-allocated because a test-body STACK std::mutex could not be locked
from the push-loop worker on this toolchain (EINVAL) while heap/static
storage works — production locks only long-lived heap mutexes and is
unaffected.

**Gates:** Mac ctest 410/410 (406 V5 + 4 new), client 2515 checks / 0
failures (26 suites). PC @ exact branch head
`ca0bcad06a7c3cee56382836dfafacdbeaa0a2d2`: runner `build_ok`
(AppController.cpp recompiled for rwh-host — the Win32-only wiring's
compile gate), full suite 464/464 (`tests_ok`, 409.85 s), all 4 new tests
green, encoder regression H264EncoderMf 6/6, sustained delivery
(env-gated run) PASS with `encoded=2684 packets=2684 drops=0
consumer_fps=30.0 sessions=1 encoder=H264 Encoder MFT seq_monotonic=1
verdict=PASS` — PERFECT delivery (V5 baseline under the polling loop:
2644 packets / 40 drops / 29.5 fps). WGC consent-gated tests skip in
session 0 (expected). `media_stats` live-log confirmation deferred to
post-deploy E2E (requires a live client connection; the unit test proves
the event + counters on Mac AND PC).

**Protocol: untouched** — host-internal delivery fix; `media_stats` is a
log event, the keyframe request reuses the internal mechanism (canonical
protocol sha256 unchanged). **Ownership notes:** app/LatestFrameStore.*
(H-* module-owner territory) carries the minimal notify-on-store
addition; core/capture_session_manager.* gains the public
requestKeyframe entry (file-level history: H-MEDIA media-pipeline file);
app/AppController.cpp wiring is Win32-only (not Mac-compiled; the PC
build is its compile gate).

## V5 NO-VIDEO FIX — MERGED (FF) @ 19db93de4cb412ea77f03c1da96c46cdd84d10b5 (2026-12-08)

**MERGED (FF) to main @ `19db93de4cb412ea77f03c1da96c46cdd84d10b5`**
(HI-BOX-NO-VIDEO-FIX-V5 integration — INTEGRATION, 2026-12-08):
main fast-forwarded from `bd3846bd6135981cce2115faf00c707cbeaab443`
(== origin/main pre-merge; merge-base == pre-merge main, zero
conflicts) to `19db93de4cb412ea77f03c1da96c46cdd84d10b5` (== branch
head == origin/agent/H-FOUND/HI-BOX-NO-VIDEO-FIX-V5) — exact: 6
commits (`b42aebf` test(video) software-first candidate pins (RED),
`4d22c85` test(video) sustained delivery gate, `f3e8a19` fix(video)
the V5 fix, `a9f3c98` test(media) delivery pins, `d38fd99` fix(video)
MSVC arg-order fixup, `19db93d` docs(host) the STATUS entry below),
host-tree only, 10 files +1116/−30: app/PacedMfH264Encoder.hpp,
core/encoder_candidates.hpp, docs/STATUS.md, network/media_server.cpp
(comments only), tests/CMakeLists.txt, tests/capture_pipeline_test.cpp,
tests/media_server_test.cpp, tests/win32_sustained_delivery_test.cpp
(NEW, Win32-only), win32/video/h264_encoder_mf.cpp/.hpp — zero
client-tree/protocol/AGENTS.md/USER-ACTIONS.md edits. The entry below
is CONVERGED by this record: its former "LOCAL / UNMERGED" markers
are SUPERSEDED; its root-cause analysis stands. INTEGRATION
re-verified, not trusted from the branch's claims:

**Independent review (all against the exact head `19db93d`).** Diff
scope == exactly the 10 files above (diff --stat verified); full
line-by-line read of the 1372-line diff. Fix 1 (software-first):
`core/encoder_candidates.hpp` adds `isSoftwareEncoderCandidate`
(substr "H264 Encoder MFT" — matches the in-box mfh264enc MFT; the
QSV name carries the dot "H.264 Encoder MFT" and does NOT match),
preference tiers software → AVC → QSV → rest, and the distinct label
`h264_software`; header-only portable rule that production reads at
the h264_encoder_mf.cpp candidate sort, pinned by
tests/capture_pipeline_test.cpp (macOS-runnable). Fix 2 (continuous
feed): `app/PacedMfH264Encoder.hpp` — when the adopted backend is
the sync MFT (`enc->syncBackend()`, set in ensureInner), encodeFrame
feeds ONE MFT instance for the stream's lifetime and pumps only READY
outputs via the new `pumpReadyOutputs()` (bounded 8 single-attempt
`pull_ready_output_once` polls — structurally identical to the proven
`pull_one_output_sync` body minus the poll cadence; the d38fd99
MFCreateMemoryBuffer arg order is correct); the no-pull-while-feeding
invariant holds (MfH264Encoder::encodeFrame UNCHANGED — feed-first,
pump only between feeds / on NOTACCEPTING) and the sole-encoder-
thread invariant holds (the pump runs on the worker thread right
after the feed, never concurrent with ProcessInput); the async/
hardware 8-frame envelope path is byte-unchanged (the continuous
branch returns before it). Fix 3 (monotonic frame_seq): the
MfH264Encoder ctor gains `initial_frame_seq` (default 0 — existing
callers unchanged); `out_frame_seq_` is seeded from it and is the
ONLY seq source (`ef.frame_seq = out_frame_seq_++`,
h264_encoder_mf.cpp:1866; no reset anywhere — grep-verified); the
wrapper tracks the `next_frame_seq_` high-water in
InnerSink::onEncodedFrame (atomic — written on the worker thread,
read by ensureInner: same-thread recycle/requestKeyframe + caller-
thread pre-feed start() re-establish) and seeds every re-established
inner → monotonic for the stream's lifetime, no duplicates.
MediaServer drop logic UNCHANGED — the network/media_server.cpp diff
is comments-only (code-only diff empty, grep-verified). Secrets scan
over the full diff: 0 credential hits (the only long hex is the
`deadbeef…` test session key — the existing house test-material
convention, win32_media_e2e_test.cpp:76). Protocol: canonical sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
UNCHANGED (byte-verified at head and pre-merge main); client pinned
snapshot `shasum -a 256 -c SHA256SUMS` = 30/30 OK. Ownership:
core/* = H-FOUND (AGENTS.md); app/PacedMfH264Encoder.hpp +
win32/video/h264_encoder_mf.* + core/encoder_candidates.hpp are
H-FOUND encoder-fallback lineage files (git log --follow: 80c87d0,
a0fac68, aa54041 — the V4 integration precedent); the network/ edit
is comments-only. Head `19db93d` is docs-only over the GREEN-proven
`d38fd99` (diff-verified: docs/STATUS.md +130 only).

**Re-verify at the exact head (INTEGRATION's own runs, 2026-12-08).**
Mac: host ctest `100% tests passed out of 406` (15.9 s; baseline 404
+ the 2 new delivery pins, both individually re-run green); client
`swift run RemoteWindowsAppTests` = `TOTAL: 2515 checks across 26
suites, 0 failure(s)`. Win32 app targets: NOT RUN on macOS by design.
DESKTOP-PC: checkout fetched + detached @ `19db93d` (porcelain
verified), build_v5.bat rebuild at the exact head (BUILD_V5_OK, both
targets relinked), then the sustained-delivery gate RE-RUN
INTERACTIVELY by the integrator (one-shot schtasks LogonType-
Interactive via v5_run.ps1; task deleted + absence-verified; PC
checkout restored to clean detached `f6b8179`):
`RWH-SUS-DELIVERY duration=130351ms fed=2701 accepted=2701
encoded=2684 packets=2645 drops=39 keyframes=45 consumer_fps=29.6
sessions=1 encoder=H264 Encoder MFT first_kf=1 first_h264=1
seq_monotonic=1 ws_start_mb=7 ws_end_mb=96 verdict=PASS` —
INDEPENDENT GREEN reproducing the branch's GREEN (2645 vs 2644
packets, 39 vs 40 drops, 29.6 vs 29.5 fps): frames flow, ONE MFT
session, monotonic wire seq, the software encoder adopted. Encoder
regression `win32_h264_encoder_test` also re-run at the exact head:
6/6 PASSED (289.9 s), every test adopted `H264 Encoder MFT`. The RED
run was NOT re-run (requires the pre-fix checkout; the branch's RED
is established evidence per the task order). Production host
untouched (rwh-host.exe not running, left that way; no deploy, no
E2E, no reboot).

The branch stays pushed; main pushed after the merge-record commit.

Branch `agent/H-FOUND/HI-BOX-NO-VIDEO-FIX-V5` (off `origin/main` @
`bd3846b`; head = this docs commit on top of the five fix/test
commits below). **MERGED (FF) @ `19db93de…` (2026-12-08)** — the
original "LOCAL / UNMERGED" markers are SUPERSEDED by the integration
record above; nothing here is DEPLOYED (the production host still
runs image `f6b8179`). Win32-only targets are NOT RUN on macOS by
design (AGENTS.md); the PC interactive results below are the only
Windows evidence.

Commits: `b42aebf` test(video) candidate pins (RED) · `4d22c85`
test(video) sustained delivery gate · `f3e8a19` fix(video) the V5
fix · `a9f3c98` test(media) delivery pins · `d38fd99` fix(video)
MSVC arg-order fixup (first Windows compile of the encoder TU) ·
(this entry) docs(host).

**Root cause — three coupled host-side defects.**
1. ENCODER SELECTION: the hardware candidates are broken on this
   platform (Win 11 Pro 26H2 26300.10075 Insider + RTX 5080 driver
   32.0.16.2147): 'Microsoft AVC DX12 Encoder' cannot even be adopted
   on the clean 2026-12-08 boot (`negotiate_failed=80004005`;
   standalone `SetInputType` → `0xC00D36B4`); pre-reboot it died
   mid-stream (`encode_failed 0x887A0005` → permanent `0x887A0020`).
   Intel QSV: `smoke_queue_full`. NVIDIA H.264: `activate=8000FFFF`.
   The in-box SOFTWARE 'H264 Encoder MFT' is proven stable here
   (2026-12-08, `C:\rwh\diag\enc_sussw*-out.log`): 30.16 fps
   @466x538 for 120 s (fed=3636 outputs=3619 keyframes=61,
   notaccepting_retries=0/drops=0, ws flat ~106 MB) and 30.11 fps
   @1920x1080 for 90 s (ws plateau ~424 MB).
2. FEED STRATEGY: the 8-frame paced envelope (`kBatchEnvelope=8`) +
   per-batch MFT re-create was tuned for the hardware AVC; it
   starves the software MFT's ~23-frame (~781 ms) lookahead and
   leaks one MFT-COM set (+ D3D12 device pair on hardware
   candidates) per batch.
3. DELIVERY (CONFIRMED in code, `network/media_server.cpp`):
   `out_frame_seq_` is per-MFT-instance and resets to 0 at every
   re-establish, so after the first packet (`last_sent=0`) the
   re-establish keyframe (seq 0) is either duplicate-skipped
   (`frame_seq == last_sent`, media_server.cpp:417) or overwritten
   in the drop-obsolete slot before a tick polls it, and every
   non-keyframe is a gap-drop (`frame_seq != last_sent+1`,
   media_server.cpp:422 → `obsolete_drops++`). The stream has NO
   resync point. Production signature: 56 encoded → **1 packet,
   1621 obsolete_drops** (client `Host 0.0 fps`). The effective
   push-loop drop rate measured on this host is ~20/s — consistent
   with 1621 drops over the ~80 s run.

**Fix (encoder-side; the MediaServer drop logic is UNCHANGED).**
- `core/encoder_candidates.hpp`: software-first preference
  ('H264 Encoder MFT' → 'Microsoft AVC' → 'Quick Sync' → rest in
  enumeration order) + distinct label `h264_software`. Portable /
  header-only → pinned by `tests/capture_pipeline_test.cpp`
  (macOS-runnable; production reads the same function at
  h264_encoder_mf.cpp candidate sort).
- `win32/video/h264_encoder_mf.{hpp,cpp}`: ctor gains
  `initial_frame_seq` (default 0 — existing callers unchanged); new
  `syncBackend()` + `pumpReadyOutputs()` (single-attempt
  `pull_ready_output_once` — the old `pumpUntil` cadence is ~50 ms
  per call, unfit for a 33 ms feed budget).
- `app/PacedMfH264Encoder.hpp`: when the adopted backend is the sync
  (software) MFT, `encodeFrame` feeds ONE MFT instance for the
  stream's lifetime (no 8-frame envelope, no per-batch re-create)
  and pumps ready outputs per feed; every re-established inner
  encoder is seeded with the stream's `frame_seq` high-water →
  monotonic for the stream's lifetime. The async/hardware envelope
  path is UNCHANGED (the measured-safe wedge/kill model is
  preserved for any async candidate).
- `network/media_server.cpp`: comments only (the V5 mechanism);
  gap-drop/duplicate-skip logic deliberately UNCHANGED — with a
  monotonic stream the branches no longer fire for a healthy stream.

**Tests (RED→GREEN).** Candidate pins rewritten FIRST (RED at
`b42aebf`), fix `f3e8a19` flips them GREEN (6/6). New:
`tests/win32_sustained_delivery_test.cpp` — the V1+V2 gate (Win32-
only, `RWH_SUSTAINED_DELIVERY=1`, `RWH_SUSTAINED_SECS` default 90):
production wiring (PacedMfH264Encoder + real MediaServer/AeadCng/
§9.2 handshake + client-like consumer at 466x538@30), pins
packets≥70% of encoded, drops≤5%+5, first-packet keyframe, valid
annex-B start, monotonic wire seq, sessions==1 (no re-create),
adopted encoder == 'H264 Encoder MFT', consumer ≥20 fps, ws growth
<300 MB; emits one `RWH-SUS-DELIVERY` report token. Delivery pins
in `tests/media_server_test.cpp`:
`ContinuousFeedMonotonicSeqDeliversEveryFrame` (10/10 frames on the
wire, 0 drops) + `SeqResetBurstStarvesStreamMechanism` (pins the
pre-fix 1-packet starvation: drops accumulate, packets stay ≤2).

**Mac gates (2026-12-08, this branch):** host ctest **406/406
passed (100%)**, 17.0 s (baseline 404 + 2 new); client suite
(`swift run RemoteWindowsAppTests`, the package's executable
harness — `swift test` finds no XCTest targets here): **TOTAL:
2515 checks across 26 suites, 0 failure(s)** (== baseline; no
client edits on this branch).

**PC interactive verification (2026-12-08, session 1 via one-shot
schtasks, `C:\rwh\diag\v5_run.ps1`, logs `v5_*-out.log`):**
- RED (pre-fix `4d22c85`, the gate detecting the bug):
  `RWH-SUS-DELIVERY duration=122443ms fed=104 accepted=96
  encoded=96 packets=1 drops=3704 keyframes=1 consumer_fps=0.0
  sessions=13 encoder=Microsoft AVC DX12 Encoder first_kf=1
  first_h264=1 seq_monotonic=1 ws_start_mb=7 ws_end_mb=1615
  verdict=FAIL` — the production signature REPRODUCED and amplified
  (96 encoded → 1 packet, 3704 drops, 0 fps consumer). Note the
  hardware AVC WAS adopted here (it is adoptable again on the
  current GPU state) and STILL starved — the delivery bug is
  independent of encoder health; and 13 per-batch MFT re-creates
  grew ws +1608 MB (the ~1.6 GB leak is the re-create path).
- GREEN (`d38fd99`, the fix):
  `RWH-SUS-DELIVERY duration=130258ms fed=2701 accepted=2701
  encoded=2684 packets=2644 drops=40 keyframes=45 consumer_fps=29.5
  sessions=1 encoder=H264 Encoder MFT first_kf=1 first_h264=1
  seq_monotonic=1 ws_start_mb=7 ws_end_mb=97 verdict=PASS` —
  **frames flow**: 2684 encoded → 2644 packets on the wire (98.5%),
  40 drops (1.5% of packets), consumer 29.5 fps, ONE MFT session
  for the whole run, monotonic wire seq, valid §9.5 anchor +
  annex-B start, ws +90 MB (flat; the probe's ~106 MB plateau).
  Same test, same machine, ~20 min apart: the 1-packet starvation
  is gone.
- Encoder regression (`win32_h264_encoder_test` @ `d38fd99`,
  interactive): **6/6 PASSED (289.9 s)** — CandidateSurvey,
  EncodeSyntheticFrames (annex-B/SPS+PPS/1:1/source_seq pins hold
  on the SOFTWARE MFT's output), ReconfigureSizeMidStream,
  OnDemandKeyframe, CleanShutdownWithPendingFrames,
  PacedZeroGeometryStartCarriesDetail; every test adopted
  `H264 Encoder MFT` (software-first in effect).

**NOT done here (separate steps):** integration/merge, deployment,
live E2E, the ~1.6 GB host leak (separate concern), client
stream-state after window recreation (C-* owned — interface change
request, not edited here).

## CURRENT STATE (2026-12-05, latest version — LATEST-VERSION-FINAL docs pass)

Branch `agent/DOCS/LATEST-VERSION-FINAL` — **MERGED (FF) @
`0e4193ee78a6a0ac148774f8565a05ecd59a0e69`** (INTEGRATION, 2026-12-05):
main fast-forwarded from `7ce7ffcb00c8a6b452fe59418b785b991113e98b`
to `0e4193ee78a6a0ac148774f8565a05ecd59a0e69` — exact (merge-base ==
pre-merge main; zero conflicts; 4 docs files, +632/-230, zero source
files). This section is the single current-state reference for the
host tree (written at pre-merge main `7ce7ffc…`); the dated entries
below remain the historical record. LIVE E2E for the current image is
PENDING — see the pointer at the end of this section (no live
behavior is claimed verified here).

**MERGED (FF) to main @ `c51b18cb6b5e7412aa0d0bc7446fe3655dcef0af`**
(HI-BOX-NO-VIDEO-FIX-V4 integration — INTEGRATION, 2026-12-07):
main fast-forwarded from `aae58b3cbd1af234cb68b2c4be2a664658f56201`
(== origin/main pre-merge; merge-base == pre-merge main, zero
conflicts) to `c51b18cb6b5e7412aa0d0bc7446fe3655dcef0af` (== the
branch head == origin/agent/H-FOUND/HI-BOX-NO-VIDEO-FIX-V4) — exact:
6 commits (`0e978516724768d9b2e79ca94fd56ce646b9ddd8` test(capture)
real-cadence WGC test + deferred-output encoder seam,
`3f290cd11a7e64c44162d1d43938d431dbfa825e` fix(capture) cadence
RDW_INVALIDATE|RDW_ALLCHILDREN async,
`a0fac68b607af166ddb20d46bee451a84da1a446` fix(capture) bounded idle
pump, `84753c5fb4e66e4aaba5c516017451a4d65dfb41` fix(video)
encode_failed HRESULT, `e4e5d5e621d86c9a1167fca4a66d5fc69e0d043d`
test(capture) cadence growth-beyond-churn, `c51b18c…` docs(host)
STATUS entry), host-tree only, 12 files +885/−17:
app/PacedMfH264Encoder.hpp, core/cadence_redraw.hpp (NEW),
core/capture_encoder.hpp, core/capture_session_manager.cpp,
docs/STATUS.md, tests/CMakeLists.txt, tests/cadence_redraw_test.cpp
(NEW), tests/capture_pipeline_test.cpp, tests/win32_wgc_capture_test.cpp,
win32/capture/WgcCaptureSource.cpp, win32/video/h264_encoder_mf.cpp/.hpp
— zero client-tree/protocol/AGENTS.md/USER-ACTIONS.md edits. The
branch's own pre-merge entry (immediately below) is superseded ONLY in
its "LOCAL / UNMERGED" markers; its root-cause analysis stands.
INTEGRATION re-verified, not trusted from the branch's claims:

**Independent review (all against the exact head `c51b18c`).** Diff
scope == exactly the 12 files above; full line-by-line read of the
~900-line diff. Fix 1 (cadence): the flag policy
(`core/cadence_redraw.hpp` kCadenceRedrawFlags =
RDW_INVALIDATE|RDW_ALLCHILDREN, async) — the Win32 values
(0x1/0x4/0x80/0x100) match the SDK ABI and are static_asserted at the
call site (win32/capture/WgcCaptureSource.cpp); async-without-
RDW_UPDATENOW is sound under the owner-paints-on-its-pump contract
(the sync cross-thread variant's unbounded block was the teardown
hazard the policy documents); `frame_requests.fetch_add` semantics
unchanged (counter still ticks per cadence call). Fix 2 (idle pump):
the cv predicate is UNCHANGED (stop_worker || keyframe_pending ||
gate.depth()>0 — verified verbatim against the pre-fix text); the
pump is skipped while stopping (`!stop_worker && encoder`), bounded
(50 ms budget), runs on the worker (sole-encoder-thread invariant),
never concurrent with a feed, and the worker_mu scope is RELEASED
before the pump — no interaction with the FLAKE-CAP lock order
(impl_->mu -> worker_mu) at the fps-gate path; exception containment
matches the existing MFT entry points (PacedMfH264Encoder catch-all +
pumpUntil's internal containment). Fix 3 (HRESULT token): the only
reason-comparing consumer is AppController.cpp `reason !=
"start_failed"` — no exact-match consumer of `"encode_failed"` exists
anywhere (grep-verified across both trees), so the
`"encode_failed 0x%08X"` suffix is safe; the token is a structured
why-value (counters + HRESULT), no window titles/contents/secrets.
Tests: the cadence test wires the PRODUCTION fps resolver/cadence and
never repaints the window from the test (two-phase settle+measure
growth >= 10 — creation churn cannot fake it; the RED run proved the
pre-fix flags fail it). Secrets scan over the full diff: 0 credential
hits (every "token" hit is a structured why-token / house-format
identifier). Protocol: canonical sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
UNCHANGED; client pinned snapshot `shasum -a 256 -c SHA256SUMS` =
30/30 OK. SHA-citation sweep of the NEW text (STATUS entry + 6 commit
messages): 9 hex tokens — 6 resolve as commits, 1 is the sha256 of
tests/win32_wgc_capture_test.cpp at `e4e5d5e` (verified byte-equal),
2 are fragments of the synthetic test window UUID
`6f9c3a2e-…-8a3d5b7c9e04` (already in the repo's test files) — every
token accounted for; no unresolvable NEW token. Ownership: core/* =
H-FOUND (this branch's role); win32/capture/WgcCaptureSource.cpp +
win32/video/h264_encoder_mf.* + app/PacedMfH264Encoder.hpp are
H-FOUND capture/encoder-fallback lineage files (git log --follow:
018ae21, 80c87d0, a7c464d, aa54041, 0b43cb3, 18a37f2 …) — in-
ownership under the fix task's explicit scope, per the V3 integration
precedent. House rules: no new user-facing strings (the HRESULT token
is a structured log field, not UI text — Localizable untouched);
STATUS.md updated in the same change; Conventional Commits; C++20;
cadence_redraw.hpp is header-only policy — zero new dependencies.

**Re-verify at the exact head (INTEGRATION's own runs).** Mac: fresh
clean configure+build of remote-windows-host (separate build dir;
repo left clean) + full ctest = `100% tests passed out of 404` (the
398 baseline + 6 new: CadenceRedraw x5 + SparseStreamDeliversViaWorker
IdlePump — all 6 individually green; ZERO flakes this run, the
fix-child's one transient ResourceCleanup hit did not reproduce).
Client: `swift build` + `swift run RemoteWindowsAppTests` =
`TOTAL: 2515 checks across 26 suites, 0 failure(s)` (client tree
byte-identical to the pre-merge main). Win32 app targets: NOT RUN on
macOS by design. DESKTOP-PC runner at
`C:\rwh\pc-coherence` detached @ `c51b18c` (rev-parse verified,
porcelain empty): prepare `RWH sha=c51b18c…` + `RWH
status=prepared`; build `RWH status=build_ok`; unit-tests
`100% tests passed out of 457` / `RWH ctest_exit=0` / `RWH
status=tests_ok` (456.66 s; the 5 skips are the session-0
consent-gated WGC/media tests by design); selftest `{"selftest":true,
"passed":true,…}` / `RWH status=selftest_ok`. Real-cadence test
RE-RUN INTERACTIVELY by the integrator (one-shot schtasks
LogonType-Interactive task, deleted + absence-verified; script
pure-ASCII scp'd + SHA256-verified + deleted):
`[wgc] stop window_id=6f9c3a2e-1b4d-4c7a-9e2f-8a3d5b7c9e04 …
arrived=45 wait_ok=45 … emitted=45 handler_err=0 frame_req=42` /
`[  OK  ] WgcCaptureCadence.ProductionCadenceDrivesFrames (2254 ms)`
/ `V4_INTEG_CADENCE_EXIT=0` — GREEN at the merge head. Production
host PID 10596 untouched throughout (alive, session 1).

**Media-seam status — BLOCKED-PENDING-POST-DEPLOY-RESTART
(environmental, NOT a code defect, does NOT block this merge).** The
interactive media test still reports `encoded=0` with
`encoder_error="encode_failed 0x887A0005"` (DXGI_ERROR_DEVICE_REMOVED)
— control-proven environmental GPU/D3D12 driver-state degradation on
DESKTOP-PC (bare-encoder control fails with the identical HRESULT;
D3D12CreateDevice failed 0x887A0020 in the same window; the software
MFT worked; the signature predates the branch; prime suspect: the
production host's stuck ~1.077 GB working set with a possibly-open
WGC session, PID 10596). Per task order the media test was NOT re-run
pre-merge. Post-deploy re-verification (after the V4 deploy cleanly
restarts the production host) must confirm encoded>0 end-to-end via
the software-MFT fallback or recovered AVC DX12. The encoder fallback
was deliberately NOT extended to DEVICE_REMOVED-after-start
(measured-fragile wedge/leak/recycle logic, out of scope).

The branch stays pushed; main pushed after the merge-record commit.

**2026-12-07 — HI-BOX-NO-VIDEO-FIX-V4 (H-FOUND; branch
`agent/H-FOUND/HI-BOX-NO-VIDEO-FIX-V4`, LOCAL / UNMERGED —
implementation + tests + PC verification; the merge and deploy are the
parent pipeline's).** [SUPERSEDED by the MERGED (FF) record above —
the LOCAL / UNMERGED markers no longer hold; the root-cause analysis
below stands.] The "box has no video" follow-up for the V3 image
`aae58b3`: pairing, window tracking, announce, WGC capture and the
client routing are all intact, but video never reached the client.
DIAG-ranked root causes (probe + live-run evidence, this PC):
RANK 1 — the PRODUCTION cadence never invalidated the captured window:
`win32/capture/WgcCaptureSource.cpp` called
`RedrawWindow(s.hwnd, nullptr, nullptr, RDW_UPDATENOW | RDW_ERASE)` —
the flags OMIT `RDW_INVALIDATE`, and `RDW_UPDATENOW` only processes the
window's EXISTING update region; a freshly painted window has an EMPTY
update region, so no `WM_PAINT`, no content change, and WGC
(content-change-driven) emitted nothing but the initial composite.
Live signature: `arrived=1` over `frame_req=47003` ticks. The corrupt
flags predate V3 (cadence block unchanged since HI-BOX-VIDEO-FIX) — NO
production run ever produced arrived>1. The repo's own hermetic test
repainted from the OWNING thread with `RDW_INVALIDATE|RDW_UPDATENOW|
RDW_ALLCHILDREN` (the variant that works), which is why every test
passed while production never flowed (all interactive tests show
`frame_req=0` — the test windows, not the cadence, were repainted).
Probe evidence (one WGC session, sequential phases, live charmap):
P1 production flags -> 204 calls ALL returned TRUE, 0 frames, target
CPU 0.0 ms/10 s; P2 `RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN` ->
352 frames/10 s but the cross-thread cadence call blocked avg 5.8 ms /
max 14.7 ms; P3 `InvalidateRect(TRUE)` -> 337 frames/10 s, avg 60 us,
parent-only. Probe v4 (self-window, separate invalidation thread +
owner pump = the exact production pattern): S0 baseline 0 frames/5 s;
S1 parent-only async 204 frames/10 s (first 28 ms, ~44 us/call);
S2 async+children 203 frames/10 s (first 26 ms, ~39 us/call,
children repainted). RANK 2 — the encoder pump gap: outputs were
pumped only on a subsequent feed / MF_E_NOTACCEPTING / keyframe /
stop; the manager worker NEVER pumped when the gate was empty, so a
sparse stream's IDR stayed inside the MFT (zero packets sent).
RANK 3 (diagnosability) — the `encode_failed` error path did not carry
the ProcessInput HRESULT.

Fixes (branch commits, in order):
- `0e97851` test(capture): real-cadence WGC test
  (`WgcCaptureCadence.ProductionCadenceDrivesFrames` — wires the
  production fps resolver/cadence and NEVER repaints the window from
  the test) + deferred-output encoder seam test
  (`CapturePipeline.SparseStreamDeliversViaWorkerIdlePump`) + the
  `IVideoEncoder::pumpOutputs` default-no-op seam.
- `3f290cd` fix(capture): cadence redraw repaired to
  `RDW_INVALIDATE | RDW_ALLCHILDREN` — ASYNC (no `RDW_UPDATENOW`).
  Variant chosen from the probe numbers: the async invalidation is
  non-blocking (~39 us/call vs the sync P2's 5.8 ms avg / 14.7 ms max
  cross-thread block, which is UNBOUNDED if the captured app does not
  pump its message queue — a teardown hazard for the cadence join);
  the captured app's own message loop services the posted WM_PAINT
  (the production owner-paints-on-pump contract). `RDW_ALLCHILDREN`
  keeps the explicit child-window guarantee at no measured cost
  (real apps like Edge/UGREEN NAS have child controls; WGC needs the
  composite to change). The flags policy lives in the new portable
  `core/cadence_redraw.hpp` (house pattern, cf. `encoder_geometry.hpp`)
  with 5 Mac-runnable policy tests; the Win32 call site static_asserts
  the constants against the SDK macros. The factually wrong
  "synchronous invalidate + redraw" comment is replaced.
- `a0fac68` fix(capture): bounded idle pump — the manager worker's cv
  wait becomes `wait_for(250 ms)` (predicate UNCHANGED:
  stop_worker || keyframe_pending || gate.depth()>0) and the empty-gate
  path calls `encoder->pumpOutputs(50 ms)` before continuing (skipped
  while stopping, so teardown join waits at most one budget). The
  worker remains the SOLE encoder thread (HI-BOX-ENCODE-CRASH-FIX
  invariant); the pump is a pure pump-without-feed executed only after
  `encodeFrame` returned — "pull while feeding" (SEH 0xc0000005,
  measured 2026-11-28) is NOT reintroduced.
  `PacedMfH264Encoder::pumpOutputs` forwards to the inner MFT's
  `pumpUntil` (the same call the in-flight drain and the
  MF_E_NOTACCEPTING retry use) with exception containment;
  `MfH264Encoder::pumpOutputs` delegates to `pumpUntil`.
- `84753c5` fix(video): the `encode_failed` path now carries the
  ProcessInput HRESULT — token `"encode_failed 0x%08X"` (house format,
  cf. `mft_enum_failed 0x%08X`; the prefix stays recognizable; the
  only reason-comparing consumer filters on `start_failed`, so the
  suffix is safe).
- `e4e5d5e` test(capture): the cadence test strengthened after the PC
  RED run exposed that window-CREATION churn alone (creation
  InvalidateRect + ShowWindow + MoveWindow, each a WM_PAINT) clears a
  plain `arrived>=3` threshold even with a DEAD cadence (measured:
  arrived=5 over frame_req=2 in 290 ms, PASSED pre-fix). Two-phase
  design: settle (creation churn ends; baseline recorded) then measure
  growth >= 10 beyond the baseline — only cadence-driven delivery can
  produce it.

RED->GREEN (verbatim): cadence test RED on DESKTOP-PC at `0e97851`
with the strengthened test overlaid —
`PRODUCTION CADENCE DEFECT (HI-BOX-NO-VIDEO-FIX-V4): interactive
session 1, cadence ticked 154 times (delta 122 over the 6000 ms
measurement window) but WGC delivered only 0 frame(s) beyond the
settle baseline of 6 (need >=10)` / `[ FAILED ]
WgcCaptureCadence.ProductionCadenceDrivesFrames (7774 ms)` /
`V4_CADENCE_EXIT=1`; GREEN at the branch head —
`arrived=44 wait_ok=44 ... emitted=44 handler_err=0 frame_req=41` /
`[ OK ] WgcCaptureCadence.ProductionCadenceDrivesFrames (2210 ms)` /
`V4_CADENCE_EXIT=0`. Idle-pump test RED on macOS against the pre-fix
worker — `Value of: waitFor([&] { return sink.countFor("idle-pump-1")
>= 1; }, 5000) Actual: false ... [ FAILED ]
CapturePipeline.SparseStreamDeliversViaWorkerIdlePump (5005 ms)`;
GREEN 404/404 after the fix.

Mac gates at the branch head: host ctest **404/404** (baseline 398 +
6 new: CadenceRedraw x5 + SparseStreamDeliversViaWorkerIdlePump);
client swift runner **2515 checks / 26 suites / 0 failures** (client
tree UNTOUCHED by this branch — every diff is host-tree). The Win32
tests are NOT RUN on macOS by design (if(WIN32)-guarded; the Windows
runner is their compile gate).

PC verification (DESKTOP-PC, interactive session 1 via one-shot
schtasks LogonType-Interactive tasks; production host PID 10596 left
running and paired throughout; every task unregistered + absence-
verified; scripts pure ASCII, scp'd, SHA256-verified, deleted after):
build `RWH status=build_ok` at both the RED commit `0e97851` (with the
strengthened test overlaid) and the branch head `e4e5d5e`; real-cadence
test RED->GREEN as above; full Windows unit suite
`100% tests passed out of 457` / `RWH status=tests_ok` (headless
session-0 skips by design — the interactive tests were verified
separately via schtasks).

encode seam status — characterized, NOT resolved by this branch: the
interactive media test (`WgcCaptureH264.LiveWgcEncodeToMediaChannel
--wgc-media`) still reports `encoded=0` with
`encoder_error="encode_failed 0x887A0005"` (x9, manager_errors=9) and
SKIPS. Fix 3 made the HRESULT visible: 0x887A0005 =
DXGI_ERROR_DEVICE_REMOVED on ProcessInput (Microsoft AVC DX12
Encoder). Control experiment (win32_h264_encoder_test, interactive,
same PC, minutes later): EncodeSyntheticFrames fails with the IDENTICAL
HRESULT (no WGC, no media channel — bare encoder), and in the same
window D3D12CreateDevice itself failed `0x887A0020` =
DXGI_ERROR_DRIVER_INTERNAL_ERROR while the software H264 Encoder MFT
(no D3D12 dependency) worked (smoke OK; 3 encoder tests PASSED via
the factory fallback). No TDR/display events in the System log. The
identical signature (encode_failed x9, manager_errors=9, encoded=0)
predates this branch (V3-era DIAG run) — it is an environmental
GPU/D3D12 driver-state degradation, NOT a code defect in the files
this branch touches, and NOT caused by the V4 fixes (the idle pump
changed nothing: identical counts pre/post). UNBLOCK: the production
host's planned clean restart at the V4 deploy (its stuck ~1.1 GB
working set with a possibly-open WGC session is the prime suspect)
and/or a GPU driver reset / reboot; then re-run the media test — the
expected GREEN signature is encoded>0 with frames delivered
end-to-end. Extending the encoder fallback to
DEVICE_REMOVED-after-start was deliberately NOT done: it touches the
measured-fragile wedge/leak/recycle logic and is outside this task's
fix scope.

Notes: charmap.exe and the UGREEN NAS processes had ALREADY exited
before this branch's PC work began (verified; not killed by this
branch) — the probe's self-window mode (a controlled synthetic target
with a child window) replaced charmap as the probe target, which is
stronger evidence than the live app. The branch is NOT merged — do not
act on it from main.

**MERGED (FF) to main @ `549496d277cbd7341cfd24607b19b0037a841870`**
(HI-BOX-NO-VIDEO-FIX-V3 integration — INTEGRATION, 2026-12-07):
main fast-forwarded from `659e81ff3df86886c13bc3516110d59a219a7f8e`
(== origin/main pre-merge; merge-base == pre-merge main, zero
conflicts) to `549496d277cbd7341cfd24607b19b0037a841870` and pushed
to origin/main — exact: 4 commits (`9309e1432ee8f65656ea4c85ed86c9bf72ce6266`
fix(core) visible-anchor preference + re-anchor,
`40dac2b75db6421c687c22a78b67914edf94ba13` feat(app) capture-admission
observability, `18a37f2181dda1e0e05e2e9dfbe82e57a90656f9` fix(video)
even-geometry normalization,
`549496d277cbd7341cfd24607b19b0037a841870` docs(host) STATUS entry),
host-tree only, 12 files +966/−24: app/AppController.cpp,
core/capture_session_manager.hpp, core/encoder_geometry.hpp (NEW),
core/nv12_convert.hpp, core/window_registry.cpp/.hpp, docs/STATUS.md,
tests/CMakeLists.txt, tests/capture_pipeline_test.cpp,
tests/encoder_geometry_test.cpp (NEW), tests/window_registry_test.cpp,
win32/video/h264_encoder_mf.cpp — no protocol/snapshot/client-tree/
AGENTS.md/USER-ACTIONS.md edits; no secrets (the tests use synthetic
values; every "token" hit in the scan is the structured
`explicitShareGateRejection` why-token identifier, never a credential).
The branch's own pre-merge entry (immediately below) is superseded
ONLY in its "LOCAL / UNMERGED" + "PC verification PENDING" markers;
its root-cause analysis stands. INTEGRATION re-verified, not trusted
from the branch's claims:

**Independent review.** Diff scope == exactly the 12 files above
(`git diff --stat 659e81ff..549496d` = 12 files, +966/−24); secrets
scan over the full diff (private-key / PAT / AWS / JWT / pairing-key /
credential patterns) = 0 credential hits; protocol sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
UNCHANGED in both trees — host canonical
remote-windows-host/protocol/remote_windows.proto + the client pinned
snapshot; snapshot `shasum -a 256 -c SHA256SUMS` = 30/30 OK.
SHA-citation sweep: the NEW STATUS.md text contains exactly 4
37–40-hex tokens — the base `659e81ff…` + the 3 branch commit SHAs —
and EVERY one resolves via `git rev-parse --verify <token>^{commit}`;
the pre-existing truncated 37-hex RW-H-011 citation (known docs-audit
defect) does NOT appear in any new text. No unresolvable NEW token →
no STOP. Window-title-logging check (house rule): the added
AppController.cpp lines mention "title" ONLY in comments asserting it
is never logged; no title field is logged (fields: window id,
surface_kind, visible, minimized, width, height — structured only).

**Windows runner at the exact head** (DESKTOP-PC,
`C:\rwh\pc-coherence` detached @
`549496d277cbd7341cfd24607b19b0037a841870`, `git rev-parse` verified,
`status --porcelain` empty; the integrator's OWN clean sequence;
`package` NOT run — deploy is a separate later task;
`C:\rwh\release` + the running rwh-host.exe (PID 10608) untouched;
no reboot/restart):
- prepare: the runner's `prepare -Sha` only fetches origin/main, so
  at the unmerged branch head it returned `RWH
  status=checkout_failed` (expected); the documented pre-merge
  exception was used instead: `git fetch origin
  agent/H-FOUND/HI-BOX-NO-VIDEO-FIX-V3` + `git checkout --detach
  549496d…` in the PC tree, `git rev-parse HEAD` ==
  `549496d277cbd7341cfd24607b19b0037a841870`, porcelain empty.
- clean: `RWH status=cleaned`
- build: `RWH sha=549496d277cbd7341cfd24607b19b0037a841870` +
  `RWH status=build_ok` — clean build (217 targets); THE FIRST COMPILE
  of the Win32-only edits, and it is GREEN: the changed TUs compiled
  `[52/217] Building CXX object
  CMakeFiles\rwh_win32_video.dir\win32\video\h264_encoder_mf.cpp.obj`
  + `[99/217] Building CXX object CMakeFiles\rwh-host.dir\app\AppController.cpp.obj`
  (this build IS the compile gate for those files — the only compiler
  that accepts them).
- unit-tests: ctest verbatim `100% tests passed out of 450` +
  `RWH ctest_exit=0` + `RWH status=tests_ok` — 450 = the 438 baseline
  at `521d9874` + the 12 new portable tests (4 `AppSessionV3` + 1
  `ExplicitShareGateRejectionTokens` + 7 `EncoderGeometry`); all 6
  H264EncoderMf tests PASSED inside ctest; the 4 known session-0
  consent-gated skips remain honest skips (WgcCapture.HermeticConsentGatedPipeline,
  WgcCaptureH264.LiveWgcEncodeToH264,
  WgcCaptureH264.LiveWgcEncodeToMediaChannel,
  MediaE2E.RealWindowToH264OverMediaChannel).
- selftest: `RWH selftest_exit=0` + `RWH status=selftest_ok`
  (`{"selftest":true,"passed":true,"stage":"","port":47987,
  "reply_kind":"launch_result","envelopes":5,"pairing":"accepted",
  ...,"media_handshake":"accepted","media_handshake_reject":"rejected",
  "media_keyframe":"received","media_packets":3}`).

**Standalone encoder-gate re-run (integrator's own, headless
session 0, at 549496d):** `win32_h264_encoder_test.exe` from the
clean build → `[==========] 6 tests from 1 test suite ran. (300286 ms
total)` / `[  PASSED  ] 6 tests.` (log
`C:\rwh\enc_gate_v3_integ.log`) with the adoption lines verbatim:
`[h264-enc] selected=Microsoft AVC DX12 Encoder` → `[h264-enc] adopt
failed candidate=Microsoft AVC DX12 Encoder
detail=negotiate_failed=80004005` (first test) /
`detail=d3d12_create_device_failed 0x887A0020` (later tests — the
documented headless-session-0 DX12 artifacts) / `[h264-enc]
selected=Intel? Quick Sync Video H.264 Encoder MFT` → `[h264-enc]
smoke rejected candidate=Intel? Quick Sync Video H.264 Encoder MFT
detail=smoke_queue_full` (QSV dead — correct rejection) /
`[h264-enc] selected=H264 Encoder MFT` → `[h264-enc] smoke ok
candidate=H264 Encoder MFT` — the software sync-MFT encoder is
STILL adopted headless at the geometry-normalized head: the
even-dimension fix regresses nothing in the gate.

**macOS clean re-test at the merged main** (integrator's own, AFTER
the FF merge): host build dir wiped + re-configured from scratch
(`cmake -S remote-windows-host -B remote-windows-host/build -G Ninja`),
full build `[156/156]`, ctest verbatim `100% tests passed out of
398` (`Total Test time (real) =  13.22 sec`) — 398 == the baseline
the branch entry below records (386 at main + 12 new; the 12 new test
names all confirmed present and Passed in this run); client
`swift build` → `Build complete! (0.20 sec)` (exit 0) + `swift run
RemoteWindowsAppTests` → verbatim `TOTAL: 2515 checks across 26
suites, 0 failure(s)` (exit 0; the branch touches no client file —
the count carries). **Win32 encoder test: NOT RUN on macOS by design**
(AGENTS.md — never PASS here).

**Ownership adjudication** (file-level via `git log --follow`; house
rule: file ownership wins over the coarse AGENTS.md table; AGENTS.md
untouched): `core/window_registry.cpp` — created `d3db45f` (H-FOUND
window-registry core) and its whole recent lineage (`0d54728`,
`6ea4591`, `bc823cb` — session anchoring/geometry re-correlation) is
the H-FOUND window-tracking line → in-ownership (AGENTS.md `core/` =
H-FOUND, consistent). `app/AppController.cpp` — created `3bb494c`
(app/ shell); recent touches `80c87d0`, `dd16804`, `a7c464d`,
`018ae21` are the H-FOUND capture/session-admission line →
in-ownership. `win32/video/h264_encoder_mf.cpp` — created `29180ab`
(RW-H-012, H-MEDIA, historical); the substantive recent lineage is
the H-FOUND encoder-FALLBACK line (`dd16804`, `80c87d0`, `b979d0c`,
`0b43cb3`) and this branch's `18a37f2` continues that exact line
(even-geometry normalization for the same MFT backend) → in-ownership
(file-level H-FOUND wins; same verdict as the `521d9874` record).
`core/nv12_convert.hpp` — created `f849cbe` (2026-12-06, the odd-size
NV12 buffer crash fix) with `18a37f2` as its only other commit →
in-ownership (same encoder-fix lineage). **Verdict: all four files
continue the lineage that last touched them; no cross-owner edit, no
protocol/wire surface touched.**

**Final state:** main = `549496d277cbd7341cfd24607b19b0037a841870`
pushed to origin/main (FF; origin/main was
`659e81ff3df86886c13bc3516110d59a219a7f8e`); this merge record is a
docs-only follow-up commit on main. The record + the entry updates
change NO build input (docs/STATUS.md only — no
.cpp/.hpp/CMakeLists/protocol change), so the runner verification at
the last CODE commit `549496d277cbd7341cfd24607b19b0037a841870`
(quoted above) covers it; no runner re-run for a docs-only delta
(house rule). PC: `C:\rwh\pc-coherence` moved to the final pushed
main head by the integrator (reported in the integration report);
`C:\rwh\build` left as-is (the deploy task rebuilds/packages);
evidence logs left (`C:\rwh\enc_gate_v3_integ.log`); the running
production host (PID 10608, image
`C:\rwh\release\659e81ff…\rwh-host.exe`) + release dirs + firewall
rules COMPLETELY untouched. Pending: the deploy task (package +
replace the running rwh-host.exe — separate later task) and the live
E2E for the new image (expected host.log signatures: `capture.anchor`
visible=true/fallback=false for the visible main, `capture.share_ok`,
encoder adoption at 914x608 declared, video flowing; any admission
failure now names itself via `capture.gate_rejected reason=<token>`).

**2026-12-07 — HI-BOX-NO-VIDEO-FIX-V3 (H-FOUND; branch
`agent/H-FOUND/HI-BOX-NO-VIDEO-FIX-V3`, MERGED (FF) @
`549496d277cbd7341cfd24607b19b0037a841870` — INTEGRATION 2026-12-07,
see the integration record above; deploy is the NEXT task).** The "box has no video" fix for
the live E2E at image `659e81ff`: pairing + window tracking + announce
all PASS, but capture never starts and video never flows. DIAG-ranked
root causes (trusted; probe + code + log evidence in the DIAG record):
RANK 1 — the session ANCHOR selection had NO visibility check: every
launched app owns a HIDDEN (IsWindowVisible=false) sized helper window
alongside its visible main (probed live: UGREEN NAS pid 6692, Edge
16124, Steps Recorder 11640 — each a hidden 1097x562 helper); the
anchor heuristic claimed the hidden helper, `core::explicitShareGate`
correctly rejected it on `visible=false` but SILENTLY (zero log
signature), and the visible main — PID alone never associates
(ADR-0006) — never got an `app_session_id`, was never announced, and
the gate never re-ran for it (regression candidate `bc823cb` 2026-12-06
"deterministic session anchoring + geometry-arrival re-correlation";
the gate's `r.visible` condition is unchanged since `018ae21`). RANK 2
— the ONE window that ever passed the gate (947fed80, announced
13:45:56 UTC) failed encoder start on ALL candidates at the visible
main's rect (275,87,1188,694) = 913x607 — ODD x ODD
(`negotiate_failed=C00D3702` MF_E_OUT_OF_RANGE on Microsoft AVC DX12;
`C00D36B4` MF_E_INVALIDMEDIATYPE on H264 Encoder MFT; the SAME
binaries pass in isolation at even synthetic sizes). RANK 3 —
diagnosability gap (total): `window.announced` logged only the window
uuid, gate rejections were silent, anchor selection was unlogged.
Three separate conventional commits on the branch (base
`659e81ff3df86886c13bc3516110d59a219a7f8e` == origin/main at branch
time; 11 files, all host-tree: core/, app/, win32/video/, tests/,
docs/STATUS.md — no protocol/, no client-tree, no AGENTS.md/
USER-ACTIONS.md edits; no secrets; no new user-facing text):

- `9309e1432ee8f65656ea4c85ed86c9bf72ce6266` **fix(core): prefer
  visible windows for session anchoring + re-anchor** (RANK 1) —
  `correlateWithSession` + `anchorSessionPrimaryWindow` now PREFER
  `visible && !minimized` candidates (two-pass claim in the
  deterministic launch path; iteration order unchanged); the
  hidden-only fallback is PRESERVED (the documented "main window
  created hidden but sized still anchors" case — when it is the only
  window; pinned by a test that is green before AND after). New
  end-of-batch `reanchorHiddenSessionAnchors` sweep (applyEvent +
  reconcile): when a session's anchor is HIDDEN and a visible
  candidate is tracked, the anchor MOVES — the old anchor is demoted
  (keeps its session membership; role recomputed) and its Reannounce
  is emitted FIRST, then the new anchor's (ordering matters: the
  demotion must reach the app layer before the new anchor's share
  starts, or the manager's auto-share policy would capture the hidden
  window). The new anchor's Reannounce rides the normal pipeline →
  the app layer's existing gate path re-runs on it → the share starts.
  Only a HIDDEN anchor is re-anchored (minimize is a transient user
  state; the capture side owns minimize policy). The `bc823cb`
  geometry-arrival re-correlation is unchanged and still green (a
  hidden window with no visible candidate still anchors). TDD:
  `AppSessionV3` (4 tests) — RED verbatim: 3 FAILED
  (HiddenHelperDoesNotStealAnchorWhenVisibleMainTracked:
  `main.app_session_id` "" vs "sess", `saw_main`/`saw_helper` false;
  ReanchorWhenWindowBecomesVisibleWhileAnchorHidden:
  `m.app_session_id` "" vs "sess", `saw_main_reannounce` false;
  AnchorSessionPrimaryWindowPrefersVisibleCandidate: the HWND-order
  claim picked the hidden helper — `h.app_session_id` "sess" vs ""),
  1 passed (the fallback-preservation test pins DOCUMENTED behavior,
  not the bug — no existing test encoded the buggy behavior, so none
  needed updating). GREEN: 41/41 window_registry_test.
- `40dac2b75db6421c687c22a78b67914edf94ba13` **feat(app):
  observability for capture admission** (RANK 3) —
  `core::explicitShareGateRejection` (NEW, portable header-only, same
  evaluation order as the gate: `wrong_kind` / `session_empty` /
  `not_visible` / `minimized` / `not_own_surface`; "" when the gate
  passes) + the AppController logging: `window.announced` gains
  surface_kind / visible / minimized / width / height;
  `capture.gate_rejected` logs WHICH condition failed with the
  window's values (deduped per (window_id, token) — bounded: a
  flapping window or a desktop full of uncorrelated windows cannot
  flood host.log); `capture.anchor` logs which window anchored, its
  visibility and whether it was a hidden fallback. WINDOW TITLES ARE
  NEVER LOGGED (house rule — titles can contain document names);
  structured event= lines only. TDD:
  `ExplicitShareGateRejectionTokens` — stub-first RED (token
  assertions failed; the 32-combination kind x state matrix proves the
  gate and the token NEVER disagree), GREEN. The AppController wiring
  is Win32-only — NOT RUN on macOS by design (the Windows runner is
  its compile gate).
- `18a37f2181dda1e0e05e2e9dfbe82e57a90656f9` **fix(video): normalize
  encoder geometry to even dimensions** (RANK 2) — odd-geometry
  hypothesis CONFIRMED by code reading: the raw window geometry flowed
  UNNORMALIZED into every media-type site (startInner stored raw
  width/height; setupMft wrote them into MF_MT_FRAME_SIZE /
  MF_MT_DEFAULT_STRIDE on the output, the input and the minimal-retry
  types; encodeFrame fed the raw frame dims with raw sample metadata)
  and ZERO alignment handling existed anywhere. The fix (house pattern
  per core/encoder_fallback.hpp — the decision is factored out of the
  Win32-only MFT backend so it is unit-testable on macOS):
  `core/encoder_geometry.hpp` (NEW): `even_up` +
  `normalizeEncodeGeometry` + `nv12_buffer_size`; PAD, never crop —
  the declared geometry is the input rounded UP to even, alignment 2
  (the 4:2:0 chroma requirement; NOT 16 — no measured in-box MFT
  requires macroblock alignment, so even is the codec-required minimum
  with the least deviation). `bgra_to_nv12_padded` (NEW in
  core/nv12_convert.hpp): source region top-left, at-most-1px
  limited-range NEUTRAL edge (Y=16/UV=128 — deterministic, testable);
  the chroma plane is unaffected by even-up padding (ceil() absorbs
  the +1) so it is copied as-is; `bgra_to_nv12` sizing now routes
  through the shared `nv12_buffer_size` (single source of truth — the
  V2 0xC0000374 class pinned). Win32 wiring (NOT RUN on macOS by
  design): startInner normalizes the geometry after the zero guard
  (every downstream consumer — candidate smoke + production setupMft —
  inherits it); encodeFrame pads the fed NV12 to the DECLARED geometry
  and carries the declared dims in the sample (declared media type ==
  ACTUAL fed buffers); a frame LARGER than the declared type is
  dropped (seam violation) instead of fed against the wrong stride;
  the smoke NV12 buffer now sizes to the actual chroma footprint (the
  classic plane+plane/2 under-allocated for odd geometry — latent
  since before V2). The sync-MFT path (pull_one_output_sync /
  kSyncDrainFailed, `0b43cb3`/`521d9874`) is UNTOUCHED (only INPUT
  geometry/buffer sizing changed); the encoder candidate preference
  order is UNCHANGED (no speculative reorder). TDD:
  `encoder_geometry_test` (NEW, 7 tests, registered in
  tests/CMakeLists.txt RWH_TESTS) — stub-first RED verbatim: 6 of 7
  FAILED (even_up identity, passthrough normalize, classic buffer
  size, tight padded conversion), GREEN 7/7; coverage: 1x1 (below the
  4:2:0 minimum → 2x2), odd width, odd height, both odd (913x607 →
  914x608 — the live DIAG geometry), large even no-op (1920x1080 /
  3840x2160), zero stays zero (the invalid_geometry guard owns it),
  937x661 (the V2 dump-proven crash geometry) completion + sizing.
  `nv12_convert_test` 3/3 still green after the sizing refactor.

**Mac gates (clean-configure, at code head `18a37f2` — the docs entry
commit is docs-only):** build dir WIPED + re-configured from scratch
(`cmake -S remote-windows-host -B remote-windows-host/build`, Ninja,
RelWithDebInfo default) + full build 100% + FULL ctest verbatim
`100% tests passed out of 398` + `Total Test time (real) =  13.46
sec` — NEW BASELINE 398 = the 386 at main (the HI-BOX-NO-VIDEO-FIX
lineage baseline) + 4 `AppSessionV3` + 1
`ExplicitShareGateRejectionTokens` + 7 `EncoderGeometry`. Client
(UNTOUCHED by this branch — counts carry): `swift build` Build
complete! + `swift run RemoteWindowsAppTests` verbatim `TOTAL: 2515
checks across 26 suites, 0 failure(s)`. **Win32 targets: NOT RUN on
macOS by design** (AGENTS.md) — the Win32-only edits (AppController
logging wiring, h264_encoder_mf.cpp geometry normalization) have NO
compile gate on this host; the Windows runner is the compile gate at
integration. No pre-existing flaky test hit during any run (no
isolation reruns needed).

**PC verification DONE (INTEGRATION, 2026-12-07 — full evidence in
the integration record above):** (1) the Windows runner clean build
at the branch head — GREEN (`RWH status=build_ok`; the Win32-only
edits compiled for the first time: h264_encoder_mf.cpp.obj +
AppController.cpp.obj); unit-tests `100% tests passed out of 450` +
`RWH ctest_exit=0`; selftest `passed:true`; the standalone
encoder-gate re-run `[  PASSED  ] 6 tests.` with the software H264
Encoder MFT adopted (`C:\rwh\enc_gate_v3_integ.log`). (2) The live
E2E retest on the PC remains PENDING the deploy task — expected
signatures in host.log: `capture.anchor` (visible=true, fallback=false
for the visible main), `window.announced` carrying the main's
geometry, `capture.share_ok`, encoder adoption at the normalized EVEN
geometry (913x607 captured → 914x608 declared), video flowing; any
remaining admission failure now names itself via
`capture.gate_rejected reason=<token>` instead of silence.

**MERGED (FF) to main @ `521d9874f0ba635a6da22e339721db4e15c6cc01`**
(HI-BOX-ENCODER-SYNC-FALLBACK integration — INTEGRATION, 2026-12-07):
main fast-forwarded from `670f1245c938df12fa4f5cd28462caff1e7702c3`
(== origin/main pre-merge; `git merge-base 670f1245 521d9874` ==
670f1245, zero conflicts) to
`521d9874f0ba635a6da22e339721db4e15c6cc01` and pushed to origin/main
— exact: 2 commits (`0b43cb318025f3fb3cde90ac80fbaf521c49d51f`
fix(video) sync-MFT encode path +
`521d9874f0ba635a6da22e339721db4e15c6cc01` test(video) sync-MFT-aware
gate), host-tree only, 4 files +605/−148:
win32/video/h264_encoder_mf.cpp, win32/video/h264_encoder_mf.hpp,
tests/win32_h264_encoder_test.cpp, docs/STATUS.md — no protocol/
snapshot/client-tree/AGENTS.md/USER-ACTIONS.md edits; no secrets (the
tests use synthetic values). The branch's own pre-merge entry
(immediately below) is superseded ONLY in its "LOCAL / UNMERGED" +
"PC verification PENDING" markers; its root-cause analysis stands.
INTEGRATION re-verified, not trusted from the branch's claims:

**Independent review.** Diff scope == exactly the 4 files above
(`git diff --name-status 670f1245..521d9874`); secrets scan over the
full diff (private-key / token / PAT / AWS / pairing-key patterns) =
0 hits; protocol sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
UNCHANGED in both trees — host canonical
remote-windows-host/protocol/remote_windows.proto + the client pinned
snapshot; snapshot `shasum -a 256 -c SHA256SUMS` = 30/30 OK.
SHA-citation sweep: every 37–40-hex token in the CHANGED STATUS.md
text resolves via `git rev-parse --verify <token>^{commit}` — the
added lines contain ZERO 37–40-hex tokens (only 8-hex HRESULT
constants 80004002/80004005 + the 8-hex probe-hash prefix 7f26bd0b,
a file hash not a commit). The one unresolvable hex token in the
file — a truncated 37-hex RW-H-011 citation, already flagged as a
known defect in the 2026-12-05 docs-audit entry — is PRE-EXISTING
(identically present at 670f1245 and 521d9874); its literal is
deliberately NOT reproduced here so this commit's own sweep stays
clean. No unresolvable NEW token → no STOP.

**Windows runner at the exact head** (DESKTOP-PC,
`C:\rwh\pc-coherence` detached @
`521d9874f0ba635a6da22e339721db4e15c6cc01`, `git rev-parse` verified,
clean tree; the integrator's OWN clean sequence —
`prepare -Sha` → `clean` → `build` → `unit-tests` → `selftest`;
`package` NOT run — deploy is a separate later task; `C:\rwh\release`
+ the running rwh-host.exe untouched; no reboot/restart):
- prepare: `RWH status=prepared` +
  `RWH sha=521d9874f0ba635a6da22e339721db4e15c6cc01`
- clean: `RWH status=cleaned`
- build: `RWH sha=521d9874f0ba635a6da22e339721db4e15c6cc01` +
  `RWH status=build_ok` — clean build (215 targets); the changed TUs
  compiled: `[55/215] Building CXX object
  CMakeFiles\rwh_win32_video.dir\win32\video\h264_encoder_mf.cpp.obj`
  + `[162/215] Building CXX object
  tests\CMakeFiles\win32_h264_encoder_test.dir\win32_h264_encoder_test.cpp.obj`
  (the compile gate for the Win32-only change is THIS build — the
  only compiler that accepts it).
- unit-tests: ctest verbatim `100% tests passed out of 438` +
  `RWH ctest_exit=0` + `RWH status=tests_ok`. All 6 H264EncoderMf
  tests PASSED (not skipped); the by-design session-0 consent-gated
  skips (WgcCaptureH264 / WgcCapture / MediaE2E) remain honest skips.
- selftest: `RWH selftest_exit=0` + `RWH status=selftest_ok`
  (`{"selftest":true,"passed":true,"stage":"","port":47987,
  "reply_kind":"launch_result","envelopes":5,"pairing":"accepted",
  ...,"media_handshake":"accepted","media_handshake_reject":"rejected",
  "media_keyframe":"received","media_packets":3}`).

**Standalone encoder-gate re-run (integrator's own, headless
session 0, at 521d9874):** `win32_h264_encoder_test.exe` →
`[==========] 6 tests from 1 test suite ran. (300097 ms total)` /
`[  PASSED  ] 6 tests.` (log `C:\rwh\enc_gate_integ.log`) with the
adoption lines verbatim: `[h264-enc] selected=Microsoft AVC DX12
Encoder` → `[h264-enc] adopt failed candidate=Microsoft AVC DX12
Encoder detail=d3d12_create_device_failed 0x887A0020` (the documented
headless-session-0 DX12 device-creation artifact) / `[h264-enc]
selected=Intel? Quick Sync Video H.264 Encoder MFT` → `[h264-enc]
smoke rejected candidate=Intel? Quick Sync Video H.264 Encoder MFT
detail=smoke_queue_full` (QSV dead — correct rejection) /
`[h264-enc] selected=H264 Encoder MFT` → `[h264-enc] smoke ok
candidate=H264 Encoder MFT` — THE FIX WORKS: the sync-MFT software
encoder is ADOPTED headless as the fallback (pre-fix this candidate
was rejected with `negotiate_failed=80004002`).

**macOS clean re-test at the merged main** (integrator's own, AFTER
the FF merge): host build dir wiped + re-configured from scratch
(`cmake -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo`), full build
`[154/154]`, ctest verbatim `100% tests passed out of 386`
(`Total Test time (real) = 9.65 sec`) — 386 = the baseline the
HI-BOX-NO-VIDEO-FIX entry records for the current main lineage (372
at c02cec25 + 14 portable tests added there; NO-VIDEO-FIX-V2 + this
branch add NO portable tests — the encoder test is WIN32-only);
client `swift build` → `Build complete! (3.19 sec)` (exit 0) +
`swift run RemoteWindowsAppTests` → verbatim `TOTAL: 2515 checks
across 26 suites, 0 failure(s)` (exit 0; the branch touches no client
file — the count carries from the 2026-12-05 baseline). **Win32
encoder test: NOT RUN on macOS by design** (AGENTS.md — never PASS
here).

**Ownership adjudication** (file-level via `git log --follow`; house
rule: file ownership wins over the coarse AGENTS.md table; AGENTS.md
untouched): `win32/video/h264_encoder_mf.cpp` — the AGENTS.md table
assigns `remote-windows-host/win32/` to "H-* module owners" (coarse).
File history: created by `29180ab89701d17fc3be4053e5b10ad4e4b130fe`
(RW-H-012, H-MEDIA, 2026-11-28 — the Media Foundation H.264 encoder
backend behind the IVideoEncoder seam); the substantive recent
lineage is the encoder-FALLBACK line — `dd16804` (H-FOUND, honest
fallback encoder), `80c87d0` (H-FOUND, HI-BOX-NO-VIDEO-FIX Parts 1-2),
`b979d0c` (H-FOUND, HI-BOX-NO-VIDEO-FIX-V2 guard) — and this branch
(`0b43cb3`, H-FOUND) continues that exact line (the sync-MFT fallback
path IS the fallback adoption 80c87d0/b979d0c built).
`tests/win32_h264_encoder_test.cpp` shows the same pattern (created
`29180ab` H-MEDIA; recent touches `dd16804` H-FOUND + `aa54041`
H-MEDIA). **Verdict: in-ownership — the change continues the H-FOUND
encoder-fallback lineage that last touched both files; the H-MEDIA
(RW-H-012) origin is historical. No cross-owner edit, no protocol/wire
surface touched.**

**Final state:** main = `521d9874f0ba635a6da22e339721db4e15c6cc01`
pushed to origin/main (FF; origin/main was
`670f1245c938df12fa4f5cd28462caff1e7702c3`); this merge record is a
docs-only follow-up commit on main. The record + the entry updates
below change NO build input (docs/STATUS.md only — no
.cpp/.hpp/CMakeLists/protocol change), so the runner verification at
the last CODE commit `521d9874f0ba635a6da22e339721db4e15c6cc01`
(quoted above) covers it; no runner re-run for a docs-only delta
(house rule). PC: `C:\rwh\pc-coherence` moved to the final pushed
main head by the integrator (reported in the integration report);
`C:\rwh\build` left as-is (the deploy task rebuilds/packages);
evidence logs left (`C:\rwh\enc_gate_headless.log`,
`enc_gate_interactive.log`, `enc_gate_integ.log`, `mf_probe.cpp`).
Pending: the deploy task (package + replace the running rwh-host.exe
— separate later task) and the live E2E for the current image.

**2026-12-07 — HI-BOX-ENCODER-SYNC-FALLBACK (H-FOUND; branch
`agent/H-FOUND/HI-BOX-ENCODER-SYNC-FALLBACK`, MERGED (FF) @
`521d9874f0ba635a6da22e339721db4e15c6cc01` — INTEGRATION 2026-12-07,
see the integration record above; the Win32 encoder gate is NOT RUN
on macOS — win32_h264_encoder_test is WIN32-only in
tests/CMakeLists.txt and never compiles here — and the PC gate
verification was done by the integrator at the exact branch
head).** Root cause of the encoder gate's deterministic failure on
the target PC (verbatim:
`avc_dx12: negotiate_failed=80004005; qsv: smoke_queue_full; qsv:
smoke_queue_full; h264_other: negotiate_failed=80004002`) PROVEN by
an on-PC minimal Media Foundation probe (`C:\rwh\mf_probe.cpp`,
sha256 `7f26bd0b…`) to be a CODE BUG in win32/video/h264_encoder_mf,
not an OS defect: (1) the in-box software "H264 Encoder MFT"
(mfh264enc.dll, CPU-only) is a SYNC transform —
`QueryInterface(IID_PPV_ARGS(&gen))` for IMFMediaEventGenerator
answers E_NOINTERFACE (0x80004002) even though type negotiation
FULLY succeeds (probe: SetOutputType = SetInputType = S_OK) — and
setupMft unconditionally rejected the candidate on that answer,
discarding a working encoder; the probe then drove the SAME MFT via
the sync path (ProcessInput + ProcessOutput polling, 0xC00D6D72
MF_E_TRANSFORM_NEED_MORE_INPUT = keep polling, 0xC00D36B5
MF_E_NOTACCEPTING = queue-full-cleared-by-drain+retry) and produced
47 output samples / 30574 bytes / a valid Annex-B IDR+SPS+PPS first
access unit — in BOTH session 0 and interactive, with and without
MFStartup; (2) the behavior smoke fed exactly 8 frames but the
software MFT buffers ~18 inputs of lookahead before its FIRST output
(NOTACCEPTING at queue depth ~18 is normal, cleared by drain+retry),
so even with a sync path an 8-frame burst yields zero output. NOT
bugs, left as-is: Microsoft AVC DX12 refuses ALL output-type
negotiation in headless session 0 (even its own raw advertised
template → MF_E_ATTRIBUTENOTFOUND 0xC00D36E6) but works
interactively with host-identical calls — a session-context artifact
of the in-box DX12 MFTs with no working session-0 call pattern to
fix; Intel QSV is genuinely dead at runtime/driver level in BOTH
sessions (the existing smoke rejection is CORRECT).

- **The fix (win32/video/h264_encoder_mf.cpp/.hpp).** (a) setupMft:
  QI(IMFMediaEventGenerator) == E_NOINTERFACE now means "this is a
  SYNC MFT" (new `MftSetup::sync` flag; gen/sink stay NULL) instead
  of rejecting — any OTHER QI failure still rejects with the same
  `negotiate_failed=<hex>` token; START_OF_STREAM is still sent on
  both paths (the probe did). (b) New `pull_one_output_sync()`
  mirrors the probe's VERIFIED drain_sync (S_OK+sample → output;
  0xC00D6D72 → Sleep(10) keep polling; 5 hard results incl.
  S_OK+NO_SAMPLE → give up, probe semantics; internal sentinel
  `kSyncDrainFailed` 0x00E00002, NOT a FAILED() HRESULT — checked
  explicitly, like kNoSample). (c) tryCandidate: sync candidates
  feed 24 frames (async candidates keep the measured 8-frame probe7e
  burst UNCHANGED) with sync drain+retry on NOTACCEPTING, then
  sync-polled output pulls (20 s bound); first-AU IDR+SPS+PPS
  validation and the leak-on-throwaway teardown (Fix 6) are shared.
  (d) Production path: new `sync_mft_` member set at adoption
  (startInner) and cleared by releaseOwned(); pumpUntil gains a sync
  branch (direct ProcessOutput polling → deliverOutput, exception-
  contained like the async pump; never marks dead_ on its own — the
  adoption smoke is the rejection point and the app layer owns stream
  re-establish); requestKeyframe sends COMMAND_FLUSH inline (a sync
  transform processes it synchronously — no DrainComplete event
  exists, so the async 2 s wait would stall for nothing) and applies
  the same state transition the async DrainComplete handler applies
  (input_seqs_.clear(), stream_fresh_=true, wedge-timer restart).
  Candidate preference order is UNCHANGED (hardware DX12/QSV still
  preferred when they work; the software encoder is the fallback).
  COM discipline preserved: the smoke set is still LEAKED (Fix 6),
  stop() still wedge-leaks, no new release sites, all waits
  deadline-bounded. Protocol UNCHANGED (schema 0.2.0; no client-tree
  changes; no new user-facing text).
- **Gates (verified at merge — integrator's own runs at the merged
  main, not the implementer's claims; full verbatim quotes in the
  integration record above).** macOS host: clean wipe + reconfigure +
  build `[154/154]`, ctest verbatim `100% tests passed out of 386`
  (386 = the baseline the HI-BOX-NO-VIDEO-FIX entry records for the
  current main lineage — 372 at c02cec25 + 14 portable tests added
  there; this branch adds NO portable tests). macOS client: `swift
  build` Build complete + `swift run RemoteWindowsAppTests` verbatim
  `TOTAL: 2515 checks across 26 suites, 0 failure(s)` (exit 0).
  **Win32 encoder gate: NOT RUN on macOS** (never reported as PASS
  here). PC verification (integrator, exact head `521d9874...`, own
  clean runner sequence prepare -Sha → clean → build → unit-tests →
  selftest): `RWH status=build_ok`, ctest verbatim `100% tests passed
  out of 438` + `RWH ctest_exit=0` + `RWH status=tests_ok`, `RWH
  selftest_exit=0` + `RWH status=selftest_ok` (`"passed":true`);
  standalone gate re-run headless: 6/6 PASSED with `selected=H264
  Encoder MFT` + `smoke ok` ADOPTED (the expected outcome: MS-AVC
  DX12 rejected headless, QSV rejected `smoke_queue_full` dead,
  software H264 Encoder MFT passes the 24-frame sync smoke and is
  adopted as the fallback).
- **Test-side sync-aware burst — LANDED on this same branch (the
  follow-up the previous entry predicted).** The gate test's own
  feedBurst was 8 frames — below the software MFT's ~18-input
  lookahead; with the sync fallback adopted headless, tests 2/3/4
  (EncodeSyntheticFrames / ReconfigureSizeMidStream /
  OnDemandKeyframe) would have fed 8 accepted frames, seen ZERO
  outputs inside their 30 s waits, and FAILED their bounded-wait
  ASSERTs (isDeadEncoder returns false: accepted==want, not dead, no
  errors). `tests/win32_h264_encoder_test.cpp` now feeds
  encoder-agnostically: `feedBurstUntilOutputs()` feeds the measured
  8-frame probe7e chunks and pump-waits BETWEEN chunks (never inside
  one — pull-while-feeding hard-faults the async MFT) until the
  8-output goal (a DELTA over the sink count, so the reconfigure
  test's shared sink stays exact), a 64-frame cap, or a 150 s bound —
  chunk 1 reproduces the async DX12 healthy mode byte-for-byte; the
  sync MFT's later chunks extend the feed past its ~18-input
  lookahead (encodeFrame's NOTACCEPTING drain+retry keeps its queue
  from overflowing). `isDeadEncoder` keys on the feed's `truncated`
  flag — the SAME decision table as the old accepted==want check.
  Test 4 captures the post-request output index AFTER
  requestKeyframe() and feeds-until-next-output (bounded 24 frames /
  30 s — the sync MFT re-primes its lookahead after the flush; the
  measured MS-AVC flush-wedge skips are preserved verbatim); test 3's
  phase-B bookkeeping is delta-based so phase A's stop() EOS-drain of
  the sync lookahead remainder cannot skew it; test 5's unasserted
  feed uses the same helper (the destructor's bounded EOF+drain now
  also runs on a sync MFT with a pending lookahead remainder — the
  wedge-leak model's intended case). Test 1, test 5 (wait result not
  asserted) and PacedZeroGeometryStartCarriesDetail pass either way.
  All waits bounded; the tests still assert real encoded output (the
  8-output floor + byte-level NAL assertions + 1:1 source_seq), never
  mere absence of death. NOT RUN on macOS (WIN32-only target) — the
  PC gate verification was done by the integrator at the exact branch
  head (integration record above).

**2026-12-06 — HI-BOX-NO-VIDEO-FIX-V2 (H-FOUND; branch
`agent/H-FOUND/HI-BOX-NO-VIDEO-FIX-V2`, LOCAL / UNMERGED —
implementation + macOS tests only; the Windows runner gate, merge and
deploy are the parent pipeline's).** The crash fix for the 2026-12-06
Windows runner gate of HI-BOX-NO-VIDEO-FIX (main @ `80c87d0`): the
build PASSED (all 114 targets — the Win32 code compiles), but the unit
tests DIED — `win32_h264_encoder_test.exe` exits 3 (abort /
std::terminate) with NO gtest verdict (no `[ SKIPPED ]`/`[ FAILED ]`,
no summary, no WER dump) once the all-candidates-failed start path
runs on the dead-encoder PC: every H.264 candidate is rejected
(verbatim runner output — MS-AVC DX12 `negotiate_failed=80004005`,
Intel QSV `smoke_queue_full` ×2 (smoke + cache hit), `H264 Encoder
MFT` `negotiate_failed=80004002`, then
`[h264-enc] start failed detail=avc_dx12: ...; qsv: ...; qsv: ...;
h264_other: ...` and the process dies). MediaE2E.
RealWindowToH264OverMediaChannel died the same way. The behavior smoke
+ candidate broadening worked CORRECTLY (every dead candidate
rejected; start() fails honestly) — pre-fix this machine adopted the
dead QSV (start() returned true → the encode tests GTEST_SKIPped via
isDeadEncoder), so the all-fail cleanup path — never exercised on this
machine before — ran for the first time and crashed. Protocol UNCHANGED
(schema 0.2.0; no client-tree changes; no new user-facing text).

- **The crash window (verified line-by-line against the code at
  `80c87d0`).** Between the last observed log line (`start failed
  detail=...`) and the next expected output, the all-fail path
  executes exactly THREE unguarded COM release sites — the only COM
  releases that EXECUTE in the window without the file's documented
  leak-on-throw discipline (releaseOwned / stop / markMftAbort /
  onEncoderAdopted / pumpUntil are all guarded, precisely because of
  this PC's measured exit-3 family: a COM release against a
  dead/abnormal MFT-related object can throw C++ across the boundary
  or abort the process — exit 3, no WER; measured 2026-11-28 /
  2026-12-01): (1) the activate-object release loop in startInner
  (`for (auto& c : order) c.act->Release();`) — the ONLY unguarded COM
  release sequence common to ALL five failing tests; (2)
  surveyCandidates' per-candidate GetAllocatedString / ActivateObject
  / `t->Release()` / `arr[i]->Release()` — the encode tests run it
  immediately after the failed start, and the MISSING
  `[h264-test] candidate=` lines prove the death is at or before its
  first output; (3) `~MfH264Encoder`'s `d3d_mgr_` / `d3d12_` release —
  inside a NOEXCEPT destructor, where ANY throw is an immediate
  std::terminate (the MediaE2E window: the all-fail path destroys the
  encoder with the D3D12 pair SET — the MS-AVC candidate created it
  and sent it to its MFT via SET_D3D_MANAGER before that MFT failed
  negotiation and was released). setupMft's own failure paths were
  audited line-by-line and are refcount-balanced (the `fail` lambda
  releases attrs+t exactly once; out/in/gen/sink released on every
  path) — NOT the crash source. gtest (catch_exceptions=true, vendored
  copy verified) catches C++ AND non-C++ SEH exceptions in test bodies
  and prints a verdict — so the silent exit-3 death is an abort gtest
  cannot catch: a noexcept-context terminate, an exception during
  unwinding, a CRT abort (invalid parameter / pure virtual call /
  heap), or a fault on a non-test thread.
- **The fix (win32/video/h264_encoder_mf.cpp, +86/−23).** All three
  sites now carry the file's leak-on-throw discipline: every COM
  release in the window is wrapped in try/catch(...); on a throw the
  handle is leaked (bounded: one activate object per candidate per
  start / one COM set per survey / one device pair per never-started
  encoder) and nulled (no double release), and the remaining candidates
  / the failure path continue. surveyCandidates reports a faulting
  candidate with the `survey_exception` token instead of dying (a
  diagnostic must never take the process down). start()'s all-fail
  path now returns false cleanly in ANY session context for every
  catchable abort mechanism in the window. The behavior smoke, the
  candidate broadening, the honest-failure design and BOTH measured
  smoke-leak constraints (EOS-before-release; leaked smoke instances
  via the process-scoped cache) are UNCHANGED.
- **Residual risk (cannot be resolved by code reading — watch for it
  on Windows).** If the exit-3 death is an UNcatchable MF-internal
  fault — a hard AV / heap corruption inside the leaked dead-QSV smoke
  MFT's async worker thread (the one new long-lived thread the smoke
  creates; an uncaught fault on a non-test thread terminates the
  process with no gtest verdict), or a pure virtual call on a
  corrupted vtable — no client-side guard can catch it. The guards
  eliminate every CATCHABLE mechanism in the window; if the runner
  still dies, the next step is live instrumentation on the PC (WER
  LocalDumps / COM tracing around the all-fail path), not more code
  reading. The documented environment remedy (full power-cycle reboot
  to restore the MFT-activation state) remains a pending USER action
  (2026-12-04 entry).
- **Verification.** macOS: cmake --build + ctest at the branch head —
  see the integration record for the exact count (the Win32 encoder
  target is NOT RUN on macOS by design — AGENTS.md; green mac ctest is
  necessary-but-not-sufficient here; the Win32 compile + the verdict
  are the Windows gate). Windows runner: PENDING (parent gate —
  `win32_h264_encoder_test.exe` must print a normal gtest verdict with
  the encode tests GTEST_SKIPping their "no in-box H.264 encoder MFT
  produces output" reason and exit 0).

**2026-12-06 — HI-BOX-NO-VIDEO-FIX (H-FOUND + H-MEDIA coordinated;
branch `agent/H-FOUND/HI-BOX-NO-VIDEO-FIX`, LOCAL / UNMERGED —
implementation + macOS tests only; the Windows compile gate, merge,
deploy and live E2E are the parent pipeline's).** The host-side fix
for the "no video" defect (2026-12-06 read-only DIAG — three proven
failures). Protocol UNCHANGED (schema 0.2.0; canonical sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
re-verified at the branch head); no client-tree changes; no new
user-facing UI text (host-side structured log events only — window
identity + short tokens, never window contents).

- **Part 1 — window correlation/geometry (the primary "no video"
  cause).** A window first sighted hidden/unsized is tracked 0x0
  (`MakeFullInfo` publishes client-area geometry ONLY for a non-empty
  rect); the anchor heuristic requires a non-zero client area AT FIRST
  SIGHT; geometry arriving later never re-triggered correlation; and
  `setSessionAnchor()` had ZERO production callers — such a window
  stayed uncorrelated, unannounced and unstarted forever (the
  UGREEN-NAS pattern). Fixes: (1) the launch flow now calls the new
  `WindowRegistry::anchorSessionPrimaryWindow()` — the deterministic
  path the registry comment names — for each freshly-eligible session
  once its primary window has geometry; `registerSession`
  re-registration is non-destructive (keeps the anchor + members — a
  wipe would allow double-Main); (2) the registry re-correlates on
  the 0 → non-zero geometry transition (`mergeInto` + the
  reconcile-scan path; idempotent — the Reannounce carries the
  session to the wire); (3) the registry-driven start result
  (AutoStart/Recreate) is no longer DISCARDED — it rides the new
  `IEncodedFrameConsumer::onAutoStartResult` hook (app layer logs
  `capture.autostart_ok` INFO / `capture.autostart_failed` WARN +
  typed token); (4) minimal success telemetry: `capture.share_ok`
  INFO (first share only) + `window.announced` INFO (first announce
  only) — "never tracked" vs "tracked-but-uncorrelated" vs
  "running-but-silent" are now distinguishable in host.log.
- **Part 2 — H.264 encoder resilience/observability (CODE side only;
  the dead AVC-DX12/QSV machine state is the documented post-reboot
  anomaly — its remedy may be a PC reboot, a human/parent decision,
  NOT attempted here).** Fixes: (5) the candidate filter keeps EVERY
  enumerated H.264 encoder MFT except the measured-fatal NVIDIA one
  (pure rules in the new `core/encoder_candidates.hpp` — portable,
  tested); "H264 Encoder MFT" (the DIAG's third activatable
  candidate) is now reachable as an additional fallback; the MS-AVC-
  first / QSV-second preference order is UNCHANGED. (6) The throwaway
  behavior smoke (`tryCandidate` — previously DEAD CODE, never
  called) is RE-WIRED for every candidate except "Microsoft AVC
  DX12" (the measured first-instance constraint): a candidate that
  starts S_OK but produces no output (the measured dead-QSV state:
  ~2-3 frames then MEError status 0) is REJECTED instead of adopted,
  the next fallback is tried, and if NONE produces output start()
  fails honestly — the session never looks "running" at ~0 fps. The
  smoke instance is LEAKED, never released (the measured
  second-instance fault requires a previously RELEASED predecessor;
  one leaked set per candidate per process via the process-scoped
  smoke cache — the stop() wedge-leak model). (7) The adoption is
  reported through the sink chain (new `onEncoderAdopted` hook →
  `capture.encoder_selected` INFO: window + encoder name +
  rejected-candidates detail) — pre-fix the selection was stderr-only
  and host.log could not say WHICH encoder a session adopted or why.
- **Tests (macOS, at the branch head):** 14 new portable tests —
  4 registry-level (geometry-arrival re-correlation on the event +
  scan paths; `anchorSessionPrimaryWindow` claim / idempotence /
  no-candidate; non-destructive re-registration), 4 pipeline-level
  (geometry arrival → correlated → announced → started; AutoStart
  failure + success surface via the sink; the encoder-adoption sink
  chain), 6 pure candidate-rule tests (`EncoderCandidates`). Full
  mac suite: **386/386** ctest (the suite at the base SHA
  `c02cec25` was 372). **NOT RUN on macOS (Win32-only; compile +
  behavior gates on the Windows runner):** `win32_h264_encoder_test`
  (the MF encoder), `AppController.cpp` + `PacedMfH264Encoder.hpp`
  (`rwh-host` is WIN32-only), Win32WindowSource, the WGC source, the
  named pipe.

**2026-12-05 session — the 7 merges on main (each: branch head →
integration record):**

| # | Task (role) | Branch head (code + entry) | Integration record |
|---|---|---|---|
| 1 | HI-BOX-ENC-FIX (H-MEDIA) — D3D12/encoder start-failure diagnostics (per-call HRESULT), candidate fallback (AVC DX12 → QSV), file-log detail, started-but-dead encoder honesty | `6e7fef44b4e60165379f99c3c4e121d43d64c4ef` | `b8d64398507f46844d7ba8749c9d1a03c3f3ca9c` |
| 2 | FR-12 CONTRACT — protocol schema 0.1.0 → 0.2.0 (`close_app`/`close_app_result`, kinds 29/30), snapshot synced | `b4a22a48e08c3518024e48f0dd3086732cf5b95a` | `193263b843ac3073d092cb9035a709af31f15d4b` |
| 3 | FR-12 HOST (H-APPS) — `core/app_close_service`, graceful `WM_CLOSE`, launch-registry scoped, `IProcessWaiter` | `255b06ae73a75a9f8ae9818270226fd2b87e75d5` | `e8ffff474504927755d28848478db7cce7188d3a` |
| 4 | FR-12 CLIENT (C-APPS) — `AppCloseModel`, Close column (2nd column), shared vectors (client tree) | `413ab9eee26056813a13344682aa603ac69c4f26` | `723d410f11bdb961111633ddb653bd50adf70099` |
| 5 | DOCS — favorites + shutdown user-confirmation docs (live E2E 2026-12-04/05) | `02249801ae410ad8d734856cde14915c8e52f340` | `33c5bf430d2a7dbae73aa3111af7ce8ffb4315e1` |
| 6 | SLEEP FIX (H-POWER) — first-power-request wrong denial (privilege checker misread the PRE-call state); portable `core/power_privilege_decision.hpp` + 7 tests | `e04ff2ce6b3d50756477520694524f9d32650251` | `e5c6cf36fd532918b91b40d591bb3298a85d7ee9` |
| 7 | HI-BOX CLIENT FIXES (C-WINDOWS) — close-button teardown-on-ok for MAIN video windows (idempotent); `.resizable` + contentMinSize 560×240 + wrapping fps/resize hints (client tree) | `a14328390c269df04db71ac6252581fe6a50c905` (code; branch head `12e196a2e94fb9d19ce3e34941b0717d56ec4e82`) | `7ce7ffcb00c8a6b452fe59418b785b991113e98b` (= current main) |

Every SHA in the table resolves via
`git rev-parse --verify <sha>^{commit}` at main.

**Final verified baselines (this session):**
- macOS-portable core: **362/362** ctest (verified at
  `e04ff2ce6b3d50756477520694524f9d32650251`; every commit on top is
  docs-only and touches no host file, so the baseline carries to main
  without a re-run).
- Windows runner (DESKTOP-PC) at
  `e04ff2ce6b3d50756477520694524f9d32650251`: `RWH status=build_ok`,
  ctest **409 reported / 402 executed** (the 7 = by-design session-0
  live-capture skips) / `RWH status=tests_ok`, `RWH selftest_exit=0` /
  `RWH status=selftest_ok`.
- macOS Client (at `a14328390c269df04db71ac6252581fe6a50c905`,
  docs-only `7ce7ffcb00c8a6b452fe59418b785b991113e98b` on top):
  **2515/2515** checks (26 suites) + full clean `swift build -c
  release` exit 0 (client tree — cited from the client STATUS entry).

**Protocol: schema 0.2.0** (v0.1.0 → v0.2.0 at merge #2 — FR-12
`close_app`/`close_app_result`, kinds 29/30, additive only). Canonical
sha256 (host canonical + client pinned snapshot byte-identical,
re-verified 2026-12-05 at main):
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`.
Golden vectors: the 25-vector bundle (16 valid + 9 invalid top-level
envelope vectors) exercised by the host golden-vector suite
(`ProtocolJson.TestVectorsDirectory`), plus 2 media vectors in
`test-vectors/media/`; the client snapshot `shasum -a 256 -c
SHA256SUMS` → 30/30 OK.

**Feature state (current):**
- **close-app (FR-12) — graceful-only semantics.** Paired
  `close_app` → the host posts a normal `WM_CLOSE` to the main window
  of an app IT launched + tracks — launch-registry scoped (`app_id` +
  optional `application_session_id`; never a pid/hwnd/path/command —
  no arbitrary remote command execution). The app decides how to quit
  (its unsaved-data dialog stays AT THE PC). **NO force-terminate**
  (no `TerminateProcess` on the close path; force is a documented
  future extension, not in v1). Unpaired → `not_paired`, NOTHING
  executes. Error codes: `not_found` / `not_running` /
  `close_refused` / `close_failed`; success = `ok=true` + empty
  `error_code`; the existing `app_status` CLOSED sweep (heartbeat
  piggyback) remains the "app is gone" signal.
- **Sleep fix (FR-08 first-call denial).** The privilege decision no
  longer misreads the PRE-call AdjustTokenPrivileges state: a token
  holding SeShutdownPrivilege with it DISABLED (normal pre-first-use)
  passes on the FIRST request (regression: the 2026-12-04
  `privilege_denied` on first call). Live-verified on the Windows
  runner: `Win32PowerSmoke.FirstCallNotWronglyDenied` = Passed (real
  token, NOT skipped) at `e04ff2ce6b3d50756477520694524f9d32650251`.
  The client-driven live re-run is PENDING (re-run step (g)8).
- **Close button (MAIN video window).** The client tears down the
  MAIN presentation on `stop_streaming` ok (idempotent against a late
  `window_remove`); the host contract for MAIN windows is
  stop-streaming-only BY DESIGN (the app keeps running on the PC) —
  distinct from the FR-12 catalog Close column.
- **Resizable client window + wrapping hints** (client tree):
  `.resizable` + contentMinSize 560×240; the fps/resize hint labels
  wrap within the column instead of dragging the window wide.
- **Favorites** (client-local, per host; user-verified 2026-12-05).
- **Shutdown.** `InitiateSystemShutdownExW` (no force, no reboot,
  planned reason) — a **10-SECOND CANCELABLE DIALOG** appears at the
  PC console; it must NOT be cancelled for the shutdown to complete.
  Paired + privileged only; typed denial `privilege_denied`; the
  session.power audit line records the request (stable fields only).

**Staged artifacts (packaged 2026-12-05, self-verified):**
- **Windows host exe (THIS image):**
  `C:\rwh\release\e04ff2ce6b3d50756477520694524f9d32650251\rwh-host.exe`,
  sha256 `d3c81209c23641b737881ed313c89d06deae61c66040ced000a3fbebfbe902a3`
  (3,149,824 bytes; the runner-verified `e04ff2ce6b3d50756477520694524f9d32650251`
  build — the runner's `package` stages `C:\rwh\build\rwh-host.exe` +
  4 checkout docs, no rebuild; re-verified on the PC 2026-12-05 via
  `Get-FileHash`). Staged doc copies (Windows CRLF — differ from the
  Mac-tree hashes, expected; the repo tree is authoritative):
  `README.md` sha256
  `29088ef8d50dd7553a3cb99380d8b04b89bab8998c7be3501411068f85ec9dbf`,
  `RELEASE_NOTES.md` sha256
  `b5c72090dc28ee927596cde5c379fb6d784f5836d497558676c07273dc3f8dfc`,
  `SECURITY.md` sha256
  `4bcf739ca7790215f4d46e03e430143057efe39a28891e6395996a21ada3dbcf`,
  `TROUBLESHOOTING.md` sha256
  `3dac1ba85f52271e7b846bdbef2c39ca3620c310404a7efb2bd7d7c29b4c76f6`.
- **macOS client:**
  `remote-windows-client/dist/RemoteWindows.app` (release, ad-hoc
  signed, codesign verify clean), rebuilt from main
  `7ce7ffcb00c8a6b452fe59418b785b991113e98b`; STABLE identifier = inner
  binary `Contents/MacOS/RemoteWindowsApp` sha256
  `c2688605e59f9be7693f3a6bbb169efd87d9324f15ee7ca73e7c57377a45c24e`;
  zip `RemoteWindows-7ce7ffcb00c8a6b452fe59418b785b991113e98b.app.zip`
  sha256
  `0fb6d5ac24984a3a203398469febb6f8efc732c5ecebafdba558953ea5a5ec42`
  (NOT byte-reproducible across re-archives — embedded mtime; the
  inner-binary hash is canonical).

**LIVE E2E: PENDING (queued, NOT verified).** The re-run procedure is
in `USER-ACTIONS.md` (repo root) — single source of truth: PHYSICAL
power-cycle FIRST (D3D12 recovery — soft power-off does not restore
it; no WoL), console launch of the staged exe, firewall, WGC (MAY
prompt), pairing from the PC tray, then the E2E checklist (video on
UGREEN NAS / NVIDIA App / Clash Verge, close button, close-app,
resizable window, favorites, sleep LAST, shutdown with the 10 s
cancelable dialog — DO NOT cancel), PC ends OFF. Until it runs: no
live video / close button / close-app / sleep / shutdown behavior is
claimed live-verified (evidence on hand: unit + runner as above;
runner smoke test live-verified the sleep fix on real Windows).

**INTEGRATION (2026-12-05) — docs-only re-verification at the exact
merged HEAD `0e4193ee78a6a0ac148774f8565a05ecd59a0e69` (clean tree,
`git rev-parse` verified; no suites run — docs-only, baselines quoted
from the records above):**
- Scope: `git diff --name-only main..HEAD` (pre-merge main → head) =
  exactly `USER-ACTIONS.md`, `remote-windows-client/docs/STATUS.md`,
  `remote-windows-host/docs/STATUS.md`,
  `remote-windows-host/docs/TROUBLESHOOTING.md` — 4 docs files,
  +632/-230, zero source files.
- Protocol sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  byte-identical in BOTH trees at the HEAD (`shasum -a 256` on the
  canonical + the client pinned snapshot).
- Client pinned snapshot: `shasum -a 256 -c SHA256SUMS` → **30/30 OK**.
- Live PC re-check (ssh, 2026-12-05): `Test-Path` on the staged exe →
  `True`; `Get-FileHash C:\rwh\release\e04ff2ce6b3d50756477520694524f9d32650251\rwh-host.exe -Algorithm SHA256` →
  `D3C81209C23641B737881ED313C89D06DEAE61C66040CED000A3FBEBFBE902A3`
  (3,149,824 bytes); `Get-Process rwh-host` → NOT RUNNING; the 4
  staged doc hashes re-verified verbatim (`README.md
  29088EF8D50DD7553A3CB99380D8B04B89BAB8998C7BE3501411068F85EC9DBF`,
  `RELEASE_NOTES.md B5C72090DC28EE927596CDE5C379FB6D784F5836D497558676C07273DC3F8DFC`,
  `SECURITY.md 4BCF739CA7790215F4D46E03E430143057EFE39A28891E6395996A21ADA3DBCF`,
  `TROUBLESHOOTING.md 3DAC1BA85F52271E7B846BDBEF2C39CA3620C310404A7EFB2BD7D7C29B4C76F6`);
  the staged `TROUBLESHOOTING.md` predates this branch's new §9 (zero
  `## 9.` matches — it will be re-staged by the next runner
  `package`); the PC checkout is detached at
  `e04ff2ce6b3d50756477520694524f9d32650251`.
- Smoke-test evidence audit: runner log
  (`C:\rwh\build\Testing\Temporary\LastTest.log`, run Dec 05 12:26 at
  the e04ff2ce checkout) — `393/409 Testing:
  Win32PowerSmoke.FirstCallNotWronglyDenied` … `[       OK ]
  Win32PowerSmoke.FirstCallNotWronglyDenied (0 ms)`: Passed on the
  real token, NOT skipped (0 `[  SKIPPED  ]` lines in the log). NO
  `action="sleep"` line exists in it — the smoke test performs only
  the real privilege check (test source audited: no
  SetSuspendState / InitiateSystemShutdown / ELECTIVE call in
  `tests/win32_power_smoke_test.cpp`), so the client-driven sleep E2E
  stays PENDING (re-run step (g)8).
- Ownership adjudication (file-level via `git log --follow`; house
  rule: file ownership wins over the AGENTS.md directory table): all
  4 files are docs — recent writers are docs/integration-role commits
  (USER-ACTIONS.md: `33c5bf430d2a7dbae73aa3111af7ce8ffb4315e1` /
  `02249801ae410ad8d734856cde14915c8e52f340`; host + client
  `docs/STATUS.md`: dated module entries + integration records;
  `docs/TROUBLESHOOTING.md`: `0a5880c` closeout integration,
  `14a58c8` release docs). No code-owner paths touched (zero source
  files). **Verdict: in-ownership; no cross-owner edits.**
- **NEXT ACTION (human-gated):** the re-run procedure in
  `USER-ACTIONS.md` is the SINGLE SOURCE OF TRUTH — the human
  power-cycle + console launch is the next action, after which the
  agent E2E (cua-driver + screen vision) executes the checklist and
  records results here.

---

Last updated: 2026-12-06 (HI-BOX-PAIRING-CODE-QUERY — H-FOUND — branch
`agent/H-FOUND/HI-BOX-PAIRING-CODE-QUERY`, base main @
`d29f730eb8dc25c0cf70cd3c7f3d44152e1cd4ad` — PENDING integration. Adds a
secure LOCALHOST-ONLY way for a local caller on the PC to retrieve the
host's CURRENT pairing code: a machine-wide named pipe served by the
running GUI host + `rwh-host --get-pairing-code` (pure query-and-exit,
prints ONLY the 6-digit code to stdout). Purpose: the coordinating agent
(over SSH on the PC) can fetch the live pairing code to drive automated
E2E pairing — replacing the human "read the code off the tray MessageBox"
relay. Explicitly user-approved feature.)

**WHY A NAMED PIPE (task requirement 1).** `\\.\pipe\rwh-pairing-code`
— the leading "." puts it in the GLOBAL namespace, so it is visible to
every session (session-0 services, non-interactive SSH). A named pipe is
inherently local: no TCP port, no firewall surface, no 0.0.0.0 bind. A
127.0.0.1 TCP listener was the fallback; the pipe was preferred (no port
at all). Created with NULL security attributes → the process token's
default SD (creator owner + SYSTEM + Administrators); other local
standard users are denied.

**SERVER (runGui).** `Win32PairingCodePipeServer`
(app/Win32PairingCodePipe.hpp/.cpp, WIN32-only) starts AFTER
`server.start` succeeds, is stopped FIRST in teardown (its worker's
provider reads `handler.pairing_` — joined while the handler is alive).
One worker thread; ONE persistent pipe instance reset between clients
with DisconnectNamedPipe (the pipe NAME never disappears mid-life).
`FILE_FLAG_FIRST_PIPE_INSTANCE` → a second host instance fails cleanly
instead of shadowing. The code provider is
`SignalingSessionHandler::rotateOrCurrentCode` — the SAME path the tray's
"Show pairing code..." uses — so a query never weakens the pairing
security (300 s TTL, single-use consume, SourceIpPolicy untouched) and
mints a fresh epoch only when none is active (mirrors SessionAuth.cpp:605).
Every wait is bounded or stop-interruptible (silent client 5 s, answer
write 2 s, drain 1 s); a query can never hang the host. A pipe that
cannot be created is logged and the host keeps serving (degraded, like
the tray icon). Log events (`host.pairing_code_pipe`,
`host.pairing_code_pipe_failed`) carry NO code material.

**CLIENT (`--get-pairing-code`).** `AppController::runGetPairingCode` is
pure query-and-exit: NEVER starts the tray/signaling/media server, never
initializes the logger. Bounded connect (one ERROR_PIPE_BUSY retry),
sends the exact request token, bounded read (CLI can never hang),
validates the wire format, prints ONLY the code to stdout, exit 0.
Host not running / no answer / bad format → secret-free stderr reason,
exit 3. Exit codes: 0 = code printed, 1 = selftest failure, 2 = usage,
3 = query failure.

**SECRET POLICY (AGENTS rule 9 — explicit confirmation).** The code is
secret material. It travels over the pipe to the querying process's
STDOUT ONLY. It is NEVER logged (no new log field anywhere carries code
material), NEVER written to a file, NEVER persisted. Garbage requests
get NO answer and NO mint (the provider is not called), so a stray or
probing connect can never read or rotate the code. The provider's return
value is validated ("the code and nothing else") before it goes on the
wire, and the client validates again before printing. The portable logic
(app/PairingCodeQuery.hpp/.cpp) contains no logging whatsoever.

**FILES.** NEW app/PairingCodeQuery.hpp/.cpp (portable request/response
logic — unit-testable on any host); NEW app/Win32PairingCodePipe.hpp/.cpp
(WIN32 named-pipe server + client); app/main.cpp (`--get-pairing-code`
flag + usage); app/AppController.hpp/.cpp (Options.get_pairing_code,
runGetPairingCode, runGui pipe start/stop); CMakeLists.txt (rwh-host
sources); tests/CMakeLists.txt + NEW tests/pairing_code_query_test.cpp
(portable) + NEW tests/win32_pairing_code_pipe_test.cpp (WIN32-only).

**TESTS.** Portable (RAN on macOS, 2026-12-06): `pairing_code_query_test`
— 5 tests, ALL PASS: exact-match contract, garbage-gets-no-answer-
and-no-mint, malformed-provider-value defense, wire-format validation,
and an E2E over the REAL SignalingSessionHandler + loopback channel
(query → active code; client pairs with it → consumed; garbage → no
answer; next query MINTS a fresh epoch; a second client pairs with the
minted code). Full portable ctest: `100% tests passed out of 372`
(baseline 367 + 5 new; unchanged elsewhere). Win32 pipe transport
(app/Win32PairingCodePipe.cpp + win32_pairing_code_pipe_test):
**NOT RUN on macOS by design** (named pipes do not compile there) —
NOT RUN, never PASS; the Windows runner (DESKTOP-PC) is the compile+run
gate at integration. The transport test is hermetic: TEST pipe name
(never the production pipe), fake code provider, bounded waits, no host
process touched. Tests never print live codes (boolean-form assertions
even on failure).

**Ownership verdict.** Touched host paths — app/ (H-FOUND shell),
tests/, CMakeLists.txt, docs/STATUS.md — within file-level ownership
for host app/infrastructure. No cross-owner edits (core/, network/,
win32/, protocol/, client tree untouched); no AGENTS.md change; no
protocol/snapshot/test-vector changes. **Verdict: in-ownership; no
cross-owner edits.**

**NEXT ACTION (parent-gated).** Integrate the branch; the Windows runner
compile-gates app/Win32PairingCodePipe.cpp + win32_pairing_code_pipe_test;
then the live E2E can use `rwh-host --get-pairing-code` over SSH instead
of the tray MessageBox relay.

---

Last updated: 2026-12-06 (HI-BOX-WGC-THREAD-FIX — H-MEDIA — branch
`agent/H-MEDIA/HI-BOX-WGC-THREAD-FIX`, base main @
`694b8f182a08f68a824539c761f1cea20fcde26f` (== origin/main at branch
time; clean tree) — PENDING integration. Root cause of the rwh-host
0xc0000409 capture crash FOUND and FIXED — VERDICT: OURS (fixable),
code-level proof: the WGC capture worker destroyed its own joinable
`std::thread` member from inside the worker thread (std::terminate =>
abort => __fastfail => 0xc0000409 in ucrtbase.dll) a few seconds
after the client launches a remote app and the host starts WGC video
capture. Windows page heap was enabled and stayed clean (no
0xC0000005) — a LOGIC bug, not memory corruption.

**THE BUG (deterministic on 3 reachable paths).**
`win32/capture/WgcCaptureSource.cpp`: `struct Surface` has TWO
`std::thread` members — `cadence` and `worker` (the LAST data member,
so `~Surface` destroys it FIRST). The `worker` thread runs
`surfaceWorker(Surface&)`, whose tail held a "self-erase" block: if
the surface was still the live `impl_->surfaces` entry, the worker
erased ITSELF from the map — running `~Surface()` ON THE WORKER
THREAD. `~Surface` then destroys `worker` while it still holds the
handle of the currently-running, never-joined thread = JOINABLE =>
`std::thread::~thread()` on a joinable thread => `std::terminate()`
([thread.thread.dest]; MSVC conforms) => abort => __fastfail =>
0xc0000409. Reachable deterministically on: (1) WGC start failure
(the worker tears down and self-erases while `startSurface` is still
blocked on `start_cv`); (2) start timeout (10 s — the worker's
self-erase fires before `startSurface`'s erase-after-join); (3)
mid-frame handler exception (the catch sets `stopping`, the worker
wakes, tears down, self-erases). In all three the surface is still
mapped when the worker reaches the self-erase.

**THE FIX (2 changes, `win32/capture/WgcCaptureSource.cpp` only).**
PART 1 (PRIMARY — kills the crash): the self-erase block at the tail
of `surfaceWorker` is REMOVED. The worker NEVER destroys its own
joinable thread object; `~Surface` now runs exclusively on safe
(non-worker) threads via the existing reclaim paths, which all move
the surface OUT of `impl_->surfaces` BEFORE join + delete. PART 2
(COMPANION — restores error visibility + reclaim): the frame
handler's catch sets `stopping` BEFORE calling `reportOnce`, whose
clean-stop guard (`stopping && start_done`) then MISFIRED and
SWALLOWED the real SourceClosed — the manager was never notified
(silent zero-video; with the self-erase gone, an unreclaimed
surface). NEW `Surface::error_stopping` flag: the handler catch sets
it and the guard now suppresses ONLY a genuinely clean external stop
(`stopping && start_done && !error_stopping`). Clean-stop suppression
for genuine external stops is UNCHANGED. Design choice: a distinct
flag, NOT reordering (calling `reportOnce` before setting
`stopping`), because `reportOnce` can SYNCHRONOUSLY DESTROY the
Surface — `onSourceError` -> `startSession` -> `startSurface`
retirement moves the old surface out, joins its worker, and deletes
it ON THE CALLER (frame-handler) THREAD (`startSession` calls
`startSurface` synchronously, outside the manager lock). Reordering
would leave the catch block touching a freed `s` (use-after-free).
`reportOnce` as the LAST access to `s` is the invariant the
null-frame-threshold path (`reportOnce`, then `return`) already
relies on; the catch now matches it.

**PATH-BY-PATH RECLAIM VERIFICATION (every Surface destruction/
retirement path).** (1) `startSurface` retirement of a previous
surface: moved out + erased under the map lock; `retired->worker.
join()` on the startSurface thread; `~Surface` there — `worker`
post-join is non-joinable; `cadence` was joined FIRST by the
worker's teardown (`if (s.cadence.joinable()) s.cadence.join();`) =>
SAFE. (2) `startSurface` failure path: requestStop + join, THEN
erase => post-join `~thread` non-joinable => SAFE. (3)
`startSurface` timeout path: requestStop + join + erase => SAFE.
(4) `stopSurface`: move-out + erase under the lock; requestStop +
join + delete on the caller thread => SAFE. (5) `~WgcCaptureSource`:
all surfaces moved out + map cleared under the lock; joins after =>
SAFE (see RESIDUAL for a pre-existing latent defect there — NOT
introduced and NOT fixed here). (6) Mid-frame handler error:
reportOnce (error_stopping) => manager notified => bounded
recreation retires the old surface via path (1); if recreation is
unavailable the surface stays mapped with an exited worker and is
reclaimed later by stopSurface/unshare/destructor (join of an
exited thread returns immediately) => NO LEAK, NO terminate. No
path destroys a joinable thread from inside the worker thread; no
path leaks the Surface.

**RESIDUAL (pre-existing, observed during the audit, NOT fixed —
out of scope of the minimal-diff mandate).** `~WgcCaptureSource`
moves each map entry out (`victims.push_back(std::move(s))`) and
THEN calls `s->requestStop()` on the moved-from (null) unique_ptr —
a latent null-dereference IF the destructor ever runs with a
non-empty surface map. Latent in practice: in `AppController` the
manager is destroyed BEFORE the source (reverse declaration order)
and `~CaptureSessionManager` unshares every session (`unshareWindow`
=> `stopSurface`), draining the adapter map first — the loop body is
not reached in normal teardown. Recommended one-line follow-up:
call `requestStop()` BEFORE the move (or `victims.back()->
requestStop()`).

**Tests.** `win32/capture/WgcCaptureSource.cpp` is Win32-only
(Windows.Graphics.Capture; `rwh_win32_capture` is `if(WIN32)`-gated)
— NOT compile-verified on macOS (AGENTS.md); **NOT RUN** here, never
PASS. The Windows runner (DESKTOP-PC) is the compile gate at
integration; the behavioral gate is the live E2E re-run (the
0xc0000409 must be GONE when the client launches a remote app and
the host captures). No Win32 test is faked on macOS.

**Baselines.** macOS host tree `cmake --build remote-windows-host/
build -j` clean; ctest verbatim `100% tests passed out of 367` —
the portable baseline is UNCHANGED (this branch touches no portable
code; the win32 capture target is not built on macOS). Windows
runner: **NOT RUN** at this head (gated to the runner; recorded NOT
RUN, never PASS).

**Ownership verdict.** Touched host path —
`win32/capture/WgcCaptureSource.cpp` (H-MEDIA / the capture owner
per `git log --follow`) — is within file-level ownership. No
cross-owner edits (manager/core untouched); AGENTS.md NOT edited;
no client-tree / protocol / snapshot / test-vector / USER-ACTIONS.md
changes. **Verdict: in-ownership; no cross-owner edits.**

---

Last updated: 2026-12-06 (HI-BOX-ENCODE-CRASH-FIX-V2 integration —
INTEGRATION — MERGED (FF) @ `f849cbe3be1496c32ca59c08b5a7cb22a457fd74`:
main fast-forwarded from `7eb11f2a19a41754838bea6dd5e74c1b6361cc47`
to `f849cbe3be1496c32ca59c08b5a7cb22a457fd74` and pushed to origin/main
— exact (merge-base == pre-merge main; zero conflicts; host-tree only,
5 files, +352/-43: core/nv12_convert.hpp NEW,
tests/nv12_convert_test.cpp NEW, tests/CMakeLists.txt,
win32/video/h264_encoder_mf.cpp, docs/STATUS.md; no
protocol/snapshot/client-tree/test-vector/AGENTS.md/USER-ACTIONS.md
edits). The branch was already based on main's pre-merge head, so the
merge was a pure fast-forward. Independent integration re-verify at the
EXACT merged code head `f849cbe3be1496c32ca59c08b5a7cb22a457fd74`
(clean worktree; re-verified, not trusted from the branch's own claims):

**BUG-PROOF gate — all three legs independently confirmed by the
integrator (the critical gate: v1 @ 9b8cca4d was hypothesis-driven and
MISSED the write site; v2 is proof-driven).** LEG 1 (ASAN): the
integrator re-extracted the pre-fix `bgra_to_nv12` VERBATIM from
`7eb11f2a19a41754838bea6dd5e74c1b6361cc47`
(win32/video/h264_encoder_mf.cpp) and re-ran `-fsanitize=address`:
`heap-buffer-overflow ... WRITE of size 1` at the chroma write for ODD
geometry — 321x200, 320x201, 321x201, 1367x769, and the dump-proven
937x661 (fault address 0 bytes past a 929,035-byte region =
937*661*3/2); EVEN geometry (1920x1080, 640x480, 936x660) passes clean;
the FIXED `core::bgra_to_nv12` is ASAN-clean on ALL eight geometries
(937x661 fixed size 929,835 = 619,357 + 310,478). LEG 2 (dump
forensics, accepted from the on-record round-2 DIAG hand-parse; geometry
re-verified here): the crashing capture-worker (tid 9828) in
rwh-host.exe.18772.dmp holds a CapturedFrame width=937 (0x3a9),
height=661 (0x295) — BOTH ODD — Bgra8, pixels vector exactly 2,477,428
bytes = 937*661*4; exception 0xC0000374 at ntdll+0x112FC5 (detection
site, NOT the write site — deferred detection is why v1 missed). LEG 3
(arithmetic, recomputed independently): 937x661 pre-fix alloc 929,035;
Y plane 619,357; chroma space 309,678; chroma writes
ceil(937/2)*ceil(661/2)*2 = 469*331*2 = 310,478 => **800 bytes past the
end per frame**; fix alloc 937*661 + 310,478 = 929,835 fits exactly;
EVEN geometry (936x660, 1920x1080, 640x480) old == new — byte-identical
no-op. The conversion logic in the new header is VERBATIM-IDENTICAL to
the pre-fix code (programmatically verified: identical modulo the
`inline` keyword and the sizing line); exactly ONE caller existed at
base (the win32 encodeFrame site) — no missed callers.

**macOS host tree:** `cmake --build remote-windows-host/build -j` clean
(`ninja: no work to do` — artifacts in sync at the head); ctest verbatim
`100% tests passed out of 367` — run TWICE (367 = 364 pre-branch
baseline + 3 new Nv12Convert cases: EvenGeometryBufferSizeUnchanged,
OddGeometryBufferSizeFitsChromaWrites incl. the dump-proven 937x661,
CrashGeometryConversionCompletesInRange); all three PASS on macOS
(#342-#344), zero skips in either run. git status clean at the head.

**Windows runner at the merged code head** (DESKTOP-PC;
`C:\rwh\pc-coherence` checkout moved from 9b8cca4d to the merged head by
`prepare -Sha f849cbe3be1496c32ca59c08b5a7cb22a457fd74`; `package` NOT
run — re-staging is a separate later step; `clean` NOT run; rwh-host
left STOPPED, the UGREEN NAS orphaned processes untouched). FIRST MSVC
compile of the new code: `tests\CMakeFiles\nv12_convert_test.dir\
nv12_convert_test.cpp.obj` [1/8] + `CMakeFiles\rwh_win32_video.dir\
win32\video\h264_encoder_mf.cpp.obj` [3/8]; all 8 targets linked incl.
rwh-host.exe. Key lines verbatim:
- prepare: `RWH status=prepared` + `RWH
  sha=f849cbe3be1496c32ca59c08b5a7cb22a457fd74`
- build: `RWH sha=f849cbe3be1496c32ca59c08b5a7cb22a457fd74` + `RWH
  status=build_ok`
- unit-tests: `100% tests passed out of 415` + `RWH ctest_exit=0` +
  `RWH status=tests_ok` (415 = 412 reported at the 9b8cca4d baseline +
  3 new; 408 executed + the SAME 7 by-design session-0 GTEST_SKIPs as
  the baseline: 388/389/390/392/393/394/415). The three new tests all
  PASS and are NOT session-0-skipped (portable): Nv12Convert.
  EvenGeometryBufferSizeUnchanged, Nv12Convert.
  OddGeometryBufferSizeFitsChromaWrites, Nv12Convert.
  CrashGeometryConversionCompletesInRange.
- selftest: `RWH selftest_exit=0` + `RWH status=selftest_ok`
  (`{"selftest":true,"passed":true,...,"media_handshake":"accepted",
  "media_keyframe":"received","media_packets":3}`).

Prior runner baseline (NOT re-run, quoted for the record): v1 head
`9b8cca4d803228fbcf5c1d74f595091d642c3bbe` = build_ok / tests_ok 412
reported (405 executed + 7 by-design session-0 skips) / selftest_ok;
mac ctest baseline pre-v2-branch = 364/364 at 9b8cca4d.

Protocol sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
UNCHANGED in both trees (host canonical + client pinned snapshot,
byte-identical), re-verified at the merged head; snapshot
`shasum -a 256 -c SHA256SUMS` = 30/30 OK.

**Ownership verdict (file-level via git log --follow; house rule: file
ownership wins over the AGENTS.md table; AGENTS.md untouched):**
- win32/video/h264_encoder_mf.cpp — H-MEDIA encoder owner (created by
  `29180ab89701d17fc3be4053e5b10ad4e4b130fe` RW-H-012 "Media Foundation
  H.264 encoder backend behind the IVideoEncoder seam"; prior touches
  `a7c464d91430d9e22076544fc9c242b8550fe21e` +
  `aa54041cff1fa44625069311706fdc14918f55fa` — git log --follow +
  rev-parse verified).
- core/nv12_convert.hpp — NEW file created by H-MEDIA for the encoder
  (precedent: the v1 crash-fix `aa54041cff1fa44625069311706fdc14918f55fa`
  touched core/capture_session_manager.cpp for the zero-geometry guard —
  file-level-wins convention).
- tests/nv12_convert_test.cpp — NEW, mirrors the production lineage;
  tests/CMakeLists.txt — shared portable-test registration (history:
  edited by media/power/FR-12 tasks alike).
**Verdict: in-ownership; no cross-owner edits.**

**Review deviations: NONE.** The implementer's report checked out on
every auditable claim (diffstat 5 files +352/-43; ctest 367 = 364+3;
protocol sha256 both trees; verbatim conversion logic; single caller).
Cosmetic only: tests/nv12_convert_test.cpp lacks a trailing newline.

The branch's own pre-merge entry (immediately below) is superseded only
in its "NOT MERGED" markers (updated to MERGED (FF) @
`f849cbe3be1496c32ca59c08b5a7cb22a457fd74`); its branch-head
verification is confirmed by this re-verify at the exact merged head.

**Closing / empirical gate:** (a) the LIVE E2E re-run — the
USER-ACTIONS.md (repo root) procedure after re-staging the new exe —
is the CONFIRMATION gate for this fix: the 0xC0000374 crash must be
GONE on the odd-geometry UGREEN NAS window (937x661-class). (b) The
PAGE-HEAP (gflags page heap for rwh-host.exe) live run is DEMOTED to
a FALLBACK — warranted ONLY if the crash RECURS post-fix (a recurrence
would implicate the MFT-internal path; requires human approval + a PC
change). (c) Next ops: re-stage (runner `package` at the new head) +
human console launch + fresh pairing code + full E2E checklist.

---

Last updated: 2026-12-06 (HI-BOX-ENCODE-CRASH-FIX-V2 — H-MEDIA — branch
`agent/H-MEDIA/HI-BOX-ENCODE-CRASH-FIX-V2`, base main @
`7eb11f2a19a41754838bea6dd5e74c1b6361cc47` (== origin/main at branch
time; clean tree) — **MERGED (FF) @
`f849cbe3be1496c32ca59c08b5a7cb22a457fd74`** (INTEGRATION record above;
this pre-merge marker is superseded). Root cause of the 0xC0000374
encode crash FOUND and FIXED —
VERDICT: **OURS (fixable), code-level proof** — `bgra_to_nv12`
under-allocates the NV12 buffer for ODD width/height.

**THE BUG (live encode path, every frame).** `win32/video/
h264_encoder_mf.cpp` `bgra_to_nv12` sized the NV12 buffer `w*h*3/2`
bytes, but the chroma loop writes a UV pair for every even `(py, px)` —
`ceil(w/2)*ceil(h/2)` pairs, 2 bytes each. For ODD width or height that
is MORE than the `w*h/2` bytes implied by the classic total, so the
chroma writes (`c[0]`/`c[1]`) run past the end of the heap buffer =>
heap corruption => 0xC0000374 (STATUS_HEAP_CORRUPTION) detected at the
NEXT NV12 allocation on the per-session capture worker. Deferred
detection (detection site != write site) is why the v1 fix
(`aa54041cff1fa44625069311706fdc14918f55fa`, MERGED FF @
`9b8cca4d803228fbcf5c1d74f595091d642c3bbe`) did NOT hold: v1 touched
only the destructor leak-gate and the H3 resume race — neither is the
write site, and neither was exercised in CRASH 2 (no stop, no
minimize/restore).

**CODE-LEVEL PROOF (three independent legs).**
1. ASAN (verbatim extraction of `bgra_to_nv12`, `-fsanitize=address`):
   `heap-buffer-overflow WRITE of size 1` for ODD geometry — 321x200,
   320x201, 321x201, 1367x769, and the dump-proven 937x661; EVEN
   geometry (320x200, 640x480, 938x662, 1920x1080) PASSES. Overflow is
   at the chroma write — exactly the mechanism above.
2. DUMP FORENSICS (`rwh-host.exe.18772.dmp`, the 2026-12-06 12:59
   crash, hand-parsed, no debugger): the crashing capture-worker thread
   (tid 9828) stack holds a `CapturedFrame` with width=937 (0x3a9),
   height=661 (0x295) — BOTH ODD — format=Bgra8, pixels vector of
   exactly 2,477,428 bytes = 937*661*4; the ONLY such candidate across
   all 47 thread stacks. Exception 0xC0000374 at ntdll+0x112FC5 = the
   heap-corruption DETECTION site. Crash geometry was odd; odd geometry
   overflows (leg 1).
3. ARITHMETIC (937x661): `w*h` = 619,357; pre-fix alloc `w*h*3/2` =
   929,035; Y plane = 619,357; chroma space = 309,678; chroma writes =
   `ceil(937/2)*ceil(661/2)*2` = 469*331*2 = 310,478 => **800 bytes
   past the end per frame**. Fix alloc `w*h + ceil(w/2)*ceil(h/2)*2` =
   929,835 (+800) — exactly covers the chroma writes. For EVEN geometry
   the fix is a NO-OP (938x662: 931,434 -> 931,434; 1920x1080:
   3,110,400 -> 3,110,400) — no behavior change for the common case.

**THE FIX (host tree only).** The conversion is pure arithmetic with no
Win32/MF dependency, so it is extracted verbatim from the win32 .cpp
(anonymous namespace => not unit-testable) into the portable core layer:
NEW `core/nv12_convert.hpp` (`core::bgra_to_nv12`) with the buffer sized
to the ACTUAL chroma footprint `w*h + ceil(w/2)*ceil(h/2)*2` (identical
to `w*h*3/2` for even geometry). `win32/video/h264_encoder_mf.cpp`
includes that header and calls `core::bgra_to_nv12` (the local copy is
removed; the `using core::CapturedFrame;` is retained — still used by
`encodeFrame`). NO change to the MFT boundary, sample ownership, batch
recycle, or output pump — the live-path audit below found them clean.

**LIVE-PATH MFT OWNERSHIP AUDIT (targets 1-5): CLEAN — no our-side
lifetime/race bug.** The v1 hypothesis (c) (MFT async/output race during
active encoding) is NOT supported by the code: (1) `encodeFrame` hands
the MFT a freshly-allocated `MFCreateMemoryBuffer` per input sample and
the input vector is a stack local released only after the synchronous
`ProcessInput` returns; (2) the 8-frame batch recycle
(`app/PacedMfH264Encoder.hpp`) drains (EOS + bounded drain) and releases
the MFT before creating a fresh one — no sample/buffer is freed while
the MFT can still reference it; (3) output samples are delivered and
released on the caller (capture-worker) thread via the synchronous
`ProcessOutput` pump — no detached MFT output thread outlives a buffer;
(4) the NV12 vector is freshly allocated each call (not reused) — no
reuse race; (5) the capture-worker frame lifecycle (WGC -> FrameGate ->
encode -> send) uses value-semantics `CapturedFrame` (`std::vector`
pixels, deque of copies) — no aliased frame buffer crosses the MFT
boundary. The ONE concrete our-side bug on this path is the buffer
SIZING above — a plain heap overflow, not a lifetime/race, consistent
with the deferred 0xC0000374 detection and the ~6 s (multi-batch-
recycle) crash timing (the overflow fires every frame; the heap
corruption is detected when the allocator next validates).

**CORRECTION to the 2026-12-06 crash-fix record:** that entry's "bounds
audit found the encode path bounds-clean (`bgra_to_nv12` writes match
allocation)" is TRUE ONLY FOR EVEN width/height. For odd width/height
the chroma writes EXCEED the allocation (proven above). The bounds claim
is corrected here; the crash-fix branch's other fixes (destructor
leak-gate, H3 resume race, zero-geometry guard, diagnostic
completeness) target different paths and stand.

**Tests.** NEW portable `tests/nv12_convert_test.cpp` (3 cases:
even-geometry size unchanged; odd-geometry size fits the chroma writes
incl. the dump-proven 937x661; crash-geometry conversion completes in
range) registered in the portable `RWH_TESTS` list => runs on macOS.
`win32/video/h264_encoder_mf.cpp` change is NOT compile-verified on
macOS (Win32-only; AGENTS.md) — **NOT RUN**; the Windows runner is the
compile gate at integration. No Win32 test is faked on macOS.

**Baselines.** macOS host tree `cmake --build remote-windows-host/build
-j` clean; ctest verbatim `100% tests passed out of 367` (367 = 364
pre-branch baseline + 3 new `Nv12Convert` cases). Windows runner:
**NOT RUN** at this head (the win32 encoder .cpp change is gated to the
runner; recorded NOT RUN, never PASS).

**Ownership verdict.** Touched host paths — `core/nv12_convert.hpp`
(NEW), `win32/video/h264_encoder_mf.cpp`, `tests/nv12_convert_test.cpp`
(NEW), `tests/CMakeLists.txt` — are within file-level ownership
(H-MEDIA / the encoder owner per `git log --follow` on
`h264_encoder_mf.cpp`: RW-H-012 lineage `29180ab89701d17fc3be4053e5b10ad4e4b130fe`
..`a7c464d91430d9e22076544fc9c242b8550fe21e`..`aa54041cff1fa44625069311706fdc14918f55fa`).
The new `core/nv12_convert.hpp` is created by H-MEDIA for the encoder
(precedent: the crash-fix branch touched `core/capture_session_manager.cpp`
for the zero-geometry guard). `tests/CMakeLists.txt` is the shared
portable-test registration list. No cross-owner edits; AGENTS.md NOT
edited; no client-tree / protocol / snapshot / test-vector /
USER-ACTIONS.md changes. **Verdict: in-ownership; no cross-owner
edits.** **MERGED (FF) @
`f849cbe3be1496c32ca59c08b5a7cb22a457fd74`** (INTEGRATION record above;
re-staging is gated on the closing ops there).

---

Last updated: 2026-12-06 (HI-BOX-ENCODE-CRASH-FIX integration —
INTEGRATION — MERGED (FF) @ `9b8cca4d803228fbcf5c1d74f595091d642c3bbe`:
main fast-forwarded from `33d70ff1728ddd1cc023ec29569e943d7905cb04` to
`9b8cca4d803228fbcf5c1d74f595091d642c3bbe` — exact (merge-base ==
pre-merge main; zero conflicts; host-tree only, 6 files, +535/-20; no
protocol/snapshot/client-tree/test-vector/AGENTS.md edits). The branch
was already based on main's pre-merge head, so the merge was a pure
fast-forward. Independent integration re-verify at the EXACT merged
code head `9b8cca4d803228fbcf5c1d74f595091d642c3bbe` (re-verified, not
trusted from the branch's own claims):

**macOS host tree:** `cmake --build remote-windows-host/build -j`
clean; ctest verbatim `100% tests passed out of 364` — run TWICE at
the head (the thread-sensitive H3 / zero-geometry cases): both runs
`100% tests passed out of 364` (364 = 362 pre-branch main baseline +
2 new portable tests CapturePipeline.ZeroGeometryShareRefusedWithReason
+ CapturePipeline.ResumeKeyframeRequestRunsOnWorkerThread). The three
relevant cases stress-run 20/20 (no flake). git status clean at the
head.

**Windows runner at 9b8cca4** (DESKTOP-PC; `C:\rwh\pc-coherence`
`prepare -Sha 9b8cca4...` moved the checkout from the old detached
`e04ff2ce6b3d50756477520694524f9d32650251` to the merged head;
`package` NOT run — final staging is a separate later step; `clean`
NOT run; rwh-host left STOPPED and the UGREEN NAS left running — the
PC was otherwise untouched). FIRST MSVC compile of the new win32/app
encoder code: `[1/59] core\capture_session_manager.cpp.obj`,
`[3/59] win32\video\h264_encoder_mf.cpp.obj`, `[21/59]
tests\win32_h264_encoder_test.cpp.obj` (includes
app/PacedMfH264Encoder.hpp), `[59/59] rwh-host.exe` linked. Key lines
verbatim:
- prepare: `RWH status=prepared` + `RWH
  sha=9b8cca4d803228fbcf5c1d74f595091d642c3bbe`
- build: `RWH sha=9b8cca4d803228fbcf5c1d74f595091d642c3bbe` + `RWH
  status=build_ok`
- unit-tests: `RWH ctest_exit=0` + `RWH status=tests_ok`, ctest
  `100% tests passed out of 412` (412 = 409 prior-head baseline + 3
  new; 405 executed + the SAME 7 by-design session-0 GTEST_SKIPs as
  the e04ff2ce baseline). The new tests all pass and are NOT
  session-0-skipped: CapturePipeline.ZeroGeometryShareRefusedWithReason,
  CapturePipeline.ResumeKeyframeRequestRunsOnWorkerThread, and
  H264EncoderMf.PacedZeroGeometryStartCarriesDetail (construction-only,
  0.01 sec).
- selftest: `RWH selftest_exit=0` + `RWH status=selftest_ok`
  (`{"selftest":true,"passed":true,...,"media_keyframe":"received",
  "media_packets":3}`).

Prior runner baseline (NOT re-run, quoted for the record): host code
head `e04ff2ce6b3d50756477520694524f9d32650251` = build_ok / 402
executed (409 reported, 7 by-design session-0 skips) / selftest_ok.

Protocol sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
UNCHANGED in both trees (host canonical + client pinned snapshot,
byte-identical), re-verified at the merged head; snapshot
`shasum -a 256 -c SHA256SUMS` = 30/30 OK.

**Ownership verdict (file-level via git log --follow; house rule: file
ownership wins over the AGENTS.md table; AGENTS.md untouched):**
- win32/video/h264_encoder_mf.cpp — H-MEDIA (RW-H-012 / HI-BOX-ENC-FIX
  lineage; origin `29180ab89701d17fc3be4053e5b10ad4e4b130fe`, prior
  touch `a7c464d91430d9e22076544fc9c242b8550fe21e` — both rev-parse +
  file-touch verified).
- app/PacedMfH264Encoder.hpp — H-FOUND RW-H-014 (created as
  paced_h264_encoder.hpp by `23c43a521b3b132c6d6097ea81235bc1dedea308`,
  renamed to PascalCase by `87200f4b1fb32d22855b78d19b71a8b1d65e82fa`
  — git log --diff-filter=A --follow verified). CROSS-OWNER touch by
  the H-MEDIA-led encoder-lifecycle fix; one coherent change; recorded
  here, AGENTS.md untouched.
- core/capture_session_manager.cpp — H-MEDIA file-level lineage
  (`078ea4cc1bd5e5e47fd7553ceb4557162317c04a` RW-H-011 origin,
  `90302cc28c4d05a7c6397077bc8bee42ccc25550` RW-H-023,
  `2d27b1bac9b0686b37ed6eb5d97ce815c9410a75` FLAKE-CAP,
  `018ae219db276a2ae00fcc7a408c33b808c096a1` VIDEO-FIX,
  `a7c464d91430d9e22076544fc9c242b8550fe21e` ENC-FIX — all file-touch
  verified); file-level-wins precedent over the AGENTS.md core/ =
  H-FOUND/H-NET table entry.
- tests/capture_pipeline_test.cpp + tests/win32_h264_encoder_test.cpp
  — H-MEDIA (mirror the production lineages); docs/STATUS.md — shared.

**Leak-model deviation (documented):** the destructor-leak gate
follows the REAL per-stop leak model, not the DIAG's per-wedge
paraphrase. stop() sets wedged_leaked_ in BOTH branches (the wedged
branch AND the clean branch — the 2026-12-01 measured
caller-driven-release fault, SEH 0xc0000005 in mft_->Release(), applies
regardless of wedge state), so ~MfH264Encoder releases the D3D12 device
+ DXGI device manager ONLY when !wedged_leaked_; when the COM set was
leaked the device leaks TOGETHER with it (it must outlive any leaked
MFT async worker). Consequence: every started-then-stopped session
leaks one device pair — the SAME bounded rate as the already-documented
COM-set leak (one session = one 8-frame batch; ~one batch per 4-8 s at
the measured 1-2 fps). A process-wide shared device pool would remove
the growth but is an UNMEASURED redesign (the 2026-12-01 measurement
requires the production MFT to be the FIRST instance on its own device)
— recorded as a follow-up option, NOT implemented. The never-started /
MFT-died-before-stop paths still release the device as before (no new
leak there).

**H3 verdict (requestKeyframe/recycle thread race): REAL — FIXED.**
The resume path's requestKeyframe now defers through a per-session
keyframe_pending flag in the worker's cv predicate (notifyWorker holds
worker_mu across the notify — no lost wakeup); the worker services it
(the only thread that touches the encoder) and skips it while stopping.
The portable regression test pins the thread affinity.

The branch's own pre-merge entry (immediately below) is superseded only
in its "NOT MERGED" marker (updated to MERGED (FF) @
`9b8cca4d803228fbcf5c1d74f595091d642c3bbe`); its branch-head
verification is confirmed by this re-verify at the exact merged head.

**Closing / empirical gate:** (a) the LIVE E2E re-run — the
USER-ACTIONS.md (repo root) procedure after re-staging the new exe —
is the empirical gate for the destructor-leak fix; a PAGE-HEAP (gflags
page heap for rwh-host.exe) live re-run is the definitive regression
gate IF the 0xc0000374 crash recurs (requires human approval + a PC
change). (b) Next ops: re-stage (runner `package` at the new head) +
human console launch + fresh pairing code + full E2E checklist.

---

Last updated: 2026-12-06 (HI-BOX-ENCODE-CRASH-FIX — H-MEDIA — branch
`agent/H-MEDIA/HI-BOX-ENCODE-CRASH-FIX`, base main @
`33d70ff1728ddd1cc023ec29569e943d7905cb04` (== origin/main, clean
tree); code commit `aa54041cff1fa44625069311706fdc14918f55fa` + this
docs entry — **MERGED (FF) @ `9b8cca4d803228fbcf5c1d74f595091d642c3bbe`**
(INTEGRATION record above; this pre-merge marker is superseded).
Protocol UNCHANGED: canonical `remote_windows.proto`
sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
byte-identical in BOTH trees, re-verified before the work and at the
branch head (host canonical + client pinned snapshot; no
protocol/snapshot/test-vector edits in this change).

**Fixes the rwh-host heap-corruption crash — Windows Application Error
1000, exception 0xc0000374 (STATUS_HEAP_CORRUPTION), faulting module
ntdll.dll+0x112FC5, pid 13096, 2026-12-06 live E2E — ~6 s after the
first video-capture attempt (UGREEN NAS window, Electron app), on the
per-session capture worker thread.**

**Crash verdict (read-only DIAG, 2026-12-06; WER dump hand-parsed in
Python — no debugger on the PC; dump + PDB on the Mac scratch;
PDB<->EXE CodeView match confirmed):** faulting thread = the
per-session capture worker; symbolized stack innermost->outermost:
std::_Zero_range<char*> (rwh+0x3DC36) <- unnamed helper (rwh+0xC596D)
<- MfH264Encoder::encodeFrame (rwh+0xC524D) <- PacedMfH264Encoder::
encodeFrame (rwh+0x54407) <- capture-worker frames (FrameGate::pop
region rwh+0x15DF62, rwh+0xF49D5, rwh+0xF26DE) <- ntdll heap code.
The 0xc0000374 site is the DETECTION site (a deferred heap-metadata
check during the NV12 vector allocation/zero-fill inside
MfH264Encoder::encodeFrame), NOT the corrupting write — a user-mode
minidump cannot pinpoint the source without page heap. The encode
path itself is bounds-clean (DIAG bounds audit at main 33d70ff:
bgra_to_nv12 writes exactly match its allocation; make_nv12_sample
memcpy bounded by the just-created MFCreateMemoryBuffer).

**Root cause (H1):** ~MfH264Encoder (win32/video/h264_encoder_mf.cpp
:417-434 at the base) RELEASED the shared D3D12 device + DXGI device
manager UNCONDITIONALLY — while the leaked MFT's async worker thread
(spawned at START_OF_STREAM) may still reference the D3D12 device via
the device manager (the manager holds the device; the MFT holds the
manager) => use-after-free of D3D12/DXGI objects => heap-metadata
corruption detected at the next allocation (the encode path). The
destructor's comment premise ("stop() released the MFT last") had
been FALSE since RW-H-012 (`58e997894c21770ae1fdb71a8189004bc91bb97c`,
2026-12-01): stop() now leaks the COM set in BOTH branches (the
measured caller-driven-release AV — SEH 0xc0000005 in mft_->Release(),
"the MFT's async worker thread races its own destruction" — applies to
the CLEAN branch too), so the destructor freed the device under a
leaked (still-alive) MFT.
REGRESSION SCOPE: latent, gated by D3D12 being ALIVE — 2026-12-04:
D3D12 dead => setupMft failed (d3d12_unavailable) => start() failed
BEFORE encodeFrame (84x capture.share_failed, NO crash); 2026-12-06:
D3D12 alive => the DX12 MFT is adopted => encode + 8-frame batch
recycle runs for the FIRST time => the latent lifecycle bug is exposed.

**LEAK-MODEL READING (verified against the code, not the DIAG
paraphrase — the task asked for exactly this check):** the leak is
PER-STOP, not per-wedge — `wedged_leaked_` is set in BOTH branches of
stop() (the wedged branch AND the clean branch; the clean branch sets
it because releasing a caller-driven MFT after EOS+drain faults the
process regardless of wedge state, measured 2026-12-01). So
`wedged_leaked_ == true` means exactly "stop() leaked the MFT COM set"
(the flag name is a historical artifact of the wedge-only era), and
releaseOwned() skips the whole COM-set release iff it is set.

**Fix 1 (PRIMARY, win32/video/h264_encoder_mf.cpp ~MfH264Encoder):**
the D3D12 device + DXGI device manager are released in the destructor
ONLY when `!wedged_leaked_` (releaseOwned ran the non-leak path, or
the device was never created — the never-started / MFT-died-before-
stop paths still release exactly as today); when the COM set was
leaked, the device leaks TOGETHER with it so it outlives any leaked
MFT worker thread (the lifecycle invariant — documented in the
destructor comment + the PacedMfH264Encoder.hpp LEAK MODEL header).
DEVIATION from the DIAG's recommended scope (documented per the
task's "if the real model differs, adapt + document" instruction):
the DIAG/task framed the leak as per-wedge ("a CLEAN stop must still
release the D3D12 device") — under the REAL per-stop model that is
unsound: a clean stop ALSO leaks the COM set
(`58e997894c21770ae1fdb71a8189004bc91bb97c`), so releasing
the device then reproduces the exact UAF being fixed. Consequence:
every started-then-stopped encoder session leaks one device pair —
the SAME bounded rate as the already-documented COM-set leak (one
session = one 8-frame batch under PacedMfH264Encoder; at the measured
1-2 fps on this PC, ~one batch per 4-8 s). A process-wide shared
device pool would remove the growth but is an UNMEASURED redesign
(the 2026-12-01 measurement requires the production MFT to be the
FIRST instance on its own device — a shared pool changes that) —
recorded as a follow-up option, NOT implemented here.

**Fix 2 (diagnostic completeness — detail="" can no longer reach
capture.encoder_start_failed):** (a) PacedMfH264Encoder::start
zero-geometry early return now sets `invalid_geometry w=<w> h=<h>`
(the window 2c5d32d3 path — ensureInner never runs there, so the
inner encoder's own "invalid_geometry" token never reached the
wrapper); (b) MfH264Encoder::startInner MFTEnum2 failure now sets
`mft_enum_failed 0x%08X` with the HRESULT (0x00000000 = the S_OK-but-
null-array case); (c) the wrapper's ensureInner() adds a defensive
`inner_no_detail` fallback so the non-empty-detail contract is local
to the wrapper. FULL AUDIT of every start()-failure path (all now
non-empty): invalid_geometry (inner startInner zero-geometry),
mft_enum_failed (fixed), the per-candidate fallback detail /
no_candidate_kept (decideEncoderFallback), mft_cxx_exception,
inner_no_detail (defensive).

**Fix 3 (zero-geometry guard, core/capture_session_manager.cpp
startSession):** a record with w==0||h==0 is refused BEFORE any
session/encoder/worker/surface is created — structured reason
`zero_geometry` through the encoded sink (the app layer logs WARN
capture.encoder_start_failed detail="zero_geometry", immediately
preceding the caller's capture.share_failed line for the returned
SourceUnavailable → token "source_unavailable"). Window identity
only; never window contents. (NOTE: the task/DIAG referenced
"win32/capture/capture_session_manager.cpp" — that file does not
exist; win32/capture/ holds only the WGC adapter. The manager file
item 3 names is core/capture_session_manager.cpp — the DIAG line refs
:342-343/:407/:141/:144 match the core/ file exactly. startSession is
the single choke point for the explicit-share, registry
AutoStart/Recreate, and onSourceError-restart paths.)

**H3 VERDICT (requestKeyframe/recycle thread race): REAL — FIXED.**
Call-graph trace: the only external requestKeyframe callers are
(a) startSession's start-path call (:431 — SAFE, unchanged: the old
worker is joined at :315 before the new encoder is created and the new
worker does not exist yet; it is also a no-op on a fresh batch), and
(b) the resume path's call (pre-fix :741 — RACY: it ran on the
registry-notify thread while the worker could still be draining
pre-minimize frames — the Pause path stops the SURFACE, not the
worker; requestKeyframe -> recycle mutates the encoder's inner_
unique_ptr/batch state concurrently with the worker's encodeFrame —
data race, UAF/double-free class; PacedMfH264Encoder has no internal
locking). The wrapper's own start()->inner requestKeyframe (:290)
runs on the start caller's thread before any worker exists — safe. No
app-layer callers (AppController/SessionAuth traced — clean). FIX:
the resume path now defers the request through a per-session
`keyframe_pending` flag in the worker's cv predicate; the worker
services it in its loop (the only thread that touches the encoder) and
skips it while stopping. The Session pointer is pinned by the
teardown_mu the resume path already holds (unshare/recreate serialize
on it). Portable regression test pins the thread affinity
(CapturePipeline.ResumeKeyframeRequestRunsOnWorkerThread).

**Tests:** portable (mac ctest, GREEN):
CapturePipeline.ZeroGeometryShareRefusedWithReason +
CapturePipeline.ResumeKeyframeRequestRunsOnWorkerThread (new);
CapturePipeline.MinimizePauseResumeWithFreshFrameAndIdr UPDATED (the
resume-path encoder-level keyframe count is now ASYNCHRONOUS by design
— bounded-wait instead of a synchronous check; the namesake
frame-after-resume IDR assertion stays live and deterministic).
Windows-runner-only (NOT RUN on macOS — Win32-only header, by design):
H264EncoderMf.PacedZeroGeometryStartCarriesDetail (construction-only;
the guard returns before any COM/MFT call — no encoder side effects,
the win32 test safety contract). The MFTEnum2-failure token path is
NOT mockable portably (no injection seam; adding one would be a
production refactor) — not faked on macOS per the task instruction.
The destructor-leak fix itself is Win32-runtime — NOT testable on
macOS; the live E2E re-run is the empirical gate.

**Baselines:** macOS-portable core: `cmake --build
remote-windows-host/build -j` clean + ctest verbatim `100% tests
passed out of 364` (362 pre-branch baseline + 2 new portable tests;
the thread-sensitive cases stress-run 20/20). Windows runner: NOT RUN
pending the integrator's runner (build + unit-tests + selftest at the
merged head is the compile gate for the win32/ changes — they are NOT
compiled on macOS by design).

**Live E2E re-run gate:** PENDING — the re-run procedure in
`USER-ACTIONS.md` (repo root) is the single source of truth (human
power-cycle + console launch of the re-staged exe, then the agent E2E
checklist). Do NOT re-stage before integration. If the 0xc0000374
crash RECURS after this fix: the definitive regression gate is a
PAGE-HEAP (gflags page heap for rwh-host.exe) live re-run to pinpoint
the corrupting write — that requires human approval + a PC change and
was NOT performed by this branch (the PC was left untouched: rwh-host
stopped, UGREEN NAS running).

**Ownership adjudication (file-level via `git log --follow`; house
rule: file ownership wins over the AGENTS.md directory table; every
SHA below rev-parse-verified at the branch head):**
- win32/video/h264_encoder_mf.cpp — H-MEDIA: the entire file lineage
  is RW-H-012/HI-BOX-ENC-FIX media work — origin
  `29180ab89701d17fc3be4053e5b10ad4e4b130fe` (RW-H-012 backend), most
  recent prior code touch
  `a7c464d91430d9e22076544fc9c242b8550fe21e` (HI-BOX-ENC-FIX); the
  file header declares RW-H-012 (H-MEDIA).
- app/PacedMfH264Encoder.hpp — H-FOUND: created by RW-H-014
  (`23c43a521b3b132c6d6097ea81235bc1dedea308` "production
  capture->encode->media-channel wiring (H-FOUND)"); the file header
  declares RW-H-014 (H-FOUND). TOUCHED here by the H-MEDIA-led
  encoder-lifecycle fix (one coherent fix per the task packet): the
  zero-geometry start_detail_ token + the ensureInner defensive
  fallback + the leak-model header note. CROSS-OWNER touch — recorded
  for the merge record; AGENTS.md untouched (house rule).
- core/capture_session_manager.cpp — H-MEDIA: the file history is
  exclusively H-MEDIA media-pipeline work inside the H-FOUND-assigned
  core/ directory — the file-level-ownership-wins precedent (the same
  adjudication the FLAKE-CAP/VIDEO-FIX entries recorded). Lineage:
  `078ea4cc1bd5e5e47fd7553ceb4557162317c04a` (RW-H-011 origin),
  `90302cc28c4d05a7c6397077bc8bee42ccc25550` (RW-H-023),
  `2d27b1bac9b0686b37ed6eb5d97ce815c9410a75` (FLAKE-CAP),
  `018ae219db276a2ae00fcc7a408c33b808c096a1` (HI-BOX-VIDEO-FIX),
  `a7c464d91430d9e22076544fc9c242b8550fe21e` (HI-BOX-ENC-FIX). The
  zero-geometry guard + H3 deferral land here because startSession/
  the worker/resume path are the only choke points.
- tests/capture_pipeline_test.cpp — H-MEDIA (mirrors the manager's
  lineage); tests/win32_h264_encoder_test.cpp — H-MEDIA (RW-H-012
  lineage). docs/STATUS.md — shared (dated module entries).

**Deviation summary:** (1) the fix touches core/capture_session_manager.cpp
(the task's scope list said "win32/capture/" — that directory holds
only the WGC adapter; the manager file item 3 names lives in core/);
(2) the destructor-leak gate follows the REAL per-stop leak model (the
device pair leaks on every started-then-stopped session — the same
bounded rate as the documented COM-set leak), not the DIAG's per-wedge
paraphrase (the per-wedge reading is unsound under the actual code: a
clean stop leaks the COM set too). Both documented above per the
task's "adapt + document" instruction.

---

Last updated: 2026-12-05 (H-POWER — FR-08 first-power-request denial
fix — branch `agent/H-POWER/SLEEP-FIX` @ code commit
`38b5904e00d248721102fcdc7517587a3d05d8bd`) — **MERGED (FF) @
`e04ff2ce6b3d50756477520694524f9d32650251`**: main fast-forwarded from
`33c5bf430d2a7dbae73aa3111af7ce8ffb4315e1` to
`e04ff2ce6b3d50756477520694524f9d32650251` — exact (merge-base == pre-merge
main; zero conflicts; 8 files, +486/-45, host tree only). Pure
host power-path fix; no protocol change, no new request kinds,
client tree untouched.

**Root cause (one line):**
`win32/power/Win32PrivilegeChecker.cpp:38-61` read the
pPreviousPrivileges/ReturnLength outputs of AdjustTokenPrivileges —
the PRE-call state — as "the updated privilege list", so a token
holding SeShutdownPrivilege but with it DISABLED (the normal
pre-first-use state) was wrongly denied (`privilege_denied`) on the
FIRST power request of every host process, while the first call's
enable side effect made the SECOND request pass. sleep and shutdown
go through the SAME gate (`core/power_policy.cpp:31-42`;
SetSuspendState `win32/power/Win32PowerAction.cpp:52`,
InitiateSystemShutdownExW `:79`) — there was no API asymmetry, only
call order.

**Log evidence (host.log, verbatim, user E2E 2026-12-04):**
- `09:14:43Z session.power action="sleep" state="denied"
  error="privilege_denied"` (that host process's FIRST power request)
- `09:15:44Z session.power action="sleep" state="denied"
  error="privilege_denied"` (the NEXT process's first request)
- `09:18:01Z session.power action="shutdown" state="accepted"`
  (that process's SECOND request; the 10 s cancelable dialog
  appeared; the user cancelled it)

**Fix:** the decision is now portable + testable. New
`core/power_privilege_decision.hpp`: raw Win32 facts in
(`core::PrivilegeCheckFacts`: AdjustTokenPrivileges return +
GetLastError + the post-call token state), typed verdict out —
TRUE => PASS (enabling, or finding it already enabled, is
authoritative); FALSE + ERROR_NOT_ALL_ASSIGNED (1300) => typed
`privilege_denied`; FALSE + any other error => internal
`privilege_error:<code>` (distinct from denial — "cannot determine"
is not "denied"); post-call re-verification contradiction => fail
closed with `privilege_error:reverify` (surfaces in the unchanged
session.power audit line — app/SessionAuth.cpp:705-718).
`win32/power/Win32PrivilegeChecker.cpp` is now raw-fact collection
only: it reads the CURRENT state via GetTokenInformation
(TokenPrivileges) AFTER the enable step and deliberately passes
nullptr/0 for pPreviousPrivileges (the wrong comments are fixed in
both the .cpp and the .hpp). Untouched: power_policy gating, the
SetSuspendState / InitiateSystemShutdownExW calls, the 10 s
cancelable shutdown dialog, request/response shapes, logging
formats, the paired-only gating.

**Tests (portable, deterministic, no fixed sleeps):** 7 new
`PowerPrivilegeDecision.*` cases in
`tests/power_privilege_decision_test.cpp` — incl. THE REGRESSION
(FirstCallHeldButDisabledNowPasses: enable-step success +
post-call state enabled => PASS, the exact first-call scenario that
the old decision failed), NOT_ALL_ASSIGNED => privilege_denied,
other-error => internal-not-denied, contradiction => fail closed,
plus the pre-call-state-is-not-an-input pin. The 13 existing power
cases (5 PowerPolicy + 8 PowerAdapter) are unchanged and green —
none asserted the buggy behavior. Windows-only
`Win32PowerSmoke.FirstCallNotWronglyDenied` added to
`tests/win32_power_smoke_test.cpp` (real token, real check twice on
the test process; GTEST_SKIP — the tree's env-skip idiom — when the
session token lacks the privilege; catches the exact
denied-then-pass signature). macOS ctest: `100% tests passed out of
362` (362 = 355 main baseline + 7 new; 355 verified on a clean
stash of the changes at main). Power subset (20 cases) run 20/20
iterations, all `100% tests passed out of 20` (determinism).
Client: `swift build` -> `Build complete!` (diff is host-only).
Protocol sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
byte-identical in both trees (re-verified at the merged HEAD below).

**INTEGRATION (2026-12-05) — re-verification at the exact branch HEAD
`e04ff2ce6b3d50756477520694524f9d32650251` (clean tree, `git rev-parse`
verified):**
- macOS: `100% tests passed out of 362` (FULL ctest at the HEAD;
  362 = 355 main baseline + 7 new); power subset `100% tests passed
  out of 20` incl. all 7 new `PowerPrivilegeDecision.*` cases
  (regression `FirstCallHeldButDisabledNowPasses` green); client
  `swift build` -> `Build complete!` (diff is host-only).
- Windows runner (`RWH sha=e04ff2ce6b3d50756477520694524f9d32650251`):
  `RWH status=build_ok` (first MSVC compile of the restructured
  `Win32PrivilegeChecker` + the new smoke test), `100% tests passed
  out of 409` + `RWH ctest_exit=0` + `RWH status=tests_ok` (402
  executed = 401 baseline + 1 new; the 7 by-design headless
  session-0 live-capture skips are unchanged), `RWH
  selftest_exit=0` + `RWH status=selftest_ok`. First live execution
  of the new real-token guard: **`Win32PowerSmoke.FirstCallNotWronglyDenied`
  = Passed** (NOT skipped — the runner's session token holds
  SeShutdownPrivilege; both real calls passed, the denied-then-pass
  regression signature is absent).
- Protocol sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  byte-identical in both trees at the HEAD (host-logic task, no
  contract change).
- Ownership adjudication (file-level via `git log --follow`; house
  rule: file ownership wins over the AGENTS.md directory table):
  `core/power_privilege.hpp`,
  `win32/power/Win32PrivilegeChecker.{cpp,hpp}` and
  `tests/win32_power_smoke_test.cpp` have an exclusive RW-H-015
  (H-POWER, FR-08) power lineage — `c8e815776fbfa31d737ea768da7978678fec5929`
  created the FR-08 power path incl. the smoke test,
  `0d727051457397cc72714534b847663b2dc187c9` added the smoke-test
  round 1; the new decision header + decision test file continue that
  lineage. **Verdict: H-POWER owns these files** — the change is
  in-ownership (the AGENTS.md core/ -> H-FOUND/H-NET table is
  overridden at file level).
- **Remaining verification: the LIVE sleep re-run (user or agent E2E
  against the new staged image) — SLEEP was the user-reported broken
  item 5 of the 2026-12-04 E2E; this entry does NOT claim
  live-verified until that E2E shows
  `action="sleep" state="accepted"` in the session.power audit line.**

Last updated: 2026-12-05 (FR-12-CLOSE-APP integration — INTEGRATION —
MERGED (FF) @ `255b06ae73a75a9f8ae9818270226fd2b87e75d5`: main
fast-forwarded from `193263b843ac3073d092cb9035a709af31f15d4b` to
`255b06ae73a75a9f8ae9818270226fd2b87e75d5` — exact (merge-base == pre-merge
main; zero conflicts). Branch = 2 commits (`aa71117` code, `255b06a`
docs entry), 17 files, +1483/-16, host tree only. Non-CONTRACT task —
the protocol sha256 MUST be unchanged: confirmed
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` in
BOTH trees at the merged head (below).

Review gates — all PASS: (1) scope — diff touches ONLY the host tree
(core/, app/, win32/, tests/, CMake files, docs/STATUS.md); no
protocol/ dir, no client tree, no snapshot, no shared test-vectors;
(2) contract integrity — protocol byte-identical to main in both trees
(sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`);
(3) security + design — (a) the close path NEVER calls TerminateProcess
or any hard-kill: every TerminateProcess occurrence in the diff is a
comment stating "never a TerminateProcess"; graceful WM_CLOSE via the
existing IWindowControl seam + bounded process wait only (spec §11
graceful-only, no force in v1); (b) unpaired peers get `not_paired`
and NOTHING executes (no seam call at all — tested:
UnpairedCloseAppDeniedTypedAndNothingExecutes); (c) launch-registry
scoping: the handler resolves app_id (+ optional session id) against
its own LaunchService registry only — the wire request carries app_id
+ optional application_session_id, never a pid/hwnd/path/command;
(d) safe_message is stable user-safe prose (no hwnd/pid/paths/HRESULT);
(e) the session.close_app audit event logs app_id + stable result code
only (no secrets); (f) the budget invariant (requestClose decision
wait + process wait <= one close_wait_ms) is real (remaining-budget
math in core/app_close_service.cpp) and tested
(CloseWaitBudgetIsNeverExceeded); (g) no secrets anywhere in the diff;
(4) mangled-file confirmation — the implementer flagged a mid-session
fuzzy-patch incident on core/protocol_types.cpp (resolved there by full
rewrite + byte-level verification); CONFIRMED CLEAN on a fresh
checkout of the head (below); (5) SHA citations — every 40-hex token in
the changed docs resolves via `git rev-parse --verify` (`193263b8`,
`aa711174`, `b4a22a48`, `b8d64398`) and the protocol sha256 is cited in
full 64-hex; no 37-39-hex tokens introduced by this branch (the known
pre-existing 37-hex flag on the old RW-H-011 line is untouched, not
introduced here); (6) ownership — file-level adjudication, verdict
below.

Independent integration re-verify at the EXACT merged head
`255b06ae73a75a9f8ae9818270226fd2b87e75d5` (fresh clean checkout;
verified, not trusted from the branch's own claims):

**macOS host tree:** `cmake --build remote-windows-host/build -j` clean
(build current at the head) + ctest verbatim `100% tests passed out of
355` (355/355 = 330 pre-merge main baseline + 25 new host tests; all 25
new `AppCloseService.*` / `CloseAppDispatch.*` / `ProtocolJson.CloseApp*`
cases present in the suite and passing). **Client:** `swift build` ->
`Build complete! (4.52 sec)` (exit 0; diff is host-only, client stays
clean).

**Windows runner at 255b06a** (DESKTOP-PC, C:\rwh\pc-coherence detached
@ 255b06a, clean tree; `package` NOT run; C:\rwh\release untouched;
checkout left at 255b06a, clean; runner left healthy). This was the
FIRST MSVC compile of the new Win32ProcessWaiter + the AppController
WIN32 wiring — no Windows-only compile errors. Key lines verbatim:
- build: `RWH sha=255b06ae73a75a9f8ae9818270226fd2b87e75d5` +
  `RWH status=build_ok`
- unit-tests: `RWH ctest_exit=0` + `RWH status=tests_ok`, ctest
  `100% tests passed out of 401` (401 = 376 pre-merge main baseline +
  25 new portable tests, which run on both trees)
- selftest: `RWH selftest_exit=0` + `RWH status=selftest_ok`, selftest
  JSON verbatim `{"selftest":true,"passed":true,"stage":"","port":47987,"reply_kind":"launch_result","envelopes":5,"pairing":"accepted","reply_kinds":"hello;pairing_challenge;pairing_result;app_catalog;launch_result;launch_result","error":"","catalog_entries":3,"launch":"started","launch_unknown":"rejected","media_handshake":"accepted","media_handshake_reject":"rejected","media_keyframe":"received","media_packets":3}`

**Protocol sha256 at the head, both trees:**
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` —
host canonical + client pinned snapshot byte-identical in the Mac LF
tree; the Windows CRLF checkout normalizes to the same hash
(line-ending artifact only, no contract drift).

**Mangled-file confirmation (CONFIRMED CLEAN):** fresh checkout of the
head: `core/protocol_types.cpp` present, complete, 136 lines,
braces/parens balanced (42/42, 45/45); the KindInfo registry is intact
and consistent with the JSON codec — kindTable 24 -> 26 entries,
index-aligned with the 25-member Payload variant (`close_app` =
K_REQUEST / `close_app_result` = K_RESULT at payload indexes 24/25; all
pre-existing indexes unchanged). The codec round-trip tests + the FULL
355-test Mac suite + the 401-test Windows suite green at the head are
the proof. Cosmetic residue only: the file now ends without a trailing
newline (the pre-rewrite file had one) — no functional impact; left as
is to keep the merge FF-untouched.

**Ownership adjudication (file-level, from `git log --follow`):**
VERDICT — no ownership conflict; the branch is H-APPS-owned work
landing in H-APPS-owned files. (a) `app/SessionAuth.cpp` — single-owner
lineage: every prior commit is the same role's paired-dispatch work
(RW-H-018 input, RW-H-019 window_action, RW-H-020 resize, RW-H-021
frame_rate, RW-H-022 hardening) — the H-APPS app-layer dispatch file;
(b) `app/AppController.cpp` — shared assembly point with multi-owner
history (H-MEDIA encoder, H-NET hardening, H-APPS wiring) — the FR-12
change lands in the H-APPS service-wiring band exactly as every prior
FR host half did (window/resize/frame_rate wiring blocks); (c)
`core/protocol_types.{hpp,cpp}`, `core/protocol_json.cpp`,
`core/protocol_validation.cpp` — single origin (f19abf2 "portable core
protocol stack"); the host codec mirrors are extended the same way by
every FR host half while the canonical .proto stays byte-identical
(non-CONTRACT rule held); (d) `core/app_close_service.{hpp,cpp}`,
`win32/catalog/Win32ProcessWaiter.{hpp,cpp}`,
`tests/app_close_service_test.cpp` — NEW files, owned by this branch
from birth (no conflict); the win32/catalog siblings
(Win32Launcher/Win32ProcessProbe) are the same catalog line (RW-H-009)
this feature extends; (e) `tests/session_auth_test.cpp` +
`tests/protocol_json_test.cpp` — the same single-lineage test files as
(a)/(c). The AGENTS.md directory table remains untouched (house rule).

Follow-up (separate CLIENT task, MUST land before FR-12 is user-
visible): the CLIENT half — client codec support + Close-column UI +
the shared golden test vectors (the client's ProtocolVectorSuite
requires every "valid" vector to decode on BOTH trees).

Last updated: 2026-12-05 (FR-12-CLOSE-APP — HOST half — H-APPS — branch
`agent/H-APPS/FR-12-CLOSE-APP` @
`aa711174af7cf60f262d6697f1aaf5414d1fbd29` (code commit; this docs entry
is the branch head) — **MERGED (FF) @
`255b06ae73a75a9f8ae9818270226fd2b87e75d5`** (INTEGRATION child merged;
re-verify record above)).
Implements the HOST half of FR-12 (graceful close of a launched app)
against the ALREADY-MERGED protocol schema 0.2.0 (CONTRACT half merged
to main FF @
`b4a22a48e08c3518024e48f0dd3086732cf5b95a`, integration record at
`193263b843ac3073d092cb9035a709af31f15d4b` = this branch's base — the
Envelope oneof `close_app = 29` / `close_app_result = 30` is consumed
as-is; the protocol dir is byte-identical, sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`,
verified in BOTH trees at this head). Semantics per `docs/PROTOCOL.md`
§11: paired-only, launch-registry scoped (NOT a generic process kill,
no path/PID/window-handle/command on the wire), GRACEFUL-ONLY in v1
(NO force-terminate), and the existing `app_status` CLOSED sweep
(heartbeat piggyback, RW-H-008) stays the client's "app is gone"
signal — no new signal.

What landed (16 files, +1351/-16, host tree only):
- CODEC mirrors (the hand-written schema, no protoc):
  `core/protocol_types.{hpp,cpp}` — `CloseApp {app_id,
  application_session_id?}` / `CloseAppResult {app_id, ok, error_code,
  safe_message}` appended to the `Payload` variant TAIL (indexes 24/25;
  all existing `kPayloadIndex*` stay aligned), kindTable 24 -> 26
  kinds: `close_app` = K_REQUEST (request_id required; NOT
  sequence-required — §11 sequence list is input_event /
  resize_request / window_action / system_power_request only),
  `close_app_result` = K_RESULT. `core/protocol_json.cpp` —
  encode/decode with optional-string PRESENCE semantics (absent
  `application_session_id` stays absent after decode; empty
  `error_code` / `safe_message` omitted). `core/protocol_validation.cpp`
  — semantic rules (app_id via isAppId; session_id non-empty, <= 64;
  error_code <= 64; safe_message user-safe only).
- `core/app_close_service.{hpp,cpp}` (NEW, portable): `AppCloseService`
  acts ONLY on its own launch registry (`LaunchService::sessions()`,
  keyed by app_id): unknown app_id OR a non-matching optional
  `application_session_id` (stale-session guard) -> `not_found`;
  session already closed (sweep flag) or dead by point-in-time probe
  liveness -> `not_running` (conservative: an unverifiable process is
  never reported dead); then the REAL graceful close -> `ok` /
  `close_refused` / `close_failed`. Unpaired (`paired == false`) ->
  `not_paired`, NOTHING executed (no seam call at all). Null launch
  service -> legacy `not_implemented` (byte-identical pre-injection
  behavior).
- SEAM DESIGN DECISION (existing vs new): the WM_CLOSE post REUSES the
  EXISTING `core::IWindowControl::requestClose(hwnd, bounded_wait_ms)`
  seam — the SAME PostMessage WM_CLOSE path `window_action`'s
  REQUEST_CLOSE uses for auxiliary windows (the app decides how to
  quit; its own unsaved-data dialog works; the seam has NO
  destroy/terminate surface, so "never force-kill" is structural).
  `window_action`'s MAIN-window stop-streaming policy (the
  source-side-unshare behavior in `core/window_control.cpp`) is a
  DIFFERENT, unchanged behavior of WindowActionService and is NOT
  used here — `close_app` ALWAYS asks the application to quit. The
  bounded PROCESS-EXIT wait ("did the app actually exit?" behind
  `ok = true`) had no existing seam, so a NEW portable one was added:
  `core::IProcessWaiter::waitExit(pid, process_handle, timeout_ms)`
  (same injectable-seam pattern as `core/power_privilege.hpp`) with the
  Win32 adapter `win32/catalog/Win32ProcessWaiter.{hpp,cpp}` (NEW):
  `WaitForSingleObjectEx` on the RETAINED launch handle (it stays
  queryable after termination — a reaped pid alone would be
  unopenable, a reused pid could look dead), `OpenProcess(PROCESS_
  QUERY_LIMITED_INFORMATION)` fallback by pid; WAIT_TIMEOUT / WAIT_
  FAILED / OpenProcess failure -> conservative `StillRunning`; NEVER a
  TerminateProcess. Budget split (invariant, tested): the requestClose
  decision wait + the process-exit wait TOGETHER never exceed one
  `close_wait_ms` (default 300, same budget class as
  WindowActionService); the process wait gets only the REMAINING
  budget.
- Dispatch: `app/SessionAuth.{hpp,cpp}` — `close_app` added to the
  paired-only gated allow-list + typed dispatch (unpaired -> typed
  `close_app_result` with `error_code = not_paired` + request_id echo;
  paired + service -> `AppCloseService::handle`; paired + null
  service -> `not_implemented` placeholder) + `session.close_app`
  audit event (app_id + stable code only — never codes/nonces/keys,
  never PID/handle/path). `app/AppController.cpp` — production wiring
  (WIN32 block): service constructed after its dependencies (launch
  service, window registry, Win32WindowControl, Win32ProcessProbe,
  new Win32ProcessWaiter) so local destruction order keeps them alive.
- CMake: `core/app_close_service.cpp` -> `rwh_core`; `win32/catalog/
  Win32ProcessWaiter.cpp` -> `rwh_win32_catalog` (WIN32-only).
- Tests (portable, recorded fakes, no fixed sleeps):
  `tests/app_close_service_test.cpp` (NEW; 20 cases — 16 service:
  unpaired-denied-nothing-executed, missing-service-not_implemented,
  not_found (unknown app_id + stale session id), matching-session-id
  accepted, not_running (sweep-closed + dead-process + no-false-
  not_running without a probe), ok (window closed + process exited;
  MAIN anchor target, never a wild handle), close_refused (process
  survived the wait; window decision refused), close_failed (post
  failed; no tracked window), missing-waiter-never-ok, budget-split
  never-exceeds-close_wait_ms, sweep-reports-CLOSED-after-close
  exactly once, safe-message hygiene by exact value; 4 SessionAuth
  dispatch: unpaired typed deny + nothing executed, paired executed +
  request_id echo + MAIN window via seam, paired not_found typed,
  paired-without-service legacy not_implemented) +
  `tests/protocol_json_test.cpp` (+3 round-trip cases incl.
  presence-absent semantics) + `tests/session_auth_test.cpp`
  (gated-kind list now includes `close_app`, reply kind
  `close_app_result`, `not_paired` while unpaired).

Verification at `aa711174af7cf60f262d6697f1aaf5414d1fbd29` (portable
paths only; clean tree): macOS host `cmake --build
remote-windows-host/build -j` clean; ctest verbatim `100% tests passed
out of 355` (355/355 = 330 main baseline + 25 new host tests).
Determinism: the 25 new tests (`AppCloseService.*`,
`CloseAppDispatch.*`, `ProtocolJson.CloseApp*`) run 20x in a repeat
loop — 20/20 runs `100% tests passed out of 25`. Client tree
UNTOUCHED by this change (diff = host tree only); confirmed still
building: `swift build` -> `Build complete!` (exit 0). Protocol
sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
UNCHANGED, re-verified at this head in both trees. Win32 app targets:
NOT RUN (macOS development host; `rwh_win32_catalog` incl. the new
Win32ProcessWaiter and the rwh-host exe compile ONLY under
MSVC/Windows SDK — the Windows runner verifies them at integration, on
the merged SHA).

Deliberately NOT in this task (follow-up CLIENT task, MUST land
before FR-12 is user-visible): client codec support + UI, and the
shared golden test vectors (the client's ProtocolVectorSuite requires
every "valid" vector to decode on BOTH trees — the client codec does
not know the new kinds yet; the vectors land with that task). No
capability/hello change (the CONTRACT task deliberately added none —
the client gates on launch_result session knowledge).

**MERGED (FF).** Commits `aa711174af7cf60f262d6697f1aaf5414d1fbd29` +
this docs entry (`255b06ae73a75a9f8ae9818270226fd2b87e75d5`) on branch
`agent/H-APPS/FR-12-CLOSE-APP` were fast-forward-merged to main @
`255b06ae73a75a9f8ae9818270226fd2b87e75d5` on 2026-12-05 — see the
integration record immediately above (re-verified at the exact merged
head; protocol sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` in
both trees).

Last updated: 2026-12-05 (FR-12-CLOSE-APP CONTRACT integration — INTEGRATION —
MERGED (FF) @ `b4a22a48e08c3518024e48f0dd3086732cf5b95a`: main
fast-forwarded from `b8d64398507f46844d7ba8749c9d1a03c3f3ca9c` to
`b4a22a48e08c3518024e48f0dd3086732cf5b95a` — exact (merge-base == pre-merge
main; zero conflicts). Branch = 3 commits (`ecd8819` protocol, `4f89d8b`
client snapshot sync, `b4a22a4` this docs entry), 10 files, +197/-29.
CONTRACT task — the protocol sha256 change is EXPECTED; the gate is that
the host canonical proto and the client pinned snapshot are
byte-identical to each other: NEW protocol sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
(`protocol/VERSION` 0.1.0 -> 0.2.0, both trees), re-verified at the
merged head (below). Client `shasum -a 256 -c SHA256SUMS`: all 27 files
OK; PROVENANCE = `single-repo:ecd881989c84b3ebca6e29340188bb2403f6bf47`
(single-repo form, pins the protocol change commit; that commit's proto
content hashes to the new sha256).

Review gates — all PASS: (1) scope — diff touches ONLY `protocol/`,
`docs/`, and the client `Protocol/Contract/` snapshot (no host logic, no
client Swift logic, no other test vectors); (2) additive-only — new
Envelope oneof members `close_app = 29` / `close_app_result = 30` + 2 new
messages; all 29 deleted lines are comments/prose/version strings; no
existing field number reassigned or renamed; (3) contract integrity —
sha256 + SHA256SUMS + PROVENANCE + VERSION 0.2.0 as above; (4) spec
sanity — `docs/PROTOCOL.md` kind table lists 25 kinds incl.
close_app/close_app_result; §11 states graceful-only in v1 (no force),
launch-registry scoping (NOT a generic process kill, no arbitrary remote
command execution), error codes `not_found` / `not_running` /
`close_refused` / `close_failed` (self-consistent with the proto's
`ok` + `error_code` fields), and points to the existing `app_status`
CLOSED sweep (RW-H-008) as the "app is gone" signal; the
schema_minor-is-informational note matches the code (`core/protocol_validation.cpp`
enforces `schema_major` only — verified: `schema_minor` is parsed/emitted
but never checked anywhere in the host tree); (5) security — no secrets,
pairing codes, nonces, or keys in the diff; (6) SHA citations — every
40-hex token in the changed docs resolves via `git rev-parse --verify`
(commit citations) or is the protocol sha256 (verified by
`shasum -a 256` against both protos); one 40-hex token
on the pre-existing RW-H-011 line was FLAGGED at that merge
(present on main before this branch; not introduced here) — it was a
transcription error, since RESOLVED + corrected to the real
`f397e5329140243c102c1ef49bd8e13d46bf277a` in the
FIX-PACKAGED-LINEAGE-ATTRIBUTION merge record (2026-12-13).

Independent integration re-verify at the EXACT merged head
`b4a22a48e08c3518024e48f0dd3086732cf5b95a` (clean tree; verified, not
trusted from the branch's own claims):

**macOS host tree:** `cmake --build remote-windows-host/build -j` ->
`ninja: no work to do` (branch head is code-identical to `4f89d8b`;
`b4a22a4` is docs-only) + ctest verbatim `100% tests passed out of
330` (330/330 = main baseline — no new tests in this CONTRACT change;
the new kinds are intentionally absent from both codecs until the
follow-up work).

**Client:** `swift build` -> `Build complete!` (exit 0); `swift run
RemoteWindowsAppTests` verbatim `TOTAL: 2366 checks across 26 suites,
0 failure(s)` (main baseline — unchanged, as expected).

**Windows runner at b4a22a4** (DESKTOP-PC, C:\rwh\pc-coherence detached
@ b4a22a4, clean tree; `package` NOT run — no release in this CONTRACT
merge — and C:\rwh\release untouched; checkout left at the merged head,
clean; runner left healthy). Key lines verbatim:
- build: `RWH sha=b4a22a48e08c3518024e48f0dd3086732cf5b95a` +
  `RWH status=build_ok`
- unit-tests: `RWH ctest_exit=0` + `RWH status=tests_ok`, ctest
  `100% tests passed out of 376` (376 = main baseline; 7 honest
  session-0 skips — consent-gated WGC, encoder-unavailable
  H264EncoderMf, consent-gated MediaE2E — same set as pre-merge main)
- selftest: `RWH selftest_exit=0` + `RWH status=selftest_ok`

Deviation found in review (no content impact): the branch entry below
said `shasum -a 256 -c SHA256SUMS`: "all 28 files OK" — SHA256SUMS lists
27 entries, all OK at this head; corrected in place in this commit.

The branch's own pre-merge entry (immediately below) is superseded only
in its "NOT MERGED" marker (updated to MERGED (FF) @ b4a22a4) and the
27-file count; its portable-path verification at `4f89d8b` is confirmed
by this re-verify at the exact merged head. Follow-up (separate tasks,
MUST land before FR-12 is user-visible): host `close_app` handler +
client codec support + shared golden vectors land in the follow-up
FR-12 host/client tasks.

Last updated: 2026-12-05 (FR-12-CLOSE-APP — CONTRACT half — CONTRACT —
branch agent/CONTRACT/FR-12-CLOSE-APP @
`4f89d8b5c854b2254faaaeaef95a13b2f8a8f289`, protocol change at
`ecd881989c84b3ebca6e29340188bb2403f6bf47` —
**MERGED (FF) @ `b4a22a48e08c3518024e48f0dd3086732cf5b95a`**).
ADDITIVE protocol schema **0.1.0 -> 0.2.0** for FR-12 (graceful close
of a launched app): new Envelope kinds `close_app` (client->host,
request_id required) / `close_app_result` (host->client, echo) as
oneof payload 29/30; new messages `CloseApp {app_id,
application_session_id?}` and `CloseAppResult {app_id, ok, error_code,
safe_message}` (app lifecycle family, after `AppStatus`). GRACEFUL-only
in v1: the Host will post a normal close (WM_CLOSE) to the main window
of a session ITSELF launched and tracks; the app decides how to quit
(unsaved-data dialogs stay on the PC); **NO force-terminate field**
(FR-12: the feature "does not force-terminate the application by
default") — explicit force is documented as a FUTURE extension only.
Security scoping (hard rule, spec section 11): launch-registry-only
(`app_id` + optional `application_session_id`), never a generic process
kill, no path/PID/window-handle/command in the message. Error codes
(existing lower_snake style): `not_found`, `not_running`,
`close_refused`, `close_failed`; success = `ok=true` + empty
`error_code`; the existing `app_status` CLOSED sweep (heartbeat
piggyback) remains the client's "app is gone" signal — no new signal.

Files: `protocol/remote_windows.proto` (25 kind strings; additive only —
no existing field numbers, kinds, or messages touched),
`protocol/VERSION` 0.2.0 (MINOR = additive/ignorable per the
protocol-change workflow), `protocol/test-vectors/invalid_unknown_kind.json`
(description 23 -> 25 known kinds), `docs/PROTOCOL.md` (new section 11
close_app spec + kind table/2/5/6/8 updates), and the client pinned
snapshot via `tools/sync_protocol_from_host.sh`
(PROVENANCE = `single-repo:ecd881989c84b3ebca6e29340188bb2403f6bf47`;
`shasum -a 256 -c SHA256SUMS`: all 27 files OK — corrected at
integration, see the record above). No NEW golden vectors
in this change: both peers' codecs (Host `core/protocol_json.cpp`,
Client `ProtocolCodec.swift`) do not know the new kinds yet and the
shared golden set requires every "valid" vector to decode on BOTH
trees — `close_app` vectors land with the codec follow-ups.

New protocol sha256 (host canonical and client snapshot byte-identical,
re-verified at this head):
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
(previous: `e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`).

Verification at `4f89d8b5c854b2254faaaeaef95a13b2f8a8f289` (portable
paths only): macOS host `cmake --build remote-windows-host/build -j`
clean + ctest verbatim `100% tests passed out of 330` (330/330 = main
baseline; the new kinds do not break existing tests). Client:
`swift build` -> `Build complete!` (exit 0); `swift run
RemoteWindowsAppTests` verbatim `TOTAL: 2366 checks across 26 suites,
0 failure(s)` (main baseline). Win32 app targets: NOT RUN (macOS
development host; the Windows runner happens at integration, on the
merged SHA).

Follow-up tasks (separate; MUST land before the feature is user-
visible): Host handler (launch-registry check, WM_CLOSE posting, close
wait, `close_app_result` emission) in core/app; client codec support
+ UI. Host core/app/win32 and client Swift logic are intentionally
untouched in this CONTRACT change.

**MERGED (FF).** Commits ecd8819 + 4f89d8b + this docs entry (b4a22a4)
on branch `agent/CONTRACT/FR-12-CLOSE-APP` were fast-forward-merged to
main @ `b4a22a48e08c3518024e48f0dd3086732cf5b95a` on 2026-12-05 — see
the integration record immediately above (re-verified at the exact
merged head; new protocol sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` in
both trees).

Last updated: 2026-12-05 (HI-BOX-ENC-FIX integration — INTEGRATION —
MERGED (FF) @ `6e7fef44b4e60165379f99c3c4e121d43d64c4ef`: main
fast-forwarded from `f015c20c2715a248a54f34dd404d7bb101c6fef6` to
`6e7fef44b4e60165379f99c3c4e121d43d64c4ef` — exact, host-tree only
(10 files, +845/-62). The branch was already based on main's
pre-merge head, so the rebase onto main was a no-op with zero
conflicts. Independent integration re-verify at the EXACT merged head
(re-verified, not trusted from the branch's own claims):

**macOS host tree:** `cmake --build` clean; ctest verbatim
`100% tests passed out of 330` (330/330 = 322 pre-merge main
baseline + 8 new host tests). Client tree untouched by the branch;
confirmed still clean: `swift build` -> `Build complete!` (exit 0).

**Windows runner at 6e7fef4** (DESKTOP-PC, C:\rwh\pc-coherence
detached @ 6e7fef4, clean tree; `package` NOT run — final staging
happens at the final main head later — and C:\rwh\release untouched;
runner left healthy, `RWH status=ok`). Key lines verbatim:
- build: `RWH status=build_ok`
- unit-tests: `RWH ctest_exit=0` + `RWH status=tests_ok`, ctest
  `100% tests passed out of 376` (`Total Test time (real) = 97.24
  sec`) — 376 = 368 pre-merge main baseline + 8 new; 7 honest
  GTEST_SKIPs (3 consent-gated WGC + 3 started-but-dead-encoder + 1
  consent-gated MediaE2E), `H264EncoderMf.CleanShutdownWithPendingFrames`
  ran its crash/leak assertions to completion.
- selftest: `RWH selftest_exit=0` + `RWH status=selftest_ok`
  (`{"selftest":true,"passed":true,...,"media_keyframe":"received",
  "media_packets":3}`).

Protocol sha256 e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
UNCHANGED in both trees, re-verified at the merged head. The branch's
own pre-merge verification entry (immediately below) is superseded
only in its "NOT-MERGED" marker (updated to MERGED (FF)); its runner
evidence at `dd16804` is confirmed by this re-verify at the merged
head. PENDING (USER action, out of scope here): the LIVE E2E re-run
post power-cycle (power-cycle reboot to restore D3D12, one-time WGC
consent for the new image, human re-run at the console) — see
`USER-ACTIONS.md` ("Re-run procedure").

Last updated: 2026-12-04 (HI-BOX-ENC-FIX — H-MEDIA — branch
`agent/H-MEDIA/HI-BOX-ENC-FIX`, base main @
`f015c20c2715a248a54f34dd404d7bb101c6fef6` (== origin/main, clean
tree); 2 commits: `a7c464d` (diagnostics + fallback + file-log seam +
portable tests) and `dd16804` (started-but-dead encoder honesty: the
fallback can adopt a candidate that starts but never produces output
— see below — which must be honest in tests AND logged in
production; commit 2 was amended twice on-branch before push to fix
MSVC compile errors, so the pushed head of the second commit is
`dd16804`); code + tests + this entry — no protocol change:
canonical `remote_windows.proto` sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
UNCHANGED in both trees, re-verified at branch head (the client
pinned snapshot matches byte-for-byte):
**Fixed the encoder blocker behind the 2026-12-04 live run "ALL
launched apps share_failed internal_error, zero frames" — the
failing D3D12-setup call now reports WHICH call + HRESULT, a setup
failure on the chosen candidate falls back to the next kept
candidate (Microsoft AVC DX12 -> Quick Sync), and the per-candidate
detail now reaches the host FILE log (WARN capture.encoder_start_failed
immediately preceding capture.share_failed) — plus mid-stream
encoder errors are no longer file-log silent (WARN
capture.encoded_error).**

**Root cause (verified read-only by HI-BOX-RUN2-DIAG — anchors at
main f015c20).** In the live run (image 6b9e7db, session 1), ALL
launched apps (UGREEN/NVIDIA/Clash) failed with
`capture.share_failed reason="internal_error"` — 10x in host.log,
zero frames, WGC consent never reached. The pipeline starts the
encoder FIRST (core/capture_session_manager.cpp:337 at the base) and
on encoder failure returns InternalError at :389 BEFORE the
surface/consent gate at :461 — so the empty consent registry was a
LATER blocker, not this one. In win32/video/h264_encoder_mf.cpp at
the base: (1) candidate selection was BY NAME and the SINGLE chosen
candidate (Microsoft AVC DX12 preferred :670, Quick Sync fallback
:677) was adopted with NO retry — one setupMft failure hard-failed
start() (:689-717, `adopt failed detail=%s` STDERR-ONLY); (2) the
D3D12 setup path (:787-808) had an EMPTY else at :797-798 and NO
HRESULT capture anywhere — every failure collapsed to bare
"d3d12_unavailable", so the log could not say which call failed or
why. History on this PC (RTX 5080 / Win11 26H2 / driver 621.47):
D3D12CreateDevice WORKED 2026-11-28 (measured: produces valid
annex-B from system-memory NV12 with a device manager set); after
the 2026-12-04 reboot it fails (GPU/driver report healthy, no TDR,
no pending reboot, d3d12.dll present 10.0.26100.10068). The encoder
error reached the file log only as reason="internal_error" — the
`selected=`/`adopt failed` lines were console-only, so file-log
forensics could not see the encoder failure at all.

**Fix A — diagnostic completion (win32/video/h264_encoder_mf.cpp,
setupMft D3D12 block, new :834-890).** Every step now captures its
HRESULT: D3D12CreateDevice -> "d3d12_create_device_failed 0x%08X"
(:845-852); MFCreateDXGIDeviceManager -> "dxgi_device_manager_failed
0x%08X" (:854-863); ResetDevice — whose HRESULT was SILENTLY DROPPED
before (a manager created but never successfully reset is
indistinguishable from a working pair; on failure the manager is
released so a later attempt recreates a fresh pair) ->
"dxgi_reset_device_failed 0x%08X" (:864-879). "d3d12_unavailable" is
kept only for the truly-ambiguous case (no manager AND no captured
HRESULT — defensive). The instance-shared device/manager design
(created once per encoder instance, reused across setups — the
2026-12-01 single-device fix) is unchanged. Two further setupMft
failure steps got distinct tokens (were "negotiate_failed"):
begin_get_event (new :1057) and start_of_stream (new :1069 — the
QSV failure mode measured on this PC: START_OF_STREAM fails / dead
NO_SAMPLE state).

**Fix B — candidate fallback (startInner, new :674-760).** The kept
candidates are now tried in preference order (Microsoft AVC first,
Quick Sync second — the existing selection semantics) with AT MOST
ONE attempt each (no re-creation storms, and never a second
"Microsoft AVC DX12" MFT instance in the process — that would hit
the measured 0xc0000005 double-instance fault in SetInputType, the
reason the throwaway behavior-smoke stays skipped at :650-667);
first success wins, each attempt's outcome is logged to stderr as
before (selected= / `adopt failed candidate= detail=`), and on
exhaustion the detail is the accumulated per-candidate string
"avc_dx12: <token>; qsv: <token>" (no_candidate_kept when nothing
survived the name filter, new :756). The DECISION is a pure portable
function — new core/encoder_fallback.hpp (core::decideEncoderFallback,
header-only like core::explicitShareGate; the rule is re-derived from
the recorded attempts: first success wins, outcomes after it are
unattempted and not consulted, exhaustion accumulates the detail) —
so the fallback rule is unit-testable on macOS; the Win32 loop
records one core::EncoderCandidateAttempt per tried candidate and the
decision drives the error path.

**Fix C — the detail in the FILE log (seam + app), extended to
mid-stream errors.** The encoder's start detail now rides the
InternalError typed error:
core::IVideoEncoder::lastStartDetail() (new default-no-op virtual,
core/capture_encoder.hpp:106-115; MfH264Encoder override
win32/video/h264_encoder_mf.hpp:189-193; the PRODUCTION wrapper
PacedMfH264Encoder captures it in ensureInner BEFORE the inner
encoder is destroyed on the failure path —
app/PacedMfH264Encoder.hpp:111, capture at :196) -> the manager
captures it right after the failed start() and BEFORE releasing
s->encoder (the local `enc` would dangle —
core/capture_session_manager.cpp:334-344)
-> new IEncodedFrameConsumer::onEncoderStartFailed (default no-op,
core/capture_encoder.hpp:73-91 — the onWindowReleased /
onSurfaceResumeFailed pattern, so existing sinks are unaffected) ->
the app logs WARN capture.encoder_start_failed {window, detail}
(app/AppController.cpp:665), IMMEDIATELY PRECEDING the
capture.share_failed line (the hook fires inside shareWindow, before
the caller logs the returned InternalError). ADDITIONALLY (c98f4da):
MID-STREAM encoder errors (the MFT's MEError -> mft_error_%08X,
encode_failed, encoder_wedged_leaked, mft_cxx_exception) were
metrics-only (LatestFrameStore counters) and INVISIBLE in the host
log — the app sink now logs WARN capture.encoded_error {window,
reason} (app/AppController.cpp:633; "start_failed" excluded —
already logged with full detail as capture.encoder_start_failed),
matching the capture.resume_failed conventions. A future run is
fully diagnosable from host.log ALONE: grep share_failed -> the
preceding encoder_start_failed carries e.g. "avc_dx12:
d3d12_create_device_failed 0x80004002; qsv: start_of_stream=0x...";
or a session running on a dead adopted encoder shows
capture.encoded_error reason="mft_error_00000000" instead of
silence.

**Measured consequence the fix had to absorb (session 0, 2026-12-04,
reproduced + quoted from the direct test run).** The post-reboot
D3D12 anomaly is context-dependent: in the runner's HEADLESS session
0 the Microsoft AVC DX12 candidate's D3D12 setup FAILS, so the new
fallback adopts Intel QSV — which there NEGOTIATES and STARTS
(START_OF_STREAM S_OK) but never produces output (dead NO_SAMPLE
state, MEError 0x00000000, input rejected after a few frames):
verbatim from the test: "expected 8 encoded frames, got 0 within 30
s (encoder: Intel Quick Sync Video H.264 Encoder MFT; firstError:
mft_error_00000000)". Before the fallback this state was
UNREACHABLE (QSV was only chosen when the DX12 candidate was ABSENT
from the list, never on its setup failure) — the first runner
unit-tests run at a7c464d proved it: 372/376 with exactly the four
H264EncoderMf encode tests failing on that zero-frame stream (RWH
status=tests_failed tests=376 failed=4 ctest_exit=8 — the run also
had one transient "did not run" on the survey test that passed on
direct re-run, 290 ms — the post-reboot MFT-activation state is
unstable, not a diff failure). Two honest responses (c98f4da):
(1) the four encode tests now GTEST_SKIP with the measured reason
(encoder name, accepted/want, dead flag, firstError) when the
started encoder delivers ZERO frames in the bounded window — the
same skip family as "no working encoder in this session context";
PARTIAL delivery still fails (a real anomaly); the byte-level
assertions stay live wherever the adopted encoder produces output;
CleanShutdown intentionally still exercises the destructor on a dead
encoder (crash/leak coverage); (2) production logs that state via
capture.encoded_error (above) — a session can no longer be Running
+ zero frames + no log line.

**Tests (portable — tests/capture_pipeline_test.cpp, 8 new).**
EncoderFallback suite over the pure decision (6): NoCandidatesIsEmpty,
FirstSuccessNoFallback, Dx12FailQsvSuccess (the 2026-12-04 scenario
with a live QSV: adopt the fallback instead of hard-failing),
AllFailAccumulatesPerCandidateDetail (the exact "avc_dx12: ...;
qsv: ..." string that reaches the file log), QsvFailExhausted
(Quick-Sync-only machine), OutcomesAfterFirstSuccessNotConsulted.
Manager seam (2): EncoderStartFailureSurfacesDetailViaSink (scripted
encoder start failure -> InternalError typed error + the detail
reaches the sink via onEncoderStartFailed + the SURFACE IS NEVER
ATTEMPTED — proving the encoder-first ordering — + the existing
"start_failed" token and no-leftover-session behavior unchanged) and
EncoderStartSuccessReportsNoStartFailure. Win32-only code paths
(the real setupMft / D3D12 / live-MFT fallback / the four
win32_h264_encoder_test encode tests) = NOT RUN on macOS by
definition (AGENTS.md) — the Windows runner covers build + full
suite + selftest at the branch SHA.

**Verification (branch head dd16804).** macOS: cmake --build + ctest
330/330 (322 pre-task baseline + 8 new). Windows runner at branch
SHA dd168049047b67929dcbc1832f8a3c1806cc18cd (DESKTOP-PC, pre-merge
fetch+checkout in C:\rwh\pc-coherence — `git rev-parse HEAD`
confirmed the exact SHA, tree clean), key lines verbatim:
`RWH status=build_ok`; unit-tests: `RWH ctest_exit=0` +
`RWH status=tests_ok` with ctest "100% tests passed out of 376"
("Total Test time (real) = 96.22 sec") — 376 = 368 baseline + 8 new;
7 honest GTEST_SKIPs counted as passing: 3 consent-gated WGC
(WgcCapture.HermeticConsentGatedPipeline, WgcCaptureH264.LiveWgc*) +
3 dead-encoder skips (the four H264EncoderMf encode tests —
EncodeSyntheticFrames / ReconfigureSizeMidStream / OnDemandKeyframe
skipped on the measured started-but-dead QSV state,
CleanShutdown ran its crash/leak assertions to completion) + 1
consent-gated MediaE2E (its skip gate is the ConsentRequired
return — reaching it PROVES the encoder started via the fallback,
encoder-first ordering); selftest: `RWH selftest_exit=0` +
`RWH status=selftest_ok` ({"selftest":true,"passed":true,...,
"media_keyframe":"received","media_packets":3}); `package`:
`RWH status=package_ok` staged
C:\rwh\release\dd168049047b67929dcbc1832f8a3c1806cc18cd\ with
NEW rwh-host.exe sha256
9cbd1c8f841c7a8e52c5402546b2627efdf9bf31aea8882b1fe280919faf4ed6
(rotates from 66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be
— the staged 6b9e7db image still RUNNING as PID 18968, session 1,
path C:\rwh\release\6b9e7dba0276f3de8edeced6f495a30ff389ad2f\rwh-host.exe,
NOT touched by any runner step — re-confirmed after the package).
The FIRST runner unit-tests run (at a7c464d, before the
started-but-dead honesty fix) was red: `RWH status=tests_failed` +
`RWH ctest_exit=8`, "4 tests failed out of 376" — exactly the four
H264EncoderMf encode tests failing on the measured zero-frame QSV
stream (reproduced by direct test run; see above).
Protocol sha256 e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
unchanged in both trees (re-verified at branch head).

**Known limitations (out of scope, recorded).** (1) Intel QSV is
dead on this PC in the contexts measured (interactive 2026-11-28:
START_OF_STREAM fails / dead NO_SAMPLE; session 0 2026-12-04:
starts, then dead NO_SAMPLE + MEError 0x00000000): the fallback
adopts it only when its setup succeeds — on this PC after the reboot
that means the session RUNS on a dead encoder (zero frames, now
logged via capture.encoded_error) until D3D12 is restored; the
all-fail detail path ("avc_dx12: ...; qsv: ...") applies where QSV's
setup fails outright (e.g. the interactive 2026-11-28 state).
(2) The in-box CPU sync MSH264 shim yields 0 bytes (measured across
9 probe variants) and there is NO CPU software H.264 encoder in
v0.1.0 — if D3D12 stays dead, this PC still has no working in-box
encoder. (3) The D3D12 failure itself is an ENVIRONMENT state on the
PC (after the 2026-12-04 reboot; the MFT-activation state is also
unstable — one survey test crashed in the full-suite run and passed
directly 290 ms later): the code now proves which call fails and
with which HRESULT, but a full power-cycle reboot of the PC is the
pending user action to restore it.

**Pending USER actions.** (1) Full power-cycle reboot of DESKTOP-PC
to restore D3D12 (the post-reboot D3D12CreateDevice failure is
environment, not code). (2) One-time WGC consent for the NEW image
after the encoder works — consent is per-IMAGE and the consent UI
can only be answered in the INTERACTIVE session (the new
rwh-host.exe sha256 above needs its own grant). (3) Human re-run at
the PC console (start the new image AT THE CONSOLE, not over SSH —
an SSH launch lands in session 0 with no capture and no prompt):
see `USER-ACTIONS.md` (repo root, "Re-run procedure").

**MERGED (FF).** Commits a7c464d + dd16804 + this docs entry
(6e7fef4) on branch `agent/H-MEDIA/HI-BOX-ENC-FIX` were
fast-forward-merged to main @ `6e7fef44b4e60165379f99c3c4e121d43d64c4ef`
on 2026-12-05 — see the integration record immediately above
(re-verified at the exact merged head). This entry's pre-merge
runner evidence at `dd16804` (quoted above) is confirmed by that
re-verify.

Last updated: 2026-12-04 (HI-BOX-CLOSEOUT — ORCH — branch
`agent/ORCH/HI-BOX-closeout`, base main @
`82c450cd98e605a8ec99f8d8a80c755cd0bf017e` (== origin/main, clean
tree); docs-only closeout — no code, protocol, or runner change:
canonical `remote_windows.proto` sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
UNCHANGED in both trees):

**MERGED (FF) to main @ `0a5880c49a72f128f2fcff6eab77c38282ab5462`** (FF of
branch `agent/ORCH/HI-BOX-closeout`, 1 docs commit — this closing commit is
the SHA-citation follow-up and changes no build input). INTEGRATION
re-verify (HI-BOX-CLOSEOUT-INTEGRATION) at the MERGED revision `0a5880c`:
docs-only diff (7 files, 0 code), protocol sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c` unchanged
in both trees, token sweep 79/79 (every 40/64-hex in the added lines
resolves — 7 unique commits + 14 unique file hashes; zero 37-39-hex), all
code citations grounded (core/pairing.cpp:76-84, app/SessionAuth.hpp:200,
app/SessionAuth.cpp:586-594 + :66, app/PairedKeyStore.hpp:9-12,
win32/catalog/StartMenuSource.cpp:124-164, core/window_registry.cpp:450,
plan FR-12 line 374, remote_windows.proto:376), and DESKTOP-PC confirmed
STILL DOWN (ping `10 packets transmitted, 0 packets received, 100.0% packet
loss`; ssh `connect to host 192.168.100.139 port 22: Host is down`, rc=255).
FINAL STATE: closeout merged to main (FF @ `0a5880c…`), PC off, host staged
exe `66f6aeca…` at
`C:\rwh\release\6b9e7dba0276f3de8edeced6f495a30ff389ad2f\` — everything
ready for the human re-run (`USER-ACTIONS.md`, repo root).

**Closeout state.** The video fix (HI-BOX-VIDEO-FIX) is MERGED — code
head `94a9d97…` (share-gate re-evaluation on visibility transitions +
WGC periodic frame request via the RedrawWindow cadence thread +
resume-failure logging), branch-closing commit
`6b9e7dba0276f3de8edeced6f495a30ff389ad2f`, FF-merged to main, with
the independent integration re-verify at the merged SHA (local ctest
322/322 = 317 + 5 video-fix tests; full runner 368/368 + selftest
passed — verbatim `RWH` lines in the entry below). The CURRENT
production image is staged at
`C:\rwh\release\6b9e7dba0276f3de8edeced6f495a30ff389ad2f\rwh-host.exe`,
sha256
`66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be` —
re-verified on disk 2026-12-04 04:1x MSK via `Get-FileHash` (verbatim
output + the dir listing in the closeout record; the 94a9d97-dir
staging holds a code-identical image — docs-only delta between the
two SHAs). The OLD image `dec3167d…` (staged under
`C:\rwh\release\29a7a07…`) is what rwh-host.exe PID 13856 (interactive
session 3) was running until the shutdown below.

**PC shutdown (explicit user request: "turn off the pc").**
DESKTOP-PC was shut down on 2026-12-04: `shutdown /s /t 15` issued
via the approved SSH session at ~04:22 MSK (exit 0, no output —
normal); the machine went unreachable during session teardown
(ping 30% loss at 04:22:33, mid-shutdown) and is CONFIRMED DOWN:
ssh → `connect to host 192.168.100.139 port 22: Operation timed out`
(rc=255) + ping → `10 packets transmitted, 0 packets received,
100.0% packet loss` (04:23:09–04:23:30 MSK). The old-image process
(PID 13856) died with the shutdown — it was never stopped
separately. No host auto-start mechanism exists (verified read-only
2026-12-04: HKCU + HKLM `...\CurrentVersion\Run` contain only
ZeroTier/StealthSurf/Edge/Windows entries; HKLM WOW6432Node Run is
empty; `Get-ScheduledTask | Where-Object { TaskName -match
'rwh|RemoteWindows' }` → none) — the host is therefore started
MANUALLY at the PC's console (WoL is not configured for this PC —
physical power-on is required).

**HUMAN re-run PENDING (the only open item).** The one-time WGC
consent for the NEW image `66f6aeca…` is still outstanding (the
registry key
HKCU\...\CapabilityAccessManager\ConsentStore\appCapture does NOT
exist on the PC — consent was never granted for ANY image), and the
consent prompt can only be answered in the INTERACTIVE session — so
the re-run procedure (power on the PC → start the new image AT THE
PC CONSOLE, not over SSH → re-pair with a fresh 6-digit code →
launch an app (UGREEN NAS recommended) → answer the WGC consent
prompt → video + input round-trip) is recorded step by step in
`USER-ACTIONS.md` (repo root, "Re-run procedure" section).

**Docs fixed in this closeout.** The pairing.json doc bug:
`docs/TROUBLESHOOTING.md` §3.5 + §5 and `docs/SECURITY.md` described
a `%LOCALAPPDATA%\RemoteWindows\pairing.json` file the code NEVER
writes — pairing state is in-memory per process (derived session key
`core/pairing.cpp:76-84` → `app/SessionAuth.hpp:200`
`session_key_` → the in-memory refcounted `PairedKeyStore`,
`app/SessionAuth.cpp:586-594`, `app/PairedKeyStore.hpp:9-12`: "nothing
here writes keys to disk or to a log"); a host restart clears all
pairing state (fresh epoch/code). SECURITY.md's stale derivation
wording (`"rwpair1|" + code + "|" + nonce`) was corrected to the real
formula at the same time.

Last updated: 2026-12-04 (HI-BOX-VIDEO-FIX — H-MEDIA — branch
`agent/H-MEDIA/HI-BOX-VIDEO-FIX`, base main @
`1ffe88ef2e8873db8b40a5bb2ed94bb55f671e3a` (== origin/main, clean
tree); code + tests + this entry — no protocol change: canonical
`remote_windows.proto` sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
UNCHANGED in both trees, re-verified at branch head (the client
pinned snapshot matches byte-for-byte):
**Fixed the live-run "0 live frames / frozen screen on static
content" defect — the three root causes verified read-only by
HI-BOX-NOVIDEO-DIAG (live human run; host.log run window
2026-12-03 21:38–21:47Z).**

**Defect 1 (BLOCKING, live evidence): the capture-share gate was
evaluated only on the first Announce and never re-evaluated on
visibility transitions.** The gate ran only on the
Announce/Reannounce path (app/AppController.cpp:349-356 at the
base), requiring visible && !minimized at notification time — and
the announce itself carries NO visibility gate (app/
window_emitter.cpp:28-32 at the base: non-empty session id +
non-zero dims + dpi 25..400), so a window created hidden or
minimized IS announced to the client (the Mac creates a video
window) WITHOUT a capture session. The later hidden→visible /
minimize→restore transitions emit Update only (win32/windows/
Win32WindowSource.cpp:231-237, :196-213 at the base) and the gate
was NEVER re-run; the manager is a no-op for unshared windows
(core/capture_session_manager.cpp:556-557 at the base) — so such a
window stayed unshared forever: permanently blank video window,
zero frames, no WGC consent prompt (the consent gate is reached
only at surface start — win32/capture/WgcCaptureSource.cpp:252-295
at the base; the registry key
HKCU\...\CapabilityAccessManager\ConsentStore\appCapture did not
exist on the PC after the run), and — decisive — ZERO
capture/consent/encode/share_failed events anywhere in host.log
for the entire run window: the gate's `capture.share_failed` log
on EVERY failed attempt (app/AppController.cpp:357-363 at the
base) was simply never reached, i.e. the share was never even
attempted. Live matches: the UGREEN NAS window (video window on
the Mac, permanently BLANK, input forwarding worked) and one app
(app-9f9a0f17852b0ed6) whose window never appeared at all.

**Defect 2 (BLOCKING latent, verified read-only): no periodic frame
request — WGC delivers frames only on content change.** No
RequestFrameAsync anywhere in the host tree; WgcCaptureSource
relies on the change-driven FrameArrived delivery only, so a
static/idle window yields ZERO frames even with a Running surface
(all 10 announced windows report measured="0.000000" in the run —
actual emitted frames/span; "running" means registry membership
only, core/frame_rate_service.cpp:43-72 at the base). The on-demand
request API DOES NOT EXIST on this platform generation: verified
2026-12-04 against the installed SDK 10.0.26100.0 projection
(winrt/impl/windows.graphics.capture.1.h, winrt/impl/
windows.graphics.capture.2.h, cppwinrt v2.0.250303.5
winrt/windows.graphics.capture.h, um/
Windows.Graphics.Capture.Interop.h — no RequestFrame in any) AND
the live OS (build 26300) WinRT class reflection (StartCapture,
IsCursorCaptureEnabled, IsBorderRequired, DirtyRegionMode,
MinUpdateInterval, IncludeSecondaryWindows, ConfigurationIteration,
Dispose, IsSupported — no RequestFrame at runtime either).

**Defect 3 (MEDIUM latent, verified read-only): silent resume-time
surface-start failures.** The manager's minimize-resume path
counted the start failure in metrics only (core/
capture_session_manager.cpp:637-683, esp. :678-680 at the base) —
no log, no callback; the session stayed Paused until the next
minimize/restore transition, unobservable in host.log.

**Fixes as applied (branch head `94a9d97`):**
- **Fix 1** — the share decision moved into testable code:
  `core::explicitShareGate` (core/capture_session_manager.hpp:161 —
  the Announce/Reannounce conditions unchanged; Update added;
  Remove never shares). The app notification loop re-runs it on
  EVERY notification with the Update path additionally gated on
  "not yet shared" (app/AppController.cpp:369-371, in
  ProductionWindowSink::handleNotifications — the hook point; one
  hook covers BOTH delivery paths: the event-driven Update from
  SHOW/HIDE/STATECHANGE/LOCATIONCHANGE state refresh AND the ~2 s
  reconciliation scan (Win32WindowSource::Impl::RunScanCadence →
  registry reconcile → the same loop)). Already-shared windows are
  never re-shared on Update (the manager's own policy — pause/
  resume/geometry recreation — stays authoritative; startSession's
  unchanged-geometry early return keeps Announce re-asserts
  idempotent). The `capture.share_failed` logging is preserved
  verbatim (app/AppController.cpp:379).
- **Fix 2** — `CaptureSurfaceRequest` now carries the periodic
  frame-request cadence: `frame_request_fps` (static) +
  `frame_request_fps_live` (live re-query; core/capture_source.
  hpp:92,98). `CaptureManagerConfig::fps_target_resolver` (core/
  capture_session_manager.hpp:136) is applied at EVERY surface
  start and resume via `applyFrameRequestPolicy` (core/
  capture_session_manager.cpp:105; call sites :460 first start,
  :683 resume). The app wires the FrameRateService (app/
  AppController.cpp:650-653): the window's current target; a
  window with NO pacer entry yet (freshly shared, zero delivered
  frames — exactly the static-window defect) maps to the default
  60 so the cadence actually starts; an explicit client pause
  (entry exists, target 0) stays off (event-driven only). The WGC
  adapter realizes the cadence as a DEDICATED-thread forced-
  redraw tick — RedrawWindow(hwnd, NULL, NULL,
  RDW_UPDATENOW|RDW_ERASE) (win32/capture/WgcCaptureSource.cpp:
  628-659, the RedrawWindow call at :651) — re-queried live each
  tick, so a client frame_rate_request re-paces a RUNNING surface
  WITHOUT a restart (the adapter clamps targets above 60, the
  display-refresh ceiling); 0 = paused (the thread stays alive,
  re-checking at 100 Hz, until stop); a static-only request (no
  live callback) gets a fixed-rate fallback (:755-762). The
  dedicated thread is required by the session-0 SetTimer-
  never-ticks quirk. `frame_requests` added to the per-surface
  diagnostics (win32/capture/WgcCaptureSource.hpp:138; the stop
  line gains frame_req=). Content-change delivery is untouched
  (FrameArrived still fires on change — the cadence only adds
  frames when the window is static), and the FR-06 push-path
  pacer is unchanged.
- **Fix 3** — the manager's resume-time surface-start failure is
  now reported through the encoded sink: `onSurfaceResumeFailed`
  (core/capture_encoder.hpp:71, default no-op — existing sinks
  unaffected), fired unlock-before-callback (core/
  capture_session_manager.cpp:716-723); the session stays Paused
  and the next restore transition retries, exactly as before. The
  app surfaces it as the structured WARN event
  `capture.resume_failed` (window id + typed error token; the
  capture.share_failed conventions) via a delegating
  `ResumeFailureSink` (app/AppController.cpp:607-630, the log line
  at :627).

**Verification (runner verified at branch head `94a9d97` = the
code head; this docs-only follow-up commit changes no build
input, so every baseline stands at the branch head too):**
- macOS host: `cmake --build` clean + `ctest --output-on-failure`
  **322/322** (317 baseline + 5 new). Win32 app/capture targets
  are NOT RUN on macOS by definition — the runner build is the
  only compile check for them (a first runner round caught exactly
  one such gap: MSVC C2440 on the brace-initialized
  ResumeFailureSink — a class with virtual members is not an
  aggregate — fixed in `94a9d97`).
- Windows runner (DESKTOP-PC; pre-merge exception per the
  pc-coherence flow: branch pushed to origin, then over ssh at
  C:\rwh\pc-coherence `git fetch origin agent/H-MEDIA/HI-BOX-
  VIDEO-FIX` + `git checkout 94a9d97…` + `git rev-parse HEAD`
  confirmed): `build` → **RWH status=build_ok**; `unit-tests` →
  **RWH status=tests_ok** (ctest_exit=0; **100% tests passed out
  of 368** — 363 baseline + 5 new); `selftest` → **RWH
  status=selftest_ok** (selftest_exit=0; stable keys
  `{"selftest":true,"passed":true,"stage":"","port":47987,
  "reply_kind":"launch_result","envelopes":5,"pairing":"accepted",
  "reply_kinds":"hello;pairing_challenge;pairing_result;
  app_catalog;launch_result;launch_result","error":"","
  catalog_entries":3,"launch":"started","launch_unknown":
  "rejected","media_handshake":"accepted",
  "media_handshake_reject":"rejected","media_keyframe":"received",
  "media_packets":3}`); `package` → **RWH status=package_ok**
  (artifact_dir
  `C:\rwh\release\94a9d979baae99e6a7412125205541a1b1a0b199`):
  README.md sha256=29088ef8d50dd7553a3cb99380d8b04b89bab8998c7be3501411068f85ec9dbf,
  RELEASE_NOTES.md sha256=01ee86ac9644de0828aed00ee006b6a84d90d1b035484ff6e1d755aeb7f5f4fe,
  **rwh-host.exe sha256=66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be**
  (ROTATED from
  dec3167d921ef29ff9d5df5213133564e0ca542f67b6aa5a70a32636e43778d6
  — production C++ changed, as expected), SECURITY.md
  sha256=98e8b702f7a83eb491e82a7ff24805cdcf21f97a4d7f82cddcb3c270af5bb680,
  TROUBLESHOOTING.md
  sha256=a208d3ba7af41978fdcc9d8f2e3e5038c568829dc0bdbef954518255de1e1e65.
  The running rwh-host.exe (PID 13856, the old `dec3167d…` image)
  was NOT stopped for any step (package staged to the fresh
  per-SHA release dir); verified still running after the package.
- New tests (tests/capture_pipeline_test.cpp — 5, all in the
  portable suite, so they ran on BOTH macOS and the runner):
  `ExplicitShareGateStateMatrix` (the full gate matrix —
  Announce/Reannounce conditions unchanged: hidden/minimized/
  uncorrelated/child-control all false; Update: visible+session+
  top-level true, hidden/minimized/uncorrelated/child false;
  Remove never); `HiddenThenVisibleWindowIsSharedOnUpdate` (the
  UGREEN-NAS pattern end-to-end at the app seam — hidden create →
  unshared + zero surface starts, Show → shared + Running + one
  start, idempotency: further Updates on the shared window go
  through the manager's policy (minimize → Paused with no restart,
  restore → Running via the manager's resume start #2), plus a
  second hidden window in another session shared independently);
  `FrameRequestPolicyRidesTheSurfaceRequest` (target 30 on start,
  the LIVE callback re-paces to 10 without a restart, the resumed
  surface re-reads the current target); `FrameRequestPolicyAbsent
  IsEventDriven` (no resolver → frame_request_fps 0 + no callback
  — the pre-fix behavior every existing fixture relies on);
  `ResumeSurfaceStartFailureIsReported` (scripted start failure on
  the resume path → reported exactly once with the typed error
  (SourceClosed), session stays Paused + error metric counted, a
  later successful restore recovers with no duplicate report).

**NOT RUN (honest) — HUMAN re-run pending:** (a) the app-layer GUI
loop itself (ProductionWindowSink — a GUI path; the tests drive
the same decision seam, core::explicitShareGate + the manager);
(b) WGC live-frame behavior in the interactive session — session-
0 ctest cannot grant WGC consent, and consent is PER-IMAGE: the
NEW image `66f6aeca…` needs its own one-time consent grant (USER
ACTION) on first run in the user's session. The human re-run is
the UI verification: launch a hidden-then-shown app (e.g. UGREEN
NAS) → the video window must get live frames (no more permanent
blank); a static window must keep producing frames at the target
rate (evidence: the WGC stop-line frame_req= counter > 0 + the
client media_packets continuing); frame_rate_request still
re-paces a running window (the pacer governs the push path as
before); a forced resume failure (e.g. consent revoked mid-run)
now leaves a `capture.resume_failed` WARN in host.log.

**MERGED (FF) to main @
`6b9e7dba0276f3de8edeced6f495a30ff389ad2f`** (FF of branch
`agent/H-MEDIA/HI-BOX-VIDEO-FIX`, 3 commits — code `018ae21…`,
MSVC C2440 fix `94a9d97…` = the code head, this docs commit
`6b9e7db…` = the merged head; this closing commit is the
SHA-citation follow-up and changes no build input). INTEGRATION
re-verify (HI-BOX-VIDEO-FIX-INTEGRATION) at the MERGED revision
`6b9e7db`: full diff reviewed (gate state machine vs base —
Announce/Reannounce conditions unchanged, Update added, Remove
never; the app hook covers both delivery paths with the Update
re-share gated on not-yet-shared and `capture.share_failed`
preserved; the WGC cadence thread holds NO mutexes — it only
re-queries the resolver (FrameRateService lock alone), touches
atomics, and issues cross-process RedrawWindow — so the global
lock order impl_->mu → worker_mu → gate.mu_ is unaffected; the
resume callback fires unlock-before-callback, outside
impl_->mu; the 5 new tests assert the claims; all 40-hex
citations in this entry resolve), local ctest **322/322** at the
merged revision, and the FULL Windows runner sequence at the
merged SHA via `prepare`: `build` → **RWH status=build_ok**;
`unit-tests` → **RWH status=tests_ok** (ctest_exit=0; **100%
tests passed out of 368**); `selftest` → **RWH
status=selftest_ok** (selftest_exit=0; `"passed":true`);
`package` → **RWH status=package_ok** (artifact_dir
`C:\rwh\release\6b9e7dba0276f3de8edeced6f495a30ff389ad2f`);
**rwh-host.exe sha256=66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be**
— byte-identical to the `94a9d97` package (docs-only delta, as
expected); protocol sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
unchanged in both trees at the merged revision. The running
rwh-host.exe (PID 13856, the old `dec3167d…` image, staged under
`C:\rwh\release\29a7a07…`) was NOT stopped by the integration
(package staged to the fresh per-SHA dir; re-confirmed running
with its exe hash intact afterwards).
HUMAN re-run PENDING (see NOT RUN above) — consent for the NEW
image `66f6aeca…` is the user's one-time action.

Last updated: 2026-12-03 (HI-BOX-PREP + HI-BOX-DOCS-RECONCILE — docs
reconcile, ORCH — branch `agent/ORCH/HI-BOX-docs-reconcile`, base
main @ `29a7a07b06fb9d0adda6938672de5dc32a9c4446` (== origin/main,
clean tree); docs-only — no code, protocol, or runner change:
canonical `remote_windows.proto` sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
UNCHANGED in both trees; **MERGED (FF) to main @
`ca5fe79e8b1074f77ebc28a25ad65d37d262db24`** (FF of branch
`agent/ORCH/HI-BOX-docs-reconcile`, 1 commit — this entry + the 3
companion doc fixes; this closing commit is the SHA-citation
follow-up; the merged revision changes no build input, so every
baseline stands at the merged revision; INTEGRATION re-verify in
this closing commit — reviewed at branch head `ca5fe79` AND the
merged revision: 4/4 current-state spots state `dec3167d…` + the
FLAKE-CAP rotation rationale, 7/7 historical `da06e498…` records
untouched, 0 stale `release\9364cf3…` staging paths, protocol sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
both trees, ctest 317/317 at branch head AND merged revision;
runner NOT re-run — docs-only; borderline verdicts (confirmed-left,
no edits): (a) "Next tasks" T15 COMPLETE clause citing
`da06e498…` as the RW-H-025 (merged @ `01c9263`) package record =
accurate history at that SHA; (b) USER-ACTIONS header + T15 entry
citing main @ `66ec87a` as the recorded acceptance baseline =
accurate as-recorded state):
**Final `rwh-host.exe` image-rotation finding + current-state docs
reconciled.** The HI-BOX prep pass found the forward-looking docs
still citing the pre-FLAKE-CAP exe hash
`da06e4987551dab86bdf54cfa091304b931e8f1dbdcd188c193db99b2de0e60e`
as the v0.1.0 final artifact. The FLAKE-CAP merge
(`9364cf3a55381a3fe349092bfdb5bb81b99ed780`) changed PRODUCTION C++
(`core/capture_session_manager.*`), so the runner build image
rotated to
`dec3167d921ef29ff9d5df5213133564e0ca542f67b6aa5a70a32636e43778d6`;
the `29a7a07` build was a ninja no-op on byte-identical C++ inputs,
so this IS the image of the 363/363 + selftest-passed:true runner
evidence at `9364cf3`. Independently re-verified from disk by this
task (read-only, over ssh — the sole PC action): `Get-FileHash` of
`C:\rwh\release\29a7a07b06fb9d0adda6938672de5dc32a9c4446\rwh-host.exe`
→ `DEC3167D921EF29FF9D5DF5213133564E0CA542F67B6AA5A70A32636E43778D6`
(match, case-insensitive). The pre-FLAKE-CAP `da06e498…` value stays
in the RW-H-024/025 merge records (accurate history at their own
SHAs — untouched). Current-state statements reconciled to
`dec3167d…`: the T15 entry below (this file), the client
`docs/STATUS.md` cross-tree line, the host `docs/RELEASE_NOTES.md`
artifact manifest, and root `USER-ACTIONS.md` item 1 — which also
fixed a stale staging path: `C:\rwh\release\9364cf3…\` NEVER existed
on the PC (no `package` run at `9364cf3`); the real staged dir is
`C:\rwh\release\29a7a07…\` (the `9364cf3` citations in the merge/
runner records remain — those are code SHAs). One-time WGC consent
is per-IMAGE, so it is granted to THIS staged copy (the
`C:\rwh\build\rwh-host.exe` fallback is the same `dec3167d…` image).
Firewall: the "RemoteWindows Host" LAN-scoped inbound
47987/47988 rule (`docs/TROUBLESHOOTING.md` §2) was ABSENT on
DESKTOP-PC as of the prep pass; it was added on 2026-12-03 by this
task over ssh under explicit user authorization (the one granted PC
settings change for the HI-BOX run) and verified via `netsh
advfirewall firewall show rule name="RemoteWindows Host"` (Enabled,
Direction In, RemoteIP 10.0.0.0/8,172.16.0.0/12,192.168.0.0/16, TCP
47987,47988, Action Allow) + `netstat -ano | findstr ":47987 :47988"`
(no listener yet — the host is not running). Local sanity at this
branch head: `ctest` 317/317.

Last updated: 2026-12-03 (T15 FINAL ACCEPTANCE — agent portion, ORCH —
branch `agent/ORCH/T15-final-acceptance`, base main @
`66ec87a23fd50d2dcf18171ec1df4a56673aadf3` (== origin/main, clean
tree); docs-only — no code, protocol, or runner change: canonical
`remote_windows.proto` sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
UNCHANGED in both trees (the client pinned snapshot matches
byte-for-byte); **MERGED (FF) to main @
`bc26b38d360e498da98f26fbc40dee7274475c83`** (FF of branch
`agent/ORCH/T15-final-acceptance`; record commit @
`04e320656f8bcf4200dba32c2cd3833cc9063a42` — this entry +
`USER-ACTIONS.md` + the minor reconciles; the follow-up commit is the
SHA-citation commit; the merged revision changes no build input, so
every baseline below stands at the merged revision; INTEGRATION
re-verify in this closing commit — reviewed at branch head `bc26b38`
AND the merged revision: 317/317 ctest, client 2317/2317, probe
60/0/0, protocol sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c,
42/42 SHA sweep, `package_app.sh` comment-only, pairing facts grounded
at `app/SessionAuth.cpp:66`; runner NOT re-run — docs-only, evidence
quoted from the FLAKE-CAP record @
`9364cf3a55381a3fe349092bfdb5bb81b99ed780`; this commit also
reconciles the four pairing-count lines (USER-ACTIONS.md:83, client
`docs/TROUBLESHOOTING.md`:25, client `docs/STATUS.md`:605 + :361) to
the production 3/60/300):
**T15 Stage-11 release — v0.1.0 FINAL RELEASE-ACCEPTANCE (agent
portion COMPLETE).** The agent-executable portion of the v0.1.0
release program is complete, merged, and verified at main
`66ec87a23fd50d2dcf18171ec1df4a56673aadf3` (== origin/main). Final
merged chain (T15 + reliability tail): `d3900a1` (docs reconcile,
pre-T15) → `fd0a31d` RW-H-024 (runner `package` action + host
RELEASE_NOTES/TROUBLESHOOTING) → `c483af1` merge record → `01c9263`
RW-H-025 (package report ordering: SHA256 lines + artifacts first,
terminal `package_ok` LAST) → `4047ac6` merge record → `85efdb0`
RW-C-016 (client `tools/package_app.sh` + client release docs) →
`e9565a3` merge record → `514e62d` RW-C-017 (full `swift build -c
release` fix) → `0f3ce82` merge record → `2d27b1b` + `9364cf3`
FLAKE-CAP (capture-worker lost-wakeup production fix + its record) →
`66ec87a` merge record (the base of this entry — docs-only on the
FLAKE-CAP code head).

Final baselines (quoted from the integration merge records; the
Windows-runner lines are at CODE HEAD
`9364cf3a55381a3fe349092bfdb5bb81b99ed780` — the final main `66ec87a`
is a docs-only commit on top, so the runner evidence stands at the
final code state and is NOT re-run for this docs-only change):
- **Host macOS** (standard build dir `remote-windows-host/build`,
  RelWithDebInfo): **317/317 ctest** — re-verified at the FLAKE-CAP
  code head `9364cf3` AND re-run at main `66ec87a` ("100% tests passed
  out of 317"); re-run again at this branch head (Local sanity below).
- **Host Windows** (DESKTOP-PC runner, verbatim `RWH` lines at
  `9364cf3`): `RWH status=prepared` + `RWH sha=9364cf3a55381a3fe349092bfdb5bb81b99ed780`;
  `RWH status=build_ok`; `100% tests passed out of 363` + `RWH
  status=tests_ok` (test 363
  `MediaE2E.RealWindowToH264OverMediaChannel` honest-skip in session 0
  — WGC consent-gated, by design); selftest JSON
  `{"selftest":true,"passed":true,...,"pairing":"accepted","media_handshake":"accepted","media_handshake_reject":"rejected","media_keyframe":"received","media_packets":3}`
  + `RWH status=selftest_ok`; `RWH status=ok`, `RWH host=DESKTOP-PC`.

Flake class — RESOLVED at the root (3 members, each regression-pinned
with before/after counts in the entries above):
1. **RW-H-016** — H-MEDIA media handshake/challenge async counters:
   PRODUCTION fix (atomic visibility); counters never weakened.
2. **FLAKE-HNET** — H-NET signaling malformed-frame counter:
   TEST-TIMING fix (bounded wait on a persistent fact; no fixed
   sleep).
3. **FLAKE-CAP** — capture-worker LOST WAKEUP (PRODUCTION):
   `notifyWorker()` pairing at all 8 notify sites + fixed lock order
   `impl_->mu → worker_mu → gate.mu_`; reproduced pre-fix at
   iteration 7129 under the 18-core peg (≈1.4e-4/iteration); post-fix
   24,537/24,537 same-condition + 50/50 targeted under load +
   3×317/317 no-load + 3×317/317 under-load.

Release artifact + contract hashes (the release values; the full
verbatim `RWH artifact=` manifests are in the RW-H-024/025 entries
above):
- `rwh-host.exe` sha256
  `dec3167d921ef29ff9d5df5213133564e0ca542f67b6aa5a70a32636e43778d6`
  — image rotated by the FLAKE-CAP production change
  (`9364cf3`, `core/capture_session_manager.*`); `da06e498…` remains
  the pre-FLAKE-CAP value (see the RW-H-024/025 records). Final
  artifact verified on disk at the `29a7a07` staging (Get-FileHash)
  and is the image of the 363/363 + selftest-passed:true runner
  evidence.
- Canonical protocol `remote_windows.proto` sha256
  `e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
  — unchanged across the whole program (client pinned snapshot
  matches).
- Runner script `tools/windows_runner.ps1` sha256
  `9a9c44b4a69791cd25fd1ee16368a963f99f9c1ad35b3a1dd232969121c1dfae`
  (10242 B) — PC copy `C:\rwh\rwh-runner.ps1` == repo.

Human-gated remainder (the HUMAN half of the v0.1.0 acceptance —
consolidated in the NEW root `USER-ACTIONS.md`, this change): (1)
one-time WGC consent for the production `rwh-host.exe` (DESKTOP-PC,
interactive session); (2) real cross-machine WGC E2E (Mac mini →
DESKTOP-PC, 47987 + 47988); (3) real UI on a display; (4)
real-machine power + display-state spot checks; (5) (optional)
named-app input round-trip; (6) (optional) second-Mac spot check.

Honest limitations (v0.1.0, as in `docs/RELEASE_NOTES.md`): the
signaling/control channel (47987) is PLAINTEXT in v0.1.0 (pairing
handshake HMAC-authenticated, media AES-256-GCM; the TLS upgrade of
47987 is the documented next hardening step — `SECURITY.md` /
ADR-0001); `MediaE2E.RealWindowToH264OverMediaChannel` honest-skip in
session 0 (WGC consent-gated — live capture is human-gated,
`USER-ACTIONS.md` item 1); code signing / notarization N/A on the host
(the client-side ad-hoc-signing limitation is recorded in the client
tree). Win32 app targets are NOT RUN on macOS by design (AGENTS.md) —
never PASS.

Local sanity at this branch head (confirms the record matches the live
state; docs-only change, no build inputs touched): ctest → 317/317
("100% tests passed out of 317"); canonical protocol sha256 unchanged;
`git diff main` = exactly 4 files (root `USER-ACTIONS.md` NEW, both
`docs/STATUS.md`, client `tools/package_app.sh` COMMENT-ONLY).

---

Last updated: 2026-12-03 (FLAKE-CAP, H-MEDIA — branch
`agent/H-MEDIA/FLAKE-CAP`, base main @
`0f3ce82f4cbfd2f1fe68bcaacb7b89dc1b768681`;
**MERGED (FF) to main @ `9364cf3a55381a3fe349092bfdb5bb81b99ed780`**
(branch head verified at the EXACT sha via `git rev-parse` + clean
tree; fast-forward, 2 commits — code @ `2d27b1b` + this entry @
`9364cf3`; the INTEGRATION task independently re-verified at the
branch head BEFORE merging AND at the merged revision — see below):
**FLAKE-CAP / `CapturePipeline.SourceClosedIsolatesSessionsAndRecreates`
flake class — RESOLVED at the root: a PRODUCTION race (session-worker
LOST WAKEUP in the capture pipeline), fixed in
`core/capture_session_manager.{hpp,cpp}`; the test itself was CORRECT
and is unchanged in behavior (its 5 s bounded wait IS the regression
pin; a documentation comment was added at the pin site). NO assertion
weakened, NO fixed sleep introduced, NO protocol change (canonical
remote_windows.proto sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
UNCHANGED).**

Observation (honest, from RW-H-025-INTEGRATION, 2026-12-03): at branch
head `01c9263` the first local full `ctest` run failed ONCE —
`CapturePipeline.SourceClosedIsolatesSessionsAndRecreates` — GREEN in
isolation AND GREEN on the full-suite re-run (recorded in the RW-H-025
entry as pre-existing; the diff under test was scripts/docs only).
FLAKE-CAP re-exposed, classified, and root-caused it.

Reproduction (base `0f3ce82` = main head; the test file + the capture
pipeline are BYTE-IDENTICAL to `01c9263`): the prescribed 18-core peg
(18× `yes > /dev/null`, one per core, all cores saturated; PIDs
recorded, always killed, `ps` verified 0 remaining after every
campaign) did NOT re-expose the window in the standard campaigns:
targeted `--repeat until-fail:100` + `:200` = **300/300 green**;
full-suite `--repeat until-fail:10` = **10×317/317 green**; an
oversubscribed 36-spinner peg: **200/200 targeted green**. A
time-bounded DIRECT-BINARY campaign (same 18-core peg, 1100 s) FAILED
at **iteration 7129** (≈1.4e-4/iteration — the predicted
low-probability window), with the failure:
`capture_pipeline_test.cpp:835: Failure — waitFor([&] { return
fx.mgr->metrics(idA).frames_delivered >= 2; }) Actual: false
Expected: true (5017 ms)` — the test's bounded wait on A's
POST-RECREATION delivery timed out because A's recreated worker never
woke for frame 2.

Classification: **PRODUCTION race (NOT a test-timing gap)**. The state
the waiting side reads is read for CONTROL FLOW, not telemetry: the
session worker's loop decides "process the queued frame" / "exit" from
`stop_worker || gate.depth() > 0` (pre-fix
`core/capture_session_manager.cpp:369-371`). The state itself is
correctly guarded (atomic flag + the gate's own mutex — no
memory-visibility bug); the defect is the condition-variable PROTOCOL:
the worker waits on `worker_cv` with `worker_mu` held (its predicate
check and futex block are mutually exclusive only with other
`worker_mu` holders), but EVERY producer issued
`worker_cv.notify_all()` while holding only `impl_->mu` — frame path
`onCapturedFrame` (:680) and the stop/recreate paths (:110, :115,
:273, :439, :203, :707, :733). A notify issued that way can land in
the waiter's predicate-evaluation → futex-block window (widened by
descheduling under load): the worker then blocks FOREVER with the
frame already queued. For a non-final frame the next notify
self-heals; for the LAST frame before any further event (A's frame 2
after the SourceClosed recreation) the worker is stuck until the
test's bounded wait times out — the observed 1-in-N full-suite
failure (green in isolation + green on re-run: the deschedule simply
did not land in the window). A longer bounded wait in the test cannot
fix this (no notify ever comes for the stuck worker) — hence the fix
belongs in production.

Fix (production, media pipeline — `core/capture_session_manager.*` is
the RW-H-011 (H-MEDIA) capture pipeline; note for integration: the
directory-level ownership table lists `core/` under H-FOUND/H-NET, so
the integration step should confirm this attribution — the file's
history is exclusively H-MEDIA tasks: 078ea4c (RW-H-011), 4d139a7
(WGC adapter), 90302cc (RW-H-023 H-NET/H-MEDIA)):
(1) New `CaptureSessionManager::notifyWorker(Session&)`
(`capture_session_manager.cpp:136-143`): the `notify_all` is issued
while holding `worker_mu`, pairing the notify with the wait's lock —
the lost-wakeup window is then UNREACHABLE: either the state change
happened before the waiter's predicate (predicate sees it, no block)
or the notify waits for `worker_mu` until the waiter atomically
blocks. All 8 notify sites now route through it (INTEGRATION-audited
count: frame path `onCapturedFrame` + 2 `stopSessionLocked` + 2
`startSession` + `unshareWindow` + 2 `onSourceError`; 0 raw
`worker_cv.notify_all` calls remain outside `notifyWorker`); the
state changes
(stop_worker / gate discard) stay under the manager lock — only the
notify moves.
(2) The worker's throttle-drop path no longer nests `worker_mu` →
`impl_->mu` (it releases `worker_mu` before taking the manager lock)
— this fixes the lock order to `impl_->mu -> worker_mu -> gate.mu_`
required by (1); all `worker_mu`/`impl_->mu` acquirers were reviewed
for the inversion (none remain — the pre-existing nesting would have
been an ABBA deadlock with the new notify order).
Behavior is UNCHANGED (same events, same counters, same states — only
the wakeup is now reliable); NO counter weakened; NO fixed sleep
anywhere in the fix.

Verification (branch head; standard build dir, RelWithDebInfo):
- Targeted under 18-core peg: pre-fix 300/300 (masked) and the
  1100 s direct-binary campaign FAILED @7129; post-fix
  **50/50 `--repeat until-fail:50` = 0 failures** + the SAME 1100 s
  direct-binary campaign: **24,537/24,537 = 0 failures** (3.4x the pre-fix exposure that failed).
- Full suite: pre-fix baseline **317/317** no-load; post-fix
  **3×317/317 NO-LOAD + 3×317/317 UNDER 18-CORE LOAD** (all green).
- Spinners: every campaign recorded its PIDs; the harness verified
  `ps` shows 0 remaining `yes` processes after each campaign.
- Protocol sha256
  e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
  UNCHANGED.

INTEGRATION re-verification (independent, at the EXACT branch head
`9364cf3`, clean tree, `git rev-parse` confirmed — BEFORE merging):
- Scope (diff vs base `0f3ce82`): EXACTLY 4 files —
  `core/capture_session_manager.cpp`, `core/capture_session_manager.hpp`,
  `tests/capture_pipeline_test.cpp` (a documentation comment ONLY at
  the regression-pin site — no logic/assertion change), and
  `docs/STATUS.md` (this entry). No secrets.
- Lock-order audit (INTEGRATION, full post-fix file re-read):
  `notifyWorker()` pairs the `notify_all` with the wait's lock
  (`worker_mu`); the state changes (atomic `stop_worker` /
  `gate.discard()`) precede the notify in program order and the
  predicate reads them via the atomic + `gate.mu_`, so the
  lost-wakeup window is unreachable. The fixed lock order
  `impl_->mu -> worker_mu -> gate.mu_` (under the consistent
  `teardown_mu -> impl_->mu`) holds at EVERY acquirer — no path
  acquires `impl_->mu` while holding `worker_mu` (the pre-fix
  throttle-drop inversion `worker_mu -> impl_->mu` is removed; it
  would have been an ABBA deadlock with the new notify order), and
  `FrameGate` is self-contained (its `mu_` never nests outward).
  NO behavior change beyond wakeup correctness: no counter/state
  semantics altered, nothing weakened, no fixed sleep.
- macOS at the branch head (standard build dir, current at
  `9364cf3` — ninja: no work to do): **317/317 ctest no-load**;
  under the 18-core peg (18× `yes > /dev/null`, PIDs recorded):
  targeted `-R '.*SourceClosed.*' --repeat until-fail:25` =
  **25/25 `CapturePipeline.SourceClosedIsolatesSessionsAndRecreates`
  + 25/25 `CapturePipeline.SourceClosedExhaustsBoundedAttempts`
  (50/50 iterations, 0 failures)**; ONE full suite under the same
  load = **317/317**. Spinner audit: `pgrep -x yes` = 0 remaining
  after every campaign.
- Protocol: canonical remote_windows.proto sha256
  e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
  UNCHANGED; the client pinned snapshot matches it byte-for-byte.

OWNERSHIP ADJUDICATION (INTEGRATION): the root AGENTS.md directory
table lists `core/` under H-FOUND/H-NET, but the file's COMPLETE
history is exclusively the media/capture pipeline: `078ea4c`
(RW-H-011 Stage 1 — CREATED the file), `4d139a7` (RW-H-011 Stage 2,
WGC adapter), `90302cc` (RW-H-023 — the H-MEDIA `onWindowReleased`
release call at every session-release site), + this fix (H-MEDIA
FLAKE-CAP task). VERDICT: `core/capture_session_manager.*` is
H-MEDIA-owned (module-level ownership of the capture-session/media
pipeline; the directory table is coarse). The implementer's
attribution is CONFIRMED. No AGENTS.md edit (a house-rules change is
an ORCH matter, out of scope here).

Windows runner (DESKTOP-PC, at the MERGED revision — `prepare
9364cf3` fetched from origin/main): `RWH status=prepared` +
`RWH sha=9364cf3a55381a3fe349092bfdb5bb81b99ed780`; `build` ->
`RWH status=build_ok`; `unit-tests` -> **`100% tests passed out of
363`** (`RWH ctest_exit=0`, `RWH status=tests_ok` — the SHARED
CapturePipeline tests run here too; test 363
`MediaE2E.RealWindowToH264OverMediaChannel` honest-skip in session 0,
WGC consent-gated by design); `selftest` -> JSON `"passed":true`
(`pairing:accepted`, `media_handshake:accepted`,
`media_handshake_reject:rejected`, `media_keyframe:received`,
`media_packets:3`), `RWH selftest_exit=0`, `RWH status=selftest_ok`
(the pipeline-behavior canary: pairing/launch/media-handshake);
runner healthy: `RWH status=ok` (`RWH host=DESKTOP-PC`, no orphans).
Post-merge macOS re-run at main @ `9364cf3`: **317/317 ctest**
(standard build dir).

Flake class status: the `CapturePipeline.SourceClosedIsolatesSessionsAndRecreates`
flake class is RESOLVED at the root (production lost-wakeup; notify
now paired with the wait's lock). No other flake member was observed
during any FLAKE-CAP campaign (all other tests green in every
full-suite run, loaded or not).

Residual (honest): the race is LOW-RATE (pre-fix exposure ≈1.4e-4/
iteration under the 18-core peg; the standard campaigns MASKED it —
300/300 targeted + 10×317/317 full green pre-fix). The post-fix
campaigns (implementer 50/50 targeted under load + 24,537/24,537
same-condition longrun + 3×317 no-load + 3×317 under load;
INTEGRATION 50/50 targeted + 317/317 full under load) BOUND the
residual — they do not eliminate it. Any future hit of this member
should be treated as a REGRESSION signal for the notify pairing, not
re-classified as pre-existing.

---

Last updated: 2026-12-03 (RW-H-025, H-FOUND — branch
`agent/H-FOUND/RW-H-025`, base main @
`c483af1d57385a5290864a83ce2e5764c973c187`;
**MERGED (FF) to main @
`01c9263c11dbd0b472b5c566212838f0c9a683b7`** (branch head verified at
the EXACT result_sha via `git rev-parse` + clean tree; fast-forward, 2
commits — the 2nd docs-only; the INTEGRATION task independently
re-verified at the branch head BEFORE merging and at the MERGED
revision — merge record in the INTEGRATION bullet below):
**T15 Stage-11 release — HOST half: RW-H-024 integration-defect fix —
the runner `package` action's report ordering (host tree only; the
canonical protocol is UNCHANGED, sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c; the
client tree is UNTOUCHED).**

RW-H-025 (H-FOUND) — package-action report ordering (minimal diff —
the package action's reporting order only; every other action and every
other line of the runner is byte-identical):
- **Defect fixed (integration finding on RW-H-024):** in
  `tools/windows_runner.ps1` the `package` action emitted
  `RWH status=package_ok` BEFORE the SHA256 loop (its success condition
  was "all 5 files present + copied"); a hash failure inside the loop
  would have APPENDED `RWH status=package_failed` to a report that
  already contained `package_ok`. A machine-readable report must
  contain exactly one terminal status line, and `package_ok` only when
  complete.
- **Fix (reporting order only — the ok-path file list, paths, and line
  contents are unchanged):** the 5 staged files are verified + copied
  exactly as before (`C:\rwh\release\<sha>\` staging scheme, file list,
  allow-list, prepared-checkout guard, and 25-minute watchdog all
  untouched); each SHA256 is now computed FIRST, accumulating the
  per-file `RWH artifact=<filename> sha256=<64-hex>` lines (sorted by
  filename, as before) in a variable; the manifest lines are emitted
  only after every copy + hash succeeded, with the terminal status
  line LAST: `RWH sha=` (first line, unchanged) →
  `RWH artifact_dir=` → the 5 `RWH artifact=` lines →
  `RWH status=package_ok` → exit 0. On ANY failure (missing file, copy
  failure, hash failure) the accumulated lines are never emitted and
  the existing catch emits `RWH status=package_failed` +
  `RWH reason=<which file/step>` + exit 2 — no `package_ok` line exists
  anywhere in that path (code-reviewed; no fault injection was added to
  the runner, out of scope). PS 5.1 discipline unchanged (top-level
  `exit` codes, child output via Write-Host, no `exit { scriptblock }`).
- **Evidence (task-branch code head
  `1b0b135716d79d18a0e6d79584b6454c0bf2fd15`, branch
  `agent/H-FOUND/RW-H-025` pushed to origin):** runner re-uploaded to
  `C:\rwh\rwh-runner.ps1` (base64 chunks, PS 5.1 FileStream-Append) —
  local sha256 `9a9c44b4a69791cd25fd1ee16368a963f99f9c1ad35b3a1dd232969121c1dfae`
  == remote `Get-FileHash` (recorded byte-for-byte, 10242 bytes),
  verified BEFORE any action; local parse check
  `pwsh -NoProfile [scriptblock]::Create(...)` OK. PC-side
  `git fetch origin agent/H-FOUND/RW-H-025` + `git checkout 1b0b135…`
  (`git rev-parse HEAD` = the exact SHA); the previously built
  `C:\rwh\build\rwh-host.exe` verified present with sha256
  `da06e4987551dab86bdf54cfa091304b931e8f1dbdcd188c193db99b2de0e60e`
  (UNCHANGED build inputs — script + docs only — so NO rebuild).
  `windows-runner.sh package` (verbatim): `RWH sha=1b0b135716d79d18a0e6d79584b6454c0bf2fd15`,
  `RWH artifact_dir=C:\rwh\release\1b0b135716d79d18a0e6d79584b6454c0bf2fd15`,
  `RWH artifact=README.md sha256=29088ef8d50dd7553a3cb99380d8b04b89bab8998c7be3501411068f85ec9dbf`,
  `RWH artifact=RELEASE_NOTES.md sha256=252734876bc4128ed73f2e20ce8b15c2cda2ed73f78260040e0255cc71a45511`,
  `RWH artifact=rwh-host.exe sha256=da06e4987551dab86bdf54cfa091304b931e8f1dbdcd188c193db99b2de0e60e`
  (BYTE-IDENTICAL to the fd0a31d staged exe), `RWH
  artifact=SECURITY.md sha256=98e8b702f7a83eb491e82a7ff24805cdcf21f97a4d7f82cddcb3c270af5bb680`,
  `RWH artifact=TROUBLESHOOTING.md sha256=a208d3ba7af41978fdcc9d8f2e3e5038c568829dc0bdbef954518255de1e1e65`,
  and — exactly one terminal status line, LAST —
  `RWH status=package_ok` (exit 0). All 4 doc hashes match the fd0a31d
  manifest. Reasoning note: the docs-only commit that FOLLOWS this code
  head changes no build inputs and no staged manifest — `STATUS.md` is
  NOT among the 5 staged artifacts — so the manifest above remains the
  canonical manifest for this branch. Final `status` →
  `RWH status=ok` (runner healthy, no orphaned builds).
- **Local (macOS):** `cmake --build` (ninja: no work to do — script-
  only change) + `ctest` → **317/317** (9.16 s); canonical protocol
  sha256 e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
  UNCHANGED. Win32 targets NOT RUN on macOS by design (AGENTS.md).
- **INTEGRATION (independent re-verification, 2026-12-03; separate
  INTEGRATION-role task, no candidate edits):** at the EXACT branch
  head `01c9263c11dbd0b472b5c566212838f0c9a683b7` (`git rev-parse`,
  clean tree; local + origin branch refs both at this SHA): diff scope
  re-confirmed — `git diff --stat c483af1 01c9263` = exactly 2 files
  (`tools/windows_runner.ps1` + `docs/STATUS.md`); the runner diff is a
  SINGLE hunk inside the `package` action's report tail (the per-file
  `RWH artifact=` lines are accumulated by the `$artifactLines =
  foreach …` assignment — `emit` output inside the loop is captured,
  not printed — and emitted only in step (4) after every copy + hash
  succeeded, with the terminal `RWH status=package_ok` line LAST; any
  failure throws before step (4) so the existing catch emits
  `RWH status=package_failed` + reason + exit 2 with the accumulated
  lines suppressed — no `package_ok` line exists anywhere on the
  failure path, verified by control-flow read; allow-list,
  prepared-checkout guard, staging path scheme, file list, watchdog,
  and ALL other actions byte-identical per the full-file diff). The
  STATUS.md entry scanned — no pairing codes/keys/credentials.
  Canonical protocol sha256
  e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
  UNCHANGED at the branch head; the Client pinned snapshot is
  identical. `git diff --stat fd0a31d 01c9263` shows ONLY
  `windows_runner.ps1` + `docs/STATUS.md` — the C++/protocol/build
  inputs are byte-identical to the fully-verified `fd0a31d` revision.
  Repo `windows_runner.ps1` at branch head sha256
  `9a9c44b4a69791cd25fd1ee16368a963f99f9c1ad35b3a1dd232969121c1dfae`
  (10242 B) == the PC copy `C:\rwh\rwh-runner.ps1` `(Get-FileHash
  …).Hash` (verified BEFORE any action). Local (macOS) at the EXACT
  branch head: first ctest run 316/317 with one failure —
  `CapturePipeline.SourceClosedIsolatesSessionsAndRecreates` — GREEN in
  isolation AND GREEN on a full-suite re-run after the failure ⇒
  pre-existing flake, not a regression (the diff contains no C++ at
  all); final local state **317/317**. FF-merged to main @
  `01c9263c11dbd0b472b5c566212838f0c9a683b7`, pushed to origin/main
  (main == origin/main before the docs merge-record commit).
  MERGED-revision verification on DESKTOP-PC, verbatim `RWH` lines in
  emitted order: `prepare 01c9263…` → `RWH status=prepared` + `RWH
  sha=01c9263c11dbd0b472b5c566212838f0c9a683b7`; `build` → `RWH
  status=build_ok`; `unit-tests` → **`100% tests passed out of
  363`** (58.37 s; the session-0 consent-gated
  `MediaE2E.RealWindowToH264OverMediaChannel` honest-SKIPs by design —
  no real WGC), `RWH ctest_exit=0`, `RWH status=tests_ok`; `selftest`
  → JSON `"passed":true` (pairing:accepted, launch:started,
  launch_unknown:rejected, media_handshake:accepted,
  media_handshake_reject:rejected, media_keyframe:received,
  media_packets:3), `RWH selftest_exit=0`, `RWH status=selftest_ok`;
  `package` → `RWH sha=01c9263c11dbd0b472b5c566212838f0c9a683b7`,
  `RWH artifact_dir=C:\rwh\release\01c9263c11dbd0b472b5c566212838f0c9a683b7`,
  then the 5 artifact lines sorted by filename: `RWH
  artifact=README.md sha256=29088ef8d50dd7553a3cb99380d8b04b89bab8998c7be3501411068f85ec9dbf`,
  `RWH artifact=RELEASE_NOTES.md
  sha256=252734876bc4128ed73f2e20ce8b15c2cda2ed73f78260040e0255cc71a45511`,
  `RWH artifact=rwh-host.exe
  sha256=da06e4987551dab86bdf54cfa091304b931e8f1dbdcd188c193db99b2de0e60e`
  (BYTE-IDENTICAL to the fd0a31d staged exe — the fresh merged-revision
  build from byte-identical C++ sources reproduced it exactly), `RWH
  artifact=SECURITY.md
  sha256=98e8b702f7a83eb491e82a7ff24805cdcf21f97a4d7f82cddcb3c270af5bb680`,
  `RWH artifact=TROUBLESHOOTING.md
  sha256=a208d3ba7af41978fdcc9d8f2e3e5038c568829dc0bdbef954518255de1e1e65`
  — and, proving the terminal ordering, EXACTLY ONE `RWH
  status=package_ok`, as the LAST line after all five `RWH artifact=`
  lines (exit 0). Final `status` → `RWH status=ok` (runner healthy, no
  orphaned builds; one benign rc=255 SSH transport death during a
  `status` call, succeeded on retry per the documented rule). Local
  re-check after the merge (main @ 01c9263): **317/317** (10.38 s).
  Reasoning note: the docs-only merge-record commit that FOLLOWS this
  revision changes no build inputs and no staged manifest —
  `STATUS.md` is NOT among the 5 staged artifacts — so the
  `C:\rwh\release\01c9263…\` manifest above remains the canonical
  release manifest for this revision.

---

Last updated: 2026-12-03 (RW-H-024, H-FOUND — branch
`agent/H-FOUND/RW-H-024`, base main @
`d3900a1ab9498af2b787c8128b0693a18f1cb0e4`;
**MERGED (FF) to main @
`fd0a31d3dbb34ac3a5991eca9c9837fe0bac51f9`** (branch head verified at
the EXACT result_sha via `git rev-parse` + clean tree; fast-forward, 2
commits — the 2nd docs-only; the INTEGRATION task independently
re-verified at the branch head BEFORE merging and at the MERGED
revision — merge record in the INTEGRATION bullet below):
**T15 Stage-11 release — HOST half: reproducible Windows Host release
packaging — IMPLEMENTED + VERIFIED (host tree only; the canonical
protocol is UNCHANGED, sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c; the
client tree is UNTOUCHED).**

RW-H-024 (H-FOUND) — release-packaging runner action + release docs:
- **Runner action (ADDITIVE; existing actions keep byte-identical
  behavior):** new allow-listed `package` action in
  `tools/windows_runner.ps1` (PC copy `C:\rwh\rwh-runner.ps1`
  re-uploaded, byte-identical) + `tools/windows-runner.sh` passthrough.
  The action requires a prepared checkout, emits
  `RWH sha=<checked-out 40-hex>` first, then: (1) stages into
  `C:\rwh\release\<40-hex>\` (that exact path removed if present);
  (2) copies the built `C:\rwh\build\rwh-host.exe` (the single-config
  Ninja generator's output path — the same fixed path the selftest
  action executes) + the checkout docs README.md, docs/SECURITY.md,
  docs/TROUBLESHOOTING.md, docs/RELEASE_NOTES.md; (3) SHA256 of every
  staged file; (4) emits `RWH status=package_ok`,
  `RWH artifact_dir=…`, then ONE `RWH artifact=<filename>
  sha256=<64-hex>` line per file, sorted by filename. Fixed paths only
  (derived from the prepared checkout + the validated 40-hex SHA — no
  user-supplied string reaches the shell); on ANY failure an honest
  `RWH status=package_failed` + reason line + non-zero exit — never a
  `package_ok` without every hash present. Same allow-list mechanics as
  the other actions (`[ValidateSet]` + prepared-checkout guard); inside
  the existing 25-minute watchdog.
- **Docs:** NEW `docs/RELEASE_NOTES.md` (v0.1.0 MVP entry: scope, exact
  build commands (Mac portable + Windows runner), the release-config
  note — RelWithDebInfo is the product release config (the pinned
  runner invocation), artifact manifest (staged hashes), protocol
  v0.1.0 + canonical sha256, ports 47987/47988 + LAN-only/no-internet
  posture, honest known-limitations list pointing at the HUMAN-gated
  acceptance items) and NEW `docs/TROUBLESHOOTING.md` (runner/SSH
  connectivity + the rc=255 benign-transport-death note, firewall for
  47987/47988 LAN-scoped only per docs/SECURITY.md, pairing flow (tray
  "Show pairing code...", 300 s code TTL, rotation on consume/expiry,
  3 failures → 60 s lockout), WGC consent (per-image,
  session-0-incompatible; the production exe consent is a one-time USER
  action, never automated), log location
  (%LOCALAPPDATA%\RemoteWindows\host.log) + the live-process
  full-buffered-log caveat, session-0 vs interactive differences
  (tray icon, capture, GUI tests), hung-runner triage (read-only
  first; kill the test exe, then ctest, then the local job), and the
  netfix_wired boot-time wired-IP note). No secrets, no pairing codes,
  no credentials in either doc.
- **Root `.gitignore`:** added `build-release/` (decision: it was NOT
  covered — only `build/` is — and showed as untracked).
- **Local (macOS, branch head):** `cmake --build
  remote-windows-host/build -j && ctest --test-dir
  remote-windows-host/build --output-on-failure` → build exit 0 +
  **317/317** (9.65 s). Canonical protocol sha256
  e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
  (verified).
- **Windows runner (DESKTOP-PC; task-branch pre-merge verification):**
  runner script re-uploaded chunked-base64; remote
  `(Get-FileHash 'C:\rwh\rwh-runner.ps1' -Algorithm SHA256).Hash` ==
  the local repo `windows_runner.ps1` sha256
  `996d244d3560495524da1326c96dc1e98b24f6a4bb71d96f35616cd498db98b4`
  (byte-identical) BEFORE any action. Checkout: `git fetch origin
  agent/H-FOUND/RW-H-024` + `git checkout
  14a58c8fbc9d6556fa22101c230cf44f16cb5caa`, `git rev-parse HEAD` =
  `14a58c8fbc9d6556fa22101c230cf44f16cb5caa` (clean tree). Allow-listed
  actions at this EXACT SHA:
  - `status` → `RWH status=ok`, `RWH host=DESKTOP-PC`, `RWH
    cmake=cmake version 4.5.1`, `RWH ninja=1.13.2`, `RWH git=git
    version 2.54.0.windows.1` (the MSVC/SDK side: the runner's pinned
    VS Build Tools 2026 18.8 / MSVC 14.51 / Windows SDK 10.0.26100.0).
  - `build` → `RWH status=build_ok`
  - `unit-tests` → **`100% tests passed out of 363`** (58.52 s; the
    session-0 consent-gated `MediaE2E.RealWindowToH264OverMediaChannel`
    honest-SKIPs by design — no real WGC), `RWH ctest_exit=0`, `RWH
    status=tests_ok`
  - `selftest` → JSON `"passed":true` (pairing:accepted,
    launch:started, launch_unknown:rejected, media_handshake:accepted,
    media_handshake_reject:rejected, media_keyframe:received,
    media_packets:3), `RWH selftest_exit=0`, `RWH status=selftest_ok`
  - `package` → `RWH status=package_ok`, `RWH
    artifact_dir=C:\rwh\release\14a58c8fbc9d6556fa22101c230cf44f16cb5caa`
    + the 5 artifact lines (sorted by filename): README.md
    `29088ef8d50dd7553a3cb99380d8b04b89bab8998c7be3501411068f85ec9dbf`,
    RELEASE_NOTES.md
    `f1c3c6e59e1fae4ef721f7eb6ff8ae45a345cb3158828cf7eab61ddc41751ae1`,
    rwh-host.exe
    `da06e4987551dab86bdf54cfa091304b931e8f1dbdcd188c193db99b2de0e60e`,
    SECURITY.md
    `98e8b702f7a83eb491e82a7ff24805cdcf21f97a4d7f82cddcb3c270af5bb680`,
    TROUBLESHOOTING.md
    `a208d3ba7af41978fdcc9d8f2e3e5038c568829dc0bdbef954518255de1e1e65`.
    Note (honest): the docs stage with CRLF line endings from the
    Windows checkout, so their staged hashes differ from the LF
    working-tree hashes on the Mac; the runner's `RWH artifact=...`
    lines are the canonical manifest (plan §18.5).
  - **Docs-only follow-up commit (this entry + the final release-notes
    values), re-verified at the FINAL branch head** (no build re-run —
    the docs commit changes no compile inputs): `package` re-run →
    staged `rwh-host.exe` BYTE-IDENTICAL (sha256
    `da06e4987551dab86bdf54cfa091304b931e8f1dbdcd188c193db99b2de0e60e`
    unchanged) + `RWH status=package_ok` with the full 5-file manifest
    (see the RELEASE_NOTES.md manifest, whose staged
    `RWH artifact=RELEASE_NOTES.md sha256=252734876bc4128ed73f2e20ce8b15c2cda2ed73f78260040e0255cc71a45511`
    is the final file's hash). Runner healthy (`RWH status=ok`) at the
    end; no orphaned processes.
- **INTEGRATION (independent re-verification, 2026-12-03; separate
  INTEGRATION-role task, no candidate edits):** at the EXACT branch
  head `fd0a31d3dbb34ac3a5991eca9c9837fe0bac51f9` (`git rev-parse`,
  clean tree): diff scope re-confirmed — exactly the 6 files listed
  above (2 commits; the 2nd docs-only); the runner change is
  ADDITIVE (new `package` switch case + the two allow-list entries +
  the prepared-checkout guard — existing actions' code paths
  untouched); `package` derives every path from the prepared checkout
  + the validated 40-hex SHA (no user-supplied string reaches any
  command; no arbitrary command execution); PS 5.1 rules respected
  (top-level `exit` codes, no `exit { scriptblock }`). Canonical
  protocol sha256
  e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
  UNCHANGED (the Client pinned snapshot matches); the new docs were
  scanned — no pairing codes, no keys, no tokens, no credentials, no
  hostnames beyond DESKTOP-PC, no IPs beyond the documented LAN
  ranges + the runner host. Local (macOS) at the EXACT branch head:
  build exit 0 + **317/317** (9.62 s). FF-merged to main @
  `fd0a31d3dbb34ac3a5991eca9c9837fe0bac51f9`, pushed to origin/main
  (main == origin/main == fd0a31d before the docs merge-record
  commit). MERGED-revision verification on DESKTOP-PC (the PC runner
  copy `C:\rwh\rwh-runner.ps1` sha256
  `996d244d3560495524da1326c96dc1e98b24f6a4bb71d96f35616cd498db98b4`
  == the repo `windows_runner.ps1` at the merged head, verified
  BEFORE any action): `prepare` → `RWH status=prepared` + `RWH
  sha=fd0a31d3dbb34ac3a5991eca9c9837fe0bac51f9`; `build` → `RWH
  status=build_ok`; `unit-tests` → **`100% tests passed out of 363`**
  (58.02 s; the session-0 consent-gated
  `MediaE2E.RealWindowToH264OverMediaChannel` honest-SKIPs by design),
  `RWH ctest_exit=0`, `RWH status=tests_ok`; `selftest` → JSON
  `"passed":true` (pairing:accepted, launch:started,
  launch_unknown:rejected, media_handshake:accepted,
  media_handshake_reject:rejected, media_keyframe:received,
  media_packets:3), `RWH selftest_exit=0`, `RWH status=selftest_ok`;
  `package` → `RWH status=package_ok`, `RWH
  artifact_dir=C:\rwh\release\fd0a31d3dbb34ac3a5991eca9c9837fe0bac51f9`
  + the 5 artifact lines (sorted by filename): README.md
  `29088ef8d50dd7553a3cb99380d8b04b89bab8998c7be3501411068f85ec9dbf`,
  RELEASE_NOTES.md
  `252734876bc4128ed73f2e20ce8b15c2cda2ed73f78260040e0255cc71a45511`,
  rwh-host.exe
  `da06e4987551dab86bdf54cfa091304b931e8f1dbdcd188c193db99b2de0e60e`
  (BYTE-IDENTICAL to the branch-head staged exe), SECURITY.md
  `98e8b702f7a83eb491e82a7ff24805cdcf21f97a4d7f82cddcb3c270af5bb680`,
  TROUBLESHOOTING.md
  `a208d3ba7af41978fdcc9d8f2e3e5038c568829dc0bdbef954518255de1e1e65`;
  final `status` → `RWH status=ok` (runner healthy, no orphaned
  builds). Local re-check after the merge (main @ fd0a31d):
  **317/317** (9.56 s). Reasoning note: the docs-only merge-record
  commit that FOLLOWS this revision changes no build inputs and no
  staged manifest — `STATUS.md` is NOT among the 5 staged artifacts,
  so the `C:\rwh\release\fd0a31d…\` manifest above remains the
  canonical release manifest for this revision.
- HUMAN-gated acceptance items (real WGC-capture E2E, display
  verification, real sleep/shutdown, named-app launch acceptance,
  MacBook Client smoke) are NOT run by this task — see the release
  notes' known-limitations list. The T15 client half (macOS Client
  .app packaging) is a SEPARATE task. Win32 targets NOT RUN on macOS by
  design (AGENTS.md).

---

Last updated: 2026-12-02 (FLAKE-HNET, H-NET — branch
`agent/H-NET/FLAKE-HNET`, base main @ `f00ec66`;
**MERGED (FF) to main @ `3c9a0d5997f23126406849011546024ae2e2bd3b`**
(branch head verified at the EXACT result_sha via `git rev-parse`;
fast-forward, 1 commit; the INTEGRATION task independently re-verified
at the branch head BEFORE merging):
**FLAKE-HNET / loopback-E2E signaling flake class — RESOLVED. The
determinism fix for the pre-existing flaky member
`SignalingE2E.MalformedFramesCountedNotCrash` — TEST-ONLY, 1 file
(`tests/signaling_e2e_test.cpp`, +19 lines); NO production change, NO
assertion weakening, NO fixed sleep, NO protocol change.**

Root cause (honest, file:line evidenced): a pure TEST-TIMING gap, NOT
a production race. The test read `server.malformedFrames() == 3`
immediately after the HELLO reply on the CLIENT connection (the
old line 90), but the 3 malformed frames were sent on a DIFFERENT raw
socket (test lines 73–77) handled by a DIFFERENT per-connection worker
thread (`network/signaling_server.cpp` `connectionLoop`, `++malformed_`
at 131/137). The HELLO reply is NOT a happens-before barrier for those
increments, so the immediate read raced the raw worker and
under-reported on a loaded/slow scheduler (the documented ~20–25% on
the slower Windows scheduler; green in isolation). KEY FACT: the
counter is ALREADY `std::atomic<uint64_t>`
(`signaling_server.hpp:88`; atomic load `signaling_server.cpp:80`;
atomic RMW increments 131/137) and NO production code reads
`malformedFrames()` for control flow (pure telemetry) ⇒ NO
memory-visibility bug, NO production race. Corroborated by the sibling
test that ALREADY bounded-waits on this same counter
(`tests/signaling_robustness_test.cpp:271–275`) + the `waitForConns`
idiom (`tests/media_reconnect_test.cpp`, e2a57b6).

Fix (test-only): replace the immediate read with a BOUNDED WAIT on the
persistent fact `malformedFrames() == 3` (monotonic, capped at 3 since
no further frames are sent on raw) BEFORE the UNCHANGED
`EXPECT_EQ(server.malformedFrames(), 3u)`:
`for (int i = 0; i < 500 && server.malformedFrames() < 3u; ++i)
std::this_thread::sleep_for(std::chrono::milliseconds(10));` — max
500×10 ms = 5 s, exits as soon as the fact holds — it is NOT a fixed
sleep (the 5 s bound is only a hang/failure detector). Added
`#include <chrono>`. The counter is NOT weakened (it still counts
every malformed frame; the production `std::atomic` counter is
untouched).

Scope (INTEGRATION-verified, diff vs base `f00ec66`): TEST-ONLY +
HOST-TREE — the diff is `tests/signaling_e2e_test.cpp` ONLY (0 diff
lines under `network/`, `app/`, `core/`, `win32/`,
`remote-windows-client/`, or `protocol/`). NO PROTOCOL CHANGE
(canonical remote_windows.proto byte-identical, sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c).
No secrets. The fix MIRRORS the existing bounded-wait idioms
(`signaling_robustness_test.cpp:271–275` bounded wait on the SAME
counter; `waitForConns` in `media_reconnect_test.cpp`).

INTEGRATION re-verification (independent, at the EXACT branch head
`3c9a0d5`, clean tree — NOT the implementer's build dir):
- macOS: FRESH configure + build (exit 0) + **317/317 ctest**
  (0 hits of this member in the full run). Targeted-loop
  determinism: **49 runs, 0 failures** (25 no-load + 24
  load-pegged with all 18 cores saturated, loadavg ~20–26 — the
  condition that re-exposes the original race window; at BASE the
  same peg failed 2/30 targeted runs).
- Implementer (branch head, before integration): BEFORE (base) 2/30
  targeted under 18-core peg, 0/40 no-load isolated, 0/10 full ctest
  at base (masked on the fast macOS scheduler — consistent with the
  documented ~20–25% on the slower Windows scheduler: T12 2/4, T13
  1/1); AFTER 0/40 targeted under 18-core peg + 0/40 no-load + 0/5
  full ctest.
- Windows runner (DESKTOP-PC, `prepare 3c9a0d5` — the merged main):
  `build` -> RWH status=build_ok; `unit-tests` -> **100% tests passed
  out of 363** (RWH ctest_exit=0, RWH status=tests_ok; the 5
  WGC/consent-gated members honest-skip by design in session 0 — no
  real WGC); `selftest` -> RWH selftest_exit=0, RWH
  status=selftest_ok (JSON passed:true, pairing:accepted,
  media_handshake:accepted, media_handshake_reject:rejected,
  media_keyframe:received, media_packets:3). Runner healthy
  (RWH status=ok) at the end.
- Client tree UNCHANGED (host-only diff) — the client build/tests are
  unaffected (NOT re-run; no client file touched).

Flake class status: the loopback-E2E signaling flake class
(FLAKE-HNET; previously hit as 1/12 full runs on RW-H-011, 2/4 on
RW-H-022/T12, 1/1 on RW-H-023/T13 — always green in isolation + on
immediate re-run) is now RESOLVED at the root (test-timing
classification; bounded wait on the persistent fact).

---

Last updated: 2026-12-02 (RW-H-023, H-NET/H-MEDIA — branch
`agent/H-NET/RW-H-023`, base main @ `31f1f53`;
**MERGED (FF) to main @ `6596539d5aa168ca44830a1315cec1add6530a71`**
(fast-forward, 4 commits; the INTEGRATION task verified the BRANCH HEAD
at `6596539` = the reported result_sha [code @ `e2a57b6` + 2 docs
commits], independently re-verified pre-merge — macOS build 317/317
(one hit of the PRE-EXISTING FLAKE-HNET member
`SignalingE2E.MalformedFramesCountedNotCrash` in the first full run:
green in isolation + green on immediate re-run ⇒ pre-existing, NOT a
regression; the changed media paths are never executed by the signaling
test) + a FRESH RelWithDebInfo configure+build 317/317; Windows runner
(task-branch fetch + checkout at `6596539`): clean + build_ok +
363/363 + selftest_ok, runner healthy — and re-verified the MERGED
revision: macOS 317/317 (standard build dir) + 317/317 (fresh
RelWithDebInfo configure+build); Windows runner `prepare 6596539`
(merged main): build_ok + 363/363 + selftest_ok, runner healthy; the
client tree is UNCHANGED and the canonical protocol is UNCHANGED,
sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c).
T13-host is the HOST half of the media-channel reliability task;
T13-client is the separate client half):
**T13-host / FR reliability (HOST half) — PROTOCOL §9 media-channel
AUTO-RECONNECT (a paired client's dropped media channel is re-
established by a FRESH connection re-doing the §9.2 handshake under
the EXISTING session key — no re-pairing; the push resumes
keyframe-first; ONE media connection per session — a newer one
supersedes cleanly, no double-push; the §9.2 gate + the RW-H-022
source-IP allow-list are NOT weakened) + a BOUNDED multi-window load
test + RESOURCE-CLEANUP tests (a real unbounded LatestFrameStore leak
FIXED) + RELEASE (RelWithDebInfo) build verification — IMPLEMENTED +
VERIFIED (host tree ONLY; the canonical protocol is UNCHANGED, sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c; the
client tree is UNTOUCHED).**

RW-H-023 (H-NET/H-MEDIA) — media-channel auto-reconnect + load +
cleanup + release build:
- **Current behavior (assessed, honest):** the §9.2 media handshake
  ALREADY verifies the client's HMAC against EVERY currently-paired key
  (`IMediaKeyProvider::activeKeys()`), so a FRESH media connection from
  an already-paired session re-authenticates with the same derived
  session key — NO re-pairing (the signaling channel + session stay up;
  the host does NOT require a full re-pairing to resume media). The
  host did NOT enforce one-media-connection-per-session: a second
  same-key connection created a SECOND live push for the same stream
  (double-push) until the older socket closed. RW-H-023 adds
  accept-sequence supersession so the newest same-key connection wins
  the slot cleanly. §9.6 failure handling (UNCHANGED by this task): a
  GCM tag failure / framing error / socket close is counted + the
  per-connection state is dropped (that socket's push stops; the
  connection is torn down) — the session STAYS paired, so a
  re-connection (the client's job, T13-client) resumes the push.
- **Host change** (`network/media_server.{hpp,cpp}`): `Conn` gains an
  accept-sequence `id` + the matched `session_key` + a `superseded`
  atomic; `claimMedia()` (called after a successful §9.2 handshake)
  atomically installs the NEWER connection into the one-per-session
  media slot and supersedes the older (its `superseded` flag is set +
  its socket closed) — no race, no double-push; `releaseMedia()` on
  teardown; the push loop breaks on `superseded`. The §9.2 gate is
  UNCHANGED (a re-connection must still pass the handshake — an
  unauthenticated re-connection is rejected) and the RW-H-022
  source-IP allow-list applies to the re-connection exactly as to the
  initial one (the accept loop consults the policy before spawning a
  worker — an unchanged path).
- **Leak FIXED** (`core/capture_encoder.hpp` + `core/capture_session_
  manager.cpp` + `app/LatestFrameStore.{hpp,cpp}`): a NEW default-no-op
  `IEncodedFrameConsumer::onWindowReleased(window_id)` is called by the
  CaptureSessionManager at every session-release site (unshare / close
  / start-failure hard-release), OUTSIDE the manager lock (the
  unlock-before-callback contract). The LatestFrameStore implements it
  to free its per-window retained state (the drop-obsolete `latest_`
  frame + the §9.5 `latest_key_` anchor). WITHOUT this the store kept
  one latest frame + one keyframe per window FOREVER — a slow,
  unbounded memory leak as windows come and go (the capture surface +
  per-session encoder were already stopped; the app-layer store was the
  missing cleanup).
- **Tests (NEW portable — macOS + the Windows runner; fake
  capture/encode, no real WGC):**
  - `tests/media_reconnect_test.cpp` (4): re-connect after a drop
    resumes the push (keyframe-first, §9.5 anchor intact) with NO
    re-pairing (the existing session key re-authenticates); a newer
    same-key connection SUPERSEDES the older (one media connection per
    session, no double-push, the older is torn down); the §9.2 gate is
    NOT weakened for a re-connection (a wrong-key re-connection is
    rejected); the RW-H-022 source-IP allow-list is NOT weakened (a
    disallowed-IP re-connection is rejected, a trusted one admitted).
  - `tests/media_multiwindow_load_test.cpp` (2): a BOUNDED multi-window
    load (N=4 windows shared at once, each its own stream_id +
    LatestFrameStore) with NO cross-window corruption (each window's
    AUs land on its own stream) + per-window independent FPS pacing per
    RW-H-021 (one window's target does not affect another's; a paused
    window drops, a higher target emits more).
  - `tests/media_cleanup_test.cpp` (2): unsharing/closing a window
    frees its capture surface + per-session encoder (stopped) + the
    LatestFrameStore's per-window state (latest + §9.5 anchor freed, NO
    LEAK) + the media stream (deregistered, push stopped); the cleanup
    is isolated (one window's close frees only its state) + idempotent
    (a double-unshare is a safe no-op).
- **Release build (the production config, RelWithDebInfo + Ninja):**
  macOS fresh `cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo` configure+build
  exit 0 (app/ warning-free) + 317/317 ctest. Windows runner
  (RelWithDebInfo, MSVC 14.51 / SDK 26100 — the production release
  config) @ this branch: `build` -> build_ok; `unit-tests` ->
  **100% out of 363** (355 baseline + 8 new portable; the 5
  WGC/consent-gated members skip by design in session 0 — no real WGC);
  `selftest` -> selftest_ok (pairing accepted, the media §9.2 handshake
  accepted + the wrong-key reject rejected, the media keyframe
  received, 3 media packets).
- **NO PROTOCOL CHANGE** (the canonical remote_windows.proto is
  UNCHANGED, sha256
  e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c; the
  §9.2 handshake is used as-is — the host just accepts it on a
  re-connection, not just the first). NO SECURITY WEAKENING (a
  re-connection still does the §9.2 handshake — the session key is
  verified; an unauthenticated re-connection is rejected; the RW-H-022
  source-IP allow-list still applies). No real WGC capture in tests.
- macOS: build exit 0 + **317/317 ctest** (309 baseline + 8 new
  portable; deterministic in isolation). Note: the PRE-EXISTING
  FLAKE-HNET member `SignalingE2E.MalformedFramesCountedNotCrash`
  (the "loopback-E2E flake class", documented in the RW-H-011/RW-H-013
  + RW-H-022 entries) is intermittent under full-suite load — clean in
  isolation, ~10/12 full runs clean on this branch (the flakes pass on
  the immediate re-run); NOT caused by this change (the changed code
  paths — share/unshare, media supersession — are never executed by the
  signaling test) and is a SEPARATE task.

---

RW-H-022 (H-NET/H-SEC) — PRIOR task (MERGED):
**FR-10/Stage-11 HOST security hardening — the LAN-only posture for
the 0.0.0.0 bind (Option A + C) + the malformed/oversized robustness
suite + the offline (no-internet) verification — IMPLEMENTED +
MERGED.**

Posture (assessed, then hardened — no existing security weakened; the
canonical protocol is UNCHANGED, sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c):
- **BIND:** the production host binds 0.0.0.0 (all interfaces) on TCP
  47987 (signaling + control) + TCP 47988 (encrypted media). LAN-only
  by design.
- **PAIRING GATE:** an unpaired client can do nothing — every gated
  control kind (input/resize/power/launch/frame-rate) is DENIED
  `not_paired` (PROTOCOL §6; verified in the SessionAuth dispatch).
- **ENCRYPTION (honest posture):** the media channel (47988) is
  AES-256-GCM (13-byte header + ciphertext||16B tag; nonce =
  nonce_prefix(8)||packet_counter). The signaling channel (47987) is
  PLAINTEXT length-prefixed JSON — the pairing handshake is
  HMAC-SHA256 authenticated (host_nonce(16) / 32B HMAC reply) but NOT
  encrypted, and the derived session key is applied to the media
  channel ONLY (never to 47987). A TLS upgrade of the signaling channel
  is the documented next hardening step (ADR-0001 / SECURITY.md known
  limitation).
- **MALFORMED/OVERSIZED:** signaling rejects a frame > 8 MiB
  (kMaxFrameBytes) on the length prefix, a truncated frame (EOF
  mid-frame), non-object JSON, a wrong schema_major, an unknown control
  kind, and a consecutive-malformed flood (kMaxConsecutiveMalformed);
  media rejects a bad §9.4 header (magic/version/oversize
  payload_len > 16 MiB/truncated), a truncated ciphertext, and a
  bad/short GCM tag. All counted, no crash, no DoS.

LAN-only hardening (approach: Option A + Option C, assessed + chosen):
- **Option A (0.0.0.0 + the security properties that make it safe):**
  an unpaired client can't act (pairing gate), the media is
  AES-256-GCM, the pairing handshake is HMAC-authenticated, and
  malformed/oversized frames are rejected. A structured
  `host.lan_posture` startup log line states the bind + the
  pairing-gated control channel + the AES-256-GCM media channel + the
  active source-IP allow-list + the recommended firewall restriction
  (`core/source_ip_policy.{hpp,cpp}:lanPostureBanner`).
- **Option C (source-IP allow-list, the additive strong hardening):**
  NEW `core/source_ip_policy.{hpp,cpp}` — a single shared, thread-safe
  `SourceIpPolicy` consulted by BOTH the signaling (47987) and media
  (47988) accept loops BEFORE a per-connection worker/handshake is
  spawned. A peer is admitted iff (a) its source IP is trusted
  (recorded on the Paired transition via `SessionAuth::addTrusted
  (peerIp)`, so reconnects + the separately-opened §9.2 media channel
  stay admitted) OR (b) the pairing window is currently open (a fresh
  unexpired one-time code is active — a not-yet-paired LAN client can
  still connect + pair). A rejected peer's accepted socket is closed
  immediately (bounded: no worker, no handshake, no DoS) + counted in
  `ipRejects()`. Default (a null admission predicate) accepts every
  peer, and the policy is installed ONLY on the production Win32 GUI
  host (`AppController::runGui`) — tests/selftest leave it null so
  behavior is byte-identical to pre-RW-H-022.
- **Recommended firewall** (belt-and-suspenders; the host never dials
  out): allow inbound TCP 47987+47988 ONLY from private/LAN ranges
  (10/8, 172.16/12, 192.168/16), default-deny elsewhere (documented in
  SECURITY.md).

Malformed/oversized robustness suite (REAL parse paths, bounded, no
real WGC/encode):
- NEW portable `tests/signaling_robustness_test.cpp` (6): oversized
  length prefix (16 MiB > 8 MiB, rejected on the prefix alone — no
  8 MiB+ allocation), truncated frame (declared length > bytes sent ->
  EOF mid-frame), non-object JSON, wrong schema_major, unknown control
  kind, malformed flood (>= 10 consecutive -> bounded drop). The
  invalid-content cases (non-object / schema_major / unknown kind)
  prove the CONNECTION SURVIVES (a valid hello on the same socket is
  still answered); every case proves the host keeps serving fresh
  clients (no DoS).
- NEW portable `tests/media_robustness_test.cpp` (3): the §9.4 header
  parse rejects bad magic/version/oversize (boundary: exactly 16 MiB
  allowed, +1 rejected)/truncated; the AEAD open (a tag-checking fake —
  the real CNG check is on the runner) rejects a truncated ciphertext +
  a bad/short tag (no partial write); a non-keyframe with a broken
  frame_seq (a gap) is DROPPED (counted, never queued) and a FRESH
  consumer still starts on a keyframe (the §9.5 latest_keyframe
  anchor).
- EXTENDED WIN32-only `tests/media_aead_cng_test.cpp` (+1, NOT RUN on
  macOS by design): the REAL AES-256-GCM tag check (CNG/BCrypt)
  rejects a truncated ciphertext + a bad/short tag with no partial
  write.
- NEW portable `tests/source_ip_policy_test.cpp` (12): the Option C
  admit() decision logic (untrusted+closed -> reject; untrusted+open ->
  admit; trusted-overrides-closed; both -> admit; no-open-fn defaults
  closed), addTrusted idempotency/distinct-count, empty-IP ignored,
  clear, the live (not snapshot) open predicate, a thread-safety smoke,
  + the lanPostureBanner content.

NO PROTOCOL CHANGE (the canonical remote_windows.proto + codec +
validation are UNCHANGED; sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c; the
existing wire types are consumed as-is; no new protocol type).

Offline (no-internet) verification: the host is a pure TCP server
(bindAndListen + accept) with NO internet dependency on the start/pair/
stream path — no DNS, no HTTP/URL fetch, no telemetry, no license or
update check. The only getaddrinfo is the client-side
TcpSocket::connectTo, used solely for 127.0.0.1 (a numeric IP literal,
no DNS) in the selftest/probe/tests. The loopback e2e (SignalingE2E /
MediaE2E / selftest) works with no internet (loopback is not the
internet). Documented in SECURITY.md (control #8).

macOS: build exit 0 + **309/309 ctest** (288 baseline + 21 new
portable; the 3 new robustness/policy binaries are deterministic in
isolation; the Win32-only CNG case + other Win32 targets NOT RUN on
macOS by design). Note: the PRE-EXISTING FLAKE-HNET member
`SignalingE2E.MalformedFramesCountedNotCrash` is intermittent (12/12 in
isolation on this branch; a SEPARATE task — NOT touched here); 2 of 4
full ctest runs hit it, 2 were 309/309 clean.
Windows runner (DESKTOP-PC, MSVC 14.51 / SDK 10.0.26100 / CMake 4.5.1 /
Ninja 1.13.2; branch fetched + checked out at f347034 — the runner's
`prepare` fetches only origin/main, so the integration step re-verifies
the merged main SHA): `build` -> **RWH status=build_ok** (the Win32
AppController wiring incl. the SourceIpPolicy + admission gates compiles
under MSVC); `unit-tests` -> **100% tests passed out of 355** (333
baseline + 21 new portable + 1 new WIN32-only CNG; `RWH ctest_exit=0`,
`RWH status=tests_ok`, 56.85 s; the session-0 consent-gated live-capture
MediaE2E tests honest-skip by design — no real WGC); `selftest` ->
**RWH selftest_exit=0, RWH status=selftest_ok** (JSON passed:true,
pairing:accepted, media_handshake:accepted, media_handshake_reject:
rejected, media_keyframe:received, media_packets:3). Runner healthy
(RWH status=ok) at the end.

Client tree UNCHANGED (host-only diff) — the client build/tests are
unaffected (not re-run; no client file touched).

Last updated: 2026-12-02 (RW-H-021, H-MEDIA — branch
`agent/H-MEDIA/RW-H-021`, base main @ `bd5a30e`, code @ `4e79acb`;
**MERGED (FF) to main @ `b7b68cf`** (fast-forward, 2 commits;
independently re-verified by the integration task, 2026-12-02)):
**paired-client frame_rate_request handling (FR-06, host half) —
IMPLEMENTED.**
frame_rate_request was previously answered with a typed
`not_implemented` even for PAIRED clients (placeholder in
app/SessionAuth.cpp; superseded — the RW-H-020 note "frame_rate_request
remains not_implemented until T11" is now done). The host now HANDLES
frame_rate_request from PAIRED clients: sets a PER-WINDOW target FPS,
enforces it in the PUSH PATH (frame drop), and reports the MEASURED
(actual) FPS:
(1) PORTABLE SERVICE — NEW `core/frame_rate_service.{hpp,cpp}`:
`FrameRateService` keeps a per-window target FPS keyed by window_id
(the main window + each auto-shared auxiliary window each pace
INDEPENDENTLY). `handle(FrameRateRequest, paired, now_us)` -> one typed
protocol StreamStatus (state + actual_fps + error_code — v0.1.0 has NO
dedicated frame_rate_ack message; stream_status is the result kind, and
the request is fire-and-forget so no request_id is echoed). Unpaired ->
DENIED `not_paired` (PROTOCOL §6, nothing applied). Unknown window_id ->
typed `not_found` (nothing applied). REJECT-OUT-OF-RANGE (chosen
documented behavior — REJECT, don't silently clamp): a target above the
wire max kFrameRateMaxFps=240 is rejected typed `invalid_fps` (nothing
applied); the wire-valid range is 0 (paused) .. 240. The PACE (the
push-path pacer, `push()`) is a drift-corrected DOUBLE phase accumulator
(an integer interval biases the rate low — verified by simulation): a
LOWER target than the capture rate DROPS non-keyframe AUs to hit the
target; a target at/above the capture rate emits every AU; target 0 =
paused (emits nothing). KEYFRAME RETENTION: a keyframe (IDR) is never
dropped when the target > 0 (decode resync points), and the first
keyframe after a re-sync/encoder error is never dropped
(awaiting_resync_keyframe, cleared by the first EMITTED keyframe).
`measuredFps(window_id)` reports the ACTUAL emitted AU rate over a
rolling 2 s window — the real rate, NOT the target (if the source only
produces 30, the measured is 30 even if the target is 60).
(2) REQUEST DISPATCH — app/SessionAuth.{hpp,cpp}: the not_implemented
placeholder is REPLACED — a PAIRED frame_rate_request executes through
the injected `ControlServices.frame_rate` service (new
`core::FrameRateService*` member; a nullptr keeps the legacy
not_implemented byte-identical) and returns a typed stream_status
(window_id echoed, actual_fps = the measured rate, error_code). Unpaired
-> not_paired. Audit event `session.frame_rate`.
(3) PRODUCTION WIRING — the FPS policy is enforced in the PUSH PATH,
NOT the WGC capture (the capture stays event-driven at the display
refresh rate; cadence untouched). The encode sink (app/LatestFrameStore)
consults the pacer (new `setFpsPacer`/`setNowUs` seams): a DROPPED AU
does NOT advance the drop-obsolete `latest()` slot, so the H-NET media
push loop emits at the target rate; the §9.5 keyframe anchor
(`latest_key_`) is retained independently (a fresh media consumer still
starts on a keyframe); `onEncoderError` marks the re-sync point.
app/AppController.cpp (WIN32-only; NOT RUN on macOS by design)
constructs the service + wires it into the sink + ControlServices
(window_registry declared before the pipeline so the pacer outlives the
capture manager in destruction order). No Win32 adapter needed — the
service is fully portable (no platform ops).
(4) CAPABILITY — the v0.1.0 Capability enum has NO frame-rate value
(APP_CATALOG, LAUNCH, MULTI_WINDOW, INPUT, RESIZE, POWER,
AUXILIARY_WINDOWS), so NONE is advertised in HELLO and NONE is added —
adding a capability would be a protocol change (none made; the existing
FrameRateRequest/StreamStatus types are consumed as-is).
(5) TESTS — NEW portable tests/frame_rate_service_test.cpp (16 cases;
real pacer + real registry + a fake capture/encode AU feed — NO real
WGC capture / no real encode): a paired request sets the per-window
target and the pacer paces to it (emission rate ~ target within
tolerance over simulated time); a LOWER target than the capture rate
drops AUs (measured ~ target); a target at/above the capture rate emits
every AU; target == capture is a no-op near capture; the measured fps is
the ACTUAL emitted rate (not the target); keyframe retention + the first
re-sync keyframe is never dropped; paused emits nothing; per-window
independence (setting window A's fps does not change window B);
out-of-range -> invalid_fps (nothing applied); unknown window ->
not_found; unpaired -> not_paired (nothing applied); encode-sink
enforcement (a dropped AU does not advance `latest()`; the keyframe
anchor is preserved); SessionAuth dispatch (paired -> typed
stream_status with a non-zero measured actual_fps, unpaired -> not_paired,
missing service -> legacy not_implemented, unknown window -> not_found).
session_auth_test drops frame_rate_request from the paired
not_implemented list (now covered by the new test).

NO PROTOCOL CHANGE (the canonical remote_windows.proto + codec +
validation are untouched; the existing frame_rate_request / stream_status
types are consumed as-is).
macOS: 288/288 CTest (272 baseline + 16 new; the frame-rate tests
re-run in isolation 3x = 16/16 each — deterministic), build exit 0.
Windows runner (DESKTOP-PC, VS 2026 BuildTools + CMake 4.5.1 + Ninja;
prepare @ bd5a30e, branch fetched + checked out at 4e79acb per the
pre-merge verification exception): build -> build_ok (the WIN32
AppController wiring compiles under MSVC for the first time); unit-tests
-> 333/333 (317 baseline + 16 new; ctest_exit=0, deterministic; the
live-capture MediaE2E tests honest-skip in session 0 — no real WGC),
selftest -> selftest_ok (media keyframe received). No pre-existing
SignalingE2E.MalformedFramesCountedNotCrash flake hit. Runner healthy
(status=ok) at the end.

**MERGED-MAIN VERIFICATION (T11-host integrate, 2026-12-02):**
integration review confirmed scope (host-tree only, 12 files; ZERO
client/protocol diff lines; canonical remote_windows.proto sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c
UNCHANGED; the v0.1.0 Capability enum UNCHANGED — no frame-rate
capability added, no new protocol type; the existing
FrameRateRequest/StreamStatus types are consumed as-is), the dispatch
(paired -> injected FrameRateService -> typed stream_status with the
measured actual_fps; unpaired -> not_paired; null service -> legacy
not_implemented; audit event session.frame_rate logs stable fields
only — window UUID + target + state + measured + error, no PII), the
per-window policy (target keyed by window_id, independent per window;
bounds [0 paused .. 240 kFrameRateMaxFps]; out-of-range REJECTED
typed invalid_fps, not clamped; unknown window_id -> typed not_found;
0 -> pause; nothing applied on any rejection), the PUSH-PATH pacing
(LatestFrameStore::onEncodedFrame consults the pacer BEFORE storing;
a dropped AU does NOT advance the drop-obsolete latest() slot so the
H-NET push loop emits at the target rate; NO win32 capture file in
the diff — the WGC capture cadence is UNCHANGED, event-driven at the
display refresh), KEYFRAME PRESERVED (the critical decode invariant:
an IDR is NEVER dropped when the target > 0; the first keyframe after
a re-sync/encoder error is NEVER dropped — awaiting_resync_keyframe,
cleared by the first EMITTED keyframe; the 9.5 latest_key_ anchor is
retained INDEPENDENTLY and only advances for emitted keyframes, so a
fresh media consumer still starts on a keyframe — all pinned by
tests), measured fps = the ACTUAL emitted AU rate over a rolling 2 s
window (not the target: a 30 fps source with a 60 target measures
30), the 16 new tests are real (real pacer + real registry + real
SessionAuth + a FAKE capture/encode AU feed with a simulated clock —
no real WGC, no real encode), no secrets in the diff, and the branch
shape (b7b68cf = 4e79acb code + a docs-only STATUS.md commit; 2 ahead
/ 0 behind main). FF-merged to main @ `b7b68cf` + pushed. Merged main
re-verified INDEPENDENTLY (not the child's artifacts): macOS —
FRESH configure + build in a wiped build dir (exit 0) + full ctest
-> **288/288**, two full runs green; frame_rate_service_test 16/16 in
3 isolation runs — deterministic. Windows runner (DESKTOP-PC, MSVC
14.51 / SDK 26100) @ `4e79acb` (the branch code head, pre-merge
exception fetch/checkout): **CLEAN full rebuild** (clean + build,
from scratch) -> `RWH status=build_ok` — the WIN32 AppController
production wiring (now including the FrameRateService) compiles under
MSVC for the FIRST TIME; unit-tests -> **333/333 (100% tests passed)
in 2 full runs** (317 baseline + 16 new; ctest_exit=0, tests_ok,
deterministic; MediaE2E honest session-0 consent skip — no real WGC;
no pre-existing SignalingE2E flake hit); selftest -> `RWH
status=selftest_ok` (passed:true, media_keyframe received). Runner @
`b7b68cf` (the MERGED main, via `prepare`): build -> build_ok,
unit-tests -> **333/333 (100%)**, ctest_exit=0, tests_ok; selftest ->
selftest_ok; macOS merged main @ `b7b68cf` -> build exit 0 + 288/288.
Runner alive and healthy at the end: `RWH status=ok` (DESKTOP-PC).
Client tree UNCHANGED (host-only diff) — the client build/tests are
unaffected (not re-run; no client file touched).

Last updated: 2026-12-02 (RW-H-020, H-WINDOWS — branch
`agent/H-WINDOWS/RW-H-020`, base main @ `16ae42e`, code @
`ef82043`; **MERGED (FF) to main @ `7961e7f`** (fast-forward, 4
commits; the INTEGRATION task re-verified the MERGED SHA
independently — evidence appended after the runner block
below)): **paired-client resize_request handling (FR-04,
host half) — IMPLEMENTED.** resize_request was previously answered
with a typed `not_implemented` even for PAIRED clients (placeholder
in app/SessionAuth.cpp; frame_rate_request remains
not_implemented until T11) — a paired client could not resize the
remote window at all. The host now HANDLES resize_request from
PAIRED clients and answers a typed resize_ack:
(1) PORTABLE SERVICE — NEW `core/resize_service.{hpp,cpp}`:
`WindowResizeService` turns one protocol ResizeRequest (window_id +
client_width_px + client_height_px) into one typed protocol
ResizeAck, resizing ONLY the window the live registry knows for
that window_id (unknown -> typed `not_found`; never a wild handle —
not even the bounds query runs). Unpaired -> DENIED `not_paired`
(PROTOCOL §6, nothing executed). SIZE ONLY: the platform seam
resizes with SetWindowPos SWP_NOMOVE | SWP_NOZORDER |
SWP_NOACTIVATE — the window's position is NOT changed (the local
user's placement is preserved), no z-order change, no foreground
steal. CLAMP (chosen documented behavior — clamp, don't reject):
an out-of-range requested size is clamped to the bounds and the
ack's actual_width_px/actual_height_px report the APPLIED size; a
zero dimension is REJECTED typed `invalid_size` (defensive — wire
validation already rejects it). Bounds: min = max(window minimum
tracking size (platform), documented 64x64 floor); max = min(work
area of the monitor containing the window (platform), documented
38400x38400 ceiling == the wire kMaxDim); failed/empty platform
query -> floor/ceiling fallback. MINIMIZED window: the resize is
still applied (SetWindowPos updates the window's restore size; the
new size takes effect on the next restore) — the host NEVER
auto-restores (no restore surface in the seam; the rule is
structural, tested). MAXIMIZED window: the explicit size wins
immediately (the window leaves maximized — documented Win32
behavior). Platform ops through the injected `IWindowResizeControl`
seam (querySizeBounds + resizeWindow — same seam contract as
IWindowControl, RW-H-019); fully portable, unit-tested on any host
with a recording fake.
(2) WIN32 ADAPTER — NEW `win32/windows/Win32WindowResize.{hpp,cpp}`
(WIN32-only; NOT RUN on macOS by design): real bounds queries —
minimum tracking size via the documented WM_GETMINMAXINFO message
(window WndProc fills MINMAXINFO.ptMinTrackSize; non-positive = no
explicit constraint; the app's explicit ptMaxTrackSize, when set,
tightens the ceiling) + the monitor work area via
MonitorFromWindow(MONITOR_DEFAULTTONEAREST)/GetMonitorInfoW
(rcWork, physical pixels) — and the real SetWindowPos SIZE-ONLY
resize (kResizeFlags = SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE; the
current position is carried but ignored under SWP_NOMOVE).
Malformed handle tokens fail the parse BEFORE any Win32 call (never
a wild handle). If the application vetoes the size via
WM_WINDOWPOSCHANGING the window keeps its own size — the registry's
geometry observation is the source of truth clients follow.
(3) REQUEST DISPATCH — app/SessionAuth.{hpp,cpp}: the
not_implemented placeholder is REPLACED — a PAIRED resize_request
executes through the injected `ControlServices.resize` service
(new `core::WindowResizeService*` member; a nullptr keeps the
legacy not_implemented placeholder byte-identical) and answers a
typed ResizeAck (window_id + applied size echoed; request_id
echoed) on the resize_ack envelope; UNPAIRED -> DENIED
`not_paired` (gated path unchanged). HELLO now advertises the
RESIZE capability (capability honesty: the request is handled).
Audit event `session.resize` (window UUID + requested/applied size
+ outcome — no window titles, no handle values, no PII).
(4) GEOMETRY EMISSION (verified; the registry detection is
UNCHANGED): the registry's existing geometry-change detection
(WinEvent LOCATIONCHANGE hook — SetWindowPos fires it — plus the
2s reconciliation-scan backstop, RW-H-017) picks up the new size
and the app layer re-announces the new geometry to PAIRED clients
(the documented re-announce workaround; the wire's window_update
kind remains unused). Verified for a PROGRAMMATIC resize two ways:
(a) portable test drives the service (fake seam) + the exact
LocationChange event the Win32 adapter delivers after a
programmatic SetWindowPos and asserts the paired client receives a
re-announce with the NEW geometry (position unchanged) and that a
second identical change is idempotent; (b) hermetic WIN32 test
resizes the test process's OWN window (the exact production
SWP_NOMOVE contract) and asserts the registry picks up the new
client-area geometry with position unchanged — bounded (3 s
deadline; the hook is the low-latency path, the scan — 500 ms in
tests / 2 s in production — is the backstop; the test logs which
detector fired, diagnostic). Production latency: hook path when
LOCATIONCHANGE fires, otherwise up to the 2 s scan.
(5) PRODUCTION WIRING — app/AppController.cpp (WIN32 block):
constructs `win32::Win32WindowResize` + `core::WindowResizeService`
over the live registry and sets `services.resize`; locals'
destruction order keeps the registry + adapter alive for the
handler's lifetime.
(6) TESTS — NEW portable `tests/resize_service_test.cpp` (19
cases; fake seam + real registry + real loopback channel): paired
resize executes via the seam + the ack carries the applied size;
out-of-range clamps to the platform upper bound; clamps to the
lower bound; platform bounds refine floor/ceiling; bounds-query
failure -> floor/ceiling fallback; unknown window -> not_found
with nothing executed (not even the bounds query); unpaired ->
not_paired, nothing executed; zero size -> invalid_size; platform
failure -> resize_failed (no applied size in the ack); minimized
window still resized (takes effect on restore; never auto-
restored); maximized window still resized (explicit size wins);
missing seam -> not_implemented; SessionAuth dispatch — unpaired
denied typed (request_id echoed), paired executed typed, paired
clamped size in the ack, paired unknown -> not_found typed,
paired without service -> legacy not_implemented byte-identical,
HELLO advertises RESIZE; geometry emission — the programmatic
resize re-announces the new geometry to the paired client (position
unchanged) and an identical LocationChange is idempotent. NEW
WIN32-only `tests/win32_window_resize_smoke_test.cpp` (4 cases; NOT
RUN on macOS by design): SAFETY — CONSTRUCT-ONLY: the SetWindowPos
parameters build exactly as the SIZE-ONLY contract requires
(SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE; width/height passthrough;
current position carried + ignored), zero sizes rejected, malformed
tokens fail the parse BEFORE any Win32 call (querySizeBounds /
resizeWindow are only ever fed MALFORMED tokens — no real window is
ever resized from the test suite). NEW hermetic WIN32 case in
`tests/win32_windows_registry_test.cpp`:
ProgrammaticResizeUpdatesRegistryGeometry (the registry picks up a
programmatic SetWindowPos size change on the test's OWN window;
bounded; position unchanged; the detector that fired is logged).
Existing tests updated to the new behavior: `session_auth_test`
(resize_request removed from the paired not_implemented list —
frame_rate_request stays) and `input_router_test` (HELLO capability
honesty: RESIZE is now advertised). NO protocol change (the
existing ResizeRequest/ResizeAck types + codec + validation are
consumed as-is). macOS: 272/272 CTest (253 baseline + 19 new, exit
0, ~9 s; the resize-related tests re-run in isolation 3x = 21/21
each — deterministic). Windows runner: Windows runner (DESKTOP-PC, Win11 26H2 build 26300, session 0;
`prepare` at 16ae42e, branch fetched + checked out at the final
code sha per the pre-merge verification exception): `RWH
status=build_ok`; unit-tests `RWH status=tests_ok` — 317/317
(293 baseline + 24 new: 19 portable + 4 WIN32 construct-only
smoke + 1 hermetic registry-detection), 5 honest session-0 /
live-capture skips (unchanged set), ctest exit 0 —
deterministic, the known SignalingE2E.MalformedFramesCountedNotCrash
flake did NOT hit; selftest `RWH status=selftest_ok` (selftest
binary JSON: passed:true, pairing accepted, launch started,
media handshake accepted, 3 media packets, launch_unknown
rejected). Two runner findings drove the follow-up fix commits on
this branch: (a) MSVC C2039 — WINDOWINFO has no rcMinTrackSize
member (the minimum tracking size is the WM_GETMINMAXINFO query;
the adapter is WIN32-only so macOS never compiled it), (b) the
smoke test catching that std::strtoull ACCEPTS a leading '-'
("0x-1" would wrap to ULLONG_MAX — a wild handle reaching the
seam); both fixed and re-verified on the runner at the final sha
above. The runner is healthy at the end (`RWH status=ok`); the
user's interactive session is UNDISTURBED — the test suite never
resizes a user window (the smoke tests feed only malformed tokens;
the registry-detection test resizes only the test process's OWN
window; the selftest is loopback-only).

MERGED-MAIN RE-VERIFICATION (INTEGRATION task, 2026-12-02,
independent of the implementing child's run): macOS merged main
re-run (`cmake --build ... && ctest ... --output-on-failure`) =
272/272 (exit 0, ~9 s; the resize-related tests re-run in
isolation 3x = 20/20 each — deterministic). Windows runner at
the MERGED SHA via `prepare 7961e7f` (fetched origin/main
post-merge — no pre-merge exception needed): `RWH
status=build_ok`; unit-tests `RWH status=tests_ok` — 317/317
(5 honest session-0 / live-capture skips, unchanged set; the
known SignalingE2E.MalformedFramesCountedNotCrash flake did NOT
hit — deterministic); selftest `RWH status=selftest_ok` (exit 0;
`event="selftest.pass"` in the app log). Runner healthy at the
end (`RWH status=ok`); the user's interactive session remains
UNDISTURBED.

Earlier header state (2026-12-02, RW-H-019, H-WINDOWS — branch
`agent/H-WINDOWS/RW-H-019`, base main @ `b70f97b`, code @
`1d57564`;
**MERGED (FF) to main @
`06cdcb3998634b79376ff22b75dbd7a109f6f2a1`** (fast-forward, 2 commits;
the INTEGRATION task re-verified the MERGED SHA, evidence appended
after the runner block below)):
**paired-client window_action handling + Win32 window control — Stage
3A source-side dismissal (host half) — IMPLEMENTED.** window_action of
every kind was previously answered DENIED `not_implemented` even when
PAIRED (the app/SessionAuth.cpp placeholder), so a paired client could
not activate/minimize/restore any remote window, stop a window's
stream, or request source-side closure of a remote dialog. This change
makes the host HANDLE window_action from PAIRED clients and reply with
a typed window_action_result:
(1) PORTABLE SERVICE — NEW `core/window_control.{hpp,cpp}`:
`WindowActionService` turns one protocol WindowAction (window_id +
kind) into one typed protocol WindowActionResult, executing ONLY an
allow-listed set — activate, minimize, restore, stop_streaming,
request_close — everything else (UNSPECIFIED + any future/unknown
value) is REJECTED `not_allowed` (no arbitrary window operations).
Target resolution: window_id (durable UUID) -> live registry record;
unknown -> typed `not_found` and NOTHING is executed (never a wild
handle). Unpaired -> DENIED `not_paired` (PROTOCOL §6, nothing
executed). Platform operations go through an injected `IWindowControl`
seam (activate/minimize/restore/requestClose) and the per-window
capture-session stop through an `ICaptureSessionStopper` seam — fully
portable, unit-tested on any host with a recording fake. SAFE CLOSE
semantics (hard rule, plan: "Closing the Client presentation of a MAIN
window must not silently terminate the app"; Stage 3A: the Client
requests the HOST close the remote dialog and keeps the presentation
visible until the Host confirms): request_close on an AUXILIARY window
(= any non-Main role) posts WM_CLOSE via the seam and waits a bounded
time (default 300ms) for the app's decision — the application owns the
close (its own unsaved-data prompt works; the remote user answers it in
the mirrored stream), and the registry's window_remove (RW-H-017) is
the authoritative close signal whenever the app eventually closes; on
a MAIN window request_close = stop_streaming (unshare ONLY) — the
window stays on the desktop and the app is NEVER terminated/killed.
stop_streaming stops ONLY that window's capture session (FR-04: a
dialog closing must not stop the parent stream); idempotent
(already-stopped = OK). A refused/failed close reports state=FAILED
(`close_refused`/`close_failed`/`action_failed`/`stream_stop_failed`)
and the window STAYS VISIBLE — the client keeps its presentation and
reports the failure; the host never force-closes.
(2) WIN32 ADAPTER — NEW `win32/windows/Win32WindowControl.{hpp,cpp}`
(WIN32-only, compiles only on the runner; NOT RUN on macOS by design):
real SetForegroundWindow (GetForegroundWindow no-op when already
foreground, direct call, then the documented AttachThreadInput
foreground-lock escalation — the RW-H-018 approach), ShowWindow
SW_MINIMIZE/SW_RESTORE, and PostMessage WM_CLOSE (exactly one
message, zero parameters) + a bounded IsWindow decision poll. The
adapter NEVER calls DestroyWindow and never terminates the process —
the seam exposes no destroy surface at all (the never-force-kill rule
is structural). Malformed handle tokens fail the local parse BEFORE
any Win32 call (never a wild handle). Documented edge case (header):
Windows may reuse an HWND value within the bounded wait — the
UUID-keyed window_remove corrects the client's state either way.
(3) REQUEST DISPATCH — app/SessionAuth.{hpp,cpp}: the
not_implemented placeholder is replaced — a PAIRED window_action is
executed through the injected `ControlServices.window` service (a new
`core::WindowActionService*` member; nullptr keeps the legacy
not_implemented placeholder so all pre-injection behavior stays
byte-identical) and the typed WindowActionResult (window_id + kind
echoed; state OK/DENIED/FAILED + error_code + stable safe_message) is
returned on the window_action_result envelope with the request_id
echoed; an UNPAIRED window_action is DENIED `not_paired` (the gated
path, unchanged). Structured audit event `session.window_action`
(window UUID + action enum name + result state + stable error code —
never window titles or handle values, no PII).
(4) PRODUCTION WIRING — app/AppController.cpp (WIN32 block)
constructs `win32::Win32WindowControl` + a CaptureSessionManager
unshare adapter (stops ONLY the given window's session) +
`core::WindowActionService` over the live registry and sets
`services.window`; registry/capture manager/service outlive the
handler via local destruction order.
(5) TESTS — NEW portable `tests/window_action_test.cpp` (19 cases) on
the recorded fake seams: each allow-listed action executes + typed
OK; platform failure -> FAILED `action_failed`; stop_streaming stops
ONLY that session (idempotent AlreadyStopped = OK; Failed = typed);
unknown window -> not_found with NOTHING executed (no seam call of any
kind); unpaired -> not_paired with nothing executed; non-allow-listed
(UNSPECIFIED + out-of-range value 99) -> not_allowed; request_close
auxiliary posts WM_CLOSE (the only close path the seam exposes — never
a destroy); request_close main = stop_streaming (no close post, no
window ops); refused close -> FAILED `close_refused` + the window is
still live in the registry (not force-removed); failed post -> FAILED
`close_failed`; SessionAuth dispatch — unpaired denied typed (request_id
echoed, nothing executed), paired executed through the seams (OK,
kind/window_id echoed), paired unknown window -> not_found typed,
paired without a service -> legacy not_implemented (byte-identical).
NEW WIN32-only `tests/win32_window_control_smoke_test.cpp` (4 cases,
NOT RUN on macOS by design): SAFETY — CONSTRUCT-ONLY: asserts the
PostMessage parameters build as WM_CLOSE/0/0, the ShowWindow commands
map to SW_MINIMIZE/SW_RESTORE, and that malformed tokens fail the
parse BEFORE any Win32 call (activate/minimize/restore/requestClose
fed ONLY malformed tokens — no SetForegroundWindow/ShowWindow/
PostMessage ever runs against the user's session from the test suite;
a valid token must never be fed here). The real execution path on
live windows is NOT RUN by the test suite (production path of the
interactive-session host). NO protocol change (the existing
WindowAction/WindowActionResult types + codec + validation are
consumed as-is); resize_request/frame_rate_request remain
not_implemented (T10/T11). **macOS: 253/253 CTest** (234 baseline +
19 new, exit 0, 7.43 s; the new suite re-run in isolation = 19/19,
deterministic; the 4 WIN32-only `Win32WindowControlSmoke.*` cases +
all other WIN32 targets NOT RUN on macOS by design). **Windows
runner** (DESKTOP-PC, MSVC 14.51 / Windows SDK 10.0.26100.0 / CMake
4.5.1 / Ninja 1.13.2 / git 2.54.0; runner `prepare
b70f97b8656c00ff25183bad1de0f8a7fa5c1693`, then branch fetched +
checked out at `1d57564ca56440eb1840f20753fd5373eaa6799b`, `git
rev-parse HEAD` confirmed): `build` -> `RWH status=build_ok` (exit 0);
`unit-tests` -> **100% tests passed out of 293** (270 baseline + 23
new = 291 passed + 2 honest session-0 skips, `RWH ctest_exit=0`,
`RWH status=tests_ok`, 52.2 s; the new `WindowActionService.*` /
`WindowActionDispatch.*` / `Win32WindowControlSmoke.*` cases all
passed, first run — no pre-existing SignalingE2E flake hit);
`selftest` -> selftest JSON `passed:true` (pairing accepted,
launch started/unknown rejected, media handshake + keyframe, 3
packets), `RWH selftest_exit=0`, `RWH status=selftest_ok`. Runner
alive at the end (`RWH status=ok`); the user's interactive session was
undisturbed (no real window control from the test suite — construct-
only + malformed tokens only; selftest is headless loopback).
**INTEGRATION re-verify of the MERGED main @ `06cdcb3` (this task,
2026-12-02):** macOS portable — `cmake --build` green, `ctest`
**253/253** (exit 0, 7.8 s; the 19 `WindowAction*` cases re-run in
isolation ×3 = 19/19 each, deterministic, no flake); 4 WIN32-only
`Win32WindowControlSmoke.*` cases + other WIN32 targets NOT RUN on
macOS by design. Windows runner (DESKTOP-PC) at the MERGED SHA
(`prepare 06cdcb3...`, `RWH status=prepared`, sha echoed) — `build`
-> `RWH status=build_ok`; `unit-tests` -> **100% tests passed out of
293** (`RWH ctest_exit=0`, `RWH status=tests_ok`; all
`WindowActionService.*` / `WindowActionDispatch.*` /
`Win32WindowControlSmoke.*` cases passed; the session-0 live-capture
MediaE2E skips are by design; no pre-existing SignalingE2E flake
hit); `selftest` -> selftest JSON `passed:true` (pairing accepted,
launch started/unknown rejected, media handshake + keyframe, 3
packets), `RWH selftest_exit=0`, `RWH status=selftest_ok`. Runner
alive at the end (`RWH status=ok`; zero leftover
rwh-host/test/ctest/ninja processes); the user's interactive session
remained undisturbed (construct-only Win32 tests + malformed tokens
only, headless selftest).
Earlier header state (2026-12-02, RW-H-018, H-INPUT — branch
`agent/H-INPUT/RW-H-018`, base main @ `81f8cd5`, code @ `aaddd46`;
**MERGED (FF) to main @
`0f762cfa899e9b148a1eb34005986e641610ed0a`** (fast-forward, 3 commits;
the merged main re-verified on macOS + the Windows runner — separate
INTEGRATION task, T5)):
**paired-client input_event handling + Win32 SendInput — FR-05 host —
IMPLEMENTED.** input_event was previously DROPPED in ALL session states
(even paired — app/SessionAuth.cpp `if (k == "input_event") return {};`),
so a paired client could neither type into nor click any remote window.
This change makes the host HANDLE input_event from PAIRED clients and
route per-window_id mouse (move/left/right/wheel/double-click) +
keyboard (down/up, with repeat) to the target window:
(1) PORTABLE SEAM — NEW `core/input_sink.hpp`: the `ISendInputSink`
interface (`bringToFront(hwnd)` + `inject(InputAction)`) and the
`InputAction`/`VirtualScreen` value types. Mouse coordinates travel in
the SendInput 0..65535 absolute (virtual-screen) space, wheel in LINES
(positive = up, per PROTOCOL §5.1 — the Win32 sink scales by
WHEEL_DELTA=120), keys as the Windows VK code. Fully portable — the
router + all its logic unit-test on any host with a recording fake.
(2) WIN32 ADAPTER — NEW `win32/input/Win32SendInput.{hpp,cpp}`
(WIN32-only, compiles only on the runner; NOT RUN on macOS by design):
real `SendInput` (MOUSEEVENTF_MOVE/LEFTDOWN/LEFTUP/RIGHTDOWN/RIGHTUP/
WHEEL with MOUSEEVENTF_ABSOLUTE coordinates; KEYEVENTF_KEYDOWN/KEYUP
with the VK + KEYEVENTF_EXTENDEDKEY for the arrow/Home/End/PageUp/Down/
Insert/Delete/apps/right-modifier/Win-key cluster) and the documented
foreground approach — GetForegroundWindow no-op when already
foreground, direct SetForegroundWindow, then the AttachThreadInput
foreground-lock escalation; the session-0 / non-interactive-session
limitation is documented in the header (the production host is an
interactive-session tray app, so it does not apply to the shipped
product). (3) ROUTING — NEW `core/input_router.{hpp,cpp}` (portable,
thread-safe): `InputRouter::route(session, InputEvent)` resolves
window_id -> live HWND via the window registry, maps client-space
LOGICAL coords -> physical (window dpi_scale_percent) -> absolute
screen -> the 0..65535 virtual-screen space (pure, unit-tested
`logicalToPhysical` / `toSendInputAbsolute` helpers — multi-monitor
virtual-screen origin + clamping handled), brings the window to the
foreground, then injects; per-session key/button state is tracked
(reused `core::KeyStateTracker`) and updated ONLY after a fully
successful injection (a failed inject leaves no tracked state).
`resetSession()` (called by the signaling handler on DISCONNECT —
PROTOCOL §7.6 "on any disconnect the Host resets per-connection
key/button state") releases every held key + button (mouse first in
press order, then keys in reverse press order) WITHOUT stealing the
user's foreground; `dropSession()` clears state without injecting.
(4) REQUEST DISPATCH — app/SessionAuth.cpp: the drop is replaced — a
PAIRED input_event is routed through the injected `ControlServices.
input` router (a new `core::InputRouter*` member, nullptr = legacy
drop so pre-injection behavior stays byte-identical) and its outcome
recorded (`lastInputRoute`) for the handler's structured audit log
(`session.input` event: window UUID + stable route-outcome name, never
coordinates/keycodes); an UNPAIRED input_event is still DENIED by the
drop (PROTOCOL §6) — input_event has NO typed result envelope in schema
v0.1.0, so the reply is empty in both states. (5) CAPABILITY HONESTY —
the HELLO capabilities RE-ADVERTISE `INPUT` (now real); `RESIZE` stays
removed until the resize task (T10). (6) PRODUCTION WIRING —
app/AppController.cpp (WIN32 block) constructs `win32::Win32SendInput`
+ `core::InputRouter` over the live `WindowRegistry` with the
virtual-screen box from `GetSystemMetrics(SM_*VIRTUALSCREEN)` and sets
`services.input`; the registry + sink + router outlive the handler via
local destruction order. NO protocol change (the existing InputEvent
type + codec + validation are consumed as-is); no window_action
(T3A-host-2, separate task). (7) TESTS — NEW portable
`tests/input_router_test.cpp` (12 cases) on the recorded fake sink:
window_id->HWND resolution; coordinate/DPI mapping asserted with
hand-verified literals (incl. 150% DPI, virtual-screen origin/clamp,
multi-monitor); mouse move/left/right/wheel/double-click routing
(MIDDLE rejected — not tracked, not injected); keyboard down/up/repeat
(one wire event = one injected key event; repeat cadence preserved);
unknown window not injected; a failed inject leaves no tracked state;
key/button state released on reset (mouse first, keys reverse press
order, NO foreground steal) and cleared by dropSession; SessionAuth
dispatch — unpaired input_event DENIED by the drop (nothing
routed/injected), paired input_event routed to the resolved HWND (reply
still empty — no typed result kind), unknown-window outcome recorded,
disconnect release of a held key; HELLO advertises INPUT but NOT
RESIZE. NEW WIN32-only `tests/win32_input_smoke_test.cpp` (7 cases,
NOT RUN on macOS by design): SAFETY — CONSTRUCT-ONLY: asserts
buildInput fills the windows.h INPUT struct exactly for every action
kind (flags, coordinates, wheel x WHEEL_DELTA, extended-key flags,
struct zeroing) + HwndFromKey token parsing, and that malformed tokens
fail the parse BEFORE any Win32 call; it NEVER calls SendInput (no
live input is injected into the user's interactive session) — the real
injection path is NOT RUN by the test suite. **macOS: 234/234 CTest**
(222 baseline + 12 new, exit 0; the new suite re-run ×3 = 12/12 each,
deterministic; the 7 WIN32-only `Win32InputSmoke.*` cases + all other
WIN32 targets NOT RUN on macOS by design). Windows runner evidence on
the TASK BRANCH: appended below (build_ok + unit-tests + selftest at
the branch SHA, runner healthy).

Last updated: 2026-12-01 (RW-H-017, H-WINDOWS — branch
`agent/H-WINDOWS/RW-H-017` **MERGED to main @
`fbcaca9b551446fe68e4aae03f8f61ca0c8f3701`** (fast-forward from base
main @ `2571ae3`)):
**host->client window lifecycle EMISSION — the Stage 3A MVP blocker —
IMPLEMENTED.** The host had the window registry, relationships,
independent per-window captures, and auto capture-share, but NO
production code constructed or sent WindowAnnounce/WindowUpdate/
WindowRemove envelopes and the signaling handler was reply-only — a
paired client could never see ANY window. This change adds: (1) a
minimal thread-safe PUSH channel — `net::Connection` gains a per-
connection send mutex (a push from the registry-notification thread
and a worker-thread reply on the same socket no longer interleave and
corrupt the length-prefixed framing) and `SignalingServer::
liveConnections()` returns a shared_ptr snapshot (each Connection stays
alive through a concurrent close + deregistration); (2) the envelope
construction — NEW portable `app/window_emitter.{hpp,cpp}`:
`WindowSignalEmitter` builds `window_announce` from the registry
`WindowRecord` (durable UUID window_id, app_session_id, RESOLVED
parent/owner remote ids — never HWNDs, role via `toProtocolRole`,
modal = WindowModal OR AppModal, visible, z_order, title, DPI-aware
physical-pixel geometry, state) and `window_remove` (window_id +
reason); (3) the documented workaround is used for ALL updates:
Update AND Reannounce re-send `window_announce` (idempotent upsert on
window_id — the wire WindowUpdate has no parent/owner/session/role
fields, schema v0.1.0 CONTRACT gap); `window_remove` is sent only for
windows the emitter previously announced; (4) wiring —
`ProductionWindowSink::handleNotifications` now ALSO feeds every
registry notification to the emitter (next to the capture manager,
which is unchanged), and `SignalingSessionHandler` implements the
`WindowPushSink` interface: `broadcastToPaired()` sends to every
connection whose session is Paired and ONLY those (PROTOCOL §6:
unpaired clients receive no window state). (5) CAPABILITY HONESTY:
the HELLO capabilities no longer overclaim — INPUT and RESIZE are
REMOVED from the advertised set (input_event is still dropped,
resize_request still answers not_implemented — until H-INPUT/T5 and
the resize task land); MULTI_WINDOW + AUXILIARY_WINDOWS remain
advertised and are now REAL (emission works, incl. session-correlated
auxiliary dialogs). NO protocol change (the existing
WindowAnnounce/Update/Remove types + codec + validation are consumed
as-is). (6) TESTS: NEW portable `tests/window_emission_test.cpp`
(6 cases) on the existing in-process harness (real SignalingServer +
SignalingClient loopback, scripted registry events, NO live WGC):
paired client receives window_announce with all record fields
correct; Update (title change) and late-owner Reannounce both re-send
window_announce (upsert, resolved REMOTE owner id); window_remove on
destroy (and NO remove for a never-announced window); unpaired client
receives NO emission; modal/hidden/minimized wire-state mapping;
builder rejections (empty session / zero geometry / out-of-range DPI /
overlong title) + removal-reason mapping. **macOS: 222/222 CTest**
(216 baseline + 6 new, exit 0, deterministic — the new suite re-run
×3 green; re-verified on the MERGED main @ `fbcaca9`: 222/222,
new suite re-run ×3 = 6/6 each, deterministic). **Windows runner** (DESKTOP-PC, MSVC 14.51.36231 / Windows
SDK 10.0.26100.0 / CMake 4.5.1 / Ninja 1.13.2 / git 2.54.0; runner
`prepare 2571ae3` (pre-task baseline) then branch checkout, verified
`git rev-parse HEAD` = branch SHA; allow-listed actions): `build` →
`RWH status=build_ok` (MSVC compiles the new code clean on first
pass); `unit-tests` → **`100% tests passed out of 251`** (245
baseline @ `2571ae3` + 6 new `WindowEmission.*`, all six green on
MSVC), `Total Test time (real) = 52.12 s`, `RWH ctest_exit=0`, `RWH
status=tests_ok` (the 6 live-WGC/MF members skip by design in session
0, same set as baseline); `selftest` → `RWH selftest_exit=0`, `RWH
status=selftest_ok`, JSON `passed:true pairing:accepted
launch:started launch_unknown:rejected media_handshake:accepted
media_keyframe:received media_packets:3`. Runner confirmed alive at
the end (`RWH status=ok`). POST-MERGE re-verification at the MERGED
main SHA: runner `prepare fbcaca9b551446fe68e4aae03f8f61ca0c8f3701`
(allow-listed action) → `build` → `RWH status=build_ok`; `unit-tests`
→ `100% tests passed out of 251` (245 baseline + 6
`WindowEmission.*`, all green on MSVC; the 6 live-WGC/MF members skip
by design in session 0), `Total Test time (real) = 52.09 s`, `RWH
ctest_exit=0`, `RWH status=tests_ok`; `selftest` → `RWH
selftest_exit=0`, `RWH status=selftest_ok`, JSON `passed:true
pairing:accepted launch:started launch_unknown:rejected
media_handshake:accepted media_keyframe:received media_packets:3`;
runner alive at the end (`RWH status=ok`). The `rwh-host --selftest` does NOT
exercise window emission (the selftest is deterministic and never
starts the Win32 window source — no real windows exist there);
production emission is verified by the portable test suite + code
wiring. Win32 app targets NOT RUN on macOS by design (AGENTS.md).

Earlier header state (2026-12-01, RW-H-014 — **MERGED to main @
`c93ccfb4b310ff6952d6e1d72d46bc612d1ad2c7`**): the PRODUCTION
capture → encode → stream media path (plan FR-03/FR-06 Stage 1 host
side) + the two debug fixes are merged into main. The two fixes:
(1) **paired-key persistence (PROTOCOL §7.6)** — the §9.2 session key
is released only when a later pairing epoch SUPERSEDES it, never on a
signaling disconnect (T2-DEBUG-1); (2) **the §9.5 keyframe-anchor**
(T2-DEBUG-2) — the LIVE push-loop 0-packets defect was root-caused to
the MFT batch output arriving as bursts (~8 frames in <100 ms after a
multi-second cold start), so the drop-obsolete `latest()` slot held the
last (non-keyframe) frame of each burst and the 20 ms tick never
sampled a keyframe; the §9.5 first-packet-must-be-keyframe gate then
skipped every tick. Fix: `LatestFrameStore` retains the most recent
KEYFRAME per window separately from the drop-obsolete latest slot
(bounded: one frame per window, overwritten by each newer keyframe) and
exposes it via `IMediaFrameProvider::latestKeyframe()` (a virtual with
a default `nullopt` impl — source-compatible, internal C++ interface,
NO protocol change); the push loop starts a fresh stream on that
retained keyframe when the live latest is absent or not a keyframe. The
T2-DEBUG-2 temporary diagnostics (PUSHDIAG/STOREDIAG) were removed in
the fix commit (the tokens survive only in this file's prose).
**Clean FAST-FORWARD** (main was @ `bfd43b3` = the merge-base; 12
commits: the feat + MSVC/portability fixes + the two debug fixes +
tests + docs; pushed to origin/main). **Merged-revision verification @
`c93ccfb`** (T2-MERGE integration gate, run on the MERGED main):
  * **macOS** (macOS 27.2.1, CMake 4.5.1, Ninja 1.13.2, clang/Apple):
    `cmake -S remote-windows-host -B remote-windows-host/build && cmake
    --build remote-windows-host/build -j && ctest --test-dir
    remote-windows-host/build --timeout 240 --output-on-failure` →
    build exit 0, **206/206 CTest**, `Total Test time (real) = 5.52
    s`, exit 0. Win32 app/encoder targets NOT RUN on macOS by design
    (AGENTS.md).
  * **Windows runner** (DESKTOP-PC, MSVC 14.51.36231 / Windows SDK
    10.0.26100.0 / CMake 4.5.1 / Ninja 1.13.2 / git 2.54.0; runner
    `prepare c93ccfb` + allow-listed actions): `build` → `RWH
    status=build_ok`; `unit-tests` → **`100% tests passed out of
    233`**, `Total Test time (real) = 50.29 s`, `RWH ctest_exit=0`,
    `RWH status=tests_ok` (233 = 231 prior + 2 new consent/flag-gated
    members — `win32_media_e2e_test` real-window e2e +
    `WgcCaptureH264.LiveWgcEncodeToMediaChannel` — that honestly SKIP
    at the ctest level in session 0); `selftest` → `RWH selftest_exit=0`,
    `RWH status=selftest_ok`, JSON `passed:true stage:""
    pairing:accepted media_handshake:accepted
    media_handshake_reject:rejected media_keyframe:received
    media_packets:3`.
  * **LIVE media test on the merged SHA** (consented
    `win32_wgc_capture_test.exe --wgc-media`, user session via schtasks,
    `C:\rwh\rwh-media-live.log`): **`RWH-E2E media_channel_au=1
    keyframes=1 encoded_total=56 packets_sent=1 obsolete_drops=1590
    encoder_sessions=8 encoder=Microsoft AVC DX12 Encoder`** — first AU
    = keyframe (in-band SPS+IDR, §9.5), `TEST_EXIT=0`. Known: the test
    window goes quiet after ~56 frames, so `au=1` is expected and
    acceptable. Runner left at `c93ccfb` (clean, no orphan processes).
**Remaining USER ACTION (pending):** production `rwh-host.exe` needs its
own one-time WGC capture consent (per-image, session-0-incompatible — a
USER ACTION) before the production media path can be verified
end-to-end on the desktop.

Earlier header state (branch state, 2026-12-01, RW-H-014 branch — NOT
merged): the `rwh-host --selftest` media stage was FAILING on the
runner (`stage=media`, `handshake=none reject=rejected packets=0`).
Root-caused to the §9.2 paired-key ACCEPT path: `SessionAuth`
released the paired session key when the SIGNALING connection
disconnected, so by the time the selftest's media stage ran its §9.2
handshake the key was gone from `PairedKeyStore::activeKeys()` and
every handshake was rejected — contradicting PROTOCOL §7.6
("pairing state persists" across a disconnect). Fix: the key is now
released only when a later pairing epoch SUPERSEDES it (never on a
signaling disconnect). Added 2 portable regression tests
(`media_key_lifecycle_test`) that exercise the real accept path
(macOS: 204/204). Selftest media stage now passes on the runner.
See the RW-H-014 section for evidence.

Earlier header state (branch state, 2026-12-01, superseded by the
RW-H-012 merge): the interactive-session encode crash was ROOT-CAUSED
and FIXED on branch `agent/H-MEDIA/RW-H-012` (base `685865c`): the
MFT's async worker thread races the MFT's own destruction — releasing
the adopted MFT after EOS + drain faults `0xc0000005` — fixed with the
bounded wedge-leak in `stop()`, and the second-in-box-MFT `SetInputType`
fault forces name-based candidate selection (production MFT = first
instance). Interactive `H264EncoderMf` suite green: 4 PASS + 1
measured-wedge SKIP, exit 0.

Earlier header state (2026-11-28, superseded for RW-H-012): H.264
encoder backend, branch `agent/H-MEDIA/RW-H-012`, base `6ae8123`,
final code tip `61ceaa0` + docs; caller-driven MFT refactor IMPLEMENTED,
MSVC `build_ok`, session-0 runner green (213 passed + 6 honest
session-0 skips, 0 failed), interactive PRODUCTION encode path crashed
`0xc0000005` — now fixed, see above and the RW-H-012 section. The
throwaway candidate smoke DID work (selects "Microsoft AVC DX12
Encoder"). Full detail, the measured encoder envelope, and the HONEST
encoder correction (NVIDIA 30/30 uncorroborated / D3D11 dead / QSV
dead / MS-AVC DX12 = the only working path) are in the RW-H-012 section
below.

Earlier header state (preserved for context — RW-H-013 INTEGRATED —
main == origin/main @ `e14516c6efd7861a6e4b9b66ae8ebdfaf31be19d`,
fast-forward of branch
`agent/H-NET/RW-H-013` (2 commits from main @ `c62c5e04d9d87df58ccd22ca1b87bff29099178e`:
`8989997` fix + `e14516c` docs). Merged-revision verification:
**194/194 macOS CTest** @ `e14516c` (exit 0, 1.52 s) + **Windows runner
@ `e14516c`: `100% tests passed out of 213` = 212 passed + #213 skipped
by design** (`WgcCapture.HermeticConsentGatedPipeline` clean skip in
session 0), `Total Test time (real) = 18.41 s`, `RWH ctest_exit=0`,
`RWH status=tests_ok` — single run, deterministic: the loopback-E2E
SEGFAULT flake class is resolved by construction (no detached signaling
workers remain). Root cause + pre-merge stability gate evidence in the
RW-H-013 row of the Windows runner table below.)

Earlier header state (preserved for context — RW-H-013 — the
loopback-E2E SEGFAULT flake class is RESOLVED: root cause identified and
fixed at `8989997e2ca0daba155a880fb0ecc9ce96af33ea` on branch
`agent/H-NET/RW-H-013` (base main @
`c62c5e04d9d87df58ccd22ca1b87bff29099178e`); branch pushed, NOT merged
to main. Stability gate green at the fix SHA: **194/194 macOS CTest** +
**5 consecutive Windows runner full runs** (each `100% tests passed out
of 213` = 212 passed + #213 skipped by design) + **5×5 single-member
matrix** of the 4 formerly-observed members (20/20 green).)

Earlier header state (preserved for context — RW-H-011b INTEGRATED — main @
`afcfd1c355003d04d1751303adb5bc7ffe0a1320`, fast-forward of branch
`agent/H-MEDIA/RW-H-011b` (5 commits from main @ `f51f2e4`: `de86794`,
`76038e1`, `7dc6d4d`, `191caa2`, `afcfd1c`); pre-merge fix detail and
evidence in the RW-H-011b row of the Windows runner table below.
Merged-revision verification: **194/194 macOS CTest** @ `afcfd1c` +
**Windows runner @ `afcfd1c`: 213/213 executed = 212 passed + #213
skipped by design** (`WgcCapture.HermeticConsentGatedPipeline` clean
skip in session 0), `100% tests passed out of 213`, `Total Test time
(real) = 18.40 s`, `RWH ctest_exit=0`, `RWH status=tests_ok` (MSVC
14.51.36231 / SDK 10.0.26100.0, RelWithDebInfo, Ninja). At the time,
OPEN: the loopback-E2E SEGFAULT flake class remained unresolved
(observed members across Windows runs:
`SessionAuthE2E.RotateOrCurrentCodeAfterConsumePairsNewClient`,
`SessionAuthE2E.UnpairedClientControlRejectedOverChannel`,
`SessionAuthE2E.PairedServicesHeartbeatPiggyback` (SEGFAULT),
`SignalingE2E.MalformedFramesCountedNotCrash` — intermittent, different
member per run, Windows-only, macOS green at the same SHA) — now
RESOLVED by RW-H-013 (above).)

Earlier header state (preserved for context — RW-H-011 INTEGRATED —
merged into main @ `d363c93d955e79e2cc1f0a9da8a2cca3ebb488ff`
(fast-forward from `42e46b7`); merged-revision verification: **194/194
macOS CTest** (exit 0) + **Windows runner @ `d363c93`: build exit 0
(`RWH status=build_ok`) + 213/213 unit tests = 212 passed + 1 skipped
by design (`RWH status=tests_ok`, `RWH ctest_exit=0`)** — #213
`WgcCapture.HermeticConsentGatedPipeline` skips cleanly in session 0
(hermetic consent-gated live-capture test). Pre-merge branch state
`agent/H-MEDIA/RW-H-011` @ `d363c93` (code-identical tip): Stage 1
portable capture-session pipeline (FR-03/FR-06) —
`ICaptureSurfaceSource`/`IFrameConsumer` seams with typed
`CaptureError{ConsentRequired, SourceClosed, ...}`, `CaptureSessionManager`
(auto-share of auxiliary windows from the `WindowRegistry`, parent
retention, minimize-pause, size-change recreation + IDR, `SourceClosed`
isolation), bounded drop-obsolete `FrameGate`, per-session metrics,
encoder seam over the RW-H-007 media-core factory (no media-core files
modified) — **194/194 macOS CTest** (178 prior + 16 new
`capture_pipeline_test`); Stage 2 Win32 WGC adapter
(`win32/capture/WgcCaptureSource`: per-surface `GraphicsCaptureItem` +
D3D11 frame pool, consent gate via `RequestAccessAsync(Programmatic)`
bounded poll, null-frame×30 `SourceClosed` safety net) + hermetic
consent-gated Windows test — **Windows runner @ `d363c93`: build ok +
212 passed / 1 skipped (`RWH status=tests_ok`)**; pre-task runner
baseline 196/196 @ `42e46b7`. RW-H-010 window registry remains merged
into main @ `c97bbbf48f3d2aa5bb7de9abc5d41922c8a4174c` (178/178 macOS +
Windows runner build_ok + 196/196 @ `c97bbbf`); RW-H-009 Win32 catalog
is the last fully-verified Windows item (157/157 + selftest_ok @
`7bb5687`). Client C-MEDIA (RW-C-003) media channel merged into main at
`c5320e3` on 2026-11-25 (client `docs/STATUS.md`); the host tree was
unchanged by that merge.)

## Implemented and verified

| Item | Evidence |
|---|---|
| Per-window capture-session pipeline (RW-H-011 Stage 1, H-MEDIA, plan FR-03/FR-06): `core/capture_source.{hpp}` (portable `ICaptureSurfaceSource` seam: `startSurface`/`stopSurface`, `CapturedFrame{window_id, seq, timestamp, w, h, format, payload}` → `IFrameConsumer`, typed `CaptureError{None, ConsentRequired, SourceClosed, SurfaceNotAvailable, InternalError}`), `core/capture_encoder.{hpp}` (`IVideoEncoder`/`IVideoEncoderFactory`/`IEncodedFrameConsumer` per-session encoder seam — the RW-H-007 media core plugs in here; no media-core files touched), `core/capture_gate.{hpp,cpp}` (bounded per-session `FrameGate`: fixed max depth, drop-oldest-obsolete, thread-safe, `droppedCount`), `core/capture_session_manager.{hpp,cpp}` (`CaptureSessionManager`: consumes the real `WindowRegistry` notification vector from the app layer — Announce/Reannounce → FR-03 auto-share (independently rendered surface of an already-shared app session starts its own session with NO manual request, ANY pid, correlation from the registry; ChildControl never), parent retention (dialog destroy stops only the dialog), destroy → stop ONLY that session, minimize → Pause (default, configurable `LowFps` at `minimize_low_fps`), resume = fresh surface start + IDR, size/dpi change → coalesced session recreation (stop+start, new geometry, IDR; position-only moves do NOT recreate), `SourceClosed` → session Ended + bounded recreation attempts (`max_recreate_attempts`) on later registry news + IDR on restart, per-session worker thread (isolation: one slow/dead encoder never blocks others), per-session `CaptureSessionMetrics` (frames received/delivered/dropped, queue depth + max depth, keyframe requests, last-frame ts, geometry, error count, state) for later STREAM_STATUS/PERFORMANCE_STATS) | 16 new test cases in `tests/capture_pipeline_test.cpp` (portable; fake source + real `WindowRegistry` + scripted notifications): per-window independence (stop A keeps B), unshare/reshare resource release, auto-share of auxiliary surface (different pid, same app_session_id, zero manual calls), ChildControl never auto-shared, parent retention + dialog-destroy-stops-only-dialog, minimize pause/resume with fresh frame + IDR, LowFps policy configurable, share-while-minimized starts paused, size-change recreation (stopSurface + IDR, new geometry), position-only move no-recreate, drop-obsolete bounded at fixed depth (bound asserted under load, accounting identity received==delivered+dropped+queue), metrics correctness, `SourceClosed` isolation + recreate, `SourceClosed` bounded-attempts exhaustion, `ConsentRequired` typed error surfaced with no shared session left. macOS **194/194 CTest** (previous 178 + 16 new, 0 failed; commands below). Win32 WGC adapter = Stage 2 (this branch) |
| Win32 WGC capture adapter (RW-H-011 Stage 2, H-MEDIA, plan FR-03): `win32/capture/WgcCaptureSource.{hpp,cpp}` — the Windows.Graphics.Capture implementation of the portable `ICaptureSurfaceSource` seam. Per window: `GraphicsCaptureItem` from HWND via `IGraphicsCaptureItemInterop::CreateForWindow` (Win10 1903+, windows.graphics.capture.interop.h) + free-threaded `Direct3D11CaptureFramePool` (Win10 1809+; FrameArrived on the pool's internal worker thread — no message pump) + per-surface capture worker thread + `GraphicsCaptureSession` (`IsBorderRequired=false`). **Consent gate (mandatory, human-interaction-aware)**: before the first `CreateForWindow` in a process, `GraphicsCaptureAccess::RequestAccessAsync(GraphicsCaptureAccessKind::Programmatic)` → `IAsyncOperation<AppCapabilityAccessStatus>` (Win10 2104+) with a BOUNDED 2 s wait — the OS prompt is a USER ACTION (a human at the PC); unanswered/Denied/Unavailable → typed `ConsentRequired`, never a blocking capture; Granted is cached for the process. "IsUserConsentGranted" is NOT a documented API (both candidate Learn pages 404 on the doc-check date) — `RequestAccessAsync` is the documented consent path. Session `Closed`/item `Closed` → `onSourceError(SourceClosed)` (manager recreation path) except `AccessDenied` → `SourceUnavailable` (manager ends the session WITHOUT retrying — consent is a user action, never spin against a refusal; portable manager patch in this change). Minimized/occluded: WGC halts delivery (no event) — the portable manager drives pause/resume and resume restarts the surface (fresh frames + IDR). **Pixel path (documented choice)**: each WGC D3D11 frame (B8G8R8A8 UNORM) → bounded per-window D3D11 STAGING texture (CPU_ACCESS_READ, actual frame size, row pitch handled) → tight CPU BGRA8 `CapturedFrame::pixels`. No full-screen GPU readback. A zero-copy GPU→encoder path is NOT possible yet: the `IVideoEncoder` seam takes CPU pixels and the media core has NO D3D11 encoder input (no H.264 encoder in the tree — ADR-0007 "video pipeline not yet integrated"); the real encoder backend (D3D11/MF H.264, Win32-only) is the cross-owner H-MEDIA follow-up filed with this task's report. **WGC API doc-check 2026-11-27** (learn.microsoft.com): CreateForWindow (1903), CreateFreeThreaded (1809), CreateCaptureSession/StartCapture/Close/IsBorderRequired, Closed events + reasons, RequestAccessAsync/Programmatic/AppCapabilityAccessStatus (2104), IsUserConsentGranted not documented (404). Windows-only target (`rwh_win32_capture`, CMake-guarded) — NOT RUN on macOS by design (AGENTS.md: Win32 targets do not compile there) | Hermetic consent-gated Windows test `tests/win32_wgc_capture_test.cpp` (WIN32-only target `win32_wgc_capture_test`): creates its OWN top-level window (320×200 client, painted, known DPI via GetDpiForWindow) and drives the REAL adapter through the portable manager; IF consent not granted → typed `ConsentRequired` path asserted + live-capture assertions GTEST_SKIP (granting consent is a USER ACTION); IF granted → ≥5 frames with EXACT physical pixel dimensions + correct window_id routing + IDR at start + unshare releases all adapter resources; headless session (session 0) → frame assertions GTEST_SKIP (WGC needs a desktop — run interactive via schtasks). All waits bounded — the test can never hang on UI. Windows runner verification at the task-branch SHA: see the Windows runner table below |
| Window registry core (RW-H-010 Stage 1, H-WINDOWS, plan FR-03): `core/window_registry.{hpp,cpp}` — live registry of top-level windows; durable `window_id` = UUID v4 assigned once at first sight (HWND never the remote identity, ADR-0006); full `WindowRecord` (hwnd transient, pid/tid, title, class, DPI-aware client-area geometry, visible/enabled/minimized/maximized, z-order rank, active, owner/parent/root-owner native edges + resolved remote window_ids, role, modality, app_session_id, surface kind); event state machine (create/show/hide/destroy/name-change/location-change/z-order/focus/minimize/restore/enable) with idempotent re-delivery and HWND-recycling → fresh UUID; reconciliation scan ("scan wins for current truth, events win for history" via per-field event recency) recovering missed creates/destroys, idempotent; relationship graph (owner/parent resolution incl. late-owner Reannounce, nested root-owner chains); ADR-0006 session correlation (owner/root-owner chain cross-PID, corroborated pid-set, focus-transition chain — PID alone NEVER correlates, explicit counter-example test); surface classification (WS_CHILD-style = ChildControl, never a duplicate capture stream; owned/popup top-levels = own stream); modality inference (none / window-modal / app-modal from owner + owner+sibling enabled state, portable seam) | 33 new test cases in `tests/window_registry_test.cpp` (lifecycle, HWND reuse, reconciliation, nested/cross-PID dialogs, z-order, focus, destroy cleanup, anti-pattern correlation, surface, modality, session grouping) — macOS **178/178 CTest** (previous 145 + 33 new, 0 failed; commands below). Win32 adapter = Stage 2, **DONE and runner-verified at `6ea4591`** (evidence in the Windows runner table) — NOT RUN on macOS by design: Win32 targets do not compile there |
| Protocol contract v0.1.0 (schema, VERSION, 22 test vectors, export tool) | `tools/export_protocol.sh` runs, produces **per-file** `SHA256SUMS` (fixed 2026-11-24: the old script hashed the printed file list, yielding one `-:` entry; now `sha256sum` over each file); export re-verified 25/25 |
| `core/` portable protocol model: types, JSON codec, semantic validation, version parsing, FPS gate, catalog, window relationships, input/key mapping, pairing, power policy, authorization | 104/104 CTest tests pass (commands below) |
| `network/` portable signaling: length-prefixed framing, TCP socket, signaling server/client (HELLO/pairing/heartbeat) — deterministic shutdown: `SignalingServer` tracks its per-connection worker threads and joins them all in `stop()` (never detached), so no worker can outlive the server or its handler (RW-H-013 fix `8989997` — the previous detached-worker design was the root cause of the Windows-only loopback-E2E SEGFAULT flake class; see the Windows runner table) | `signaling_e2e_test` loopback + concurrent clients + malformed-frame handling pass |
| `app/` session authorization + pairing state machine (RW-H-004, H-NET): per-connection `SessionAuth` (unpaired/pairing/paired/locked), shared `PairingHost` one-time-code store (single use), typed `not_paired` rejections for gated control kinds, post-pairing empty catalog, extended `--selftest` full handshake; tray pairing-code display/rotation (RW-H-005, H-FOUND) | `session_auth_test` (21 tests: 16 state-machine + 2 PairingHost rotation + 3 loopback e2e; the 3 RW-H-005 tests added 2026-11-24) + `--selftest` report (evidence below) |
| `docs/PROTOCOL.md` framing, validation, authorization, lifecycle rules | present, normative for both peers; codec now enforces `window_id` UUID format and `title` ≤ 512 chars at decode time (`bad_uuid` / `title_too_long`) |
| Media channel normative spec (RW-H-006, CONTRACT): PROTOCOL §9 — TCP 47988, handshake, key derivation (matching `core/pairing.cpp`), little-endian binary framing, stream lifecycle, robustness, security (ADR-0008) + golden vectors `protocol/test-vectors/media/` (3× AES-256-GCM + key derivation; generated with CryptoKit, independently re-verified with pyca/cryptography, OpenSSL 3.5.9 EVP, and shasum CLI) | `bash tools/export_protocol.sh <dir>` → bundle incl. `test-vectors/media/*.json` in SHA256SUMS (27 entries, verified); Client snapshot re-synced via `tools/sync_protocol_from_host.sh` (`shasum -a 256 -c` OK); §7.4 session-key formula corrected to the implemented `rwh-pairing-v1\|code\|host_name`; stale WebRTC note in §1 removed |
| `media/` portable media core (RW-H-007, H-MEDIA): the machine-facing parts of PROTOCOL §9 — binary packet framing (§9.4, 13-byte LE header, exact-byte unit test), per-window stream key / nonce-prefix derivation (§9.3, golden `key-derivation.json` reproduced exactly), thread-safe stream registry (§9.5, per-stream `core::FpsGate`, 16-bit collision documented: last add wins), RFC 2104 HMAC-SHA256 (§9.2 handshake, RFC 4231 TC1/TC2), portable `IAead` interface + Windows CNG AES-256-GCM backend (`AeadCng`, WIN32-only TU) | 127/127 macOS CTest (previous 104 + 23 new media tests, command below) + **CNG backend VERIFIED on the Windows runner**: `unit-tests` @ `d5c1f044` → `100% tests passed out of 130`, `RWH status=tests_ok`, incl. `MediaAeadCng.GoldenVectorsReproducedExactly` (all three `aes-256-gcm.json` ciphertext+tag values reproduced by live BCrypt on DESKTOP-PC), `RoundTrip1000Bytes`, `OpenRejectsTamperedCiphertext` (evidence below) |
| Win32 catalog + launch adapters (RW-H-009, H-CATALOG): `win32/catalog/` — `StartMenuSource` (per-user + per-machine Start Menu scan via `IShellLinkW`, dedupe, `app_id` derivation, URI classification: `ms-appx:`/`ms-app://` targets kept, other URI schemes skipped — FR-01), `Win32Launcher` (allow-listed `ShellExecuteExW`; the .lnk is resolved with `IShellLinkW::GetPath` + `GetFileAttributesW` existence check BEFORE the shell call — the shell's own resolution of a broken target blocks indefinitely in headless session-0, verified live; empty target → `launch_failed`, URI targets skip the existence check, COM-down → `launch_failed`), `Win32ProcessProbe` (`OpenProcess`/`WaitForSingleObject` on the launcher's retained NOCLOSEPROCESS handle). App wiring: `AppController` injects `ControlServices` (real catalog, real launches, heartbeat piggyback) and `--selftest` now exercises the full path: pairing → catalog (3 entries from the real Start Menu scan) → `launch_app` of a Start Menu entry → `launch_result started` → unknown app_id → `rejected` | macOS 145/145 CTest (143 portable + 2 new WIN32-unbuildable-on-macOS test files excluded; the 2 new are the Win32 test suites, Windows-only) + **Windows runner @ `7bb56873ae575e2da641c949f2f2fb74fb9532bd` (2026-11-25): `100% tests passed out of 157` (145 portable + 3 CNG + 9 WIN32-only: 5 `StartMenuSource` + 4 `Win32Launcher`), `Total Test time 0.91 s`, `RWH ctest_exit=0`, `RWH status=tests_ok`; `selftest` → `{"selftest":true,"passed":true,"port":47987,"reply_kinds":"hello;pairing_challenge;pairing_result;app_catalog;launch_result;launch_result","pairing":"accepted","catalog_entries":3,"launch":"started","launch_unknown":"rejected"}`, `RWH selftest_exit=0`, `RWH status=selftest_ok`** (evidence below) |
| Runner feedback rounds 3–4 (2026-11-25, plan rule 2 — live 24H2 findings recorded in code comments): round 3 run @ `d97ab841` → 3 failures: (a) `Win32Launcher.DeletedTargetIsLaunchFailed` hit the 300 s per-test timeout — `ShellExecuteExW` blocked in the shell's resolution of a missing-target .lnk in session-0 (the safety net converting a 3.5 h hang class into a clean 300 s failure); (b) the kill test raced a cmd.exe process that exits instantly on stdin-EOF under sshd (stale-handle `WAIT_FAILED`); (c) `SLGP_FILESYSTEM` made `GetPath` fail for URI targets, silently dropping ms-appx shortcuts. Fixes (`9a0b911b`): pre-resolve before the shell call, kill test retargeted to `msg.exe "/W *"` (plain Win32, blocks until killed; waits on the launcher's retained handle) → 156/157. Round 4: sole remaining failure `StartMenuSource.DisplayNameFallbacksAndAvailability` — probed the PC (WScript.Shell: create .lnk, `SetPath` to an ms-appx URI, Save, reopen → `TargetPath=[] URL=[]`): **URI targets set through `IShellLinkW::SetPath` do not persist on Windows 11 24H2**, so the fixture shortcut genuinely has no retrievable target and the source correctly skips it; the test now verifies the premise (`fixtureTargetEmpty()`: record absent AND target unretrievable — a retrievable-but-missing record is still a regression) instead of assuming the record exists, keeping the strong assertions for OSes where URIs do persist (`8967f00`) → 157/157 | `9a0b911b` runner run: 156/157, launcher tests 0.04 s / 0.08 s; `7bb5687` runner run: **157/157 PASS** (line above) |
| ADRs 0001–0009 | `docs/decisions/` (0008: MVP media transport — TCP 47988, H.264, AES-GCM, WebRTC deferred; 0009: single-repo topology deviation from plan §4.3) |
| `core/catalog_service` portable catalog + launch domain (RW-H-008, H-CATALOG): `CatalogSource`/`CatalogService` (scan → dedupe → protocol-ready `app_catalog` snapshot, revision + broadcast bookkeeping), `AppLauncher`/`ProcessProbe` interfaces + `LaunchService` (allow-listed launch by `app_id`, per-app launch sessions with UUID session ids, liveness sweep → `app_status`), `makeUuid`; `app::ControlServices` injection into `SessionAuth` (real catalog reply, real launch result, heartbeat piggyback for `app_catalog_changed` + `app_status` — thread-local, no cross-connection writes; nullptr = byte-identical legacy placeholders) | 143/143 macOS CTest (previous 127 + 14 `catalog_service_test` + 2 loopback `session_auth` e2e with wired services, command below) + **Windows runner `unit-tests` @ `d342bb3`: `100% tests passed out of 146`, `RWH status=tests_ok`** (146 = 143 portable + 3 CNG-only). Integration review fix `d342bb3`: `CatalogService::find()` returns a record copy (the child's pointer return was only valid under the now-released lock → UAF under a concurrent forced rescan) and `LaunchService::sessions()` returns a locked copy |
| Production capture → encode → media-channel wiring (RW-H-014, H-FOUND, plan FR-03/FR-06 Stage 1 host side): the PRODUCTION path has no null/mock encoder — `app/PacedMfH264Encoder.hpp` (`PacedMfH264Encoder` + `PacedMfH264EncoderFactory` over the `IVideoEncoderFactory` seam, WIN32-only): enforces the MEASURED ≤8-frame MFT batch envelope on top of the RW-H-012 caller-driven `MfH264Encoder` — each MFT instance runs exactly one 8-frame batch (feed → caller-driven pump → EOS + release = the bounded wedge-leak session model, one MFT COM set per batch, recorded in the header) and RE-ESTABLISHES (fresh MFT → fresh stream-start IDR with in-band SPS/PPS = the §9.5 resync point after every batch boundary / size change / error); `requestKeyframe()` re-establishes instead of the measured-wedge mid-stream `COMMAND_FLUSH`; exceptions across the COM boundary are contained (drop + `onEncoderError`, never a host crash). App wiring (`AppController::runGui`, WIN32): `Win32WindowSource → WindowRegistry → ProductionWindowSink` (session sync + explicit share of session-associated IndependentTopLevel windows; vanished launch session → unshare ONLY its windows, FR-04) → `CaptureSessionManager` (RW-H-011) over `WgcCaptureSource` with the paced MF factory → `LatestFrameStore` (NEW `app/LatestFrameStore.{hpp,cpp}`: the `IEncodedFrameConsumer` write side AND the `net::IMediaFrameProvider` read side — FR-06 drop-obsolete, exactly one frame per window, never queued) → `MediaServer` on TCP 47988 (`network/media_server.{hpp,cpp}`, NEW, portable: §9.2 HMAC handshake verified against the `PairedKeyStore` — no pairing → no media (§9.7); §9.3 stream registration from the shared-window set; §9.4 framing + per-connection §9.4 nonce counter; §9.5 keyframe-first after (re)start; gap → send only on a keyframe, out-of-order non-keyframe DROPPED and counted (FR-06); bounded recv/send timeouts; tracked threads, `stop()` joins everything and releases every registered stream — no orphaned state). `app/PairedKeyStore.{hpp,cpp}` (NEW: refcounted paired session keys, `SignalingSessionHandler` acquires on pair / releases on disconnect — §9.2/§9.3 key source; secrets never logged) + `TcpSocket::setSendTimeoutMs` (bounded media sends). `--selftest` extended with the media exchange: wrong-key §9.2 reject + paired-key accept + keyframe-first §9.4 packets (fake-backed, deterministic, headless-safe) and the 4 new report keys. Portable tests: `tests/media_server_test.cpp` (8 cases: handshake accept/reject, keyframe-first + exact framing, gap drop + keyframe resync, unpaired rejection, stream lifecycle, stop teardown) + real-window e2e `tests/win32_media_e2e_test.cpp` (WIN32-only: the process's OWN repaint window → real WGC → real paced MF H.264 → §9 channel, in-process client decrypting with the REAL `AeadCng` — ≥1 annex-B access unit, first a keyframe (IDR + in-band SPS); consent-gated + session-context-aware, all waits bounded, honest SKIP with the measured reason) | macOS **206/206 CTest** on the **merged main @ `c93ccfb`** (0 failed; commands below). Win32 app targets NOT RUN on macOS by design. Windows runner (build/unit-tests/selftest) + LIVE media-channel verification at the **MERGED main SHA**: see the header + the runner table row `RW-H-014` |
| FR-08 typed power adapter (RW-H-015, H-POWER): `core/power_privilege.hpp` (NEW: portable `PrivilegeChecker` interface — the SE_SHUTDOWN_NAME gate, NEVER escalates: no UAC/runas/service trick), `core/power_policy.{hpp,cpp}` (EXTENDED: `PowerController` gains an optional `PrivilegeChecker*` — the gate runs AFTER enum/paired/authorized and BEFORE the executor; insufficient privilege → DENIED `privilege_denied`, the executor is never invoked; nullptr = byte-identical legacy, the 5 existing `PowerPolicy` tests untouched and green; `core::PowerAction` gains `UNSPECIFIED=0`, rejected `invalid_enum`), `core/power_service.{hpp,cpp}` (NEW: the FR-08 ADAPTER — one protocol `SystemPowerRequest` → one typed `SystemPowerResult`; maps the wire enum, feeds paired+authorized from the session pairing state (v0.1.0: pairing IS the power authorization, PROTOCOL §6), maps `PowerOutcome` → accepted/denied/failed; NO auto-retry: one request = at most one executor invocation (PROTOCOL §10/ADR-0004); `accepted` ≠ "the system is off"), `win32/power/Win32PrivilegeChecker.{hpp,cpp}` (NEW, WIN32-only, `rwh_win32_power`: `OpenProcessToken` + `LookupPrivilegeValueW(NULL, L"SeShutdownPrivilege")` + `AdjustTokenPrivileges` (the documented enable step, not escalation) + Vista+ return-buffer verification; `ERROR_NOT_ALL_ASSIGNED` → `privilege_denied`, token API failure → `privilege_error:<win32 code>`), `win32/power/Win32PowerAction.{hpp,cpp}` (NEW, WIN32-only: the documented Win32 path behind the `PowerExecutor` seam — SLEEP: `SetSuspendState(FALSE,FALSE,FALSE)` (FALSE + `GetLastError()==ERROR_SUCCESS` = accepted, the documented quirk); SHUTDOWN: `InitiateSystemShutdownExW(nullptr, <fixed message>, 10, FALSE /*no force*/, FALSE /*no reboot*/, planned reason)`; exactly one OS call per request; NEVER called from tests). App wiring: `ControlServices.power` (additive, nullptr = byte-identical placeholder), `SessionAuth` routes a PAIRED `system_power_request` through the adapter + `session.power` audit branch (stable fields only), `AppController::runGui` (WIN32) constructs the real gate + actions + adapter; `--selftest` deliberately wires NO power service (a real power path is unreachable from the selftest). NO protocol change (`system_power_request`/`system_power_result` already normative; decode already rejects non-sleep/shutdown) | 8 new `PowerAdapter` cases in `tests/power_adapter_test.cpp` (portable; ALL with a MOCKED power action — no test can reach a real SetSuspendState/InitiateSystemShutdownExW): accepted SLEEP + SHUTDOWN (gate granted → PowerAction invoked exactly once → accepted), privilege-denial (insufficient SE_SHUTDOWN_NAME mocked → DENIED `privilege_denied`, no escalation path, PowerAction NOT invoked; applies to SLEEP too), no-auto-retry (failed request → exactly ONE PowerAction attempt → FAILED), only-enum (UNSPECIFIED → DENIED `invalid_enum`, no PowerAction, no gate side effects), unpaired-denied-before-action-and-gate (no privilege-state leak to unpaired clients), null-gate legacy behavior. WIN32-only `tests/win32_power_smoke_test.cpp` (2 cases: the REAL adapters construct + the REAL privilege check runs against the test process token only — NO power action triggered; the bound executor is never invoked). macOS **214/214 CTest** on the task branch (previous 206 + 8 new, 0 failed; commands below). Win32 power targets NOT RUN on macOS by design. Windows runner build + unit-tests at the task-branch SHA (the real Win32 path compiles + the smoke test runs the real privilege check; request flows use the mock): see the runner table row `RW-H-015`. The REAL power action stays a separate HUMAN-gated task (plan §18.7 / T9) |

## Last successful build (this tree, portable core on macOS)

Commands:
```
cmake -S remote-windows-host -B remote-windows-host/build
cmake --build remote-windows-host/build -j
ctest --test-dir remote-windows-host/build --output-on-failure
```
Result: 2026-12-03 (T15 FINAL ACCEPTANCE, ORCH — main @
`66ec87a23fd50d2dcf18171ec1df4a56673aadf3` == origin/main, clean tree;
docs-only on the FLAKE-CAP code head
`9364cf3a55381a3fe349092bfdb5bb81b99ed780`), macOS 27.2.1, CMake 4.5.1,
Ninja 1.13.2, clang (Apple). Build clean (exit 0).
**317/317 tests PASSED on main @ `66ec87a`** ("100% tests passed out of
317"; standard build dir, RelWithDebInfo; the WIN32-only suites —
`win32_media_e2e_test`, the `rwh-host` app — are NOT RUN on macOS by
design; the full 363-test set + selftest are verified on the Windows
runner at code head `9364cf3`, quoted verbatim in the T15 FINAL
ACCEPTANCE entry at the top of this file). Prior record: 317/317 @
merged main @ `9364cf3` (the post-FLAKE-CAP re-run; entry at the top
of this file).
Result: 2026-12-02 (RW-H-018, H-INPUT, branch
`agent/H-INPUT/RW-H-018`, base main @ `81f8cd5`; **MERGED (FF) to main
@ `0f762cfa899e9b148a1eb34005986e641610ed0a`** — re-verified on the
MERGED main), macOS 27.2.1, CMake 4.5.1, Ninja 1.13.2, clang (Apple).
Build clean (exit 0).
**234/234 tests PASSED on the merged main** (222 baseline + 12 new
portable `InputRouterMapping/Route/State` + `InputSessionDispatch`
input tests; the new suite re-run ×3 on the merged main = 12/12 each,
deterministic; the 7 WIN32-only `Win32InputSmoke.*` cases and all
other WIN32 targets are NOT RUN on macOS by design). Prior record:
222/222 @ merged main @ `fbcaca9` (RW-H-017).
Earlier: 2026-12-01 (RW-H-017, H-WINDOWS, **MERGED main @
`fbcaca9b551446fe68e4aae03f8f61ca0c8f3701`** (fast-forward from base
main @ `2571ae3`; re-verified on the merged main)),
macOS 27.2.1, CMake 4.5.1, Ninja 1.13.2, clang (Apple).
Build clean (exit 0).
**222/222 tests PASSED** (216 baseline @ `2571ae3` + 6 new
portable `WindowEmission.*` emission tests; the new suite re-run ×3
= deterministic; the 2 WIN32-only `Win32PowerSmoke.*` cases and all
other WIN32 targets are NOT RUN on macOS by design). Prior record:
216/216 @ `2571ae3` (RW-H-016 merged main @ `f69f969`).
Earlier: 2026-12-01 (RW-H-015, **MERGED main @
`003bcd8365e9c5d424d80356f361177fd567abce`**), macOS 27.2.1, CMake
4.5.1, Ninja 1.13.2, clang (Apple).
Build clean (exit 0).
**214/214 tests PASSED** (re-verified on the MERGED main; previous 206
+ 8 new portable `PowerAdapter.*` FR-08 contract tests; the 2
WIN32-only `Win32PowerSmoke.*` cases are NOT RUN on macOS by design).
Prior record: 206/206 @ `c93ccfb` (205 + 1 new
`LatestFrameStoreTest.RetainsMostRecentKeyframe`; the
`MediaServerTest.RealStoreEncoderLikeFeedFirstPacketKeyframe` portable
store+gate harness from the T2-DEBUG-2 diagnostics commit is now
strengthened: batch 2 is gated until the first packet is in hand, so
the first packet must be batch 1's RETAINED keyframe — the §9.5
anchor — and is asserted byte-for-byte). The new retention test pins
the T2-DEBUG-2 fix: the store keeps the most recent keyframe per
window alongside the drop-obsolete latest() slot (overwritten by each
newer keyframe; nullopt for windows without a keyframe). Prior record:
204/204 after the T2-DEBUG-1 paired-key accept fix (the 2
`media_key_lifecycle_test` cases — unchanged, still green; they guard
the §9.2 accept path: (a) `PairedKeyPersistsAcrossSignalingDisconnect`
— pair → signaling disconnect → the §9.2 handshake under the real
session key is still ACCEPTED, per PROTOCOL §7.6 "pairing state
persists"; (b) `NewPairingSupersedesPreviousKey` — a later pairing
epoch supersedes the previous key). The 8 `media_server_test` cases
from the prior record are unchanged. The WIN32-only suites
(`win32_media_e2e_test`, the `rwh-host` app) build ONLY on Windows —
on macOS they are excluded from the CTest set (per AGENTS.md: Win32
targets do not compile on macOS; recorded as NOT RUN there). All
earlier suites unchanged and green at their prior counts. Prior build
record: RW-H-011 Stage 1 @ `078ea4c` — 194/194.

## Windows runner (Section 18.4) — verified

| Item | Evidence (2026-11-24) |
|---|---|
| Toolchain on DESKTOP-PC | VS Build Tools 2026 18.8.2, MSVC 14.51.36231, Windows SDK 10.0.26100.0, git 2.54.0 (preinstalled 2026-07-29); CMake 4.5.1 + Ninja 1.13.2 installed by the agent (user-level, no admin rights) |
| Runner | `tools/windows_runner.ps1` (PC: `C:\rwh\rwh-runner.ps1`, SHA256-verified at install) + `tools/windows-runner.sh` Mac wrapper; allow-listed actions only; machine-readable `RWH key=value` report |
| Exact-SHA build + unit tests | `windows-runner.sh unit-tests` @ `9450a49f8c58acb8c93680939e8b7f2dcb95d6c3`: `RWH sha=9450a49...`, `100% tests passed out of 83`, `RWH ctest_exit=0`, `RWH status=tests_ok` (RelWithDebInfo, Ninja, MSVC) |
| Portability fix found by the runner | POSIX `ssize_t` in the TCP layer is not declared by MSVC in C++ mode → `std::int64_t` (commit `978dc55`); clang still 83/83 |
| CNG AES-256-GCM media backend (RW-H-007) | `unit-tests` @ `d5c1f044a89ca09122475f987059b536cda5f0b6` (2026-11-24): `100% tests passed out of 130`, `RWH ctest_exit=0`, `RWH status=tests_ok` — the 3 `MediaAeadCng` tests PASS on MSVC/SDK 26100: golden vectors (ciphertext+tag, all three), 1000-byte round-trip, tamper rejection. CNG API corrections found by the runner (SDK 10.0.26100): `BCryptCreateKey` absent → `BCryptGenerateSymmetricKey`; GCM nonce+tag via `BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO` (pPaddingInfo), NOT via pbIV (a pbIV-only nonce yields `STATUS_INVALID_PARAMETER`); `BCRYPT_INIT_AUTH_MODE_INFO(info)` takes the struct NAME (macro wraps param in `&`) |
| Portable catalog/launch core (RW-H-008) | `prepare` @ `d342bb3258f4b13e1bba1226dbaea8da2cd95e95` (2026-11-25): `RWH status=prepared`; `unit-tests` @ same SHA: `100% tests passed out of 146`, `RWH ctest_exit=0`, `RWH status=tests_ok` (MSVC 14.51.36231 / SDK 10.0.26100, RelWithDebInfo, Ninja — 146 = 143 portable + 3 WIN32-only CNG); `selftest` @ same SHA: `{"selftest":true,"passed":true,"port":47987,"reply_kind":"app_catalog","envelopes":3,"pairing":"accepted","reply_kinds":"hello;pairing_challenge;pairing_result;app_catalog"}`, `RWH selftest_exit=0`, `RWH status=selftest_ok` (behavior unchanged — `AppController` does not wire `ControlServices` until RW-H-009) |
| Win32 catalog MSVC build (RW-H-009) | First MSVC compile of `win32/catalog/` — three build rounds found real SDK/MSVC discrepancies (clang on macOS hid all of them; plan rule 2, all recorded in the code): 4-arg `IShellLinkW::GetPath` (the 3-arg form does not exist in this SDK), 1-arg `IShellLinkW::SetPath` C++ signature, `std::towlower` NOT in `std` under MSVC 14.51 even with `<cctype>`/`<cwchar>` (replaced by a deterministic ASCII fold), `SLGP_FILESYSTEM`/`SLGP_LONGPATH` not declared by SDK 10.0.26100 `<shlobj.h>` under this project's version pins (locally `#ifndef`-defined, Microsoft-documented values 0x10/0x20). Build at `991dae4` completed: all 6 link steps OK (`rwh_win32_catalog.lib`, `rwh-host.exe`, both WIN32 test exes) |
| Runner hang triage + safety nets (2026-11-25) | First `unit-tests` ctest run at `991dae4` **hung ~3.5 h**: `win32_launcher_test` blocked in `ShellExecuteExW` — on Windows 11 24H2 `System32\notepad.exe` is an App Execution Alias stub for the PACKAGED Notepad, and app-model activation from the headless session-0 (sshd) context never completes (no process ever appeared; killed test PID 9736 + ctest PID 9148). Fixes committed: (a) the real-launch test now targets `%SystemRoot%\System32\cmd.exe` (plain Win32: starts, real PID + NOCLOSEPROCESS handle, idles on stdin, killable); (b) `ctest --timeout 300` per-test kill → clean failure instead of a block; (c) global 25-minute action watchdog in `rwh-runner.ps1` that kills a hung action (it then emits no `RWH status=..._ok` line → honest non-PASS; the `exit { block }` cleanup idiom is forbidden there — in this PS 5.1 context it terminates the script immediately, verified live). Runner re-uploaded SHA256-verified; `status` smoke-tested: `RWH watchdog_minutes=25`, `RWH status=ok` |
| RW-H-009 unit tests / selftest at the final SHA | `prepare` + `unit-tests` + `selftest` @ `7bb56873ae575e2da641c949f2f2fb74fb9532bd` (2026-11-25, after rounds 3–4 above): `RWH status=prepared`, **`100% tests passed out of 157`** (145 portable + 3 CNG + 9 WIN32-only: 5 `StartMenuSource` + 4 `Win32Launcher`), `Total Test time (real) = 0.91 s`, `RWH ctest_exit=0`, `RWH status=tests_ok` (MSVC 14.51.36231 / SDK 10.0.26100, RelWithDebInfo, Ninja; full chain exit 0); `selftest` → `{"selftest":true,"passed":true,"stage":"","port":47987,"reply_kind":"launch_result","envelopes":5,"pairing":"accepted","reply_kinds":"hello;pairing_challenge;pairing_result;app_catalog;launch_result;launch_result","error":"","catalog_entries":3,"launch":"started","launch_unknown":"rejected"}`, `RWH selftest_exit=0`, `RWH status=selftest_ok` |
| RW-H-010 Stage 2 — Win32 window-registry adapter (2026-11-27, task-branch SHA `6ea4591f273648e9abf0bd06d95d41fc298baa86`, branch `agent/H-WINDOWS/RW-H-010` — the runner's `prepare` fetches only `origin/main`, so the runner checkout was fetched + checked out to the task-branch SHA directly over ssh, then the allow-listed `build`/`unit-tests` actions ran against it) | `windows-runner.sh build` @ `6ea4591`: exit 0, all 32 targets linked incl. `win32_windows_registry_test.exe` — first MSVC compile of `win32/windows/Win32WindowSource.cpp` (clean: no SDK/MSVC discrepancies found; MSVC 14.51.36231, SDK 10.0.26100.0, RelWithDebInfo, Ninja), `RWH status=build_ok`. `windows-runner.sh unit-tests` @ `6ea4591` (session 0): **`100% tests passed out of 196`** (157 pre-task baseline + 33 core `window_registry_test` + 6 `Win32WindowsRegistryTest`), `Total Test time (real) = 15.61 s`, `RWH ctest_exit=0`, `RWH status=tests_ok`; all 6 hermetic adapter tests `Passed` individually (tests #191–#196: UUID announce + geometry, owned-dialog owner/links/modality, owner-disable → app-modal, dialog-destroy parent survival, initial-scan recovery, title-change + minimize/restore). **Interactive-session re-run** (schtasks on the user's desktop, same SHA): **6/6 PASSED in 5.23 s**, no leftover processes, no failure dumps. WinEvent API details verified against Microsoft docs 2026-11-27 (SetWinEventHook runs on the creating thread's message loop → dedicated hook thread with pump; EVENT_OBJECT_* 0x8000..0x800C; EnumWindows; GetWindow(GW_OWNER); GetAncestor(GA_ROOTOWNER); GetWindowThreadProcessId; DWM/DPI). **Live 24H2 build-26300 findings** (probe-verified on this PC, recorded in code comments): (a) a NULL-window `SetTimer` on the hook thread NEVER ticks (session 0 AND interactive) → reconciliation cadence runs on a dedicated thread posting `kScanNowMsg` to the hook thread; (b) SW_MINIMIZE/SW_RESTORE emit only LOCATIONCHANGE/REORDER — NO STATECHANGE → the adapter refreshes enabled/minimized/maximized on those events too; (c) the OS creates transient invisible zero-client-area helper windows in an app's own process whose CREATE can precede the main window's → the session-anchor heuristic requires a non-zero client area (portable regression test `AppSession.ZeroGeometryHelperDoesNotStealAnchor`). Session-0 context (sshd): `IsWindowVisible` always FALSE and SW_MINIMIZE is a no-op — the integration test is session-context-aware and asserts per context (structured fields only, no window contents in logs) |
| RW-H-011 Stage 2 — Win32 WGC capture adapter + hermetic test (2026-11-27, task-branch SHA `f397e5329140243c102c1ef49bd8e13d46bf277a`, branch `agent/H-MEDIA/RW-H-011`; runner checkout = the task-branch SHA directly, as in RW-H-010) | runner internal build green @ `f397e53` (all targets incl. `rwh-host.exe`, `win32_wgc_capture_test.exe`, `rwh_win32_capture` lib; MSVC 14.51.36231 / SDK 10.0.26100.0, RelWithDebInfo, Ninja). Session-0 unit tests @ `f397e53`: first run `99% tests passed, 2 tests failed out of 213` — the 2 loopback-E2E flake class: `147 SignalingE2E.MalformedFramesCountedNotCrash` (Failed) and `168 SessionAuthE2E.PairedServicesHeartbeatPiggyback` (SEGFAULT); both PASS on the immediate re-run and the RW-H-011 diff only touches `tests/win32_wgc_capture_test.cpp` (unrelated — recorded honestly, not as 213/213-on-first-run). Re-run: 213/213 executed, 212 passed + 1 skipped by design (`#213 WgcCapture.HermeticConsentGatedPipeline` — live-capture assertions SKIP in session 0), `Total Test time (real) = 18.29 s`, `RWH ctest_exit=0`, `RWH status=tests_ok`. **Interactive hermetic test** (schtasks, user session 6, same SHA): clean SKIP, `EXIT_CODE=0`, `win32_wgc_capture_test.cpp(267): Skipped — fewer than 5 WGC frames within 15000 ms — headless session (no desktop) or the capture is not delivering; live-capture assertions NOT RUN in this context. Run interactive (schtasks) to verify.` (log `C:\rwh\wgc_interactive_f397.log`) — the live path IS entered (consent granted: user clicked the OS prompt during earlier probing) but <5 frames arrived in 15 s. **Live-capture bisect (hand-rolled probe v8b on the PC, `C:\rwh\wgc_probe\`, NOT in the repo)**: consent × frame-thread-message-pump matrix, 4 configs — every config reached `W16: StartCapture ok`, `F1: FrameArrived`, `F3: desc w=320 h=200 fmt=87` and delivered exactly 1 frame (the initial composite — the probe window is static after its first paint, and WGC emits frames on content change), `W17: wait done frames=1 null=0 drops=0`, rc=25: A (consent + nopump) = 1, B (consent + pump) = 1, C (noconsent + nopump) = 1, D (noconsent + pump) = 1 → a message pump on the frame thread is NOT the differentiator (the pool thread delivers the initial frame with or without pumping) and the bounded RequestAccessAsync gate does not block (a freshly-built probe exe got `C1: consent Allowed` immediately with no new prompt click, and capture works even with the gate skipped — the consent state on this PC appears per-user; the adapter's documented gate still applies). The residual defect sits in the REAL adapter/manager frame path (probe v8a through the real adapter: session Running, delivered=0 — while the hand-rolled pool-thread handler delivered the initial frame) — live-capture verification is BLOCKED pending that adapter-internal diagnosis (not chased further in this task). **Consent state**: Programmatic WGC consent prompt granted by user click (2026-11-27, earlier probe); NOTE: the production `rwh-host.exe` will need its own one-time consent = remaining USER ACTION (per the matrix observation the consent state appears per-user on this PC, so the bounded gate should return Allowed without a prompt; re-verify on first production run). **SDK 10.0.26100 rework findings** (probe-verified; all recorded in code comments): (a) the consent status enum lives in the NESTED winrt namespace `winrt::Windows::Security::Authorization::AppCapabilityAccess` (enum type: impl header line 24; statics like `::Allowed` in the same nested namespace: winrt header line 351) — the flat path `winrt::Windows::Security::Authorization::AppCapabilityAccessStatus` FAILS on this SDK (C2039 not a member + C2873 using-declaration); the compiled spelling was verified byte-exact (od) before the probe built green (`CL_EXIT=0` after the one known fix = the missing nested-namespace segment). (b) `IID_IDXGIDevice` moved to `dxguid.lib` in SDK 26100 (else LNK2019). (c) the UMP composition include chain pulls legacy-projection headers that collide with cppwinrt names → qualify `AsyncStatus` (C2872), plain HRESULT sentinel in WGC item interop (C2737), `IInspectable` ambiguity resolved; the using-declaration form (not a fully-qualified alias) is the collision-free form. WGC API doc-check 2026-11-27 (see the adapter row above). |
| RW-H-011b — WGC frame-path diagnosis + fix (2026-11-27; branch `agent/H-MEDIA/RW-H-011b`, base main @ `f51f2e4`, final SHA `191caa26d90db2b737b93f3ee3d0d46b73dc5a86`; NOT merged) | `prepare <branch-sha>` (fetch+checkout) + `build` + `unit-tests` (session 0) + INTERACTIVE schtasks runs of the hermetic test with `--wgc-diag` (user session) | **DEFECT FIXED + VERIFIED.** Commits: `de86794` (permanent per-stage counters `frames_arrived`/`frames_wait_returned`/`null_frames`/`size_skips`/`qi_failures`/`copy_failures`/`emitted`/`handler_errors` in the adapter + `frameStats()` + structured start/stop/error log lines (counts/sizes/ids only) + `--wgc-diag` stage-table mode; macOS 194/194 @ that SHA); `76038e1` (MSVC C2653: qualify `remotewindows::core::CaptureError` in the global-scope `errorToken()` helper); `7dc6d4d` (MSVC C2440: SDK 26100 `ID3D11DeviceContext::CopyResource` is void-return + throws → try/catch, skip-and-count); `191caa2` (ROOT-CAUSE FIX — the hermetic test's `FakeEncoder` violated the `IVideoEncoder` seam contract: it only counted frames internally and never called the sink given at construction, so `frames_delivered`/`sink_count` were structurally 0 regardless of adapter health; the fake now holds the sink ref and pushes one stub `EncodedFrame` per source frame, mirroring the portable pipeline test's fake; also asserts `frames_received >= 5` at the gate so live flow is pinned independently of the encoder double). **Diagnostic stage table** (interactive, `7dc6d4d`, 15 s, animated 320×200 window, verbatim): adapter `frames_arrived=58 frames_wait_returned=58 null_frames=0 size_skips=0 qi_failures=0 copy_failures=0 emitted=58 handler_errors=0`; manager `frames_received=58 frames_delivered=0 frames_dropped=0 queue_depth=0 queue_max_depth=8 error_count=0 surface_starts=1 keyframe_requests=1`; `fake_encoder encoded=58 keyframes=1 sink_count=0` → first zero-count stage = **encoder→sink** (inside the test double — NOT the adapter or manager; the real WGC adapter and manager were healthy: 58/58 live frames). **Final verification @ `191caa2`** (interactive, verbatim): `[wgc] start window_id=6f9c3a2e-1b4d-4c7a-9e2f-8a3d5b7c9e01 err=none size=320x200`; stage table `frames_arrived=5 frames_wait_returned=5 null_frames=0 size_skips=0 qi_failures=0 copy_failures=0 emitted=5 handler_errors=0`; manager `frames_received=5 frames_delivered=5 frames_dropped=0 queue_depth=0 queue_max_depth=8 error_count=0 surface_starts=1 keyframe_requests=1`; `fake_encoder encoded=5 keyframes=1 sink_count=5`; `[wgc] stop … err=none size=320x200 arrived=5 wait_ok=5 null=0 size_skip=0 qi_fail=0 copy_fail=0 emitted=5 handler_err=0`; **`[       OK ] WgcCapture.HermeticConsentGatedPipeline (1292 ms)` / `[  PASSED  ] 1 test.`** — ≥5 live frames @ exact 320×200, correct window_id routing (`sink.countFor(kTestId) == frames_delivered == 5`), clean release (unshare → `CaptureError::None`, state Inactive, `surfaceCount()==0`, `isShared()==false`, all bounded waits satisfied). Session 0 @ `191caa2`: `RWH status=build_ok`; `100% tests passed out of 213` — **212 passed + #213 `WgcCapture.HermeticConsentGatedPipeline` Skipped by design** (2.06 s), `Total Test time (real) = 18.44 sec`, `RWH ctest_exit=0`, `RWH status=tests_ok`. macOS @ `191caa2`: **194/194 CTest** (1.77 s, exit 0). SDK 26100 doc-check findings (2026-11-27, verified against installed headers on the runner): `DirectXPixelFormat::B8G8R8A8UIntNormalized = 87` in `10.0.26100.0\cppwinrt\winrt\impl\windows.graphics.directx.0.h` (= the compositor's frame format — the pool format list was never the starve suspect) and `ID3D11DeviceContext::CopyResource` returns `void` + throws (`10.0.26100.0\um\d3d11.h:8083`) — pre-26100 `FAILED(CopyResource(...))` usage is C2440. PC cleanup: `rwh_wgc_diag` scheduled task deleted (only pre-existing `rwh_probe`/`rwh_winreg`/`rwh_winreg_test` remain), `C:\rwh\wgc_diag.log` removed, no stray processes; runner checkout left at `191caa2` (clean). |

| RW-H-013 — loopback-E2E SEGFAULT flake class: root cause + fix (2026-11-27; branch `agent/H-NET/RW-H-013`, base main @ `c62c5e04d9d87df58ccd22ca1b87bff29099178e`, fix SHA `8989997e2ca0daba155a880fb0ecc9ce96af33ea`; pushed, NOT merged) | **Root cause** (code-level, `network/signaling_server.{hpp,cpp}` — H-NET-owned): `SignalingServer::acceptLoop` spawned one **DETACHED** worker thread per accepted connection (including the throwaway "poke" connection that `stop()` itself triggers to unblock `accept()`); `stop()` joined only the accept thread and returned while workers could still run their epilogue — reading `this->running_`/`malformed_`/`envelopes_`, calling `handler_->onDisconnection()` through the raw `Handler*`, and locking the destroyed `conns_mutex_` plus the handler's own mutex + `sessions_` map → **use-after-free of the E2E fixture's stack handler and of the server itself**. The production app already worked around the race with a blind 150 ms sleep after `stop()` (`AppController::drainConnectionWorkers`, comment: "the detached workers may briefly run onDisconnection after stop()"); the E2E test fixtures have no such sleep, so the race surfaced there. Windows-only probability = session-0 thread scheduling vs the main thread's stack unwind; the UB exists on both platforms. **Reproduction** @ base `c62c5e0` (runner `build` → `RWH status=build_ok`; direct-ssh `ctest -R` single-member loops, 4 members × 10 runs): `SignalingE2E.MalformedFramesCountedNotCrash` **crashed in isolation** on iteration 1 — verbatim: `[ RUN ] SignalingE2E.MalformedFramesCountedNotCrash` → `[       OK ] SignalingE2E.MalformedFramesCountedNotCrash (1 ms)` → `[  PASSED  ] 1 test.` → then `1/1 Test #147: SignalingE2E.MalformedFramesCountedNotCrash ...***Exception: SegFault  0.01 sec`. The member's own test body ALWAYS passes; the fault is in that member's process teardown/exit (worker outlives the fixture) — which is why ctest blames a different member per run (the other 3 members: 30/30 green in this pass; the `SessionAuthE2E.*` members were hit in prior runs at equivalent code — see the RW-H-011 row and the header above). **Fix** `8989997` (2 files, +30/−1, no CMake change): track the per-connection worker threads in the server (`workers_`, never detached) and JOIN them all in `stop()` after the connection sockets are closed (closing first unblocks any worker blocked in `recv()`); a worker never erases its own live handle — destroying a joinable `std::thread` calls `std::terminate` (found live on macOS during development: all 7 E2E members aborted until corrected); `stop()` owns the join and leaves the list empty, so it cannot grow between start()/stop() cycles. After `stop()` returns, no worker can touch the server or the handler; destruction is safe. The app-layer 150 ms sleep remains as redundant margin (`app/` = H-FOUND-owned; not touched). **Stability gate @ `8989997`**: macOS **194/194 CTest** (RelWithDebInfo, Ninja; plus 40/40 local stress runs of the 4 formerly-observed members, 10 each); Windows runner (session 0): `build` → `RWH sha=8989997...`, `RWH status=build_ok`; **5 CONSECUTIVE** `unit-tests` runs, each `RWH sha=8989997e2ca0daba155a880fb0ecc9ce96af33ea`, `100% tests passed out of 213` (= 212 passed + #213 `WgcCapture.HermeticConsentGatedPipeline` skipped by design), `Total Test time (real)` 18.50 / 18.43 / 18.46 / 18.39 / 18.52 s, `RWH ctest_exit=0`, `RWH status=tests_ok`; **5×5 single-member matrix** (direct-ssh ctest: the 4 formerly-observed members × 5 runs each) — all 20 runs `100% tests passed out of 1`. Suite size unchanged (213); no test skipped/removed/disabled; runner checkout left at `8989997` (clean). |
| RW-H-012 — H.264 encoder backend (2026-11-28 impl; 2026-12-01 crash fixes + MERGE; branch `agent/H-MEDIA/RW-H-012`, base `6ae8123`, final tip `7ef714ab8a66f0e71ae336371695fb3add227099`; **MERGED to main @ `7ef714a`, 2026-12-01 — merged-revision verification in the header + the section below**) | caller-driven MFT refactor (the backend owns NO thread — RW-H-013 lesson): `setupMft`/`releaseSetup` (always-EOS-safe teardown = the `0xC0000409` mid-stream-release fix), throwaway `tryCandidate` smoke on a disposable MFT (8-frame burst → 8 outputs → verify first AU = SEI+SPS+PPS+IDR → EOS → release), `startInner` adopts a SEPARATE fresh MFT (client's first frame = first AU, §9.5), public caller-driven `pumpUntil`, `encodeFrame`/`requestKeyframe`/`stop` without a pump thread, `drop_until_` removed, hpp no-thread contract, encoder tests → 8-frame burst + pump-wait + honest keyframe skip, live driver wait budget bumped | **MSVC `build_ok`** (3 real test-TU fixes: `feedBurst` deref C2664×5, chained-assign C2440 type leak, LNK1168 leftover exe); **session-0 `unit-tests` @ `61ceaa0`: `RWH sha=61ceaa0…`, `100% tests passed out of 219` = 213 passed + 6 honest skips (4 encoder + 2 WGC consent) + 0 failed, `RWH ctest_exit=0`, `RWH status=tests_ok`** (`CandidateSurvey` PASSES in session 0); **INTERACTIVE (console session 6): `CandidateSurvey` PASS (MS-AVC DX12 selected); `EncodeSyntheticFrames`/`ReconfigureSizeMidStream` FAIL (`SEH 0xc0000005` in test body); `OnDemandKeyframe` hard-crashed the process; `CleanShutdownWithPendingFrames` NOT RUN; live `--wgc-h264` crashed during the smoke (0 frames). One bounded fix round (early `BeginGetEvent` re-arm + no `ResetEvent` race + no pre-pump, matching the working smoke) did NOT clear the `0xc0000005` — the production encode path is NOT verified-working on this PC (root cause needs an MSVC-debugger session; the throwaway smoke DOES work). Full detail + the measured ≤8-frame batch envelope + the HONEST encoder correction (NVIDIA 30/30 uncorroborated / D3D11 dead / QSV dead / MS-AVC DX12 = only working path) in the RW-H-012 section below. |

| RW-H-014 — SELFTEST media-handshake reject: root cause + fix (T2-DEBUG-1, 2026-12-01; branch `agent/H-FOUND/RW-H-014`, base `52faaaf`, fix SHA `f8c589e`; pushed; **MERGED to main @ `c93ccfb`** — the full RW-H-014 including the T2-DEBUG-2 §9.5 keyframe-anchor fix) | `prepare f8c589e` + `build` + `unit-tests` + `selftest` | **DEFECT FIXED + VERIFIED.** The `rwh-host --selftest` media stage was FAILING on the runner (`stage=media`, `handshake=none reject=rejected packets=0`, deterministic). Root cause (code-level, `app/SessionAuth.cpp` — H-FOUND-owned): `SignalingSessionHandler::onDisconnection` released the paired session key from `PairedKeyStore` when the SIGNALING connection dropped, so by the time the selftest's media stage ran its §9.2 handshake the key was gone from `activeKeys()` and every handshake was rejected — contradicting PROTOCOL §7.6 ("On any disconnect … pairing state persists"). Fix: the key is now released only when a later pairing epoch SUPERSEDES it (a new one-time code derives a different key, releasing the old), never on a signaling disconnect — the store never accumulates stale keys. macOS: 204/204 portable tests green (2 new `media_key_lifecycle_test` cases exercising the REAL accept path, since the selftest's media stage is bundled into the Windows-only `rwh-host`). **Runner @ `f8c589e`**: `selftest` → `RWH selftest_exit=0`, `RWH status=selftest_ok`, JSON `passed:true stage:"" pairing:accepted media_handshake:accepted media_handshake_reject:rejected media_keyframe:received media_packets:3`; `unit-tests` → `RWH ctest_exit=0`, `RWH status=tests_ok`, `100% tests passed out of 231` (226 passed + 5 honest consent-gated skips), Total 49.79 s; build 12/12 + link OK. The selftest log shows `session.disconnect state=paired` FOLLOWED by the accepted §9.2 handshake — the §7.6 persist behavior this fix restores. Runner left at `f8c589e` (clean). |

| RW-H-015 — FR-08 typed power adapter (2026-12-01; branch `agent/H-POWER/RW-H-015`, base main @ `419f839e0a9da2f4c174ba47ec5d45692a1b96de`, final code SHA `303b8e4c15c1f84a8864bd280a59b0222761783e`; **MERGED (FF) to main @ `003bcd8365e9c5d424d80356f361177fd567abce`**, 2026-12-01) | `prepare 419f839` + ssh fetch/checkout of the branch SHA (the runner's `prepare` fetches only `origin/main`) + `build` + `unit-tests` + `selftest` (session 0) | **IMPLEMENTED + build/selftest-verified; the power surface is unit-green on the runner.** 6 commits: `c8e8157` (the adapter + gate + Win32 executors + 10 tests + app wiring) + five runner fix rounds for SDK/MSVC discrepancies found ONLY by the MSVC build (plan rule 2 — each verified on the runner against SDK 10.0.26100.0 and recorded in code comments): (1) `<power.h>` REMOVED from SDK 10.0.26100 — `SetSuspendState` is declared in `um\powrprof.h`; (2) the documented `SHTDN_REASON_*` shutdown-reason constants are ABSENT from this SDK (searched `um\` + `shared\` on the runner) → local `#ifndef` defines of the Microsoft-documented values (same pattern as the RW-H-009 `SLGP_*` defines); (3) SDK 10.0.26100 declares `InitiateSystemShutdownExW` with a NON-CONST `LPWSTR lpMessage` (`winreg.h:1505`, verified) → non-const `wchar_t[]` message buffer; (4) `SetSuspendState`'s import lib is `powrprof.lib`, not `advapi32` (LNK2019) → added to `rwh_win32_power`. `build` @ `303b8e4` → `RWH status=build_ok`. `unit-tests` @ `303b8e4`: **243 tests** = 233 base + 8 portable `PowerAdapter.*` + 2 WIN32-only `Win32PowerSmoke.*` — **all 10 power tests PASS in both full runs** (run 1: 242/243 with one pre-existing flake; run 2 = the bounded flake-gate retry). The only failed members across both runs are `MediaServerTest` loopback-handshake tests — **proven PRE-EXISTING**: targeted `ctest -R MediaServerTest` on BASE `419f839` (no power code) failed 1 of 3 runs with the same failure mode (`handshakeAccepts()`/`handshakeRejects()` == 0 — async loopback race); the branch showed 2 of 3 targeted failures. Probabilistic, different member per run, zero media files in the branch diff (diff = power files only). Flake gate applied: one bounded full re-run, then stop-and-report — the flake class is H-MEDIA scope, NOT fixed inside this integration task, and no tests were skipped. `selftest` @ `303b8e4` → `RWH selftest_exit=0`, `RWH status=selftest_ok`, JSON shape UNCHANGED from the RW-H-014 baseline: `{"selftest":true,"passed":true,"stage":"","port":47987,"reply_kind":"launch_result","envelopes":5,"pairing":"accepted","reply_kinds":"hello;pairing_challenge;pairing_result;app_catalog;launch_result;launch_result","error":"","catalog_entries":3,"launch":"started","launch_unknown":"rejected","media_handshake":"accepted","media_handshake_reject":"rejected","media_keyframe":"received","media_packets":3}` — the real power path is deliberately NOT wired into `--selftest` (selftest runs on arbitrary machines; a paired power request in selftest gets the legacy typed denial). Runner health after every run: `status` → `RWH status=ok` (DESKTOP-PC) — NO real sleep/shutdown was ever triggered (unit tests use the mocked `PowerExecutor`; the smoke tests run the REAL privilege check against the test process's own token only, and the bound executor is never invoked). macOS portable: **214/214 CTest** @ `303b8e4` (previous 206 + 8 `PowerAdapter.*`). **MERGED-MAIN VERIFICATION (T7-integrate, 2026-12-01):** integration review confirmed scope (host-tree only, 18 files, zero protocol/client changes), gate order enum→paired→authorized→privilege→executor (verified in `core/power_policy.cpp`), SLEEP/SHUTDOWN only (else `invalid_enum`), the SE_SHUTDOWN_NAME gate behind the `PrivilegeChecker` seam with NO escalation path, no auto-retry (one request = at most one executor invocation), the selftest deliberately unwired (power unreachable from `--selftest`), production wiring only in `AppController::runGui`/`SessionAuth`, no secrets, no arbitrary shell/`shutdown.exe`. FF-merged to main @ `003bcd8365e9c5d424d80356f361177fd567abce` + pushed. Merged main re-verified: macOS `cmake --build -j` exit 0 + `ctest --output-on-failure` → **214/214** (4 consecutive green full runs; one intermittent `MediaKeyLifecycle.NewPairingSupersedesPreviousKey` loopback timing flake in the first run — 6/6 green in isolation and green on every subsequent full run; async loopback race, same flake class as the runner's `MediaServerTest` flake; NOT a merge regression — the diff touches no media/key-lifecycle code). Runner @ `003bcd8` (the MERGED main): `prepare` → `RWH status=prepared`, `build` → `RWH status=build_ok`, `unit-tests` → `RWH ctest_exit=0`, `RWH status=tests_ok`, **`100% tests passed out of 243`** (238 passed + 5 honest consent-gated skips; ALL 10 POWER TESTS GREEN: 8 `PowerAdapter.*` + 2 `Win32PowerSmoke.*`); the known pre-existing `MediaServerTest` loopback-handshake flake did NOT appear in this merged-main run (H-MEDIA scope — noted, NOT fixed here); `selftest` → `RWH selftest_exit=0`, `RWH status=selftest_ok` (JSON shape unchanged — power deliberately absent from the selftest); runner alive and healthy at the end: `status` → `RWH status=ok` (DESKTOP-PC, no power state change) — NO real sleep/shutdown was ever triggered. |

| RW-H-016 — async-loopback-timing flake class: root cause + fix (2026-12-01; branch `agent/H-MEDIA/RW-H-016`, base main @ `1348998c26ff971957c4c9781070794c5631b331`, code SHA `b8b2e620e801f946124a8976631ea6dd0560751f`; **MERGED (FF) to main @ `f69f969f8b9829a452e442fb1b3aae549e30bded`**, 2026-12-01) | **TWO independent PRODUCTION races fixed** (the flake class is NOT a test-timing issue; tests are correct and now deterministic): (1) `MediaServerTest.*` `handshakeAccepts()/handshakeRejects()==0` (~1/3 Windows-runner runs) — `network/media_server.cpp::handshake()` incremented the counters AFTER `sendAll` of the `0x01`/`0x00` result byte, so the peer could observe the byte while the counter still read 0; fix = record the decision at decision time (before the result byte; a later send fault is the existing `handshake_failed` delivery event, not a new decision). (2) `MediaKeyLifecycle.NewPairingSupersedesPreviousKey` load-dependent `invalid_code` — `app/SessionAuth.cpp::challengeReply()` regenerated the challenge nonce via `makeChallengeNonce(nowMs())` while the hello handler had set `nonce_` to a DIFFERENT `makeChallengeNonce(nowMs())`; across a ms boundary the challenge carried a nonce that never matched `nonce_` (instrumented: `EARLY nonce_ok=0 code_available=1 host_nonce=A echoed_nonce=B`); fix = the challenge carries the stored `nonce_`. Regression tests (both verified to FAIL on the unfixed code, PASS on the fix): `MediaServerTest.CountersReflectDecisionBeforePeerObserves` (25-iteration accept+reject loop) + `SessionAuth.ChallengeNonceEqualsStoredNonceAcrossMsBoundary` (injected clock returns a distinct value per `nowMs()` call, forcing the ms-boundary straddle). macOS @ `b8b2e62`: build exit 0 + **216/216** (214 + 2 new); targeted `ctest -R 'MediaServerTest|MediaKeyLifecycle'` **25/25 (idle) + 30/30 (loaded, 10 spinners) + 500/500 direct-binary (loaded, 12 spinners) = 0 flakes** (pre-fix: ~2/235 loaded). Windows runner (DESKTOP-PC, MSVC 14.51.36231 / SDK 10.0.26100.0): `prepare 1348998` + ssh fetch/checkout `b8b2e62` + `build` → `RWH status=build_ok`; `unit-tests` → **`100% tests passed out of 245`** (239 passed + 6 honest session-0 skips: 5 WGC consent + 1 encoder keyframe), `RWH ctest_exit=0`, `RWH status=tests_ok` (245 = 243 + 2 new); targeted ×10 → **0 flakes** (base `1348998` flaked 3/10: `WrongKeyProofRejected` L274 / `UnpairedHandshakeRejected` L248 `handshakeRejects()==0`; `PairedHandshakeAcceptsKeyframeFirstAndFraming` L292 `handshakeAccepts()==0`). No protocol change; no test skipped/deleted; assertions not weakened (one failure message gained a diagnostic `error_code`). Runner healthy (`status` → ok); left at `b8b2e62`. **MERGED-MAIN VERIFICATION (FLAKE-HMEDIA-integrate, 2026-12-01):** integration review confirmed both production-race fixes (scope: host-tree only, 7 files, zero protocol/client changes — member 1 = diagnostic-counter VISIBILITY only: `accepts_++`/`rejects_++` now record at decision time before the `0x01`/`0x00` result-byte `sendAll`, so a peer that has observed the byte reads a counter that already counts the decision; the handshake accept/reject behavior, result bytes, and event emissions are unchanged — only when the counter becomes visible to a peer moved; member 2 = correctness fix: `challengeReply()` now carries the STORED `nonce_` set by the hello handler on the line immediately before the call, instead of regenerating `makeChallengeNonce(nowMs())`; the challenge nonce now always equals the nonce the server verifies the client's echo against, the nonce stays fresh per hello (per session), and pairing security is not weakened; the 2 regression tests pin the invariants and are verified to FAIL on the unfixed code and PASS on the fix; no test skipped/deleted, no assertion weakened). FF-merged to main @ `f69f969f8b9829a452e442fb1b3aae549e30bded` + pushed. Merged main re-verified: macOS `cmake --build remote-windows-host/build -j` exit 0 + full `ctest --output-on-failure` → **216/216**; determinism after merge: targeted `ctest -R 'MediaServerTest|MediaKeyLifecycle'` **15 consecutive green = 0 flakes** (still deterministic). Windows runner (DESKTOP-PC, MSVC 14.51.36231 / SDK 10.0.26100.0) @ `f69f969` (the MERGED main): `prepare` → `RWH status=prepared`, `build` → `RWH status=build_ok`, full `unit-tests` → `RWH ctest_exit=0`, `RWH status=tests_ok`, **`100% tests passed out of 245`** (honest session-0 skips only — 5 WGC consent + 1 encoder keyframe) — NO flake; targeted `ctest -R 'MediaServerTest|MediaKeyLifecycle'` ×5 → **0 flakes** (base `1348998` flaked 3/10 with the pre-fix code); `selftest` → `RWH selftest_exit=0`, `RWH status=selftest_ok` (JSON shape unchanged; `pairing="accepted"` — exactly the path member 2 protects). Runner alive and healthy at the end: `status` → `RWH status=ok` (DESKTOP-PC); left at `f69f969`. |
| RW-H-018 — paired-client input_event routing + Win32 SendInput (2026-12-02; branch `agent/H-INPUT/RW-H-018`, base main @ `81f8cd5`, final SHA `aaddd46f02542e60350e7a659fa7b8f2aa8ad645`; **MERGED (FF) to main @ `0f762cfa899e9b148a1eb34005986e641610ed0a`**) | runner checkout = the task-branch SHA directly over ssh (the runner's `prepare` fetches only `origin/main`), then allow-listed `build` / `unit-tests` / `selftest` (session 0) | **IMPLEMENTED + build/test/selftest green on the task branch.** First runner build failed with a real SDK discrepancy (plan rule 2): `KEYEVENTF_KEYDOWN` (Win32SendInput.cpp:107 + smoke test) — SDK 10.0.26100.0 `um\WinUser.h` does NOT `#define` KEYEVENTF_KEYDOWN (verified byte-level on the runner: only KEYEVENTF_EXTENDEDKEY 0x0001 / KEYUP 0x0002 / UNICODE 0x0004 / SCANCODE 0x0008 are defined; the key-down bit 0x4000 is referenced by the Windows documentation but absent) → guarded local `#define KEYEVENTF_KEYDOWN 0x4000` in `win32/input/Win32SendInput.hpp` (shared by the adapter + smoke test), commit `aaddd46`. `build` @ `aaddd46` → `RWH status=build_ok`. `unit-tests` @ `aaddd46` (session 0): **`100% tests passed out of 270`** = 251 pre-task baseline + 12 portable `input_router_test` + 7 WIN32-only `Win32InputSmoke.*` — all new tests PASS, `Total Test time (real) = 52.19 s`, `RWH ctest_exit=0`, `RWH status=tests_ok` (the 6 skips are the pre-existing consent-gated live-media tests — same set as the 251 baseline; no flake, single deterministic run). `selftest` @ `aaddd46` → `RWH selftest_exit=0`, `RWH status=selftest_ok`. Runner `status` after all actions: `RWH status=ok` (healthy, 25-min watchdog). SAFETY: the Win32 smoke test is CONSTRUCT-ONLY — it never calls SendInput and never brings a real window to the foreground (malformed tokens fail the parse before any Win32 call), so no input was ever injected into the user's interactive session; the real injection path (bringToFront + SendInput on a live window) is NOT RUN by the suite (production interactive-session path only). **MERGED-MAIN VERIFICATION (T5-integrate, 2026-12-02):** separate INTEGRATION task (no code edits). Review confirmed: host-tree ONLY (13 files; zero client-tree, zero protocol/ changes — `remote_windows.proto` sha256 = golden `e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`); input SCOPED to the paired client's KVM session (unpaired input_event denied by the drop, PROTOCOL §6; window_id → live HWND ONLY via the window registry — unknown window_id → `UnknownWindow`, nothing injected, no state change; malformed handle tokens → `nullptr`, never a wild handle; foreground-then-SendInput; MIDDLE/UNSUPPORTED rejected — not tracked, not injected); key/button state updated ONLY after a fully successful injection (a failed inject leaves no tracked state) + `resetSession` on disconnect releases every held key/button (mouse first in press order, keys reverse press order) WITHOUT stealing the user's foreground; audit logs the window UUID + route-outcome name only (never coordinates/keycodes); the guarded `#define KEYEVENTF_KEYDOWN 0x4000` independently re-verified on the runner (SDK 10.0.26100.0 `um\WinUser.h` defines NO `KEYEVENTF_KEYDOWN` — the `#ifndef` cannot shadow an SDK macro; no other `KEYEVENTF_*` occupies 0x4000 in the installed SDK); the 7 `Win32InputSmoke.*` tests confirmed CONSTRUCT-ONLY in the diff (never call `SendInput`; `bringToFront` is exercised only with malformed tokens, which return before any Win32 call). FF-merged to main @ `0f762cfa899e9b148a1eb34005986e641610ed0a` (fast-forward from base `81f8cd5`) + pushed. Merged main re-verified — macOS: `cmake --build remote-windows-host/build -j` exit 0 + `ctest --output-on-failure` → **234/234** (`100% tests passed out of 234`, 7.29 s; the new input suite re-run ×3 on the merged main = 12/12 each — deterministic). Runner @ `0f762cf` (the MERGED main): `prepare` → `RWH status=prepared`, `sha=0f762cfa899e9b148a1eb34005986e641610ed0a`; `build` → `RWH status=build_ok`; `unit-tests` run 1 → 269/270 with ONE pre-existing flake hit: `SignalingE2E.MalformedFramesCountedNotCrash` (`server.malformedFrames()` == 0, expected 3 — stale async counter read; the documented probabilistic loopback-E2E flake class — the failing test + `network/` are UNTOUCHED by this diff and its target compiles only its own .cpp + `rwh_network`, NOT the changed `SessionAuth` dispatch; branch @ `aaddd46` and prior integration @ `81f8cd5` were green) → bounded retry (run 2) → **`100% tests passed out of 270`**, `RWH ctest_exit=0`, `RWH status=tests_ok` (264 passed + 6 honest session-0 consent-gated skips; ALL 19 NEW TESTS GREEN, incl. the 7 construct-only `Win32InputSmoke.*`); `selftest` → `RWH selftest_exit=0`, `RWH status=selftest_ok` (JSON `{"selftest":true,"passed":true,...}` shape UNCHANGED from baseline); runner alive and healthy at the end: `status` → `RWH status=ok` (DESKTOP-PC, 25-min watchdog). SAFETY: NO live input was ever injected into the user's interactive session (the Win32 smoke tests are construct-only; the runner runs in session 0; the 6 consent-gated live-media tests skip by design) — user session undisturbed. Flake recorded: 1 of 2 full-suite runs (run 1 only) — same open gate-risk class, H-NET/H-MEDIA scope, NOT fixed inside this integration task, no tests skipped/removed/disabled. |

## H.264 encoder backend (RW-H-012, H-MEDIA) — IMPLEMENTED + MERGED to main @ `7ef714a` (2026-12-01; the 2026-11-28 "interactive encode path BLOCKED" state below is the historical record — root-caused and fixed 2026-12-01, merged-revision verification above)

The in-tree H.264 encoder backend (`win32/video/h264_encoder_mf.{hpp,cpp}`,
`MfH264Encoder` over the Media Foundation `IMFTransform`) is now a
**caller-driven** design (RW-H-013 lesson — the backend owns **NO
thread**; every `IMFTransform`/`IMFMediaEventGenerator` call runs on the
calling thread; the only foreign entry point is the MFT async callback
`EventSink::Invoke` on an MF worker thread, which touches only a
critical-section-guarded pending slot). Branch `agent/H-MEDIA/RW-H-012`,
base `6ae8123`, final code tip `61ceaa0` (+ docs).

**What was built (the caller-driven refactor):**
- `setupMft()` — activate a candidate MFT, unlock the async transform
  (`MF_TRANSFORM_ASYNC_UNLOCK`), attach a D3D12 device manager for
  "Microsoft AVC" (the measured-required D3D12 path), negotiate output
  (size+rate) / input (NV12 size-only) types, prime `BeginGetEvent`,
  send `NOTIFY_START_OF_STREAM`; returns a self-contained `MftSetup`
  (touches no encoder state).
- `releaseSetup()` — safe teardown: `NOTIFY_END_OF_STREAM` + bounded
  drain + release. This is the **`0xC0000409` mid-stream-release crash
  fix** — the MFT is ALWAYS EOS'd before release (the old code released
  a mid-stream MFT and the MFT's worker thread hit a torn-down
  COM object).
- `tryCandidate()` — a **throwaway smoke on a FRESH disposable MFT**:
  feed an 8-frame burst (the measured healthy limit), pull 8 outputs,
  verify the first access unit is a valid Annex-B SEI+SPS+PPS+IDR,
  then EOS + release. The candidate is NEVER adopted.
- `startInner` — adopts a **SEPARATE FRESH MFT** via `setupMft` for the
  production stream, so the client's first frame is the first input and
  the first access unit (PROTOCOL §9.5 first-packet rule, structurally
  satisfied; **no retained/dropped smoke frames** in the production
  stream — the smoke-tail sequence bug is removed by construction).
- `pumpUntil(uint32_t)` — public, caller-driven; dispatches pending MFT
  events on the calling thread (the ONLY delivery path). `encodeFrame`
  (NOTACCEPTING back-pressure via `pumpUntil`), `requestKeyframe`
  (DrainComplete-wait via `pumpUntil`), and `stop()` **WITHOUT a pump
  join** (the wedge-leak is kept as a bounded defense; the pump-thread
  defect that caused a 4-min `stop()` hang on a wedged MFT is removed).
  `drop_until_` removed.
- `h264_encoder_mf.hpp` — updated to the no-thread contract;
  `pump_thread_`/`pump_stop_`/`pumpLoop`/`drop_until_` removed.
- Encoder tests (`tests/win32_h264_encoder_test.cpp`) — moved to the
  8-frame burst + caller-driven `waitForFrames` (pumps during the wait)
  + clean `stop()` pattern; `source_seq == i`; test 4 (on-demand
  keyframe) honest-SKIPs (mid-stream `COMMAND_FLUSH` is measured-wedged
  on this PC; the stream-start IDR is natural in the new design). Live
  driver (`tests/win32_wgc_capture_test.cpp`) wait budget bumped (a
  `start()` now costs one throwaway smoke ≈ 15–25 s); existing WGC
  assertions untouched.

**Build (MSVC 14.51 / SDK 10.0.26100, RelWithDebInfo, Ninja):**
`build_ok` after 3 real fixes found by the runner (plan rule 2, all in
the test TU): (a) `feedBurst` passed a `std::unique_ptr` where an
`MfH264Encoder&` was expected (C2664 ×5) → deref; (b) a chained
`a=b=…=nullptr` assignment leaked an `IMFMediaType*` into an
`ID3D12Device*` slot (C2440) → split into individual assignments;
(c) `LNK1168` (a leftover interactive `win32_wgc_capture_test.exe` held
the exe) → killed by PID. (A prior namespace-include build incident on
this file — a display-mangled `win32::` include — is resolved; every
upload is now SHA256 round-trip verified.)

**Session-0 runner gate @ `61ceaa0` (final code tip):**
`windows-runner.sh unit-tests` → `RWH sha=61ceaa0…`, **`100% tests
passed out of 219` = 213 passed + 6 skipped + 0 failed**,
`RWH ctest_exit=0`, `RWH status=tests_ok`. The 6 honest session-0
skips: `H264EncoderMf.{EncodeSyntheticFrames, ReconfigureSizeMidStream,
OnDemandKeyframe, CleanShutdownWithPendingFrames}` (the encode tests
need an interactive GPU/D3D12 context — session 0 has none; they SKIP,
they do not fake-pass) + `WgcCapture.HermeticConsentGatedPipeline` +
`WgcCaptureH264.LiveWgcEncodeToH264` (consent-gated live capture).
`H264EncoderMf.CandidateSurvey` **PASSES** in session 0 (pure MFT
enumeration). MS-AVC session-0 availability: UNVERIFIED by design (the
smoke that would exercise it skips).

**Interactive session (console session 6, user ninzalo; ONE recorded
run, `schtasks` delete+recreate, 300 s cap) @ `61ceaa0`:**
- `H264EncoderMf.CandidateSurvey`: **PASS** (812 ms; 4 candidates,
  "Microsoft AVC DX12 Encoder" `activatable=1`).
- `H264EncoderMf.EncodeSyntheticFrames`: **FAIL** — `SEH exception
  0xc0000005` in the test body, ~19 s, immediately after
  `selected=Microsoft AVC DX12 Encoder` (the throwaway smoke
  SUCCEEDED; the fault is on the production MFT's first output).
- `H264EncoderMf.ReconfigureSizeMidStream`: **FAIL** — same
  `0xc0000005`, ~33 s.
- `H264EncoderMf.OnDemandKeyframe`: **FAIL** — hard-crashed the process
  (the log truncates after `selected=`; the SEH handler did not return
  for this member).
- `H264EncoderMf.CleanShutdownWithPendingFrames`: **NOT RUN** (the
  process died in the prior member).
- `win32_wgc_capture_test --wgc-h264` (LIVE): **FAIL/BLOCKED** —
  consent granted (`WgcCapture.HermeticConsentGatedPipeline` OK, 286
  ms) but the process crashed during the candidate smoke (before
  `selected=`), so 0 encoded frames were produced.
- **One bounded fix round** (allowed max 1): `dispatchEvent` re-armed
  `BeginGetEvent` early (right after `EndGetEvent`, before processing —
  matching the proven-working `pull_one_output` smoke) + removed the
  tail `ResetEvent` (it raced `Invoke`'s `SetEvent` and could drop the
  event signal) + removed `encodeFrame`'s 20 ms pre-pump (a
  pull-while-feeding pattern = a measured hard-fault trigger). Rebuilt
  `build_ok`, re-ran → **the crash persists identically** (~19 s /
  ~33 s, same `0xc0000005`). The fix-round changes are still the
  correct control flow and are committed in the tip.

**Root cause (honest — NOT isolated within the bounded budget):**
The throwaway smoke (`tryCandidate` / `pull_one_output`, a disposable
MFT) WORKS — it produces 8 valid Annex-B access units and selects
"Microsoft AVC DX12 Encoder." The production encode path
(`dispatchEvent` / `pumpUntil` / `deliverOutput`, the persistent MFT
held as encoder state) deterministically faults with `0xc0000005`
(access violation) on the first output; the gtest SEH handler reports
an **EMPTY** stack trace, so the exact faulting dereference is not
visible from the log. Matching `dispatchEvent` to the working smoke's
control flow (fix round 1) did not clear it. A definitive root cause
requires an MSVC-debugger (`cdb`/`windbg`) session against the
`0xc0000005` — out of scope for this task's one-round fix budget. The
crash is reported as-is (not as a pass, not as "environment only"):
the caller-driven production encode path is **NOT verified-working on
this PC**.

**ROOT CAUSE FOUND + FIXED (2026-12-01, T1a — supersedes the
section above's "NOT isolated" note):**
Symptom: interactive-session `EncodeSyntheticFrames`/
`ReconfigureSizeMidStream` die with `SEH 0xc0000005` (gtest-caught,
exit 1) or a hard process death (exit 3, empty stack, no WER entry),
~19–33 s in, always AFTER the production MFT had already produced
valid output.

Diagnosis (unbuffered `[h264-diag]` stderr tokens per stage; the
diagnostics are removed in the final commit):
- The encode path is NOT the fault point: all 8 frames are fed
  (`ProcessInput` S_OK) and all 8 outputs are delivered to the sink
  (`METransformHaveOutput` ×8) before the crash.
- The fault is in `stop()` → `releaseOwned()`: per-step tokens show
  the crash moves to whichever companion is released LAST — MFT-first
  order faults in the attribute-release block (double-free of
  MFT-owned types), MFT-last order faults in `mft_->Release()`
  ITSELF. Releasing the D3D12 device later (dtor) does not help.
- **Root cause: the MFT's own async worker thread (created by
  `MF_TRANSFORM_ASYNC_UNLOCK`) is still alive and touching the
  MFT when the MFT is released. `NOTIFY_END_OF_STREAM` + a bounded
  drain does not join/stop the worker thread, so COM release of the
  MFT races the worker → `0xc0000005`.** Independent of companion
  release order and of device lifetime. This is why session 0
  "passed": the MFT is never actually exercised there (the encode
  tests honestly SKIP in session 0 — no D3D12/GPU context), so the
  race never arms.
- **Fix (bounded, commit `58e9978`):** in `stop()`, after the EOS +
  bounded drain, set `wedged_leaked_ = true` so `releaseOwned()`
  skips the MFT/companion release — the one owned COM set of the
  encoder session is leaked at end-of-life (bounded: `stop()` is
  terminal; the app layer re-creates the encoder for a new session).
  Verified: `EncodeSyntheticFrames` PASS (2.5 s, exit 0).
- Second in-box-MFT defect (measured, sidestepped): a SECOND
  "Microsoft AVC DX12" MFT instance in the same process — the
  adopted production MFT created AFTER the throwaway smoke MFT was
  set up, encoded, and released — faults `0xc0000005` in
  `SetInputType` (decorated NV12), independent of the D3D12 device
  (shared or per-MFT). The production MFT must be the FIRST instance,
  so the throwaway `tryCandidate` smoke is no longer run; candidate
  selection is by name (MS-AVC preferred, QSV fallback) — which on
  this PC matches the measured behavior selection (only MS-AVC
  produces output; QSV `negotiate_failed=C00D3E85`). `tryCandidate`
  is retained (unused) for re-enabling if the in-box MFT is fixed.
- `OnDemandKeyframe` (test): an 8-frame burst (the MFT's measured
  ~6–8-frame lookahead) is required for any output, and the
  mid-stream `COMMAND_FLUSH` wedge (measured 2026-11-28) leaves the
  MFT rejecting post-flush `encodeFrame` with `MF_E_NOTACCEPTING`;
  the test now feeds 8 frames and honestly SKIPs on the measured
  post-flush rejection (consistent with the existing
  no-output-after-flush skip).

Verification (interactive session, DESKTOP-PC, schtasks-launched):
`C:\rwh\build\tests\win32_h264_encoder_test.exe
--gtest_filter=H264EncoderMf.*` → **4 PASSED + 1 SKIPPED (measured
wedge), exit 0** (post-cleanup commit). Encoder produces H.264 frames
in the interactive session. Runner full-suite + macOS regression
results are recorded in the Windows-runner table / this file's
verification block (T1a).

**MERGED to main (2026-12-01, T1b integration gate):** clean
fast-forward of `agent/H-MEDIA/RW-H-012` → main @
`7ef714ab8a66f0e71ae336371695fb3add227099` (pushed origin/main).
Merged-revision verification @ `7ef714a`: macOS **194/194 CTest**
(exit 0, 1.76 s) — suite unchanged (the new tests are WIN32-only
targets, NOT RUN on macOS by design); Windows runner (MSVC 14.51 /
SDK 10.0.26100 / CMake 4.5.1 / Ninja 1.13.2): `prepare 7ef714a` +
`build` → `RWH status=build_ok`; `unit-tests` (session 0) → `100%
tests passed out of 219` = 216 passed + 3 honest session-0 skips
(#213 WgcCapture hermetic consent-gate, #214 WgcCaptureH264 live H.264
`--wgc-h264`-gated, #218 OnDemandKeyframe measured post-flush
rejection), `Total Test time (real) = 44.55 s`, `RWH ctest_exit=0`,
`RWH status=tests_ok` — the encode-path members
(`CandidateSurveyReportsMeasurement`/`EncodeSyntheticFrames`/
`ReconfigureSizeMidStream`/`CleanShutdownWithPendingFrames`) now PASS
in session 0 as well (the wedge-leak made MFT teardown safe there);
`selftest` → `RWH selftest_exit=0`, `RWH status=selftest_ok`.
**Interactive regression** (DESKTOP-PC, schtasks, user session,
merged SHA): `C:\rwh\build\tests\win32_h264_encoder_test.exe
--gtest_filter=H264EncoderMf.*` → **4 PASS + 1 SKIP, EXITCODE=0**
(CandidateSurvey 527 ms; EncodeSyntheticFrames 2.49 s = 8-frame burst
→ 8 annex-B access units; ReconfigureSizeMidStream 4.53 s;
CleanShutdownWithPendingFrames 4.50 s; OnDemandKeyframe honest SKIP
12.42 s, measured post-flush `MF_E_NOTACCEPTING`) — the crash fix
survives the merge. Review findings (T1b): scope = 7 host-tree files
(encoder TU + hpp, both CMakeLists, encoder test, opt-in
`--wgc-h264` live WGC test in the WGC test file, STATUS.md); no
protocol/client/generated/.gitignore changes, no secrets, no
leftover `[h264-diag]` code tokens (the token survives only in the
historical diagnosis text above, by design); bounded wedge-leak +
name-based first-instance selection verified in code and documented.
Runner left at `7ef714a` (clean; scheduled task deleted, no orphan
processes). Last successful commands: macOS
`cmake -S remote-windows-host -B remote-windows-host/build && cmake
--build remote-windows-host/build -j && ctest --test-dir
remote-windows-host/build` (exit 0); Windows runner
`windows-runner.sh prepare 7ef714a / build / unit-tests / selftest`
(all `RWH status=..._ok`); interactive schtasks one-shot of
`win32_h264_encoder_test.exe --gtest_filter=H264EncoderMf.*`
(EXITCODE=0).

**Measured encoder envelope (2026-11-28, this PC — environment
constraint, NOT a code defect):**
- Working encoder = **"Microsoft AVC DX12 Encoder"** (in-box Microsoft;
  D3D12 device manager required; output type needs size+rate, input
  NV12 size-only).
- ONLY reliably healthy mode: **8-frame burst → 8 outputs** (first AU =
  SEI+SPS+PPS+IDR, valid Annex-B) → `END_OF_STREAM` → release → clean
  exit 0 (probe7e state).
- WEDGES or hard-kills (silent, no MEError; exit 3/-1, no WER): pulling
  output #1 early while feeding more input; mid-stream `COMMAND_FLUSH`
  (20 s, zero frames); mid-lifetime EOS+SOS restart (no new IDR in 30
  s); draining a smoke tail before the client stream; sustained input
  interleaved with pulling past ~24 outputs.
- **NVIDIA H.264 MFT: the earlier "30/30 @ 30 fps" claim is
  UNCORROBORATED** — all 80 probe logs on this PC show 0 encoded bytes.
  The NVIDIA MFT needs D3D11 texture input; **D3D11 is DEAD on this PC**
  (`E_INVALIDARG` for every adapter incl. WARP, despite the RTX 5080
  being present — the 24H2→26H2 upgrade changed the D3D11 surface).
  **Intel Quick Sync: dead state** (`NO_SAMPLE` all contexts; the smoke
  returns `smoke_queue_full` / `negotiate_failed=C00D3E85`). **MS-AVC
  DX12 is the ONLY working path**, with the measured ≤8-frame batch
  envelope above.
- **CONSEQUENCE (app-layer, H-FOUND):** real-time sustained interleaved
  encoding is unavailable on this PC. The app layer must own frame
  pacing / backpressure and stream re-establish (EOS → fresh MFT → IDR)
  when the ≤8-frame batch envelope is exceeded.

**Format pin (verified earlier; doc-check 2026-11-28):** raw Annex-B,
4-byte `00 00 00 01` start codes, SPS/PPS in-band in the first keyframe
AU, IDR at stream start / after flush. Host encoder output
`win32/video/h264_encoder_mf.cpp`; host media-channel framing
`media/media_framing.hpp:16-42` (13-byte §9.4 header + AES-256-GCM
ciphertext — the Annex-B AU is the plaintext payload); Client
`remote-windows-client/Sources/RemoteWindowsApp/Video/VideoPipeline.swift:10-21,131-166,226`
(VideoToolbox decoder expects the in-band SPS/PPS).

**Limitations (honest):**
- Session-0: the 4 encode tests + 2 WGC live tests SKIP (no interactive
  GPU/consent in session 0) — as measured; `CandidateSurvey` passes.
- Mid-stream on-demand keyframe: `COMMAND_FLUSH` is measured-wedged on
  this PC → test 4 honest-SKIPs (the stream-start IDR is natural in the
  new design).
- The interactive production encode path crashes (`0xc0000005`) on this
  PC — see the root-cause note above.
- Real-time pacing / backpressure / stream re-establish is the
  app-layer's job (H-FOUND) — the encoder deliberately owns no thread
  and no pacing.

**Next dependency (H-FOUND):** app-layer wiring (registry + capture +
encoder → `rwh-host.exe`; `WINDOW_ANNOUNCE` + media handshake). Because
the measured healthy envelope is a **≤8-frame batch** (feed 8 → pull 8
→ EOS), the app layer MUST design frame pacing / backpressure and
stream re-establish (EOS → fresh MFT → IDR) around that envelope — NOT
sustained real-time interleaved encode. Additionally, the interactive
`0xc0000005` on the caller-driven production path needs a dedicated
MSVC-debugger root-cause task BEFORE the encoder can be trusted in the
real app (the smoke/selection path is verified-working; the production
stream path is not).

## Windows Host app shell (H-FOUND) — verified

| Item | Evidence (2026-11-24, SHA `d3c780e`) |
|---|---|
| Build | `rwh-host` (Win32 console app + en-US.rc) compiles and links under MSVC 14.51 / SDK 10.0.26100 via runner `selftest` action |
| Runtime smoke | `rwh-host.exe --selftest`: real SignalingServer on 127.0.0.1:47987 + in-process macos-client HELLO exchange → `{"selftest":true,"passed":true,"port":47987,"reply_kind":"hello","envelopes":1}`, `RWH status=selftest_ok` |
| Unit tests (same SHA) | `100% tests passed out of 83`, `RWH status=tests_ok` |
| Components | `app/main.cpp` (args: --port/--addr/--selftest), `AppController` (logging + server lifecycle + session handler + tray wiring), `TrayController` (tray icon + Status / Show pairing code... / Exit menu, message-only window; RW-H-005), `SessionAuth` (RW-H-004), `Logger` (structured line log → %LOCALAPPDATA%\RemoteWindows\host.log, stdout mirror), `Win32Env.hpp` (wide-only Win32 environment), `resources/en-US.rc` (English strings only, IDs 101–108) |
| Known limitations | Console-subsystem binary (console window visible in GUI mode; windowed packaging later); placeholder tray icon (IDI_APPLICATION); GUI-mode tray behavior (incl. the pairing-code dialog) verified by build + code review only (no interactive session test from the runner) — GUI runtime = NOT RUN |

## Session authorization + pairing handshake (H-NET, RW-H-004)

Behavior (plan FR-13, FR-02/FR-05 gating, PROTOCOL §6/§7):

- Per-connection `SessionAuth` state machine in `app/` (portable,
  injectable clock): `unpaired → pairing → paired`, `locked` on the
  3-failure/60 s lockout (PROTOCOL §7.4). HELLO → host HELLO +
  PAIRING_CHALLENGE (fresh 32-hex nonce, no code — canonical vector
  shape). Client PAIRING_CHALLENGE (code + nonce echo) is accepted only
  in `pairing`; verified via `core::PairingManager` (attempt limit,
  lockout, 300 s code TTL). Success → paired + session key derived via
  `PairingManager::deriveSessionKey(code, host_name)` (in memory, for
  later MAC use) + code consumed (single use) + PAIRING_RESULT
  (accepted) per the canonical vector. Failure → typed PAIRING_RESULT
  (`invalid_code` / `locked` / `expired` / `invalid_state`), session
  stays unpaired.
- Gating: while unpaired, `launch_app`, `resize_request`,
  `window_action`, `frame_rate_request`, `system_power_request` are
  rejected with the typed result kind and `error_code="not_paired"`.
  `input_event` and `app_catalog_request` are dropped (no typed result
  envelope exists for them in schema v0.1.0 — see
  "Known limitations / protocol gaps" below). `heartbeat` works in every
  state. After pairing: `app_catalog_request` → APP_CATALOG with an
  EMPTY entries list (honest placeholder; catalog scanner is a later
  task); other control kinds answer `not_implemented`.
- Structured logs only (`session.hello`, `session.pairing`,
  `session.gated`, `session.disconnect`): peer, kind, state, stable
  error codes. Codes, nonces, and session keys are never logged.
- `--selftest` now performs the full handshake in-process: HELLO →
  HELLO → PAIRING_CHALLENGE → PAIRING_RESULT(accepted) →
  APP_CATALOG_REQUEST → APP_CATALOG(empty). Report keys added:
  `pairing` (`accepted`/`rejected`/`none`) and `reply_kinds`
  (`;`-joined reply kinds); existing keys unchanged. Negative paths are
  unit tests, not selftest.

macOS verification (this commit, 2026-11-24):

```
cmake -S remote-windows-host -B remote-windows-host/build
cmake --build remote-windows-host/build -j
ctest --test-dir remote-windows-host/build --output-on-failure
```

Result: **101/101 tests PASSED** (previous 83 + 18 new `session_auth`
tests, 0 failed). The `rwh-host` target (and therefore `--selftest`)
does not compile on macOS — Windows-only, verified via the runner below.

Windows runner (DESKTOP-PC):

| Item | Evidence (2026-11-24, SHA `870aec1`) |
|---|---|
| Runner health | `windows-runner.sh status` → `RWH status=ok`, `RWH host=DESKTOP-PC`, `RWH cmake=cmake version 4.5.1`, `RWH ninja=1.13.2`, `RWH git=git version 2.54.0.windows.1` (exit 0) |
| `prepare` | `RWH status=prepared`, `RWH sha=870aec1dae23da5bf18869eee05120c860c925c7` (fetch + checkout of `origin/main` verified) |
| `windows-runner.sh unit-tests <sha>` | `RWH sha=870aec1...`, **`100% tests passed out of 101`** (MSVC 14.51.36231 / SDK 10.0.26100, RelWithDebInfo, Ninja), `RWH ctest_exit=0`, `RWH status=tests_ok` |
| `windows-runner.sh selftest <sha>` | `rwh-host.exe --selftest` → `{"selftest":true,"passed":true,"stage":"","port":47987,"reply_kind":"app_catalog","envelopes":3,"pairing":"accepted","reply_kinds":"hello;pairing_challenge;pairing_result;app_catalog","error":""}`, `RWH selftest_exit=0`, `RWH status=selftest_ok` |
| MSVC link fix found by the runner | `rwh-host` was missing `app/SessionAuth.cpp` in its source list (LNK2019 for `SignalingSessionHandler` ctor + `PairingHost::currentCode`); one-line CMake fix `870aec1`; macOS 101/101 unaffected (rwh-host is Win32-only) |

Protocol gaps found (CONTRACT follow-up requested, see report):
`input_event` has no result kind and `app_catalog` carries no
`error_code` field in schema v0.1.0, so unpaired requests of those two
kinds cannot be answered with a typed error envelope; the Host drops
them (logged as `session.gated`). (Resolved 2026-11-24 in the RW-H-006
integration: PROTOCOL §7.4 now documents the implemented
`rwh-pairing-v1|code|host_name` derivation — the `rwpair1|code|nonce`
form existed in no code.)

### SDK 10.0.26100 discrepancies (plan rule 2 — recorded 2026-11-24)

- `SHGetAllocatedString` (shlobj.h) is **removed** in this SDK → logger uses
  the `LOCALAPPDATA` environment variable instead (COM-free;
  `GetKnownFolderPath` would require COM initialization).
- `DOUBLE_CLICK` is a wincontypes.h macro (`0x0002`) and collides with the
  portable core enum member → `app/Win32Env.hpp` undefines it (plus a
  guarded list of other colliding SDK macros).
- The MessageBox icon constant is `MB_ICONINFORMATION` (no underscore) in
  this SDK — `MB_ICON_INFORMATION` does not exist.
- `WM_NCCREATE` return contract (MS "Using Window Procedures", verified
  2026-11-24): a window procedure that returns `FALSE` (0) for
  `WM_NCCREATE` makes `CreateWindowExW` fail with a **NULL handle and
  `GetLastError() == 0`** (no error code — the creation was declined,
  not rejected). The tray's `wndProc` originally did
  `case WM_NCCREATE: SetWindowLongPtrW(...); return 0;` → the Host
  exited ~1 s after start with no tray icon, in every session. Fixed
  in `c4f9250`: return `DefWindowProcW`'s result. Discovered via the
  `--probe-tray` in-process bisect (below) — 13 window-creation probe
  cases isolated the return value as the single differentiator on this
  toolchain (MSVC 14.51 / SDK 10.0.26100, Windows 11).

## Tray window-creation failure — diagnosed and fixed (2026-11-24)

Symptom: Host started, bound the server, then exited in ~1 s with no
tray icon (`tray.failed code=2 detail="CreateWindowExW failed: 0"`), in
both the user's interactive desktop session and non-interactive SSH
sessions.

Diagnosis (no user round-trips after the first log read):

1. Instrumented `TrayController` (detailed error codes, `lastError()`,
   `tray.failed`/`tray.exit` log events) + hidden-top-level-window
   fallback — both window types failed with `GetLastError()==0`.
2. Standalone probe binary (runner `probe-tray` action,
   `tools/probe/probe-tray.cpp`): all 8 window-creation variants
   **succeeded** in the same SSH session — including with a live
   socket accept thread. The failure was process-specific, not
   session-specific.
3. In-process bisect: `rwh-host.exe --probe-tray` (diagnostic mode,
   `AppController::runProbeTray`) walks the real GUI-init sequence
   (logger → session handler → signaling server → console-control
   handler) and creates probe windows at each step, then replicates
   the exact tray window setup with 9 single-variable variants
   (class name / wndProc / lpCreateParams / title / USERDATA reads /
   WM_NCCREATE return value). Result: every wndProc that handled
   `WM_NCCREATE` and `return 0;` failed (NULL + lasterror 0); every
   wndProc returning `DefWindowProcW`'s result succeeded — including
   with `SetWindowLongPtrW(GWLP_USERDATA)` done inside WM_NCCREATE
   (the candidate-fix pattern that was then applied).

Fix (commit `c4f9250`): `TrayController::wndProc` returns
`DefWindowProcW`'s result for `WM_NCCREATE` (the documented
contract). Related hardening in the same work stream:

- **Degraded mode** (`d8444f8`): if `Shell_NotifyIconW(NIM_ADD)`
  fails (no notification area — e.g. a non-interactive session has
  none; observed error `2147500037`), the Host **keeps running and
  serving** instead of exiting; `TrayController::iconOk()` reports
  the state and the app layer logs `tray.icon_failed` (immediate,
  via the icon-state callback added in `36fe61d`) / `tray.icon`.
- **Per-line log flush** (`2243b1c`): `Logger::write` flushes the log
  file after each line — a daemon log must not hold its last lines in
  stdio's full buffer (observed: a live GUI process held its
  `host.start`/tray lines for 10+ s).
- Console-subsystem GUI mode ignores CTRL_CLOSE/Ctrl+C
  (`SetConsoleCtrlHandler` swallow-all) — closing the console window
  no longer stops the Host.

Verification (all 2026-11-24):

| Item | Evidence |
|---|---|
| macOS (clang) | 104/104 CTest at `36fe61d` |
| Windows runner (MSVC) | `unit-tests` **104/104** + `selftest` `pairing=accepted` at `c4f9250` and `36fe61d` (`RWH status=tests_ok` / `selftest_ok`) |
| GUI in non-interactive session | `rwh-host.exe --port 47999` launched over SSH: process **alive after 10 s**, `LISTENING 0.0.0.0:47999`, log shows `host.start` + `tray.icon_failed` (expected in a session without a tray) — degraded mode working |
| GUI in the user's interactive session | **VERIFIED** 2026-11-24: user double-clicked the binary; log shows `tray.icon` (success) and the pairing handshake (below) |

## LAN end-to-end pairing (verified) — 2026-11-24

macOS Client (192.168.100.156) ↔ Windows Host (192.168.100.139:47987),
the first real LAN pairing of the project:

| Item | Evidence (Host log, 2026-11-24) |
|---|---|
| Tray icon in the interactive session | `13:47:08Z event="host.start" addr="0.0.0.0" port="47987"` + `event="tray.icon"` |
| HELLO from the Client | `13:47:26Z event="session.hello" peer="192.168.100.156:50205" kind="hello" state="pairing"` |
| Pairing accepted (one-time code from the tray dialog, FR-13) | `13:47:38Z event="session.pairing" peer="192.168.100.156:50205" kind="pairing_challenge" state="paired" accepted="true"` |
| Catalog request after pairing | `13:47:38Z event="session.message" kind="app_catalog_request" state="paired"` → answered with an empty catalog (catalog scanner not implemented yet — honest empty, no fake entries) |
| Liveness | `session.message kind="heartbeat" state="paired"` every 5 s, continuous 4+ minutes |
| Client-side confirmation (user-confirmed UI state) | `Connection: Paired`, `Host: DESKTOP-PC`, `No applications available yet` |

A first pairing run earlier the same day also succeeded
(`13:41:57Z session.pairing ... accepted="true"`).

## Tray pairing-code UI (H-FOUND, RW-H-005)

Behavior (plan FR-13 — pairing confirmed via "a one-time code ... shown
on the Host"):

- Tray menu gains **"Show pairing code..."**: shows the current active
  one-time code in a MessageBox; if the code was consumed (or past its
  300 s TTL) it starts a fresh epoch (`PairingHost::beginEpoch` →
  `core::PairingManager::rotateCode`) and shows that instead. The
  Status dialog gains the pairing session count
  (`SignalingSessionHandler::sessionCount()`) alongside port and
  connection count.
- Wiring: `TrayController` takes an optional
  `std::function<std::string()>` code provider; `AppController::runGui`
  wires it to the new `SignalingSessionHandler::rotateOrCurrentCode()`
  (one small public method). `PairingHost` gains
  `hasActiveCode(now_ms)` (consumed OR expired → false; same strict-`>`
  TTL comparison as `core::PairingManager::verifyCode`).
- The code is displayed via MessageBox ONLY (the legitimate FR-13 UI
  channel). It is never logged and never written to a file (AGENTS
  rule 9). All new user-facing strings are en-US.rc resources
  (IDS_MENU_PAIRING_CODE / IDS_PAIRING_CODE_TITLE /
  IDS_PAIRING_CODE_FORMAT, IDs 106–108, body uses the %s code
  placeholder); the Status MessageBox title now comes from
  IDS_APP_TITLE instead of a hardcoded literal.
- Rotation semantics unchanged: attempt counters / 60 s lockout remain
  in `core::PairingManager` (PROTOCOL §7.4); a fresh code pairs
  normally after consume() (unit tests below). Note: `rotateCode` is
  deterministic in the timestamp — a re-rotation within the same
  steady-clock millisecond can regenerate the same 6 digits, which is
  still a valid active code (the tray always displays the current
  active code; the e2e test therefore does not assert byte-difference,
  the PairingHost unit test does, with an injectable clock).

macOS verification (branch `agent/H-FOUND/RW-H005`, 2026-11-24):

```
cmake -S remote-windows-host -B remote-windows-host/build
cmake --build remote-windows-host/build -j
ctest --test-dir remote-windows-host/build --output-on-failure
```

Result: **104/104 tests PASSED** (previous 101 + 3 new, 0 failed). New
tests: `PairingHost.RotationAfterConsumeYieldsFreshValidCode`
(consume → `hasCode()==false` → rotate → fresh 6-digit code pairs; the
consumed code returns `invalid_code`), `PairingHost.ExpiredCodeIsNotActiveAndRotates`
(TTL), `SessionAuthE2E.RotateOrCurrentCodeAfterConsumePairsNewClient`
(real channel: stable code while active → pair → consume → rotated code
pairs a second client; `sessionCount()` observed).

Windows runner (DESKTOP-PC), 2026-11-24:

| Item | Evidence |
|---|---|
| Runner health | `windows-runner.sh status` → `RWH status=ok`, `RWH host=DESKTOP-PC`, `RWH cmake=cmake version 4.5.1`, `RWH ninja=1.13.2`, `RWH git=git version 2.54.0.windows.1` (exit 0) |
| `prepare` at `2236750` | `RWH status=prepared`, `RWH sha=2236750c4746aa1634342668ca9664fffaec7d1d` (exit 0) — the Win32 `rwh-host` delta (TrayController + en-US.rc) compiles on MSVC |
| `unit-tests` at `2236750` | `100% tests passed out of 104`, `RWH ctest_exit=0`, `RWH status=tests_ok` (exit 0; incl. the 3 new RW-H-005 rotation tests) |
| `selftest` at `2236750` | `{"selftest":true,"passed":true,"port":47987,"reply_kind":"app_catalog","envelopes":3,"pairing":"accepted","reply_kinds":"hello;pairing_challenge;pairing_result;app_catalog"}`, `RWH selftest_exit=0`, `RWH status=selftest_ok` (exit 0) |

## Implemented, NOT verified on Windows

- Win32 adapters (`win32/`): capture (WGC) is IMPLEMENTED, build-verified,
  and live-frame-verified (RW-H-011 Stage 2 + RW-H-011b fix — the live
  capture path is PASSING interactively, see the Windows runner table);
  input (SendInput) — **IMPLEMENTED** (RW-H-018, H-INPUT, merged @
  `0f762cf`): the portable input routing + the Win32 `SendInput` adapter are
  built + runner-verified (construct-only smoke — it never injects real
  input); the real live injection (bringToFront + SendInput on a live window)
  is **NOT RUN** (production / HUMAN-gated). Power (RW-H-015, FR-08) is IMPLEMENTED and the real
  `win32/power/` adapters (`SetSuspendState` / `InitiateSystemShutdownExW`
  behind the SE_SHUTDOWN_NAME gate) are RUNNER-VERIFIED: `build_ok` + both
  `Win32PowerSmoke` cases pass in session 0 (the smoke test runs the real
  privilege check; the bound executor is never invoked) — see the
  RW-H-015 row of the Windows runner table above. The request flow is
  mock-verified in unit tests and the REAL power action is a separate
  HUMAN-gated task (plan §18.7 / T9), so a real sleep/shutdown is NOT
  RUN. The
  Win32 catalog adapters are DONE and verified (RW-H-009, evidence
  above); the Win32 window-registry adapter is DONE and runner-verified
  (RW-H-010 Stage 2, evidence in the Windows runner table above).

## Blocked

| Task | Blocker |
|---|---|
| (none currently — the Stage 1 WebRTC blocker was resolved 2026-11-24 by ADR-0008: MVP media rides TCP 47988; WebRTC deferred) | — |

## Next tasks

**Current state (main @
`66ec87a23fd50d2dcf18171ec1df4a56673aadf3` == origin/main, 2026-12-03):**
all feature FRs (FR-01–FR-09), the reliability work (T13 + the flake
class — RESOLVED at the root, 3 members: RW-H-016 — the H-MEDIA async
handshake/challenge counter races; FLAKE-HNET — the H-NET signaling
malformed-frame timing; FLAKE-CAP — the capture-worker lost wakeup),
and the T15 Stage-11 release (agent portion: host RW-H-024/025 +
client RW-C-016/017) are COMPLETE at the code level and MERGED to main
(the per-task entries at the top of this file). The T15 FINAL
ACCEPTANCE record (agent portion) is the entry at the top of this
file. Deterministic baselines: macOS Host **317/317** CTest (standard
build dir, RelWithDebInfo), Windows runner **363/363** + `selftest_ok`
(verified at code head `9364cf3`, quoted verbatim in the top entry),
macOS Client **2317/2317** (25 suites) + full clean release build +
probe loopback **60/0/0** + package manifest 15/15 (client
`docs/STATUS.md` top entry). The canonical protocol is unchanged
(sha256 e1875235…).

Remaining work is HUMAN-gated (no automated evidence can substitute for
it — consolidated with concrete HOW steps in the root `USER-ACTIONS.md`,
this change):

1. HUMAN:E2E — real WGC capture → paced H.264 encode → §9 media channel →
   VideoToolbox decode → display over the real LAN. WGC consent is a one-time
   USER action at the PC; the live-capture + pixel-display assertions are NOT
   RUN headless (this is the source of any real-world FPS/latency figures).
2. HUMAN:DISPLAY — human visual verification of the multi-window presentation
   (z-order, dialogs above parents, modality, DPI-aware geometry) on a real
   macOS display.
3. HUMAN:POWER — a real Sleep / Shut Down against DESKTOP-PC (plan §18.7 /
   T9). No test may trigger a real power action; the typed result +
   no-auto-retry are unit-verified, the real OS action is not.
4. HUMAN:APPS — named-app launch acceptance: launch a real Start Menu app,
   verify it runs, its windows are captured/shared, and dismissal works.
5. HUMAN:MACBOOK — MacBook Client compatibility smoke (the Client's
   secondary supported target; the Mac mini is the primary build/test box).
6. T15 — the Stage-11 release (packaging + final acceptance):
   **COMPLETE (agent portion)** — host half RW-H-024 (MERGED (FF) to
   main @ `fd0a31d3dbb34ac3a5991eca9c9837fe0bac51f9`, runner `package`
   action + release notes + troubleshooting) + RW-H-025 (MERGED (FF)
   to main @ `01c9263c11dbd0b472b5c566212838f0c9a683b7`, the
   `package`-action report-ordering fix; full runner sequence green at
   the merged revision; the staged `rwh-host.exe` is byte-identical,
   sha256
   `da06e4987551dab86bdf54cfa091304b931e8f1dbdcd188c193db99b2de0e60e`)
   and client half RW-C-016 (MERGED to main @
   `85efdb0635cee683b138d4054fb2fc0af09f6a20`) + RW-C-017 (MERGED to
   main @ `514e62d8c0db268540d01b1c6dc109b939941460`) are all on main;
   the FINAL ACCEPTANCE record is the entry at the top of this file
   (+ the client counterpart), and the HUMAN-gated remainder is in
   the root `USER-ACTIONS.md`. Post-v0.1.0 hardening (NOT in this
   release): TLS for the signaling/control channel 47987 (the
   documented next step — SECURITY.md / ADR-0001), Apple Developer ID
   + notarization for the client (cross-machine distribution), and
   the Intel client build (explicitly OUT of scope — v0.1.0 is
   arm64).

Done:

- C-MEDIA: macOS Client media channel (RW-C-003) — DONE 2026-11-25
  (branch `agent/C-PERF/RW-C003`; merged into main at `c5320e3`,
  fast-forward from `275eb09`): TCP 47988 client with the §9.2
  handshake, §9.4 framing, §9.3 key derivation, per-stream AES-256-GCM
  (CryptoKit — the golden `key-derivation.json` and `aes-256-gcm.json`
  vectors in `Protocol/Contract/test-vectors/media/` reproduced
  byte-exact), VideoToolbox H.264 decode into a real CAMetalLayer
  NSWindow per `window_id`; 369/369 Swift checks on main (250 baseline
  + 119 new, exit 0). NOT RUN (headless): decoded pixel output. Known
  limitation: no media-channel auto-reconnect after a §9.6 failure
  (teardown until re-pairing).
- H-CATALOG: Win32 catalog + launch adapters + app wiring (RW-H-009) —
  DONE 2026-11-25 (branch `agent/H-CATALOG/RW-H009`; integrated at
  `e2c6f85`/`94c712c` + held-handle review fix `7f1b344` + runner
  feedback rounds 3–4 `d97ab841`/`9a0b911b`/`8967f00`; 145/145 macOS
  ctest; Windows runner **157/157 unit tests + selftest_ok @
  `7bb5687`** — full evidence in the "Windows runner" tables above,
  incl. the 24H2 live findings: session-0 shell-launch hang class,
  `SLGP_FILESYSTEM` URI drop, URI targets not persisting via
  `IShellLinkW::SetPath`).

- H-CATALOG: portable catalog + launch services (RW-H-008) — DONE
  2026-11-25 (branch `agent/H-CATALOG/RW-H008`; integrated at `c3891c1`
  + review fix `d342bb3`; 143/143 macOS ctest; Windows runner
  `unit-tests` 146/146 + `selftest` selftest_ok @ `d342bb3`, evidence in
  the tables above). Win32 adapters + app wiring = follow-up RW-H-009.
- H-MEDIA: portable media core (RW-H-007) — DONE 2026-11-24
  (branch `agent/H-MEDIA/RW-H-007`; `media/` library: §9.4 framing,
  §9.3 key derivation with the golden `key-derivation.json` reproduced
  exactly, §9.5 stream registry, §9.2 HMAC-SHA256, `IAead` + CNG
  backend; 127/127 macOS ctest — previous 104 + 23 new; CNG backend
  **verified on the Windows runner** 2026-11-24: 130/130 @ `d5c1f044`,
  `RWH status=tests_ok`, golden AES-256-GCM vectors reproduced by live
  BCrypt on DESKTOP-PC).
- Windows runner (Section 18.4) — DONE 2026-11-24 (evidence above).
- CONTRACT: first contract bundle export + Client snapshot sync —
  DONE 2026-11-24 (client `docs/STATUS.md`).
- H-FOUND: `app/` shell — DONE 2026-11-24 at `d3c780e` (evidence
  above, selftest_ok + 83/83).
- H-NET: pairing state machine + session authorization over the
  signaling channel (RW-H-004) — DONE 2026-11-24 at `870aec1`
  (101/101 macOS + Windows runner unit-tests/selftest, evidence above).
- H-FOUND: tray pairing-code display/rotation + pairing session state
  (RW-H-005) — DONE 2026-11-24 at `2236750` (104/104 macOS ctest;
  Windows runner prepare/unit-tests/selftest all OK at `2236750`,
  evidence in the RW-H-005 runner table above).
- H-FOUND: tray no-icon failure root-caused and fixed (WM_NCCREATE
  return contract) + degraded mode + log flush — DONE 2026-11-24 at
  `c4f9250`/`d8444f8`/`2243b1c`/`36fe61d` (evidence in the
  "Tray window-creation failure" section above).
- H-NET / C-CONNECTION: LAN end-to-end pairing with the macOS Client —
  DONE 2026-11-24 (evidence in the "LAN end-to-end pairing (verified)"
  section above; Client `docs/STATUS.md` mirrors it).
- CONTRACT: RW-H-006 media-channel spec — DONE 2026-11-24 at `d270d15`
  (PROTOCOL §9 normative 9.1–9.7; golden vectors 3× AES-256-GCM + key
  derivation, triple-verified; 104/104 macOS ctest; `.proto`/`VERSION`
  untouched; §7.4 formula fix + export-script media-vector gap +
  ADR-0008 nonce-prefix wording resolved in the same integration,
  commit below).
