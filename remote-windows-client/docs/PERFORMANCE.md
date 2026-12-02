# macOS Client — Performance

This document describes the client-side PERFORMANCE MODEL of the macOS
Client: what is measured, how the per-window frame-rate policy works,
the per-window resource model and its no-leak guarantees, the release
build configuration, and the offline/LAN-only posture. It references the
merged tasks that implement each mechanism.

**HONEST SCOPE NOTE (read first):** the code-level tests use fake
capture/encode feeds (no real WGC capture, no real VideoToolbox pixel
output on the headless CI path), so this document states the MECHANISM
and the DEFINITIONS of the measured metrics — it contains NO real-world
benchmark numbers. Real-world performance (FPS, latency, and resource
usage on a real Windows.Graphics.Capture stream) is established in the
HUMAN-gated end-to-end verification (`HUMAN:E2E`) and the human display
verification (`HUMAN:DISPLAY`), which are deliberately out of scope for
the automated suites. No figures are fabricated here; where a number
appears it is a protocol constant, a policy threshold, or a measured
metric definition.

## 1. Measured metrics

Two independent measurements drive the frame-rate feedback loop, each
over a rolling **2-second** window:

| Metric | Measured where | Definition | Merged task |
|---|---|---|---|
| **Emission FPS** (`stream_status.actual_fps`) | Host, `core/frame_rate_service` | The ACTUAL emitted access-unit rate per window over a rolling 2 s window — the real rate, NOT the target (if the source only produces 30 fps, the measured value is 30 even if the target is 60). Reported to the client in the `stream_status` reply to each `frame_rate_request` (fire-and-forget; v0.1.0 has no dedicated ack message — `stream_status` is the result kind). | RW-H-021 |
| **Decode FPS** | Client, `FrameMetricsTracker` (`RemoteWindowsCore/Video`) | Frames decoded per second over a rolling 2 s window, counted when the VideoToolbox decoder produces a frame. Readout data for the FPS display and part of the policy sample. | RW-C-012 |
| **Queue depth** | Client, `FrameMetricsTracker` | Decoded frames buffered before display (the presentation queue length). One of the two DECISION inputs for the auto policy. | RW-C-012 |
| **Arrival → display latency** | Client, `FrameMetricsTracker` | Milliseconds from frame arrival (decrypt + decode input) to display presentation, latest measured value. The other DECISION input for the auto policy. | RW-C-012 |

**Where they are shown:** the client's Frame Rate readout
(`Sources/RemoteWindowsApp/Views/FrameRateSection.swift`) displays, per
window, the host-reported `actual_fps` (emission), the client's own
decode FPS, the queue depth, and the arrival → display latency — the
measured numbers, never the target, as the primary rate figures.

**How they are measured:** the host's pacer counts emitted AUs in a
2-second rolling window (`FrameRateService::measuredFps`). The client's
`FrameMetricsTracker` samples the decode pipeline's counters
(`VideoPipeline.frameMetrics()`) once per second (1 Hz); each sample is
the unit of the auto policy's hysteresis (Section 2).

## 2. Per-window FPS policy

### 2.1 Target bounds and pacing

- **Target range: `[0, 240]`.** `0` = paused (the host emits nothing for
  the window); `240` = the protocol/host ceiling
  (`kFrameRateMaxFps`; out-of-range targets are REJECTED typed
  `invalid_fps`, not silently clamped — the chosen documented behavior).
  The global default for a freshly-preserved window is 60 fps.
- **Pacing = drop-to-hit.** The policy is enforced in the host's PUSH
  PATH, not the capture: the WGC capture stays event-driven at display
  refresh (cadence untouched); a drift-corrected double phase
  accumulator drops non-keyframe access units when the target is below
  the capture rate, emits every AU when the target is at/above the
  capture rate, and emits nothing when paused. The encode sink
  (`LatestFrameStore`) consults the pacer before storing, so a dropped
  AU does not advance the drop-obsolete `latest()` slot.
- **Per-window independence.** Each window (main + auto-shared
  auxiliaries) paces independently: setting window A's target never
  affects window B. (Host: RW-H-021. Client request side + policy
  model: RW-C-012, `Sources/RemoteWindowsCore/FrameRate/FrameRateControl.swift`.)

