# macOS Client — STATUS

## FIX-P8B-TELEMETRY-FILE-CHANNEL (P8b alternate telemetry channel — file sink, logd-locked-down fallback) — P8b-file-channel-INT INTEGRATION merge record — FF-merged @ `07fda0d4df194c17cb444256fdfc481cbc3de282` (base `cdee8363c566d15cc10f5dc01d34e746d0012960`; 2 additive single-parent commits — RED `209bf8ad82a6304a3ead056efeb4753e7b2b8f79` + GREEN `07fda0d4df194c17cb444256fdfc481cbc3de282`; branch `fix/p8b-telemetry-file-channel` pushed to origin at `07fda0d4df194c17cb444256fdfc481cbc3de282`, NOT deleted; merge-record commit = this commit, a direct child of the FF-merged head — the only commit on main after it). WHAT/WHY: the P8b client os_log telemetry (`media.channel_open` / `media.delivery_stats` / `media.channel_close`) is dropped by logd machine-wide on some Macs (proven on this Mac: 78,732 msgs/6 min, zero I/N — acceptance finding 2026-12-18, Area 4 PARTIAL), making those events unobservable there; this ADDS an alternate, ADDITIVE file sink (owner C-PERF, CLIENT-ONLY): NEW `MediaTelemetryLog` (RemoteWindowsCore/Media) persists the SAME bounded, machine-readable events to `~/Library/Application Support/RemoteWindows/telemetry.log` (the `FavoritesStore` product-directory convention; mirrors the Windows Host's `host.log` approach), bypassing logd entirely; the three os_log emissions are NOT modified (dual channel — machines where os_log works lose nothing). Independent review verdict: **CONFIRMED** (integrator = separate child; the implementer never merged their own change — house rule honored). SCOPE EXACTLY 5 CLIENT FILES (+297/-0): AppController.swift (+7 — one `mediaTelemetryLog` property + three `.log(...)` call sites), NEW MediaTelemetryLog.swift (+97), NEW MediaTelemetryLogSuite.swift (+178), main.swift (+1 runAll registration), docs/STATUS.md (+14) — ZERO files under remote-windows-host/ and remote-windows-client/Protocol/ (`git diff --name-only` over both = EMPTY); canonical proto sha256 IDENTICAL base vs tip (`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`; SHA256SUMS byte-identical, shasum-verified). No secrets / pairing codes / keys / nonces / window titles in added lines (added-line scan clean — the sink persists an ISO8601-UTC timestamp + the already-policy-safe `Snapshot.logDetail` string ONLY: counters + machine-readable IDs, never keys/nonces/frame payloads/window titles); no user-facing strings (internal telemetry — no L10n). ADDITIVE ONLY: AppController diff is +7/-0 additions-only; all three `mediaLog.info(...)` os_log lines byte-unchanged (the new `.log(...)` calls sit BESIDE them, reusing the same `detail`/`reasonText` locals). TESTS NOT WEAKENED: `git diff RED..GREEN -- Tests/` = 0 bytes — the suite file is byte-identical between RED and GREEN (the GREEN commit only flips the seam body, adds the AppController wiring, and updates STATUS.md). House rule 4: the STATUS.md implementation record landed in the SAME GREEN commit as the behavior. History additive: `cdee836` verified ancestor (`git merge-base --is-ancestor`), 2 single-parent commits, no merge commits, no rewrites; FF-only merge (`git merge --ff-only`), pushed `cdee836..07fda0d`, no force-push. Scrutinized: best-effort sink (all file ops `try?`, NSLock-guarded, never throws/crashes the caller — the video path must not depend on telemetry); bounded disk use (8 MiB cap + single-generation rotation to `telemetry.log.1`, rotate-before-append); UTC ISO8601 timestamps matching the host.log line format; parent directories auto-created on first write; unwritable-path case pins the no-crash contract; the App-target wiring is pinned with the house SOURCE-SHAPE method (the test runner imports ONLY RemoteWindowsCore — a moved/removed site FAILS the pin rather than silently skipping).

RED independently re-confirmed at `209bf8ad82a6304a3ead056efeb4753e7b2b8f79` (throwaway worktree, discarded afterward; the main working tree undisturbed): `swift build` exit 0 (the seam COMPILES — house seam-then-flip RED: the full `MediaTelemetryLog` type lands with `log(_:)` as a NO-OP, nothing persisted) AND `swift run RemoteWindowsAppTests` exit 1 — `TOTAL: 3029 checks across 26 suites, 10 failure(s)` — ALL 10 in MediaTelemetryLogSuite, each for the exact pre-fix symptom: `exactly one line written, got 0 — pre-fix the no-op seam persists nothing`; `line ends with the event token: <none>`; `line is '<ISO8601-UTC> media.channel_open': <none>`; `missing parent directories are created on first write — pre-fix nothing is written`; `overflow rotates to telemetry.log.1 — pre-fix no file/rotation exists`; `after rotation the live file holds only the new line, got 0`; `AppController declares the mediaTelemetryLog sink; pre-fix no file sink exists`; `the channel_open/delivery_stats/channel_close site writes to the file sink; pre-fix absent` ×3. The best-effort case PASSES at the seam by design (a no-op cannot crash — the case pins the contract), so RED adds 11 checks (10 fail + 1 pass) over the 3018/0 baseline at `cdee836`.

GREEN independently verified at the EXACT branch head `07fda0d4df194c17cb444256fdfc481cbc3de282` (the checked-out tree, clean): `swift build` exit 0 ("Build complete!") + `swift run RemoteWindowsAppTests` exit 0 — `TOTAL: 3029 checks across 26 suites, 0 failure(s)` — all 5 MediaTelemetryLogSuite cases PASS (`logAppendsTimestampedEventLine`, `logCreatesMissingParentDirectory`, `logRotatesAtSizeCap`, `logIsBestEffortOnUnwritablePath`, `mediaTelemetryFileSinkIsWiredIntoAppController`); the 3018-check baseline stays green. (The "26 suites" literal in the TOTAL line is the pre-existing stale hardcoded string — cosmetic, per the P8b record.) Branch `fix/p8b-telemetry-file-channel` left pushed on origin at `07fda0d4df194c17cb444256fdfc481cbc3de282`, NOT deleted. NOT RUN (honest, never as passed): LIVE observability — reading `telemetry.log` during a real connected session (the whole point of the channel: the Area-4 `host_sent_delta − client_received_delta` balance on a logd-locked-down machine) requires the deployed client + the Windows Host + a live session — DEFERRED to the deploy/E2E gate. Win32/host CMake targets: NOT RUN on macOS (house rule 2; n/a — the host tree is byte-untouched). No PC/SSH contact, no deploy, no packaging, no GUI touch, no running host/client app touched.

## FIX-P8B-TELEMETRY-FILE-CHANNEL (P8b alternate telemetry channel — file sink, logd-locked-down fallback) — IMPLEMENTATION RECORD: branch `fix/p8b-telemetry-file-channel` (base `cdee836`), for INTEGRATION review

**Packet A1 (fix plan `.hermes/plans/2026-12-18_130653-remaining-code-tasks-excluding-live.md`; acceptance finding 2026-12-18, Area 4 PARTIAL):** the CLIENT's only log surface is os_log (`AppController.mediaLog`), and `logd` drops os_log info/notice machine-wide on this Mac (proven: 78,732 msgs/6 min, zero I/N) — making the P8b `media.channel_open` / `media.delivery_stats` / `media.channel_close` events unobservable there. This is environmental, not a product defect, but it blocks the Area-4 client lane. FIX (owner C-PERF, CLIENT-ONLY — host tree + protocol byte-untouched): an ADDITIVE, DUAL-CHANNEL file sink — NEW `MediaTelemetryLog` (RemoteWindowsCore/Media) persists the SAME bounded, machine-readable events to `~/Library/Application Support/RemoteWindows/telemetry.log` (the `FavoritesStore` product-directory convention; mirrors the Windows Host's `host.log` approach), bypassing logd entirely. The os_log emissions are NOT modified (machines where os_log works lose nothing). Content policy identical to the os_log surface: counters + machine-readable IDs ONLY — never keys/nonces/frame payloads/window titles (`Snapshot.logDetail` is already policy-safe; the sink only adds an ISO8601-UTC timestamp). Bounded disk use: 8 MiB cap + single-generation rotation to `telemetry.log.1`. BEST-EFFORT: the sink never throws/crashes the caller (all file ops via `try?`; NSLock-guarded).

**Wiring (AppController — C-PERF owns this wiring per the P8b precedent):** ONE `mediaTelemetryLog` property beside `mediaLog` + ONE `.log(...)` call beside EACH of the THREE existing os_log emission sites (channel-open ≈ line 2110, delivery-stats sampler ≈ line 2226, channel-close ≈ line 2162 — reusing the same `detail`/`reasonText` locals; the os_log lines themselves are byte-unchanged). The App-target wiring cannot be imported by the test runner (Package.swift: the runner depends ONLY on RemoteWindowsCore) — pinned with the house SOURCE-SHAPE method (MediaDeliveryStatsSuite precedent; a removed site FAILS the pin rather than silently skipping).

**TDD (house seam-then-flip):** RED = `test(client)` @ `209bf8ad82a6304a3ead056efeb4753e7b2b8f79`: the full `MediaTelemetryLog` type lands with `log(_:)` as a NO-OP seam (nothing persisted) + `MediaTelemetryLogSuite` (5 cases) + the `main.swift` registration — the suite COMPILES and fails at RUNTIME for exactly that symptom. RED evidence (`swift run RemoteWindowsAppTests`, exit 1): `TOTAL: 3029 checks across 26 suites, 10 failure(s)` — ALL 10 in MediaTelemetryLogSuite (`exactly one line written, got 0 — pre-fix the no-op seam persists nothing`; `line ends with the event token: <none>`; `line is '<ISO8601-UTC> media.channel_open': <none>`; `missing parent directories are created on first write — pre-fix nothing is written`; `overflow rotates to telemetry.log.1 — pre-fix no file/rotation exists`; `after rotation the live file holds only the new line, got 0`; `AppController declares the mediaTelemetryLog sink; pre-fix no file sink exists`; `the channel_open/delivery_stats/channel_close site writes to the file sink; pre-fix absent` ×3). The best-effort case PASSES at the seam by design (a no-op cannot crash — the case pins the contract, like the P7 by-design regression guards). Baseline at `cdee836`: 3018 checks, 0 failures; the RED adds 11 checks (10 fail + 1 pass). The suite file is byte-identical between RED and GREEN.

GREEN (at the fix commit, `cd remote-windows-client && swift build && swift run RemoteWindowsAppTests`): see the INTEGRATION MERGE RECORD above once merged — `swift build` "Build complete!" exit 0; `swift run RemoteWindowsAppTests` exit 0, `TOTAL: 3029 checks across 26 suites, 0 failure(s)` — all 5 MediaTelemetryLogSuite cases PASS (11 new checks; the 3018 baseline stays green). (`swift test` reports "no tests found" under the CLT — the house runner is `swift run RemoteWindowsAppTests`, per the P5/P7/P8b records. The "26 suites" literal in the TOTAL line is the pre-existing stale hardcoded string — cosmetic, not chased, per the P8b record.)

**NOT RUN (honest, never as passed):** LIVE VERIFICATION DEFERRED to the deploy/E2E gate — reading `telemetry.log` during a real connected session (the whole point of the channel: Area-4 `host_sent_delta − client_received_delta` balance on a logd-locked-down machine) requires the deployed client + the Windows Host + a live session. Win32/host CMake targets: NOT RUN on macOS (house rule 2; n/a — the host tree is byte-untouched). NO PC/SSH contact, no deploy, no GUI touch, no running host/client app touched.

**House-rule checks:** Conventional Commits (`test` RED + `fix` GREEN); no secrets (the sink persists counters + machine-readable IDs + a UTC timestamp ONLY — content-policy scan clean); no user-facing text (internal telemetry — no L10n); client `docs/STATUS.md` updated in the SAME GREEN commit (house rule 4 — this record); zero protocol/host files; canonical proto sha256 unchanged; no new dependencies (`Package.swift`/`Package.resolved` diff empty); the implementer child did NOT merge — branch left pushed to origin for the separate INTEGRATION child.

## FIX-P8B-CLIENT-TELEMETRY (P8b CLIENT delivery + integrity telemetry) — P8b-INT INTEGRATION merge record — FF-merged @ `a271dcde023691d8000edfffd36eaead08050ca7` (base `12fe3df55e83b4e7440f1022dec974d8f1ddf38e`; 2 additive single-parent commits — RED `cbae7c4600555406aa9772419c254e7d3e26742e` + GREEN `a271dcde023691d8000edfffd36eaead08050ca7`; branch `fix/p8b-client-telemetry` pushed to origin at `a271dcde023691d8000edfffd36eaead08050ca7`, NOT deleted; merge-record commit = this commit, the only commit on main after the FF-merged head). Independent review verdict: **CONFIRMED** (integrator = P8b-INT child — the implementer never merged their own change; house rule honored). SCOPE EXACTLY 7 CLIENT FILES (+966/-0): AppController.swift (+89 os_log wiring), NEW MediaDeliveryStats.swift (+167), MediaHandshake.swift (+46), MediaStreamState.swift (+18), NEW MediaDeliveryStatsSuite.swift (+620), main.swift (+1 runAll registration), docs/STATUS.md (+25) — ZERO files under remote-windows-host/ and remote-windows-client/Protocol/ (`git diff --name-only` over both = EMPTY); canonical proto sha256 IDENTICAL base vs tip (`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`). No secrets / pairing codes / keys / window titles in added lines (os_log emits counters + window_id + typed close reason ONLY — machine-level by construction: ClosedReason associated values are framing detail / transport error text / stream ids; `rawSessionKey` never touched by the log surface; added-line scan clean). House rule 4 satisfied: STATUS.md updated in the SAME GREEN commit as the behavior. ADDITIVE ONLY: no wire/protocol change; `packetCounter` (the GCM nonce driver) NOT exposed and NOT repurposed (comment mentions only); `processFrame` untouched (zero diff lines). Anti-conflation verified: the four families remain DISTINCT — `frames_received`/`gaps` (application-level, the EXISTING `frameCount`/`gapCount` exposed) vs `integrity_gcm_auth_failures`/`integrity_malformed_headers`/`integrity_unknown_streams` (NEW, counted at the SINGLE `failConnection` funnel) vs transport retransmits (NOT a client counter — the Host's Lane B owns it); NO merged "packet loss" number anywhere (the only "packet loss" strings in the diff are the anti-conflation rule text itself). Epoch reset PINNED: ONE `MediaDeliveryStats` per `MediaChannel` = per connection epoch (a reconnect builds a FRESH channel + FRESH stream state; T5's epoch-2 phase pins the fresh-epoch counting + the old snapshot's immutability). BOUNDED os_log cadence: `media.channel_open` at epoch start, ONE `media.delivery_stats` per ~2 s while open (Timer + RunLoop.main `.common`, identity-guarded sampler), `media.channel_close reason=<typed|clean>` with the final summary EXACTLY ONCE per channel (the `reportClosed` latch). History additive: `12fe3df` verified ancestor of the head (`git merge-base --is-ancestor`), 2 single-parent commits, no merge commits, no rewrites. SHA-citation sweep: every 37-40-hex token in the added docs lines resolves (`12fe3df` -> base, `cbae7c4` -> RED; the 64-hex token is the proto sha256 — a file hash, not a git object).

RED independently re-confirmed at `cbae7c4600555406aa9772419c254e7d3e26742e` (throwaway worktree, discarded afterward; nothing committed): `swift build` exit 0 (the seam API lands WITH the suite — the suite COMPILES, the house seam-then-flip RED) AND `swift run RemoteWindowsAppTests` exit 1 — `TOTAL: 2983 checks across 26 suites, 19 failure(s)` — ALL 19 in MediaDeliveryStatsSuite, each for the exact pre-fix symptom: T5 `both registered streams appear in the delivery snapshot expected 2, got 0` + the case-abort (`window A missing from the delivery snapshot — pre-fix the delivery counters are never exposed`); T6 `the NEW GCM-auth integrity counter increments (pre-fix: typed-close-only, uncounted) expected 1, got 0` + the case-abort (the typed `.authenticationFailed` close assertions PASSED at the seam — behavior preserved); the bounded case (`streams=0` vs 10, no capped marker); the wiring pin (`pre-fix no telemetry wiring exists` ... `startMediaStatsSampling not found`). The implementer's recorded LATENT UInt8 overflow in the RED commit's T5 epoch-2 payload GENERATION (31*11+1=342>255 — a `UInt8(Int)` trap) is CONFIRMED never reached at RED (the case aborts at `window A missing` BEFORE the epoch-2 generation runs); `git diff RED..GREEN -- Tests/` = ONLY that payload-expression fix (`&* 11` -> `&* 3`, 31*3+1=94) + its comment — ZERO assertion changes, no test weakened between RED and GREEN.

GREEN independently verified at the EXACT branch head `a271dcd` (clean tree): `swift build` exit 0 (`Build complete!`) AND `swift build -c release` exit 0 (`Build complete!`) AND `swift run RemoteWindowsAppTests` exit 0 — `TOTAL: 3018 checks across 26 suites, 0 failure(s)`; all 4 P8b cases PASS (`deliveryStatsSnapshotCountsFramesAndGaps`, `integrityErrorsAreTypedAndCountedNotLost`, `deliveryStatsPerStreamLogFieldsAreBounded`, `mediaTelemetryIsWiredIntoAppController`). The "26 suites" literal is the pre-existing stale hardcoded string in main.swift (34 runAll registrations at this head; the literal is unchanged from base) — cosmetic, not chased (house rule).

Scrutiny (integrator): (1) os_log content policy — counters + machine-readable IDs ONLY (window_id / stream_id / error counts); keys / nonces / payloads / window titles NEVER logged; (2) `failConnection` single-funnel integrity counting — AT-MOST-ONCE per epoch (the pre-existing `state != .closed` guard wraps the counting switch; `reportClosed`'s `closedReported` latch = exactly-once close callback); (3) the identity-guarded ~2 s sampler — `stopMediaStatsSampling` checks `mediaStatsChannel === channel` (a stale channel's close can never stop a newer channel's sampler); all sampler mutations serialize on the main queue; (4) the re-pairing race log-ordering note — a stale `channel_close` may print after a newer `channel_open`; documented benign (the per-channel final events read from the channel's OWN snapshot and stay correct); (5) the timer tick's cross-queue `channel.state` enum read — benign under Swift v5 (worst case one stale tick; the close event owns the final summary).

NOT RUN (honest, never as passed): LIVE VERIFICATION DEFERRED to the deploy gate — the os_log cadence (~2 s sampling + the final summary) and the Area-4 E2E balance evidence (`host_sent_delta - client_received_delta ~= 0` per stream) require the live GUI session + the Windows Host + the unified-log capture. Win32/host CMake targets: NOT RUN on macOS (house rule 2; the host tree is byte-untouched — `git diff --name-only` over `remote-windows-host/` = empty). NO PC/SSH contact, no deploy, no GUI touch, the running host (PID 13100) untouched. Protocol: untouched (design note §7 — nothing routed to CONTRACT).

## FIX-P8B-CLIENT-TELEMETRY (P8b: packet-loss / retransmit observability — CLIENT delivery + integrity telemetry, Lane C + frames_received exposure) — IMPLEMENTATION RECORD: branch `fix/p8b-client-telemetry` (base `12fe3df`), for INTEGRATION review

**Packet P8b (FIX_PLAN `### P8 — Packet-loss / retransmit observability`; design note `pc-coherence-diag/p8_packet_loss_design.md` §5/§6.3/§7/§9):** the CLIENT half of P8 — Lane C (receiver integrity errors; criterion = 0 per interval) + the client `frames_received` exposure. P8a (the host side: per-stream `stream_sent.<window_id>` + the Lane B transport seam in `media_stats`) is MERGED (@ `12fe3df`). CRITICAL BOUNDARY: purely ADDITIVE observability — zero protocol/wire change (design note §7: "No protocol/wire change is needed… Do not route anything to CONTRACT for P8"), zero nonce/seq semantics change (`packetCounter` — the GCM nonce driver — is NOT exposed, NOT repurposed), and the four counter families (obsolete drops / gaps / TCP retransmits / integrity errors) stay DISTINCT named families — NO merged "packet loss" number anywhere (design note §3 anti-conflation; the transport-retransmit family is NOT a client counter at all — the Host's Lane B owns it, so the families cannot be conflated on this side).

**Fix (owner C-PERF, CLIENT-ONLY — Windows Host + protocol byte-untouched; `git diff --name-only main...HEAD -- remote-windows-host/ remote-windows-client/Protocol/` EMPTY; canonical proto sha256 IDENTICAL base vs tip `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` — standing contract check):**
1. NEW `MediaDeliveryStats` (RemoteWindowsCore/Media — additive surface; ONE instance per `MediaChannel` = per connection epoch): per-stream `frames_received`/`gaps` EXPOSE the EXISTING `MediaStreamState.StreamEntry.frameCount`/`gapCount` via the new `MediaStreamState.deliveryCounters()` (read under the receive-path lock, sorted by windowID — no receive-path change; `packetCounter` deliberately NOT exposed). NEW integrity counters = the §9.6 typed-close family (GCM-auth failures, malformed headers, unknown streams — pre-fix: typed close reasons only, UNCOUNTED), counted at the SINGLE `MediaChannel.failConnection` funnel — the typed close reasons still fire unchanged; the funnel's guard makes the counting at-most-once per epoch; the connection/handshake reasons (connectFailed/handshakeRejected/malformedHandshake/connectionClosed) are epoch boundaries, NOT integrity errors (never counted). `MediaChannel.deliveryStats` + `deliverySnapshot()` (survives the close — the channel retains its stream state). `Snapshot.logDetail` = the bounded machine-readable os_log payload mirroring the Host's `media_stats` key=value style: `frames_received=<total> gaps=<total> streams=<n> stream_frames.<window_id>=<n> stream_gaps.<window_id>=<n>` (<= 8 per-stream entries — the Host's `kMaxPerStreamStats` cap mirrored — + `stream_stats_capped=<n>` marker; the totals count EVERY stream, including any truncated from the per-stream fields) + `integrity_gcm_auth_failures=<n> integrity_malformed_headers=<n> integrity_unknown_streams=<n>`.
2. BOUNDED os_log WIRING (AppController — the client's ONLY log surface; there is NO client file log, client_diag/README.md): `media.channel_open` at epoch start; ONE `media.delivery_stats <detail>` line per ~2 s while the channel is open (the fpsTimer house pattern — `Timer` + `RunLoop.main.add(.common)`; per-channel identity-guarded sampler: a stale channel's close can never stop a newer channel's sampler — the re-pairing race); `media.channel_close reason=<typed|clean> <detail>` at epoch end (the typed §9.6 reason — anti-conflation rule 3: the client logs channel open/close with the typed reason; the reason's associated values are machine-level BY CONSTRUCTION — framing detail / transport error text / stream ids). The final summary is read from the channel's OWN snapshot and logged exactly once per channel (the channel's `reportClosed` fires at most once). Logger: subsystem `com.pc-coherence.remotewindows`, category `MediaDelivery` (the VideoSurfaceView house pattern).
3. CONTENT POLICY: counters + machine-readable IDs ONLY (window_id/stream_id/error counts — the MediaHandshake.swift header policy: "The session key, nonces, and all frame payloads are NEVER logged (content policy): only machine IDs (stream_id, frame_seq), durations, and error counts may be surfaced"; RW-C-003: "No secrets in any log line"). Never keys/nonces/payloads/window titles.
4. EPOCH RESET PINNED (design note §9 item 5): a reconnect builds a FRESH `MediaChannel` + FRESH `MediaStreamState` (the existing RW-C-015 lifecycle) → the fresh `deliveryStats` + fresh stream counters restart at 0; deltas align to epoch boundaries (mirrors the Host's per-epoch `media_stats` baselines / the per-Conn counter reset, RW-H-023). Pinned by T5's epoch-2 phase (the fresh epoch counts ONLY its own frames; the old epoch's snapshot is unaffected).

SCOPE: 6 client files (2 Core source + 1 App source + 1 new test suite + 1 test registration + this STATUS). No drive-by refactor/rename/reformat. No protocol/host change. No dependencies added (`Package.swift`/`Package.resolved` diff empty). No secrets (added-lines scan clean).

**TDD (house seam-then-flip + source-shape pins):** the telemetry surface did not exist pre-fix, so the RED is a BEHAVIORAL seam commit (`test(client)` @ `cbae7c4`): the minimal Core seam (`MediaDeliveryStats` API + `MediaChannel.deliveryStats`/`deliverySnapshot()` with the PRE-FIX behavior — the delivery counters never exposed, the integrity counters never fed) lands WITH `MediaDeliveryStatsSuite` (4 cases) — the suite COMPILES and the cases fail at RUNTIME for exactly that symptom (house rule: RED in a compiling configuration; a test pinning a not-yet-existing API would fail to compile = NOT a valid RED). The App-target os_log wiring CANNOT be imported by the runner (Package.swift: the runner depends ONLY on RemoteWindowsCore) and needs a live display — pinned with the house SOURCE-SHAPE method (VideoCropModeSuite / FullScreenExitRestoreSuite precedent; a moved/removed site FAILS the pin rather than silently skipping). The `fix` commit flips the seam (the real `deliveryCounters()` exposure + the `failConnection` counting) and wires the App target.

RED (at the seam commit `cbae7c4`, `swift run RemoteWindowsAppTests`, exit 1): `TOTAL: 2983 checks across 26 suites, 19 failure(s)` — ALL 19 in MediaDeliveryStatsSuite, each for the exact symptom: T5 `both registered streams appear in the delivery snapshot expected 2, got 0` + the case-abort (`window A missing … pre-fix the delivery counters are never exposed`); T6 `the NEW GCM-auth integrity counter increments (pre-fix: typed-close-only, uncounted) expected 1, got 0` + the case-abort (the typed `.authenticationFailed` close assertions PASSED at the seam — behavior preserved); the bounded-surface case (`streams=0` vs 10, no capped marker); the wiring pin (`pre-fix no telemetry wiring exists` … `startMediaStatsSampling not found`). The 2963 baseline checks stay green.

GREEN (at the fix commit, `cd remote-windows-client && swift build && swift run RemoteWindowsAppTests`, exit 0): `Build complete!` + `TOTAL: 3018 checks across 26 suites, 0 failure(s)` — all 4 P8b cases PASS (55 new checks; the 2963 baseline checks stay green). The FULL `swift build -c release` (all targets) also passes (the suite files are DEBUG-only; the production changes are release-compiled). (`swift test` reports "no tests found" under the CLT — the pre-existing package structure, no XCTest target; the house runner is `swift run RemoteWindowsAppTests`, per the P5 record. The "26 suites" literal in the TOTAL line is the pre-existing stale hardcoded string — cosmetic, per the P5/P7 records, not chased.)

**NOT RUN (honest, never as passed):** LIVE VERIFICATION DEFERRED to the deploy gate — the os_log cadence (~2 s sampling + the final summary) and the Area-4 E2E balance evidence (`host_sent_delta − client_received_delta ≈ 0` per stream, design note §5 Lane A) require the live GUI session + the Windows Host + the unified-log capture (`log show --predicate 'subsystem == "com.pc-coherence.remotewindows"'`). Win32/host CMake targets: NOT RUN on macOS (house rule 2; n/a — the host tree is byte-untouched). Per design note §6.4: NO test here claims to have induced REAL TCP loss/retransmission (loopback cannot — §4.5); the distinction tests prove counter SEMANTICS and seam plumbing only — live-LAN numbers come from the Area-4 evidence run only.

**PC UNTOUCHED:** Mac-side git + portable suite only — no Windows PC contact, no deploy, no GUI run, no input injection, no running host/client app touched. The implementer child did NOT merge/push main (house rule: a FIX child never merges its own change — branch `fix/p8b-client-telemetry` left in place for the separate INTEGRATION child).

**House-rule checks:** Conventional Commits (`test`/`fix` on the branch); no secrets; client `docs/STATUS.md` updated in the SAME change as the behavior (house rule 4 — this record); no new dependencies; no protocol change (design note §7 — canonical proto sha256 unchanged; nothing routed to CONTRACT).


## FIX-P7-CROP-MODE (P7: Area 8 crop mode — centered aspect-fill CROP toggle, CLIENT presentation only) — INTEGRATION MERGE RECORD: MERGED (FF) @ `70f414331514a0334e6e60e330d628717c0514cf` (2026-12-18)

**MERGED (FF) to main @ `70f414331514a0334e6e60e330d628717c0514cf`** (base `73d1932504b253f7015e3d373c2c788362e28d90`, unchanged on origin at fetch time — `git ls-remote origin main` confirmed `73d1932504b253f7015e3d373c2c788362e28d90`; branch `fix/p7-crop-mode` tip == merged head, `Updating 73d1932..70f4143`, no merge commit) — independent INTEGRATION review + RED re-confirmation. Commits: `a44637616aa2e4c28881615a0bb680f4fa170b8c` (test(client) RED — VideoCropModeSuite + Core seam), `70f414331514a0334e6e60e330d628717c0514cf` (fix(client) — P7 crop mode). Branch `fix/p7-crop-mode` left in place (local; not deleted), main pushed.

**Independent review CONFIRMED:** scope exactly 8 client files +821/−53 (4 source + 1 new test suite + 1 test registration + 1 L10n resource + STATUS) — `git diff --name-only 73d1932504b253f7015e3d373c2c788362e28d90..70f414331514a0334e6e60e330d628717c0514cf -- remote-windows-host/ remote-windows-client/Protocol/` EMPTY (0 files); the canonical `remote-windows-host/protocol/remote_windows.proto` sha256 is IDENTICAL base vs tip (`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` — standing contract check) and the client pinned snapshot is untouched. No secrets (added-lines scan clean); no new dependencies (`Package.swift`/`Package.resolved` diff empty); user-facing text ONLY through `Localizable.en.json` + `L10n` (`video.crop.button` = "Crop to Fill", `video.crop.unavailable` = "No remote window to crop"; added App-code lines contain NO hardcoded visible strings — literal scan); the Crop toggle is a real `NSButton` checkbox (keyboard/AX reachable) in the "Remote Window Size" section; CROP IS CLIENT-PRESENTATION-ONLY — `cropToggleAction` sends NO packet (only `surface.setCropMode`), the synchronized-resize button remains the ONLY resize path, so the host window/HWND geometry stays constant while crop is on BY CONSTRUCTION; the default aspect-fit path is unchanged — `aspectFit` untouched, the mapper's `sourceRect == nil` branch is the byte-identical pre-P7 formula, `sourceUV` (0,0,1,1) → `uv == corner` exactly, and the letterbox guard cases pass. History additive: `73d1932504b253f7015e3d373c2c788362e28d90` → `a44637616aa2e4c28881615a0bb680f4fa170b8c` → `70f414331514a0334e6e60e330d628717c0514cf`, 2 single-parent commits, no merge commits, no rewrites, no force-push. All 40-hex SHA citations in this record derived programmatically (`git rev-parse`) and swept/verified (`rev-parse --verify <sha>^{commit}`).

**RED independently re-confirmed (binding INTEGRATION step):** the branch's test commit `a44637616aa2e4c28881615a0bb680f4fa170b8c` IS the house seam-then-flip RED configuration — the minimal Core seam (`ContentFit.sourceRect` + `VideoContentScale.aspectFill` DELEGATING to `aspectFit` = the pre-fix "crop not offered" behavior + `sourceUVRect`) lands WITH `VideoCropModeSuite` (12 cases), while the App wiring + L10n keys + mapper change are NOT yet in that commit — so the suite COMPILES against the pre-fix behavior and the crop cases fail at RUNTIME for exactly that symptom (house rule: RED in a compiling configuration; a test pinning a not-yet-existing API would fail to compile = NOT a valid RED). Verified in a THROWAWAY worktree at the exact `a44637616aa2e4c28881615a0bb680f4fa170b8c`: `swift build` → "Build complete!" exit 0; `swift run RemoteWindowsAppTests` → exit 1, **`TOTAL: 2931 checks across 26 suites, 32 failure(s)`** — ALL 32 failures in VideoCropModeSuite (28 check-level + 4 case-abort lines), each for the exact symptom (crop scale 0.5625/0.5 vs expected 1.0; sourceRect nil vs centered sub-rect; mapper letterbox values 178/−420/1920/1500 vs crop 520/0/1500/1080; L10n keys unresolved — falls back to the key itself; wiring markers absent). The 2 by-design regression guards (`cropDegenerateSizesReturnNil`, `letterboxMappingUnaffectedByCrop`) PASS at the seam, as they must. Verbatim failing lines:

```
  FAIL [centeredCropRemovesSymmetricSourceEdges] .../VideoCropModeSuite.swift:166 crop scale = max(1080/1920, 1080/1080) = 1.0 (FILL — not the letterbox min) expected 1.0, got 0.5625
  FAIL [centeredCropRemovesSymmetricSourceEdges] .../VideoCropModeSuite.swift:175 the crop fit must carry the visible source sub-rect (sourceRect) — pre-fix crop is not offered (aspectFill delegates to aspectFit)
  FAIL [cropFillScalesByMaxNotMinRatio] .../VideoCropModeSuite.swift:225 crop scale = max(1000/2000, 1000/1000) = 1.0 expected 1.0, got 0.5
  FAIL [cropClickMapsToVisibleSourcePosition] .../VideoCropModeSuite.swift:327 view x=100 → source x=520 (the crop's left margin + 100 — NOT the letterbox 178) expected 520, got 178
  FAIL [cropClickMapsToVisibleSourcePosition] .../VideoCropModeSuite.swift:345 view top → wire y=0 (the frame's top edge — full height visible) expected 0, got -420
  FAIL [cropClickMapsToVisibleSourcePosition] .../VideoCropModeSuite.swift:351 view bottom-right → the band's right edge (1500) expected 1500, got 1920
  FAIL [cropClickMapsToVisibleSourcePosition] .../VideoCropModeSuite.swift:353 view bottom → wire y=1080 (the frame's bottom edge) expected 1080, got 1500
  FAIL [cropStringsAreLocalized] .../VideoCropModeSuite.swift:441 the Crop toggle's title resolves from Localizable.en.json expected Crop to Fill, got video.crop.button
  FAIL [cropToggleIsWiredInAppController] .../VideoCropModeSuite.swift:456 the Crop toggle must be a real AppKit control constructed with the CENTRALIZED title string (Localizable.en.json — hard rule 3); pre-fix no crop control exists
  FAIL [cropRenderPathIsModeAware] .../VideoCropModeSuite.swift:485 setCropMode not found — re-pin the crop render path (the site moved)
```

(The throwaway worktree was discarded; nothing was committed and the repo tree was never touched by the RED run.)

**GREEN verified by the integrator at the EXACT branch tip `70f414331514a0334e6e60e330d628717c0514cf`** (clean throwaway worktree): `cd remote-windows-client && swift build` → "Build complete!" exit 0; `swift run RemoteWindowsAppTests` → exit 0, **`TOTAL: 2963 checks across 26 suites, 0 failure(s)`** — all 12 crop cases PASS (+70 checks over baseline; the 2893 baseline checks stay green). BASELINE re-measured independently at `73d1932504b253f7015e3d373c2c788362e28d90` in a separate throwaway worktree: `TOTAL: 2893 checks across 26 suites, 0 failure(s)` exit 0 — matching the implementer's claim. (`swift test` reports "no tests found" under the CLT — the pre-existing package structure, no XCTest target; the house runner is `swift run RemoteWindowsAppTests`, per the P5 record. The "26 suites" literal in the TOTAL line is the pre-existing stale hardcoded string — cosmetic, per the P5 record.) The test suite file is byte-identical between the RED and GREEN commits (`git diff a44637616aa2e4c28881615a0bb680f4fa170b8c..70f414331514a0334e6e60e330d628717c0514cf -- Tests/` EMPTY) — the fix commit did not weaken the tests.

**Risk scrutiny (implementer-flagged items, adjudicated by the integrator):** (a) SOURCE-SHAPE PINS — judged LOAD-BEARING AND HONEST, not a dodge: the runner executableTarget depends ONLY on `RemoteWindowsCore` (`Package.swift` verified), so the App-target wiring structurally cannot be imported by the behavioral suite; the pins anchor on real code patterns (`L10n.t("video.crop.button")`, `#selector(cropToggleAction)`, `surface.setCropMode(`, `var cropEnabled`, `func setCropMode(` + depth-counted `funcBody` extraction asserting `redrawLastFrame()`, `VideoContentScale.aspectFill(`, `sourceUV`) and a moved/removed site FAILS the pin rather than silently skipping — demonstrated live at the RED run (both pin cases failed with "pre-fix no crop control exists" / "setCropMode not found — re-pin"). The house method (FullScreenExitRestoreSuite precedent). The testable logic — crop geometry, UV normalization, input inverse mapping, localization resolution — is 100% behaviorally tested against the REAL Core types (10 cases incl. a DPI-150 forward/inverse ROUND-TRIP); only the AppKit/Metal presentation layer (needs a live display) is pin-covered, and that is deferred to the live gate. (b) CROP-CLICK EXTRAPOLATION (no clamp) — ACCEPTED: consistent with the pre-existing no-clamp contract (letterbox-bar points extrapolate too; the host does not clamp); in crop mode the fitRect IS the full content rect, so points INSIDE the view never extrapolate — only out-of-view points do, exactly as in letterbox mode. (c) "26 suites" literal — pre-existing stale hardcoded string, cosmetic, not chased (house rule). (d) per-window crop state NOT persisted across re-pairing (resets to OFF; the teardown path explicitly resets `cropButton.state = .off`) — consistent with the other per-window video state; ACCEPTED. (e) live visual confirmation — DEFERRED (see NOT RUN).

**NOT RUN (honest, never as passed):** LIVE VERIFICATION DEFERRED to the deploy gate — the authorized live before/after screenshot + host-geometry evidence (Area 8's live criterion: a measurable changed crop while the host HWND geometry stays constant) requires the live GUI session + the Windows Host; on-device visual confirmation of the checkbox + the cropped presentation is likewise deferred to live E2E. Win32/host CMake targets (do not compile on macOS — n/a to this client-only change; host tree byte-untouched, so no host suite re-run needed).

**PC UNTOUCHED:** Mac-side git + portable suite only — no Windows PC contact, no deploy, no GUI run, no input injection.

**House-rule checks:** Conventional Commits (`test`/`fix` on the branch + this `docs(client)`); no secrets; client `docs/STATUS.md` updated in the same integration (this record); the implementer child did NOT merge/push (a separate INTEGRATION child reviewed the full diff, re-confirmed RED in a compiling throwaway configuration, verified GREEN + baseline, FF-merged, pushed); the throwaway worktrees were removed; no history rewrite, no force-push. Tree left clean.



## FIX-P7-CROP-MODE (P7: Area 8 crop mode — centered aspect-fill CROP toggle, CLIENT presentation only) — IMPLEMENTATION RECORD: branch `fix/p7-crop-mode` (base `73d1932`), MERGED (FF) @ `70f414331514a0334e6e60e330d628717c0514cf` — see the INTEGRATION MERGE RECORD above (2026-12-18)

**Packet P7 (FIX_PLAN `### P7 — Crop mode required by Area 8`):** Area 8 requires "The 'Crop' toggle works properly" + "Resizing the client window with 'Crop' enabled yields a CROPPED image of the host app's window (the host's app stays the SAME size as before the resize)". Pre-fix production offered ONLY the aspect-fit letterbox (`VideoContentScale` explicitly omitted crop — "Aspect-fill (crop) and stretch (distort) are intentionally not offered"), so crop was NEW behavior. CRITICAL BOUNDARY (packet + FIX_PLAN 'Forbidden'): crop is a CLIENT-PRESENTATION-ONLY transform — it never crops host pixels, never resizes the host window, and changes NO protocol; the host window/HWND geometry stays constant while crop is on.

**Fix (owner C-WINDOWS, CLIENT-ONLY — Windows Host + protocol byte-untouched; 0 files under `remote-windows-host/` or `remote-windows-client/Protocol/`):**
1. PURE CENTERED-CROP GEOMETRY (Core, importable by the test runner): `ContentFit.sourceRect: CGRect?` (the visible SOURCE sub-rect — frame physical px, bottom-left origin; nil = the whole frame = the pre-P7 presentation; additive field, init default nil — existing construction sites/tests unaffected); `VideoContentScale.aspectFill(frameSize:contentSize:)` — the CENTERED aspect-fill transform (ONE uniform scale = max(contentW/frameW, contentH/frameH) so the frame FILLS the content rect; the symmetric overflow is cropped away; `sourceRect` = the centered visible sub-rect; matching aspect → fill == fit; non-positive sizes → nil, the aspectFit contract); `VideoContentScale.sourceUVRect(of:frameSize:)` — the normalized shader source-UV rect (y-flipped into Metal texture space; nil sourceRect → full texture (0,0,1,1) = letterbox sampling bit-identical).
2. CROP-AWARE INPUT INVERSE MAPPING (Core): `RemoteInputMapper.clientAreaPoint` adds the visible source sub-rect's origin when `ContentFit.sourceRect != nil` (the SAME transform the frame is drawn with) — a click maps to the correct VISIBLE source location; the cropped-away columns/bands are unreachable from inside the view. `sourceRect == nil` (letterbox) takes an explicit branch adding ZERO — the pre-P7 formula is byte-identical (the "letterbox unaffected" acceptance). The no-clamp contract is preserved.
3. MODE-AWARE RENDER (App): `VideoSurfaceView.cropEnabled` (default false = letterbox) + `setCropMode(_:)` (idempotent; re-renders the RETAINED last frame via `redrawLastFrame()` — the stale-frame path, no new frame required, no black flash); `render(_:)` selects `aspectFill` vs `aspectFit`; the MSL shader samples the SOURCE UV sub-rect (new `sourceUV` uniform — (0,0,1,1) = full frame, letterbox sampling bit-identical; the CPU mirror struct + MSL struct layouts kept byte-for-byte mirrored, stride 48).
4. ACCESSIBLE CROP TOGGLE (App): a real `NSButton` checkbox ("Crop to Fill" — keyboard/AX reachable) beside Resize/Full Screen in the "Remote Window Size" section; `cropToggleAction` drives the TARGET window's surface (`setCropMode`), syncs in `refreshVideoSizeUI` (follows the target window's per-window state), resets to OFF at the session-teardown point. Per-window state lives in the surface; the Host is untouched (NO packet is sent — the synchronized-resize button remains the only resize path, so "the host window stays the same size" holds by construction; the continuous drag only NOTES sizes via `noteLocalResize`).
5. LOCALIZATION (hard rule 3): `video.crop.button` ("Crop to Fill") + `video.crop.unavailable` ("No remote window to crop") in `Localizable.en.json`, resolved through `L10n` — no hardcoded visible strings.

SCOPE: 8 client files (4 source + 1 new test suite + 1 test registration + 1 L10n resource + this STATUS). No drive-by refactor/rename/reformat. No protocol/host change. No dependencies added. No secrets.

**TDD (house seam-then-flip + source-shape pins):** the crop feature did not exist pre-fix, so the RED is a BEHAVIORAL seam commit (`test(client)` @ `a44637616aa2e4c28881615a0bb680f4fa170b8c`): the minimal Core seam (`ContentFit.sourceRect` + `aspectFill` DELEGATING to `aspectFit` = the pre-fix "crop not offered" behavior + `sourceUVRect`) lands with `VideoCropModeSuite` (12 cases) — the suite COMPILES and the crop cases fail at RUNTIME for exactly that symptom (house rule: RED in a compiling configuration; a test pinning a not-yet-existing API would fail to compile = NOT a valid RED). The App-target wiring (the checkbox + the mode-aware shader) cannot be imported by the runner (Package.swift: the runner depends ONLY on RemoteWindowsCore) and needs a live display — those contracts are pinned with the house SOURCE-SHAPE method (FullScreenExitRestoreSuite precedent; a moved/removed site FAILS the pin rather than silently skipping). The `fix` commit flips the seam to the real centered aspect-fill math + wires the App target.

RED (at the seam commit, `swift run RemoteWindowsAppTests`, exit 1): `TOTAL: 2931 checks across 26 suites, 32 failure(s)` — ALL 32 failures in VideoCropModeSuite, each for the exact symptom (scale 0.5625 vs 1.0; sourceRect nil; mapper letterbox values 178/0/−420/1920/1500 vs crop 520/420/0/1500/1080; L10n keys unresolved; wiring markers absent). Baseline at `73d1932`: 2893 checks, 0 failures.

GREEN (at the fix commit, `cd remote-windows-client && swift build && swift run RemoteWindowsAppTests`, exit 0): `TOTAL: 2963 checks across 26 suites, 0 failure(s)` — all 12 crop cases PASS (the 70 new checks; the "26 suites" literal is the pre-existing stale hardcoded string in the TOTAL line — cosmetic, per the P5 record). The 2893 baseline checks stay green (the letterbox guards + the full pre-existing suite).

NOT RUN (honest, never as passed): LIVE VERIFICATION DEFERRED (later gate) — the authorized live before/after screenshot + host-geometry evidence (Area 8's live criterion: a measurable changed crop while the host HWND geometry stays constant) requires the live GUI session + the Windows Host; this is a code-only, Mac-local task (no app launches, no PC contact, no GUI touch). On-device visual confirmation of the checkbox + the cropped presentation is likewise deferred to live E2E. Win32/host CMake targets (do not compile on macOS — n/a to this client-only change, host tree byte-untouched). `swift test` reports "no tests found" under the CLT (the pre-existing package structure, no XCTest target) — the house runner is `swift run RemoteWindowsAppTests` (per the P5 record).

**House-rule checks:** Conventional Commits (`test` RED + `fix` GREEN + this `docs`); no secrets; user-facing text ONLY through Localizable.en.json + L10n; client docs/STATUS.md updated in the same change; the implementer child did NOT merge/push (a separate INTEGRATION child reviews + merges later); branch left local on `fix/p7-crop-mode` (base `73d1932` == origin/main at fetch time).

## FIX-P5-FULLSCREEN-EXIT-RESTORE (P5: fullscreen exit restores the pre-fullscreen window — exit-restore contract + geometry-reframe guard) — INTEGRATION MERGE RECORD: MERGED (FF) @ `49fd456d0989036daeac0d74e8c09e8615aa331b` (2026-12-17)

**MERGED (FF) to main @ `49fd456d0989036daeac0d74e8c09e8615aa331b`** (base `f0f53e08eeac789204150fc2cc7e55fdd3c7dac1`, unchanged on origin at fetch time — `git fetch --prune` + `rev-parse` + `ls-remote` confirmed main had NOT moved and the branch was pushed at its head) — independent INTEGRATION review + RED re-confirmation; branch head == merged head (fast-forward, `Updating f0f53e0..49fd456`, no merge commit). Branch `fix/p5-fullscreen-exit-restore` pushed to origin and LEFT in place for the record (DPI precedent); main pushed. Commits: `7a18d3ff44a34d3e06fb3bc7384a7ec0b39a6d81` (test(client) RED — FullScreenExitRestoreSuite), `49fd456d0989036daeac0d74e8c09e8615aa331b` (fix(client) — exit-restore contract + reframe guard, P5).

**Defect (D1e probe, `pc-coherence-diag/d1e_fullscreen_exit.md`, 2026-12-16):** exiting AppKit fullscreen on a video window degraded it — the window returned WITHOUT its titlebar and/or at the bare content-rect frame (fingerprint 452×354 = 678×531 ÷ 1.5, the raw `RemoteWindowGeometry.fromRecord` content rect), blocking the window-move test (E2E 8c/9a/9b). Two cooperating CLIENT-side gaps, Windows Host exonerated: (1) NO exit-restore contract — nothing saved on enter, nothing re-asserted on exit (`windowDidExitFullScreen` only fed the state machine + refreshed the button), so exit depended 100 % on AppKit's internal restore surviving an uninterrupted transition; (2) UNGUARDED geometry reframe — `VideoSurfaceView.update(title:frame:)` called `setFrame(frameRect(forContentRect:))` with no fullscreen guard on every host re-announce / `window_update` / `applyPresentationPlan`; `frameRect(forContentRect:)` returns the bare content rect against a borderless/full-screen window (titlebar loss + reposition + corrupted exit transition).

**Fix (owner C-WINDOWS, CLIENT-ONLY — Windows Host + protocol byte-untouched; `git diff f0f53e0..49fd456 -- remote-windows-host/` and over `remote-windows-host/protocol/` + `remote-windows-client/Protocol/` EMPTY, 0 files):** (1) EXIT-RESTORE CONTRACT in `RemoteWindowsCore/Windows/WindowFullScreenState.swift` — `PreFullScreenSnapshot` (frame + styleMask raw value + titlebar visibility; AppKit-free), `savePreFullScreen` (FIRST-SAVE-WINS — a duplicate/out-of-band `windowWillEnterFullScreen` must NOT overwrite the pending snapshot with the transitioning frame), `takePreFullScreenRestore` (consume-on-exit), `allowsGeometryReframe` (false while `.fullScreen` OR in transition; `reset()` now also clears the pending snapshot); wired into `AppController.windowWillEnterFullScreen` (capture WHILE STILL WINDOWED, before `willEnterFullScreen()`) and `windowDidExitFullScreen` (re-assert styleMask FIRST — restore the titled chrome — THEN the titlebar-included frame rect, reconcile the affordance via `refreshVideoSizeUI`, then ONE clean re-render via `redrawLastFrame`). (2) REFRAME GUARD in `VideoSurfaceView.update(title:frame:)` — consults a `geometryReframeGuard` closure (wired at surface creation in `handleWindowAnnounce` to the SAME per-window `WindowFullScreenState` the delegate notifications feed; `nil` = no guard = pre-fix behavior) and skips `setFrame` while the window is full-screen/mid-transition (the title, which is geometry-free, still applies). Plus a COMMENT-ONLY correction of the stale claim that the main window lacks `.resizable` (D1e OPEN QUESTIONS #6 — the main window IS `.resizable`; full-screen availability is governed by `collectionBehavior`, and `targetVideoWindow` never returns the main window). SCOPE EXACTLY 5 CLIENT FILES, +456/−3: `WindowFullScreenState.swift` (+68), `AppController.swift` (+46/−3, the −3 being the comment correction only), `VideoSurfaceView.swift` (+18), new `Tests/RemoteWindowsAppTests/FullScreenExitRestoreSuite.swift` (326), `Tests/RemoteWindowsAppTests/main.swift` (+1). No drive-by refactor/rename/reformat. No Localizable.en.json change, no new user-facing strings (structured comments only), no secrets/keys/tokens/certs, no window titles or window contents logged anywhere in the diff.

**Independent review CONFIRMED:** scope exactly 5 client files (zero host/protocol/other-owner paths); additive/minimal; history additive `f0f53e0` → `7a18d3f` → `49fd456` (`git merge-base --is-ancestor` succeeds; 2 single-parent commits, no merge commits, no rewrites, no force-push). Fix shape vs D1e: BOTH gaps addressed — the restore ordering is styleMask-before-frame as D1e prescribes, first-save-wins verified, the guard closure reads the same per-window state dictionary the delegate feeds (`fullScreenState[id]` keyed by the surface's windowID at creation), and the exit re-renders exactly one clean frame. The source-shape-pin RED method is the house method (FIX-DECODE-OFF-MAIN `356a9fa`, FIX-HOST-DPI-AWARENESS `e584dc7`): the defect lives in the App executable target, the test runner depends ONLY on `RemoteWindowsCore` (cannot import the App target — `Package.swift` verified), and the real NSWindow fullscreen transition needs a live display — the implementer's disclosure is sound. The 4 discriminator pins anchor on real code patterns (depth-counted `funcBody` extraction of `windowWillEnterFullScreen` / `windowDidExitFullScreen` / `update(title:frame:)` + the wiring site — a moved/removed site FAILS the pin rather than silently skipping), and the 2 behavioral cases exercise the REAL `WindowFullScreenState` Core type end-to-end (snapshot round-trip incl. first-save-wins + consume-on-exit + fresh-episode re-capture; the full guard truth table windowed→entering→fullScreen→exiting→windowed + reset hygiene) — not mocks.

**RED independently re-confirmed (binding INTEGRATION step; at the EXACT branch head `49fd456d0989036daeac0d74e8c09e8615aa331b`, clean tree):** throwaway BEHAVIORAL partial revert that keeps the suite COMPILING — `AppController.swift` + `VideoSurfaceView.swift` restored to their `f0f53e0` (pre-fix) state (`git checkout f0f53e0 -- ...`), while `WindowFullScreenState.swift` + the Tests were KEPT at `49fd456` (the Core API surface intact, so the test target compiles and runs — a compile failure would prove dependency, not discrimination). `swift run RemoteWindowsAppTests`: the suite compiled and ran, and EXACTLY the 4 wiring pins FAILED for the right reasons (absence of `savePreFullScreen` in the enter handler; absence of `takePreFullScreenRestore`/`setFrame`/`styleMask`/`redrawLastFrame` in the exit handler; absence of `geometryReframeGuard` in `update(title:frame:)`; absence of the guard wiring + `allowsGeometryReframe`), while the 2 Core behavioral cases PASSED (Core API kept) — `TOTAL: 2892 checks across 26 suites, 8 failure(s)`, exit 1. Verbatim failing lines:

```
  FAIL [fullscreenEnterSavesThePreFullScreenWindow] .../FullScreenExitRestoreSuite.swift:154 windowWillEnterFullScreen must SAVE the pre-fullscreen frame + styleMask + titlebar visibility (P5 exit-restore contract, capture half); pre-fix nothing is saved — expected savePreFullScreen, got absence expected true, got false
  FAIL [fullscreenExitRestoresTheSavedPreFullScreenWindow] .../FullScreenExitRestoreSuite.swift:179 windowDidExitFullScreen must consume the saved pre-fullscreen snapshot (P5 exit-restore contract, assert half); pre-fix nothing is restored — expected takePreFullScreenRestore, got absence expected true, got false
  FAIL [fullscreenExitRestoresTheSavedPreFullScreenWindow] .../FullScreenExitRestoreSuite.swift:184 the exit must re-assert the saved FRAME rect (titlebar-included); pre-fix the post-exit window keeps AppKit's possibly-degraded frame expected true, got false
  FAIL [fullscreenExitRestoresTheSavedPreFullScreenWindow] .../FullScreenExitRestoreSuite.swift:188 the exit must re-assert the saved styleMask (titled chrome); pre-fix the titlebar can be gone after exit expected true, got false
  FAIL [fullscreenExitRestoresTheSavedPreFullScreenWindow] .../FullScreenExitRestoreSuite.swift:191 the exit must re-render ONE clean frame at the restored content size (P5 render hygiene); pre-fix a stale/partial transition frame can persist expected true, got false
  FAIL [geometryReframeIsGuardedAgainstFullScreenState] .../FullScreenExitRestoreSuite.swift:217 update(frame:) must consult the fullscreen guard before setFrame (P5); pre-fix it calls setFrame frameRect(forContentRect:) UNGUARDED — expected geometryReframeGuard, got absence expected true, got false
  FAIL [reframeGuardIsWiredToThePerWindowFullScreenState] .../FullScreenExitRestoreSuite.swift:238 the AppController must wire the surface's reframe guard at creation; pre-fix no guard exists to wire expected true, got false
  FAIL [reframeGuardIsWiredToThePerWindowFullScreenState] .../FullScreenExitRestoreSuite.swift:241 the wired guard must consult the window's fullscreen state (allowsGeometryReframe: false while .fullScreen or in transition) expected true, got false
```

(The harness prints a per-case `PASS <name>` line even when a case's expects FAILED — only `fail()` aborts — so adjudication is from the TOTAL failure count + the verbatim FAIL lines above, per the house runner rule. The 2892-vs-2893 check delta vs the green run is the guard-ordering assertion inside `geometryReframeIsGuardedAgainstFullScreenState`, which is skipped pre-fix because the `geometryReframeGuard` string is absent — expected, not a discrepancy.) The throwaway revert was NEVER committed — the two files were restored from `49fd456` (`git checkout 49fd456 -- ...`), `git status` clean afterwards, tree byte-identical to the branch head.

**GREEN verified by the integrator at the clean branch head:** `cd remote-windows-client && swift build` → `Build complete!` exit 0; `swift run RemoteWindowsAppTests` → exit 0, **`TOTAL: 2893 checks across 26 suites, 0 failure(s)`** — all 6 P5 cases PASS (4 source-shape discriminators + 2 behavioral contract guards). (`swift test` reports "no tests found" under the CLT — the pre-existing package structure, no XCTest target; the house runner is `swift run RemoteWindowsAppTests`. The "26 suites" literal in the TOTAL line is a pre-existing stale hardcoded string — cosmetic, not a count of registered suites.)

**NOT RUN (honest, never as passed):** the real NSWindow fullscreen enter/exit transition (requires a live GUI session — deferred to live E2E; the headless CLT machine has no display); on-device visual confirmation of the restored titlebar/frame + traffic lights in AX + button reading "Full Screen" + window movable/closeable (E2E 8c/9a/9b unblock — deferred to live E2E); Win32/host CMake targets (do not compile on macOS — n/a to this client-only change, host tree byte-untouched so no host suite re-run needed). The app artifact in `dist/` was NOT repackaged (a later packaging/deploy task does that).

**PC UNTOUCHED:** Mac-side git + portable suite only — no Windows PC contact, no deploy, no GUI run, no input injection; the live host (PID 8504) is irrelevant to this merge and was not touched.

**House-rule checks:** Conventional Commits (`test`/`fix` on the branch + this `docs(client)`); no secrets; no user-facing text added (no L10n edit needed); client `docs/STATUS.md` updated in the same integration (this record); the FIX child did not merge its own work (a separate INTEGRATION child reviewed, re-confirmed RED via the throwaway compiling partial revert, verified GREEN, FF-merged, pushed); the throwaway RED state was never committed; branch left on origin, not deleted; no history rewrite, no force-push. Tree left clean. Every 40-hex SHA in this record verified with `git rev-parse --verify <sha>^{commit}` and derived programmatically (SHA-sweep discipline); `origin/main == 49fd456d0989036daeac0d74e8c09e8615aa331b` verified via `git ls-remote origin main` after the merge push.

## GUI-E2E-CUA-DRIVER-2026-12-15 — REAL macOS CLIENT APP DRIVEN END-TO-END VIA cua_driver (BACKGROUND-only through the driver's own virtual cursor; NO harness, NO user involvement): CORE PATH PASS — pair → catalog → Calculator launch → auto-presented video surface → rendered frame → client fps integration; GUI input round-trip NOT RUN (cua_driver background-delivery limitation on the AX-less video surface — input forwarding is proven at protocol level by the GE-3 harness, 141/141) (2026-12-15)

**GATE RESULT: CORE GUI E2E PATH PASS.** This is the first E2E driven through the REAL production macOS Client app rather than the headless harness: the packaged bundle was rebuilt from main, launched, PAIRED, a remote app was LAUNCHED from the catalog, and its video was RENDERED in an auto-presented surface — every step operated by cua_driver using ONLY its own virtual cursor in BACKGROUND delivery (no foreground, no window raising, no user-GUI disturbance, no harness). The input round-trip (clicking the remote Calculator through the video surface) could not be registered and is recorded as NOT RUN — a cua_driver background synthetic-event delivery limitation on the AX-less video surface, NOT a product defect (see "Input round-trip"). Nothing unrun is reported as passed.

**Setup (all verified before the run).** Windows Host: DESKTOP-PC (192.168.100.139), production PID 10796, image `C:\rwh\build\rwh-host.exe` sha256 `F4F7C553DF54B11F6E84D02B53D892F451E0EA54EC9DD20FC4E679CB39A468AA` — UNCHANGED, NOT restarted/rebuilt/redeployed (binding rule). macOS Client: `dist/RemoteWindows.app` rebuilt from main `7063790b6b84e7e2faa35830138a5d930ee6a262` via `tools/package_app.sh` (STATUS package_ok); bundled exe `Contents/MacOS/RemoteWindowsApp` sha256 `80f6c5a6dd4f3205bc878d5abce2dee3c6b1107c805e1b357ecbbb0c71b2bef8` (re-verified post-run); launched as pid 28505 (alive + verified post-run, no crash dumps); main window_id 1389, auto-presented video surface window_id 1861. Driving: cua_driver session hermes-29ad7c7da667, BACKGROUND delivery throughout. The user's own windows (Safari pid 24903, Alacritty) were NEVER targeted.

**Pairing — PASS via GUI.** Connect → "Pairing" state; a fresh 6-digit code minted just-in-time over SSH (`rwh-host.exe --get-pairing-code`, localhost named pipe; value [REDACTED], single-use, NEVER written/printed to any file/repo/log); entered via cua_driver `set_value` on the pairing AXTextField (the ONLY text-entry path that works in background — `type` fails `no_focused_text_input`, AXPress returns -25206) + AXPress "Enter code". Result verified on-screen: "Connection: Paired", "Host: DESKTOP-PC", "Video channel: Open". (One earlier submit hit "Rejected: Pairing code expired" — the 300 s TTL; re-minted + resubmitted in the same breath, per the mint-and-enter-same-breath rule.)

**Catalog — PASS.** "105 applications available"; the catalog table + Launch control rendered. Rows were located by element-targeted BACKGROUND pixel-wheel scroll (`set_value` on the search field does NOT fire the live filter — `controlTextDidChange` is the only filter path — so filtering was not used). The Calculator row was committed via a cua_driver BACKGROUND coordinate click (window-local screenshot pixels) — a solid-blue selection highlight was confirmed on-screen.

**Launch — PASS via GUI.** Selecting the row enabled the Launch button (`launchControlsEnabled = client.state == .paired && hostHello.capabilities.contains(.launch)`; the LIVE host's `SessionAuth::helloReply()` advertises LAUNCH; `AppEntry.available` defaults true — the gate was verified sound, NOT a host-capability defect). The Launch click was delivered by the driver via AX hit-test + press (route `accessibility`) → the Host launched Calculator + announced its window → the client AUTO-PRESENTED a VideoSurfaceView (window_id 1861) — exactly the `handleWindowAnnounce` → auto-present path (AppController.swift ~:2208).

**Video render — PASS (UWP initial grab; expected behavior).** The auto-presented surface (window_id 1861, 683x562) RENDERED the remote Calculator's full UI — title bar, "Standard" mode heading, right-aligned display field, memory row (MC/MR/M+/M−/MS), and the button grid (%/CE/C/⌫, 1/x/x²/²√x/÷, 7/8/9/×). This is the UWP initial-composite grab — CONSISTENT with the GE-3 harness's "Calculator decoded=1 initial grab, a2d=101ms"; UWP does not stream continuously when static (known XAML-composition behavior, NOT a defect — standing house rule: do not re-chase UWP continuous streaming). Client fps integration CONFIRMED: the Frame Rate section tracks "Window: Calculator" and reports "Target 60 fps · Host 0.0 fps · Decode 0.0 fps · Queue 0 · Latency 106 ms · auto on" — the client knows the Calculator window + manages its frame rate (Host/Decode 0.0 fps = static UWP after the initial grab, expected; the surface holds the rendered frame).

**Input round-trip — NOT RUN (cua_driver background-delivery limitation; NOT a product defect).** Two cua_driver BACKGROUND clicks on the video surface — digit "7" (bottom-clipped row) and the fully-visible "1/x" (which from a display of "0" would produce an unmistakable "Cannot divide by zero") — did NOT change the Calculator's display (stayed "0" across re-captures; the driver reported each as `effect: unverifiable`, route `synthetic_events`). ROOT CAUSE: the video surface is a CAMetalLayer view with ZERO accessibility elements, so cua_driver cannot AX-hit-test/press it (unlike the Launch button, which pressed via the `accessibility` route) and falls back to a raw background CGEvent — which the driver itself flags as possibly unreceived ("the hardware pointer was not moved, so apps that read the pointer position may not receive it at the target"). The raw CGEvent did not reach `RemoteInputCaptureView.mouseDown`. This is NOT a product defect: `RemoteInputCaptureView` (the surface's content view) is correctly coded to forward input from a NON-key video window — `acceptsFirstResponder`=true (:86), `acceptsFirstMouse(for:)`=true (:91, with the comment "A click on a NON-key video window is routed too: the Host brings the target window to the foreground on every routed event, so the first click both focuses and acts"), an `.activeAlways` tracking area (:104), and `mouseDown`→`emitMouse`→`onInput`→Host (:136-146). The input path is independently PROVEN at protocol level by the GE-3 harness gate (141/141 INPUT_SENT exact 1:1 match). GUI-level remote input therefore remains unverifiable through cua_driver BACKGROUND delivery on an AX-less surface; `delivery_mode:"foreground"` is FORBIDDEN by the user's binding no-GUI-disturbance rule and was NOT used.

**Staged verdicts.** pairing PASS (GUI: set_value + AXPress; Paired / DESKTOP-PC / Video Open). catalog PASS (105 entries; row selected via background coordinate click). launch PASS (GUI click → Host launch → window announce → auto-presented surface window_id 1861). render PASS (UWP initial-grab frame of the remote Calculator rendered; sparse stream = expected). client_fps_integration PASS (Window: Calculator tracked; Target 60 fps, auto on, latency 106 ms). input_roundtrip NOT RUN (cua_driver background limitation on the AX-less video surface; protocol-level forwarding proven by GE-3 141/141). close_app / relaunch / dpi_flipflop / stability: NOT RUN in this GUI pass (covered by the GE-3 harness gate `7063790`).

**Cleanup + leave-good.** The PC was left ON — NO power actions. The production host PID 10796 + image `F4F7C553...` + the `WindowsHost` autostart task are UNTOUCHED (no restart/redeploy/rebuild). The macOS Client is left RUNNING + PAIRED (pid 28505, verified alive post-run, no crash dumps). ALL input was BACKGROUND-only through the driver's own virtual cursor — no foreground delivery, no `bring_to_front`, no `focus_app(raise_window)`, no user-GUI disturbance; the user's Safari/Alacritty windows were never touched. NO secrets: the pairing code was minted, used once, and [REDACTED] (never written to any file/repo/log/report). NO window titles/contents logged beyond the launched app's own identity + its standard Calculator UI. The Sleep/Shut Down power buttons + the Frame Rate steppers were NEVER actuated. `host.log` was NOT read in this pass (no host-side change). Docs-only change (this record).

**House-rule checks:** docs-only Conventional Commit `docs(client)`; honest verdicts — the GUI input round-trip is recorded as NOT RUN (cua_driver harness limitation), NEVER as PASS; no secrets; no user window titles/contents; Win32/PC targets NOT RUN on macOS (house rule) — the host ran on the PC under test, as intended for a live E2E; the cited 40-hex main SHA verified with `git rev-parse --verify` and the client exe + host image 64-hex hashes verified against on-disk / Get-FileHash output (SHA-sweep discipline).

## LIVE-GATE-FULL-E2E-GE-3-2026-12-15 — COMPREHENSIVE FULL E2E BATTERY (decode ENABLED, GE-2 phase surface): functional stages ALL PASS — decode headline AT/ABOVE DECODED-GE-2 baseline, close-classic gate CONCLUSIVE for the first time; stability FAIL (capture.scanner_dead x2 under multi-app load, self-recovered, NO crash/wedge) (2026-12-15)

**GATE RESULT: FAIL — stability criterion only.** Every functional stage PASSED (pairing, catalog, multi-app launch, decode, encode, delivery, input forwarding, DPI flip-flop, close_app packaged + classic, relaunch). The decode headline is AT/ABOVE the DECODED-GE-2 baseline: charmap (classic) decoded=9198 continuously (fps readings 53.5-59.0 after a 3.5 ramp, mean-nonzero 50.6, ZERO zero-fps readings, errors=0, dropped=0, queueDepth=0 at every snapshot, a2d 1-2ms); Notepad (packaged) decoded=12619 (mean-nonzero 44.2 fps, 34-59.5 sustained, errors=0); Calculator (UWP) sparse as expected (decoded=1 initial grab, a2d=101ms); FIRST_DECODE 101/13/2ms — NO 14-21 s HW warmup anywhere. close_app CLASSIC is CONCLUSIVE for the first time: ok=1 @234ms with session_source=window_announce + session_id=ab91277a-648e-4477-a28b-b598ee93b635 (!= none) + app_status_closed=1 — the stale-session harness artifact that left the last two gates INCONCLUSIVE is FIXED and proven. close_app PACKAGED ok=1 @3037ms (session_source=window_announce, session=c3a261f6-bb68-4b28-b4af-93e979ef5c80). Relaunch on the SAME host PID worked (RELAUNCH_OK frames=1 decoded=1). **THE FAILURE:** capture.scanner_dead WARN fired TWICE (08:40:04Z last_scan_seq=2040 stale_ms=60225; 08:42:00Z last_scan_seq=2121 stale_ms=60207) and scanner_liveness heartbeats were NOT continuous (gaps 08:39:02->08:41:00 and 08:41:00->08:46:17; scanner queue hit the 256 cap with dropped climbing 539->10210) under multi-app load + DPI flip-flop. MITIGATION: the scanner SELF-RECOVERED both times (heartbeats resumed 08:46:34 onward at 30 s cadence through 08:48:35+), NO crash (zero rwh-host.exe.*.dmp), NO permanent wedge (all functional events arrived; charmap streamed continuously THROUGH the second stall; media_stats never froze — frames_stored climbed 6447->21821), memory stable (WS 101MB pre -> 163MB during -> 48-56MB post-cleanup; peak WS 282MB; handles 653->1025; threads 45->87 — no 1.6GB balloon signature). ZERO functional impact observed, but the phase-14 criteria ("heartbeat CONTINUOUS, NO capture.scanner_dead") are explicit and were violated — recorded honestly, not masked. Follow-up: triage scanner queue saturation (queued=256 cap, dropped=10210) under 3-app + DPI-flip load; note window_remove=0 in BOTH CLOSE_APP_OBSERVE windows may be scanner-drop-related (teardown confirmed host-side instead: window_released 08:46:19/08:46:21 + app_status_closed=1 for charmap + launch.session activation_pid=13144 for the relaunch).

**Prechecks + harness alignment (all verified before launch).** Mac repo main = `680383b3cc043008fbfea185c49d8881cc7dcd46` (clean, on main; contains the P0+P1 decode fixes + the rebuilt harness's P1 alignment). Aligned E2E harness at `~/.hermes/cache/scratch/rwh-e2e-harness` (SCRATCH-ONLY, NOT repo-tracked; binary `.build/debug/RWHE2EHarness-product` present, 2697552 bytes, built 11:34 local; swift build GREEN per handoff; byte-identical RemoteWindowsCore copy per handoff, 44 files, diff -rq EMPTY). Production host VERIFIED running, NOT restarted/rebuilt (binding rule): PID 10796, start 12/15/2026 11:16:57 local, image `C:\rwh\build\rwh-host.exe` sha256 `F4F7C553DF54B11F6E84D02B53D892F451E0EA54EC9DD20FC4E679CB39A468AA` (Get-FileHash verified pre- AND post-run — identical), listeners TCP 47987/47988 LISTENING on 10796, scheduled task `WindowsHost` Status=Running, exactly ONE rwh-host process throughout. Pre-run test-app hygiene: ZERO stale notepad/charmap/CalculatorApp processes (NO_STALE_TEST_APPS); zero rwh-host crash dumps pre-run. Pairing: fresh code minted over SSH (`rwh-host.exe --get-pairing-code`, localhost pipe, 6-digit format-checked on the Mac side, value NEVER printed/written) and passed to the harness ONLY via the `RWH_PAIRING_CODE` env var — [REDACTED], single-use. No power actions; no host disturbance; no scratch schtasks/probes created on the PC.

**Run.** Harness launched against 192.168.100.139 with decode ENABLED (no `--no-decode`), `--snapshot-every 10 --extra-observe 90`, NO `--smoke`. Paired t=253ms (host session.pairing accepted=true 08:37:19Z); catalog entries=105 revision=105 with all three apps matched (Calculator `app-887e15b0dbc5d2a6` packaged; Notepad `app-6e46d62681892514` packaged; charmap `app-58fe1de16f6f4f31` win32_shortcut, catalog display_name = the shortcut description text "Selects special characters and copies them to your document." — matched via the 'character' needle as expected); media channel open t=271ms, closed_reason=null at every point. Run completed in 394.53s, all 15 phases status=ok. Apps: Calculator (packaged/UWP, window `6017e273-89c7-4ea3-80e1-d474323f4d35`, 1024x800), Notepad (packaged, window `2dc6a34f-a022-42b9-8b6d-3d9ae5041350`, 1280x665), Character Map (win32_shortcut/classic, window `afdbbed2-606c-47ee-9117-823daf5aa256`, 490x425), plus a hidden 7x7 dialog window `5f86bc74-cbe3-484c-94d3-8b5e2346bb10` (non-target; encoder negotiate_failed C00D36B4 — the known tiny/odd-geometry class, autostart honestly failed, not a target defect). windows_announced=7 (incl. dedupes + the hidden dialog).

**(a) DECODE THROUGHPUT — THE HEADLINE, AT/ABOVE BASELINE.** Charmap (the classic continuous-stream target): decoded=9198, ticks=9198, presentations=9198, keyframes=154, dropped=0, errors=0, awaiting=0, last_a2d=1ms; SNAPSHOT fps readings 3.5 (first, ramp) then 53.5/55.0/55.5/57.0/57.0/57.5/59.0 — mean-nonzero 50.6, ZERO zero-fps readings, NO multi-second stalls, queueDepth=0 at EVERY snapshot. Notepad (packaged — streamed CONTINUOUSLY here, better than the sparse expectation: the packaged Notepad on this host is Win32-composited, so WGC cadence works for it): decoded=12619, keyframes=421, dropped=0, errors=0, last_a2d=2ms; fps 34.0-59.5 sustained (mean-nonzero 44.2), ZERO zero-fps readings, queueDepth=0. Calculator (UWP/packaged): SPARSE as expected — decoded=1 (the initial-grab frame), keyframes=1, FIRST_DECODE a2d=101ms, SINK_FIRST_FRAME t=2650ms; the XAML-composition limitation applies, NOT a regression. **Decode errors=0 for ALL windows for the ENTIRE run** — NO 0->7->35->92 staircase. **First-decode ~100ms-class everywhere** (calc 101ms / notepad 13ms / charmap 2ms) — NO 14-21 s HW warmup (the software-decode default works). **Main-thread RESPONSIVE throughout**: SNAPSHOT EV lines every 10 s + INPUT_SENT lines continuous across all 394 s (the P0 off-main property holds). Run-wide accounting exact: charmap ticks=decoded=presentations=9198; notepad ticks=decoded=presentations=12619 (every decrypted frame decoded/presented, zero dropped, zero errors).

**(b) CAPTURE / ENCODE / DELIVERY.** Capture liveness proven via ALTERNATE evidence — the host-side `[wgc]` stderr census is NOT RUN for this instance (the production host PID 10796 was started by the `WindowsHost` scheduled task executing `C:\rwh\build\rwh-host.exe` DIRECTLY with NO stderr redirect; the diag\host-stderr-*.log files are from the 12/14 gate3 instance; restarting the host to capture stderr is FORBIDDEN by the binding rule). Client-side WGC_CENSUS EV: windows=7 with per-window role/visible/geometry/label detail. Host-side: capture.share_ok + capture.encoder_selected encoder="H264 Encoder MFT" for all THREE target windows (calc 08:37:52Z, notepad 08:39:04Z, charmap 08:41:00Z); capture.encoded_error = NONE for the entire day. Encode-stage observation (non-target windows, recorded not failed): capture.encoder_start_failed x4 today — zero_geometry on pre-existing sweep windows `4a992e64` (08:37:20Z), `b0667c14` + `507c145f` (08:41:00Z), and negotiate_failed C00D36B4/C00D3702 on the hidden 7x7 dialog `5f86bc74` (the known odd/tiny-geometry invalid-media-type class). Delivery: media.media_stats healthy wire — frames_stored 6447->21821 with packets_sent tracking 1:1 (6446->21820), obsolete_drops=0, drops_delta=0 throughout, delivered_fps 44-88 during the charmap period, streams=3. Client DELIVERY_TICKS match the host packets delta: charmap delta_20s=1117 (~56/s) + notepad delta_20s=718 (~36/s) + calc delta_20s=0 (sparse, ticks_total=1) — client ticks ~= host packets delta = healthy wire, no delivery starvation.

**(c) INPUT.** Forwarding PROVEN: 141 INPUT_SENT events (47 batches, vk=51 key down/up) client-side; host logged EXACTLY 141 session.input events (51 calc + 45 notepad + 45 charmap, route=injected, state=paired) — exact 1:1 match. Mapping NOT RUN: the headless harness cannot verify an observable remote effect (no pixel capture); per the skill rule, mapping is NEVER reported from a no-effect drive.

**(d) DPI FLIP-FLOP.** DPI_FLIP_RESULT pass=1 channel_survived=1 resize_acked=2 decoded_before=10259 decoded_after=11324 window=`2dc6a34f` (the Notepad window): the deterministic resize_request down (RESIZE_ACK ok=1 actual 960x498) + restore (RESIZE_ACK ok=1 actual 1280x665) both acked; decode CONTINUED across the flip (10259->11324); the channel survived (close_reason=null). NOTE: reannounces=0 — a FLIP_REANNOUNCE_TIMEOUT step=1 EV was recorded at t=345488 (no forced re-announce arrived within the step budget), but the phase's own pass criteria (channel survived + resize ack + decode continuity) were ALL met -> pass=1. No spontaneous host DPI re-announces were recorded this run (unlike the DECODED-GE-2 baseline where the host emitted its own re-announces), so the awaitingKeyframe reclassification path was NOT exercised this run (awaiting=0 everywhere vs the baseline's awaitingKeyframe=32) — recorded as an observation, not a fail.

**(e) CLOSE_APP PACKAGED + CLASSIC — THE CLASSIC GATE IS CONCLUSIVE.** Packaged (Calculator): CLOSE_APP_SEND session_source=window_announce session_id=c3a261f6-bb68-4b28-b4af-93e979ef5c80 (!= none) -> CLOSE_APP_RESULT ok=1 elapsed=3037ms (within the 2.5-4.5 s band; the pre-fix signature was close_refused @~320ms); host session.close_app state=ok 08:43:23Z. CLOSE_APP_OBSERVE app_status_closed=0 window_remove=0 within the 20 s window (the packaged-app APP_STATUS/window_remove lag noted in the handoff; teardown confirmed instead via host window_released 08:46:19Z session_gone + the relaunch's launch.session activation_pid=13144). **Classic (charmap) — CONCLUSIVE FOR THE FIRST TIME:** CLOSE_APP_SEND session_source=window_announce session_id=ab91277a-648e-4477-a28b-b598ee93b635 (!= none) -> CLOSE_APP_RESULT ok=1 elapsed=234ms; host session.close_app state=ok 08:43:43Z; CLOSE_APP_OBSERVE app_status_closed=1 (the APP_STATUS closed event ARRIVED — primary teardown evidence) window_remove=0; host window_released afdbbed2 08:46:21Z. The stale-session harness artifact (close sent with a dead session id from an earlier app-status entry -> correct not_found -> INCONCLUSIVE) is FIXED: the harness now targets the LIVE window_announce session, and the gate adjudicates CONCLUSIVE PASS. (234ms is an ok=1, NOT the ~300-400ms close_refused exit-wait false-negative signature — charmap is a classic app that exits promptly on WM_CLOSE.)

**(f) RELAUNCH.** RELAUNCH_OK on the SAME host PID 10796 (NO restart): RELAUNCH_ANNOUNCED window=`6017e273` 1024x800 + frames=1 decoded=1 first_frame_ms=2650; host session.launch app-887e state=started 08:43:43Z + launch.session activation_pid=13144 08:46:17Z. Observation: the relaunched window re-announced with the SAME window_id as the pre-close Calculator window, and the host logged NO window_remove for it between close_app ok and relaunch — the old window record evidently persisted (the packaged close's window_remove never reached the client within the observation window); recorded alongside the window_remove=0 observation in (e), plausibly scanner-drop-related (see stability).

**(g) STABILITY — THE FAIL.** NO crashes: zero rwh-host.exe.*.dmp in CrashDumps (pre- and post-run). NO permanent wedge: the scanner SELF-RECOVERED from both stalls; all functional events arrived; media_stats never froze. Memory stable: WS 101MB pre-run -> 163MB during -> 48-56MB post-cleanup (peak WS 282MB); handles 653 -> 1025; threads 45 -> 87; private commit 524MB sampled POST-run only (no pre-run private baseline — minor gap). NO [wgc] join_timeout verifiable (no stderr capture — see (b)). **THE VIOLATIONS:** (1) capture.scanner_dead WARN x2 — verbatim `2026-12-15T08:40:04Z WARN event="capture.scanner_dead" last_scan_seq="2040" stale_ms="60225"` and `2026-12-15T08:42:00Z WARN event="capture.scanner_dead" last_scan_seq="2121" stale_ms="60207"`; (2) scanner_liveness heartbeats NOT continuous — cadence 08:38:02/08:38:32/08:39:02 (scan_seq 1875/1875/1882), GAP to 08:41:00 (scan_seq 2091/2121, queued=256 dropped=539), GAP to 08:46:17 (scan_seq 2128, queued=256 dropped=10210, an 11-line burst flush), then resumed 08:46:34/08:47:04/08:47:34/08:48:04/08:48:35 (scan_seq 2175, dropped=10268) at a clean 30 s cadence. The scanner queue saturated (queued=256 = the cap) with ~9671 events dropped between 08:41 and 08:46, under 3-app load + DPI flip-flop + 141 input events. scanner_dead has NEVER been recorded in STATUS.md before (grep-verified) — this is a NEW observation on the F4F7C553 image under full multi-app battery load; the DECODED-GE-2 baseline record did not document scanner health, so no baseline comparison is possible. Per the skill's cure metric (heartbeat continuity through launch burst + close + relaunch), the heartbeat STOPPED twice = transient hook-thread stalls; they recovered, but the phase-14 criteria are explicit -> stability FAIL, overall gate FAIL (stability-scoped).

**STAGED VERDICTS.** pairing PASS (paired t=253ms, host accepted=true). catalog PASS (105 entries rev 105, all 3 matched incl. charmap via the 'character' needle). launch PASS (3x session.launch state=started + window.announced with surface_kind=top_level visible=true width/height for all targets). capture PASS-via-alternate (client decode continuous on all 3 targets + host share_ok/encoder_selected; the [wgc] stderr census itself NOT RUN — no redirect on PID 10796, host not restartable per the binding rule). encode PASS (H264 Encoder MFT on all 3 targets, encoded_error=NONE; zero_geometry/negotiate warnings confined to NON-target windows). delivery PASS (packets 1:1 with frames_stored, obsolete_drops=0, client ticks ~= host packets delta). render NOT RUN (headless harness — no pixel capture; SINK_FIRST_FRAME events calc/notepad/charmap are the alternate presentation evidence). input: forwarding PASS (141/141 exact) / mapping NOT RUN (no observable remote effect in a headless harness). close_app packaged PASS (ok=1 @3037ms, session_source=window_announce) / close_app classic PASS CONCLUSIVE (ok=1 @234ms, session_source=window_announce, session!=none, app_status_closed=1). relaunch PASS (same host PID, decoded=1). dpi_flipflop PASS (pass=1, channel survived, resize_acked=2, decode 10259->11324 across the flip; reannounces=0 noted). stability FAIL (scanner_dead x2 + heartbeat gaps under load; self-recovered; no crash; no permanent wedge; memory stable).

**COMPARE-TO-BASELINE (LIVE-GATE-DECODED-GE-2-2026-12-14, record `160cdc5c9ddf6a7b7e5c1881e803c72e45735996`).** Notepad: baseline 37.7 fps mean (16.5-46.5, zero zero-fps readings) -> this run mean-nonzero 44.2 fps (34-59.5 sustained, zero zero-fps readings) = AT/ABOVE baseline. Charmap: baseline decoded=10989 @56.6 fps -> this run decoded=9198, mean-nonzero 50.6 fps (53.5-59.0 sustained after ramp) = COMPARABLE (the decoded count differs with observation/close timing; the fps and continuity match). Decode errors: baseline 0 -> this run 0 (all windows). First decode: baseline ~100ms -> this run 101/13/2ms = MATCH. a2d: baseline 1-4ms -> this run 1-2ms = MATCH. close_app packaged: baseline ok=1 @3833ms -> this run ok=1 @3037ms = MATCH/IMPROVED. close_app classic: baseline INCONCLUSIVE (stale session) -> this run CONCLUSIVE PASS (ok=1 @234ms, session_source=window_announce, app_status_closed=1) = IMPROVED (the harness session-tracking fix proven live). awaitingKeyframe: baseline 32 -> this run 0 (no re-announces occurred this run — the reclassification path was not exercised; observation, not a regression). NEW finding with no baseline counterpart: scanner_dead x2 (the baseline record did not document scanner health).

**Cleanup + leave-good.** The PC was left ON — NO power actions. The production host PID 10796 + the `WindowsHost` autostart task + the verified image `F4F7C553...` are UNTOUCHED (no restart/redeploy/rebuild; Get-FileHash post-run identical to pre-run; exactly ONE process; listeners 47987/47988 intact). Test-app hygiene BETWEEN rounds (sanctioned): graceful `taskkill /PID` was REFUSED for both harness-launched test apps (notepad pid=1372, CalculatorApp pid=13144 — "can only be terminated forcefully", the tray-app-style refusal), so the sanctioned `/F` was used for OUR test apps ONLY (precheck had confirmed ZERO stale test apps before the run, so both were unambiguously harness-launched); ALL_TEST_APPS_GONE verified post-kill. rwh-host / the macOS client / cua-driver / system processes were NEVER touched. NO scratch schtasks/probes created on the PC; CrashDumps untouched; no debugger attached; nothing installed. The aligned harness remains in place at `~/.hermes/cache/scratch/rwh-e2e-harness` (NOT committed — scratch-only by design). The Mac repo: docs-only change (this record). host.log read ONLY via Get-Content -Tail / Select-String throughout.

**House-rule checks:** docs-only Conventional Commit `docs(client)`; every 40-hex SHA in this record verified with `git rev-parse --verify` and the 64-hex image hash verified against the PC's Get-FileHash output (SHA-sweep discipline); no secrets (the pairing code was minted, format-checked, passed via env, and NEVER written to any file/repo/log/report — [REDACTED]); no window titles (registry-UUID window_ids only); no window contents/typed text; honest FAIL framing — the stability criterion violation is recorded as FAIL, never masked as PASS, and missing evidence ([wgc] census, render pixels, input mapping, pre-run private commit) is reported as NOT RUN. Win32/PC targets: NOT RUN on macOS (house rule) — the host ran on the PC under test, as intended for a live gate.

## E2E-FULL-VALIDATION-2026-12-15 — BLOCKED AT PRECHECKS: Windows Host DOWN after today's power-on (autostart exit 0xC000013A) + scratch harness PRUNED — full battery NOT RUN (2026-12-15)

**GATE RESULT: BLOCKED — the comprehensive full-E2E validation (decode ENABLED, full gate surface) could NOT run. Two independent ENVIRONMENTAL blockers were found in Phase 0/1 prechecks; neither is a code defect. Per the task's binding stop rule ("if it is actually down, STOP and report — do not redeploy without need"), NO restart/redeploy was attempted and NO gate was adjudicated. Every stage verdict: NOT RUN. Nothing unrun is reported as passed.**

**Blocker 1 — the production Windows Host is DOWN (environmental).** Read-only SSH evidence timeline: the PC was shut down by the user YESTERDAY 2026-12-14 16:30 local (System log event 1074: StartMenuExperienceHost.exe initiated "Power Action Shutdown Off"; 6006 event-log-stopped 16:30:01; 109 kernel-power shutdown transition 16:30:06) and was POWERED ON TODAY 2026-12-15 10:50:06 local (event 12 Kernel-General "operating system started"; 6005 event-log-started 10:50:21; no 6008 dirty-shutdown, no 41). The `WindowsHost` ONLOGON autostart task (LogonType Interactive; Task To Run `C:\rwh\build\rwh-host.exe`) FIRED at 10:50:22 and the host STARTED CLEANLY — startup block at 07:50:28Z: `catalog.ready entries="105" revision="105" duration_ms="3885"`, `host.pairing_epoch`, `host.start addr="0.0.0.0" port="47987"`, `host.pairing_code_pipe`, `host.media_start port="47988"`, `tray.icon` (session-1 proof) — EXACTLY ONE instance (host.start/tray.icon counts = 1; no double-fire). It logged the startup window sweep until **07:50:58Z** (last line: `capture.gate_rejected ... reason="session_empty"` — benign startup noise) and then went SILENT. State at 11:09 local: **0 rwh-host processes** (Get-Process + name-wildcard scan), **0 listeners on 47987/47988**, task `WindowsHost` Status=Ready but **Last Result = -1073741510 = 0xC000013A (STATUS_CONTROL_C_EXIT)** — the process was terminated by a console-control event ~36 s after startup, NOT a crash: **no `rwh-host.exe.*.dmp`** in CrashDumps (newest dumps are stale `CalculatorApp.exe` dumps from Dec 13-14, untouched) and **no WER/Application Error events** in the last hour. The exit cause is not determinable from read-only evidence (a console-window close / session event are candidate mechanisms — NOT theorized further; do not re-investigate without new evidence). **The image on disk is CURRENT and verified**: `C:\rwh\build\rwh-host.exe` sha256 = `F4F7C553DF54B11F6E84D02B53D892F451E0EA54EC9DD20FC4E679CB39A468AA` (Get-FileHash — matches the handoff image exactly; the stable-path copy `C:\rwh\rwh-host.exe` is absent and the task runs the build path). The handoff's "PID 10284" predates yesterday's 16:30 shutdown — the handed-off state was already stale at dispatch. **Recovery (NOT performed — parent/user decision): `schtasks /Run /TN WindowsHost` restores the verified image in the active console session (qwinsta: console session 1, Ninzalo, Active); re-verify PID + image sha256 + listeners 47987/47988 before any gate.**

**Blocker 2 — the scratch E2E harness was PRUNED from scratch (environmental).** `~/.hermes/cache/scratch/rwh-e2e-harness` (SCRATCH-ONLY, never repo-tracked) NO LONGER EXISTS — the scratch cache prunes entries idle >24 h; the harness was last used for LIVE-GATE-DECODED-GE-2-2026-12-14 (~27 h before this run's 11:00-local prechecks). Filesystem + delegation-log search found no surviving copy. Phase 0 (re-sync the copied production sources + byte-identity verification + the stale-applicationSessionID session-tracking fix) was therefore IMPOSSIBLE as specified, and Phase 2 could not have run even with a healthy host. **The harness needs a FULL REBUILD before the next full-E2E cycle**: Package.swift + Sources/RWHE2EHarness/main.swift (the DECODED-GE-2 harness shape: catalog / multi-app launch / video-decode / UWP initial-grab / [wgc] census / encode / delivery / input / DPI flip-flop / close-packaged / close-classic / relaunch phases, EV-lines + final JSON) + a FRESH copy of the production `RemoteWindowsCore` tree from main `160cdc5c9ddf6a7b7e5c1881e803c72e45735996` (per-file byte-identity diff) + the session-tracking fix (close_app must target the LIVE session id of the window being closed — the artifact that left Gate-3a classic-close INCONCLUSIVE on the last two gates).

**Staged verdicts — ALL NOT RUN (blocked at prechecks; no stage adjudicated).** pairing NOT RUN / capture NOT RUN / encode NOT RUN / delivery NOT RUN / render NOT RUN / input (forwarding + mapping) NOT RUN / close_app packaged NOT RUN / close_app classic NOT RUN / relaunch NOT RUN / resize NOT RUN / stability (crash/wedge/memory) NOT RUN (the host is not running; no stability data collected). **COMPARE-TO-BASELINE:** N/A — LIVE-GATE-DECODED-GE-2-2026-12-14 (Notepad 37.7 fps mean 16.5-46.5, charmap decoded=10989 @56.6 fps, decode errors=0, awaitingKeyframe=32, first decode ~100ms, close_app packaged ok=1 @3833ms) STANDS as the latest verified live state; nothing in this cycle supersedes or regresses it (no code ran on either side).

**Cleanup + leave-good.** The PC was left ON — NO power actions (today's 10:50 power-on was the user's, ~10 min before this task; this task performed NONE). The production autostart task `WindowsHost` + the verified image at `C:\rwh\build\rwh-host.exe` are UNTOUCHED (no restart/redeploy/rebuild, per the binding stop rule). NO processes killed, NO files created/deleted on the PC, CrashDumps untouched, no pairing code minted (no host session exists — no secret surface at all). All PC access was read-only (Get-Process / Get-NetTCPConnection / Get-FileHash / Get-Content -Tail / Get-WinEvent / schtasks /Query / qwinsta). The Mac repo: docs-only change (this record) at main `160cdc5c9ddf6a7b7e5c1881e803c72e45735996`; no code, no protocol drift. The harness remains ABSENT (pruned) — nothing to leave in place.

**House-rule checks:** docs-only Conventional Commit `docs(client)`; every 40-hex SHA in this record verified with `git rev-parse --verify` and the 64-hex image hash verified against the PC's Get-FileHash output (SHA-sweep discipline); no secrets; no window titles; honest BLOCKED framing — missing evidence is reported as NOT RUN, never as PASS. Win32/PC targets: NOT RUN on macOS (house rule) — moot this cycle (blocked).

## LIVE-GATE-DECODED-GE-2-2026-12-14 — P1 DECODE-THROUGHPUT LIVE GATE: PASS — fps RECOVERED, charmap starvation GONE, error staircase GONE (2026-12-14)

**GATE RESULT: PASS — the merged P1 fix (FIX-DECODE-THROUGHPUT-P1, MERGED (FF) @ `376a65aef0e0616ed9d2c5dcf4140463f2b6a6fb`, main `55bc9483cab72d2c86e41279776acc2cbcd2a97a`) RECOVERS decode throughput on the live pair, ENDING the user-reported "decode framerate collapse to 0.5-2.5 fps" + latency complaint at the measurement level.** Versus the prior baseline gate LIVE-GATE-DECODED-GE-1-2026-12-14 (record commit `9013c67271d074f57fa16a4c3baf43ee02e617df`): Notepad ~8.6 fps sustained with ~30 s stall windows -> **37.7 fps mean (16.5-46.5 range, ZERO zero-fps readings, no multi-second stalls)**; charmap STARVED (7576 frame_ticks + 127 keyframes arrived, decoded=0) -> **decoded=10989 = every decrypted tick decoded, 56.6 fps mean**; Notepad decode-error staircase 0->7->35->92 -> **errors=0 for the entire run**, with **awaitingKeyframe=32** absorbing the post-re-announce pre-keyframe frames instead (the P1 reclassification working as designed).

**Prechecks + harness alignment (all verified before launch).** Mac repo main = `55bc9483cab72d2c86e41279776acc2cbcd2a97a` == origin/main (fetch + rev-parse + ls-remote), clean tree. Aligned E2E harness at `~/.hermes/cache/scratch/rwh-e2e-harness` (SCRATCH-ONLY, NOT repo-tracked). **DISCLOSED DEVIATION from the task packet's assumption:** the harness does NOT link the production VideoPipeline — it compiles a COPIED `RemoteWindowsCore` source tree, and its `VideoPipeline.swift` copy was STALE (pre-P1: no `decoderSpecification` seam, no `awaitingKeyframe` reclassification). The copy was synced byte-for-byte from production main (`diff` clean after `cp`) — SW-decode default + reclassification then apply through the harness's real feed path, source-verified. The harness's feed dispatch was ALIGNED to the P1 per-windowID shape, mirroring the production `AppController` fix read at the merged head: a `DecodeQueueRegistry` (NSLock-guarded `[String: DispatchQueue]`, `queue(for:)` created on first feed, label `rwh-e2e.video.decode.<windowID>`, qos `.userInitiated`) replacing the P0 single shared queue; `channel.onFrame` dispatches `pipeline.feed` via `decodeQueues.queue(for: frame.windowID).async`; cleanup mirrors production — `removeDecodeQueue` equivalent on `onWindowRemove` + `removeAll` at session end. `awaitingKeyframeCount` added to the SNAPSHOT lines + final report. `swift build` GREEN. Windows Host target: the ALREADY-RUNNING production host, NOT rebuilt/restarted — PID 10284, session 1, image sha256 `F4F7C553DF54B11F6E84D02B53D892F451E0EA54EC9DD20FC4E679CB39A468AA` (Get-FileHash verified pre- and post-run), listeners TCP 47987/47988 LISTENING on 10284, autostart task `WindowsHost` Ready. Pre-run test-app hygiene: zero stale notepad/charmap/CalculatorApp processes on the PC. Pairing: fresh code minted over SSH (`rwh-host.exe --get-pairing-code`, localhost-only, format-checked on the PC, value never printed) and passed to the harness ONLY via the `RWH_PAIRING_CODE` env var — [REDACTED], never written to any file/repo/log/report. No power actions; no host disturbance; no scratch schtasks/probes created on the PC.

**Run.** Harness launched against 192.168.100.139 with decode ENABLED (no `--no-decode`), `--snapshot-every 10 --extra-observe 90`. Paired t=361ms; media channel open t=561ms. Apps: Calculator (packaged/UWP, window `5d1a2349-5b4f-447e-87a4-9fab76a20b04`, 1024x800), Notepad (packaged, window `a61e88bc-f1df-4e98-977f-d434f3372b89`, 1280x665), Character Map (win32Shortcut/classic, window `edfe6e46-e964-45c0-8296-ca4aa2d26c10`, 490x425). Run completed in 397.6s, exit 0, `CHANNEL_CLOSED reason=clean`, `channel_close_reason=null` at every point. Host log confirms both classic streams shared with `encoder="H264 Encoder MFT"` + `capture.share_ok` + `capture.autostart_ok`.

**(a) FPS RECOVERY — target met with wide margin.** Notepad (the prior 8.6 fps / stall-window stream): decoded=10537 dropped=0 errors=0 over 23 snapshots; decodedFps 16.50-46.50, **mean 37.72, ZERO 0.00 readings** (the prior gate's signature was 0.00 during ~30 s stall windows); queueDepth=0 at EVERY snapshot; a2d 1-4ms. The ~45 fps while solo drops to ~31-35 fps with charmap streaming concurrently (two SW-decode streams sharing CPU) — still 4x the prior 8.6 baseline, no stalls. Charmap: decoded=10989, decodedFps 45.50-59.50, **mean 56.61**, queueDepth=0, a2d 1-2ms. **Warmup: NO 14-21 s HW-decode warmup anywhere** — Notepad first decoded frame PRESENTED (SINK_FIRST_FRAME 1280x666) ~122ms after its announce (first decrypted tick +108ms); charmap's first frame waited ~2.3 s for the host's scheduled IDR (GOP cadence, host-side), then presented 22ms later; Calculator first decoded frame presented at t=4025ms (a2d=91ms). The P1 fix record's probe prediction (SW decode 29.35 fps @1280x666, first decode 68-137 ms) is CONFIRMED live.

**(b) CHARMAP STARVATION — GONE.** Prior gate: 7576 frame_ticks + 127 keyframes arrived, decoded=0 (head-of-line-blocked behind the Notepad backlog on the single shared queue). Now: charmap ticks=10989, decoded=10989 — **every decrypted frame decoded**; run-wide accounting is exact: 21559 total ticks = 21527 decoded + 32 awaiting-keyframe + 0 dropped + 0 errors. The per-stream queues removed the head-of-line blocking (and SW decode removed the backlog that caused it).

**(c) ERROR STAIRCASE — GONE; reclassification observed working.** Prior gate: Notepad decodeErrorCount 0->7->35->92 across 6 DPI/surface re-announces. Now: **errors=0 for ALL windows for the ENTIRE run**, including across the DPI flip-flop (150->100->150 on the Notepad window, the most-frame-ticks target) — channel survived both flips (close_reason=none), decoded 6992->7222, ticks 6992->7254, pass=1. **awaitingKeyframeCount=32** appeared on Notepad exactly at the post-flip re-announces (0 before, 32 after): the P1 reclassification absorbed the pre-keyframe P-frames of the re-announce-released session into `awaitingKeyframeCount` instead of `decodeErrorCount` — the staircase's fuel was reclassified, not merely reduced. The host ALSO emitted its own DPI re-announces mid-run (Notepad SINK_FIRST_FRAME re-fired at t=199795/204148/285752/287464/294692/354774 — sink replacement per re-announce, the known counter-reset behavior), and errors stayed 0 through all of them.

**(d) Main-thread responsiveness (the P0 property, still holds).** 33 SNAPSHOT lines at the 10s cadence through the entire decode observation window (t=114889-340381) without interruption, INPUT_SENT lines every 6s, all phases advancing, clean exit. The one >10s EV gap (42.8s at t=354774) is the harness's relaunch-wait phase by design (pump loop, no EV emission while waiting) — NOT a freeze: the decode counters kept advancing THROUGH the gap (Notepad 8702->10535, charmap 7752->10986) and the main thread resumed emitting normally. Contrast the pre-P0 signature: main-thread feed -> runloop freeze -> harness silence -> timeout kill.

**(e) Host-side sanity (the wire kept flowing; the improvement is client decode).** media.media_stats deltas for the run window (04:44:00->04:50:19Z): frames_stored 69154->90581 (**+21427**), packets_sent 26263->47688 (**+21425**), keyframes_sent 679->1216 (+537), obsolete_drops=0 all window, delivered_fps mean 56.3 / peak 96.0, streams up to 3. Client decrypted ticks (21559) ~= host packets_sent delta (21425) — the wire delivered essentially every packet, and the client now RESOLVES essentially every frame it receives (prior gate: 16690 ticks in, ~3049 resolved).

**COMPARE-TO-PRIOR-GATE (LIVE-GATE-DECODED-GE-1-2026-12-14 -> this gate).** Notepad: 8.6 fps sustained + 30s stall windows + 92 errors -> 37.7 fps mean, no stalls, 0 errors. Charmap: decoded=0 (starved, 7576 ticks) -> decoded=10989 (56.6 fps mean). Error staircase 0->7->35->92 -> 0, with awaitingKeyframe=32 absorbing re-announce frames. Warmup: 14-21s-class HW stalls -> first decode ~100ms-class (announce->present ~122ms). a2d: 1-3ms post-warmup then -> 1-4ms from the first frame. The user's core complaint (decode collapse 0.5-2.5 fps + video latency) is REFUTED at the measurement level on the live pair: sustained decode now matches/exceeds the wire rate with millisecond-class arrival-to-display latency.

**Observations recorded, not gate-blocking.** (1) RELAUNCH_OK frames=0: the relaunched Calculator anchored on a HIDDEN 132x37 helper window (`capture.anchor visible=false` -> gate_rejected chain), no frames in the 45s budget — the prior gate got frames=1; the UWP relaunch/anchor quirk family, NOT a decode-path property (decode itself verified on 3 windows this run). (2) classic close_app on charmap returned not_found at 51ms — the harness sent a stale/absent session id for extra2 (the SAME harness state artifact as the prior gate); Gate-3a classic-close remains INCONCLUSIVE (harness artifact, not a host FAIL). (3) Calculator decoded=1 (UWP initial composite only — the known UWP cadence limit, expected). (4) Two degenerate helper windows announced mid-run (7x7 `29dffa33`, 132x37 `d5aef1cb`): the 7x7 hit host-side `encoder_start_failed h264_software negotiate_failed=C00D36B4` (odd geometry) + `window_released` — host window-management noise for hidden helpers, client-side decoded=0/errors=0, no impact on the streams under test.

**Cleanup + leave-good.** Harness-launched test apps terminated (Notepad 3260 / charmap 12856 / CalculatorApp 13880 — graceful taskkill refused by all three ('can only be terminated forcefully'), sanctioned /F fallback applied, verified Count=0 remaining). Production host PRESERVED and re-verified post-run: PID 10284 session 1, image sha256 `F4F7C553DF54B11F6E84D02B53D892F451E0EA54EC9DD20FC4E679CB39A468AA`, listeners 47987/47988 LISTENING, task `WindowsHost` Ready — untouched throughout (no rebuild/redeploy/restart; the P1 fix is client-side). PC left ON; no power actions. The aligned scratch harness is LEFT in place for future gates (per-stream queue registry + synced VideoPipeline) but NOT committed. Protocol untouched: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified byte-identical (host canonical == client pinned snapshot). Docs-only change; no code, no protocol drift.

## FIX-DECODE-THROUGHPUT-P1 (P1: decode throughput — software-decode default, per-stream decode queues, re-announce error reclassification) — INTEGRATION MERGE RECORD: MERGED (FF) @ `376a65aef0e0616ed9d2c5dcf4140463f2b6a6fb` (2026-12-14)

**MERGED (FF) to main @ `376a65aef0e0616ed9d2c5dcf4140463f2b6a6fb`** (base `9013c67271d074f57fa16a4c3baf43ee02e617df`, unchanged on origin at fetch time — `git fetch` + `rev-parse` + `ls-remote` confirmed main had NOT moved and the branch was pushed at its head) — independent INTEGRATION review + RED re-confirmation; branch head == merged head (fast-forward, no merge commit). The fix record (defect, measurement evidence, TDD evidence) is the section BELOW this record; its LOCAL/UNMERGED header is SUPERSEDED by this record. Branch `agent/C-MEDIA/FIX-DECODE-THROUGHPUT-P1` pushed to origin and LEFT in place for the record; main pushed. Commits: `5446a5360cbe6e089361f183216b9f82405ef5b8` (fix — per-windowID serial decode-feed queues, CHANGE 2), `ef31db38e8881aa1b582f6927fdc6ea068ab55b5` (fix — software-decode default + re-announce keyframe-gate reclassification, CHANGES 1+3 COMBINED — disclosed deviation, adjudicated acceptable), `997710a8f0f2676eb76af4a48d9f85c6e7d209d2` (test — decode-throughput pins, new VideoDecodeThroughputSuite), `376a65aef0e0616ed9d2c5dcf4140463f2b6a6fb` (docs — fix record).

**Scope CONFIRMED (full diff `9013c67`...`376a65a`, 5 files, +417/−28):** client `Sources/RemoteWindowsCore/Video/VideoPipeline.swift` (CHANGE 1 software-decode-default seam + CHANGE 3 re-announce error reclassification), `Sources/RemoteWindowsApp/App/AppController.swift` (CHANGE 2 per-windowID serial decode-queue registry + teardown/session-stop cleanup), NEW `Tests/RemoteWindowsAppTests/VideoDecodeThroughputSuite.swift` (4 cases) + the test-runner registration (`Tests/RemoteWindowsAppTests/main.swift`, +1 line), client `docs/STATUS.md` (fix record). ZERO drift in `protocol/` or the pinned `Protocol/Contract/` snapshot (not in the diff at all). Protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified at branch head AND merged head — host canonical + client pinned snapshot match (64-hex content hash, verified separately from the 40-hex commit sweep). ZERO host non-docs drift (`git diff --name-only 9013c67 376a65a -- remote-windows-host` EMPTY). No secrets/PII/window titles in any new surface. The FULL DIFF REVIEW PASSED in the prior integration pass (all three changes correct in the committed diff, protocol untouched, both disclosed deviations adjudicated acceptable, escape hatch defaults to SOFTWARE, queue registry bounded + cleaned, MediaReconnectSuite decodeErrorCount==1 pin preserved).

**Disclosed deviations (adjudicated acceptable, recorded here per the review):** (1) CHANGE 1 + CHANGE 3 are combined in commit `ef31db38e8881aa1b582f6927fdc6ea068ab55b5` (both are VideoPipeline.swift changes; the task packet had listed them as separate changes). (2) NO queue-registry cleanup on the `resetDecoders()` path — cleanup happens on window teardown (`teardownPresentation` → `removeDecodeQueue(windowID:)`) and media-channel/session stop (`stopMediaChannel` → `removeAllDecodeQueues()`); `resetDecoders` preserves the window and its windowID, so the existing queue stays valid for the re-connected stream (the registry is bounded by the window lifecycle, not by the decode-reset lifecycle).

**RED independently re-confirmed — GENUINE behavioral RED in a COMPILING configuration (the methodology this record exists for).** The prior integration pass correctly STOPped at the naive house-standard RED: reverting the production files to base `9013c67` makes the test target FAIL TO COMPILE — `VideoDecodeThroughputSuite.swift` references the fix's NEW API (`error: 'VideoPipeline' has no member 'decoderSpecification'` at :90; `error: 'VideoPipeline.StreamMetrics' has no member 'awaitingKeyframeCount'` at :197) — so 0 checks run. A compile failure proves the tests DEPEND on the fix but does NOT prove they DISCRIMINATE behavior. This pass therefore constructed a THROWAWAY PARTIAL REVERT (working-tree only, NEVER committed): the fix's API surface is KEPT (the `decoderSpecification(environment:)` function, the `awaitingKeyframe` flag, `awaitingKeyframeCount`, `noteAwaitingKeyframe` — so the suite compiles) while the BEHAVIOR is reverted: (a) CHANGE 1 — `decoderSpecification(environment:)` returns nil (VT/HW default) in ALL cases; (b) CHANGE 3 — `startIfPossible`'s guard-else ALWAYS calls `noteDecodeError` (ignoring the `awaitingKeyframe` flag); (c) CHANGE 2 — `AppController.swift` checked out at base `9013c67` (`git checkout 9013c67 -- .../AppController.swift`, restoring the P0 shared-queue shape; it compiles fine against the fix's VideoPipeline — no surgical fallback needed). `swift build` GREEN in this state; `swift run RemoteWindowsAppTests` RUNS (TOTAL line present): **`TOTAL: 2867 checks across 26 suites, 8 failure(s)`** (exit 1). The 2867-vs-2869 delta is expected: case 1's `if let defaultSpec` block (2 checks) is skipped when the seam returns nil. All 8 failures are discriminators failing for the RIGHT reasons — verbatim (file paths abbreviated per house precedent; line numbers + message text exact):

- `FAIL [decoderSpecificationDefaultsToSoftwareDecode] .../VideoDecodeThroughputSuite.swift:91 default (no env var) must produce a SOFTWARE-decode specification (not nil = the VT/HW default)` — case 1's behavioral seam pin (gets nil, not the software spec). Its source-shape pins still pass in this configuration because the API surface is deliberately kept.
- `FAIL [appControllerDecodeFeedUsesPerStreamSerialQueues] .../VideoDecodeThroughputSuite.swift:133 the single shared decode-queue declaration must be GONE (replaced by the per-windowID registry)`
- `FAIL [appControllerDecodeFeedUsesPerStreamSerialQueues] .../VideoDecodeThroughputSuite.swift:136 a per-windowID decode-queue registry must exist`
- `FAIL [appControllerDecodeFeedUsesPerStreamSerialQueues] .../VideoDecodeThroughputSuite.swift:138 onFrame must dispatch each window's feed onto ITS OWN serial queue (decodeQueue(for: frame.windowID)) — one shared queue head-of-line-stalls every stream behind a slow one's VT backpressure`
- `FAIL [appControllerDecodeFeedUsesPerStreamSerialQueues] .../VideoDecodeThroughputSuite.swift:163 window teardown must remove the stream's queue (the registry must not grow unboundedly)`
- `FAIL [appControllerDecodeFeedUsesPerStreamSerialQueues] .../VideoDecodeThroughputSuite.swift:166 media-channel / session stop must clear the queue registry`
  — case 2's source-shape pin detects the base shared-queue shape (5 checks).
- `FAIL [reAnnouncedStreamReclassifiesKeyframeGateFrames] .../VideoDecodeThroughputSuite.swift:190 a pre-keyframe P on a re-announce-RELEASED session must NOT count as a decode error — approach (b) reclassifies it as awaiting-keyframe (the error staircase was a misleading count, not a decoder fault) expected 0, got 1`
- `FAIL [reAnnouncedStreamReclassifiesKeyframeGateFrames] .../VideoDecodeThroughputSuite.swift:197 the reclassified frame must increment the awaiting-keyframe counter (approach (b) counts it instead of decodeErrorCount) expected 1, got 0`
  — case 3's GENUINE RUNTIME discriminator (the error staircase reappears: decodeErrorCount 1 instead of 0).

The regression guard **PASSED pre-fix BY DESIGN**: verbatim `PASS freshSessionMidGopFrameStillCountsAsDecodeError` (case 4 — a fresh-session mid-GOP P still counts decodeErrorCount == 1; the reclassification must NOT leak into the fresh-session path). NOTE: the harness prints per-case `PASS` lines even when a case's expects FAILED (only `fail()` aborts) — adjudication is from the TOTAL failure count + verbatim FAIL lines, never the per-case PASS lines (house rule). The fix child's baseline claim was ~9 failures (case 1: 3, case 2: 5, case 3: 1); this pass's count is 8 (case 1: 1, case 2: 5, case 3: 2) — the difference is configuration-specific (this partial revert keeps case 1's source-shape pins passing by design and surfaces case 3's two counter checks separately); what matters is that every discriminator fails for the right reason and case 4 passes. No collateral failures (the P0 suite case `appControllerDecodeFeedDispatchIsOffMain` and MediaReconnectSuite both stayed green in the RED state).

**RESTORE + GREEN:** `git checkout 376a65a -- .../VideoPipeline.swift .../AppController.swift` → tree clean → `swift build && swift run RemoteWindowsAppTests`: **`TOTAL: 2869 checks across 26 suites, 0 failure(s)`** (exit 0) at the branch head. The throwaway RED state was NEVER committed (house constraint — only the committed fix `376a65a` is merged).

**Suites (Mac):** branch head `376a65aef0e0616ed9d2c5dcf4140463f2b6a6fb`: **2869 checks, 0 failure(s)** (exit 0). Merged head (post-FF, re-run): **2869 checks, 0 failure(s)** (exit 0). (The "26 suites" label is the runner's known stale hardcoded string; the TOTAL line is authoritative.) **Win32/PC targets: NOT RUN** on macOS (house rule). Host portable suite NOT re-run — client-only change with zero host drift. The PC was UNTOUCHED (Mac client-side fix; no remote operations).

**PENDING live fps-recovery gate (NOT run here):** verify on the live pair that software decode + per-stream queues recover (a) the charmap starvation (7576 decrypted frame_ticks + 127 keyframes arrived, decoded=0 — the shared-queue head-of-line starvation) and (b) the Notepad 0→7→35→92 decode-error staircase, both observed in the LIVE-GATE-DECODED-GE-1-2026-12-14 run. Requires a PC cycle — routed as a separate live-gate task.

**Tracked, non-blocking — AppleAVD HW pathology.** The macOS AppleAVD/VTDecoderXPCService hardware-decode pathology (0.13-19 fps, 14-21 s warmup, 40 s blocks on this build) is TRACKED but NON-BLOCKING given the software-decode default: the HW path is now OPT-IN via `REMOTEWINDOWS_FORCE_HW_DECODE=1` only. Routed to the separate P1 AppleAVD throughput investigation as baseline input; do NOT re-diagnose the off-main fix or the HW pathology from this change.

**House-rule checks:** Conventional Commits (`fix`/`test`/`docs` on the branch + this `docs(client)`); no secrets; client `docs/STATUS.md` updated in the same change (this record); the FIX child did not merge its own work (a separate INTEGRATION child reviewed, re-confirmed RED via the throwaway partial revert, FF-merged, pushed); the throwaway RED state was never committed. Tree left clean. Branch `agent/C-MEDIA/FIX-DECODE-THROUGHPUT-P1` kept on origin.

## FIX-DECODE-THROUGHPUT-P1 (P1: decode throughput — software-decode default, per-stream decode queues, re-announce error reclassification) — ~~LOCAL/UNMERGED~~ SUPERSEDED by the MERGED (FF) record above (2026-12-14)

**Status: LOCAL/UNMERGED.** Branch `agent/C-MEDIA/FIX-DECODE-THROUGHPUT-P1` off origin/main `9013c67`. Three client-side changes to the video decode path — the follow-up to the merged P0 fix FIX-DECODE-OFF-MAIN (which moved the decode FEED off the main thread onto ONE shared serial queue, fixing the runloop freeze but leaving the throughput + error-count defects this change addresses). NOT merged; a separate INTEGRATION child reviews/merges. Protocol UNCHANGED — `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` (host canonical == client pinned snapshot, re-verified byte-identical; no .proto/RWProtocol/Contract file touched). No new dependencies; no user-facing string change (no L10n edit); structured logs only (no secrets/window titles). PC untouched; no live gate in this change.

**The three changes.**

1. **Force software decode DEFAULT** — `remote-windows-client/Sources/RemoteWindowsCore/Video/VideoPipeline.swift`. `VTDecompressionSessionCreate` was passed a `nil` decoderSpecification = the VT default, which on this build selects the macOS AppleAVD/VTDecoderXPCService HARDWARE path. Added `VideoPipeline.decoderSpecification(environment:)` (`:517`, a testable seam with an injectable environment) returning a specification that sets `kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder` to FALSE; the `VTDecompressionSessionCreate` call site (`:597`) now routes through it instead of `nil`. **Config escape hatch:** env var `REMOTEWINDOWS_FORCE_HW_DECODE` = `1` restores the nil/VT-default hardware path for A/B measurement of the HW decoder (default = software). The decode-contract class comment is updated with the software-default rationale.
2. **Per-stream decode queues** — `remote-windows-client/Sources/RemoteWindowsApp/App/AppController.swift`. Replaced the ONE shared serial `decodeQueue` (the P0 shape) with a PER-WINDOWID registry of SERIAL `DispatchQueue`s: `decodeQueues: [String: DispatchQueue]` (`:95`) guarded by `decodeQueuesLock`, `decodeQueue(for:)` (`:98`) created on first feed (label `remotewindows.video.decode.<windowID>`, qos `.userInitiated`). `channel.onFrame` (`:2052`) dispatches each window's feed onto ITS OWN serial queue. This preserves per-stream frame ordering (serial per stream — the channel delivers in order) while allowing cross-window parallelism (each window already owns a distinct VTDecompressionSession/StreamSession — no shared VT state). **Cleanup** so the registry does not grow unboundedly: `removeDecodeQueue(windowID:)` (`:109`) on window teardown (`teardownPresentation`, `:2363`) and `removeAllDecodeQueues()` (`:116`) on media-channel/session stop (`stopMediaChannel`, `:2100`). The P0 off-main contract is preserved (feed stays off the main thread, serial per stream, presentation still on main via `VideoFrameSink.present`).
3. **Re-announce error reclassification (approach (b))** — `VideoPipeline.swift`. On a DPI/surface re-announce, `register()`-on-existing releases the VT session (`releaseSession` → `session.session = nil`; the StreamSession + counters persist). Every non-keyframe before the next keyframe then hit the §9.5 keyframe gate and counted as a decode error — the gate's 0→7→35→92 error staircase (a MISLEADING count, not a decoder fault). Added a `StreamSession.awaitingKeyframe` flag (`:235`), set by `register()`-on-existing (`:384`); `startIfPossible`'s guard-else reclassifies a session-nil non-keyframe as AWAITING-KEYFRAME (`noteAwaitingKeyframe` `:255` → `awaitingKeyframeCount`, still `noteFailed` for FR-06 FIFO accounting) INSTEAD of `noteDecodeError`; the flag CLEARS on successful session creation (the next keyframe, `:613`). `StreamMetrics.awaitingKeyframeCount` (`:274`) exposes the counter (content-free). **Why approach (a) — "keep the session when the format is unchanged" — is NOT safely implementable:** at register-time the client cannot know the new format (SPS/PPS arrive in-band with the next keyframe), and a re-announce ALWAYS carries a geometry/format change (captureSurfaceChanged width/height/DPI is exactly the host geometryChanged→Recreate condition), so the session release is correct and the P-frames are genuinely undecodable — the defect is only the misleading ERROR COUNT. **MediaReconnectSuite pin PRESERVED:** `resetDecoders` installs FRESH StreamSessions with the flag UNSET, so a mid-GOP P on a genuinely fresh session STILL counts as a decode error (decodeErrorCount == 1); only the re-announce-released-session case is reclassified.

**Measurement / DIAG evidence (prior read-only DIAG child + real-resolution measurement — do NOT re-derive).** Software decode: 29.35 fps @1280x666, first decode 68-137 ms, 0 errors, 300/300 32BGRA presented — 7.8x faster than the HW path with 10-16x headroom at ~6% of one core. HW (AppleAVD/VTDecoderXPCService) pathology on this build: 0.13-19 fps, 14-21 s warmup, 40 s blocks (the P0 off-main feed was a workaround for its backpressure). Per-stream queues: the DIAG probe confirmed removal of head-of-line stalls (charmap longestStall 14846 ms → 0). Re-announce error staircase 0→7→35→92 reproduced by measurement (the misleading decodeErrorCount this change reclassifies).

**TDD evidence (TDD-pragmatic — the DIAG + measurement already validated the mechanisms; no fake RED forced).** New suite `Tests/RemoteWindowsAppTests/VideoDecodeThroughputSuite.swift` (registered in `main.swift`), mirroring the P0 `VideoDecodeFeedSuite` house pattern: (1) `decoderSpecificationDefaultsToSoftwareDecode` — source-shape pin (FAILS pre-fix: nil spec / no escape hatch / no SDK constant) + a behavioral pin on the `decoderSpecification(environment:)` seam (default = software spec with EnableHardwareAcceleratedVideoDecoder FALSE; `REMOTEWINDOWS_FORCE_HW_DECODE=*** → nil) + a call-site pin; (2) `appControllerDecodeFeedUsesPerStreamSerialQueues` — source-shape pin (FAILS pre-fix: shared queue / no registry / no per-window dispatch / no cleanup); the test target depends only on RemoteWindowsCore and CANNOT import the App executable target, so the dispatch is pinned at source level (disclosed, as the P0 fix did); (3) `reAnnouncedStreamReclassifiesKeyframeGateFrames` — a GENUINE RUNTIME DISCRIMINATOR (simulated register-on-existing → non-keyframe does NOT increment decodeErrorCount but DOES increment awaitingKeyframeCount); (4) `freshSessionMidGopFrameStillCountsAsDecodeError` — a regression guard (passes pre-fix AND post-fix) pinning the MediaReconnectSuite contract. **RED captured at baseline** (production stashed to `9013c67`, tests kept): 9 failures, all in the discriminators — case 1: 3, case 2: 5, case 3: 1 genuine runtime failure ("expected 0, got 1" — the error staircase); case 4 PASS (guard). **GREEN** (fix restored): `swift build && swift run RemoteWindowsAppTests` → **TOTAL: 2869 checks across 26 suites, 0 failure(s)**, exit 0 (baseline 2847 checks + 22 new; the "26 suites" label is a known stale hardcoded string — the TOTAL line is authoritative). Win32/PC NOT RUN on macOS (house rule).

**PENDING live fps-recovery gate.** This change is client-side and unit-verified; the live fps-recovery gate — decode throughput on the live pair with software decode + per-stream queues, recovering the charmap starvation and the Notepad 0→7→35→92 error staircase observed in the LIVE-GATE-DECODED-GE-1-2026-12-14 run — is PENDING as a separate live-gate task. NOT run here (PC untouched; no live gate in this change).

**Tracked, non-blocking.** The AppleAVD/VTDecoderXPCService HW pathology — and the possibility that it is a macOS regression — is TRACKED but NON-BLOCKING given the software-decode default (the HW path is now opt-in via the escape hatch only). Routed to the separate P1 AppleAVD throughput investigation as baseline input; do NOT re-diagnose the off-main fix or the HW pathology from this change.

## LIVE-GATE-DECODED-GE-1-2026-12-14 — FIRST-EVER client-side decoded>=1 verification with decode ENABLED: PASS (2026-12-14)

**GATE RESULT: PASS — decoded>=1 ACHIEVED client-side for the first time, with decode ENABLED, and the harness main thread stayed responsive throughout the decode period.** Every prior live gate had to run `--no-decode` because the main-thread decode feed froze the runloop under VT backpressure (the "hang"); the P0 fix FIX-DECODE-OFF-MAIN (merged MERGED (FF) @ `81d1b24fe6e50fc52f1cbfee16709772cd8ca3c9`, base `a0868fe9134a184b3b8954db89bfe5fa9b4ced6a`, main `b553f99b4317abca26771adf314745b730cf4196`) moved the decode FEED off main onto a serial queue, and this gate verified the property end-to-end on the live pair.

**Prechecks (all verified before launch).** Mac repo main = `b553f99b4317abca26771adf314745b730cf4196` == origin/main, clean tree. Aligned E2E harness present at `~/.hermes/cache/scratch/rwh-e2e-harness` (SCRATCH-ONLY, NOT repo-tracked) and ALIGNED to the off-main feed — source-verified: dedicated background SERIAL `decodeQueue` (label `rwh-e2e.video.decode`, qos `.userInitiated`, mirroring the production `AppController` fix), `channel.onFrame` dispatches `pipeline.feed` via `decodeQueue.async` (NOT `DispatchQueue.main.async`), main-thread pump/verification accounting unchanged; `swift build` green. Structural soundness re-confirmed at source: `VTDecompressionSessionDecodeFrame` is called OUTSIDE the pipeline lock in `feedFrame`, so synchronous VT backpressure blocks the decode-queue thread only — the main runloop and the `metrics()`/`frameMetrics()` readers never block on a decode. Windows Host target: the ALREADY-RUNNING production host, NOT rebuilt/restarted — PID 10284, session 1, image sha256 `F4F7C553DF54B11F6E84D02B53D892F451E0EA54EC9DD20FC4E679CB39A468AA` (Get-FileHash verified pre- and post-run), listeners TCP 47987/47988 LISTENING on 10284, autostart task `WindowsHost` Ready. Pairing: fresh code minted over SSH (`rwh-host.exe --get-pairing-code`, localhost-only) and passed to the harness ONLY via the `RWH_PAIRING_CODE` env var — value [REDACTED], never written to any file/repo/log/report. No power actions; no host disturbance.

**Run.** Harness launched against 192.168.100.139 with decode ENABLED (no `--no-decode`), `--snapshot-every 10 --extra-observe 90`. Pairing accepted at t=171ms; media channel open at t=571ms; catalog 105 entries. Apps: Calculator (packaged/UWP, window `ee18ef20-1952-4c8f-b3bf-eeb9cbadaf49`), Notepad (packaged, window `1b309021-d297-41d1-881f-7939d38e23cd`), Character Map (win32Shortcut/classic, window `2fcf675f-4005-462f-8849-d38c8c785d90`). Run completed cleanly in 354.3s, exit 0, `CHANNEL_CLOSED reason=clean`, no `channel_close_reason` at any point.

**(a) decoded>=1 ACHIEVED (first time ever).** Calculator: first decrypted frame t=4373ms, FIRST DECODED FRAME PRESENTED (SINK_FIRST_FRAME, 1024x800) at **t=5008ms ≈ 5.0s from harness start** — far inside the generous 60-90s first-frame budget — a2d=635ms, decoded=1 (UWP delivers its initial composite only; the known UWP cadence limit, not a decode defect). Notepad (continuous streamer): **decoded=2956, dropped=0**, SINK_FIRST_FRAME fired 5× (t=118930/200757/212874/291723/305332 — one per DimSink instance; each host DPI re-announce 150↔100 replaced the sink, resetting its presentation counter, which is why the FINAL report's sink shows 0 for the last sink while 5 first-presentations were logged live), peak decodedFps 65.00/67.50, queueDepth=0 throughout, a2d 1-3ms post-warmup. Decoded frames were presented end-to-end (decode → output handler → main-thread hop → sink.present), not merely counted.

**(b) Main-thread responsiveness (the fix's property, observed live).** The harness main thread kept emitting its periodic EV lines and kept the runloop turning DURING decode the entire 354s: SNAPSHOT lines every 10s without interruption — including through decode stalls where the decoded count froze (e.g. Notepad decoded=1698 flat across t=145871→176621, ~30s of VT backpressure, while SNAPSHOT/INPUT_SENT EV lines continued at their cadence), INPUT_SENT every 6s, all phases advancing (observe → extra1 → extra2 → DPI flip-flop → close_app → relaunch → classic close), clean exit. Contrast the pre-fix signature: main-thread feed blocked → harness silent → timeout-killed. The flip-flop scenario ALSO passed with decode ACTIVE (previously only verifiable in bypass mode): channel survived both DPI flips (close_reason=none), decoded 2575→2697 across the flips, ticks 7024→7295, pass=1. Calculator close_app ok=true; relaunch OK (RELAUNCH_OK frames=1).

**Decode-throughput baseline (for the separate P1 AppleAVD investigation — measured, NOT fixed here).** Client-side (VideoPipeline FrameMetricsTracker via harness snapshots; final report): Notepad decoded=2956 dropped=0 errors=92, decodedFps peaked 65.00-67.50 with 0.00 readings during stall windows, queueDepth=0 all run, lastArrivalToDisplayMs 1-3ms post-warmup (635ms for the calculator's first frame). Calculator decoded=1 a2d=635ms. **Charmap anomaly (P1 input): 7576 decrypted frame_ticks + 127 keyframes arrived but decoded=0/dropped=0/errors=0 — its feeds never resolved.** Consistent with the shared serial decodeQueue starving behind the Notepad backlog (run-wide frame inflow 16690 ticks vs ~3049 resolved: 2956+92 Notepad + 1 calculator) — the serial ordering is correct by design (fix-shape requirement) but a slow decoder on one stream delays every other stream's feeds; flag for the P1 throughput investigation, do NOT re-diagnose the off-main fix from it. Host-side (media.media_stats, run-window deltas): frames_stored 19053→35734 (+16681), packets_sent 9571→26250 (+16679), keyframes_sent 244→678 (+434), obsolete_drops=0 all run, delivered_fps peaked ~94 with 2 streams (packets_delta ~180-188/2s at peak) — host delivery healthy; the client-side decode backlog (above) is a CLIENT decoder-throughput property, the wire kept flowing. Notepad decode errors=92 (0→7→35→92 across the run, accumulating during stall windows) — recorded for P1 triage, not gate-blocking (the gate criterion decoded>=1 + main-thread responsiveness is met with wide margin).

**Production-client carry-over.** The shipped client shares this exact decode path — the production `AppController` dispatches `channel.onFrame` onto its own serial `decodeQueue` (label `remotewindows.video.decode`) with the same `VideoPipeline` feed/output-handler shape the harness mirrors — so the no-freeze property verified here carries over to the production client. A direct production-client GUI check (RemoteWindows.app on the Mac display) is a SEPARATE user-facing step, NOT RUN in this gate (headless CLT environment; UI is not headless-testable — house rule).

**Observations recorded, not gate-blocking.** (1) classic close_app on charmap returned ok=false error_code=not_found at 199ms: the harness sent a STALE session id (0834cc03-... from an earlier app-status entry) instead of the live charmap session (d7f2db04-...) — a harness state artifact; the host's not_found for an unknown session id is correct behavior. The Gate-3a classic-close regression check is therefore INCONCLUSIVE on this run (not a host FAIL). (2) Notepad's 92 decode errors and the charmap starvation above are routed to the P1 AppleAVD throughput investigation as baseline inputs.

**Cleanup + leave-good.** Harness-launched test apps terminated (Notepad 6740 / charmap 6216 / CalculatorApp 17264 — graceful taskkill refused by all three ('can only be terminated forcefully'), sanctioned /F fallback applied, verified ALL_TEST_APPS_TERMINATED). Production host PRESERVED and re-verified post-run: PID 10284 session 1, image sha256 `F4F7C553DF54B11F6E84D02B53D892F451E0EA54EC9DD20FC4E679CB39A468AA`, listeners 47987/47988 LISTENING, task `WindowsHost` Ready — untouched throughout (no rebuild/redeploy/restart; the P0 fix is client-side). PC left ON; no power actions; no scratch schtasks/probes created on the PC this run; pairing code/session key never persisted. Protocol untouched: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified byte-identical (host canonical == client pinned snapshot). Docs-only change; no code, no protocol drift.

## FIX-DECODE-OFF-MAIN (P0: main-thread decode feed freezes the runloop under VT backpressure) — INTEGRATION MERGE RECORD: MERGED (FF) @ `81d1b24fe6e50fc52f1cbfee16709772cd8ca3c9` (2026-12-14)

**MERGED (FF) to main @ `81d1b24fe6e50fc52f1cbfee16709772cd8ca3c9`** (base `a0868fe9134a184b3b8954db89bfe5fa9b4ced6a`, unchanged on origin at fetch time — `git fetch` + `rev-parse` + `ls-remote` confirmed main had NOT moved and the branch was pushed at its head) — independent INTEGRATION review + re-verification; branch head == merged head (fast-forward, no merge commit). The fix record (defect, probe evidence, thread-safety review, TDD evidence) is the section BELOW this record; its LOCAL/UNMERGED header is SUPERSEDED by this record. Branch `agent/C-MEDIA/FIX-DECODE-OFF-MAIN` pushed to origin and LEFT in place for the record; main pushed. Commits: `356a9fa40fc4dcc25ff03435085bb904f0db3561` (test — off-main decode-feed regression guards), `9647945dff0c74803f9d382e89fdcc5b67578d04` (fix — feed decode off main onto a serial queue), `81d1b24fe6e50fc52f1cbfee16709772cd8ca3c9` (docs fix record).

**Scope CONFIRMED (full diff `a0868fe`...`81d1b24`, 6 files, +472/−14):** client `Sources/RemoteWindowsApp/App/AppController.swift` (the ONLY production-logic change: the dedicated serial `decodeQueue` + the `channel.onFrame` dispatch onto it), `Sources/RemoteWindowsCore/Video/VideoPipeline.swift` (COMMENT-ONLY — verified mechanically: comment lines stripped from both revisions, the remaining code diffs EMPTY), `Sources/RemoteWindowsMediaProbe/main.swift` (DISCLOSED scope addition — same serial-queue dispatch pattern, label `mediaprobe.video.decode`), NEW `Tests/RemoteWindowsAppTests/VideoDecodeFeedSuite.swift` (2 cases) + the test-runner registration (`Tests/RemoteWindowsAppTests/main.swift`, +1 line), client `docs/STATUS.md` (fix record). ZERO drift in `protocol/` or the pinned `Protocol/Contract/` snapshot (not in the diff at all). Protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified at branch head AND merged head — host canonical + client pinned snapshot match (64-hex content hash, verified separately from the 40-hex commit sweep). ZERO host non-docs drift (`git diff --name-only a0868fe 81d1b24 -- remote-windows-host` minus `docs/STATUS.md` EMPTY). No harness/scratch files in the repo (the aligned E2E harness lives in `~/.hermes/cache/scratch/rwh-e2e-harness`, NOT repo-tracked — no repo commit for it). No secrets/PII/window titles in any new surface (grep sweep clean; the only 'secret' hit is the fix record's own "No secrets" line).

**Fix-shape review (APPROVED):** the decode FEED is dispatched from `channel.onFrame` onto a dedicated background SERIAL queue (`remotewindows.video.decode`, qos `.userInitiated` — house label convention); serial preserves frame ordering into the VT session (the channel delivers in order; a concurrent queue would reorder). Presentation/render is UNCHANGED and still on main: the pipeline output handler still hops `noteDecode` → `VideoFrameSink.present` (CAMetalLayer) via `DispatchQueue.main.async`. `VideoPipeline` logic untouched (comment-only, mechanically verified). The MediaProbe alignment mirrors the production dispatch exactly.

**Thread-safety adjudication (INDEPENDENT re-read at the branch head — the FIX child's conclusion CONFIRMED, no gap):** (a) `VTDecompressionSessionCreate` and `VTDecompressionSessionDecodeFrame` are called WITHOUT the pipeline lock held — `feed()` unlocks before `feedFrame()`; inside `feedFrame()` the lock sections are short state reads/writes (`lastFedFrameSeq` set under the lock, then unlocked BEFORE the DecodeFrame call); (b) lock order is pipeline lock → per-tracker metrics lock with no inversion (the tracker never calls back into pipeline state); (c) the output handler captures the FED `StreamSession` (never a by-windowID re-lookup) and hops `noteDecode` → present onto `DispatchQueue.main` — `sink?.present` runs on main OUTSIDE the lock; (d) the new concurrency window (feed on `decodeQueue` vs `resetDecoders()` on main) is already covered by the RW-C-015 captured-session design — a late completion settles on the OLD (released) session, and the Swift strong reference to `vtSession` keeps the CF object alive across the call. Off-main serial-queue decode is Apple's standard/recommended VT pattern; the main-thread feed was the anomaly. SAFE — no code change needed.

**Branch-owner adjudication (C-MEDIA ACCEPTED, discrepancy noted):** the change lands mostly in `Sources/RemoteWindowsApp/` (coarse AGENTS.md table: C-FOUND + module owners), but the touched path is the media DECODE path whose lineage is C-MEDIA (VideoPipeline + the media probe are RW-C-006/012/015 C-MEDIA; precedent `agent/C-MEDIA/FIX-MEDIA-COUNTER-DESYNC` also touched `AppController.swift` for a media-path fix and merged under the same lineage). House ownership-adjudication rule: file-level ownership wins over the coarse directory table — C-MEDIA is an acceptable owner lineage for this fix. AGENTS.md NOT edited (house-rule changes are out of integration scope).

**Disclosed scope addition (RemoteWindowsMediaProbe) — ACCEPTED:** the repo-tracked headless decode-verification probe had the SAME main-thread-feed defect (its comment cited "the production path's contract"); aligning it to the same serial-queue shape keeps the follow-up live gate from re-experiencing the freeze through the probe. Same dispatch pattern, disclosed by the FIX child, in-scope for a decode-path fix.

**RED independently re-confirmed (house standard, at the exact branch head `81d1b24` with a clean tree):** `AppController.swift` reverted to the pre-fix base (`git checkout a0868fe -- .../AppController.swift` — restoring the `DispatchQueue.main.async` feed, removing the `decodeQueue`; the branch test file and all other changes KEPT), rebuild, `swift run RemoteWindowsAppTests`: the discriminator FAILED for the right reason — verbatim: `FAIL [appControllerDecodeFeedDispatchIsOffMain] .../VideoDecodeFeedSuite.swift:145 the onFrame feed dispatch must NOT hop onto the main thread (pre-fix shape: VT backpressure blocks the feeding thread 7-24 s and freezes the main runloop)` and `FAIL [appControllerDecodeFeedDispatchIsOffMain] .../VideoDecodeFeedSuite.swift:167 a dedicated serial decode queue (a DispatchQueue whose label mentions 'decode') must be declared — the feed must not share an arbitrary queue with other work`. `TOTAL: 2846 checks across 26 suites, 2 failure(s)` — held on TWO independent confirming runs. The regression guard `offMainThreadFeedDecodesFixtureAndKeepsMainResponsive` PASSED pre-fix BY DESIGN (verbatim `PASS offMainThreadFeedDecodesFixtureAndKeepsMainResponsive`). NOTE: a FIRST RED pass showed `TOTAL: 2843 checks ... 5 failure(s)` — the 3 extra failures were not captured verbatim (output tail-truncated); they did NOT recur on either confirming run and match the documented pre-existing VT-decode-timeout flake family (cf. the FIX-MEDIA-COUNTER-DESYNC merge record); classified pre-existing per the house flake rule, not a regression of this change. `AppController.swift` restored from `81d1b24` (tree clean afterwards): **`TOTAL: 2847 checks across 26 suites, 0 failure(s)`** at the branch head.

**Suites (Mac):** branch head `81d1b24`: **2847 checks, 0 failure(s)** (exit 0). Merged head (post-FF, re-run): **2847 checks, 0 failure(s)** (exit 0). (The "26 suites" label is the runner's known stale hardcoded string; the TOTAL line is authoritative.) **Win32/PC targets: NOT RUN** on macOS (house rule). Host portable suite NOT re-run — client-only Swift change with zero host drift. The PC was UNTOUCHED (Mac client-side fix; no remote operations).

**PENDING follow-up — the live `decoded>=1` gate (NOT run here):** after integration + deploy, the aligned E2E harness (scratch-only) connecting to the Windows Host should achieve client-side `decoded>=1` for the FIRST time (all prior gates ran `--no-decode`), AND the production client UI must no longer freeze under decode backpressure. Requires a PC cycle — batched per the standing batch rule; the runner/build verification of any host-side batch is likewise NOT RUN for this client-only merge.

**SEPARATE OPEN ITEM — P1 (NOT fixed here): AppleAVD HW decode throughput.** The underlying hardware decode slowness (0.1-1.4 fps in this environment vs ~45 fps in the V7 era) is a distinct root cause awaiting its own investigation. THIS fix removes the UI freeze + unblocks client-side `decoded>=1` verification; it does NOT restore decode throughput.

**House-rule checks:** Conventional Commits (`test`/`fix`/`docs` + this `docs(client)`); no secrets; client `docs/STATUS.md` updated in the same change (this record); the FIX child did not merge its own work (a separate INTEGRATION child reviewed, re-confirmed RED, FF-merged, pushed). Tree left clean.

## FIX-DECODE-OFF-MAIN (P0: main-thread decode feed freezes the runloop under VT backpressure) — ~~LOCAL/UNMERGED~~ SUPERSEDED by the MERGED (FF) record above (2026-12-14)

Branch `agent/C-MEDIA/FIX-DECODE-OFF-MAIN` (3 commits on base main
`a0868fe9134a184b3b8954db89bfe5fa9b4ced6a` — `git fetch` + `rev-parse`
verified at branch time). NOT merged — integration is a separate
child's job (orchestrator policy: the FIX child never merges its own
change). NOT deployed — the live client/Windows Host were NOT touched
(this is a Mac-side client change; no PC access).

**Defect (PROVEN by the prior read-only DIAG child — controlled probe
with the REAL production `VideoPipeline` + the REAL 60-AU fixture; do
NOT re-derive).** The macOS video decode path fed
`VideoPipeline.feed` on the MAIN thread (`AppController`
`channel.onFrame` → `DispatchQueue.main.async` → `pipeline.feed`).
`VTDecompressionSessionDecodeFrame` applies SYNCHRONOUS BACKPRESSURE
and blocked the feed thread 7-24 SECONDS on many frames because the
AppleAVD hardware decoder delivers only ~0.1-1.4 fps in this
environment (macOS 27.2.1, Apple M5 Pro). BOTH the E2E harness AND the
production client fed decode on the main thread, so these blocks
FREEZED THE MAIN RUNLOOP. One mechanism explains: (a) the harness
"hang" (main thread blocked → timeout-killed); (b) the user-reported
0.5-2.5 fps decode collapse (reproduced at 0.1-1.4 fps); (c) the
video latency (decode bottleneck → decoded-not-presented queue grows →
arrival-to-display latency balloons). The decode path is byte-identical
in harness and production — a PRODUCTION defect, not harness-only.

**Probe evidence for the fix shape:** feeding decode on a BACKGROUND
SERIAL QUEUE kept the main thread FULLY RESPONSIVE (timer kept
ticking) and achieved `decoded>=1` in 7.7 s even with the slow HW
decoder (DIAG run; not re-run here).

**Fix (P0 — the off-main-thread feed; probe-validated shape).**
- `Sources/RemoteWindowsApp/App/AppController.swift`: added a
  dedicated background SERIAL decode queue
  (`decodeQueue`, label `remotewindows.video.decode`, qos
  `.userInitiated`); `channel.onFrame` now dispatches
  `pipeline.feed` onto it instead of `DispatchQueue.main.async`.
  Serial = frame ordering into the VT session preserved (the channel
  delivers in order; a concurrent queue would reorder).
- Presentation/render UNCHANGED and still on the main thread: the
  pipeline's output handler still hops `noteDecode` →
  `VideoFrameSink.present` (CAMetalLayer) via `DispatchQueue.main`.
  Only the FEED moved off-main.
- `Sources/RemoteWindowsCore/Video/VideoPipeline.swift`: thread-
  contract docs updated (the stale "called on the main thread" MARK +
  `feed`/`resetDecoders`/`FrameMetricsTracker` comments now state the
  off-main serial-queue contract). Comment-only — NO logic change.
- `Sources/RemoteWindowsMediaProbe/main.swift`: the headless probe
  (repo-tracked decode-verification tooling, RW-C-006 lineage) had the
  same main-thread feed citing "the production path's contract" —
  aligned to the same serial-queue shape so the follow-up gate does
  not re-experience the freeze through the probe.
- E2E harness (`~/.hermes/cache/scratch/rwh-e2e-harness`, NOT in the
  repo — scratch-only test tooling): aligned identically (serial
  `decodeQueue`; the main-thread pump/verification accounting
  unchanged). No repo commit for the harness.

**Thread-safety review (prerequisite — conclusion: feed off-main on a
serial queue is SAFE; no gap found, no code fix needed).**
- (a) All `VideoPipeline` shared state (`sessions`, `sinks`, per-
  session counters/`lastFedFrameSeq`) is guarded by the pipeline
  `NSLock`; `FrameMetricsTracker` has its own lock. Lock order is
  consistent (pipeline lock → metrics lock; the tracker never calls
  back into the pipeline) — no inversion.
- (b) `VTDecompressionSessionCreate` and `VTDecompressionSession-
  DecodeFrame` are called WITHOUT the pipeline lock held (the lock is
  taken only for short state reads/writes around them) — a 7-24 s
  backpressure block on the decode queue never blocks main-thread
  `metrics()`/`frameMetrics()`/`register()`/`remove()`/`resetDecoders()`
  callers. Background-queue decode is the standard/recommended VT
  pattern (Apple samples decode off-main); the main-thread feed was the
  anomaly.
- (c) The output handler runs on the VT internal queue and only calls
  the lock-guarded `noteDecoded`, then hops presentation to main via
  `DispatchQueue.main.async { noteDecode(...) }` — correctly
  dispatched, unchanged.
- (d) No hidden main-thread assumptions in `feed`: the captured-session
  design (RW-C-015) already attributes late completions to the fed
  `StreamSession` (never a by-windowID re-lookup), so a completion
  landing after `resetDecoders()`/`remove()` settles on the OLD
  (released) session — the off-main feed introduces no new teardown
  race beyond what that design already covers.

**Testing (TDD-pragmatic — no fake RED).** The defect is a main-thread
freeze under 7-24 s synchronous decode backpressure from the REAL HW
decoder — not reproducible at unit-test scale without the real
fixture + the slow AppleAVD environment (the DIAG needed the real
60-AU fixture + a controlled probe). New suite
`Tests/RemoteWindowsAppTests/VideoDecodeFeedSuite.swift` (2 cases):
1. `appControllerDecodeFeedDispatchIsOffMain` — GENUINE
   DISCRIMINATOR: a source-shape pin on `AppController.swift` (the
   test target cannot import the App executable target, so the
   dispatch site — the defect itself — is pinned at source level).
   VERIFIED RED pre-fix: `TOTAL: 2846 checks across 26 suites, 2
   failure(s)` — "the onFrame feed dispatch must NOT hop onto the main
   thread" + "a dedicated serial decode queue ... must be declared".
   PASSES post-fix.
2. `offMainThreadFeedDecodesFixtureAndKeepsMainResponsive` —
   REGRESSION GUARD (passes pre-fix by design — `VideoPipeline.feed`
   was already thread-safe; the defect was the DISPATCH). Feeds the
   REAL fixture's first 3 access units from a background serial queue
   through the production `VideoPipeline` (the exact post-fix
   production shape): all frames resolve exactly once (FR-06 FIFO
   hygiene across threads), `decoded>=1`, every decoded frame
   presented, presentation on the MAIN thread, main runloop keeps
   turning. Guards against a future re-coupling of feed to main or a
   deadlock in the off-main path.
- Client suite post-fix: `swift build` → Build complete! (also
  `swift build -c release` → Build complete! — the suite is
  DEBUG-only per house convention); `swift run RemoteWindowsAppTests`
  → `TOTAL: 2847 checks across 26 suites, 0 failure(s)`, exit 0
  (the "26 suites" label is the runner's known stale hardcoded string;
  30 suite arrays are registered — authoritative count is this line).
  Pre-fix baseline with the new tests: 2846 checks / 2 failures (the
  discriminator); pre-existing baseline 2837 checks. NO regressions.
- Protocol: UNCHANGED — `remote_windows.proto` sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  re-verified byte-identical (host canonical + client pinned snapshot)
  at the branch head. Client-internal threading change only. No
  user-facing string change (no L10n edit). No secrets.

**Ownership note:** the change lands in `RemoteWindowsApp` (table:
C-FOUND + module owners) and `RemoteWindowsCore/Video` + the media
probe (RW-C-006/012/015 C-MEDIA lineage). The branch name follows the
C-MEDIA decode-path lineage precedent (cf. `agent/C-MEDIA/FIX-MEDIA-
COUNTER-DESYNC`); file-level ownership adjudication is the
INTEGRATOR's call per house policy.

**PENDING follow-up — the live `decoded>=1` gate (NOT run here).**
After integration + deploy, the aligned harness connecting to the
Windows Host should achieve client-side `decoded>=1` (the main thread
no longer blocks; decode proceeds on the serial queue even though the
HW decoder is slow) — the FIRST time client-side decode can be
verified end-to-end (all prior gates ran `--no-decode`). The
production client UI no longer freezes when decode backpressure
occurs.

**SEPARATE OPEN ITEM — P1 (NOT fixed here): AppleAVD HW decode
throughput.** The underlying hardware decode slowness (0.1-1.4 fps in
this environment vs ~45 fps in the V7 era) is a distinct root cause
awaiting its own investigation. THIS fix removes the UI freeze +
unblocks client-side `decoded>=1` verification; it does NOT restore
decode throughput.

## FIX-MEDIA-COUNTER-DESYNC (P2 media-channel death on DPI/geometry re-announce) — INTEGRATION MERGE RECORD: MERGED (FF) @ `0fe6f53ae87b44c73bba1bd4e88006349c47b154` (2026-12-13)

**MERGED (FF) to main @ `0fe6f53ae87b44c73bba1bd4e88006349c47b154`** (base `d1a5b5fce9ca427763ffc442561642992e0e40a6`, unchanged on origin at fetch time — `git fetch` + `rev-parse` confirmed main had NOT moved) — independent INTEGRATION review + re-verification; branch head == merged head (fast-forward, no merge commit). The fix record (defect, live evidence, root cause, TDD evidence) is the section BELOW this record; its LOCAL/UNMERGED header is SUPERSEDED by this record. Branch `agent/C-MEDIA/FIX-MEDIA-COUNTER-DESYNC` pushed to origin and LEFT in place for the record; main pushed. Commits: `bda9c39e6753b615fd3e06a44270e2bed399f6de` (test RED), `306e8b3d9267146af14178d85b0e2805a52c380f` (fix + comment corrections), `0fe6f53ae87b44c73bba1bd4e88006349c47b154` (docs fix record + host STATUS P2 annotations).

**Scope CONFIRMED (full diff `d1a5b5f...0fe6f53`, 6 files, +345/−27):** client `Sources/RemoteWindowsCore/Media/MediaStreamState.swift` (the ONLY production-logic file), `Sources/RemoteWindowsApp/App/AppController.swift` + `Sources/RemoteWindowsCore/Windows/RemoteWindowRelationshipCoordinator.swift` (BOTH comment-only — verified hunk-by-hunk: no logic change; `captureSurfaceChanged` still compares width/height/DPI), `Tests/RemoteWindowsAppTests/MediaStreamSuite.swift` (the 2 new cases), client `docs/STATUS.md` (fix record), host `docs/STATUS.md` (docs-only P2 RESOLVED annotations). ZERO drift in `remote-windows-host/` CODE and ZERO in `protocol/` (`git diff --name-only` filtered to host non-docs paths EMPTY). Protocol byte-identical: `remote_windows.proto` sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f` re-verified at the branch head (64-hex content hash, verified separately from the 40-hex commit sweep). No harness/scratch files in the repo (the harness lives in `~/.hermes/cache/scratch/rwh-e2e-harness`, NOT the repo — diff grep clean). No secrets/PII/window titles in any new surface (grep sweep clean; test fixtures use a derived test session key + synthetic UUID window ids; the only machine names cited are the stock DESKTOP-PC/charmap from the pre-existing live gate record, which are context lines not new text). All distinct 40-hex tokens in the diff swept and `git rev-parse --verify <sha>^{commit}` OK.

**Design adjudications (all APPROVED):**
- **(a) Chokepoint counter-preserving upsert in `MediaStreamState.register` — APPROVED.** This is the single place the per-connection GCM receive counter lives, so fixing it there heals ALL callers at once (AppController announce+update, the media probe, the E2E harness) with NO call-site changes. Code-verified at the branch head: `register` checks `byWindowID[windowID]` under the lock and returns the existing entry UNCHANGED (preserving `packetCounter` + cipher + frame tracking); a re-check under the lock after key derivation keeps the FIRST entry so a concurrent register (receive path runs on the channel queue) can never replace a live entry / reset its counter. The cipher key + nonce_prefix are deterministic functions of (session_key, window_id), so the preserved entry's cipher is identical to a fresh derivation — no behavioral difference for a genuinely fresh registration. Option (b) (AppController call-site change) proved UNNECESSARY: the decode-pipeline refresh on surface change was ALREADY a separate `pipeline.register` call, so no call-site edit was needed — confirmed by reading the AppController hunks (comment-only).
- **Over-preservation guard — CONFIRMED (no leak into fresh registrations).** The counter still restarts at 0 ONLY on a genuinely fresh registration: a window id not yet registered, a re-register after `remove()` (remove drops the entry, so the next register is fresh), or a FRESH `MediaStreamState` (a new media connection — what `buildMediaChannel`/`MediaReconnectController` create on (re)connect), matching the Host's per-connection reset (PROTOCOL §9.4/§9.5 tie the reset to (re)connection only). The guard case `newWindowAndFreshConnectionStartCounterAtZero` asserts all three and is GREEN post-fix (it PASSES pre-fix BY DESIGN — it is not a RED discriminator).
- **Host is protocol-correct, UNCHANGED.** The Windows Host's per-connection `packet_counter` does NOT reset on an in-connection geometry recreate; no host code change and no protocol change are warranted. The false-premise client comments (asserting the Host resets a per-stream counter on `geometryChanged`) are corrected docs-only.

**RED independently re-confirmed (house standard, at the exact branch head `0fe6f53` with a clean tree):** the single production-logic file `MediaStreamState.swift` reverted to the pre-fix base (`git checkout d1a5b5f -- .../MediaStreamState.swift`; the AppController/Coordinator comment-only changes and the branch test file KEPT), rebuild, `swift run RemoteWindowsAppTests`: the discriminator FAILED for the right reason — verbatim: `FAIL [surfaceChangeReannouncePreservesGCMCounter] .../MediaStreamSuite.swift:383 packetCounter survived the surface-change re-announce (must NOT reset to 0) expected 5, got 0` and `...MediaStreamSuite.swift:404 packet sealed with the continuing counter failed GCM auth (tampered) after a surface-change re-announce — the client reset its packetCounter (this is the authenticationFailed channel-kill)`. (`TOTAL: 2835 checks across 26 suites, 3 failure(s)` on the confirming re-run — the guard case `newWindowAndFreshConnectionStartCounterAtZero` PASSED pre-fix by design, so only the discriminator's 2 assertions fail; a first RED pass additionally caught one unrelated pre-existing `vtDecodeOutputIsBGRAMatchingThePresentationShader` 30 s VT-decode timeout flake, which did NOT recur on re-run and is inert w.r.t. this client-only counter fix.) Production file restored from `0fe6f53` (`git checkout 0fe6f53 --` same file; tree clean afterwards): **`TOTAL: 2837 checks across 26 suites, 0 failure(s)`** — both new cases PASS (`PASS surfaceChangeReannouncePreservesGCMCounter`, `PASS newWindowAndFreshConnectionStartCounterAtZero`). Matches the fix record's claimed RED set exactly.

**Suites (Mac):** Client `cd remote-windows-client && swift build && swift run RemoteWindowsAppTests` — branch head `0fe6f53`: **2837 checks, 0 failure(s)** (+ `swift build -c release` → Build complete!, clean). Merged head (post-FF, re-run): **2837 checks, 0 failure(s)**. Host portable suite re-run at merged head (`cmake --build remote-windows-host/build -j && ctest --test-dir remote-windows-host/build --output-on-failure`): **496/496 passed, 0 failed** (28.24 s) — no host-side breakage (fix is client-only Swift). **Win32/Windows app targets: NOT RUN** on macOS (house rule — do not compile on macOS). **PC live: NOT RUN** — the PC was untouched; live verification of the DPI flip-flop signature is BATCHED with the next gate cycle per the standing batch rule.

**Expected LIVE signature for the next batched gate:** a window DPI/geometry flip-flop (charmap 150→100→150, or harness Phase 5.5 with `dpiScalePercent` toggled away and back) → window re-announce → **NO `CHANNEL_CLOSED`**; the affected window's decoded frame count keeps increasing across the flip (decode resumption relies on the Host's SCHEDULED IDR, ~2 s GOP). Pre-fix signature: `CHANNEL_CLOSED reason=authenticationFailed(<streamId>)` 3–24 ms after the flip re-announce, killing all video. **A reappearing `authenticationFailed` after a surface flip = REGRESSION of this fix** (re-confirm by reverting the `register` upsert hunk of `306e8b3`).

**House-rule checks:** Conventional Commits (`test`/`fix`/`docs` + this `docs(client)`); no secrets; docs/STATUS.md updated in the same change (this record); the FIX child did not merge its own work (separate INTEGRATION child reviewed, re-confirmed RED, FF-merged, pushed). Tree left clean.

## FIX-MEDIA-COUNTER-DESYNC (P2 media-channel death on DPI/geometry re-announce) — ~~LOCAL/UNMERGED~~ SUPERSEDED by the MERGED (FF) record above (2026-12-13)

Branch `agent/C-MEDIA/FIX-MEDIA-COUNTER-DESYNC` (2 code commits on base main
`d1a5b5fce9ca427763ffc442561642992e0e40a6`). NOT merged — integration is a
separate child's job (orchestrator policy: the FIX child never merges its own
change); re-verify at the exact branch head. Commits:
`bda9c39e6753b615fd3e06a44270e2bed399f6de` (RED test) →
`306e8b3d9267146af14178d85b0e2805a52c380f` (fix) → this record (docs).
Client-only, protocol-compliant: `git diff` shows ZERO drift in
`remote-windows-host/` + `protocol/` except the two host-STATUS P2 pointer
annotations below; `remote_windows.proto` sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
byte-identical, re-verified.

**Defect (P2, live 4x).** The media channel died
`CHANNEL_CLOSED reason=authenticationFailed(<streamId>)` 3–24ms after a
window DPI/geometry re-announce, killing ALL video for the session; streamIds
42722/60779/42632/62227 each decode exactly to their re-announcing window
(first 2 bytes of sha256(window_id UTF-8) LE, PROTOCOL §9.4). Production
recovered via RW-C-015 auto-reconnect, but every DPI flip forced a full
channel drop + reconnect (visible video interruption) and a sustained
flip-flopper could exhaust the 5-attempt budget → mediaLost. Recorded in
host docs/STATUS.md (gate record: `authenticationFailed(42722)` at harness
t=278056ms after charmap dpi 150→100→150; charmap decode truncated to 40).

**Root cause (client-side AES-256-GCM nonce-counter desync; the HOST is
protocol-correct).** §9 media crypto is per-stream AES-256-GCM,
nonce = nonce_prefix(8) || packet_counter(u32 LE). The Windows Host seals
each packet with a PER-CONNECTION counter (`ConnStream::packet_counter`,
media_server.hpp:221 / media_server.cpp:559) that starts at 0 on a new media
connection and is NEVER reset on a geometry/DPI recreate — PROTOCOL §9.4/§9.5
tie the counter reset to (re)connection only (verified by exhaustive grep:
the only other reset is stream_registry.cpp:22, a registry-level field NOT
used on the wire). The macOS Client, on a window re-announce whose capture
surface changed (width/height/DPI), re-registered the stream cipher
(`AppController.handleWindowAnnounce`/`handleWindowUpdate` →
`streamState.register`), and `MediaStreamState.register` REPLACED the
StreamEntry with a fresh `packetCounter = 0`. Client receive counter reset to
0 while the Host's counter was at K>0 → the next Host packet (sealed with
counter K) failed GCM tag verification (`MediaHandshake` maps
`MediaAeadError` → `failConnection(.authenticationFailed(streamId))`) →
channel closed. The cipher key + nonce_prefix derive from (session_key,
window_id) and are STABLE for the window's life — only the counter must
persist. Client comments asserting the Host resets a per-stream counter on
geometryChanged were a FALSE PREMISE (corrected here).

**Fix — `MediaStreamState.register` is now an idempotent, counter-preserving
upsert** (`Sources/RemoteWindowsCore/Media/MediaStreamState.swift`).
Re-registering a window already registered on the SAME MediaStreamState
returns the existing StreamEntry UNCHANGED — preserving `packetCounter` (and
cipher + frame tracking); a re-check under the lock ensures a concurrent
register never replaces a live entry. The counter still restarts at 0 ONLY on
a genuinely fresh registration: a window id not yet registered, a re-register
after `remove()`, or a FRESH MediaStreamState (a new media connection — what
`buildMediaChannel`/`MediaReconnectController` create on (re)connect),
matching the Host's per-connection reset. Shape rationale (single chokepoint
where the counter lives): ALL callers benefit at once (AppController
announce+update, the media probe, the E2E harness) with NO call-site changes;
the cipher is a deterministic function of (session_key, window_id), so the
preserved entry's cipher is identical to a fresh derivation. The decode-
pipeline refresh (fresh VideoToolbox session on surface change) was ALREADY a
separate call (`pipeline.register` at AppController :2137/:2185/:2225) and is
unchanged — the Host's recreation emits a new in-band keyframe (§9.5). Also
corrected the false-premise comments: `MediaStreamState.swift` (packetCounter
+ register docs), `AppController.swift` (handleWindowAnnounce +
handleWindowUpdate), `RemoteWindowRelationshipCoordinator.swift`
(captureSurfaceChanged doc — LOGIC unchanged: still compares
width/height/DPI; a DPI change still refreshes the decode pipeline).

**TDD evidence.** RED (commit `bda9c39`, test-only, pre-fix production
code): two new cases in `Tests/RemoteWindowsAppTests/MediaStreamSuite.swift` —
`surfaceChangeReannouncePreservesGCMCounter` (register → feed N=5 packets →
re-register (the surface-change re-announce) → feed a packet sealed with the
CONTINUING counter 5 → assert it decrypts + the counter persists 5→6) and
`newWindowAndFreshConnectionStartCounterAtZero` (over-preservation guard: a
NEW window, a re-register after `remove()`, and a FRESH MediaStreamState all
start at 0). Verbatim RED failures:
`FAIL [surfaceChangeReannouncePreservesGCMCounter] ...MediaStreamSuite.swift:383 packetCounter survived the surface-change re-announce (must NOT reset to 0) expected 5, got 0`
and `...MediaStreamSuite.swift:404 packet sealed with the continuing counter failed GCM auth (tampered) after a surface-change re-announce — the client reset its packetCounter (this is the authenticationFailed channel-kill)`;
`TOTAL: 2835 checks across 26 suites, 3 failure(s)` (the guard case PASSED
pre-fix by design). GREEN (commit `306e8b3`): both cases PASS;
`TOTAL: 2837 checks across 26 suites, 0 failure(s)` (+2 = the previously
aborted case now runs to completion; the "26 suites" label is the
pre-existing stale literal at main.swift:50 — 29 suites are registered);
`swift build -c release` → `Build complete! (9.37 sec)`.

**Re-verify.** Client: `cd remote-windows-client && swift build &&
swift run RemoteWindowsAppTests` → 2837 checks, 0 failures; release build
clean. Host portable suite re-run (the fix touches RemoteWindowsCore/Media):
`cmake --build remote-windows-host/build -j && ctest --test-dir
remote-windows-host/build --output-on-failure` → **496/496 passed**
(28.13s) — no host-side breakage (fix is client-only Swift). Win32/Windows
app targets NOT RUN on macOS (house rule).

**Harness alignment (scratch tool `~/.hermes/cache/scratch/rwh-e2e-harness`,
NOT the repo).** (a) Re-copied the fixed RemoteWindowsCore (diff vs
production: EMPTY) + `swift build` clean — the harness inherits the fix.
(b) Kept the `registeredSurfaces` guard as defense-in-depth (it also avoids
pointless decode-session churn on identical-surface re-announces, mirroring
production's `needsCipherRegistration` skip) — comment updated: counter
preservation is now guaranteed by the production fix. (c) NEW Phase 5.5 DPI
flip-flop scenario (`runDpiFlipFlop`): mid-stream, re-announces the primary
window TWICE through the production-equivalent `onWindowAnnounce` path with
`dpiScalePercent` toggled away and back (charmap-style 150→100→150), sends
keystrokes to keep pixels changing, then asserts PASS = channel still open +
no close reason + decrypted-frame ticks increased + decoded frame count
increased; emits a `DPI_FLIP_FLOP` EV line and report fields `dpi_flip_flop`
+ `frame_ticks` (new per-window counter incremented in `channel.onFrame`).
Decode resumption after the pipeline re-register relies on the Host's
SCHEDULED IDR (~2s GOP, media_server.cpp) — the 8s settle window covers it.
Binary smoke-checked (usage path, exit 1). Live run batched with the next
gate cycle (PC untouched).

**Live signature for the next batched gate.** DPI flip-flop (charmap
150→100→150, or harness Phase 5.5 with changed `dpiScalePercent`) → window
re-announce → NO `CHANNEL_CLOSED`; the affected window's decoded frame count
keeps increasing across the flip. Pre-fix: `CHANNEL_CLOSED
reason=authenticationFailed(<streamId>)` 3–24ms after the flip re-announce.
A reappearing `authenticationFailed` after a surface flip = regression of
this fix.

**Follow-ups.** (1) CONTRACT-owned, docs-only, out of scope here: clarify
PROTOCOL.md §9.4 to state the per-connection counter does not reset on an
in-connection geometry recreate. (2) Live verification of the flip-flop
signature in the next batched gate run. (3) Pre-existing cosmetic: stale
"26 suites" label at Tests/RemoteWindowsAppTests/main.swift:50.

## HI-BOX-MENUBAR-TRAY (issue #13 "unable to open tray from a rwc") — MERGED (FF) (2026-12-09)

Branch `agent/C-FOUND/HI-BOX-MENUBAR-TRAY` (1 commit on base main
`2725959f1db5302131a9abbeb8881cdc270e0e8b`: `8579118655daf3a0021e1423bc5ab1a8584fb249`
"feat(client): menu-bar (tray) presence for the macOS Client
(HI-BOX-MENUBAR-TRAY, issue #13)") — **MERGED (FF)** (INTEGRATION,
2026-12-09): main fast-forwarded from `2725959` to `8579118`
(merge-base == pre-merge main; zero conflicts; 6 files, +529/−0, ALL
client-tree; zero host-tree / protocol edits — `git diff --name-only
2725959..8579118 -- remote-windows-host` EMPTY; protocol sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
re-hashed and verified byte-identical on BOTH trees at the working tree
AND at the branch tip via `git show | shasum`). The branch was pushed
to origin for preservation before the merge. This merge record is a
docs-only commit on top; its own SHA follows this line (house pattern).
The fixer's LOCAL/UNMERGED entry below is SUPERSEDED by this record.

**Re-verify (INTEGRATION, clean rebuild at the EXACT tip `8579118`,
`.build` wiped, throwaway worktree):** `swift build` → Build complete!
(31.04 sec), exit 0. `swift build -c release` → Build complete!
(29.48 sec), exit 0. `swift run RemoteWindowsAppTests` → `TOTAL: 2828
checks across 26 suites, 0 failure(s)`, exit 0 — matches the fixer's
report (baseline 2771 + 57 new MenuBarStateSuite checks; no regression).
Win32 host targets: NOT RUN on macOS by design (client-only diff; no
Windows runner re-run needed). (`swift test` "no tests found" — the
documented CLT behavior, not a failure. The runner's "26 suites" label
is a PRE-EXISTING stale hardcoded literal at
Tests/RemoteWindowsAppTests/main.swift:50 — 29 suites are actually
registered; cosmetic, out of scope.)

**Review verdicts (file-by-file at the tip, not from the report):**
- **No-new-wire-message — CONFIRMED (the key safety property).** The
  tray's Disconnect item targets the EXISTING `disconnectAction`
  (AppController.swift:608 `#selector(disconnectAction)` → :1093
  `@objc private func disconnectAction() { client.disconnect() }` →
  SignalingClient.swift:267 `public func disconnect()`). Zero protocol
  change, zero new wire fields — the alternative interpretation
  (remote host-tray control over the wire) would have needed a
  CONTRACT change and brushed AGENTS.md rule 5; the chosen additive
  client-side interpretation avoids it entirely.
- **Fix correctness — ACCEPT.** (a) `MenuBarStateModel.snapshot`
  (Sources/RemoteWindowsCore/MenuBar/MenuBarState.swift) is the right
  testable seam (pure, AppKit-free, Core — house convention for
  headless-testable client models) and the mapping is COMPLETE over all
  6 `SignalingState` cases: the Swift `switch` has no `default`, so
  exhaustiveness is compile-time-guaranteed (a future case addition
  breaks the build rather than silently mapping wrong). The Streaming
  refinement refines ONLY `.paired` on an open media channel, sourced
  from the same live state `refreshMediaLabel` reads
  (AppController.swift:649-653
  `mediaReconnect.currentChannel?.state == .open`). (b) Wiring:
  `installMenuBar()` is idempotent (`guard statusItem == nil`, :583)
  and called AFTER the UI is built at the end of `showMainWindow()`
  (:548), so the first `refreshMenuBar()` mirrors live state;
  `refreshMenuBar()` (:635) is hooked into the EXISTING state-change
  points only — end of `refreshUI()` (:1678, fed by the
  `SignalingClient.onStateChanged` hop at :304-309) and end of
  `refreshMediaLabel()` (:2531, at the media open/close change points
  :1931/:1984/:2028) — NO polling, no missed transitions (all
  SignalingState transitions fire `onStateChanged`). `deinit` nils the
  status item before the client teardown (:378). (c) Show Window
  (`menuBarShowWindowAction`, :660-667): `NSApp.activate(ignoringOtherApps:)`
  + `makeKeyAndOrderFront` on the live window, else re-create via the
  existing `showMainWindow()` path (:665) — coherent with the existing
  re-create idiom (`isReleasedWhenClosed = false`, `window` reassigned).
  (d) Quit: `#selector(NSApplication.terminate(_:))` with target nil →
  the responder chain reaches NSApp — sound with no main menu. (e)
  Regression risk: purely additive — the only edits to existing code
  are the new properties, the `deinit` line, the `installMenuBar()`
  call, and the two `refreshMenuBar()` hooks; no existing path altered.
- **Show-Window-recreate reachability — FINDING, recorded as follow-up
  (NOT merge-blocking, per the review mandate).** Pre-existing and
  UNCHANGED by this diff: `applicationShouldTerminateAfterLastWindowClosed`
  returns `true` (AppDelegate.swift:11-13) and closing the main window
  disconnects (`windowWillClose`, AppController.swift:2544-2550). So
  when the main window is the LAST window, closing it terminates the
  app and the tray dies with it — the re-create branch is UNREACHABLE
  in that scenario. It is reachable only when video windows keep the
  app alive after the main window closed (the pre-existing scenario the
  code comment cites) — and there the session was already disconnected
  by `windowWillClose`, so the re-created window honestly shows
  "Disconnected". A persistent menu-bar-resident mode (LSUIElement /
  terminate-after-last-window=false) is a Phase-2 product decision.
- **RED honesty — ACCEPT, independently reproduced.** The INTEGRATION
  step re-ran the probe in a throwaway worktree at `8579118` with the
  `MenuBarStateModel.snapshot` seam flipped to the pre-fix behavior
  (every state → disconnected, all items disabled): the suite genuinely
  FAILS — `TOTAL: 2828 checks across 26 suites, 33 failure(s)`, exit
  1, verbatim e.g. `FAIL [rejectedAndLockedMapToTheirStatuses]
  …MenuBarStateSuite.swift:92 expected menubar.status.locked, got
  menubar.status.disconnected` and `:116 Show Window enabled in
  disconnected`. The fixer's report quotes 48 failures under THEIR flip
  shape; this probe's flip kept the composed statusText coherent, so
  the count differs — the load-bearing fact is identical: the suite
  fails under pre-fix behavior, so the 57 checks are a real behavioral
  pin of the Core contract, not tautologies. Worktree restored clean.
- **L10n / rule 3 — ACCEPT.** All 9 new keys present in the committed
  `Sources/RemoteWindowsCore/Resources/Localizable.en.json` (the real
  centralized table — the task packet's RemoteWindowsApp/Resources path
  does not exist; the #12 keys landed here too) and ALL used: the 7
  status keys via `MenuBarStateModel` (`statusKey` + composed
  `statusText`, never shown raw), `menubar.showWindow` +
  `menubar.quitFormat` in `installMenuBar` (:600, :616-619). The tray's
  Disconnect item REUSES the existing `disconnect.button` key (:607).
  No hardcoded user-facing strings in the wiring (the only literals are
  the " — " separator — matching the existing `statusText(for:)`
  inline-separator idiom — and the SF Symbol name). The suite pins key
  resolution (`everyEmittedStatusKeyResolvesInResources` — a missing
  key falls back to itself and fails; `menuActionKeysResolve`).
- **Scope/conventions — ACCEPT.** C-FOUND owns `Sources/RemoteWindowsApp/`;
  the Core addition follows the #12 precedent (testable client models in
  RemoteWindowsCore, purely additive). Docs SHA-citation sweep: the
  single 40-hex token in the new STATUS lines (`2725959f…`) resolves
  via `git rev-parse --verify`. Secret scan of the 6-file diff: zero
  hits beyond prose. STATUS.md LOCAL/UNMERGED entry present and
  coherent (now superseded above).

**FOLLOW-UPS (recorded, not merge-blocking):**
1. **Visual tray interaction is NOT RUN headless** (CLT, no display) —
   the status item's appearance and the Show Window / Disconnect / Quit
   behaviors are code-reviewed only. Post-deploy live E2E at the Mac
   mini MUST confirm: the `desktopcomputer` template icon appears in
   the menu bar; the status line tracks Disconnected/Connecting/Pairing/
   Paired/Streaming/Rejected/Locked; Show Window raises (or re-creates)
   the window; Disconnect tears the session down; Quit terminates.
2. **The tray exists only while the app runs.** Pre-existing, unchanged:
   the app terminates after the last window closes
   (AppDelegate.swift:11-13) and closing the main window disconnects
   (windowWillClose) — so the Show-Window re-create path is reachable
   only in the video-windows-keep-the-app-alive scenario (see finding
   above). A persistent menu-bar-resident mode (LSUIElement /
   terminate-after-last-window=false) is a Phase-2 product decision.
3. **The Quit key-equivalent ("q") may only fire while the status menu
   is open** — the app has no main menu for global key handling.
   Clicking Quit always works; this is a known AppKit limitation of a
   status-item-only app, not a defect.
4. **The runner's "26 suites" label is a pre-existing stale hardcoded
   literal** (main.swift:50; 29 suites registered) — cosmetic, flagged
   in the #12 record too; out of scope here.
5. **The fix is NOT yet deployed** — the live client (PID 82987) still
   runs the pre-fix binary; a redeploy at a merged SHA (package_app.sh
   flow) is required before the user sees the tray. The live host+client
   session (Windows Host PID 10428) was NOT disturbed during integration.

## HI-BOX-MENUBAR-TRAY (issue #13 "unable to open tray from a rwc") — LOCAL/UNMERGED (2026-12-09) [SUPERSEDED by the MERGED record above]

Branch `agent/C-FOUND/HI-BOX-MENUBAR-TRAY` (1 commit on base main
`2725959f1db5302131a9abbeb8881cdc270e0e8b`). NOT merged — integration
is a separate child's job (orchestrator policy: the FIX child never
merges its own change). NOT deployed — the live client (PID 82987) and
Windows Host (PID 10428) were NOT disturbed; the running app still
carries the pre-fix behavior until a redeploy at a merged SHA.

**Diagnosis — the client had NO menu-bar presence at all (code-first).**
User symptom (verbatim): "unable to open tray from a rwc." rwc = the
Remote Windows Client (macOS). The #12 diagnosis grep confirmed there
is no `NSStatusItem` and no `NSMenu`/`mainMenu` anywhere in the client
tree — the user had no tray to open (the #12 follow-ups named the
menu-bar entry point as client issue #13, a separate task). The
alternative interpretation (remote host-tray control over the wire)
would need a CONTRACT change and brushes AGENTS.md rule 5 — out of
scope; NO new wire message was added (Disconnect reuses the existing
client-side teardown). Confidence: high (file:line-provable); no live
repro performed (the live session must not be disturbed).

**Fix — an additive `NSStatusItem` menu-bar presence** (the app keeps
its window + Dock icon; no LSUIElement, no packaging change):
- **Testable model in RemoteWindowsCore** (house convention — the
  headless Core-only harness cannot exercise AppKit):
  `Sources/RemoteWindowsCore/MenuBar/MenuBarState.swift` —
  `MenuBarStateModel.snapshot(signaling:mediaStreaming:)` maps the
  client's EXISTING session/connection state (`SignalingState` + the
  §9 media-channel state — no invented states) to an Equatable
  `MenuBarSnapshot`: status-line L10n key + composed text
  ("<app title> — <state>") + per-item enablement. Mapping:
  disconnected → "Disconnected" (Disconnect DISABLED — mirrors the
  main window's button, `state != .disconnected`); connecting →
  "Connecting…"; pairing → "Pairing…"; paired → "Paired", refined to
  "Streaming" iff the media channel is OPEN
  (`mediaReconnect.currentChannel?.state == .open` — the same source
  `refreshMediaLabel` reads); rejected → "Rejected"; locked →
  "Locked". Show Window + Quit always enabled.
- **Thin AppKit wiring in `AppController`** (C-FOUND-owned):
  `installMenuBar()` (called from `showMainWindow()`, idempotent)
  builds the status item (SF Symbol `desktopcomputer`, template image
  — the same idiom as the favorites star; deployment target macOS 13)
  + the menu: disabled status-line header; "Show Window"
  (`NSApp.activate` + `makeKeyAndOrderFront`, or re-create via the
  existing `showMainWindow()` path if the window was closed);
  "Disconnect" (the EXISTING `disconnectAction` →
  `SignalingClient.disconnect` — no new wire message); "Quit"
  (`NSApp.terminate` — the app has NO main menu, so the tray is its
  only Quit affordance). `refreshMenuBar()` mirrors a snapshot onto
  the items, hooked into the EXISTING state-change points —
  `refreshUI()` (the `onStateChanged` hop) and `refreshMediaLabel()`
  (media-channel open/close) — NO polling.
- **All user-facing strings via the centralized resources** (rule 3):
  9 new keys in `Sources/RemoteWindowsCore/Resources/
  Localizable.en.json` (`menubar.status.disconnected`,
  `menubar.status.connecting`, `menubar.status.pairing`,
  `menubar.status.paired`, `menubar.status.streaming`,
  `menubar.status.rejected`, `menubar.status.locked`,
  `menubar.showWindow`, `menubar.quitFormat`); the tray's Disconnect
  item REUSES the existing `disconnect.button` key (same action, same
  words — no duplicate resource). (The task packet's
  "RemoteWindowsApp/Resources" path does not exist — the real
  centralized table is the Core one, where the #12 keys landed.)

**TDD (seam-then-flip, the proven #12 pattern — RED verified at
runtime, not assumed).** `MenuBarStateSuite` (11 cases, 57 checks)
pins the intended mapping; the model was first introduced with a
pre-fix-behavior seam (every state → disconnected, all items
disabled) so the suite compiles and FAILS at runtime rather than as a
compile error. Verbatim RED (seam in place, before the L10n keys +
real mapping): `TOTAL: 2828 checks across 26 suites, 48 failure(s)`,
exit 1 — e.g. `FAIL [connectingMapsToConnectingStatus] … expected
menubar.status.connecting, got menubar.status.disconnected`. GREEN
after flipping the seam + adding the keys: `swift build` → Build
complete!, exit 0; `swift run RemoteWindowsAppTests` → `TOTAL: 2828
checks across 26 suites, 0 failure(s)`, exit 0 (baseline 2771 + 57
new checks; no regression). `swift build -c release` (all targets) →
exit 0. (`swift test` exits 1 "no tests found" — the documented CLT
behavior, no XCTest target; the authoritative runner is the debug
executable. The runner's "26 suites" label is a PRE-EXISTING stale
hardcoded literal — 29 suites are registered after this change; the
check count is authoritative, per the #12 merge record's cosmetic
note.)

**Honest limitations.** AppKit visibility is NOT exercisable headless
(CLT, no display) — the tray icon/menu rendering is code-reviewed
only; the tests pin the Core state that DRIVES it (house convention —
the same limitation the #12 record notes for the AppKit renderer).
Closing the main window still disconnects the session (`windowWillClose`,
pre-existing) and the app still terminates after the last window
closes (`applicationShouldTerminateAfterLastWindowClosed`,
pre-existing, unchanged) — the tray is additive, not a background-mode
change. NOT RUN on a display: the visual tray interaction needs a
human at the Mac mini (or the integrator's E2E pass).

**Ownership scope.** C-FOUND (`Sources/RemoteWindowsApp/` owner; the
Core addition follows the #12 precedent of testable client models in
RemoteWindowsCore). Files:
`Sources/RemoteWindowsCore/MenuBar/MenuBarState.swift` (new),
`Sources/RemoteWindowsCore/Resources/Localizable.en.json` (keys),
`Sources/RemoteWindowsApp/App/AppController.swift` (wiring),
`Tests/RemoteWindowsAppTests/MenuBarStateSuite.swift` (new),
`Tests/RemoteWindowsAppTests/main.swift` (suite registration), this
STATUS entry. All client-tree; zero host-tree / protocol edits. No
secrets in the diff.

**Live session untouched.** The running host+client session (Windows
Host PID 10428, macOS Client PID 82987) was NOT restarted, redeployed,
or disturbed; this change does not touch the running binary. main
remains at `2725959` (unmerged).

## HI-BOX-KEYBOARD-SHORTCUTS (issue #12 "unable to add keyboard shortcuts") — MERGED (FF) (2026-12-09)

Branch `agent/C-INPUT/HI-BOX-KEYBOARD-SHORTCUTS` (1 commit on base
main `7395d043903beb32d24c317329bba63175fceee8`:
`b17081a3b52fcdb5f461218872e6dcdf27b06c4b` "fix(client): surface
Keyboard Shortcuts section by default") — **MERGED (FF)** (INTEGRATION,
2026-12-09): main fast-forwarded from `7395d04` to `b17081a`
(merge-base == pre-merge main; zero conflicts; 4 files, +146/−4, ALL
client-tree; zero host-tree / protocol edits — protocol sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
re-hashed and verified byte-identical on both trees). This merge record
is a docs-only commit on top; its own SHA follows this line (house
pattern). The fixer's LOCAL/UNMERGED entry below is SUPERSEDED by this
record.

**Re-verify (INTEGRATION, clean rebuild at the EXACT tip
`b17081a`, `.build` wiped):** `swift build` → Build complete!, exit 0
(two compiler warnings pre-existing, in code this diff does not touch).
`swift run RemoteWindowsAppTests` → `TOTAL: 2771 checks across 26
suites, 0 failure(s)`, exit 0 — matches the fixer's report (baseline
2768 + 3 new checks; no regression). Win32 host targets: NOT RUN on
macOS by design (client-only diff; no Windows runner re-run needed).

**Review verdicts (file-by-file at the tip, not from the report):**
- **Fix correctness — ACCEPT.** `KeyboardShortcutsSectionDisclosure`
  (new, RemoteWindowsCore/Keyboard, 39 lines) is the right testability
  seam: purely additive Core file, headless-testable by the Core-only
  test harness (house convention for testable client models). Wiring at
  `AppController.swift:471-472`: `shortcutsSection.isHidden =
  KeyboardShortcutsSectionDisclosure.initial.isSectionHidden` replaces
  the hardcoded `true` (pre-fix :467). The toggle
  (`toggleShortcutsSection`, :964-966, plain `isHidden.toggle()`) is
  UNCHANGED and functional both directions — with the section starting
  revealed, the first click collapses, the next expands. Toggle-button
  title consistency: the button is titled by the NEUTRAL section title
  `shortcuts.section.title` = "Keyboard Shortcuts" (Localizable.en.json)
  — it never said "Show/Hide", so a revealed default does not make the
  title misleading (the pre-existing no-state-feedback limitation is
  unchanged, not worsened).
- **RED honesty — ACCEPT, independently reproduced.** The INTEGRATION
  step re-ran the probe in a throwaway worktree at `b17081a` with
  `initial` flipped to `.collapsed` (pre-fix behavior): the new case
  `shortcutsSectionRevealedByDefaultForDiscoverability` genuinely FAILS
  — verbatim: `FAIL … ShortcutAdaptationSuite.swift:820 … expected
  revealed, got collapsed` + `:825 the section must NOT be hidden in
  the default state`, `TOTAL: 2771 checks … 2 failure(s)`, exit 1 —
  matching the fixer's quoted RED exactly. The test is a real
  behavioral pin of the Core contract, not a tautology (it also pins
  `collapsed.isSectionHidden == true`, so the toggle's collapse mapping
  stays honest). Cosmetic note (pre-existing harness quirk, NOT a diff
  defect): the runner prints a per-case `PASS` line based on the case
  body not throwing, while `expect`/`expectEqual` failures increment
  the failure counter without throwing — the authoritative count is the
  TOTAL line (2 failures RED / 0 GREEN, exit codes 1/0).
- **UX judgment — ACCEPT as a Phase-1 minimal fix.** Revealing the
  section by default makes the main window longer (the section still
  sits low in the ~919pt scrollable column, above the catalog), but the
  toggle can collapse it and the add affordance is now PRESENT in the
  default state — directly addressing the user-reported symptom. The
  menu-bar entry point is client issue #13, a SEPARATE future task; the
  #12 fix stands on its own and must not be conflated with it. Follow-ups
  recorded below (not merge-blocking).
- **Scope/conventions — ACCEPT.** C-INPUT (shortcuts-stack owner) in
  the client tree, consistent with the AGENTS.md ownership table. The
  fix adds NO new user-facing strings (verified: no Localizable change
  in the diff; the only strings touched are test messages) — rule 3
  satisfied without a Localizable edit. STATUS.md LOCAL/UNMERGED entry
  present and coherent. Secret scan of the diff: the single regex hit
  is the STATUS line "No secrets in the diff" itself — zero actual
  secrets. Host tree: `git diff --name-only` vs remote-windows-host is
  EMPTY.

**FOLLOW-UPS (recorded, not merge-blocking):**
1. The Keyboard Shortcuts section still sits LOW in the scrollable
   settings column (index ~12/14 of ~919pt); a menu-bar entry point
   (client issue #13 — separate task, not yet implemented) or moving the
   section higher in the column would COMPLETE discoverability. The
   toggle also still gives no state feedback and does not scroll the
   section into view (pre-existing).
2. `ShortcutCaptureField` key-capture has NEVER been exercised at
   runtime (headless limitation — the AppKit renderer is not
   unit-testable). If the user's real blocker behind issue #12 was key
   CAPTURE rather than discoverability, post-deploy live verification
   must confirm the add flow end-to-end (press keys → capture → Save →
   rule appears in Custom Mappings).
3. Default-reveal lengthens the main window; users who prefer the old
   compact layout can collapse the section with the toggle. A persisted
   disclosure preference (remember the user's collapse choice across
   launches) is a possible future refinement, not required for #12.
4. The live session (Windows Host PID 10428, macOS Client PID 82987)
   was NOT disturbed by this integration; the fix is NOT yet deployed
   to the running client binary — the deployed app still carries the
   pre-fix behavior until a redeploy at a merged SHA.

## HI-BOX-KEYBOARD-SHORTCUTS (issue #12 "unable to add keyboard shortcuts") — ~~LOCAL/UNMERGED~~ SUPERSEDED by the MERGED (FF) record above (2026-12-09)

Branch `agent/C-INPUT/HI-BOX-KEYBOARD-SHORTCUTS` (1 commit on base
main `7395d043903beb32d24c317329bba63175fceee8`). ~~NOT merged —
integration is a separate child's job (orchestrator policy).~~ MERGED
(FF) — see the record above.

**Diagnosis — DISCOVERABILITY, not an add-flow logic bug (code-first).**
The feature is fully implemented client-side and the model add-flow
(`KeyboardShortcutsSettingsModel.createCustom` → `ShortcutRuleValidator`
→ `CustomShortcutStore.save`) is complete and unit-tested
(`settingsModelCustomCrudReorderPersistence`). The defect is that the
add UI is hidden by default and not surfaced: `AppController.
showMainWindow` hardcoded `shortcutsSection.isHidden = true`
(pre-fix AppController.swift:467), leaving the single entry point — a
plain push button `shortcutsToggleButton` (line 459) — at index 12/14 of
a ~919pt scrollable settings column inside a 560pt window (comment lines
477-490), i.e. below the fold in the paired state. The app has NO menu
bar / other entry point (no `NSMenu`/`mainMenu` anywhere in the tree),
the toggle gives NO state feedback and does not scroll the section into
view. A user who "tried to add a shortcut and could not" had no surfaced
path to the Add… affordance. Confidence: high on the hidden/buried facts
(file:line-provable); NO live repro performed (the live session must not
be disturbed, and the capture-field mechanism is not verifiable headless)
— verdict based on code + triage-B evidence.

**Fix — surface the section by default via a testable Core contract.**
New `KeyboardShortcutsSectionDisclosure` (RemoteWindowsCore/Keyboard)
owns the section's initial disclosure state; `AppController` now sets
`shortcutsSection.isHidden =
KeyboardShortcutsSectionDisclosure.initial.isSectionHidden` instead of
the hardcoded `true`. The contract's `initial` is `.revealed`, so the
add-shortcut affordance is PRESENT in the default state; the toggle
button still collapses/expands at runtime (the `.collapsed → isHidden`
mapping is pinned). The state lives in Core (not the AppKit view) because
the test harness imports RemoteWindowsCore only and runs headless — the
AppKit renderer itself is not unit-testable here, so the test pins the
view-model/state that drives the section's visibility (honest limitation;
the visibility change itself is a layout/visibility change the harness
cannot exercise).

**TDD.** RED: new case
`shortcutsSectionRevealedByDefaultForDiscoverability`
(ShortcutAdaptationSuite) fails against the pre-fix `.collapsed` default
— verbatim: `FAIL [shortcutsSectionRevealedByDefaultForDiscoverability]
…/ShortcutAdaptationSuite.swift:820 the Keyboard Shortcuts section must
start REVEALED so the add-shortcut affordance is discoverable by default
expected revealed, got collapsed` + `:825 the section must NOT be hidden
in the default state`; `TOTAL: 2771 checks across 26 suites, 2
failure(s)`, exit 1. GREEN: flipping `initial` to `.revealed` → `PASS
shortcutsSectionRevealedByDefaultForDiscoverability`, `TOTAL: 2771
checks across 26 suites, 0 failure(s)`, exit 0.

**Build/test (this Mac mini).** `swift build` → Build complete!, exit 0
(the RemoteWindowsApp target with the AppController change compiles; the
two compiler warnings are pre-existing, in code this change did not
touch). `swift run RemoteWindowsAppTests` → **2771 checks, 0 failures**,
exit 0 (baseline 2768 + 3 new checks; no regression). Win32 host targets:
NOT RUN on macOS by design; this diff is client-tree only — zero
host-tree / protocol edits.

**Ownership scope.** C-INPUT (shortcuts-stack owner, cf. RW-C-004/009).
Files: `Sources/RemoteWindowsCore/Keyboard/KeyboardShortcutsSectionDisclosure.swift`
(new), `Sources/RemoteWindowsApp/App/AppController.swift` (wiring),
`Tests/RemoteWindowsAppTests/ShortcutAdaptationSuite.swift` (test), this
STATUS entry. All client-tree; no host/protocol changes. No secrets in
the diff.

**Live session untouched.** The running host+client session (Windows Host
PID 10428, macOS Client PID 82987) was NOT restarted or disturbed; this
change does not redeploy the client binary. main remains at `7395d04`
(unmerged).

## HI-BOX-INPUT-AND-FPS-FIX (#7/#8 letterbox input mapping + #2 fps recovery gate) — MERGED (FF) (2026-12-09)

Branch `agent/C-INPUT/HI-BOX-INPUT-AND-FPS-FIX` (2 commits on base
main `bc17e468d29f1fbc90337563825c1c30bb6a576e`: `32a8c024f76178e02c534a6049acbd5cdcf80d2a`
"fix(client): inverse-map mouse input through the letterbox fit rect"
+ `93a74c97f13d9bf99b43cdca3b7c579039710b52` "fix(client): gate
frame-rate recovery on achieved flow + measured-rate ceiling") —
**MERGED (FF)** (INTEGRATION, 2026-12-09): main fast-forwarded from
`bc17e468d29f1fbc90337563825c1c30bb6a576e` to
`93a74c97f13d9bf99b43cdca3b7c579039710b52` (merge-base == pre-merge
main; zero conflicts; 7 files, +532/−32, ALL client-tree; zero
host-tree / protocol edits — protocol sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
verified byte-identical on both trees). This merge record is a
docs-only commit on top; its own SHA follows this line (house
pattern).

**Fix 1 — issues #7/#8 (mouse/click coordinates land in the letterbox
bars).** `RemoteInputMapper.clientAreaPoint` gained an optional
`InputRenderGeometry` (the renderer's CURRENT aspect-fit letterbox
`ContentFit` + last frame size + the window's `dpiScalePercent`,
supplied per event from `VideoSurfaceView` via
`RemoteInputCaptureView.inputGeometryProvider`). WITH render state the
captured point is inverse-mapped through the SAME fit rect the frame
is drawn into (`(point − fitRect.min)/scaleFactor` → frame physical px
→ wire LOGICAL client coordinates, y-flipped); points in a bar
extrapolate outside the client area — preserved, NOT clamped (the
existing no-clamp contract). WITHOUT render state (nothing presented
yet, or a degenerate fit/frame size) the legacy full-bounds y-flip is
returned VERBATIM — bit-identical. `VideoSurfaceView` retains
`lastContentFit` on every successful render and clears it on teardown;
`AppController` keeps `dpiScalePercent` in sync at creation and on
`window.update`. TDD per the fixer: RED 18 verbatim failures vs the
unfixed mapping; GREEN 0 (7 new cases in `InputRoutingSuite`).

**Fix 2 — issue #2 (frame-rate target ran away against a dead or
damage-limited stream).** `FrameRateControlModel.applyMetrics`
recovery now requires ACTUAL FLOW (`decodeFps > 0` OR
`hostMeasuredFps > 0`; a static window's retained stale-low latency
sample is treated as no-data — the recover streak restarts), and each
raise is clamped to `min(autoCapFps, target + raiseStepFps,
max(decodeFps, hostMeasuredFps) * recoverMeasuredMarginFactor (1.2)
+ recoverMeasuredMarginFps (10))` — the new constants live in
`FrameRateConstants`. At/below the clamp the raise is a no-op (same
bound semantics as the cap: no repeated sends, the streak persists).
TDD per the fixer: RED 17 verbatim failures; GREEN 0 (2 new cases in
`FrameRateControlSuite`: static-window-never-ramps incl. hostMeasured
0, and the damage-limited 45 fps clamp to 64 with exactly ONE request).

**Flagged deviations — INTEGRATOR verdicts (both ACCEPT, verified
against the actual code, not the fixer's paraphrase):**
- **(a) DPI factor added to Fix 1:** ACCEPT. The originally-suggested
  formula `(view_point − fitRect.min)/scaleFactor` omits the DPI
  division and WOULD regress the no-bars case at DPI ≠ 100%: the wire
  carries LOGICAL client coordinates — the host multiplies by
  `dpi/100` (`remote-windows-host/core/input_router.cpp` `mapPoint`,
  lines 50–55: "physical offset = logical * dpi / 100") — so the
  client inverse map must divide the frame's PHYSICAL px by the DPI
  ratio to yield logical wire coordinates. The added
  `dpiRatio = dpiScalePercent/100` (0 = unknown → 1.0) is correct and
  necessary. Pinned by tests: `mapperClientAreaPointNoBarsNativeScaleUnchanged`
  asserts mapped == legacy at BOTH 100% AND 200% DPI (the factor
  cancels when the content view is sized to the frame's logical size),
  and `mapperClientAreaPointInverseLetterboxHighDpiWithBars` pins
  bars + 200% (center → logical 1280x720/2). The no-render-state
  fallback is the legacy expression returned verbatim (verified in the
  diff) and pinned by
  `mapperClientAreaPointWithoutRenderStateFallsBackToFullBounds`
  (nil geometry / nil fit / zero frame size — all three flavors).
- **(b) Fix 2 clamp substituting for the literal "only raise when
  decodeFps < target*0.9" headroom clause:** ACCEPT. The literal
  clause would break the pre-existing `policyRaisesOnSustainedRecover`
  (target 30, `good` sample decodeFps 59 must raise to 35 — 59 is not
  < 27). The achieved-rate clamp delivers the same runaway prevention
  (a damage-limited 45 fps host clamps the target to 64 instead of
  walking to the 240 cap — pinned by
  `policyRecoverClampsTargetToAchievedRateDamageLimitedHost`, which
  also asserts exactly ONE `frame_rate_request`), and
  `policyRaisesOnSustainedRecover` still passes under the clamp
  (ceiling 59*1.2+10 = 80.8 > 35). ALL pre-existing frame-rate tests
  pass at the tip (full suite green — evidence below), including
  degrade/hysteresis/bounds/pause.

**Ownership scope — ACCEPT.** The fix spans C-INPUT/C-WINDOWS
(`RemoteInputMapper.swift`, `VideoSurfaceView.swift`,
`RemoteInputCaptureView.swift`, `AppController.swift` — issues #7/#8)
and C-PERF (`FrameRateControl.swift` — issue #2), plus the two test
suites. All edits are confined to `remote-windows-client/` (verified
`git diff --name-only` — zero host-tree paths, zero protocol paths).
This is a sanctioned fix campaign (the user authorized fixing all 13
hi-box issues), so the cross-owner client edits are in scope; the
integrator records this acceptance here. AGENTS.md was NOT edited.
No secrets in the diff (grep clean).

**INTEGRATION re-verification (separate reviewer, 2026-12-09, macOS
27.2 CLT, Apple M5 Pro — AUTHORITATIVE; supersedes the fixer's
pre-merge gate lines where they differ):**
- Clean rebuild at the EXACT branch tip `93a74c97f13d9bf99b43cdca3b7c579039710b52`
  (`rm -rf .build`, not the fixer's incremental artifacts):
  `swift build` → Build complete! (33.40 sec), exit 0.
  `swift build -c release` → Build complete! (28.05 sec), exit 0.
  `swift run RemoteWindowsAppTests` →
  **`TOTAL: 2768 checks across 26 suites, 0 failure(s)`**, exit 0
  (the fixer's reported 2532 → 2768 reproduced independently at the
  tip; the runner's "26 suites" label is the known stale hardcoded
  string — pre-existing, cosmetic).
- Win32 host targets: **NOT RUN** on macOS by design. Host tree
  untouched by this diff — no Windows runner re-run required (no
  host drift: `git diff --name-only bc17e468..93a74c9 -- remote-windows-host`
  is empty).
- Live session untouched: the running host+client session (Windows
  Host PID 10428, macOS Client PID 82987) was NOT restarted or
  disturbed; this merge does not redeploy the client binary.

## V7 NO-VIDEO FIX (client video presentation) — MERGED (FF) (2026-12-08)

Branch `agent/C-WINDOWS/HI-BOX-NO-VIDEO-FIX-V7` (code head
`8d920217a6f0e4b2824e4448a54257402be30e61`; branch tip
`1ba82306afd346f178ed0ad0239154c609a4169c` = the docs-only V7 STATUS
entry below; base = main
`1814204d75a5b744fa3f316632fa4e0e4996f982`) — **MERGED (FF)**
(INTEGRATION, 2026-12-08): main fast-forwarded from `1814204…` to
`1ba8230…` — exact (merge-base == pre-merge main; zero conflicts;
6 files, +448/−25, ALL client-tree; zero host-tree / protocol edits).
The branch tip is a docs-only commit, so verification at the last
code commit `8d92021` is test-equivalent to the tip — and the
INTEGRATION child re-verified at the EXACT tip `1ba8230` anyway (see
the INTEGRATION re-verification section at the end of this entry,
which is AUTHORITATIVE over the fixer's pre-merge evidence lines).
This is the
CLIENT-side half of the no-video chain: the host side is fully fixed
(V5 encoder + V6 delivery — the stream flows at ~46 fps and the client
DECODES ~45.5 fps), but the video window was BLANK: the Metal
presentation never presented a drawable.

**Root causes (E2E-reproduced + code-verified + re-verified on THIS
machine, macOS 27.2 CLT, Apple M5 Pro):**
1. **BLANK (primary).** `VideoSurfaceView.makeTexture` passed
   (width, height, planeIndex) = (0,0,0) to
   `CVMetalTextureCacheCreateTextureFromImage` — an SDK 27.2 comment
   claimed that means "use source dimensions", but on this SDK the
   call FAILS with `kCVReturnPixelBufferNotMetalCompatible` (-6684)
   for IOSurface-backed decoder buffers (BOTH 420v and BGRA —
   reproduced on this machine, pinned by `VideoPresentationSuite`).
   The texture came back nil → `render()`'s
   `guard let texture = makeTexture(...) else { return }` silently
   early-returned EVERY frame → the CAMetalLayer never presented even
   a cleared drawable → the window showed its uniform dark-gray
   background (E2E-measured meanLum 39.00, 1 distinct color) while the
   client decoded real ~3.4 KB/frame content. (render() clears to
   BLACK before drawing, so a presented-but-empty drawable would be
   BLACK (0); the observed lum-39 — not black — proves render()
   returned BEFORE the first present, every frame.)
2. **COLOR (secondary).** `VideoPipeline` created the VT session with
   `imageBufferAttributes: nil` → the HW H.264 decoder emits its
   native YUV 420v (two planes), but presentation samples a SINGLE
   `bgra8Unorm` texture → the Y luma plane is misread as BGRA → a
   garbled/gray image even after the dims fix.
3. **INVISIBILITY (why it took so long).** EVERY early return in
   `render()` was a silent `else { return }` — no log, no metric.

**The fix (V7) — 5 commits on the branch:**
1. **DIMS (primary).** The wrap — extracted verbatim into
   `Sources/RemoteWindowsCore/Video/VideoTextureWrap.swift` (a
   testable seam the headless suite can exercise; `VideoSurfaceView`
   delegates to it) — now passes the buffer's REAL
   `CVPixelBufferGetWidth/Height` + plane index. Verified on this
   machine: real IOSurface-backed BGRA + 420v buffers wrap to valid
   MTLTextures (pre-fix: -6684 → nil).
2. **COLOR — approach (A): request BGRA from VideoToolbox**
   (`VideoPipeline.startIfPossible`, `imageBufferAttributes` =
   `{kCVPixelFormatType_32BGRA}`). Chosen over (B) (YUV→RGB
   two-texture path) because (A) is verified working on this machine:
   the probe decoded the repo fixture two ways — nil attrs → 420v
   (0x34323076); BGRA attrs → **BGRA (0x42475241)** 160x120, session
   create noErr both ways. The existing bgra8Unorm shader samples the
   VT-converted BGRA — no shader change. (B) was also verified
   mechanically feasible (per-plane wraps Y `r8Unorm` + UV `rg8Unorm`
   succeed on this SDK) as a documented fallback.
3. **OBSERVABILITY.** `render()` now `os_log`s (Logger, subsystem
   `com.pc-coherence.remotewindows` — the shipped app's real bundle
   identifier — category `VideoPresentation`) at EVERY early return:
   the guard reason + state (which object is nil, buffer dims/pixel
   format, the wrap CVReturn, the dims actually passed). STATE ONLY —
   never pixel content or frame data. The next presentation defect is
   diagnosable instead of invisible.

**TDD — RED→GREEN on THIS machine (the defect is SDK-specific):**
- RED (head `fd18275`, pre-fix code): `VideoPresentationSuite` — real
  IOSurface-backed CVPixelBuffers through the PRODUCTION wrap path:
  (0,0,0) → -6684 → nil → the BGRA + 420v wrap cases FAIL
  (reproducing the BLANK); the VT decode-output case FAILS (420v ≠
  32BGRA). The focused mechanism pin ((0,0,0) fails / explicit dims
  succeed) PASSES — it pins the SDK behavior, not the production
  path. `TOTAL: 2527 checks across 26 suites, 9 failure(s)`.
- GREEN (head `83a7f2b` + observability `8d92021`): all four pins
  pass (valid textures, correct dims/format; VT output 32BGRA through
  the production `VideoPipeline` with the repo fixture).

**Gates (this branch, all run on this machine 2026-12-08):**
- Client suite: `swift run RemoteWindowsAppTests` → **2532 checks /
  0 failures** (baseline 2515/0 re-verified pre-change at `1814204…`
  + 17 new checks; the runner's hardcoded "26 suites" label is stale
  — pre-existing — and was left as-is per repo note).
- `swift build` + `swift build -c release` (all targets): exit 0.
- Host sanity (client-only fix — zero host files touched):
  `ctest --test-dir remote-windows-host/build` → **410/410 PASS**
  (unchanged).
- Win32 host targets: **NOT RUN** on macOS by design.
- NOT verified here (separate post-merge step, per the task): the
  definitive visual proof (the video window showing live,
  correctly-colored content) — that is the post-merge E2E with the
  REBUILT client. No merge / deploy / E2E / reboot was performed; the
  production V6 host (PID 12844) was untouched; the protocol (host
  canonical + client pinned snapshot) was untouched (this is a
  client-internal decode/presentation fix — no schema change).

**Cross-owner flag:** the fix spans `Sources/RemoteWindowsApp/Video/
VideoSurfaceView.swift` (AGENTS.md: RemoteWindowsApp = C-FOUND +
module owners) and `Sources/RemoteWindowsCore/Video/VideoPipeline.swift`
+ the new `Sources/RemoteWindowsCore/Video/VideoTextureWrap.swift`
(RemoteWindowsCore = C-WINDOWS / C-PERF / C-POWER). The branch is
named for the DOMINANT owner of the primary defect site:
`VideoSurfaceView.swift`'s lineage is C-WINDOWS (commits 4276cfd
RW-C-007, f0ce37b RW-C-008, aaafaef RW-C-011) and C-WINDOWS is the
most-cited role in this doc (16 task IDs). The `VideoPipeline.swift`
edit (C-MEDIA/C-CONNECTION lineage: 99d8f89 RW-C-015, 8d7c1a3
RW-C-012) is a single-attribute change, flagged here for the
INTEGRATION child's ownership adjudication. AGENTS.md was NOT edited.

**INTEGRATION re-verification (separate reviewer, 2026-12-08, macOS
27.2 CLT, Apple M5 Pro — AUTHORITATIVE; supersedes the fixer's
pre-merge gate lines above where they differ):**
- **MERGED (FF) @ `1ba82306afd346f178ed0ad0239154c609a4169c`** — main
  fast-forwarded from `1814204d75a5b744fa3f316632fa4e0e4996f982`
  (merge-base == pre-merge main; zero conflicts; 6 files +448/−25,
  all client-tree). This merge record is a docs-only commit on top;
  its own SHA follows this line (house pattern).
- **Clean rebuild at the EXACT branch tip** (`rm -rf .build`, not the
  fixer's incremental artifacts): `swift build` → Build complete!
  (33.18 sec), exit 0; `swift build -c release` → Build complete!
  (30.37 sec), exit 0; `swift run RemoteWindowsAppTests` →
  **`TOTAL: 2532 checks across 26 suites, 0 failure(s)`**, exit 0.
  Baseline sanity: 2515/0 at main `1814204…` + 17 new
  VideoPresentationSuite checks = 2532/0 ✓. The four V7 pins PASS by
  name (`decoderBGRABufferWrapsToValidMTLTexture`,
  `decoderYUV420vBufferWrapsToValidMTLTexture`,
  `zeroDimsWrapFailsExplicitDimsSucceedsOnThisSDK`,
  `vtDecodeOutputIsBGRAMatchingThePresentationShader`). The runner's
  hardcoded "26 suites" label is stale (main.swift now registers 28
  suite arrays) — pre-existing cosmetic label, NOT a failure; the
  authoritative counts are this entry. (`swift test` exiting 1 with
  "no tests found" under the CLT is EXPECTED, not a failure.)
- **TDD order confirmed:** `fd18275` (RED) is TESTS-ONLY (2 test
  files, +193; no production fix) and the fixes `99e1a23`/`83a7f2b`
  come AFTER it; the extraction `6fb2fce` preserved the pre-fix
  (0,0,0) behavior verbatim (`pixelFormat, 0, 0, planeIndex`), so the
  RED at `fd18275` was real. The mechanism pin
  (`zeroDimsWrapFailsExplicitDimsSucceedsOnThisSDK`) durably pins the
  −6684 SDK behavior, so the RED stays evidenced by a committed test.
- **No host drift:** `git diff --name-only main..1ba8230 --
  remote-windows-host` is EMPTY — the Windows runner is NOT re-run for
  this client-only change (it builds only the host); Win32 host
  targets are NOT RUN on macOS by design.
- **Protocol untouched:** canonical
  `remote-windows-host/protocol/remote_windows.proto` sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  — identical at the branch tip AND at merged main; the client pinned
  snapshot verifies (`shasum -c SHA256SUMS` in
  `remote-windows-client/Protocol/Contract/` → 30/30 OK).
- **Secrets scan:** full-diff credential scan → ZERO hits (tests use
  repo fixtures / synthetic data only). **SHA sweep:** every hex token
  in this entry (full and short) resolves via
  `git rev-parse --verify <sha>^{commit}`.
- **Ownership adjudication (INTEGRATION verdict; file-level lineage
  wins over the coarse directory table, V6 precedent; AGENTS.md NOT
  edited):**
  1. `Sources/RemoteWindowsApp/Video/VideoSurfaceView.swift` =
     C-WINDOWS — **ACCEPT**. `git log --follow` lineage: `4276cfd`
     (RW-C-007), `f0ce37b` (RW-C-008), `aaafaef` (RW-C-011),
     `32dd3dd` (RW-C-009) — C-WINDOWS is the dominant owner of the
     primary defect site; the branch name `agent/C-WINDOWS/…` is
     defensible.
  2. `Sources/RemoteWindowsCore/Video/VideoPipeline.swift` (fixer
     cites C-MEDIA/C-CONNECTION lineage `99d8f89` RW-C-015, `8d7c1a3`
     RW-C-012; table assigns RemoteWindowsCore to C-WINDOWS / C-PERF /
     C-POWER) — **ACCEPT**: single-attribute edit (imageBufferAttributes
     → 32BGRA), minimal + necessary for the fix, file-level lineage +
     minimality; recorded here per the adjudication rule.
  3. `Sources/RemoteWindowsCore/Video/VideoTextureWrap.swift` (NEW) —
     **ACCEPT**: purely additive file per the established "testable
     models live in Core" convention (the test runner links
     RemoteWindowsCore only and cannot import the App target).
- **Post-merge step (separate task):** the definitive visual proof
  (live, correctly-colored video in the window) requires the post-merge
  E2E with the REBUILT client — NOT performed here (no deploy, no E2E,
  no .app rebuild, no reboot; the production V6 host PID 12844 on
  DESKTOP-PC untouched).

**Post-merge E2E — PASSED (2026-12-08): VIDEO FLOWING: YES.** This closes
the "definitive visual proof deferred to the post-merge E2E" notes above.
The decisive V7 E2E re-run (delegation `deleg_a696fd9a`): the rebuilt V7
client (binary sha256 `fb4c6813…f176e9`, built from main `3d43f2a`)
re-paired with the recovered Windows Host (restarted post-wedge, PID 9296)
→ RENDER PASS: live, NON-BLANK Character Map content (meanLum 204, 3330
distinct colors vs the V6 blank baseline meanLum 39.00 / 1 distinct
color), correct colors (body meanRGB 200/205/208 — neutral greys/whites
with black glyphs, no green/magenta YUV-misread cast), LIVE (temporal
pixel diffs 6.5–7%; decode ~45 fps, Queue 0, Latency 2–3 ms);
VideoPresentation os_log CLEAN (zero render/texture-wrap/present
failures); delivery healthy (packets_sent ≈ frames_stored, delta ≤ 2;
obsolete_drops frozen at 929; delivered_fps 40–48); pairing, capture,
encode, and Resize all PASS. Full record: the RESOLVED banner in
`remote-windows-host/docs/NO_VIDEO_HANDOFF.md`.

## CURRENT STATE (2026-12-05, latest version — LATEST-VERSION-FINAL docs pass)

Branch `agent/DOCS/LATEST-VERSION-FINAL` — **MERGED (FF) @
`0e4193ee78a6a0ac148774f8565a05ecd59a0e69`** (INTEGRATION, 2026-12-05):
main fast-forwarded from `7ce7ffcb00c8a6b452fe59418b785b991113e98b`
to `0e4193ee78a6a0ac148774f8565a05ecd59a0e69` — exact (merge-base ==
pre-merge main; zero conflicts; 4 docs files, +632/-230, zero source
files). This section is the single current-state reference for the
client tree (written at pre-merge main `7ce7ffc…`); the dated entries
below remain the historical record. LIVE E2E for the current image is
PENDING — see the pointer at the end of this section (no live
behavior is claimed verified here).

**2026-12-05 session — the 7 merges on main (each: branch head →
integration record):**

| # | Task (role) | Branch head (code + entry) | Integration record |
|---|---|---|---|
| 1 | HI-BOX-ENC-FIX (H-MEDIA) — D3D12/encoder start-failure diagnostics (per-call HRESULT), candidate fallback (AVC DX12 → QSV), file-log detail, started-but-dead encoder honesty | `6e7fef44b4e60165379f99c3c4e121d43d64c4ef` | `b8d64398507f46844d7ba8749c9d1a03c3f3ca9c` |
| 2 | FR-12 CONTRACT — protocol schema 0.1.0 → 0.2.0 (`close_app`/`close_app_result`, kinds 29/30), snapshot synced | `b4a22a48e08c3518024e48f0dd3086732cf5b95a` | `193263b843ac3073d092cb9035a709af31f15d4b` |
| 3 | FR-12 HOST (H-APPS) — `core/app_close_service`, graceful `WM_CLOSE`, launch-registry scoped, `IProcessWaiter` | `255b06ae73a75a9f8ae9818270226fd2b87e75d5` | `e8ffff474504927755d28848478db7cce7188d3a` |
| 4 | FR-12 CLIENT (C-APPS) — `AppCloseModel`, Close column (2nd column), shared vectors | `413ab9eee26056813a13344682aa603ac69c4f26` | `723d410f11bdb961111633ddb653bd50adf70099` |
| 5 | DOCS — favorites + shutdown user-confirmation docs (live E2E 2026-12-04/05) | `02249801ae410ad8d734856cde14915c8e52f340` | `33c5bf430d2a7dbae73aa3111af7ce8ffb4315e1` |
| 6 | SLEEP FIX (H-POWER) — first-power-request wrong denial (privilege checker misread the PRE-call state); portable `core/power_privilege_decision.hpp` + 7 tests | `e04ff2ce6b3d50756477520694524f9d32650251` | `e5c6cf36fd532918b91b40d591bb3298a85d7ee9` |
| 7 | HI-BOX CLIENT FIXES (C-WINDOWS) — close-button teardown-on-ok for MAIN video windows (idempotent); `.resizable` + contentMinSize 560×240 + wrapping fps/resize hints | `a14328390c269df04db71ac6252581fe6a50c905` (code; branch head `12e196a2e94fb9d19ce3e34941b0717d56ec4e82`) | `7ce7ffcb00c8a6b452fe59418b785b991113e98b` (= current main) |

Every SHA in the table resolves via
`git rev-parse --verify <sha>^{commit}` at main.

**Final verified baselines (this session):**
- macOS Client: **2515/2515** checks (26 suites) at
  `a14328390c269df04db71ac6252581fe6a50c905` (re-verified at branch
  head `12e196a2e94fb9d19ce3e34941b0717d56ec4e82`; the docs-only
  `7ce7ffcb00c8a6b452fe59418b785b991113e98b` on top touches no client
  source, so the baseline carries to main) + full clean `swift build
  -c release` exit 0 (all targets).
- Host baselines cited from the host records (client-only commits on
  top ⇒ no host re-run): macOS ctest **362/362** + Windows runner
  build_ok / **409 reported, 402 executed** (7 by-design session-0
  skips) / selftest_ok at
  `e04ff2ce6b3d50756477520694524f9d32650251`.

**Protocol: schema 0.2.0** (v0.1.0 → v0.2.0 at merge #2 — FR-12
`close_app`/`close_app_result`, kinds 29/30, additive only). Pinned
snapshot sha256 (byte-identical to the host canonical, re-verified
2026-12-05 at main):
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`.
Golden vectors: the 25-vector bundle (16 valid + 9 invalid) required
by the shared-vector suites on BOTH trees, plus 2 media vectors; the
snapshot `shasum -a 256 -c SHA256SUMS` → 30/30 OK.

**Feature state (current, client side):**
- **close-app (FR-12) — the catalog's Close column (2nd column).**
  Paired-only `closeApp` request; `close_app_result` ok ⇒ the row
  enters `closing` and the `app_status` CLOSED sweep flips it to idle
  (the "app is gone" signal — no new signal). GRACEFUL-ONLY semantics
  (host posts a normal `WM_CLOSE`; the app may show its own
  unsaved-data dialog AT THE PC; **NO force-terminate** in v1;
  launch-registry scoped on the host). Unpaired → `not_paired`.
- **Close button (MAIN video window).** On `stop_streaming` ok for a
  MAIN window the client clears the pending marker and queues EXACTLY
  ONE teardown (drain-once; `window_remove` stays authoritative for
  AUXILIARY windows; a late `window_remove` after the ok-triggered
  teardown is an idempotent no-op, never a double teardown).
- **Resizable window + wrapping hints.** The main window is
  `.resizable` with contentMinSize 560×240; the fps/resize hint labels
  wrap within the column (the fps hint no longer drags the window
  wide); the L10n strings are unchanged.
- **Favorites.** Client-local, per host: star column + Favorites
  filter (favorites ∩ search) — user-verified 2026-12-05.
- **Power UI (sleep / shutdown).** Typed request behind the
  confirmation dialog that names the PC; SLEEP expected
  `state="accepted"` (the host first-call `privilege_denied` bug is
  fixed at `e04ff2ce6b3d50756477520694524f9d32650251` — live-verified
  on the Windows runner by
  `Win32PowerSmoke.FirstCallNotWronglyDenied` = Passed); SHUTDOWN
  shows a **10-SECOND CANCELABLE DIALOG at the PC console — DO NOT
  cancel** (it completes on its own).

**Staged artifacts (packaged 2026-12-05, self-verified):**
- **macOS client (THIS image):**
  `remote-windows-client/dist/RemoteWindows.app` — rebuilt from main
  `7ce7ffcb00c8a6b452fe59418b785b991113e98b` (release, ad-hoc signed,
  `codesign --verify --strict` clean); STABLE identifier = inner
  binary `Contents/MacOS/RemoteWindowsApp` sha256
  `c2688605e59f9be7693f3a6bbb169efd87d9324f15ee7ca73e7c57377a45c24e`;
  zip `RemoteWindows-7ce7ffcb00c8a6b452fe59418b785b991113e98b.app.zip`
  sha256
  `0fb6d5ac24984a3a203398469febb6f8efc732c5ecebafdba558953ea5a5ec42`
  (NOT byte-reproducible across re-archives — embedded mtime; the
  inner-binary hash is canonical).
- **Windows host exe (paired image, same session):**
  `C:\rwh\release\e04ff2ce6b3d50756477520694524f9d32650251\rwh-host.exe`,
  sha256 `d3c81209c23641b737881ed313c89d06deae61c66040ced000a3fbebfbe902a3`
  (3,149,824 bytes; the runner-verified build — staged by the runner's
  `package`, no rebuild; re-verified on the PC 2026-12-05 via
  `Get-FileHash`).

**LIVE E2E: PENDING (queued, NOT verified).** The re-run procedure is
in `USER-ACTIONS.md` (repo root) — single source of truth: PHYSICAL
power-cycle FIRST (D3D12 recovery — soft power-off does not restore
it; no WoL), console launch of the staged exe, firewall, WGC (MAY
prompt), pairing from the PC tray, then the E2E checklist (video on
UGREEN NAS / NVIDIA App / Clash Verge with host.log + fps signals,
close button, close-app via the Close column, resizable window,
favorites, sleep LAST, shutdown with the 10 s cancelable dialog — DO
NOT cancel), PC ends OFF. Until it runs: no live video / close button
/ close-app / sleep / shutdown behavior is claimed live-verified
(evidence on hand: 2515/2515 unit baseline + the host runner
baselines above; the user verified favorites + the 10 s cancelable
shutdown dialog live on 2026-12-04/05 — that shutdown was CANCELLED
and did not complete).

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
  byte-identical in BOTH trees at the HEAD; client pinned snapshot:
  `shasum -a 256 -c SHA256SUMS` → **30/30 OK**.
- Client dist re-verified at the HEAD: inner binary
  `Contents/MacOS/RemoteWindowsApp` sha256
  `c2688605e59f9be7693f3a6bbb169efd87d9324f15ee7ca73e7c57377a45c24e`;
  `RemoteWindows-7ce7ffcb00c8a6b452fe59418b785b991113e98b.app.zip`
  sha256 `0fb6d5ac24984a3a203398469febb6f8efc732c5ecebafdba558953ea5a5ec42`.
- Live PC re-check (ssh, 2026-12-05): staged exe `Get-FileHash` →
  `D3C81209C23641B737881ED313C89D06DEAE61C66040CED000A3FBEBFBE902A3`
  (3,149,824 bytes; path exists; `Get-Process rwh-host` → NOT
  RUNNING); the 4 staged doc hashes re-verified verbatim (host CRLF
  copies — differ from the Mac-tree hashes, expected); full evidence
  block: host `docs/STATUS.md` CURRENT STATE, same section.
- Smoke-test evidence audit: `Win32PowerSmoke.FirstCallNotWronglyDenied`
  = `[       OK ]` at 393/409 in the runner log (real token, NOT
  skipped; 0 `[  SKIPPED  ]` lines; NO `action="sleep"` line exists in
  it — the smoke test performs only the real privilege check, no
  SetSuspendState / InitiateSystemShutdown / ELECTIVE call), so the
  client-driven sleep E2E stays PENDING (re-run step (g)8).
- Ownership adjudication (file-level via `git log --follow`; house
  rule: file ownership wins over the AGENTS.md directory table): all
  4 files are docs — recent writers are docs/integration-role
  commits. No code-owner paths touched (zero source files).
  **Verdict: in-ownership; no cross-owner edits.**
- **NEXT ACTION (human-gated):** the re-run procedure in
  `USER-ACTIONS.md` is the SINGLE SOURCE OF TRUTH — the human
  power-cycle + console launch is the next action, after which the
  agent E2E (cua-driver + screen vision) executes the checklist and
  records results here.

---

Last updated: 2026-12-05 (HI-BOX-CLIENT-FIXES C-WINDOWS — two
user-reported E2E client defects — **MERGED (FF) @
`12e196a2e94fb9d19ce3e34941b0717d56ec4e82`**: branch
`agent/C-WINDOWS/HI-BOX-CLIENT-FIXES` off main @
`e5c6cf36fd532918b91b40d591bb3298a85d7ee9` — merge-base ==
pre-merge main (exact FF, zero conflicts); code @
`a14328390c269df04db71ac6252581fe6a50c905`, docs @
`12e196a2e94fb9d19ce3e34941b0717d56ec4e82` (2 commits). INTEGRATION
re-verified at the EXACT merged head — see the re-verification +
flake + ownership + E2E-pending block below. Live verification of
both defects remains pending in the queued E2E re-run):
- Defect 1 (user E2E item 2 — the video window's Close button does
  nothing visible): root cause — the HOST contract for a MAIN
  window's close is stop-streaming-only BY DESIGN (host
  `core/window_control.cpp` ~:149-170: "the window stays on the
  desktop; only its stream stops, so the client tears down its
  presentation") and the host registry emits `window_remove` ONLY
  when the PC window is actually destroyed — which it is not — while
  the client's `RemoteWindowDismissalCoordinator.applyResult` (before:
  `Sources/RemoteWindowsCore/Windows/
  RemoteWindowDismissalCoordinator.swift:79-97`) treated `ok` as
  "keep waiting for the authoritative `window_remove`": the pending
  marker stayed forever, the close button stayed disabled, the window
  stayed open (the host did receive the 18× `stop_streaming` — per
  contract; the client was the side that never honored it).
- Defect 2 (user E2E item 7 — the app window is not resizable and is
  too wide): root cause — `AppController.showMainWindow` (before:
  `Sources/RemoteWindowsApp/App/AppController.swift:357-363`) created
  the NSWindow WITHOUT `.resizable`, and the 284-char
  `video.fps.hint` — measured 1679pt single-line at the system font
  vs the 520pt content column, the widest label in the column (the
  153-char `video.resize.hint`, 932pt, was the second width driver;
  the `hosts.hint` driver was already wrapped) — sat in a single-line
  non-wrapping `NSTextField(labelWithString:)` label and dragged the
  window wide.
- What changed (client tree ONLY; the host stop-streaming-only MAIN
  contract is unchanged — the client is the side that must honor it):
  - `RemoteWindowDismissalCoordinator` (model, unit-tested
    headless): `ok` on a pending `stop_streaming` (MAIN) now clears
    the pending marker and queues EXACTLY ONE teardown — new
    `takeTeardownWindowIDs()` (drain-once); `resolve(windowID:)`
    (the `window_remove` path) removes a queued teardown ⇒ a late
    `window_remove` after the ok-triggered teardown (e.g. the PC app
    was ALSO closed via the FR-12 catalog Close column) is a clean
    idempotent no-op, never a double teardown; `reset()` drops queued
    teardowns. `ok` on a pending `request_close` (AUXILIARY) still
    keeps pending — `window_remove` remains authoritative there
    (behavior unchanged); `denied`/`failed` unchanged (pending
    cleared, failure reported, no teardown).
  - `AppController`: the `window_remove` body is extracted verbatim
    into the shared idempotent `teardownPresentation(windowID:)`
    (`AppController.swift:2119-2140`), now called from BOTH
    `handleWindowRemove` (`:2087`) and `handleWindowActionResult`
    (`:2251`, drains `takeTeardownWindowIDs()` at `:2265` after
    `applyResult`) — the ok-MAIN teardown runs the SAME path
    `window_remove` uses (stream/graph/dismissal/status/surfaces/
    full-screen/frame-rate removal + `pipeline.remove` closes the
    NSWindow + presentation-plan re-apply). Idempotency mechanism:
    every per-state removal in that path is dict/lock removal
    (documented idempotent) + `NSWindow.close` on an already-closed
    window is a no-op, and `dismissal.resolve` removes the queued
    teardown — so the second call is a clean no-op. The error path
    is byte-identical in behavior. `windowShouldClose` (`:2291` —
    the ONLY close affordance on a video window; no toolbar exists)
    is unchanged (still returns false while in flight).
  - `AppController.showMainWindow`: styleMask gains `.resizable`
    (`:360`) + `contentMinSize = 560×240` (`:371` — the 520pt catalog
    column + 20pt margins: the window cannot resize below the
    content column's natural minimum); the fps hint label
    (`:721-724`) and the resize hint label (`:676-680`) now wrap
    within the column: `.byWordWrapping` + `maximumNumberOfLines = 0`
    + `preferredMaxLayoutWidth = 480` (the file's established hint
    idiom, cf. the remembered-hosts hint at `:1009-1010`). Only those
    two hint labels changed — no other label was made wrapping.
  - `video.fps.hint` L10n string: KEPT UNCHANGED (all facts intact:
    per-window/global target, auto-adjust queue/latency policy,
    explicit-set pause; the wrap makes it ~4 lines at the default
    size). Zero L10n resource changes in this branch.
- Tests (model-level — the test runner executable target depends
  ONLY on RemoteWindowsCore): 6 NEW `WindowDismissalSuite` cases
  (`okOnMainStopStreamingIsTheTeardownSignalExactlyOnce`,
  `okOnMainThenWindowRemoveIsIdempotentNoOp`,
  `okOnAuxiliaryStillWaitsForWindowRemoveUnchanged`,
  `windowRemoveWithoutPriorCloseIsACleanNoOpAtTheModel`,
  `errorOnMainStopStreamingClearsPendingNoTeardown`,
  `resetDropsQueuedMainTeardownsToo`) + the main-window lifecycle
  case extended (ok queues exactly one teardown; the late
  `window_remove` re-signals nothing) + one existing assertion
  updated to the new ok-MAIN semantics — client 2482 → 2515 checks
  (+33), 26 suites, 0 failures.
- NOT RUN headless (CLT, no display — project convention;
  code-reviewed only): the ok-MAIN AppKit teardown wiring
  (`handleWindowActionResult` → `teardownPresentation` → the
  NSWindow close), the `.resizable` window + the hint-label wrapping
  at the default size. Live verification happens in the queued E2E
  re-run (user items 2 + 7 re-tested on the display).
- Host untouched: `git diff --name-only main -- remote-windows-host`
  = 0 files (diff-only proof — no host file changed; the host ctest
  baseline 362/362 was not re-run on this ground). Protocol
  `remote_windows.proto` sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  (schema 0.2.0) UNCHANGED in BOTH trees (host canonical + client
  pinned snapshot); the snapshot `shasum -a 256 -c SHA256SUMS` (run
  from `Protocol/Contract/`) → 30/30 OK.
- Evidence (this Mac mini, branch head `a14328390c269df04db71ac6252581fe6a50c905`):
  `swift build` exit 0 (debug) + FULL `swift build -c release` exit 0
  (all targets — the `#if DEBUG` runner files stay out of release);
  `swift run RemoteWindowsAppTests` → verbatim `TOTAL: 2515 checks
  across 26 suites, 0 failure(s)` — IDENTICAL across 10 consecutive
  runs (determinism bar: 6-10×; a further 8/8 clean loop preceded
  it, 18 clean full-suite runs total). All 28 input/dismissal cases
  PASS on every run — the new coordinator cases are pure in-memory
  state machines (no I/O, no timers, no fixed sleeps; they mirror
  the existing bounded-wait-free idioms), deterministic by
  construction. Flake note (honest record): an earlier 8-run loop
  run IMMEDIATELY after several back-to-back suite executions
  flaked 4/8 — exclusively in the pre-existing loopback case
  `loopbackDecryptRouteGapAndMalformedClose` (`MediaStreamSuite`, a
  live NWConnection test this branch does NOT touch, which runs
  BEFORE the changed suites in the sequential harness) — an
  environmental loopback-timing flake (backlog cleared ⇒ 0 flake in
  the 18 subsequent runs); main control loop 16/16 clean at
  `e5c6cf36fd532918b91b40d591bb3298a85d7ee9` (2482/2482).
- INTEGRATION re-verification (this Mac mini, EXACT merged head
  `12e196a2e94fb9d19ce3e34941b0717d56ec4e82` — `git rev-parse HEAD`
  confirmed, clean tree; every line below re-run AT the merged head,
  not the branch base): `cd remote-windows-client && swift build`
  → verbatim `Build complete! (1.33 sec)`, exit 0 (debug); FULL
  `swift build -c release` → verbatim `Build complete! (4.77 sec)`,
  exit 0 (all targets); `swift run RemoteWindowsAppTests` → verbatim
  `TOTAL: 2515 checks across 26 suites, 0 failure(s)` — IDENTICAL
  across 2 consecutive full-suite runs (determinism; no flake in
  either run). No host drift: `git diff --name-only main --
  remote-windows-host` = 0 files (client-only diff ⇒ ZERO host files
  ⇒ NO Windows runner re-run; the authoritative host baselines at
  main are quoted verbatim from the existing records, NOT re-run:
  host ctest 362/362 (mac); Windows runner build_ok/409-reported
  (402 executed + 7 by-design session-0 skips)/selftest_ok @
  `e04ff2ce6b3d50756477520694524f9d32650251` — record: SLEEP-FIX
  integration). Protocol `remote_windows.proto` sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  (schema 0.2.0) re-confirmed UNCHANGED in BOTH trees (host canonical
  + client pinned snapshot) by `shasum -a 256` at the merged head;
  the snapshot `shasum -a 256 -c SHA256SUMS` (from
  `Protocol/Contract/`) → 30/30 OK (re-run at the merged head).
- Flake classification (INTEGRATION re-run, 2 full suites @
  `12e196a2e94fb9d19ce3e34941b0717d56ec4e82`): NO flake in either run
  (2515/2515 both). The pre-existing loopback case
  `loopbackDecryptRouteGapAndMalformedClose` (`MediaStreamSuite`, a
  live NWConnection test this branch does NOT touch — confirmed
  absent from the diff) is a KNOWN pre-existing flake member per the
  branch's honest record (4/8 in an early back-to-back 8-run loop,
  0 in the subsequent 18 runs, main control 16/16 @
  `e5c6cf36fd532918b91b40d591bb3298a85d7ee9`); if it had hit here it
  would have required isolated-green + rerun-green to be classified a
  pre-existing member and routed to the root-cause task (NOT
  blocking, and NOT claimed fixed by this branch) — it did not hit in
  the integration re-run.
- Ownership verdict (INTEGRATION adjudication via `git log --follow`;
  file-level ownership wins over the AGENTS.md directory table —
  AGENTS.md NOT edited): `RemoteWindowDismissalCoordinator.swift` +
  `InputDismissalSuite.swift` = C-WINDOWS, RW-C-008 lineage (both
  created by `f0ce37b14b7750b2e478770f33d948258b60a96b` "feat
  (windows): client input routing + source-side dismissal on video
  windows (RW-C-008)"); `AppController.swift` = shared C-FOUND app
  hub (created by the original client scaffold
  `fee7451f39b4f141bea97360fac1e0b016e7e01e`, touched across
  modules), which the C-WINDOWS branch touches as a legitimate
  module owner. No cross-owner conflict — solo integration (the only
  child running; nobody else touched the repo).
- Live verification PENDING (NOT RUN headless — CLT, no display;
  AppKit UI is code-reviewed only): BOTH defects are
  live-verification-pending in the queued E2E re-run — the video
  window's Close button must VISIBLY close the Mac window (defect
  1), and the window must RESIZE + the fps/resize hints must WRAP
  within the 520pt column (defect 2). Re-tested on the display in the
  E2E pass.

Last updated: 2026-12-05 (FR-12 close_app CLIENT half integration —
INTEGRATION — MERGED (FF) @
`413ab9eee26056813a13344682aa603ac69c4f26`: main fast-forwarded from
`e8ffff474504927755d28848478db7cce7188d3a` to
`413ab9eee26056813a13344682aa603ac69c4f26` — exact (merge-base ==
pre-merge main; zero conflicts). Branch = 1 commit (`413ab9e`), 21
files, +1210/-12: client tree + the 3 shared golden vectors + the
single host vector-test count expectation. The protocol sha256 MUST
stay unchanged for a non-CONTRACT task: confirmed
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
in BOTH trees at the merged head (below). FR-12 close_app client
half (PROTOCOL §11, schema 0.2.0 — the host half is already merged
to main, FR-12 host task @
`e8ffff474504927755d28848478db7cce7188d3a`):
- Codec mirror: `close_app` (K_REQUEST) + `close_app_result`
  (K_RESULT) in `RemoteWindowsCore/Network/ProtocolTypes.swift`
  (`CloseApp { appID, applicationSessionID? }` / `CloseAppResult {
  appID, ok, errorCode, safeMessage }`), `ProtocolCodec.swift`
  (presence semantics: `application_session_id` / `error_code` /
  `safe_message` ABSENT when empty — mirrors host
  `core/protocol_json.cpp:291-316`), `ProtocolValidation.swift`
  (app_id format; session_id ≤ 64; error_code ≤ 64; safe_message
  hygiene — mirrors host `core/protocol_validation.cpp:307-324`).
- `SignalingClient.closeApp(appID:sessionID:)` — PAIRED-ONLY (unpaired
  ⇒ nothing sent, the gate is paired-only: the host HELLO advertises
  NO `close` capability), fresh `request_id` per call, NO sequence
  (PROTOCOL §3), one click = one request, NO auto-retry (the RW-C-010
  power discipline); `onCloseAppResult` callback routed paired-only in
  `handleIncoming`.
- `RemoteWindowsCore/Apps/AppCloseModel.swift` (new, Foundation-only,
  unit-testable): per-app state machine `idle / pendingResult /
  closing / failed(safeMessage)` — `close` gated on paired + app open
  (the launch model's started/running phase is the "is it open"
  source — the host is the source of truth) + not-already-pending;
  on `close_app_result` ok=true ⇒ `closing` (the row is NOT cleared —
  no optimistic clear; the EXISTING host `app_status` `closed` sweep
  is the authoritative "the app is gone" signal and flips the row to
  `idle`); on ok=false ⇒ `failed` with the host's safe_message
  (fallback: the machine error code — never a raw code in resources
  unless the host gave none) + the close is RETRYABLE (the button
  re-enables — the app is still running); `reset()` on session
  teardown (no in-flight close survives a re-pairing).
- AppKit (NOT RUN headless — the CLT has no display; code-reviewed):
  the catalog table gains a **Close column as the 2nd column (right
  after Name)** — the user's request ("a table of already-opened apps
  with a Close button in a 2nd column"). Per-row button enabled IFF
  the session is paired AND the app is open (started/running) AND no
  close is in flight (the model is the backstop); while pending /
  awaiting the sweep ⇒ disabled. Row status: "Closing…" while pending
  (and while `closing`, the row is kept as-is per the spec); a
  failure surfaces the host's safe_message in the row status; the
  sweep flips the row to idle (after which the button is simply
  disabled — the app is no longer open). The app's video windows
  close via the EXISTING `window_remove` path — NO window
  teardown/close-button logic touched. Blocked/failed clicks surface
  `catalog.closeBlocked` / `catalog.closeNotOpen` (no silent no-op).
  Disconnect resets the close state (the `refreshUI` path).
- L10n (6 new keys, `RemoteWindowsCore/Resources/Localizable.en.json`):
  `catalog.column.close`, `catalog.close`, `catalog.closing`,
  `catalog.closeBlocked`, `catalog.closeFailed`, `catalog.closeNotOpen`.
- Shared golden vectors (the task that lands them — the CONTRACT +
  host tasks deferred them): 3 NEW in
  `remote-windows-host/protocol/test-vectors/` — `valid_close_app.json`
  (with session id), `valid_close_app_result.json` (ok with the
  `close_refused`-shaped optional fields, session id echoed in the
  payload), `invalid_close_app_oversized_session_id.json` (65-char
  session id → `invalid_session_id` — the host's
  `protocol_validation.cpp:310-313` is the source of truth; the
  vector's `violation` code matches the host's actual error code).
  Verified on BOTH trees: the client `ProtocolVectorSuite` now
  decodes+validates all 25 vectors (was 22) and the HOST
  `protocol_json_test.cpp` vector expectation updated 22→25 (14 valid
  / 8 invalid → 16 / 9) — the host ctest below is the host-side
  proof. The proto file itself is UNCHANGED by this branch (schema
  0.2.0 + the `CloseApp`/`CloseAppResult` messages came with the
  merged FR-12 CONTRACT task).
- Client pinned snapshot re-synced with
  `tools/sync_protocol_from_host.sh` (SHA256SUMS + PROVENANCE + the 3
  vector files; `shasum -a 256 -c SHA256SUMS` → 30 OK: 3 root files +
  25 top-level vectors + 2 media vectors; PROVENANCE
  `single-repo:e8ffff474504927755d28848478db7cce7188d3a` = the repo
  HEAD at sync time — the sync tool records `git rev-parse HEAD` and
  was run pre-commit with the vectors in the working tree, the tool's
  standard behavior).
- Evidence: `swift build` exit 0 (debug) + FULL `swift build -c
  release` exit 0 (all targets; the `#if DEBUG` runner files stay out
  of release, RW-C-017); `swift run RemoteWindowsAppTests` → EXACTLY
  `TOTAL: 2482 checks across 26 suites, 0 failure(s)` (baseline 2366
  + 116 new checks: 9 `AppCloseSuite` cases + 4 new `ProtocolCodecSuite`
  cases — round-trips incl. presence semantics, validation limits,
  paired-only gating, fresh request_id, no-retry, ok→sweep→idle,
  failure→retryable, late-duplicate ignored, unpaired no-surface,
  reset) — IDENTICAL across 6 consecutive runs (determinism, per the
  tree's flake-history discipline). Host: `cmake --build
  remote-windows-host/build -j && ctest --test-dir
  remote-windows-host/build --output-on-failure` → 355/355 (unchanged
  count — the vector suite's expectation now covers 25 vectors).
  Protocol: canonical `remote_windows.proto` sha256
  `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  (schema 0.2.0) UNCHANGED by this branch in both trees. Host-tree
  diff = test-vectors + the vector test's count expectation ONLY (no
  host .cpp/.hpp logic). Favorites / window teardown / power
  controls / dist packaging untouched (verified in the diff by the
  integrator — gate 1 PASS).

**Review gates (INTEGRATION) — all PASS:** (1) scope — the diff
touches ONLY the client tree + the 3 shared vector files + the single
host vector-test count-expectation line (22→25; 14/8 → 16/9); NO host
.cpp/.hpp logic, NO proto/VERSION/spec change, NO favorites /
window-close-button / teardown / power / dist code (the AppController
hunks are the Close column + `app_status`/`close_app_result` wiring
only); (2) codec parity — the Swift `CloseApp`/`CloseAppResult`
mirror is field-for-field identical to the host
(`core/protocol_types.hpp:178-194`, `core/protocol_json.cpp:291-316`
presence semantics, `core/protocol_validation.cpp:307-324` byte-count
limits, kind flags `close_app` = K_REQUEST / `close_app_result` =
K_RESULT, request_id required, NO sequence — PROTOCOL §3); (3)
vectors — the 3 files match the existing format/metadata exactly,
the invalid vector's `violation` = `invalid_session_id` matches the
host's actual error, 25 vectors execute green on BOTH trees, snapshot
byte-identical to the host tree, `shasum -a 256 -c SHA256SUMS` all OK;
(4) security — no secrets; `SignalingClient.closeApp` paired-only
with a fresh `request_id`, NO sequence, NO auto-retry (the launch /
power discipline); `onCloseAppResult` routed paired-only; the host's
`safe_message` is surfaced verbatim (fallback to the machine error
code only when the host sent none) — no client-side reinterpretation;
no new audit/logging of internals; no arbitrary command execution
(`close_app` carries app_id + optional session id only); (5) L10n
purity — all 6 new user-facing strings via `L10n.t` keys in
`Localizable.en.json`; zero hard-coded user-facing literals in the
added Swift (grep-verified); (6) SHA citations — every 40-hex token
in the changed docs resolves via `git rev-parse --verify`
(`e8ffff474504927755d28848478db7cce7188d3a`,
`82c450cd98e605a8ec99f8d8a80c755cd0bf017e`,
`66ec87a23fd50d2dcf18171ec1df4a56673aadf3`) and the protocol sha256
is cited in full 64-hex; no standalone 37-39-hex tokens introduced
(the known pre-existing 37-hex flag on the host RW-H-011 line is
untouched);
(7) ownership — file-level adjudication, verdict below.

**Independent integration re-verify at the EXACT head
`413ab9eee26056813a13344682aa603ac69c4f26`** (clean tree,
`git rev-parse` verified; the AppKit Close column is NOT RUN
headless — CLT, no display — verified by code review only):
- client: `swift build` → `Build complete!` (exit 0) +
  `swift run RemoteWindowsAppTests` → verbatim `TOTAL: 2482 checks
  across 26 suites, 0 failure(s)` — IDENTICAL across 2 consecutive
  runs (determinism);
- host: `cmake --build remote-windows-host/build -j` (current at the
  head) + ctest → verbatim `100% tests passed out of 355` (355/355,
  the changed vector expectation passes on macOS);
- Windows runner at 413ab9e (DESKTOP-PC, `C:\rwh\pc-coherence`
  detached @ 413ab9e, clean tree; `package` NOT run;
  `C:\rwh\release` untouched; checkout left at the head, clean;
  runner left healthy — `RWH status=ok`): build verbatim
  `RWH sha=413ab9eee26056813a13344682aa603ac69c4f26` +
  `RWH status=build_ok` (only `protocol_json_test.cpp` recompiled —
  exactly the changed file); unit-tests verbatim `100% tests passed
  out of 401` + `RWH ctest_exit=0` + `RWH status=tests_ok` (401/401,
  unchanged count; the 25-vector `ProtocolJson.TestVectorsDirectory`
  passes on Windows too); selftest verbatim
  `{"selftest":true,"passed":true,"stage":"","port":47987,"reply_kind":"launch_result","envelopes":5,"pairing":"accepted","reply_kinds":"hello;pairing_challenge;pairing_result;app_catalog;launch_result;launch_result","error":"","catalog_entries":3,"launch":"started","launch_unknown":"rejected","media_handshake":"accepted","media_handshake_reject":"rejected","media_keyframe":"received","media_packets":3}`
  + `RWH selftest_exit=0` + `RWH status=selftest_ok`;
- protocol sha256 `48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
  in BOTH trees at the head (canonical + pinned snapshot);
  snapshot `shasum -a 256 -c SHA256SUMS` → 30/30 OK.

**Fixture-bug confirmation (implementer's noted deviation):**
CONFIRMED fixture-side, NO production change. The committed
`AppCloseSuite` fixture (`wiredModels(_:)`) wires the client's
`onLaunchResult` / `onCloseAppResult` / `onAppStatus` callbacks to the
SAME model instances the cases drive (mirroring the AppKit wiring —
one `onAppStatus` applies to both models); the first-run 24 failures
came from callbacks wired to throwaway instances, invisible to the
asserted models. The single-commit branch contains the fixed wiring
(0 failures; 2482/2482 × 2 in this re-verify), and the production
diff (`AppCloseModel.swift` / `SignalingClient.swift` /
`AppController.swift`) is feature code only — no test-fixture-driven
production change was needed or made.

**Ownership adjudication (file-level, from `git log --follow`):**
VERDICT — ACCEPTED; the branch follows the established house pattern.
(a) `RemoteWindowsCore/Network/ProtocolTypes/ProtocolCodec/
ProtocolValidation.swift` — single origin (the client protocol
adapter scaffold, `fee7451`) extended by EVERY prior FR client half
(RW-C-007/008/010/011/012, FR-09) the same way; (b)
`SignalingClient.swift` — the same multi-FR client-half lineage;
(c) `AppController.swift` + `Localizable.en.json` — the shared
C-FOUND app file + the centralized L10n resource touched by every
prior FR client half (FR-09 launch UI, RW-C-010 power UI, favorites);
(d) `protocol/test-vectors/` (CONTRACT-owned dir) +
`tests/protocol_json_test.cpp` count expectation — FIRST time a
client task lands shared vectors: explicitly delegated by the FR-12
client task packet (the CONTRACT + host tasks deferred the vectors to
the client half; pure data mirroring the ALREADY-MERGED 0.2.0 schema,
no proto/VERSION/spec change). Precedent note: every prior vector
addition came from a CONTRACT protocol task (`a4f2618`, `19f3a71`) —
future shared-vector updates should prefer a CONTRACT task. The
AGENTS.md directory table remains untouched (house rule).

**Final state:** FR-12 close_app is now COMPLETE on the wire
(CONTRACT `b4a22a48e08c3518024e48f0dd3086732cf5b95a` + host
`255b06ae73a75a9f8ae9818270226fd2b87e75d5` + client
`413ab9eee26056813a13344682aa603ac69c4f26` all merged to main).
USER-VISIBLE only after the client `dist/` repackage + live E2E
against the host (queued — the AppKit Close column is implemented +
code-reviewed, NOT RUN headless, HUMAN:DISPLAY).

Previous header (HI-BOX-CLOSEOUT, merged) follows.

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
FINAL STATE: closeout merged to main (FF @ `0a5880c…`), PC off, client dist
binary `0b921911…` + zip `91e4954e…` — everything ready for the human
re-run (`USER-ACTIONS.md`, repo root).

**Closeout state.** This session's client chain is fully MERGED:
`1ffe88ef2e8873db8b40a5bb2ed94bb55f671e3a` (integration record for
HI-BOX-UI-FIX @ `b2ef690a38c07829d7059487bffcdf0dd146a46f` — the main
window content now scrolls in `NSScrollView` + the media label refreshes
on channel open) → `45755796c772914ea1bcc61857d8fdd4c7d68237` (host
integration record for HI-BOX-VIDEO-FIX @
`6b9e7dba0276f3de8edeced6f495a30ff389ad2f`) →
`82c450cd98e605a8ec99f8d8a80c755cd0bf017e` (integration record for
HI-BOX-FAV-01 @ `a0bdc1dbcb14603eb0cdbc40a3703849b34f24c4` —
per-host favorites filter + star column; full evidence in the entry
below). Verified baselines at current main: `swift build` exit 0 +
`swift run RemoteWindowsAppTests` → EXACTLY `TOTAL: 2366 checks across
26 suites, 0 failure(s)` (2317 + 49 favorites) + full clean `swift
build -c release` exit 0 + loopback probe 60/0/0. The current
`dist/RemoteWindows.app` product binary
`Contents/MacOS/RemoteWindowsApp` sha256
`0b921911d7952538ffbf160becb485c72e141383ef44ae62feeda96be24ba80b`
(re-verified on disk 2026-12-04 04:1x MSK; supersedes the
`b59552d2…` / `b99a9f51…` records, which are historical);
`dist/RemoteWindows-82c450cd98e605a8ec99f8d8a80c755cd0bf017e.app.zip`
sha256 `91e4954ece457fee307da0d8bc0737a3b9e4460a241ccc120c6a4f24f3c711cf`
(on-disk value; the zip was re-archived at 04:01 after the
82c450c commit — its CONTENT is verified: the binary inside hashes to
`0b921911…` above; the zip hash is not reproducible across
archive-metadata changes, the per-file manifest in
`docs/RELEASE_NOTES.md` is canonical).

**PC shutdown (explicit user request).** DESKTOP-PC was shut down on
2026-12-04 (~04:22 MSK, `shutdown /s /t 15` via the approved SSH
session; CONFIRMED DOWN — ssh connect timeout + ping 100% loss,
04:23 MSK). Evidence + the auto-start finding (none — the host is
started manually at the PC's console) are recorded in
`remote-windows-host/docs/STATUS.md` (the closeout entry above the
video-fix entry).

**HUMAN re-run PENDING (the only open item).** The client's part is
READY: the two prior blockers (Applications catalog below the fold /
unscrollable; media label stuck until channel open) are fixed and
merged (UI fix @ `b2ef690…`), the favorites UI is in (filter + star),
and the host side that produced 0 live frames in the 2026-12-03/04 run
is fixed and merged (video fix @ `6b9e7db…`). The full step-by-step
procedure (power on the PC → start the NEW host image at the PC
CONSOLE → re-pair → launch app → answer the one-time WGC consent
prompt → video + input) is in `USER-ACTIONS.md` (repo root, "Re-run
procedure" section). The favorites UI (client-local; first use = star
an app) is USER-VERIFIED in the live E2E of 2026-12-04 (user
confirmation recorded 2026-12-05: the favorites star works as
intended — see the "Implemented and verified" table below).
**MERGED (FF) @ `02249801ae410ad8d734856cde14915c8e52f340`** (branch
`agent/DOCS/HI-BOX-USER-CONFIRMS`, base main @
`723d410f11bdb961111633ddb653bd50adf70099`; docs-only integration —
no builds re-run per the docs-only house rule; baselines quoted from
the `413ab9e…` record: host ctest 355/355, Windows runner
build_ok/401/401/selftest_ok, client 2482/2482 (26 suites), protocol
sha256 `48d844c6…`; this closing docs commit is the merge record).

Last updated: 2026-12-04 (HI-BOX-FAV-01 C-FOUND — user-requested feature:
"make a 'favorites' filter to the applications list (and add a button to
add the app to that list)"; macOS Client tree only, NO protocol change,
NO host-tree change):

FEATURE — the Applications catalog section (main window, last section)
gains (a) a "Favorites" filter checkbox next to the search field (same
`NSButton(checkboxWithTitle:)` style as the Frame Rate section's
Auto-adjust toggle) that, when checked, restricts the table to
favorited apps COMBINED with the search text (favorites ∩ search
match), and (b) a per-row star toggle in a new narrow icon column
(borderless `star` / `star.fill` SF Symbol button; filled = favorited
for the CURRENT host) that adds/removes the row's app for the current
host. Count label: with the filter ON it shows the SHOWN-row count
(favorites ∩ search), with a favorites-specific empty string when zero
rows show; with the filter OFF the existing behavior is unchanged
(total catalog count). The star is client-local — it sends NOTHING to
the Host and works regardless of the `launch` capability gate.

PERSISTENCE — app-level local user preference, per host: one small
JSON file at `~/Library/Application Support/RemoteWindows/favorites.json`
(product-name directory, matching the `RemoteWindows` binary /
`com.pc-coherence.remotewindows` bundle family; directory created on
first save), shaped `{ "<hostKey>": ["app-id", ...], ... }`. hostKey
REUSES the Remembered Hosts identity verbatim:
`RememberedHostsModel.accountID` = `hostName|address:port` (the same
key format the Remembered Hosts feature keys its entries by — the
AppController derives it from `client.hostName` + the connected
endpoint, exactly as `rememberHostOnPairing` does). Only opaque,
host-specific `app_id`s are persisted — NEVER display names. Not
session material, no secrets (a local allow-list of catalog ids).
Missing/unreadable/malformed JSON → the store starts EMPTY (silent —
no crash, no spurious UI error); a favorite whose app the Host no
longer serves is simply not shown (stale favorites are inert, never an
error — the filter is a pure `filter` over the live catalog). Writes
are atomic-ish: temp file in the same directory + atomic
`replaceItemAt` (a crash mid-save leaves either the old or the new
file, never a torn one). Lists persist across app restarts and
re-pairings with the same host; per-host isolation (the same app_id on
two hosts = independent lists).

DESIGN DECISIONS — (1) Model placement: the `FavoritesStore`
(AppKit-free, URL-injectable `init(fileURL:)` with the production
default; `favorites(for:)` / `isFavorite` / `add` / `remove` /
`toggle` → new state / `hostKeys` + the pure
`applyFavoritesFilter(_:favorites:)` for the favorites ∩ search
decision) is a NEW file in `Sources/RemoteWindowsCore/Apps/` — the
task asked for app-level, but the REQUIRED unit tests live in the
2317-check custom runner (`RemoteWindowsAppTests`), which depends ONLY
on `RemoteWindowsCore` (a SwiftPM executable target — the
`RemoteWindowsApp` product — cannot be a dependency), so a library
target is the only place the store can be unit-tested. The addition is
PURELY additive: one new file, ZERO edits to any existing Core source;
all UI wiring stays in the C-FOUND-owned
`Sources/RemoteWindowsApp/App/AppController.swift` (the same
model/Core + thin-AppKit pattern as catalog/resize/frame-rate). (2)
L10n: two NEW keys — `catalog.favorites` ("Favorites") and
`catalog.favoritesEmpty` ("No favorite applications match") — added to
the centralized `Sources/RemoteWindowsCore/Resources/Localizable.en.json`
(resource DATA only — no L10n.swift / Core code change); every new
user-facing string goes through `L10n.t`. (3) Layout: the filter row is
`[searchField (470pt), checkbox]` (search field narrowed 520→470 to
keep the row within the 520pt table width); the star column is 32pt
(widths: name 300 / status 170 / favorites 32, total ≤ 520). (4)
`remove` of a host's last favorite drops the host key (no empty
entries in the file); `add`/`remove`/`toggle` report the NEW
membership state and are idempotent; empty app ids are rejected.

VERIFICATION (this Mac mini, branch `agent/C-FOUND/HI-BOX-FAV-01`,
base main @ `45755796c772914ea1bcc61857d8fdd4c7d68237`, clean; macOS
27.2.1, Swift CLT) — `swift build` (debug) → exit 0, `Build complete!`;
`swift run RemoteWindowsAppTests` → exit 0, EXACTLY `TOTAL: 2366 checks
across 26 suites, 0 failure(s)` (baseline 2317/25 + 49 new checks in
the new `FavoritesSuite` — persistence round-trip across reloads,
add/remove/toggle idempotence + reported state, per-host isolation
(incl. across reload), corrupt/odd-JSON ⇒ empty (garbage, top-level
array, non-array value, non-string ids, empty file, empty-id
normalization), save creates the directory chain + leaves no `.tmp`
behind + byte-stable on no-op, empty-app-id rejection, favorites ∩
search at model level (incl. ∅-is-honest + empty set), removed-favorite
graceful (catalog shrank: removed app simply not shown, stored list
keeps it) — + 2 new L10n key checks in `L10nSuite`); NOTE: `swift test`
exits 1 with "no tests found" under this CLT — EXPECTED, the custom
runner is authoritative. `swift build -c release` → exit 0, `Build
complete!` (ALL targets, incl. the debug-only stubbed test runner).
`bash tools/package_app.sh` → exit 0, `STATUS package_ok`, 15/15
per-file `ARTIFACT` hashes (+ the .app zip) and `codesign --verify
--strict` → exit 0 ("valid on disk", "satisfies its Designated
Requirement"; ad-hoc, com.pc-coherence.remotewindows, arm64). NEW
product binary `Contents/MacOS/RemoteWindowsApp` sha256
`0b921911d7952538ffbf160becb485c72e141383ef44ae62feeda96be24ba80b`
(CHANGED from the merged-main record
`b59552d232058da705c04c61013bee50881398c159fb28d8e53d0b5e42b9402d` —
EXPECTED: the product binary changed). Protocol UNCHANGED: canonical
`remote-windows-host/protocol/remote_windows.proto` AND this tree's
pinned snapshot `Protocol/Contract/remote_windows.proto` both sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
(verified). HONEST LIMITATIONS: the AppKit UI itself (the checkbox
wiring, the star column cells, the count-label/visibility refresh
paths) is NOT unit-testable — the suite is logic-level and does not
touch `AppController`'s window construction; a headless UI test is not
possible on this CLT (no display), so the favorites UI is verified by
the user's human-in-the-box re-run (HUMAN:DISPLAY) — NOT RUN headless,
NOT claimed passed. Headless GUI smoke of the release binary: NOT RUN
(GUI app, no display — the human re-run covers it).

FILES — NEW: `Sources/RemoteWindowsCore/Apps/FavoritesStore.swift`
(store + pure filter), `Tests/RemoteWindowsAppTests/FavoritesSuite.swift`
(8 cases / 47 checks); EDITED:
`Sources/RemoteWindowsApp/App/AppController.swift` (filter checkbox +
star column + `currentHostKey`/`visibleCatalogEntries` + refresh paths),
`Sources/RemoteWindowsCore/Resources/Localizable.en.json` (+2 keys),
`Tests/RemoteWindowsAppTests/main.swift` (suite registration, 25→26),
`Tests/RemoteWindowsAppTests/L10nSuite.swift` (+2 key checks),
`docs/STATUS.md` (this entry). **MERGED (FF) to main @
`a0bdc1dbcb14603eb0cdbc40a3703849b34f24c4`** (FF of branch
`agent/C-FOUND/HI-BOX-FAV-01`, 1 commit, from base main @ `45755796…`;
this closing docs commit is the merge record; the merged revision IS
the verified branch head, so every baseline above stands at the merged
revision — this docs-only delta changes no build input; INTEGRATION
re-verify re-run at branch head `a0bdc1d` AND on the merged revision:
diff scope = exactly the 7 files above (+735/−15: NEW
`FavoritesStore.swift` + `FavoritesSuite.swift`; edited
AppController.swift, Localizable.en.json, L10nSuite.swift, main.swift,
this STATUS.md) and NOTHING else — no drive-by edits, no secrets; host
tree 0 diff; protocol sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
UNCHANGED in both trees; filtered-table star row-mapping verified —
the star's `tag` carries the VISIBLE row index and maps to
`visibleCatalogEntries[row]` (favorites ∩ search), NOT the raw
`model.entries`/`model.visibleEntries` index, with `tag = row`
re-pointed on every `viewFor` pass (the classic filtered-table bug is
avoided); `currentHostKey()` correct in every connection state —
unpaired → `client.hostName` nil → the empty key (no favorites, the
section is hidden anyway), and re-pairing to another host re-derives
`client.hostName` + the connected endpoint (no stale identity), using
the SAME `client.hostName`/`preferences.hostAddress`/`hostPort` as
`rememberHostOnPairing` so the key matches the Remembered-Hosts
account id byte-for-byte; store atomic save + corrupt-JSON paths
correct (same-dir temp + `replaceItemAt`, temp removed on failure,
every corrupt shape → empty, idempotent add/remove/toggle, empty ids
rejected); L10n-only user-facing strings (the icon column's `""` title
is intentional blanking, not a display string); the 49 new checks (47
FavoritesSuite + 2 L10n) assert as documented; `swift build` (debug)
exit 0; `swift run RemoteWindowsAppTests` exit 0 EXACTLY
`TOTAL: 2366 checks across 26 suites, 0 failure(s)`; `swift build
-c release` exit 0; `bash tools/package_app.sh` exit 0 STATUS
package_ok, 15/15 per-file hashes + `codesign --verify --strict` exit
0; product-binary sha256 (the `0b921911…` above) reproduced.
OWNERSHIP RULING — Core placement **ACCEPTED**: the
runner-depends-on-Core claim is VERIFIED (Package.swift:
`RemoteWindowsAppTests` is an `.executableTarget` with
`dependencies: ["RemoteWindowsCore"]` only and `@testable import
RemoteWindowsCore` — the tested model must live in a library target,
not the AppKit app executable), and the Core change is PURELY
additive (one new `FavoritesStore.swift` + 2 JSON resource-data lines;
ZERO edits to any existing Core source); the alternative (a new
library target + Package.swift edit) is heavier and touches build
config; all UI wiring stays in the C-FOUND-owned
`AppController.swift`. HUMAN:DISPLAY re-run — the favorites UI
(checkbox wiring, star column cells, count-label/visibility refresh
paths) is USER-VERIFIED: the user's live E2E of 2026-12-04 (user
confirmation recorded 2026-12-05) exercised it in
`dist/RemoteWindows.app` and the user confirmed the favorites star
works as intended (see the "Implemented and verified" table below).
The remaining items of that same re-run are STILL PENDING — the
HI-BOX-VIDEO-FIX consent run (host tree, base main @ `45755796…` — the
live WGC capture-share verification) and the HI-BOX-UI-FIX entry
above (video-channel label + scroll reachability + catalog launch of
Notepad).)
**MERGED (FF) @ `02249801ae410ad8d734856cde14915c8e52f340`** (branch
`agent/DOCS/HI-BOX-USER-CONFIRMS`, base main @
`723d410f11bdb961111633ddb653bd50adf70099`; docs-only integration —
no builds re-run per the docs-only house rule; baselines quoted from
the `413ab9e…` record: host ctest 355/355, Windows runner
build_ok/401/401/selftest_ok, client 2482/2482 (26 suites), protocol
sha256 `48d844c6…`; this closing docs commit is the merge record).

---

Last updated: 2026-12-03 (HI-BOX-UI-FIX C-FOUND — two live human-in-the-box
UI defects in the macOS Client fixed in ONE file: (A) the main window's
content column is now scrollable, so the last sections (Keyboard Shortcuts
+ the Applications catalog — the ONLY `launch_app` path) are reachable,
and (B) the video-channel label clears "Connecting..." to its open state
on a successful §9.2 media handshake; client-only, NO protocol change, NO
host-tree change, C-FOUND-owned `Sources/RemoteWindowsApp/` only):
(1) DEFECT A (BLOCKING the E2E) — the Applications (catalog) section was
UNREACHABLE. Verified read-only UI trace (HI-BOX-UI-TRACE) with file:line
at base main @ `f6f7e24c24e51be33d5e2d8750674f30fd853a55`: the main window
is ONE NSWindow, content 560x560, styleMask `[.titled, .closable,
.miniaturizable]` — NOT resizable (`AppController.swift`:320-325); the
content column is a single plain vertical NSStackView added DIRECTLY to the
content view, pinned leading+top with a 20pt margin (`AppController.swift`
:434-439, pre-fix), with NO NSScrollView around it (the app's only scroll
view is the 520x200 table scroll INSIDE the catalog section,
`:498-504`); no main menu is installed (`main.swift`:7-13), no second
window, no view switch. The section order (15 arranged subviews,
`:426-432`) puts the Catalog LAST (15th), after the Shortcuts toggle (13th)
+ Shortcuts section (14th, hidden by default). Measured (headless AppKit
replica of the exact layout, paired state, 1 remembered host, 84-entry
catalog): stack content ~919pt in a 560pt content view — the Shortcuts
toggle ~610-634pt, the Applications section ~648-939pt, i.e. its top edge
~88pt BELOW the window bottom; the user sees sections 1-12 only. Catalog
gating is FINE (`refreshCatalogUI` `:1332-1346` —
`catalogSection.isHidden = !paired`; list visible = paired &&
`model.entries.count > 0`; the live state (paired + 84 delivered entries;
host log `app_catalog_request` entries=84) satisfies it), and the
catalog-response→model→UI path is intact (`SignalingClient.swift`:530-544,
`:724-737`; `AppController.swift`:256-261; `CatalogLaunchModel.swift`
:124-129; `ProtocolCodec.swift`:225-240) — the section is un-hidden and
populated; it simply renders outside the window bounds. No in-app
workaround: the only `launch_app` path is table selection + the Launch
button (`launchAction` `:985-1006` → `CatalogLaunchModel.launch`
`:227-241`, gated on paired + launch capability `:208-211`, button
enablement `:1372`). (2) FIX A — wrap the main content stack in an
NSScrollView (`showMainWindow`, now `AppController.swift`:434-462): the
scroll view becomes the window content (`scroll.documentView = stack`;
`hasVerticalScroller = true`; `autohidesScrollers = true`;
`drawsBackground = false`), pinned to the content view on all four edges;
the stack is pinned to `scroll.contentView` leading +20 / trailing -20 /
top +20 (width = the scroll content width, the same 20pt margins as before;
height from the stack's intrinsic content size). The 560x560 default window
size is KEPT — NO `.resizable` added (minimal change; the NSScrollView
approach was preferred over the resizable+grow-to-fit fallback). Result:
the paired-state column (~919pt) scrolls and the Applications section
(header, "N applications available" count, "Search applications" field,
Name/Status table, Launch button) becomes reachable. The hidden sections
(Remote Window Size, Shortcuts) still hide/show correctly inside the scroll
document — `isHidden` on arranged subviews collapses the stack's intrinsic
height unchanged, and their refresh paths were re-checked:
`refreshVideoSizeUI` `:1210-1213` sets `videoSizeSection.isHidden`;
`toggleShortcutsSection` `:833-835` toggles `shortcutsSection.isHidden`;
`refreshCatalogUI` `:1336` sets `catalogSection.isHidden`. The catalog's
own 520x200 table scroll is a nested document view — unaffected. (3)
DEFECT B (cosmetic) — the video-channel label was stuck at
"Connecting...". Verified by APP-DIAG: after a successful §9.2 media
handshake the label never updated. `channel.onOpen`
(`AppController.swift`:1521-1525, pre-fix) called ONLY
`mediaReconnect.noteChannelOpen` (`MediaReconnect.swift`:221-224 — it only
restarts the attempt budget; it fires NO state change, and
`mediaReconnect.onStateChange` is NEVER wired in the AppController
constructor area `:241-248`); `refreshMediaLabel`
(`AppController.swift`:1973-2007) was called ONLY from `syncMediaChannel`
(signaling state changes, `:1477`) and `handleMediaChannelClosed`
(`:1567`). So "Connecting..." (meaning attempt-in-progress, `:1973-2007`)
persisted even with the channel OPEN (proven live: host log
`media.handshake_accept` 20:02:25Z + lsof ESTABLISHED on :47988, stable).
(4) FIX B — call `refreshMediaLabel()` from the `channel.onOpen` handler
(now `AppController.swift`:1544-1555; the call is at `:1553`, on the main
queue immediately after `noteChannelOpen`) — channel-open is the event that
clears "Connecting...". MediaReconnect was NOT restructured (the sanctioned
minimal fix). Verified the state at onOpen: both
`MediaReconnectController.start` (`MediaReconnect.swift`:214) and
`beginReconnectAttempt` (`:295`) call `setState(.active)` before
`channel.connect()`, so at onOpen `state == .active` and
`currentChannel === channel`, and `refreshMediaLabel` reads
`channel.state == .open` → "open" — correct on BOTH the initial-connection
and the bounded-reconnect paths. (5) SCOPE — ONE code file:
`Sources/RemoteWindowsApp/App/AppController.swift` (+33/-3; C-FOUND-owned
`RemoteWindowsApp/`); NO protocol change (canonical + this tree's pinned
snapshot sha256 `e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
UNCHANGED in both trees); NO host-tree change; NO secrets. (6) VERIFICATION
(this Mac mini, branch `agent/C-FOUND/HI-BOX-UI-01`, base main @ `f6f7e24`;
macOS 27.2.1, Swift CLT) — `swift build` (debug) → exit 0, `Build complete!
(4.09 sec)` (only the pre-existing CLT `ld: warning: search path … not
found` + NoUsage warnings, present on main); `swift run RemoteWindowsAppTests`
→ exit 0, EXACTLY `TOTAL: 2317 checks across 25 suites, 0 failure(s)` — the
authoritative logic suite (NOTE: `swift test` exits 1 with "no tests found"
under the CLT — EXPECTED, NOT a failure; the custom runner IS the suite);
`swift build -c release` → exit 0, `Build complete! (7.95 sec)` — ALL
targets; `bash tools/package_app.sh` → exit 0, `STATUS package_ok`, all 15
per-file `ARTIFACT` hashes for the .app + `codesign --verify --strict` →
exit 0 ("valid on disk", "satisfies its Designated Requirement"; ad-hoc,
com.pc-coherence.remotewindows, arm64). NEW product binary
`Contents/MacOS/RemoteWindowsApp` sha256
`b59552d232058da705c04c61013bee50881398c159fb28d8e53d0b5e42b9402d` (CHANGED
from the merged-main record
`b99a9f517a7afdedfd0663e5642036adeb8c2ba9954e195ed0e3f89c91f36a62` —
EXPECTED: the product binary changed; the old .app is currently running on
the user's Mac, and replacing it in-place is safe on macOS). Honest
limitations: the UI change (the scroll-view wiring + the label refresh) is
AppKit UI and is NOT unit-tested — the 2317-check suite is logic-level and
does not touch `AppController`'s window construction; a headless UI test is
not possible on this CLT (no display), so the scroll reachability + the
label clearing are verified by the user's human-in-the-box re-run
(HUMAN:DISPLAY) — NOT RUN headless, NOT claimed passed. Headless GUI smoke
of the release binary: NOT RUN (GUI app, no display — the human re-run
covers it). **MERGED (FF) to main @
`b2ef690a38c07829d7059487bffcdf0dd146a46f`** (FF of branch
`agent/C-FOUND/HI-BOX-UI-01`, 1 commit; this closing commit is the
merge record; the merged revision IS the verified branch head, so
every baseline above stands at the merged revision; INTEGRATION
re-verify in this closing commit — reviewed at branch head `b2ef690`
AND the merged revision: diff scope = exactly the 2 files above
(+147/−3), no drive-by edits, no secrets; constraint structure
verified (scroll pinned to the content view on all four edges, stack
= documentView pinned leading +20 / trailing −20 / top +20 to
scroll.contentView with width = the scroll content width, no bottom
pin, no conflicting constraints, 560×560 non-resizable kept); the
isHidden-driven sections (Remote Window Size, Shortcuts, Catalog)
untouched; `refreshMediaLabel()` is on the main queue immediately
after `noteChannelOpen` in `channel.onOpen`; protocol sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
UNCHANGED in both trees; all 4/4 40-hex citations in this entry
resolved (base sha, protocol sha, new + old product-binary shas —
the old one grounded in the merged-main record); every file:line
citation re-checked against the base `f6f7e24` file (the entry's
stated convention) and the branch head: all resolve; `swift build`
(debug) exit 0; `swift run RemoteWindowsAppTests` exit 0 EXACTLY
`TOTAL: 2317 checks across 25 suites, 0 failure(s)`; `swift build
-c release` exit 0; `bash tools/package_app.sh` exit 0 STATUS
package_ok, 15/15 per-file hashes + `codesign --verify --strict`
exit 0; product-binary sha256
`b59552d232058da705c04c61013bee50881398c159fb28d8e53d0b5e42b9402d`
reproduced. HUMAN:DISPLAY re-run PENDING — the user quits and
reopens dist/RemoteWindows.app (repkgaged in place; the in-place
.app replacement is safe on macOS) and scrolls to the Applications
catalog to Launch Notepad):

---

Last updated: 2026-12-03 (T15 FINAL ACCEPTANCE — agent portion, ORCH —
branch `agent/ORCH/T15-final-acceptance`, base main @
`66ec87a23fd50d2dcf18171ec1df4a56673aadf3` (== origin/main, clean
tree); docs-only — no code, protocol, or build change: protocol sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
UNCHANGED in both trees (canonical + this tree's pinned snapshot);
**MERGED (FF) to main @
`bc26b38d360e498da98f26fbc40dee7274475c83`** (same branch /
integration flow as the host entry; FF of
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
portion COMPLETE) — macOS Client side.** The agent-executable portion
of the v0.1.0 release program is complete, merged, and verified at
main `66ec87a23fd50d2dcf18171ec1df4a56673aadf3` (== origin/main); the
client tree is byte-identical to the RW-C-017 merged revision
(`514e62d8c0db268540d01b1c6dc109b939941460` + its docs record
`0f3ce82f4cbfd2f1fe68bcaacb7b89dc1b768681`) — the later main commits
are host-tree only. Final merged chain: `d3900a1` (docs reconcile,
pre-T15) → `fd0a31d`/`c483af1` RW-H-024 (+ merge record) →
`01c9263`/`4047ac6` RW-H-025 (+ merge record) →
`85efdb0635cee683b138d4054fb2fc0af09f6a20` RW-C-016 (client
`tools/package_app.sh` + client release docs) → `e9565a3` merge record
→ `514e62d8c0db268540d01b1c6dc109b939941460` RW-C-017 (full `swift
build -c release` fix) → `0f3ce82` merge record → `2d27b1b` +
`9364cf3` FLAKE-CAP (host) → `66ec87a` merge record (the base of this
entry — docs-only on the FLAKE-CAP code head).

Final baselines (client; quoted from the RW-C-016/017 integration
records; the client tree is byte-identical at main `66ec87a`, and the
Local sanity below re-ran the suite + probe at this branch head):
- **Debug suite:** `swift run RemoteWindowsAppTests` → EXACTLY
  `TOTAL: 2317 checks across 25 suites, 0 failure(s)` (deterministic —
  re-run verified at the RW-C-017 merged revision, and again at this
  branch head).
- **FULL release build:** `swift package clean && swift build -c
  release` → exit 0, `Build complete! (29.47 sec)` — ALL targets
  (RW-C-017's acceptance core; the pre-existing full-release failure
  is RESOLVED — the dev-only runner is now a debug-configuration
  runner with an honest one-line release stub).
- **Probe:** `swift run RemoteWindowsMediaProbe --loopback` →
  `decodedFrameCount: 60, decodeErrorCount: 0, droppedFrameCount: 0`
  (handshakeOpened true; exit 0).
- **Packaging:** `sh tools/package_app.sh` → `STATUS package_ok`,
  per-file SHA256 manifest **15/15 BYTE-IDENTICAL across runs** (the
  canonical manifest in `docs/RELEASE_NOTES.md`); product binary
  `Contents/MacOS/RemoteWindowsApp` sha256
  `b99a9f517a7afdedfd0663e5642036adeb8c2ba9954e195ed0e3f89c91f36a62`;
  codesign ad-hoc valid (`codesign --verify --strict` exit 0;
  com.pc-coherence.remotewindows, arm64); the bundled-app +
  direct-exec smoke CARRIES OVER by hash identity from the RW-C-016
  record at merged main
  `85efdb0635cee683b138d4054fb2fc0af09f6a20` (the product binary is
  byte-identical to the smoke-tested bundle).
- **Contract:** protocol sha256
  `e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
  (canonical + this tree's pinned snapshot) — unchanged across the
  whole program.

Cross-tree final state (recorded in the host STATUS top entry): host
macOS 317/317; Windows runner verbatim at code head `9364cf3` (363/363
+ selftest_ok); the flake class is RESOLVED at the root (3 members —
RW-H-016, FLAKE-HNET, FLAKE-CAP); `rwh-host.exe` sha256
`dec3167d921ef29ff9d5df5213133564e0ca542f67b6aa5a70a32636e43778d6`
(rotated at the FLAKE-CAP merge `9364cf3` — production C++ change;
pre-FLAKE-CAP `da06e498…` is recorded in the host STATUS history —
see the host T15 entry); runner-script sha256
`9a9c44b4a69791cd25fd1ee16368a963f99f9c1ad35b3a1dd232969121c1dfae`.

Known-minor reconciles (carried deliberately into this change — the
place for them): (1) `tools/package_app.sh` header comment (lines
7–15) REPLACED — it still described the pre-RW-C-017 product-scoping
rationale ("the full release build fails on `@testable import`"); now
it states the post-fix fact: the script builds ONLY the product target
by design (fast, deterministic product artifact), and the FULL `swift
build -c release` of all targets is verified separately and passes
(RW-C-017). COMMENT ONLY — the script body is byte-identical to main
(`git diff main -- tools/package_app.sh` shows only the header comment
lines; a body change would have been a STOP). (2) The "Last
successful build" record below was reconciled to the final state (it
still pointed at the RW-C-017 task branch, "NOT MERGED"). (3) Next
tasks item 5 + the two "T15 final release-acceptance record … still
pending" lines (end of the RW-C-016 and RW-C-017 entries) were
reconciled — the record is THIS entry.

Human-gated remainder + post-v0.1.0 hardening: consolidated in the NEW
root `USER-ACTIONS.md` (this change) — WGC consent for the production
`rwh-host.exe`, real cross-machine E2E, real UI on a display, power /
display-state spot checks, optional input + second-Mac checks; then
the post-v0.1.0 hardening track (NOT in this release): TLS for 47987,
Developer ID / notarization, cross-machine distribution.

Honest limitations (v0.1.0, as in `docs/RELEASE_NOTES.md`): AD-HOC
signing only (no Developer ID, no notarization — cross-machine
distribution requires both; local builds run, another Mac needs
right-click → Open); the `.app.zip` hash is NOT byte-reproducible
(mtime/metadata — the per-file manifest is the CANONICAL artifact
record); the dev-only test runner is DEBUG-CONFIGURATION only (the
release configuration compiles the honest one-line stub, not the
suites); the signaling/control channel (47987) is PLAINTEXT in v0.1.0
(the TLS upgrade is the documented next hardening step — Host
`SECURITY.md` / ADR-0001); the full UI is NOT RUN headless (CLT, no
display — HUMAN:DISPLAY, `USER-ACTIONS.md` item 3).

Local sanity at this branch head (confirms the record matches the live
state; docs-only change): `swift run RemoteWindowsAppTests` → EXACTLY
`TOTAL: 2317 checks across 25 suites, 0 failure(s)`; `swift run
RemoteWindowsMediaProbe --loopback` → 60/0/0; protocol sha256
unchanged in both trees; `git diff main -- tools/package_app.sh` =
header comment lines only (body byte-identical).

---

Last updated: 2026-12-03 (RW-C-017 C-FOUND client build hygiene — the
FULL `swift build -c release` (all targets) now passes; RESOLVES the
RW-C-016 pre-existing finding; client-only, NO protocol change, NO
product-code change): (1) FINDING (re-confirmed at base main @
`e9565a3`) — `swift package clean && swift build -c release` (FULL,
all targets) failed, exit 1: `error:
Tests/RemoteWindowsAppTests/CatalogLaunchSuite.swift:2:18 unable to
resolve Swift module dependency to a compatible module:
'RemoteWindowsCore'` — the dev-only test-runner EXECUTABLE target
`RemoteWindowsAppTests` (the custom assertion-harness runner, NOT
XCTest) uses `@testable import RemoteWindowsCore`, and SwiftPM passes
`-enable-testing` only in the debug configuration, so the release
build of that target fails (Swift 6.4's explicit module build rejects
the import). (2) MEASUREMENT (decision input, before choosing the
fix) — `grep -rln "@testable" Tests/ Sources/` = 26 files, ALL in
`Tests/RemoteWindowsAppTests/` (25 suite/support files +
`Harness.swift`; `main.swift`, `Fixture.swift` and
`VideoConstructionSuite.swift` have no `@testable`). The internal
(non-public) `RemoteWindowsCore` surface the harness actually uses was
enumerated with the compiler itself (scratch copy, `@testable` →
plain `import`, iterate build → expose the named internal symbol →
rebuild until green): 9 distinct symbols across 6 core files —
`MediaFrameReader.init()` (MediaFraming.swift — the class's synthesized
default init; exposing it needs an explicit public init),
`MediaKeys.MediaKeysError` (MediaKeys.swift — nested internal enum),
`MediaReconnectToken.init(id:)` (MediaReconnect.swift — synthesized
memberwise init of a struct with a `public let`), `FrameReader.init()`
(Framing.swift — synthesized class default init),
`RememberedHostsModel.encode` (RememberedHostsModel.swift — internal
static func), `RememberedHost.init(hostName:address:port:sessionKeyHex:)`
(RememberedHostsModel.swift — synthesized memberwise init of a public
struct), `VideoPipeline.ParsedNAL` + its 3 members (VideoPipeline.swift
— the internal result struct of the NAL test surface),
`VideoPipeline.parseNalUnits` + `VideoPipeline.annexBToAVCC`
(VideoPipeline.swift — internal static funcs, already under the
`// MARK: NAL parsing (test surface)` comment). (3) CHOSEN FIX —
OPTION B (debug-only runner), NOT Option A (public test seam) — WHY:
the 9-symbol surface is nominally inside Option A's ≤15 band, but it
is spread across 6 core files in 5 areas, 4 of the 9 are SYNTHESIZED
initializers (exposing them means NEW public init declarations, not
access-level flips — a real public-API growth of the product core),
and Option A would recompile the app product against a changed module
interface, leaving the byte-identical product binary (`Contents/
MacOS/RemoteWindowsApp` sha256 `b99a9f51…`) to chance; Option B
touches ONLY the dev-only runner target — the core module and the
product binary are unchanged BY CONSTRUCTION (the hash constraint is
guaranteed, not verified after the fact), the debug path stays
byte-identical (the `#if DEBUG` branches compile the same source in
debug), and the change stays inside the runner's own write path. (4)
IMPLEMENTATION — `Tests/RemoteWindowsAppTests/`: the 26 `@testable`
files + `VideoConstructionSuite.swift` (no `@testable` import, but it
uses the runner's debug-only `harness` global + `Harness.Case` —
runner-coupled) are each wrapped in a uniform `#if DEBUG ... #endif`
(whole declaration set + a short uniform header comment naming the
reason; the generated `Fixture.swift` is untouched) and `main.swift`
gains the release-configuration stub: `#else` → one honest line
(`RemoteWindowsAppTests is a debug-configuration test runner; build in
debug (swift run RemoteWindowsAppTests) to run the suites.`) +
`exit(0)`. No `Package.swift` change (the target already builds in
both configurations); no `RemoteWindowsCore` change;
`tools/package_app.sh` UNCHANGED — the recorded release command stays
product-scoped (`swift build -c release --product RemoteWindowsApp`),
by design (a packaging tool builds what it ships); the FULL build is
now separately verified. No assertion weakened, no new dependency,
debug suite logic/order/output untouched. (5) DOCS —
`docs/RELEASE_NOTES.md`: the "Why the release build is product-scoped"
pre-existing-finding paragraph replaced with the RESOLUTION (option +
rationale + clean full-release evidence + the explicit note that
`package_app.sh` stays product-scoped while the full build is
verified); the "full-package release build does not compile"
known-limitation bullet removed (no longer true). `docs/STATUS.md`:
this entry; the "Last successful build" record updated to this branch;
the stale RW-C-016 "NOT MERGED" state texts (Next tasks item 5, the
old "Last successful build" header, the `.app` bundle NOT-implemented
bullet) reconciled — RW-C-016 IS merged to main @ `85efdb0` (the
merge record in the entry below stands; only the downstream section
wording was left stale by the integration docs commit `e9565a3`).
(6) VERIFICATION (this Mac mini, branch `agent/C-FOUND/RW-C-017`,
base `e9565a3`; macOS 27.2.1, Swift 6.4.2 CLT; full-release first,
then the debug suite) — `swift package clean && swift build -c
release` → exit 0, `Build complete! (29.21 sec)` — the FULL build,
ALL targets (the acceptance core; the only diagnostics are the
pre-existing CLT `ld: warning: search path … not found` toolchain
warnings, present on main as well); `swift build` → exit 0 (`Build
complete! (31.41 sec)`); `swift run RemoteWindowsAppTests` → exit 0,
EXACTLY `TOTAL: 2317 checks across 25 suites, 0 failure(s)` (234 PASS
lines, 0 FAIL lines — identical behavior to the main baseline: same
suites, same order, same output); `swift run RemoteWindowsMediaProbe
--loopback` → exit 0, JSON report `decodedFrameCount: 60,
decodeErrorCount: 0, droppedFrameCount: 0` (receivedFrameCount 60,
receivedKeyframeCount 2, handshakeOpened true); `swift run -c release
RemoteWindowsAppTests` → exit 0, prints exactly the honest stub line
`RemoteWindowsAppTests is a debug-configuration test runner; build in
debug (swift run RemoteWindowsAppTests) to run the suites.`;
packaging regression `sh tools/package_app.sh` → exit 0, `STATUS
package_ok`, ALL 15 per-file `ARTIFACT` hashes BYTE-IDENTICAL to the
merged-main record in `docs/RELEASE_NOTES.md` — in particular
`Contents/MacOS/RemoteWindowsApp
sha256=b99a9f517a7afdedfd0663e5642036adeb8c2ba9954e195ed0e3f89c91f36a62`
(the product binary is byte-identical to the merged-main record);
only the zip line differs (the checkout SHA in the artifact name + the
documented mtime/metadata zip-hash non-reproducibility); protocol
UNCHANGED in both trees (canonical + client pinned snapshot sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`);
`git status --porcelain`: only the 28 `Tests/RemoteWindowsAppTests/`
files (27 wraps + `main.swift`; `dist/` is gitignored). MERGED to main
@ `514e62d` (FF-merge from base main @ `e9565a3`; independent
INTEGRATION re-verify at the EXACT branch head (514e62d, clean tree):
diff review — all 28 runner files are PURE wraps (a uniform 6-line
reason header + `#if DEBUG` + `#endif` per file, with one documented
header variant in `VideoConstructionSuite.swift`; the only removed
lines in the whole diff are 3 identical closing braces from
trailing-newline normalization — zero modified suite/assertion/order
lines), `main.swift` keeps the full suite dispatch under `#if DEBUG`
with the one-line honest `#else` stub + `exit(0)`, docs accurate and
secret-free, protocol sha256 `e1875235…` identical in BOTH trees, and
`tools/package_app.sh` byte-identical to base (empty diff); then
`swift package clean && swift build -c release` → exit 0, `Build
complete! (29.47 sec)` — the FULL build, ALL targets (only diagnostics:
the pre-existing CLT `ld: warning: search path … not found` toolchain
warnings), `swift build` → exit 0, `swift run RemoteWindowsAppTests`
→ exit 0, EXACTLY `TOTAL: 2317 checks across 25 suites, 0 failure(s)`
(twice, deterministic), `swift run RemoteWindowsMediaProbe --loopback`
→ 60 decoded / 0 errors / 0 dropped, `swift run -c release
RemoteWindowsAppTests` → exit 0 + the exact stub line; AND at the
MERGED revision: `swift build -c release` → exit 0, `Build complete!
(5.70 sec)` — incremental on the identical revision already freshly
clean-built at the branch head, `swift run RemoteWindowsAppTests`
→ 2317/2317 (25 suites, 0 failures), `swift run
RemoteWindowsMediaProbe --loopback` → 60/0/0, fresh `sh
remote-windows-client/tools/package_app.sh` from the repo root → exit
0, `STATUS package_ok` — all 15 per-file ARTIFACT hashes
BYTE-IDENTICAL to the recorded merged-main manifest (in particular
`Contents/MacOS/RemoteWindowsApp` sha256
`b99a9f517a7afdedfd0663e5642036adeb8c2ba9954e195ed0e3f89c91f36a62` —
the product binary is byte-identical to the merged-main record); only
the zip line differs (the merged-head SHA in the artifact name + the
documented mtime/metadata zip-hash non-reproducibility); `codesign
--verify --strict` → exit 0 (adhoc, com.pc-coherence.remotewindows,
arm64). BUNDLED-APP SMOKE CARRY-OVER (not re-launched): the packaged
product binary is byte-identical to the bundle smoke-tested at merged
main `85efdb0` (BOTH launch modes — LaunchServices `open` + direct
exec, alive, SIGTERM by PID, confirmed gone, 0 new crash reports — per
the RW-C-016 merge record below), so that smoke evidence carries over
unchanged; the full UI remains NOT RUN headless (CLT, no display —
HUMAN:DISPLAY). Option A (public test seam) was MEASURED (9 distinct
internal symbols, 4 of them synthesized inits, across 6 core files)
and REJECTED — exposing synthesized inits forces NEW public API
declarations and would recompile the product against a changed module
interface, while Option B guarantees the byte-identical product
binary by construction. KNOWN-MINOR (left untouched for the T15 final
docs commit, house precedent): `tools/package_app.sh` header comment
lines 7–15 still carry the pre-fix product-scoping rationale ("the
dev-only test-runner … does NOT compile in release mode"), now
stale-but-harmless — the script itself stays product-scoped BY DESIGN
(a packaging tool builds exactly what it ships) and was deliberately
left byte-identical by this change. Honest limitations: the test
runner is DEBUG-ONLY (the release configuration compiles the honest
one-line stub, not the suites); ad-hoc signing only (no Developer ID,
no notarization — cross-machine distribution is future work); the zip
line is hash-non-reproducible (mtime/metadata — the per-file manifest
is the CANONICAL artifact record). The T15 final release-acceptance
record (orchestrator) — NOW RECORDED: the T15 FINAL ACCEPTANCE entry
at the top of this file + the root `USER-ACTIONS.md` (this change).
Previous: 2026-12-03 (RW-C-016 C-FOUND .app bundle packaging +
release tooling + client release docs — T15 Stage-11 release, CLIENT
half; the HOST half (RW-H-024) is already on main; MERGED to main @
`85efdb0` — the full record incl. the integration re-verify follows
below): (1) SCOPE — a
deterministic `tools/package_app.sh` that release-builds the SwiftPM
app, assembles a proper `RemoteWindows.app` bundle (Info.plist +
executable + the SwiftPM resource bundle, ad-hoc signed), and emits a
machine-readable artifact manifest (per-file SHA256 = canonical) +
`.app.zip`; plus `docs/RELEASE_NOTES.md` (v0.1.0 client entry, host
house style) + `docs/TROUBLESHOOTING.md`; verified on this Mac mini
(CLT only, no full Xcode). NO runtime behavior changes, NO protocol
change, NO Sources/test changes. (2) FINDING (PRE-EXISTING, reported
NOT fixed — Sources/tests/Package.swift are outside this task's write
scope) — the FULL `swift build -c release` does NOT compile on clean
main (base `4047ac68`): the dev-only test-runner executable
`RemoteWindowsAppTests` uses `@testable import RemoteWindowsCore` (17
test files), and SwiftPM passes `-enable-testing` only in debug mode
— under the release configuration Swift 6.4.2's explicit module build
rejects the import: `unable to resolve Swift module dependency to a
compatible module: 'RemoteWindowsCore'` ("module built without
'-enable-testing'" / "built for incompatible target"); reproducible
after `swift package clean` (not cache pollution). The SHIPPED
product compiles in release: `swift build -c release --product
RemoteWindowsApp` exit 0 — THAT is the recorded release command in
the script + docs (a genuine -O/WMO release binary, never a debug
substitute). Route as a package-maintenance finding (e.g. replace
`@testable` with a public test seam, or scope the release build to
products). (3) IMPLEMENTATION — `tools/package_app.sh` (NEW;
deterministic: no network, no credentials, no hardcoded machine
paths — runs from the repo root or the client tree via the script's
own location; optional `--dist <dir>`, default
`remote-windows-client/dist/`): (a) `swift build -c release
--product RemoteWindowsApp` (log → `dist/release_build.log`); (b)
locates the binary + the SwiftPM resource bundle via
`--show-bin-path` (no hardcoded `.build` layout — this toolchain
resolves products to `.build/out/Products/Release`); (c) assembles
`dist/RemoteWindows.app`: static Info.plist (CFBundleIdentifier
`com.pc-coherence.remotewindows`, CFBundleName `RemoteWindows`,
CFBundleDisplayName "Remote Windows Client", CFBundleExecutable
`RemoteWindowsApp`, CFBundlePackageType `APPL`, version 0.1.0/0.1.0,
LSMinimumSystemVersion 13.0, NSHighResolutionCapable true,
CFBundleInfoDictionaryVersion 6.0, CFBundleDevelopmentRegion en; NO
CFBundleIconFile — no `.icns` asset exists in the repo and none was
fabricated; `plutil -lint` clean), `Contents/MacOS/RemoteWindowsApp`,
and the resource bundle (`Localizable.en.json` for `L10n` via
`Bundle.module`) copied to BOTH `Contents/MacOS/` and
`Contents/Resources/` — empirically verified layout: the release
`Bundle.module` accessor resolves `Bundle.main.resourceURL` /
`Bundle(for:).resourceURL` / `Bundle.main.bundleURL`, which differ by
launch mode (a LaunchServices `open`: bundleURL = the .app root,
resourceURL = `Contents/Resources` → the Resources copy resolves;
direct exec: bundleURL = `Contents/MacOS` → the MacOS copy resolves;
a probe app measured both on this macOS 27.2.1); a missing bundle =
`fatalError` at startup (the app builds its main window from L10n
strings at `applicationDidFinishLaunching`), so the 4 s liveness
smoke is a real resource-resolution test; (d) ad-hoc codesign — the
NESTED bundles are signed first (codesign rejects an unsigned nested
code object; `--deep` is deprecated), then the .app: `codesign
--force --sign - --timestamp=none` (log → `dist/codesign.log`) +
`codesign --verify --strict`; (e) machine-readable manifest:
`BASE_SHA=<git HEAD>` + `DIST=` + one `ARTIFACT name=<path relative
to the .app root> sha256=<hash>` line per file inside the .app
(`LC_ALL=C` sorted) — the per-file manifest is the CANONICAL
reproducible record — + the `ditto -c -k --sequesterRsrc --keepParent`
zip `RemoteWindows-<40-hex-sha>.app.zip` + its hash + a final
`STATUS package_ok` (`STATUS package_failed reason=...` + exit 1 on
any failure — never an ok without a complete manifest). The zip hash
is NOT guaranteed reproducible across runs/machines (archive
metadata/mtimes) — documented; the per-file manifest is canonical.
Root `.gitignore`: one-line `dist/` addition (the output dir was not
covered by any existing pattern; decision recorded here). (4) DOCS —
`docs/RELEASE_NOTES.md` (NEW; v0.1.0 client entry mirroring the host
house style: scope, exact build + package commands incl. the CLT-only
environment note, the .app layout + Info.plist summary, the verbatim
artifact manifest, protocol v0.1.0 sha256, ports 47987/47988 +
LAN-only/no-internet posture, the ad-hoc-signing + no-notarization
limitation with the Gatekeeper note (local builds run; distribution to
other Macs requires Developer ID + notarization — future work), and
the honest HUMAN-gated known-limitations list); `docs/TROUBLESHOOTING.md`
(NEW: connecting + the pairing-code flow incl. TTL 300 s / 3 attempts
/ 60 s lockout / rotation, "no video after pairing" (47988, §9.6
typed close reasons, the bounded 1/2/4/8/8 s auto-reconnect + the
honest `.mediaLost`), remembered hosts + Keychain (forget flow; the
fresh 6-digit code is still required per v0.1.0 — no passwordless
reconnect), frame-rate readout meanings (target vs measured vs decode
FPS vs queue depth), headless/CLT limitations, ports + firewall (LAN
scope), crash/log triage (Console.app / crash reports; the app writes
no long-term log), no-secrets rule). (5) VERIFICATION (this Mac mini,
branch `agent/C-FOUND/RW-C-016`, base `4047ac68`; macOS 27.2.1, Swift
6.4.2 CLT) — `swift build` exit 0; `swift run RemoteWindowsAppTests`
2317/2317 checks, 25 suites, 0 failures (matches the main baseline);
`swift run RemoteWindowsMediaProbe --loopback` 60 decoded / 0 errors /
0 dropped (handshakeOpened true); `swift build -c release --product
RemoteWindowsApp` exit 0; `sh tools/package_app.sh` (from the client
tree) exit 0, `STATUS package_ok`, 15 per-file ARTIFACT lines + 1 zip
line (verbatim in `docs/RELEASE_NOTES.md`); DETERMINISM — two
independent runs at the same tree state produced BYTE-IDENTICAL
per-file hashes (the canonical record is reproducible) while the zip
hash differed (the documented metadata caveat — honest);
`codesign --verify --strict --verbose=2 dist/RemoteWindows.app` →
"valid on disk" + "satisfies its Designated Requirement", exit 0
(`codesign -dvv`: Identifier=com.pc-coherence.remotewindows,
Format=app bundle with Mach-O thin (arm64), flags=0x2(adhoc),
Signature=adhoc, Info.plist entries=11); BUNDLED-APP SMOKE TEST —
(1) `open dist/RemoteWindows.app` (LaunchServices — proves the BUNDLE
+ the `Contents/Resources` resource-bundle copy): process alive after
4 s (pid 4158), SIGTERM by PID, confirmed gone, no new crash report
in `~/Library/Logs/DiagnosticReports/`; (2) direct exec of
`Contents/MacOS/RemoteWindowsApp` (proves the `Contents/MacOS` copy):
alive after 4 s (pid 4429), clean kill by PID ("Terminated: 15"),
confirmed gone. Protocol UNCHANGED in both trees (canonical sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c` —
client-only change, snapshot untouched). `git status`: only the
write-path files + `dist/` (now gitignored). MERGED to main @
`85efdb0` (FF-merge from base main @ `4047ac68`; independent
INTEGRATION re-verify at the EXACT branch head (85efdb0, clean
tree): `swift build` exit 0 + `swift run RemoteWindowsAppTests`
2317/2317 (25 suites, 0 failures) + `swift run RemoteWindowsMediaProbe
--loopback` 60 decoded / 0 errors / 0 dropped; AND at the MERGED
revision (fresh `sh remote-windows-client/tools/package_app.sh`
run from the repo root: exit 0, `STATUS package_ok` — all 15
per-file ARTIFACT hashes BYTE-IDENTICAL to the recorded
final-head manifest; the zip line differs only by the merged-head
SHA in the artifact name + the documented mtime/metadata
zip-hash non-reproducibility — `codesign --verify --strict` exit 0
(adhoc, com.pc-coherence.remotewindows, arm64); bundled-app smoke
in BOTH launch modes at the merged head: `open` (pid 17946) +
direct exec (pid 18174), alive after 5 s, SIGTERM by PID,
confirmed gone, 0 new crash reports in
`~/Library/Logs/DiagnosticReports/`). Review findings: client-tree
only (5 files — 4 under remote-windows-client/ + the one root
`.gitignore` `dist/` line; 0 diff lines under remote-windows-host/
or Protocol/Contract/); no protocol change (canonical sha256
e1875235… unchanged in BOTH trees); `package_app.sh` has no network
calls, no credentials, no hardcoded machine/user paths (FR-14 —
paths resolve from the script's own location; `--dist` optional;
verified running from the repo root); the ok-path emits the
complete manifest + `STATUS package_ok` LAST (failure = `STATUS
package_failed reason=...` + exit 1, never an ok without a complete
manifest); the dual resource-bundle copy is load-bearing in BOTH
directions (the release `Bundle.module` accessor — verified against
the generated SwiftPM source — resolves `Bundle.main.resourceURL` /
`Bundle.main.bundleURL` differently by launch mode: LaunchServices
`open` → the `Contents/Resources` copy, direct exec → the
`Contents/MacOS` copy; a missing copy = `fatalError` at the first
L10n use); docs contain no secrets (artifact hashes only); the
pre-existing full-`swift build -c release` failure is RE-STATED and
ROUTED, NOT fixed (re-confirmed at the merged head: exit 1,
`unable to resolve Swift module dependency to a compatible module:
'RemoteWindowsCore'` in the dev-only `RemoteWindowsAppTests`
target — SwiftPM passes `-enable-testing` debug-only; the
product-scoped `swift build -c release --product RemoteWindowsApp`
remains the recorded release command); honest limitations: ad-hoc
signing only (no Developer ID, no notarization — cross-machine
distribution is future work), zip-hash non-reproducibility
(documented — the per-file manifest is the CANONICAL artifact
record). The T15 final release-acceptance record (orchestrator) — NOW RECORDED (the T15 FINAL ACCEPTANCE entry
at the top of this file + the root `USER-ACTIONS.md`, this change).
Previous: 2026-12-02 (RW-C-015 C-MEDIA media-channel auto-reconnect
+ performance documentation — the CLIENT half of the MERGED host
RW-H-023): (1) ASSESSMENT (read-only, pre-change honest behavior) —
today a media-channel (47988) DROP mid-session (socket close, a §9.6
GCM-tag failure → `authenticationFailed`, a framing failure →
`malformedHeader`, or the stream going silent) makes the AppController
tear down: `mediaChannel = nil`, `streamState = nil`,
`pipeline.removeAll()`, and a "Closed" label — NO re-handshake, NO
timer, NO re-connection: the user must FULLY RE-PAIR. There was NO
auto-reconnect logic anywhere. `MediaStreamState`
(`RemoteWindowsCore/Media/MediaStreamState.swift`) holds the per-window
GCM cipher (derived key + 8-byte nonce prefix + per-window
`packet_counter` starting at 0 per registration) — it is DROPPED on a
media drop; §9.6 handling = a typed close (never a crash, FR-13). (2)
IMPLEMENTATION — `RemoteWindowsCore/Media/MediaReconnect.swift` (NEW,
AppKit-free, deterministic): `MediaReconnectController` — a
main-thread bounded state machine (`.idle` / `.active` /
`.reconnecting(attempt:)` / `.mediaLost`): DETECT = the channel it
created reports `onClosed(reason != nil)` (every §9.6 typed close +
socket close funnels through it; a clean close while still PAIRED also
re-establishes) → RE-ESTABLISH = a FRESH `MediaChannel` + a FRESH
`MediaStreamState` (EVERY per-window `packet_counter` → 0 — MUST match
the Host's per-Conn reset, RW-H-023, or the GCM tags fail) +
`pipeline.resetDecoders()` (fresh `VTDecompressionSession` per window,
sinks/surfaces RETAINED — the held last frame stays up) + a re-run of
the §9.2 handshake (16-byte host nonce → 32-byte HMAC-SHA256 reply)
with the EXISTING session key — NO re-pairing, no code re-entry, the
signaling channel (47987) stays up and unauthenticated re-connections
are still rejected by the Host. The re-connection's decode starts on a
KEYFRAME (the Host's re-connected consumer's first packet is the fresh
keyframe, RW-H-023, §9.5 anchor — the client's fresh decoder rejects a
mid-GOP P, counted, never a crash). BOUNDED + HONEST: backoff 1s/2s/
4s/8s/8s (capped), at most 5 reconnect attempts per drop incident →
the honest `.mediaLost` state (L10n `video.channel.mediaLost` — the
user re-pairs); NEVER an infinite loop. Gated on `isPaired`
(signaling teardown → `.idle`, the normal disconnect flow owns the UI).
ONE CONNECTION: the controller owns at most ONE `MediaChannel` at a
time (a retry is created only AFTER the previous close is delivered) —
the Host's one-media-connection-per-session supersession (RW-H-023)
then retires any stale duplicate server-side (no double-push).
`MediaChannel.onOpen` (NEW hook, fires once per connection at
handshake accept, on the channel queue) ends the incident (the attempt
budget restarts). `VideoPipeline.resetDecoders()` (NEW): fresh
`StreamSession` per window (fresh counters + fresh FR-06 metrics),
old VT sessions released, sinks NOT closed. `VideoPipeline`
CORRECTNESS FIX: a decode RESOLUTION now settles on the FED session
(captured at feed time) instead of a by-`windowID` re-lookup — a late
VT completion landing after a `resetDecoders()` no longer pollutes the
FRESH session's counters (the re-connection's counters count only the
re-connection's frames; §9.5). AppController (thin AppKit layer,
CODE-REVIEWED HEADLESS — the GUI was NOT launched): `mediaReconnect`
wiring (`isPaired: client.state == .paired`; `makeChannel` builds the
fresh state + re-registers the known windows [the Host does NOT
re-announce on reconnect] + `resetDecoders()` + wires
`onOpen`/`onClosed` back into the controller; the reconnect status
shows L10n `video.channel.reconnecting`). (3) DOCS —
`docs/PERFORMANCE.md` REWRITTEN (the old file said "no video path
exists yet"): the measured metrics (Host `stream_status.actual_fps` —
the ACTUAL emitted rate over a rolling 2 s window, NOT the target,
RW-H-021; client `FrameMetricsTracker` decode FPS / queue depth /
arrival→display latency, 1 Hz samples, RW-C-012; shown in the Frame
Rate readout); the per-window FPS policy (target [0, 240];
drop-to-hit pacing in the Host push path; the bounded auto policy —
degrade ≥8 queued OR ≥250 ms sustained 5 samples, recover ≤2 AND
≤120 ms sustained 15 samples [hysteresis: recover strictly inside
degrade; 3× slower], steps max(1, t/4) down / +5 up [asymmetric
anti-oscillation], bounds [5, 240] — the policy never pauses, 0 is an
explicit user action only; user override; per-window independence);
the keyframe-preservation invariant (an IDR is never dropped when
target > 0; the §9.5 `latest_key_` anchor is retained independently of
the drop-obsolete `latest()` slot — a fresh consumer always starts on
a keyframe); the per-window resource model + no-leak guarantee (Host:
capture/paced encoder/LatestFrameStore freed via
`onWindowReleased`, RW-H-023; Client: VT session +
VideoSurfaceView + metrics tracker, `resetDecoders()` releases old VT
sessions, teardown releases pipeline/state/channel); the release build
config (RelWithDebInfo — RW-H-023); the offline/LAN-only posture
(RW-H-022 — exactly two LAN ports, no internet dependency anywhere);
+ the HONEST note: the code-level tests use fake capture/encode (no
real WGC) — the documented numbers are the MECHANISM + the
measured-metric DEFINITIONS, NOT real-world benchmarks; real-world
FPS/latency/resource usage come from the HUMAN-gated `HUMAN:E2E` +
`HUMAN:DISPLAY` (no benchmark figures fabricated). (4) TESTS —
`MediaReconnectSuite` (5 cases, ~27 checks) over the in-test
`FakeMediaServer` loopback (127.0.0.1, EPHEMERAL port, scripted
§9.2/§9.4 stub — NO real network, NO GUI launch):
`dropDetectedReestablishedWithExistingKey` (drop DETECTED →
RE-ESTABLISHED — the fake server sees the SAME 32-byte MAC on
connection 2 as on connection 1 = the §9.2 handshake re-done with the
EXISTING session key, NO re-pair; the re-connection's per-window
`packet_counter` restarted at 0 [its frame decrypts — a continued
counter would have failed every GCM tag] while the OLD state shows 3
consumed; exactly ONE connection until the drop; the session stays
paired); `reconnectedConsumerStartsOnKeyframe` (REAL H.264 — the
probe's generated 60-AU fixture mirrored into the test target —
through the production decode pipeline: connection 2's mid-GOP P is
counted + REJECTED (FR-13), the first DECODED frame after the drop is
the keyframe, §9.5); `boundedRetriesThenHonestMediaLost` (a
reject-everything host: backoffs 1,2,4,8,8 s asserted, 5 attempts,
then the honest `.mediaLost` — NOT an unbounded loop);
`stopCancelsPendingRetryAndNoRetryWhenUnpaired` (stop() cancels the
pending retry + self-closes; an unpaired session never retries);
`performanceDocSmokeCheck` (PERFORMANCE.md references RW-C-012 /
RW-H-021 / RW-H-023 / RW-C-015 / VideoToolbox / RelWithDebInfo /
HUMAN-gated + carries the no-fabricated-benchmarks note). The two
network scenarios run with a BOUNDED scenario retry (3 attempts; the
scenario logic is deterministic — the loopback environment under
machine load is not; sub-checks accumulate and ONE final expectation
is recorded per scenario — no partial-attempt failures pollute the
count). `FakeMediaServer` gained `receivedMACs` / `connectionCount`
(the re-handshake proof). (5) VERIFICATION: `swift build` exit 0;
`swift run RemoteWindowsAppTests` 2317/2317 (25 suites — 2274
baseline + 43 new from `MediaReconnectSuite`, 5 cases: the 2 network
scenarios each record exactly ONE final expectation because of the
bounded scenario retry; 0 failures; DETERMINISTIC — 4 consecutive
green runs on this host, after the transient-state waits were replaced
by persistent-fact waits [an open→frames→drop cycle completes in
milliseconds — a poller can miss the `.open` state entirely] and the
decode-resolution attribution fix landed). `swift run
RemoteWindowsMediaProbe --loopback` 60 decoded / 0 errors / 0 dropped.
The host tree is UNCHANGED (client-only — the host suite was NOT
re-run). The canonical protocol is UNCHANGED (sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c —
the client's pinned snapshot matches). No secrets committed (only
synthetic derived values in tests). MERGED to main @ `99d8f89`
(FF-merge from base main @ `80e8337`; independent INTEGRATION
re-verify at the EXACT branch head AND the MERGED revision: `swift
build` exit 0 + `swift run RemoteWindowsAppTests` 2317/2317 (25
suites, 0 failures — two consecutive green runs at the branch head,
a third green at the merged head) + `swift run RemoteWindowsMediaProbe
--loopback` 60 decoded / 0 errors. Review findings: client-tree only
(11 files, all under remote-windows-client/ — 0 diff lines under
remote-windows-host/ or protocol/); no protocol change (canonical
sha256 e1875235… unchanged); NO-REPAIR invariant holds (the session
key is derived ONCE at pairing and reused for every re-handshake —
the fake server observes the IDENTICAL 32-byte 9.2 MAC on connection
2 as on connection 1, and the session stays paired through the
incident; NO re-pairing, no code re-entry; unauthenticated
re-connections are still rejected by the host); STREAM-STATE RESET
verified (FRESH MediaStreamState per (re)connect — the re-connection's
per-window packet_counter == 1 after one packet, restarted at 0, NOT
continued from 3, matching the host's per-Conn reset; the 8-byte GCM
nonce prefix re-derived; known windows re-registered;
resetDecoders() installs fresh VT sessions with the sinks retained);
STARTS-ON-KEYFRAME verified with REAL H.264 through the production
pipeline (exactly ONE frame decoded after the drop — the keyframe;
the mid-GOP P is counted in decodeErrorCount, never a crash, FR-13);
BOUNDED + HONEST verified (the exact backoff sequence [1000, 2000,
4000, 8000, 8000] ms asserted, at most 5 attempts per drop incident,
then the honest .mediaLost — no further retry scheduled; a healthy
re-open restarts the budget; unpaired → .idle, stop() cancels the
pending retry); NO-TWO-CONNECTIONS (the old channel is closed BEFORE
the new one exists; the client relies on the host's one-per-session
supersession, RW-H-023); the decode-resolution CORRECTNESS FIX is
real + correct (a late VT completion after resetDecoders() settles on
the FED session, not a by-windowID re-lookup); the tests are real
(fake in-test transport on 127.0.0.1, no real network, no GUI
launch — the AppKit layer is code-reviewed headless); no secrets
(only synthetic derived values in tests); PERFORMANCE.md §7 check
count corrected to the actual 2317). Previous: 2026-12-02 (RW-C-014 C-SEC Keychain pairing-secret
persistence, FR-10 / Stage-11 security — the CLIENT half): (1) PAIRING
ASSESSMENT (read-only; NO protocol change — the canonical
`remote_windows.proto` is byte-identical, sha256
e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c, and
the client's pinned snapshot matches it) — the "shared secret" is the
ONE-TIME 6-digit tray code (TTL 300 s, 3 attempts, 60 s lockout; the
host rotates it); the session key is DERIVED deterministically by
both sides from (code, host_name) — there is NO separate longer-lived
credential: `PairingResult` carries only accepted/error_code/
safe_message and EVERY new TCP connection starts Unpaired (HELLO
re-issues the challenge). Pairing material lived NOWHERE persistent
before this change (host identity in UserDefaults — address/port only;
code + session key in-memory per launch); the user re-entered
identity + fresh code every launch. RW-H-022's source-IP allow-list
only keeps the socket ADMITTED at accept time — a reconnect from a
trusted IP STILL needs a fresh code (trust ≠ passwordless). (2)
KEYCHAIN SEAM — the `KeychainStore` protocol (store/read/delete/
accounts) in RemoteWindowsCore with `MacOSKeychainStore` (Security:
kSecClassGenericPassword, kSecAttrService = a stable product-
namespaced id, per-host kSecAttrAccount, kSecAttrAccessible =
`kSecAttrAccessibleWhenUnlockedThisDeviceOnly` — never synced to
iCloud, never on another device, never readable while locked;
SecItemAdd/SecItemUpdate/SecItemCopyMatching/SecItemDelete, idempotent
delete; CORRUPT-ITEM SAFE: a malformed existing item is treated as
absent, never a crash) — the REAL Keychain is CODE-REVIEWED, NOT
executed in the headless tests (no user session in CI) — plus an
in-memory `FakeKeychainStore` for the tests. (3) PAIRING-SECRET
STORAGE — one Keychain item per host: JSON v1
{v, hostName, address, port, sessionKeyHex?} keyed by account
"hostName|address:port"; identity-only items are allowed (the key is
optional); the secret bytes go ONLY through the store seam — NEVER a
plaintext file, NEVER UserDefaults (a test deep-scans the suite's
effective UserDefaults for the key material and asserts the persistent
domain stays empty), NEVER logged. (4) REMEMBERED-HOSTS MODEL —
`RememberedHostsModel` (AppKit-free; the store + a `SignalingClient?`
are injected): remember-on-pair (invoked from the paired-state
callback with the client's derived session key), read-on-launch
(corrupt items skipped), forget (deletes the Keychain item),
`connectToRemembered` — the HONEST reconnect flow: pre-fills the
stored identity into Preferences + opens the TCP connection, but the
Host still challenges and the pairing-code field STILL PROMPTS FOR THE
FRESH 6-DIGIT CODE (no long-lived credential exists in the v0.1.0
protocol — passwordless reconnect would require a NEW host-issued
credential, i.e. a protocol change → out of scope, reported, NOT done;
the L10n hint text says exactly that). (5) APPKIT LAYER — a
"Remembered Hosts" section (L10n `hosts.*` keys; one row per host with
Connect + Forget; hidden when there are no hosts; every control
performs a real action — rule 6) — CODE-REVIEWED HEADLESS (CLT, no
display; the GUI app was NOT launched). 83 new checks
(`KeychainPersistenceSuite`, 11 cases) run against the FAKE store.
MERGED to main @ `ecbee13` (fast-forward; base main @ `4e7f888`) by a
separate INTEGRATION child — independent re-verify on the MERGED
revision: `RememberedHostsModel.swift` confirmed COMPLETE + valid
(269 lines, every member present — the implementer's failed
doubled-path patch left no trace, the file compiles clean);
`swift build` exit 0 + 2274/2274 Swift checks (24 suites; +83 across
11 cases) + probe loopback 60 decoded / 0 errors (deterministic). The
host side is UNCHANGED (client-only — the host suite was not re-run);
protocol sha256 e1875235… unchanged. Integration review: CLIENT-TREE
ONLY (7 files, all under `remote-windows-client/`; 0 under
`remote-windows-host/` or `protocol/`); HONEST NO-PASSWORDLESS
reconnect (the fresh 6-digit code is STILL required on every new TCP
connection — the v0.1.0 protocol has no host-issued long-lived
credential; the L10n `hosts.hint` says so; a passwordless flow would
need a protocol change → CONTRACT task, out of scope, NOT done); the
Keychain seam is correct (KeychainStore protocol + real
MacOSKeychainStore [kSecClassGenericPassword, per-host kSecAttrAccount,
SecItemAdd/Update/CopyMatching/Delete, idempotent delete, corrupt-item
treated as absent] + FakeKeychainStore for tests); the real item is
`.whenUnlockedThisDeviceOnly` (never synced / never on another device
/ never readable while locked — pinned via CFEqual + asserted DISTINCT
from `.afterFirstUnlock`, `.afterFirstUnlockThisDeviceOnly` and the
roaming `.whenUnlocked`); the secret is ONLY in the Keychain (no
plaintext file, no UserDefaults, never logged); forget(account:)
deletes the item (idempotent); the REAL Keychain is NOT executed in the
unit tests (the fake is used; the real impl is code-reviewed, not
test-executed); all 5 L10n `hosts.*` keys resolve; no real key
material committed (only the JSON v1 schema + the fake's synthetic
derived values). Previous: 2026-12-02 (RW-C-013 C-APPS named-app launch, FR-09
CLIENT — the client half; the host half is RW-H-019, already on
main): (1) HOST CONTRACT (assessed read-only; NO protocol change —
the canonical `remote_windows.proto` is byte-identical and the
client's pinned snapshot matches it) — CATALOG DELIVERY is
REQUEST-DRIVEN: the client sends `app_catalog_request` (request_id;
force_rescan) exactly once per pairing (RW-C-001) and again on the
host's `app_catalog_changed` notice (the host piggybacks it on its
heartbeat reply when the revision changed); the host answers PAIRED
sessions with `app_catalog` (catalog_revision +
entries[app_id, display_name, type, icon_ref, available]) — unpaired
requests are dropped (the kind carries no error field). LAUNCH is
REQUEST/RESPONSE: `launch_app` (request_id; app_id ONLY — never paths
or commands) → ONE typed `launch_result` (request_id echoed; app_id +
state + error_code + safe_message + application_session_id) — host
dispatch: paired + known allow-listed app_id → the app is launched,
`started` + a fresh `application_session_id`; unknown app_id →
`failed`/`unknown_app_id`; unpaired → `failed`/`not_paired`. (2)
CATALOG DISPLAY — the `CatalogLaunchModel` (moved into
RemoteWindowsCore so the model is unit-testable; the AppKit catalog
section is the thin layer over it) stores the host's snapshot
wholesale (paired-only: applied to a paired session's catalog and
CLEARED on teardown — `reset()` on every exit from paired; no stale
apps survive a re-pairing) and shows the host's app names (host data
— never L10n keys; the section LABELS are L10n) in the AppKit catalog
section (search + sorted table + Launch button — code-reviewed
headless, CLT, no display). (3) LAUNCH-BY-APP_ID — the model's new
`launch(appID:)` sends EXACTLY ONE `launch_app` (a fresh request_id;
the paired-only `SignalingClient.launchApp` is the transport
backstop) — GATED per the RW-C-011 RESIZE pattern:
`launchControlsEnabled` = PAIRED + the Host's HELLO advertises the
`launch` capability (RW-H-019): unpaired, or a HELLO without
`launch`, the control is disabled and NO packet is ever sent (the
AppKit Launch button mirrors the gate; a gated/unavailable click is
surfaced with the new `catalog.launchUnsupported` / the existing
`catalog.launchBlocked` L10n strings + a beep — never a silent
no-op, rule 6); an app unknown to the catalog or marked unavailable
by the host sends nothing (the `.unavailable` backstop — the client
never sends for an id it does not show). (4) RESULT HANDLING — the
host's ONE typed `launch_result` is routed PAIRED-ONLY
(`onLaunchResult`) into the model: `accepted`/`starting` keep the
phase `launching`; `started` records the host's
`application_session_id` — and the launched app's WINDOWS arrive via
the Host's EXISTING window-lifecycle emission (`window_announce` /
`window_update` → the existing presentation path; ONE WRITER: the
launch path creates, tracks, and touches NO window — the same
discipline as resize/full-screen, RW-C-011); a `failed` result keeps
the host's safe message VERBATIM (the machine error code is the safe
fallback when the host sent none), shown in the row status — NO
auto-retry (one request → one result; the model never resends — a
retry is one explicit user re-launch). The named-app acceptance
(File Explorer by app_id; Microsoft Access + SEE Electrical presence
+ launch on the target machine) is USER-GATED (HUMAN:APPS) and was
NOT run here. NO protocol change (the existing `AppCatalog` /
`AppEntry` / `LaunchApp` / `LaunchResult` types are consumed as-is).
Merged to main @ `434fc9d` (fast-forward; branch
`agent/C-APPS/RW-C-013`, base main @ `ee234b8`) — independent
integration re-verify on the merged revision: `swift build` exit 0 +
2191/2191 Swift checks (23 suites; +63 FR-09 model checks in
CatalogLaunchSuite + L10nSuite) + probe loopback 60/60 decoded / 0
errors. The FR-09 "named-app launch" story is now COMPLETE at the code
level (host RW-H-019 + client RW-C-013); the named-app ACCEPTANCE
stays USER-GATED (HUMAN:APPS). The host side is UNCHANGED (client-only
— the host suite was not re-run). Previous: 2026-12-02 (RW-C-012 C-MEDIA dynamic frame
rate, FR-06 CLIENT — the client half; the host half is RW-H-021,
already on main; merged to main @ `8d7c1a3` — the FR-06 "Dynamic
Frame Rate" story is now COMPLETE end-to-end): (1) FPS CONTROLS — a
per-window AND a global-default TARGET
FPS (0 = paused .. 240 — the host's bounds, enforced CLIENT-SIDE:
out-of-range input is clamped, never put on the wire) sent as the
FIRE-AND-FORGET `frame_rate_request` (window_id + target_fps + reason
`user_cap` — NO request_id, the host's kind table carries no flag for
this kind; the per-connection `sequence` IS carried; the result kind
is `stream_status`); PAIRED-ONLY (unpaired → controls disabled + no
packet, the RW-C-008 gate, enforced in the model AND in the new
paired-only transport send `sendFrameRateRequest` — which
additionally refuses > 240 and an unspecified reason); the global
default fans out one request per presented window (a NON-user set —
the auto policy is NOT paused) and applies to windows presented
afterwards at registration; (2) AUTOMATIC POLICY — SIMPLE + BOUNDED,
per-window INDEPENDENT, user-overridable/disablable (the documented
heuristic in `FrameRateConstants`): a SUSTAINED degrade (queue depth
≥ 8 buffered frames OR latency ≥ 250 ms for 5 consecutive 1 Hz
samples) lowers the target by the bounded step `max(1, target/4)`;
a SUSTAINED — longer, 15 samples, 3× — recover (queue ≤ 2 AND
latency ≤ 120 ms, strictly inside the degrade band: hysteresis)
raises by the fixed 5 fps; the asymmetric steps + streak cooldown
mean NO oscillation (a single-frame blip NEVER moves the target);
the policy is confined to [5, 240] — it never pauses (pause is an
explicit user action), and AT A BOUND it is a no-op (no repeated
sends); a target of 0 is STABLE (the policy never un-pauses); an
EXPLICIT user set pauses the auto-adjust (manual override) until
re-enabled; disabling = manual mode; (3) READOUT — the per-window
stats line shows the TARGET, the host's MEASURED actual rate
(`stream_status.actual_fps` — the ACTUAL emitted AU rate, never the
target), the client's own decode FPS (rolling 2 s window, mirroring
the host's measured window), the QUEUE DEPTH (decoded frames
buffered before display), the ARRIVAL→DISPLAY LATENCY (ms) + the
auto-policy mode; the client-side metrics are measured in the decode
pipeline (`VideoPipeline.FrameMetricsTracker`: arrival → decode-
complete → presented FIFO accounting with a 4096-arrival desync
cap — every fed frame is resolved exactly once, presented/dropped/
failed; FR-13: decode errors never crash); (4) STREAM_STATUS
ROUTING — the previously-dropped `stream_status` is now routed
PAIRED-ONLY via the new `onStreamStatus` callback (regression-
tested) into the readout (state + measured fps + error code; a
typed host error is shown verbatim — machine codes stay out of
resources). The AppKit "Frame Rate" section (global-default +
per-window steppers 0...240, the window picker, the auto-adjust
toggle, and the 1 Hz stats line fed from `pipeline.frameMetrics()` —
one sample per window per tick = the policy's hysteresis unit) is
code-reviewed headless (CLT, no display). NO protocol change (the
canonical `remote_windows.proto` is byte-identical; the existing
`FrameRateRequest` / `StreamStatus` types are consumed as-is).
Merged to main @ `8d7c1a3` (fast-forward from base `c0b9e17`;
independently re-verified on the merged revision: `swift build` exit
0 + 2128/2128 Swift checks (23 suites) + probe loopback 60 decoded /
0 errors — the probe exercises the new metrics hooks end-to-end).
Previous: 2026-12-02 (RW-C-011 C-WINDOWS/C-MEDIA window
resize + full-screen + local scale, FR-04 CLIENT — the client half
of the synchronized-resize story; the host half is RW-H-020, already
on main @ `fb7df41`): (1) LOCAL SCALE — the video window is user-resizable; a
user resize only changes the CLIENT presentation: the decoded frame
scales to the new content size ASPECT-FIT LETTERBOX (the documented
fit mode — no distortion, no cropping) via the pure, unit-tested
`VideoContentScale.aspectFit` transform (frame size + content size →
fit rect + uniform scale factor), re-run on EVERY resize so the
transition never shows a black flash or a stretched old-size frame
(STALE-FRAME SCALING: `VideoSurfaceView` keeps the last decoded
frame + its size and redraws it fit at the new content size on
`windowDidResize`); the Host's announced geometry remains the
window's RESTING size — on `window_update` the existing RW-C-007 path
re-tracks the NSWindow to the host (DPI-aware) geometry; (2)
SYNCHRONIZED RESIZE — an explicit "Resize Remote Window" affordance
sends EXACTLY ONE `resize_request` (window_id + the window's current
local content size converted to REMOTE physical pixels at the window's
own DPI scale via `RemoteWindowGeometry.remotePixelSize`, the inverse
of the RW-C-007 host→client mapping); DEBOUNCED — a continuous resize
gesture calls `noteLocalResize` per step (records only, SENDS
NOTHING), the single packet goes out on the commit; one request in
flight at a time; a same-size re-commit is an honest no-op; the typed
`resize_ack` (previously dropped by the `SignalingClient` `default:`
branch — now routed paired-only) carries the APPLIED post-clamp size,
updated in the local model + surfaced via L10n (the host's clamp-down
is the honest result; a failed ack reports the host's error code
verbatim — the v0.1.0 ack has no safe message) with NO auto-retry;
PAIRED-ONLY (unpaired → disabled + no packet, the RW-C-008 gate) and
CAPABILITY-GATED (the host must advertise `resize` in its HELLO —
otherwise the affordance is hidden/disabled and no packet is ever
sent); the host's subsequent `window_update` re-tracks the window to
the applied size (existing RW-C-007 path); (3) FULL-SCREEN — per VIDEO
WINDOW toggle via `WindowFullScreenState` (windowed/entering/fullScreen/
exiting; a mid-transition toggle is refused; delegate notifications
are the truth — out-of-band transitions converge the state machine)
driving AppKit's `toggleFullScreen` — the main control-panel window is
NEVER full-screened; (4) DPI-aware throughout. The AppKit layer
(affordances, the NSWindow resize, the CAMetalLayer fit, full-screen)
is code-reviewed headless (CLT, no display — NOT RUN for pixels);
model + wire level unit-tested. NO protocol change (the canonical
`remote_windows.proto` is byte-identical, sha256 `e1875235…` in both
trees; consumes the existing `resize_request` / `resize_ack` types).
Fast-forward-merged to main @ `aaafaef` (2026-12-02, base `75c6e56`),
re-verified on the merged revision — the FR-04 synchronized-resize
story is now COMPLETE (host RW-H-020 + client RW-C-011):
`swift build` exit 0 + 1909/1909 Swift checks (22 suites) + probe
loopback 60/60 decoded / 0 errors. Previous: RW-C-010 C-POWER power
controls UI, FR-08 client — completes the power story with the host
power adapter RW-H-015: Sleep + Shut Down controls, each with a
CONFIRMATION dialog that NAMES the PC (the paired host name,
substituted — never hardcoded) + warns about the effect (Shut Down:
"This will shut down the Windows computer. Any unsaved data will be
lost." — the honest generic warning, since the v0.1.0 host power
result carries no unsaved-data/warning field; Sleep: "The Windows
computer will go to sleep."); CANCEL sends NO packet, CONFIRM sends
exactly one `system_power_request` (the right action SLEEP/SHUTDOWN,
fresh `request_id` + shared `sequence`); the typed
`system_power_result` (previously dropped by the `SignalingClient`
`default:` branch) is now routed paired-only and REPORTED (the host's
safe message verbatim) with NO auto-retry (one request → one result
end to end; the user retries explicitly by re-invoking — fresh
confirmation + fresh request); PAIRED-ONLY (unpaired → controls
disabled + no packet, the same gate as input/window_action, RW-C-008);
merged to main @ `d0f70e8` (2026-12-02, fast-forward from base
`56dc67d`), re-verified on the merged revision):
`swift build` exit 0 + 1707/1707 Swift checks (21 suites) + probe
loopback 60/60 decoded. Previous: RW-C-009 C-INPUT input-pipeline
shortcut adaptation, FR-08 8.1 — the input story is complete: while a
remote window is the ACTIVE input target (plan `inputDecision(for:) ==
.route`), Mac keyboard shortcuts are translated to their Windows
equivalents (⌘C → Ctrl+C, ...) at the `InputEvent`-assembly point and
emitted as `input_event` key frames via the EXISTING
`SignalingClient.sendInput` path; plain keys + untranslatable combos
pass through unchanged (no dropped input); no remote window active →
no translation, local Mac shortcuts behave normally; fast-forward-merged
to main @ `32dd3dd` from `agent/C-INPUT/RW-C-009` (base `286f3b2`)):
`swift build` exit 0 + 1609/1609 Swift checks (20 suites) + probe
loopback 60/60 decoded on merged main. Previous merged-main verifications: RW-C-008
@ `f0ce37b` (1260/1260, 19 suites), RW-C-007 @ `4276cfd`
(1019/1019, 17 suites), RW-C-006 @ `67cdfbe` (915/915, 15 suites),
RW-C-005 @ `70b28656`, 905/905, RW-C-004 @ `8e812ae9`, 887/887,
2026-11-27.

## Implemented and verified

| Item | Evidence |
|---|---|
| SwiftPM package `RemoteWindows`: library `RemoteWindowsCore` + executable `RemoteWindowsApp` + test runner executable, macOS 13+ target | `swift build` exit 0 (commands below) |
| App bootstrap: `main.swift`, `AppDelegate`, `AppController` main status window (title, version, host address, connection state — all via L10n keys) | `swift build`; launch smoke test `tools/launch_smoke_test.sh`: "APP RUNNING after 4s" (killed cleanly) |
| **Signaling client + pairing flow (C-CONNECTION, task RW-C-001)**: `SignalingClient` state machine (disconnected/connecting/pairing/paired/rejected/locked) in `RemoteWindowsCore/Network/` with injectable transport/clock/timer; real TCP transport `NWSignalingTransport` (Network.framework); HELLO → challenge → 6-digit code (client-side format validation) → pairing_result (host safe_message surfaced, retry on rejection, no auto-retry when locked); auto `app_catalog_request` once after pairing (empty entries displayed honestly); 5 s heartbeat while connected (cancellable, last-activity exposed); any socket error resets to `.disconnected` — no stale connection | `SignalingClientSuite` 14 cases: 12 fake-transport cases + 2 loopback cases (real 127.0.0.1 socket, in-test POSIX host replying the canonical shapes; no LAN/external network) |
| **Connection/pairing UI in the AppKit status window**: editable host address field (prefilled from Preferences `host:port`, saved on connect), Connect/Disconnect buttons, pairing code field + Enter code button, status label with the real state (Disconnected / Connecting / Pairing / Paired / Rejected: \<safe_message\> / Locked), host-name label, catalog label ("No applications available yet" while the host catalog is empty). Every control performs a real action (plan rule 6); controls enable/disable per state | `swift build` exit 0; launch smoke test `tools/launch_smoke_test.sh`: "APP RUNNING after 4s" (killed cleanly) |
| **Catalog list UI with launch lifecycle (C-CATALOG, task RW-C-002)**: `SignalingClient.launchApp(appID:)` (paired-only, fresh `request_id`, one click = one `launch_app`, no retry/auto-resend, app_id only — never paths), `onLaunchResult`/`onAppStatus` callbacks (same delivery contract as `onCatalog`), `app_catalog_changed` now re-requests the catalog non-forced while paired; `CatalogLaunchModel` (Foundation-only, `RemoteWindowsApp/App/`) tracks the per-app phase idle→launching→started/failed with host `app_status` running/closed refinements (failed keeps its safe message; nothing invented client-side); AppKit catalog section replaces the count-only label: live `NSSearchField` filtering (case-insensitive substring), sorted view-based `NSTableView` (Name + Status, unavailable rows dimmed), Launch button enabled iff paired + selected entry available (blocked attempts surface `catalog.launchBlocked` + beep — no silent no-op), honest `catalog.empty` when empty, selection re-validated on wholesale catalog refresh, model + search reset on disconnect, all callbacks hop to main | `CatalogLaunchSuite` 8 fake-transport cases (launch_app shape/paired-only/fresh-ids, launch_result decode + unpaired-suppression, app_status running/closed, catalog_changed re-request non-forced + unpaired-no-op); GUI rendering NOT RUN (CLT, no display) — smoke-tested + code-review-verified |
| **Media channel + H.264 decode pipeline (C-MEDIA, task RW-C-003)**: `RemoteWindowsCore/Media/` — §9.4 binary framing (13-byte LE header, incremental `[UInt8]` reassembly; a terminal malformed header is recorded, not thrown, and the channel closes with the typed reason *after* delivering every packet reassembled before it, §9.6), AES-256-GCM via CryptoKit (16-byte tag at end of payload; `MediaStreamCipher` nonce = nonce_prefix ‖ packet_counter (u32 LE) — the counter is never on the wire; the receive path tracks a per-connection, per-stream counter that starts at 0, increments once per packet in order, and resets on (re)connect, mirroring the host's `packet_counter`; the header `frame_seq` is used for gap/resync detection only — it restarts at 0 every 8-frame encoder batch, §9.3/§9.4, corrected by RW-C-005), §9.3 key derivation (`MediaKeys`), per-window stream state with gap counting (gaps counted, stream continues; unknown stream id = typed close, §9.4/§9.6), §9.2 handshake over TCP 47988 (32-byte session-key MAC over the 16-byte host nonce, typed `ClosedReason`s); `RemoteWindowsApp/Video/` — one `VTDecompressionSession` per `window_id` (Annex-B → AVCC, in-band SPS/PPS from the first keyframe per §9.5, `resetDecoderBeforeDecoding` on a keyframe after a gap) rendered into a real `CAMetalLayer` NSWindow per window; `window_announce`/`window_remove` drive stream + window lifecycle (paired-only), the media channel starts on pairing and tears down on unpairing or §9.6 failure (signaling session unaffected); session key derived on pairing acceptance, retained under the lock, never logged | 119 new checks, 6 new suites: MediaFraming 12 (split-packet reassembly, malformed-header deliver-then-close), MediaKeys 4 (golden `key-derivation.json` reproduced byte-exact), MediaAead 6 (golden `aes-256-gcm.json` reproduced byte-exact + tamper/short-input rejection), MediaHandshake 3 + MediaStream 2 (real 127.0.0.1 TCP loopback: accept/reject/truncated-nonce; decrypt/route/gap across... [truncated]
| **§9.4 GCM nonce-counter fix (C-CONNECTION, task RW-C-005 / T3a)**: the media receive path (`MediaStreamState.processFrame`) now drives the AES-256-GCM nonce from a per-window `packetCounter` (starts 0 at registration — a (re)connect re-registers, so it resets there — and increments once per received packet in order), NOT from the header `frame_seq`. The host seals with its own per-connection, per-stream `packet_counter` (`media_server.cpp` `st.packet_counter++`), which the header `frame_seq` does not track: the encoder restarts `frame_seq` at 0 every 8-frame MFT batch, so the old frame_seq-as-counter path failed GCM auth at the first batch boundary (`ClosedReason.authenticationFailed`, §9.6 — only the first keyframe ever decoded). `frame_seq` is retained for gap/resync detection only (FR-06; a batch restart counts as one counted discontinuity and the stream continues to the new-batch keyframe, §9.5); `MediaStreamCipher.open(_:counter:)`/`seal(_:counter:)` explicit-counter parameters renamed from `frameSeq` to `counter` (the old names were the trap); the loopback fake host now seals with per-connection counters like the real host. No wire-format change (receiver-side counter only) | `MediaStreamSuite.frameSeqRestartAtBatchBoundary` (new, real 127.0.0.1 TCP loopback): 9 packets, header seqs 0..7 then 0 (batch restart), sealed with per-connection counters 0..8 — 9/9 decrypt byte-exact, channel stays `.open`, restart counted as exactly one `frame_seq` discontinuity, `frameCount` 9. **Probe-verified regression proof**: with the decryption line temporarily reverted to the old counter=header-frame_seq behavior, the case fails exactly as the bug reports (8 delivered + `authenticationFailed(streamId:)` close); restored fix passes. Full suite 905/905 (887 baseline + 18 new checks, all in the new case) |
| **Headless §9 media decode probe + Annex-B 4-byte start-code NAL parse fix (C-CONNECTION, task RW-C-006 / T3c-harness; merged to main @ `67cdfbe`)**: new executable target `RemoteWindowsMediaProbe` (`Sources/RemoteWindowsMediaProbe/`) — a headless CLI (no GUI/NSWindow; the VT decode path is display-independent) that (a) real mode: `--host` (+ `--pairing-code` + `--host-name`, or `--session-key-hex` — always arguments, never hardcoded; mutually exclusive with loopback), pairs over signaling 47987, opens the §9.2 media handshake on 47988, receives the §9 media channel and decodes per window; (b) `--loopback`: the SAME `MediaChannel` + `MediaStreamState` + `VideoPipeline` path against an in-process §9.2 fake media server (NWListener, 127.0.0.1) + an embedded 60-frame H.264 fixture (x264 Constrained Baseline 160×120 30 fps, Annex-B 4-byte start codes, keyframes 0/30, SPS/PPS in-band per §9.5). Emits ONE machine-parseable JSON report on stdout: decodedFrameCount, droppedFrameCount, decodeErrorCount, receivedFrameCount, receivedKeyframeCount, firstFrameElapsedMs, lastFrameElapsedMs, frameIntervalJitterMs, observedFps, durationRequested/ObservedSeconds, handshakeOpened, signalingState, channelClosedReason, windows, host/ports/mode/tool/version — §9.2 content policy honored (session key, pairing code, nonces and frame payloads never logged or reported; only stream ids, durations, counts) | Probe loopback run (`swift run RemoteWindowsMediaProbe --loopback --duration 4`) → exit 0, report `decodedFrameCount: 60, decodeErrorCount: 0, droppedFrameCount: 0, receivedFrameCount: 60, receivedKeyframeCount: 2, firstFrameElapsedMs: ≈22, handshakeOpened: true` — the full chain (key derivation → §9.2 handshake MAC → framing → per-packet GCM with the RW-C-005 per-connection counter → SPS/PPS extraction → `VTDecompressionSession` decode) proven headless; real LAN host→client E2E remains HUMAN-gated (WGC consent, T3c-e2e). **Bug fix (regression-proven)**: `VideoPipeline.parseNalUnits` no... [truncated]
| **Keyboard shortcut adaptation (C-INPUT, task RW-C-004, FR-08)**: `RemoteWindowsCore/Keyboard/` — `KeyCodeTable` (kVK_* physical key codes verified against the CLT SDK `Carbon HIToolbox Events.h`; Windows VK + WIN_MOD constants inside the pinned contract domain `windows_vk` 1...0xFF / `modifier_bits` 0...0xF), `BuiltInShortcutCatalog` (the plan's exact 16-rule table: 12 on by default — copy/cut/paste/selectAll/undo/redo/find/save/open/newDoc/print/closeDoc; 4 off — quitApp/refresh/newTab/saveAs), `CustomShortcutStore` (versioned `keyboard.customRules` blob + separately persisted `keyboard.builtInOverrides`; future version / corrupt data → stored bytes left untouched + honest report), `ShortcutRuleValidator` (typed errors: empty trigger, modifier-only trigger, empty target, unsupported target/source VK, duplicate source naming the conflicting rule — never silent), `KeyboardEventTranslator` (ordered emission: modifier-downs Shift/Ctrl/Alt/Win before the key, key-up, modifier-ups in reverse, with at-event-time modifier bits; baseline mac→VK translation for unmatched typing), `ShortcutAdaptationService` (the pure seam: `translate(keyCode:modifierFlags:) -> .adapted([KeyInput]) / .passthrough / .consumed`; physical-code + exact-modifier matching, custom-over-built-in priority, in-flight chord tracking so source key-ups are consumed, auto-repeat re-fires the matched target, `reset()` clears tracked key state); `KeyboardShortcutsSettingsModel` (Foundation-only, unit-testable UI logic: master/built-in/custom toggles, custom CRUD + reorder, validation surfaced) | 31 new cases / 518 checks in `ShortcutAdaptationSuite`: exact 16-rule table (IDs, triggers, targets, defaults), per-enabled-rule matching, default-off rules, custom-over-built-in + disabled-custom precedence, master-off passthrough without deleting rules, pinned literal emission sequences (Ctrl+Shift+S 6-event, Alt+F4 4-event, Ctrl+C 4-event) + pairing/domain invariants, chord-key consumption, reset() on focus los... [truncated]
| Localization: `L10n` helper + `Resources/Localizable.en.json` (English-only MVP, FR-14); all C-CONNECTION and C-CATALOG strings as L10n keys (`status.pairing/paired/rejected/locked`, `connect.button`, `pairingCode.*`, `catalog.*` incl. 12 C-CATALOG keys, ...) | `L10nSuite` 5 cases pass (incl. `connectionStringsResolve`, `catalogStringsResolve` — 12 new key checks) |
| Localization (continued, RW-C-004): all new `shortcuts.*` L10n keys in `RemoteWindowsCore/Resources/Localizable.en.json` (section title, master toggle, interception note, per-built-in names, custom CRUD labels, 6 validation messages, 2 store-warning messages — additions only, no existing key touched) | covered by `ShortcutAdaptationSuite.l10nShortcutKeysResolve` (50 keys checked) |
| **Keyboard Shortcuts settings UI (C-INPUT, task RW-C-004)**: `RemoteWindowsApp/Settings/KeyboardShortcutsSettingsView.swift` (AppKit renderer of the settings model: master checkbox, plan-mandated interception-limit disclosure, built-in table with per-rule toggles + `⌘X`/`Ctrl+X` columns, custom table with Add/Edit/Delete/Move-up/Move-down + enable toggles, capture-field source editor + target picker with live source→target preview; validation messages shown, never swallowed) + minimal `AppController` wiring (section mount via a toggle button; `service.reset()` on disconnect and on window focus loss — FR-07/8.1 input-state hygiene) | `swift build` exit 0; UI rendering NOT RUN (headless CLT, no display) — model logic unit-tested, rendering code-review-verified |
| **Multi-window PRESENTATION + relationship graph + window_update handling (C-WINDOWS, task RW-C-007 — Stage 3A client half; merged to main @ `4276cfd`)**: the plan's two C-WINDOWS coordinators, in `RemoteWindowsCore/Windows/` (headless, pure, unit-tested): (a) `RemoteWindowRelationshipCoordinator` — per-window record {parent/owner REMOTE window_ids, role, modal, z-order, state, title, DPI geometry} + `active`; `window_announce` → idempotent UPSERT by `window_id` (create-if-new / replace-in-place — the Host sends updates as re-sent announces, the documented workaround), `window_update` → partial apply (unknown windows are an honest no-op), `window_remove` → erase; (b) `ModalWindowCoordinator` → `RemoteWindowPresentationPlan` per window: z-order (host rank 0 = frontmost → client index 0 = top), visibility (hidden/minimized/visible=false → NSWindow hidden), modality blocking (a modal window blocks its window group — the parent/owner connected component — except itself and its own descendants, so nested confirmations stay interactive; an unattached modal blocks every other window), and the single key window (frontmost modal → frontmost host-active → frontmost visible). `RemoteWindowGeometry`: host physical-px client-area geometry (top-left origin) → client screen points (DPI-scaled; anchored to the same distance from the top-left of the client's primary screen, AppKit y-flip — no cross-display mapping: the v0.1.0 wire carries no host display enumeration). `SignalingClient`: new `onWindowUpdate` callback — `.windowUpdate` was silently dropped by the `default:` branch before; now routed paired-only like the other window kinds. `AppController`: `handleWindowAnnounce` is the idempotent upsert (new window → register cipher + ONE `VideoSurfaceView` at the Host's geometry + register decode sink; known window → update the existing NSWindow in place — title + frame, NEVER a duplicate; the stream cipher is re-registered ONLY when the Host's capture surface changed — width/heigh... [truncated]
| **Input routing + source-side dismissal on video windows (C-WINDOWS, task RW-C-008 — the Stage 3A interactivity client half, merged to main @ `f0ce37b`; host counterparts RW-H-018 input routing + RW-H-019 safe close)**: `RemoteWindowsCore/Windows/RemoteInputMapper` (pure, AppKit-free): physical kVK_* code → Windows VK (modifier keys → their own side-specific VK down/up events — host `input_router.hpp` builds the Windows virtual-key state from them; Fn has no Windows counterpart → no wire event), `NSEvent.ModifierFlags` → the 0...0xF WIN_MOD bits at event time, and AppKit bottom-left client points → top-left wire coordinates (y-flip only, NOT clamped — the host `input_router.cpp` maps them to a screen point and only the SendInput absolute space is clamped), assembling the `InputEvent` that carries the SOURCE window_id. `RemoteWindowPresentationPlan.inputDecision(for:)` (RW-C-007 plan extended): `.route` (visible + unblocked — the key window AND a visible non-key window: the Host brings the target to the foreground on every routed event and re-announces the result, the client re-plans) / `.blockedByModal` (a blocked window NEVER emits — the hit-swallowing overlay stays the first line, this is the model-level backstop) / `.notVisible` (hidden/minimized/unknown — honest drop). `RemoteWindowsCore/Windows/RemoteWindowDismissalCoordinator`: the per-window close state machine — main window → `stop_streaming` (UNSHARE ONLY — the app keeps running, the client never silently terminates it; a main window is NEVER request_close'd), auxiliary → `request_close` (the Host posts WM_CLOSE, the app decides — no force-kill, RW-H-019), a duplicate close while pending is blocked (no duplicate remote request), `ok` keeps the pending marker (KEEP VISIBLE UNTIL CONFIRMED — the authoritative teardown is the Host's `window_remove`, RW-H-017; the presentation is never hidden on `ok` alone), `denied`/`failed` (e.g. `close_refused`/`close_failed`) clear the pending request (the affordance works again) and return the host error code + safe message for reporting — the presentation STAYS visible (the remote window is still there), `resolve` on `window_remove` (idempotent), `reset` on disconnect. `SignalingClient`: new public PAIRED-ONLY send API `sendInput(_:)` (`input_event`: per-connection `sequence` starting at 0, reset on `connect`; no `request_id` — input_event has no typed result in schema v0.1.0) and `sendWindowAction(_:)` (`window_action`: fresh `request_id` + the shared per-connection sequence — both required per PROTOCOL §3; unpaired = nothing sent, returns false); new `onWindowActionResult` callback — `.windowActionResult` was silently dropped by the `default:break` before — now routed paired-only like the other window kinds. `RemoteWindowsApp/Video/RemoteInputCaptureView`: a thin NSView content-view forwarder installed on each video window (mouseDown/Up, mouseDragged/moved, rightMouseDown/Up, scrollWheel, keyDown/keyUp, flagsChanged → `RemoteInputMapper` → `onInput` callback carrying the event's window_id; `acceptsFirstMouse` = true) — the bounded AppKit approach (no NSEvent monitors, no global hooks). `AppController`: `routeInput(from:input:)` gates every captured event on paired state + the plan's `inputDecision` (a blocked window's events never reach the wire); the native close button is INTERCEPTED (`windowShouldClose` sends the remote action and keeps the local NSWindow — no silent local-only close; the button is disabled while a close is pending, re-enabled on failure, refreshed on every plan); a failed close shows the host's safe message in the window status label + beep (the presentation stays visible and retryable); `window_remove` is the only teardown (dismissal `resolve` + surface removal); the MAIN window's close button sends `stop_streaming` and the client app keeps running | 23 new cases / 241 new checks in `InputRoutingSuite` (11: mapper VK translation incl. side-specific modifier VKs + 1...0xFF domain check, modifier bits + noise normalization, y-flip incl. out-of-bounds preserved, window-targeted InputEvent assembly, plan inputDecision modality (blocked parent emits nothing, key window routes), sendInput paired-only + strictly-increasing shared sequence + per-connection reset, sendWindowAction request_id + sequence) and `WindowDismissalSuite` (12: auxiliary request_close + duplicate prevention, main stop_streaming never terminate, failed/denied close keeps visible + reported + retryable, ok keeps pending until the authoritative window_remove, wrong-kind/unpending results are no-ops, reset, window_action_result routed paired-only (regression for the old drop), and the full lifecycle over the real SignalingClient callback path: auxiliary close → request_close → ok → window_remove → teardown; failed close → stays visible → retry → teardown; main close → stop_streaming → window_remove). GUI rendering + live NSWindow event capture NOT RUN (headless CLT, no display — project convention: AppKit behavior code-reviewed; the mapper/plan/coordinator model is fully unit-tested) |
| **Input-pipeline shortcut adaptation (C-INPUT, task RW-C-009, FR-08 8.1 — completes the input story; merged to main @ `32dd3dd`, 2026-12-02, fast-forward from base `286f3b2`)**: `RemoteWindowsCore/Keyboard/ShortcutAdaptationPipeline` (pure, AppKit-free, unit-tested) — the RW-C-004 `ShortcutAdaptationService` applied at the `InputEvent`-assembly point of the RW-C-008 pipeline: WHILE a remote window is the ACTIVE input target (the plan's `inputDecision(for:) == .route` — the same gate the routing applies; the AppController supplies the decision only while paired, so the service sees exactly the events that reach the remote app), a matched Mac shortcut (the plan's normative 16-rule table, FR-08 8.2 — e.g. ⌘C → Ctrl+C) is translated to its Windows chord and the chord's ordered key frames (modifier-downs, key-down, key-up, modifier-ups in reverse, at-event-time bits) are returned IN ORDER; `.consumed` (in-flight chord keys) emits NOTHING (no stray Windows key-ups, FR-07); `.passthrough` (plain keys / Shift-only / every unmatched or untranslatable combo, master off) falls through to the UNCHANGED RW-C-008 baseline kVK→WinVK mapping — nothing is ever dropped; NO remote window active (decision ≠ `.route` / nil — the user is in a local macOS app) → NO translation (local Mac shortcuts behave normally); mouse events unaffected. `RemoteInputCaptureView` now emits keys through this seam (the view stays a thin NSEvent forwarder; `shortcutService` + `shortcutInputDecision` wired per surface by the AppController, forwarded through `VideoSurfaceView` like `onInput`); the `.adapted` frames go out as `input_event` key frames via the EXISTING `SignalingClient.sendInput` path (no duplicate send path). Mapping note: ⌘⇧Z (redo) follows the plan's normative catalog to the Windows convention **Ctrl+Y** (not the generic Ctrl+Shift+Z) — the reused service implements the FR-08 8.2 table | 9 new cases / 349 new checks in `ShortcutAdaptationPipelineSuite` (suite count 19 → 20): pinned literal chords (Cmd+C/V/X/A/Z/N/W/F → Ctrl+*, each the 4-frame Ctrl-down/key-down/key-up/Ctrl-up sequence with at-event-time bits; Cmd+Shift+Z → Ctrl+Y catalog redo target), plain/Shift-only pass-through (plain 'a' → vk A bits 0; Shift+A → vk A bits 0x1; Shift-up → VK_LSHIFT), unmatched combos pass through (Cmd+B → vk B bits 0x8; Ctrl+Cmd+D → bits 0xA; Fn → no wire event — baseline unchanged, nothing dropped), master-off → baseline, active-target gating (.route → translated; .blockedByModal/.notVisible/nil/no-service → baseline Win+C; service untouched by gated-out events → next .route still translates), chord lifecycle (Cmd-down baseline Win-down, adapted chord, source C-up + Cmd-up CONSUMED on the seam, then fresh baseline), reset clears in-flight state (FR-07), and FAKE-TRANSPORT emission (FakeSession paired → window_announce → graph → ModalWindowCoordinator plan → key window = active target → 5 `input_event` key frames on the wire in translated order [Win↓, Ctrl↓(0x2), C↓(0x2), C↑(0x2), Ctrl↑(0x0)], no request_id, every frame targets the source window_id; unknown window → gate drops + baseline, not translated). NSWindow key-event capture + the AppController wiring NOT RUN headless (CLT, no display) — model + wire level unit-tested, AppKit mapping code-reviewed (project convention). No protocol change (the client `Protocol/Contract/` snapshot is untouched); host tree untouched |
| **Power controls UI (C-POWER, task RW-C-010, FR-08 client — completes the power story with the host power adapter RW-H-015)**: `RemoteWindowsCore/Power/PowerControlModel` (pure, unit-tested state machine): `begin(action:)` builds and returns the CONFIRMATION (names the PC — the paired host name from the pairing challenge, substituted into the localized string, never hardcoded — + the effect warning) BEFORE any packet; `cancel()` sends NOTHING (no code path sends on cancel); `confirm()` sends exactly ONE `system_power_request` (the right action SLEEP/SHUTDOWN); `applyResult` REPORTS the host's typed `system_power_result` (state accepted/denied/failed + error code + host safe message shown verbatim — machine codes stay out of resources) with NO auto-retry (one request → one result end to end; the user retries explicitly by re-invoking — fresh confirmation + fresh request); no parallel power requests while one is in flight (duplicate power actions are dangerous); `reset()` on session teardown. Unsaved-data honesty: the v0.1.0 host power result carries NO unsaved-data/warning field (action/state/error_code/safe_message only — verified in host `core/power_policy.hpp`/`power_service.hpp` + `remote_windows.proto`), so the client never fabricates a host-side unsaved-data state: the SHUT DOWN confirmation always shows the generic "Any unsaved data will be lost" warning (the shutdown effect), SLEEP only the sleep effect. `SignalingClient`: new public PAIRED-ONLY `sendSystemPowerRequest` (fresh `request_id` + the shared per-connection `sequence`, the same gate as input/window_action, RW-C-008) + `onSystemPowerResult` callback — `.systemPowerResult` was silently dropped by the `default:` branch before; now routed paired-only like the other control-result kinds. AppKit (code-reviewed headless): a Power section in the main window (Sleep + Shut Down buttons, result status line) shown/ enabled only while PAIRED (unpaired → hidden + disabled, the model's gate is the backstop), NSAlert `.warning` confirmation (Confirm = first button, Cancel = second); Cancel → `model.cancel()` (no packet); Confirm → `model.confirm()` + "Sending power request…" until the typed result arrives, which is reported in the status line (beep on non-accepted); all strings via `L10n` (14 new `power.*` keys in `Localizable.en.json`) | `PowerControlSuite` 10 cases / 98 checks (fake transport; NO real power action — only the in-memory `FakeTransport`): confirmation names the PC + warns before any packet (sendCount unchanged, zero `system_power_request` envelopes), CANCEL → zero packets, CONFIRM → exactly one request with the right action (SLEEP/SHUTDOWN) + fresh request_id + strictly-increasing sequence, failure result (privilege_denied) reported with the host safe message + NO second request automatically (exactly 1 on the wire) + explicit retry allowed (2 after re-invocation), accepted/failed results reported honestly (safe message verbatim; error code the fallback when absent), unpaired (disconnected AND pairing) → controls disabled + nothing sent (the paired-only send itself is the authoritative gate), no parallel power request while one is in flight, `system_power_result` routed paired-only (suppressed before pairing — regression for the old `default:` drop) |
| **Dynamic frame rate — FPS controls + automatic policy + measured readout (C-MEDIA, task RW-C-012, FR-06 client — merged to main @ `8d7c1a3`, 2026-12-02, fast-forward from base `c0b9e17`; host half RW-H-021 on main — FR-06 complete)**: `RemoteWindowsCore/FrameRate/FrameRateControl.swift` (pure, AppKit-free, unit-tested): per-window + global-default TARGET FPS with the host bounds [0 paused .. 240] enforced client-side (clamped; the paired-only `SignalingClient.sendFrameRateRequest` is the backstop — refuses unpaired, > 240, and an unspecified reason) sending the FIRE-AND-FORGET `frame_rate_request` (NO request_id — the host kind table carries no flag; sequence carried; the result is `stream_status`); the global default fans out per presented window (non-user → the auto policy is NOT paused) + registers late windows at the current default; the SIMPLE + BOUNDED automatic policy (documented in `FrameRateConstants`: sustained degrade queue ≥ 8 OR latency ≥ 250 ms × 5 samples → lower by `max(1, target/4)`; sustained recover queue ≤ 2 AND latency ≤ 120 ms × 15 samples → raise by 5; [floor 5, cap 240]; at a bound = no-op; pause (0) is stable — never un-paused; user override pauses until re-enabled; manual mode disables) is per-window independent + hysteresis-based (a single-frame blip never moves the target); the readout model shows the MEASURED host rate (`stream_status.actual_fps` — the actual emitted rate, never the target) + state + error code + auto mode; `VideoPipeline.FrameMetricsTracker` measures the client-side decode FPS (rolling 2 s window, mirroring the host), the queue depth (decoded-not-presented), and the arrival→display latency (FIFO — every fed frame resolved exactly once: presented/dropped/failed; 4096-arrival desync cap; FR-13: decode errors never crash); the hooks are wired into the real feed/decode/present path. `SignalingClient`: `onStreamStatus` callback — `stream_status` was silently dropped by the `default:` branch before; now routed paired-only. AppKit (code-reviewed headless, CLT, no display): the "Frame Rate" section (global-default + per-window steppers 0...240, the window picker, the auto-adjust toggle, the 1 Hz stats line fed from `pipeline.frameMetrics()`) + window-announce/remove/session-teardown state hygiene | 17 new cases / 219 new checks in `FrameRateControlSuite` (suite count 22 → 23): fire-and-forget wire shape (no request_id, right window/target/reason, same-value no-op, user re-assert), unpaired disabled + nothing sent (model AND transport gate), bounds clamped client-side (+ transport backstop), global-default fan-out per window, the policy's lower/raise + hysteresis + blip-immunity + floor/cap + pause-stability, user override + manual mode, per-window independence, `stream_status` routing regression + measured-rate readout (never the target; typed error verbatim), the metrics tracker (queue/latency/FIFO/window/desync cap), the pipeline's per-window snapshot surface, the L10n keys — all green: 2128/2128 checks |
| Preferences: versioned UserDefaults model (`inactive_fps` default 10, range 1–60; host address/port 47987; master shortcut toggle; `settingsSchemaVersion = 1`) | `PreferencesSuite` 3 cases pass |
| Pinned protocol contract snapshot v0.1.0 in `Protocol/Contract/` (27 files incl. the RW-H-006 media golden vectors `test-vectors/media/`, SHA256SUMS-verified) via `tools/sync_protocol_from_host.sh`; provenance `single-repo:<commit>` | `shasum -a 256 -c SHA256SUMS` → 27 OK (re-synced 2026-11-24 at host commit `d270d15`; sync tool updated to include `test-vectors/` subdirectories) |
| Protocol adapter (`RemoteWindowsCore/Network/`): envelope JSON codec, semantic validation (1:1 port of Host `core/protocol_validation.cpp`, same error codes/bounds), framing (uint32 BE, 8 MiB cap, incremental `FrameReader`) — reused unchanged by the signaling client | `ProtocolCodecSuite` (20 cases), `ProtocolVectorSuite` (all 22 canonical vectors), `FramingSuite` (6 cases) pass |
| Cross-language golden set | same 22 vectors execute in the Host C++ suite and the Swift suite |
| No pairing secrets persisted (codes/keys are never written to disk or UserDefaults in this task; Keychain storage is a later task) | code review of the diff: no persistence of `one_time_code`/nonces/session material |
| **FR-12 close_app client half (C-APPS — MERGED (FF) @ `413ab9eee26056813a13344682aa603ac69c4f26`, branch `agent/C-APPS/FR-12-CLOSE-APP`, base main @ `e8ffff474504927755d28848478db7cce7188d3a`; full evidence in the top entry)**: `close_app`/`close_app_result` in the Swift codec mirror (presence semantics + validation limits mirroring the host), `SignalingClient.closeApp` (paired-only — no `close` capability in the host HELLO, so paired-only IS the gate; fresh `request_id`, no sequence, no auto-retry), `AppCloseModel` (idle/pendingResult/closing/failed; ok keeps the row until the host's EXISTING `app_status` `closed` sweep — never optimistic; failure ⇒ safe_message surfaced + retryable), the AppKit **Close column (2nd, right after Name)** with per-row enable/disable (paired + open + not pending), 6 new L10n keys, 3 new shared golden vectors (25 total, verified on BOTH trees), snapshot re-synced | `AppCloseSuite` 9 cases + 4 new `ProtocolCodecSuite` cases (116 new checks): 2366 → 2482 checks, 26 suites, 0 failures, identical across 6 runs; host ctest 355/355; FULL `swift build -c release` exit 0; proto sha256 `48d844c6…` unchanged both trees; snapshot `shasum -a 256 -c SHA256SUMS` → 30 OK. UI NOT RUN headless (CLT) |
| **Per-host favorites filter + per-row star toggle (C-FOUND, task HI-BOX-FAV-01 — merged @ `a0bdc1dbcb14603eb0cdbc40a3703849b34f24c4`, integration record @ `82c450cd98e605a8ec99f8d8a80c755cd0bf017e`; full evidence in the HI-BOX-FAV-01 entry)**: the Applications catalog section gains (a) a "Favorites" filter checkbox that, when checked, restricts the table to favorited apps COMBINED with the search text (favorites ∩ search) and (b) a per-row star toggle in a narrow icon column (filled = favorited for the CURRENT host) that adds/removes the row's app for the current host; client-local persistence per host (`~/Library/Application Support/RemoteWindows/favorites.json`), sends NOTHING to the Host (works regardless of the `launch` capability gate); +49 test checks (2317 → 2366) | UI rendering NOT RUN headless (CLT, no display — model unit-tested, wiring code-reviewed). **USER-VERIFIED in the live E2E 2026-12-04/05**: the user exercised the favorites star in the live run against DESKTOP-PC and confirmed the favorites star works as intended (user confirmation recorded 2026-12-05) |
| **Power controls — SHUTDOWN request path on the real PC (client RW-C-010 / host RW-H-015 — the implementation rows are above; this row is the live-E2E verification of the request path)**: the client's Shut Down control (the confirmation dialog names the PC) sent exactly one typed `system_power_request` (action SHUTDOWN) to DESKTOP-PC; the host accepted it and raised the 10-second cancelable Windows shutdown dialog (`InitiateSystemShutdownExW` 10 s grace) — host.log 2026-12-04T09:18:01Z `action="shutdown" state="accepted"`. The user CANCELLED the dialog, so the PC kept running: the REQUEST PATH is user-verified (confirm → one request → host accepted → the OS dialog was shown); the dialog-completion power-off was NOT observed. SLEEP is NOT claimed working — the sleep path is currently broken with a queued fix (a separate task); this row covers the shutdown request path only. (The 2026-12-04 ~04:22 MSK PC shutdown recorded in the closeout entry was a direct ops `shutdown /s /t 15` via SSH — a different event, not this path.) | **USER-VERIFIED in the live E2E 2026-12-04** (user confirmation recorded 2026-12-05) |

## Last successful build (this tree, Mac mini)

Branch `agent/C-WINDOWS/HI-BOX-CLIENT-FIXES` @ base main @
`e5c6cf36fd532918b91b40d591bb3298a85d7ee9` (2026-12-05, this
machine; MAIN-window close + resizable window fixes — NOT MERGED,
code @ `a14328390c269df04db71ac6252581fe6a50c905`, evidence in the
top entry):
```
cd remote-windows-client
swift build                                # exit 0 (debug)
swift build -c release                     # exit 0 — FULL build, all targets ("Build complete!")
swift run RemoteWindowsAppTests            # TOTAL: 2515 checks across 26 suites, 0 failure(s) (×10 runs, identical)
cd Protocol/Contract && shasum -a 256 -c SHA256SUMS   # 30 OK
```
Result: client 2482 (main baseline) → 2515 checks, 26 suites, 0
failures (+33: 6 new `WindowDismissalSuite` cases + the extended
main-window lifecycle case + the updated ok-MAIN assertion),
deterministic across 10 consecutive runs (a further 8/8 clean loop
preceded it; the 4/8 loopback flake in the pre-existing, untouched
`MediaStreamSuite` loopback case immediately after back-to-back runs
is recorded in the top entry — 0 flake in the 18 subsequent runs).
Protocol `remote_windows.proto` sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
(schema 0.2.0) unchanged in both trees; host tree diff = 0 files
(diff-only proof — no host ctest re-run on this ground). The AppKit
wiring (ok-MAIN teardown, `.resizable` window, hint wrapping) is NOT
RUN headless (CLT, no display — HUMAN:DISPLAY; the queued E2E re-run).
The app artifact in `dist/` was NOT repackaged (a later packaging
task does that after all client fixes land).

Previous record (FR-12 close_app client half — MERGED (FF) @
`413ab9eee26056813a13344682aa603ac69c4f26`; the record below stands):

Branch `agent/C-APPS/FR-12-CLOSE-APP` @ base main @
`e8ffff474504927755d28848478db7cce7188d3a` (2026-12-05, this
machine; FR-12 close_app client half — MERGED (FF) @
`413ab9eee26056813a13344682aa603ac69c4f26`, evidence in the top
entry):
```
cd remote-windows-client
swift build                                # exit 0 (debug)
swift build -c release                     # exit 0 — FULL build, all targets ("Build complete!")
swift run RemoteWindowsAppTests            # TOTAL: 2482 checks across 26 suites, 0 failure(s) (×6 runs, identical)
shasum -a 256 -c Protocol/Contract/SHA256SUMS   # 30 OK
cmake --build remote-windows-host/build -j && ctest --test-dir remote-windows-host/build --output-on-failure
                                           # 355/355 (host tree; the vector suite now covers 25 vectors)
```
Result: client 2366 (main baseline) → 2482 checks, 26 suites, 0
failures (+116: `AppCloseSuite` 9 cases + 4 `ProtocolCodecSuite`
cases), deterministic across 6 consecutive runs. Protocol
`remote_windows.proto` sha256
`48d844c6ce23e48e72a0624e784dc4d5922e058ffc94d72c03036c9563df122f`
(schema 0.2.0) unchanged in both trees (this branch adds no proto
change — schema 0.2.0 + CloseApp/CloseAppResult landed with the
merged FR-12 CONTRACT task); client snapshot re-synced (30 files OK).
Host ctest 355/355 (unchanged count — the new shared vectors are
covered by the existing vector test, whose expectation moved
22→25). The AppKit Close column is NOT RUN headless (CLT, no
display — HUMAN:DISPLAY). The app artifact in `dist/` was NOT
repackaged (a later packaging task does that after all client fixes
land).

Previous record (merged main @
`66ec87a23fd50d2dcf18171ec1df4a56673aadf3` == origin/main; the client
tree is BYTE-IDENTICAL to the RW-C-017 merged revision — the later
main commits are host-tree only; this machine 2026-12-03 — the
evidence below is the RW-C-017 integration re-verify at the merged
revision, re-confirmed at this branch head by the T15 FINAL ACCEPTANCE
entry at the top of this file):
```
cd remote-windows-client
swift package clean
swift build -c release                     # exit 0 — FULL build, all targets ("Build complete!")
swift build                                # exit 0 (debug)
swift run RemoteWindowsAppTests            # 2317 checks, 25 suites, exit 0
swift run RemoteWindowsMediaProbe --loopback         # 60/0, exit 0
swift run -c release RemoteWindowsAppTests           # honest stub line, exit 0
sh tools/package_app.sh                    # exit 0, STATUS package_ok
```
Result: 2026-12-03, macOS 27.2.1, Swift 6.4.2 (Command Line Tools —
no full Xcode), SwiftPM. FULL release build (ALL targets, after a
clean) green: `swift package clean && swift build -c release` → exit
0, "Build complete!" — the pre-existing full-release failure recorded
by RW-C-016 is RESOLVED (see the RW-C-017 entry at the top). Debug
build clean (exit 0).
**2317/2317 test checks PASSED, 0 failures** (exit code 0) —
IDENTICAL to the main baseline (same suites, same order, same output
— the `#if DEBUG` wrapping is transparent to the debug configuration;
RW-C-016 @ `85efdb0`: 2317 checks, 25 suites).
Probe loopback report (machine-parseable JSON on stdout):
`decodedFrameCount: 60, decodeErrorCount: 0, droppedFrameCount: 0`
(exit 0). Release runner stub: `swift run -c release
RemoteWindowsAppTests` prints "RemoteWindowsAppTests is a
debug-configuration test runner; build in debug (swift run
RemoteWindowsAppTests) to run the suites." and exits 0. Packaging:
`sh tools/package_app.sh` → `STATUS package_ok`, ALL 15 per-file
`ARTIFACT` hashes BYTE-IDENTICAL to the merged-main record in
`docs/RELEASE_NOTES.md` — in particular `Contents/MacOS/RemoteWindowsApp`
sha256 `b99a9f517a7afdedfd0663e5642036adeb8c2ba9954e195ed0e3f89c91f36a62`
(the product binary is byte-identical to the merged-main record);
only the zip line differs (the checkout SHA in the artifact name + the
documented mtime/metadata zip-hash non-reproducibility). Protocol
sha256 `e1875235…` unchanged in both trees. The full UI is still NOT
RUN headless (CLT, no display — HUMAN:DISPLAY).

Previous build record (merged main @ `8d7c1a3`, main checkout,
fast-forward-merged 2026-12-02 from `agent/C-MEDIA/RW-C-012`, base
`c0b9e17` — independently re-verified on the merged revision):
```
cd remote-windows-client
swift build                                          # exit 0
swift run RemoteWindowsAppTests        # 2128 checks, exit 0
swift run RemoteWindowsMediaProbe --loopback         # 60/0, exit 0
```
Result: 2026-12-02, macOS 27.2.1, Swift 6.4.2 (Command Line Tools —
no full Xcode), SwiftPM. Build clean (exit 0).
**2128/2128 test checks PASSED, 0 failures** (exit code 0) — 1909
baseline (merged main @ `aaafaef`) + 219 new checks in
`FrameRateControlSuite` (17 cases, RW-C-012; suite count 22 → 23).
Probe loopback report (machine-parseable JSON on stdout):
`decodedFrameCount: 60, decodeErrorCount: 0, droppedFrameCount: 0`
(exit 0) — the probe exercises the NEW metrics hooks in the
feed/decode/present path end-to-end. The "Frame Rate" AppKit
section rendering NOT RUN headless (CLT, no display) — the model +
wire level is unit-tested, the AppKit mapping is code-reviewed. No
real FPS policy ran against a host (tests use the in-memory
`FakeTransport` only). Host tree and protocol snapshot untouched
(client-only change; the canonical `remote_windows.proto` is
byte-identical).

Historical record (merged main @ `d0f70e8`, main checkout,
fast-forward-merged 2026-12-02 from `agent/C-POWER/RW-C-010`,
base `56dc67d` — re-verified on the merged revision):
```
cd remote-windows-client
swift build                                          # exit 0
swift run RemoteWindowsAppTests        # 1707 checks, exit 0
swift run RemoteWindowsMediaProbe --loopback --duration 4   # exit 0
```
Result: 2026-12-02, macOS 27.2.1, Swift 6.4.2 (Command Line Tools —
no full Xcode), SwiftPM. Build clean (exit 0).
**1707/1707 test checks PASSED on merged main, 0 failures**
(exit code 0) — 1609 baseline (merged main @ `56dc67d`) + 98 new
checks in `PowerControlSuite` (10 cases, RW-C-010; suite count
20 → 21). Probe loopback report (machine-parseable JSON on stdout):
`decodedFrameCount: 60, decodeErrorCount: 0` (exit 0) — the decode
path is unchanged by this task. The NSAlert power confirmation
dialog + Power section rendering NOT RUN headless (CLT, no display)
— the model + wire level is unit-tested, the AppKit mapping is
code-reviewed. NO real power action was triggered (tests use the
in-memory `FakeTransport` only; the host adapter RW-H-015 is
unreached by design). Host tree and protocol snapshot untouched
(client-only change; no host file touched).

Historical record (merged main @ `32dd3dd`, main checkout,
fast-forward-merged 2026-12-02 from `agent/C-INPUT/RW-C-009`,
base `286f3b2` — re-verified on the merge):
```
cd remote-windows-client
swift build                                          # exit 0
swift run RemoteWindowsAppTests        # 1609 checks, exit 0
swift run RemoteWindowsMediaProbe --loopback --duration 4   # exit 0
```
Result: 2026-12-02, macOS 27.2.1, Swift 6.4.2 (Command Line Tools —
no full Xcode), SwiftPM. Build clean (exit 0).
**1609/1609 test checks PASSED on merged main, 0 failures**
(exit code 0) — 1260 baseline (merged main @ `286f3b2`) + 349 new
checks in `ShortcutAdaptationPipelineSuite` (9 cases, RW-C-009).
Probe loopback report (machine-parseable JSON on stdout):
`decodedFrameCount: 60, decodeErrorCount: 0` (exit 0) — the decode
path is unchanged by this task. NSWindow key-event capture + the
AppController shortcut wiring NOT RUN headless (CLT, no display) —
the model + wire level is unit-tested, the AppKit mapping is
code-reviewed. Host tree and protocol snapshot untouched.

Historical record (merged main @ `f0ce37b`, main checkout,
fast-forward-merged 2026-12-02 from `agent/C-WINDOWS/RW-C-008`,
base `4153633` — re-verified on the merge):
```
cd remote-windows-client
swift build                                          # exit 0
swift run RemoteWindowsAppTests        # 1260 checks, exit 0
swift run RemoteWindowsMediaProbe --loopback --duration 4   # exit 0
```
Result: 2026-12-02, macOS 27.2.1, Swift 6.4.2 (Command Line Tools —
no full Xcode), SwiftPM. Build clean (exit 0).
**1260/1260 test checks PASSED on merged main, 0 failures**
(exit code 0) — 1019 baseline (merged main @ `4276cfd`) + 241 new
checks in `InputRoutingSuite` (11 cases) + `WindowDismissalSuite`
(12 cases, RW-C-008). Probe loopback report (machine-parseable JSON on
stdout): `decodedFrameCount: 60, decodeErrorCount: 0` (exit 0) — the
decode path is unchanged by this task. NSWindow input capture +
close-button interception NOT RUN headless (CLT, no display) — the
model-level mapper/plan/coordinator state machines are unit-tested,
the AppKit mapping is code-reviewed. Host tree and protocol snapshot
untouched (client-only change; host ctest 253/253 on main unaffected —
not re-run, no host file touched). Same three commands re-run on the
MERGED main checkout @ `f0ce37b` (2026-12-02): build exit 0, 1260/1260
checks, probe loopback 60 decoded / 0 errors.

Historical record (merged main @ `4276cfd`, main checkout,
fast-forward-merged 2026-12-01 from `agent/C-WINDOWS/RW-C-007`, base
`275f24f`):
```
cd remote-windows-client
swift build                                          # exit 0
swift run RemoteWindowsAppTests        # 1019 checks, exit 0
swift run RemoteWindowsMediaProbe --loopback --duration 4   # exit 0
```
Result: 2026-12-01, macOS 27.2.1, Swift 6.4.2 (Command Line Tools —
no full Xcode), SwiftPM. Build clean (exit 0).
**1019/1019 test checks PASSED on merged main @ `4276cfd`, 0 failures**
(exit code 0) — 915 baseline (previous main @ `275f24f`) + 104 new checks
in `WindowRelationshipSuite` (14 cases) + `WindowPresentationSuite`
(5 cases, RW-C-007). Probe loopback report (machine-parseable JSON on
stdout): `decodedFrameCount: 60, decodeErrorCount: 0,
droppedFrameCount: 0, receivedFrameCount: 60, receivedKeyframeCount: 2,
handshakeOpened: true` (exit 0) — the decode path is unchanged by this
task. NSWindow presentation (z-order/overlay/key ordering) NOT RUN
headless (CLT, no display) — model-level plan unit-tested, AppKit
mapping code-reviewed. Host tree and protocol snapshot untouched
(client-only change; host ctest 222/222 on main unaffected — not
re-run, no host file touched).

Historical record (merged main @ `67cdfbe`, main checkout,
fast-forward-merged 2026-12-01 from `agent/C-CONNECTION/RW-C-006`,
base `8880d66`):
```
cd remote-windows-client
swift build                                          # exit 0
swift run RemoteWindowsAppTests        # 915 checks, exit 0
swift run RemoteWindowsMediaProbe --loopback --duration 4   # exit 0
```
Result: 2026-12-01, macOS 27.2.1, Swift 6.4.2 (Command Line Tools —
no full Xcode), SwiftPM. Build clean (exit 0).
**915/915 test checks PASSED on the merged main revision, 0 failures**
(exit code 0) — 905 baseline + 10 new checks in `NALParsingSuite`
(RW-C-006 regression for the 4-byte start-code fix). Probe loopback
report (machine-parseable JSON on stdout): `decodedFrameCount: 60,
decodeErrorCount: 0, droppedFrameCount: 0, receivedFrameCount: 60,
receivedKeyframeCount: 2, firstFrameElapsedMs: ≈20.4, handshakeOpened:
true` (exit 0). Real LAN host→client E2E NOT RUN (HUMAN-gated on WGC
consent; T3c-e2e). Host tree and protocol snapshot untouched; host
cross-check on the same day: `ctest --test-dir remote-windows-host/build`
206/206 passed (client-only change).

Historical record (merged main @ `70b28656`, main checkout,
fast-forward-merged 2026-12-01 from `agent/C-CONNECTION/RW-C-005`,
base `49e08ec`):
```
cd remote-windows-client
swift build
swift run RemoteWindowsAppTests        # 905 checks, exit 0
```
Result: 2026-12-01, macOS 27.2.1, Swift 6.4.2 (Command Line Tools —
no full Xcode), SwiftPM. Build clean (exit 0).
**905/905 test checks PASSED on the merged main revision, 0 failures**
(exit code 0) — 887 baseline + 18 new checks in
`MediaStreamSuite.frameSeqRestartAtBatchBoundary` (RW-C-005 regression).
(`swift test` exits 1 "no tests found" under this CLT — expected, the
custom runner above is the verification path.) Host cross-check on the
same day: `ctest --test-dir remote-windows-host/build` 206/206 passed
(client-only change; no host-tree or protocol file touched).

Historical record (merged main @ `8e812ae9`, main checkout, integrated
2026-11-27 from `agent/C-INPUT/RW-C-004`, base `cccd7f5`):
```
cd remote-windows-client
swift build
swift run RemoteWindowsAppTests        # 887 checks, exit 0
```
Result: 2026-11-27, macOS 27.2.1, Swift 6.4.2 (Command Line Tools —
no full Xcode), SwiftPM. Build clean (exit 0).
**887/887 test checks PASSED, 0 failures on the merged main
revision** (exit code 0) — 369 baseline (250 C-CATALOG + 119 C-MEDIA)
+ 518 new C-INPUT checks (31 new cases in `ShortcutAdaptationSuite`,
suite count 13 → 14).

Historical pre-merge record: main @ `c5320e3` (2026-11-25) passed
369/369; launch smoke on that main tree: process running after 4 s
(pid 18926), terminated cleanly.

### Environment deviation (recorded per plan rule 2)

1. The plan names XCTest for Client tests. This machine has the Swift
   Command Line Tools only; the XCTest **framework ships with Xcode, not
   the CLT**. The suites therefore run as a plain SwiftPM executable with
   a minimal assertion harness (`Tests/RemoteWindowsAppTests/Harness.swift`);
   cases port 1:1 to XCTest when Xcode is available. See
   `docs/decisions/ADR-0001-client-build-system-swiftpm.md`.
2. The macOS 27.2 CLT SDK ships a redesigned `Network` Swift overlay:
   `NWEndpoint` is now a Swift enum (`NWEndpoint.hostPort(host:port:)` with
   `NWEndpoint.Host` / `NWEndpoint.Port` value types) and
   `NWConnection.State` gained `setup`/`preparing` cases.
   `NWSignalingTransport` is written against that API (it is the only
   API visible to the current toolchain).
3. Swift 6.4.2 CLT hazards found in C-MEDIA (recorded in code comments,
   2026-11-25): (a) a `break` inside a `switch case` exits the switch,
   not the enclosing `while` — `MediaFrameReader.feed` keeps its loop
   guards directly in the while body (a misplaced guard spun forever on
   a partial header); (b) mutating long-lived `Data` (`removeFirst`) or
   `subdata(in:)` on CryptoKit-seal-derived buffers corrupts the buffer
   so later subscripts trap EXC_BREAKPOINT — hot-path byte work uses
   `[UInt8]`/`ArraySlice` + fresh `Data` construction.

## NOT implemented yet (honest list — no fake functionality)

- Pixel-verified remote window display (C-WINDOWS / C-PERF display):
  the C-MEDIA pipeline (RW-C-003 @ `c5320e3`) opens one real NSWindow
  per `window_id`, decodes H.264 and blits to a `CAMetalLayer`; the
  C-WINDOWS presentation layer (RW-C-007 @ branch
  `agent/C-WINDOWS/RW-C-007`) now presents those windows with their
  relationships (z-order, dialogs above their parent, modality
  blocking, role/state, DPI-aware geometry) and upserts on re-announce
  — but decoded PIXEL output is still NOT RUN headless (no display
  verification — HUMAN:DISPLAY). Media-channel auto-reconnect after a §9.6
  failure is now IMPLEMENTED (RW-C-015 @ `99d8f89`: bounded 5-attempt
  re-handshake with the existing session key, keyframe-first resume, honest
  `.mediaLost` after the budget) — only the real-world E2E display path
  remains human-gated. The v0.1.0 control protocol carries no video (by
  design).
- Keyboard shortcut adaptation (FR-08) — **implemented, unit-tested,
  and MERGED to main @ `8e812ae9` (RW-C-004; 518/518 new checks
  passing on the merged main revision); the input-pipeline
  integration is now MERGED to main @ `32dd3dd` (task RW-C-009,
  2026-12-02)**: the service is applied at the
  `InputEvent`-assembly point while a remote window is the active
  input target (`inputDecision == .route`) and the `.adapted` chords
  are emitted as `input_event` key frames via the existing
  `sendInput` path — model + wire level unit-tested (1609/1609 on
  merged main). Still NOT RUN: live NSWindow key-event capture
  (headless CLT, no display — the AppKit forwarder is code-reviewed)
  and real-host E2E, plus visual verification of the settings UI.
- Power controls UI (FR-11/12) — **merged to main @ `d0f70e8`
  (2026-12-02; RW-C-010 — the power story is complete with the host
  power adapter RW-H-015)**: Sleep + Shut Down with a confirmation
  dialog that names the PC + warns about the effect (shut down:
  unsaved data lost — the honest generic warning, the v0.1.0 host
  result has no unsaved-data field; sleep: PC to sleep); Cancel = no
  packet, Confirm = one `system_power_request`, typed result reported
  with NO auto-retry, paired-only (1707/1707 on merged main). Still
  NOT RUN: the NSAlert confirmation dialog rendering (headless CLT,
  no display — code-reviewed) and real-host power E2E (HUMAN-gated
  — no test may trigger a real sleep/shutdown).
- ~~`.app` bundle packaging (MVP runs as a SwiftPM executable)~~ —
  **IMPLEMENTED + MERGED to main @ `85efdb0` (RW-C-016)**:
  `tools/package_app.sh` release-builds, assembles, and ad-hoc-signs
  `RemoteWindows.app` with the machine-readable per-file SHA256
  manifest + zip (verified on this Mac mini, CLT only). The DEV
  workflow still runs the bare SwiftPM executable (`swift run
  RemoteWindowsApp`); both paths are smoke-tested. The bundle is the
  primary distribution artifact for the MVP (on main).

## LAN end-to-end pairing — verified (2026-11-24)

Real LAN run, macOS Client (192.168.100.156, this machine) ↔ Windows
Host (DESKTOP-PC, 192.168.100.139:47987), after the Host tray
no-icon bug was root-caused and fixed (Host `c4f9250`, see Host
STATUS.md "Tray window-creation failure").

| Item | Evidence |
|---|---|
| Host tray icon in the user's interactive session | Host log: `13:47:08Z event="host.start" port="47987"` then `event="tray.icon"` (success path — the non-interactive SSH session logs `tray.icon_failed` instead) |
| Connection + pairing over the LAN | Host log: `13:47:26Z session.hello peer="192.168.100.156:50205" state="pairing"` → `13:47:38Z session.pairing ... accepted="true" state="paired"` → `session.message kind="app_catalog_request" state="paired"` |
| Liveness | `session.message kind="heartbeat" state="paired"` every 5 s, continuous for 4+ minutes after pairing |
| Client UI state (user-confirmed) | `Connection: Paired`, `Host: DESKTOP-PC`, `No applications available yet` (correct: the Host catalog scanner is not implemented yet, so the catalog is honestly empty) |
| Earlier same-day run | First pairing attempt also succeeded: `13:41:57Z session.pairing ... accepted="true"` (same evidence chain) |

Notes: the pairing code was shown on the Host via the tray
"Show pairing code..." dialog and entered in the Client by the user
(FR-13 flow, as designed). The Client's default `127.0.0.1` was
changed to `192.168.100.139` in the host-address field for the test
(the field is editable and persists to Preferences).

## Blocked

(none — the LAN e2e blocker is resolved, evidence above)

## Next tasks

1. ~~Integrate RW-C-010~~ — **merged to main @ `d0f70e8` (2026-12-02,
   fast-forward from base `56dc67d`; re-verified on the merged
   revision: `swift build` exit 0 + 1707/1707 + probe loopback 60/0)**:
   the power controls UI (FR-08 client) is on merged main — the power
   story (host power adapter RW-H-015 + client power UI RW-C-010) is
   complete. Real-host power E2E (a genuine Sleep/Shut Down against
   DESKTOP-PC) stays HUMAN-gated.
2. ~~C-WINDOWS input routing + source-side dismissal~~ — **merged to main
   @ `f0ce37b` (RW-C-008, 2026-12-02, fast-forward from base `4153633`)**:
   mouse/key capture on the video NSWindows →
   `InputEvent` frames via the new public paired-only
   `SignalingClient.sendInput`/`sendWindowAction` APIs (modality
   respected: a blocked parent emits nothing, the key window routes),
   and source-side dismissal → `window_action` request_close (auxiliary)
   / stop_streaming (main) with keep-visible-until-confirmed + failure
   reporting. The Stage 3A interaction loop is now closed end-to-end at
   the model + wire level (client RW-C-008 + host RW-H-017/018/019);
   live NSWindow key-event capture + real-host E2E (item 2) remain
   open.
3. ~~Input-pipeline stage (C-WINDOWS window tracking + H-INPUT): apply
   `ShortcutAdaptationService.translate` only while a remote window is
   the active input target and emit `.adapted` sequences as
   `input_event` key frames (the documented seam; FR-08 8.1 gate;
   `agent/C-INPUT/RW-C-004` merged to main 2026-11-27 @ `8e812ae9`)~~
   — **merged to main @ `32dd3dd` (task RW-C-009, 2026-12-02,
   fast-forward from base `286f3b2`)**: `ShortcutAdaptationPipeline.inputEvents`
   applies the service at the `InputEvent`-assembly point, gated on
   the plan's `inputDecision(for:) == .route` (paired only), emitting
   `.adapted` chords as `input_event` key frames through the existing
   `sendInput` path; plain keys + untranslatable combos pass through
   unchanged (no dropped input). 1609/1609 on merged main (349 new
   checks). Live NSWindow capture + real-host E2E remain open.
4. C-MEDIA follow-up (post-integration): pixel-output verification of the
   decode/render path when a display is available (NOT RUN headless —
   HUMAN:DISPLAY — consolidated in the root `USER-ACTIONS.md`, this
   change, items 2–3). The media-channel auto-reconnect policy after a §9.6
   failure is now IMPLEMENTED (RW-C-015 @ `99d8f89`).
5. T15 Stage-11 release — **COMPLETE (agent portion)**: the CLIENT
   half RW-C-016 is MERGED to main @ `85efdb0` (the package-
   maintenance finding it recorded — the pre-existing full-`swift
   build -c release` failure on the dev-only test-runner's `@testable
   import RemoteWindowsCore` — is **RESOLVED by RW-C-017**, MERGED to
   main @ `514e62d8c0db268540d01b1c6dc109b939941460`, record
   `0f3ce82`; the stale "NOT MERGED" wording for RW-C-017 previously
   in this section is reconciled by this entry): the dev-only runner
   is now a debug-configuration runner (`#if DEBUG` suite files + an
   honest one-line release stub in `main.swift`); the FULL `swift
   build -c release` (all targets) passes (evidence in the RW-C-017
   entry at the top); `tools/package_app.sh` KEEPS the product-scoped
   recorded command (`swift build -c release --product
   RemoteWindowsApp`) — the full build is separately verified. The T15
   FINAL release-acceptance record (orchestrator) is the T15 FINAL
   ACCEPTANCE entry at the top of this file (host counterpart in
   `remote-windows-host/docs/STATUS.md`); the HUMAN-gated remainder is
   consolidated in the root `USER-ACTIONS.md` (this change), and the
   post-v0.1.0 hardening track (NOT in this release): TLS for the
   signaling/control channel 47987 (the documented next step), Apple
   Developer ID + notarization (cross-machine distribution), and the
   Intel client build (explicitly OUT of scope — v0.1.0 is arm64).

## Notes

- Write-scope note (RW-C-001): the task's directory-level write scope listed
  `Sources/RemoteWindowsCore/Network/`; task requirement 6 explicitly mandates
  the new user-facing strings as L10n keys in
  `Sources/RemoteWindowsCore/Resources/Localizable.en.json` (plan rule 3), so
  that file was updated as directed. No files outside the Client tree were
  modified; the protocol snapshot was not touched.
