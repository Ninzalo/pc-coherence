# Windows Host — Security

## Threat model (MVP)

LAN-only. Threats: unpaired or malicious client on the LAN; sniffing on a
shared segment; malformed/hostile protocol frames.

## Controls

1. **Pairing.** One-time 6-digit code displayed on the Host screen +
   nonce; 3 failed attempts → 60 s lockout; derived key
   `sha256("rwh-pairing-v1|" + code + "|" + host_name)`
   (`core/pairing.cpp:76-84`) held on the Host **in memory only** —
   per-session `session_key_` (`app/SessionAuth.hpp:200`) + the
   in-memory refcounted `PairedKeyStore` (`app/SessionAuth.cpp:586-594`,
   `app/PairedKeyStore.hpp:9-12`: no disk writes of any kind). Pairing
   state is per-process: a host restart clears it (fresh epoch/code).
   No pairing material is ever written to disk; no plaintext secrets in
   logs.
2. **Authorization gates.** Pre-pairing only hello/pairing/catalog/
   heartbeat are accepted (PROTOCOL §6). Power requires pairing +
   explicit power authorization.
3. **Input validation.** Every frame validated per PROTOCOL §5 before
   dispatch; malformed frames dropped and counted; max frame 8 MiB (signaling,
   `kMaxFrameBytes`); media frames capped at 16 MiB (`kMediaMaxPayloadBytes`)
   with a 13-byte header + AES-256-GCM tag check. No frame can carry
   paths/commands/PIDs (schema-level guarantee). A malformed/oversized
   robustness suite (signaling: bad magic/version, oversized length prefix,
   truncated frame, non-object JSON, wrong schema_major, unknown control
   kind, malformed flood; media: bad §9.4 header magic/version, oversize
   payload_len, truncated ciphertext, bad/short GCM tag, broken
   frame_seq) exercises the REAL parse paths and proves each is rejected
   gracefully (no crash, no hang, no DoS; a fresh consumer still recovers
   on a keyframe) — see `tests/signaling_robustness_test.cpp`,
   `tests/media_robustness_test.cpp`, `tests/media_aead_cng_test.cpp`.
4. **Input injection limits.** SendInput only to allow-listed tracked
   windows; UIPI limits documented (no UAC bypass, no secure desktop).
5. **Network exposure.** The Host binds **0.0.0.0 (all interfaces)** on
   TCP 47987 (signaling + control) and TCP 47988 (encrypted media). This
   is a defensible LAN posture (Option A) ONLY because the properties
   below hold together: (a) an unpaired client can do nothing (control
   kinds are gated to `not_paired`), (b) the media channel is
   AES-256-GCM encrypted, (c) the pairing handshake is HMAC-SHA256
   authenticated, (d) malformed/oversized frames are rejected (no DoS).
   On top of that, an in-host **source-IP allow-list (Option C)** closes
   the wide bind: after a client pairs, the Host records its source IP
   (`SourceIpPolicy::addTrusted`) and admits further connections only from
   a trusted (already-paired) source IP or while the pairing window is
   open; a new peer from an untrusted source IP is dropped at accept time
   (no worker, no handshake, counted in `ipRejects()` — no DoS). The
   allow-list is installed ONLY on the production GUI host; tests/selftest
   leave it unset so behavior is byte-identical to pre-RW-H-022.
   **RECOMMENDED firewall** (belt-and-suspenders; the Host never dials
   out): allow inbound TCP 47987+47988 ONLY from private / LAN ranges
   (10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16); default-deny elsewhere.
   Documented command:
   ```
   netsh advfirewall firewall add rule name="RemoteWindows Host" dir=in action=allow protocol=TCP localport=47987,47988 remoteip=10.0.0.0/8,172.16.0.0/12,192.168.0.0/16 program="<host exe path>"
   ```
   The Host logs a structured `host.lan_posture` line at startup stating
   the 0.0.0.0 bind, the pairing-gated control channel, the AES-256-GCM
   media channel, the active source-IP allow-list, and this recommended
   restriction (see `core/source_ip_policy.{hpp,cpp}:lanPostureBanner`).
6. **Power.** Typed SLEEP/SHUTDOWN only; `SE_SHUTDOWN_NAME` checked
   explicitly; no service install, no auto-elevation; no force-close by
   default; no auto-retry.
7. **Secrets.** Nothing secret is committed; the host writes no pairing
   material to disk at all (in-memory only — see control 1), and the
   `.gitignore` keeps the defensive `*.pairing.json` / `pairing/`
   patterns as a backstop; tests use synthetic codes.
8. **Offline.** The Host has NO internet dependency on the start/pair/
   stream path: no DNS, no HTTP/URL fetch, no telemetry, no license or
   update check. It is a pure TCP *server* (`bindAndListen` + `accept`);
   the only `getaddrinfo` is the client-side `TcpSocket::connectTo`, used
   solely for `127.0.0.1` (a numeric IP literal — no DNS) in the
   selftest/probe/tests. It works with the internet disconnected.

## Port map (all LAN-scoped)

| Port | Path | Direction |
|---|---|---|
| 47987 TCP | product runtime: signaling + control (v0.x, plaintext length-prefixed JSON, pairing-gated) | Client → Host |
| 47988 TCP | product runtime: encrypted media (AES-256-GCM, §9) | Client → Host |
| (dev) SSH 22 | development control path to the build runner only — separate from product ports | Mac mini → Windows |

## Known limitation (v0.1.0, honest posture)

The **signaling/control channel (47987) is plaintext** length-prefixed JSON —
the pairing handshake is HMAC-SHA256 *authenticated* (a forged challenge
reply can't be derived without the shared secret) but is NOT encrypted, and
post-pairing control envelopes are NOT authenticated or encrypted. Only the
**media channel (47988) is AES-256-GCM encrypted** (the derived session key
is applied to the media channel only, never to 47987). A sniffing attacker
on the shared segment can therefore read/forge signaling traffic, but cannot
read media, and an unpaired/malicious client cannot act (the pairing gate).
This is the documented v0.1.0 scope: the 0.0.0.0 exposure is closed by the
pairing gate + media encryption + the source-IP allow-list + the recommended
private-range firewall rule; a **TLS upgrade of the signaling channel is the
documented next hardening step** (see `decisions/ADR-0001-transport.md`).
