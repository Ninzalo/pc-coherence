# macOS Client — Troubleshooting

Symptoms, honest causes, and what to check. Pairing secrets (codes,
session keys) are **never** logged by the app (PROTOCOL §9.2 content
policy) — do not paste them into tickets, chat, or commits; see §8.

## 1. Connecting to the Host

**Host address field.** The connection panel's host-address field
accepts `host` or `host:port` (default port **47987**). It is
editable, validated (`status.invalidAddress` if malformed), and
persists to Preferences. Enter the Windows Host's LAN address (the
Client's default `127.0.0.1` only works for a host on the same
machine — it does not).

**Pairing-code flow.** Click Connect → the status shows
`status.connecting`, then `status.pairing` ("Pairing — enter the
6-digit code shown on the Windows Host"). On the Host, the pairing
code appears in the tray ("Show pairing code…"). Rules (PROTOCOL §6):

- the code is **one-time** and **6 digits**; the Host shows it in the
  tray dialog — type it into the pairing-code field and submit;
- **TTL 300 s**: a stale code is rejected (the Host rotates it —
  show a fresh one);
- **5 attempts**, then a **60 s host-side lockout**: the status shows
  `status.locked` ("Locked"); the Client **never auto-retries when
  locked** — wait for the lockout to pass, then explicitly retry with
  a fresh code;
- a wrong code shows `status.rejected` with the Host's safe message
  verbatim (the machine error code is the fallback when the Host sent
  none); you may retry immediately with the next fresh code (no
  auto-retry on rejection).

**Connected but `status.disconnected` again shortly after.** Any
socket error resets the session to `.disconnected` (by design — no
stale connection state survives a network blip on the signaling
channel). Re-connect + re-pair. The media channel has a bounded
auto-reconnect (§2); the SIGNALING channel does not — a signaling
drop always ends the session.

## 2. "No video after pairing" (signaling Paired, video channel not Open)

The video channel is a SEPARATE connection on TCP **47988** (media),
opened by the Client on pairing acceptance. The panel's "Video
channel" line shows the state: `video.channel.idle` →
`video.channel.connecting` → `video.channel.open`, or the failure
state.

**Check, in order:**

1. **Port 47988 on the Host** — the Windows Firewall rule must allow
   BOTH 47987 and 47988 from the LAN (Host `TROUBLESHOOTING.md`).
   Signaling works + video doesn't almost always means 47988 is
   blocked (or a Host restart dropped the rule).
2. **Typed close reason** — a failed channel close surfaces
   `video.channel.failed: <reason>` or `video.channel.rejected`. The
   reason is one of the §9.6 typed close reasons (never a crash,
   FR-13): `connectFailed` (TCP to 47988 failed — firewall/route),
   `handshakeRejected` / `malformedHandshake` (§9.2 handshake —
   Host-side auth of the session-key MAC), `authenticationFailed`
   (per-packet GCM tag failure — a nonce/counter desync; do NOT
   "fix" by re-pairing repeatedly — re-pair once, then treat as a
   defect report), `malformedHeader` (framing corruption),
   `unknownStream` (a window the Host never announced — state
   desync), `connectionClosed` (the Host closed the media socket).
3. **Bounded auto-reconnect (post RW-C-015)** — if an OPEN media
   channel drops mid-session (socket close, a §9.6 typed close, or
   the stream going silent), the Client shows
   `video.channel.reconnecting` and re-establishes automatically with
   the EXISTING session key (NO re-pairing, no code re-entry): a
   fresh media connection, fresh per-window GCM counters, fresh
   decoders starting on a keyframe, backoff 1 s / 2 s / 4 s / 8 s /
   8 s (capped), **at most 5 attempts per drop incident** — then the
   honest `video.channel.mediaLost` state: "Media lost — the video
   stream could not be re-established. Disconnect and re-pair to
   resume." This is an HONEST terminal state, not a silent failure —
   when you see it, re-pair (Disconnect → Connect → fresh code).

**Honest note.** The auto-reconnect + decode path is unit-verified
against an in-test loopback media server (including real H.264
keyframe-first resume); the REAL-LAN version of every scenario above
is HUMAN-gated (HUMAN:E2E) — no real-host E2E was run for this
release.

## 3. Remembered hosts + Keychain

On successful pairing the Client remembers the host (name, address,
port, and the derived session key) as ONE macOS Keychain generic
password per host: service id `com.pc-coherence.macos-client.pairing`,
account `hostName|address:port`, accessibility
`.whenUnlockedThisDeviceOnly` — **never synced to iCloud, never on
another device, never readable while the Mac is locked**.

- **Reconnect**: the "Remembered Hosts" section lists each host with
  Connect. One click pre-fills the stored identity and opens the
  connection — but **the fresh 6-digit code is STILL required** (the
  status/pairing flow is unchanged). This is by design of the v0.1.0
  protocol: there is NO host-issued long-lived credential, so
  passwordless reconnect is impossible without a protocol change
  (out of scope). The in-app hint (`hosts.hint`) says exactly this —
  it is not a bug.
- **Forget**: the per-host Forget button deletes the Keychain item
  (idempotent). After that the host connects exactly like an
  unknown one (identity + code re-entered). Forget is the way to
  purge a pairing secret you no longer trust.
- **Corrupt/legacy items** are skipped on launch, never a crash.

**The app is NOT sandboxed** — it accesses the real Keychain directly
(no Keychain-access prompt loop is expected). If a Keychain item
mysteriously disappears (OS keychain reset, MDM cleanup), the
remembered host simply stops remembering — re-pair; nothing else
breaks.

## 4. Frame-rate readout meanings

The per-window stats line shows four different numbers — they are NOT
redundant:

- **Target FPS** — the rate you (or the auto policy) asked the Host
  for (0 = paused … 240; bounds enforced client-side, out-of-range
  input is clamped, never put on the wire). This is a REQUEST, not a
  measurement.
- **Measured FPS** — the Host's `stream_status.actual_fps`: the ACTUAL
  emitted AU rate over a rolling 2 s window on the Host. It lags the
  target when the Host can't keep up (encoder/capture bound) —
  target 60 / measured 30 means the HOST is the bottleneck.
- **Decode FPS** — the Client's own decode rate (rolling 2 s window,
  mirroring the Host's measured window): frames the Client successfully
  decoded per second. Decode FPS well below measured FPS points at the
  CLIENT (CPU/decode bound); decode FPS ≈ measured FPS ≈ target means
  the pipeline is healthy.
- **Queue depth** — decoded frames buffered before display.
  Sustained depth ≥ 8 (or arrival→display latency ≥ 250 ms) is what
  the automatic policy treats as degrade (it lowers the target by the
  bounded step `max(1, target/4)`; recover is strictly inside the
  band: depth ≤ 2 AND ≤ 120 ms, 3× longer sustained — hysteresis, so
  a single-frame blip never moves the target). The policy is confined
  to [5, 240] — it never pauses (pause is an explicit user action,
  target 0). An explicit user set pauses the auto-adjust until
  re-enabled (manual override).

Full policy + metric definitions: `docs/PERFORMANCE.md`. The
documented numbers are the mechanism + metric DEFINITIONS, not
real-world benchmarks (no benchmark figures are fabricated; real
world numbers come from HUMAN:E2E).

## 5. Headless / CLT limitations

The development machine for this project has the Swift Command Line
Tools only (no full Xcode) and is typically **headless** (no display).
Consequences:

- **UI rendering cannot be verified headless** — window layout, the
  video surface, dialogs: NOT RUN on the build machine. The app
  itself **needs a display to be useful** (it is an AppKit app; it
  runs headless enough to start, build its window object, and be
  smoke-tested — the release bundle is smoke-tested that way — but a
  user needs a real display to see and use it).
- `swift test` exits 1 with "no tests found" under the CLT (XCTest
  ships with Xcode, not the CLT) — EXPECTED, not a failure; the
  verification path is `swift run RemoteWindowsAppTests` (custom
  assertion harness; exit 0 = all pass).
- The headless `RemoteWindowsMediaProbe` is the decode-path
  verification tool that works without a display
  (`--loopback` for the fixture; `--host …` for a real host — real
  runs are HUMAN-gated on WGC consent).

## 6. Ports + firewall (LAN scope)

Exactly two TCP ports, both LAN-scoped, both initiated toward the
Host:

| Port | Direction | Content |
|---|---|---|
| 47987 | Client → Host | signaling + control (pairing-gated; PLAINTEXT in v0.1.0 — the TLS upgrade is the documented next hardening step, Host `SECURITY.md` "Known limitation (v0.1.0, honest posture)") |
| 47988 | Client → Host | media (AES-256-GCM, §9 framing) |

- **macOS side**: if the macOS firewall is enabled with "block
  incoming connections", outbound connections (what the Client does)
  still work; no inbound port is ever opened by the Client. No
  firewall rule is needed on the Mac for normal use.
- **Windows side**: the Host is a TCP SERVER — it needs inbound
  47987 + 47988 allowed from your LAN range (see Host
  `TROUBLESHOOTING.md`). If ONLY 47987 is allowed: pairing works,
  video never opens (`video.channel.failed: connectFailed`) — the
  single most common "no video" cause (§2).
- **No internet anywhere**: the Client dials only the user-entered
  address; no DNS-to-internet dependency, no telemetry, no update
  checks. A network without internet works fine.

## 7. Crash / log triage

- **The app writes no long-term log** (by design — no sensitive
  session material touches disk outside the Keychain). Structured
  behavior is visible in the UI: the Connection status line
  (Disconnected/Connecting/Pairing/Paired/Rejected/Locked), the Video
  channel line (Idle/Connecting/Open/Reconnecting/Closed/Failed/
  Media lost), and the per-section status lines (catalog, power,
  frame rate). When reporting a bug, capture those state strings —
  they are the honest record of what the state machines did.
- **Crash reports**: macOS writes crash reports to
  `~/Library/Logs/DiagnosticReports/` (also browsable in
  Console.app → User Reports). If the app dies on launch, check for a
  new `RemoteWindowsApp-*.ips` file. A release-bundle launch crash is
  almost always the resource bundle missing from the bundle (the
  `Bundle.module` accessor fatal-errors when it cannot find
  `RemoteWindows_RemoteWindowsCore.bundle` — `tools/package_app.sh`
  always copies it in both locations and the smoke test catches a
  regression).
- **Pairing secrets are never in any log or crash output** (§9.2
  content policy: codes, session keys, nonces, and frame payloads are
  never logged or reported) — if you see one in a report, that is a
  defect, not normal output: report it and treat the material as
  compromised (re-pair; the Host rotates the code).

## 8. No-secrets rule (reminder)

The pairing code is one-time and the session key is derived from it —
treat BOTH as secret. They live ONLY in the macOS Keychain
(`.whenUnlockedThisDeviceOnly`, §3) while a host is remembered;
they are never written to plaintext files, never to UserDefaults,
never logged. Do not commit anything secret-bearing (`.gitignore`
covers common forms); do not paste codes/keys into chat, tickets, or
docs. To purge: Forget the host (§3) + the Host rotates the code on
its side.