### 2.2 The bounded automatic policy (client side, RW-C-012)

The client's `FrameRateControl` auto policy moves the target within a
bounded band using SUSTAINED samples (1 Hz; a single-frame blip never
changes the target):

- **Decision inputs:** queue depth + arrival → display latency (the
  decode FPS is readout data, not a decision input).
- **DEGRADE** (lower the target, reduce load): queue depth ≥
  `degradeQueueThreshold` (8 buffered frames) OR latency ≥
  `degradeLatencyThresholdMs` (250 ms — visibly stale), SUSTAINED for
  `degradeSustainSamples` (5) consecutive samples.
- **RECOVER** (raise the target, queue draining and latency low): queue
  depth ≤ `recoverQueueThreshold` (2) AND latency ≤
  `recoverLatencyThresholdMs` (120 ms — the recover band is STRICTLY
  inside the degrade band: hysteresis), SUSTAINED for
  `recoverSustainSamples` (15) consecutive samples — recovery is 3×
  slower than degradation, so a brief good stretch cannot undo a
  degrade (no oscillation).
- **Bounded steps (asymmetric anti-oscillation):** a degrade lowers by
  `max(1, target/4)` (a quarter of the current target, minimum 1 fps —
  never to zero in one step); a recover raises by a fixed
  `raiseStepFps` (5 fps). Fast down, slow up.
- **Bounds `[floor, cap]` = `[5, 240]`** (`autoFloorFps`/`autoCapFps`):
  the automatic policy NEVER pauses a stream — target 0 is an EXPLICIT
  user action only — and never exceeds the protocol ceiling. At a bound
  the policy is a no-op (no repeated sends while the condition persists
  at the bound).
- **User override:** an explicit user target pauses auto-adjust for that
  window (manual override) until re-enabled; manual mode stops it
  entirely. While off/overridden the sustain counters are RESET — the
  policy must observe the condition sustained from the moment it
  (re)starts.

### 2.3 Keyframe-preservation invariant

A keyframe (IDR) is NEVER dropped by the pacer when the target > 0 —
keyframes are decode resync points — and the first keyframe after a
re-sync/encoder error is never dropped (`awaiting_resync_keyframe`,
cleared by the first EMITTED keyframe). The §9.5 keyframe anchor
(`latest_key_`) is retained independently of the `latest()` drop-obsolete
slot, so a fresh media consumer (including a re-connecting client,
Section 4) always starts on a keyframe. On the client, any rate change
that re-establishes a capture session is paired with a fresh in-band
keyframe + per-stream `packet_counter` reset, so the decoder is never
left mid-GOP (see also `AppController.swift`, the capture-session
recreate path).

## 3. Per-window resource model (no-leak guarantees)

Per window, the pipeline holds:

**Host (per window):** the WGC capture source + capture session (event
drained), one paced MFT encoder instance (the bounded ≤8-frame batch
envelope; re-established with a fresh stream-start IDR at every batch
boundary / size change / error), and the `LatestFrameStore` per-window
slot (`latest()` + the §9.5 `latest_key_` anchor). **No-leak guarantee
(RW-H-023):** the `IEncodedFrameConsumer::onWindowReleased(window_id)`
hook (called on window removal, unlock-before-callback) frees the
LatestFrameStore's per-window state (latest + §9.5 anchor) — the host
RESOURCE-CLEANUP tests cover a real unbounded LatestFrameStore leak that
this hook fixes; each window's resources are freed on release with no
cross-window corruption.

**Client (per window):** one VideoToolbox decoder session
(`VideoPipeline`, RW-C-004/005 — decoder reset per capture-session
recreate and per media re-connection, Section 4), one `VideoSurfaceView`
presentation surface (retained across a media re-connection — the last
decoded frame stays visible), the `FrameMetricsTracker` sample state
(RW-C-012), and the per-window frame-rate target/policy state
(`FrameRateControl`). **No-leak guarantee:** the client's
`VideoPipeline.resetDecoders()` (RW-C-015) releases every prior
`VTDecompressionSession` before installing the fresh one; app
teardown releases the pipeline, the `MediaStreamState`, and the channel.
The media re-connection does NOT create a second live decoder set — the
old sessions are released, the new ones installed, the sinks (surfaces)
are the SAME views (no duplicate presentation).

## 4. Media-channel reliability: bounded auto-reconnect (RW-C-015)

The encrypted media channel (TCP 47988, §9.2/§9.6) is now SELF-HEALING
on the client (`Sources/RemoteWindowsCore/Media/MediaReconnect.swift`,
`MediaReconnectController`):

- **Drop detection:** a typed channel close with a non-nil reason
  (socket close, §9.6 GCM-tag/framing failure, handshake reject) — or a
  clean close while the session is still paired — triggers re-establish.
- **Re-handshake with the EXISTING session key:** the client re-connects
  to 47988 and re-does the §9.2 handshake (16 B host nonce / 32 B
  HMAC-SHA256 reply) with the SAME derived session key — NO re-pairing,
  no code re-entry; the signaling channel (47987) stays up and the
  session stays paired. An unauthenticated re-connection is rejected by
  the host as before (security unchanged).
- **Stream-state reset on every (re)connect:** a FRESH `MediaStreamState`
  per connection — per-window `packet_counter` reset to 0 (matching the
  host's per-connection counter; the GCM nonce = 8-byte prefix ||
  counter, so both sides agree) — and `VideoPipeline.resetDecoders()`
  (fresh VT decoder sessions, ready for the keyframe). The re-connected
  consumer STARTS ON A KEYFRAME (§9.5 anchor; the host's
  re-connected consumer's first packet is the fresh keyframe, RW-H-023) —
  no mid-GOP resume.
- **Relies on the host's one-media-connection-per-session supersession
  (RW-H-023):** the client holds at most ONE media connection at a time
  (the stale channel is released before the new one is created); the
  host supersedes a newer same-key connection cleanly (no double-push).
- **Bounded + honest:** a backoff schedule (1 s / 2 s / 4 s / 8 s,
  capped at 8 s) with a maximum of **5 attempts**; after the budget is
  exhausted the client transitions to the honest **`mediaLost`** state
  (L10n: `video.channel.mediaLost` — "Media lost — re-pair to resume")
  and stops retrying. While a retry is pending the UI shows the
  `video.channel.reconnecting` status. Reconnection is gated on the
  session still being PAIRED: if the signaling channel drops first, the
  normal disconnect flow applies (no media reconnect while unpaired).

## 5. Release build configuration (RW-H-023)

The PRODUCTION build configuration is **`RelWithDebInfo`** (host: CMake
+ Ninja; macOS and Windows). Verified clean: macOS fresh
`cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo` configure + build (317/317
CTest) and the Windows runner release configure + build
(RelWithDebInfo, MSVC 14.51 / SDK 26100). Debug-only instrumentation is
not present in the release path. (Client: SwiftPM `swift build` for the
development/test path; the client has no separate CMake release config.)

## 6. Offline / LAN-only posture (RW-H-022)

The product is LAN-only: the host exposes exactly two ports — TCP 47987
(signaling + control, plaintext length-prefixed JSON, HMAC-authenticated
pairing) and TCP 47988 (encrypted media) — with inbound access restricted
to private/LAN ranges (source-IP allow-list; public/egress traffic
rejected). There is NO internet dependency anywhere in the design:
pairing, media, and control all occur over the local network; no cloud
services, telemetry, or external endpoints. The media re-connection
(RW-C-015) connects only to the LAN host's 47988.

## 7. Verification status (honest)

- **Automated (code-level, headless):** host 317/317 CTest (macOS,
  RelWithDebInfo verified) + Windows runner suites; client
  `RemoteWindowsAppTests` (2,342 checks) incl. the media auto-reconnect
  loopback tests (fake transport on 127.0.0.1 — no real network) and the
  probe loopback decode (60 frames / 0 errors). The frame-rate service
  tests use a FAKE capture/encode AU feed (no real WGC).
- **Human-gated (real-world):** `HUMAN:E2E` (real WGC capture → paced
  encode → media channel → decode → display, with real FPS/latency
  measurement) and `HUMAN:DISPLAY` (human visual verification) — these
  are the sources of any real-world performance figures. They are NOT
  part of the automated evidence, and none of the numbers in this
  document come from them yet.
