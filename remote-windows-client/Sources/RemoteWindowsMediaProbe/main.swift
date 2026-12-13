import Foundation
import RemoteWindowsCore

/// RemoteWindowsMediaProbe — headless §9 media decode probe (task
/// RW-C-006, role C-CONNECTION).
///
/// A diagnostic/verification executable: connects to a REAL Windows
/// Host over the LAN, pairs (6-digit code + host name, or a
/// pre-derived session-key hex to skip pairing), receives the §9
/// media channel, decodes H.264 through the SAME production
/// `VideoPipeline` the GUI app uses (decode-only — no NSWindow, no
/// Metal presentation), and prints ONE machine-parseable JSON report
/// with decode counters + timing (decodedFrameCount /
/// droppedFrameCount / decodeErrorCount / first-frame timestamp /
/// observed FPS / jitter / handshake result / duration).
///
/// Modes:
///   real      (default): host [args] → signaling (47987) pairing →
///                        media channel (47988) → decode → report.
///   --loopback: in-process fake media server (the loopback pattern of
///                        the MediaStreamSuite tests) + an embedded
///                        H.264 fixture → proves pairing-key-verified
///                        handshake → frames → decode WITHOUT a real
///                        host (the real LAN E2E is separately
///                        HUMAN-gated on WGC consent).
///
/// SECRET-FREE (content policy): the pairing code / session key are
/// CLI arguments only — never hardcoded, never persisted, never
/// logged. The report contains counters, machine IDs (window IDs),
/// durations, and error reasons only — never keys, nonces, payloads,
/// or pixels.
///
/// Exit codes: 0 = run completed (real: channel opened; loopback:
/// decodedFrameCount > 0); 1 = usage error; 2 = the media channel
/// never opened (pairing failure / connect / handshake failure);
/// 3 = loopback: channel opened but zero frames decoded (proof failed).

private let probeVersion = "0.1.0"

// MARK: - Options

private struct ProbeOptions {
    enum Mode { case real, loopback }
    var mode: Mode = .real
    var host = "127.0.0.1"
    var signalingPort = 47987
    var mediaPort = 47988
    var pairingCode: String?
    var hostName: String?
    var sessionKeyHex: String?
    var windowID: String?
    var duration: TimeInterval = 30
    var pairingTimeout: TimeInterval = 60
}

private func usage() -> String {
    """
    Usage: RemoteWindowsMediaProbe [HOST] [options]

    Connects to a real Windows Host, pairs, receives the §9 media
    channel, decodes H.264 headlessly, and prints a JSON decode report.

    Modes:
      (default)   real host: pair via signaling (47987), decode the
                  media channel (47988)
      --loopback  in-process fake media server + embedded H.264
                  fixture — decode-path proof, no real host needed

    Options:
      HOST                  host IP or name (real mode; default 127.0.0.1)
      --signaling-port N    signaling port (default 47987)
      --media-port N        media port (default 47988)
      --pairing-code DDDDD  6-digit one-time pairing code (real mode);
                            mutually exclusive with --session-key-hex
      --host-name NAME      expected host name (verified against the
                            pairing challenge; informational)
      --session-key-hex H   64-char lowercase-hex session key (§9.3) —
                            skips signaling/pairing entirely
      --window-id ID        pre-register this window id before the
                            channel opens (otherwise the probe waits
                            for the host's window_announce)
      --duration SECONDS    measurement window (default 30)
      --pairing-timeout S   max wait for pairing acceptance (default 60)
      --help                this text

    Exit codes: 0 ok (loopback: decodedFrameCount > 0) · 1 usage ·
    2 channel never opened · 3 loopback: zero frames decoded.
    """
}

private func parseOptions(_ args: [String]) -> ProbeOptions? {
    var opts = ProbeOptions()
    var positional = 0
    var i = 1
    func value(_ flag: String) -> String? {
        guard i + 1 < args.count else { return nil }
        i += 1
        return args[i]
    }
    while i < args.count {
        let arg = args[i]
        switch arg {
        case "--help", "-h":
            print(usage())
            exit(1)
        case "--loopback":
            opts.mode = .loopback
        case "--signaling-port":
            guard let v = value(arg), let n = Int(v), (1...65535).contains(n) else { return nil }
            opts.signalingPort = n
        case "--media-port":
            guard let v = value(arg), let n = Int(v), (1...65535).contains(n) else { return nil }
            opts.mediaPort = n
        case "--pairing-code":
            guard let v = value(arg) else { return nil }
            opts.pairingCode = v
        case "--host-name":
            guard let v = value(arg) else { return nil }
            opts.hostName = v
        case "--session-key-hex":
            guard let v = value(arg) else { return nil }
            opts.sessionKeyHex = v
        case "--window-id":
            guard let v = value(arg), !v.isEmpty else { return nil }
            opts.windowID = v
        case "--duration":
            guard let v = value(arg), let n = Double(v), n > 0 else { return nil }
            opts.duration = n
        case "--pairing-timeout":
            guard let v = value(arg), let n = Double(v), n > 0 else { return nil }
            opts.pairingTimeout = n
        default:
            if arg.hasPrefix("-") {
                return nil   // unknown option
            }
            positional += 1
            guard positional <= 1 else { return nil }
            opts.host = arg
        }
        i += 1
    }
    return opts
}

private func validateOptions(_ opts: ProbeOptions) -> String? {
    switch opts.mode {
    case .loopback:
        if opts.pairingCode != nil || opts.sessionKeyHex != nil {
            return "--loopback derives its key in-process; --pairing-code/--session-key-hex are not allowed in loopback mode"
        }
    case .real:
        let hasCode = opts.pairingCode != nil
        let hasKey = opts.sessionKeyHex != nil
        if hasCode == hasKey {
            return "real mode requires exactly one of --pairing-code (with --host-name recommended) or --session-key-hex"
        }
        if let code = opts.pairingCode,
           !SignalingClient.isValidPairingCodeFormat(code) {
            return "--pairing-code must be exactly 6 digits"
        }
        if let hex = opts.sessionKeyHex {
            do {
                _ = try MediaKeys.rawSessionKey(fromHex: hex)
            } catch {
                return "--session-key-hex must be 64 lowercase-hex chars"
            }
        }
    }
    return nil
}

// MARK: - Frame timing (receive-path timestamps → FPS + jitter)

private final class FrameTiming {
    struct Snapshot {
        var received: Int
        var keyframes: Int
        var firstMs: Double?
        var lastMs: Double?
        var deltasMs: [Double]
    }
    private let lock = NSLock()
    private var received = 0
    private var keyframes = 0
    private var firstMs: Double?
    private var lastMs: Double?
    private var deltasMs: [Double] = []

    func note(receivedAtMs ms: Double, isKeyframe: Bool) {
        lock.lock(); defer { lock.unlock() }
        received += 1
        if isKeyframe { keyframes += 1 }
        if firstMs == nil { firstMs = ms }
        if let last = lastMs { deltasMs.append(ms - last) }
        lastMs = ms
    }

    func snapshot() -> Snapshot {
        lock.lock(); defer { lock.unlock() }
        return Snapshot(received: received, keyframes: keyframes,
                        firstMs: firstMs, lastMs: lastMs,
                        deltasMs: deltasMs)
    }
}

// MARK: - Closed-reason description (machine-readable, content-free)

private func describeClosedReason(_ reason: MediaChannel.ClosedReason?) -> String? {
    guard let reason else { return nil }
    switch reason {
    case .connectFailed(let message):
        return "connectFailed: \(message)"
    case .handshakeRejected:
        return "handshakeRejected"
    case .malformedHandshake(let detail):
        return "malformedHandshake: \(detail)"
    case .connectionClosed(let detail):
        return "connectionClosed: \(detail)"
    case .malformedHeader(let detail):
        return "malformedHeader: \(detail)"
    case .unknownStream(let id):
        return "unknownStream(streamId=\(id))"
    case .authenticationFailed(let id):
        return "authenticationFailed(streamId=\(id))"
    }
}

// MARK: - Shared probe state (touched from the channel/transport queues)

private final class Shared {
    let lock = NSLock()
    var closeReason: String?
    var signalingState: String = "skipped"
}

// MARK: - The probe run

private func run(opts: ProbeOptions) -> Int32 {
    let startWall = Date()
    let pipeline = VideoPipeline()
    // Dedicated background SERIAL decode queue (task FIX-DECODE-OFF-MAIN,
    // P0): mirrors the production AppController fix. VTDecompression
    // DecodeFrame applies synchronous backpressure (7-24 s blocks per
    // frame under the slow AppleAVD HW decoder); feeding on the MAIN
    // thread froze the probe's runloop. SERIAL preserves frame ordering;
    // the probe still pumps the main run loop for its reporting.
    let decodeQueue = DispatchQueue(label: "mediaprobe.video.decode",
                                    qos: .userInitiated)
    let timing = FrameTiming()
    let shared = Shared()

    var streamState: MediaStreamState?
    var sessionKeyHex: String?
    var client: SignalingClient?
    var channel: MediaChannel!
    var server: LoopbackMediaServer?
    var sawOpen = false

    // MARK: wire the frame path (shared by both modes)
    func wireChannel(_ c: MediaChannel) {
        c.onFrame = { frame in
            // Receive-path timestamp (channel queue) — the basis for
            // observed FPS + jitter. Frame payloads are NEVER logged.
            timing.note(receivedAtMs: Date().timeIntervalSince(startWall) * 1000,
                        isKeyframe: frame.isKeyframe)
            // Feed decode on the dedicated background SERIAL queue
            // (NOT the main thread — task FIX-DECODE-OFF-MAIN): VT
            // backpressure blocks the feeding thread, never the run
            // loop the probe reports from.
            decodeQueue.async {
                pipeline.feed(windowID: frame.windowID,
                              payload: frame.payload,
                              isKeyframe: frame.isKeyframe,
                              frameSeq: frame.frameSeq)
            }
        }
        c.onClosed = { reason in
            shared.lock.lock()
            shared.closeReason = describeClosedReason(reason)
            shared.lock.unlock()
        }
    }

    // MARK: real mode: signaling + pairing
    if opts.mode == .real {
        let signalingClient = SignalingClient(
            transport: NWSignalingTransport(),
            config: .init(appVersion: probeVersion))
        client = signalingClient
        signalingClient.onStateChanged = { state in
            shared.lock.lock()
            shared.signalingState = state.rawValue
            shared.lock.unlock()
        }
        // window_announce: register the stream state + the DECODE-ONLY
        // pipeline (nil sink — the probe opens no window).
        signalingClient.onWindowAnnounce = { announce in
            DispatchQueue.main.async {
                guard signalingClient.state == .paired,
                      let state = streamState else { return }
                do {
                    _ = try state.register(windowID: announce.windowID)
                } catch {
                    return   // surface via the report (unknown-stream close)
                }
                pipeline.register(windowID: announce.windowID)
            }
        }
        signalingClient.onWindowRemove = { remove in
            DispatchQueue.main.async {
                streamState?.remove(windowID: remove.windowID)
                pipeline.remove(windowID: remove.windowID)
            }
        }
        signalingClient.connect(host: opts.host, port: opts.signalingPort)

        // Pump the main run loop until pairing settles (bounded).
        var codeSubmitted = false
        let pairingDeadline = Date().addingTimeInterval(opts.pairingTimeout)
        var settled = false
        while Date() < pairingDeadline && !settled {
            RunLoop.main.run(until: Date().addingTimeInterval(0.05))
            let state = signalingClient.state
            if state == .pairing, let code = opts.pairingCode, !codeSubmitted {
                codeSubmitted = signalingClient.submitPairingCode(code)
            }
            switch state {
            case .paired:
                settled = true
            case .rejected, .locked, .disconnected:
                settled = true
            case .connecting, .pairing:
                continue
            }
        }
        shared.lock.lock()
        shared.signalingState = signalingClient.state.rawValue
        shared.lock.unlock()
        guard signalingClient.state == .paired,
              let key = signalingClient.mediaSessionKey else {
            finishAndReport(opts: opts, pipeline: pipeline, timing: timing,
                            shared: shared, sawOpen: false,
                            signalingState: signalingClient.state.rawValue,
                            windowIDs: [], startWall: startWall)
            return 2
        }
        sessionKeyHex = key
    } else {
        // MARK: loopback mode: fixed public test constants (same as the
        // MediaStreamSuite tests) — in-process, ephemeral, never logged.
        let code = "RWH-STREAMTEST"
        let hostName = "LOOPBACK"
        sessionKeyHex = MediaKeys.sessionKey(code: code, hostName: hostName)
    }

    guard let sessionKeyHex,
          let rawSessionKey = try? MediaKeys.rawSessionKey(fromHex: sessionKeyHex)
    else {
        finishAndReport(opts: opts, pipeline: pipeline, timing: timing,
                        shared: shared, sawOpen: false,
                        signalingState: shared.signalingState,
                        windowIDs: [], startWall: startWall)
        return opts.mode == .loopback ? 3 : 2
    }

    // MARK: stream state + channel
    let state = MediaStreamState(sessionKeyHex: sessionKeyHex)
    streamState = state

    if opts.mode == .loopback {
        // The loopback window id (a machine ID — safe to surface).
        let windowID = "loopback-probe-0000-0000-0000-000000000001"
        do {
            _ = try state.register(windowID: windowID)
        } catch {
            // cannot happen: the key above is validated
        }
        pipeline.register(windowID: windowID)   // decode-only (nil sink)

        // Host-side §9.3 derivations (both peers derive from the one
        // session key — the same mirror MediaStreamSuite uses).
        guard let cipher = try? MediaStreamCipher(
            keyData: MediaKeys.mediaKey(sessionKeyHex: sessionKeyHex,
                                        windowID: windowID),
            noncePrefix: MediaKeys.noncePrefix(sessionKeyHex: sessionKeyHex,
                                               windowID: windowID))
        else {
            finishAndReport(opts: opts, pipeline: pipeline, timing: timing,
                            shared: shared, sawOpen: false,
                            signalingState: "skipped", windowIDs: [windowID],
                            startWall: startWall)
            return 3
        }
        // Build the whole fixture stream: §9.4 header + GCM payload per
        // access unit. The fake host seals with its per-connection
        // packet counter (auto-increment, once per packet in order) —
        // exactly like the real host (RW-C-005); header frame_seq here
        // is 0..N-1 with the keyframe flag from the fixture.
        let streamID = MediaFraming.streamID(forWindowID: windowID)
        var streamData = Data()
        for (i, unit) in MediaProbeFixture.accessUnits.enumerated() {
            let payload = Data(unit.payload)
            guard let ct = try? cipher.seal(payload) else { continue }
            let header = MediaHeader(streamId: streamID,
                                     flags: unit.isKeyframe ? MediaFraming.flagKeyframe : 0,
                                     frameSeq: UInt32(i),
                                     payloadLen: UInt32(ct.count))
            streamData.append(header.serialize())
            streamData.append(ct)
        }

        let fakeServer = LoopbackMediaServer(
            mode: .accept(sessionKey: rawSessionKey))
        do {
            try fakeServer.start()
        } catch {
            // Cannot bind loopback: report it, exit 2.
            finishAndReport(opts: opts, pipeline: pipeline, timing: timing,
                            shared: shared, sawOpen: false,
                            signalingState: "skipped", windowIDs: [windowID],
                            startWall: startWall)
            return 2
        }
        server = fakeServer
        fakeServer.onChannelOpen = { conn in
            // Send the stream in two writes (the split lands inside the
            // second packet — exercises incremental reassembly, like
            // the MediaStreamSuite loopback).
            let split = MediaFraming.headerBytes + 40
            if split < streamData.count {
                conn.send(content: streamData.subdata(in: 0..<split),
                          completion: .contentProcessed { _ in
                    conn.send(content: streamData.subdata(in: split..<streamData.count),
                              completion: .contentProcessed { _ in })
                })
            } else {
                conn.send(content: streamData,
                          completion: .contentProcessed { _ in })
            }
            // The connection stays open; the probe's --duration decides
            // the end of the measurement window.
        }
        channel = MediaChannel(host: "127.0.0.1",
                               port: Int(fakeServer.port),
                               sessionKey: rawSessionKey, state: state)
    } else {
        // Real host: an explicitly given window id is registered up
        // front (the host may already be streaming it); otherwise the
        // window_announce handler above registers on arrival.
        if let windowID = opts.windowID {
            do {
                _ = try state.register(windowID: windowID)
            } catch {
                // Surface via the report; frames for it will fail with
                // the typed unknown-stream close.
            }
            pipeline.register(windowID: windowID)
        }
        channel = MediaChannel(host: opts.host,
                               port: opts.mediaPort,
                               sessionKey: rawSessionKey, state: state)
    }
    wireChannel(channel)
    channel.connect()

    // MARK: measurement window (bounded; the main run loop is pumped so
    // the decode callbacks and the signaling heartbeat run)
    let deadline = startWall.addingTimeInterval(opts.duration)
    while Date() < deadline {
        RunLoop.main.run(until: Date().addingTimeInterval(0.05))
        if channel.state == .open { sawOpen = true }
        // A §9.6 failure or a host-initiated close ends the run early —
        // there is no channel left to measure.
        shared.lock.lock()
        let reason = shared.closeReason
        shared.lock.unlock()
        if reason != nil { break }
    }

    let exitCode = finishAndReport(opts: opts, pipeline: pipeline, timing: timing,
                                   shared: shared,
                                   sawOpen: sawOpen,
                                   signalingState: shared.signalingState,
                                   windowIDs: pipeline.metrics().map(\.windowID),
                                   startWall: startWall)

    // Teardown.
    channel.close()
    client?.disconnect()
    server?.stop()
    pipeline.removeAll()
    return exitCode
}

// MARK: - Report

/// Prints the JSON report and returns the process exit code.
/// The session key / pairing code are NEVER included (content policy).
@discardableResult
private func finishAndReport(opts: ProbeOptions,
                             pipeline: VideoPipeline,
                             timing: FrameTiming,
                             shared: Shared,
                             sawOpen: Bool,
                             signalingState: String,
                             windowIDs: [String],
                             startWall: Date) -> Int32 {
    let snapshot = timing.snapshot()
    let metrics = pipeline.metrics()
    let decoded = metrics.reduce(UInt64(0)) { $0 + $1.decodedFrameCount }
    let dropped = metrics.reduce(UInt64(0)) { $0 + $1.droppedFrameCount }
    let errors = metrics.reduce(UInt64(0)) { $0 + $1.decodeErrorCount }

    var observedFps: Double?
    var jitterMs: Double?
    if snapshot.received >= 2,
       let first = snapshot.firstMs, let last = snapshot.lastMs,
       last > first {
        observedFps = Double(snapshot.received - 1) / ((last - first) / 1000)
    }
    if snapshot.deltasMs.count >= 3 {
        let mean = snapshot.deltasMs.reduce(0, +) / Double(snapshot.deltasMs.count)
        let variance = snapshot.deltasMs.reduce(0.0) { $0 + ($1 - mean) * ($1 - mean) }
            / Double(snapshot.deltasMs.count)
        jitterMs = variance.squareRoot()
    }

    let observedSeconds = Date().timeIntervalSince(startWall)
    func opt(_ value: Double?) -> Any {
        guard let value else { return NSNull() }
        return value.rounded(toPlaces: 3)
    }
    var report: [String: Any] = [
        "tool": "RemoteWindowsMediaProbe",
        "version": probeVersion,
        "mode": opts.mode == .loopback ? "loopback" : "real",
        "host": opts.mode == .loopback ? "127.0.0.1" : opts.host,
        "mediaPort": opts.mode == .loopback ? -1 : opts.mediaPort,
        "signalingPort": opts.mode == .loopback ? -1 : opts.signalingPort,
        "signalingState": signalingState,
        "handshakeOpened": sawOpen,
        "channelClosedReason": shared.closeReason as Any? ?? NSNull(),
        "windows": windowIDs.sorted(),
        "receivedFrameCount": snapshot.received,
        "receivedKeyframeCount": snapshot.keyframes,
        "decodedFrameCount": decoded,
        "droppedFrameCount": dropped,
        "decodeErrorCount": errors,
        "firstFrameElapsedMs": opt(snapshot.firstMs),
        "lastFrameElapsedMs": opt(snapshot.lastMs),
        "observedFps": opt(observedFps),
        "frameIntervalJitterMs": opt(jitterMs),
        "durationRequestedSeconds": opts.duration,
        "durationObservedSeconds": observedSeconds.rounded(toPlaces: 3),
    ]
    if opts.mode == .real, let hostName = opts.hostName {
        report["expectedHostName"] = hostName
    }

    do {
        let data = try JSONSerialization.data(
            withJSONObject: report,
            options: [.prettyPrinted, .sortedKeys])
        FileHandle.standardOutput.write(data)
        FileHandle.standardOutput.write(Data([0x0A]))
    } catch {
        // JSONSerialization cannot fail for these scalar values; the
        // fallback keeps stdout a single parseable line.
        print("{\"error\": \"report serialization failed\"}")
    }

    switch opts.mode {
    case .loopback:
        if !sawOpen { return 2 }
        return decoded > 0 ? 0 : 3
    case .real:
        return sawOpen ? 0 : 2
    }
}

// MARK: - Small helpers

private extension Double {
    func rounded(toPlaces places: Int) -> Double {
        let f = pow(10.0, Double(places))
        return (self * f).rounded() / f
    }
}

// MARK: - Entry point

let rawArgs = CommandLine.arguments
setvbuf(stdout, nil, _IONBF, 0)

guard let opts = parseOptions(rawArgs) else {
    FileHandle.standardError.write(Data(("\n" + usage() + "\n").utf8))
    exit(1)
}
if let error = validateOptions(opts) {
    FileHandle.standardError.write(Data(("error: " + error + "\n" + usage() + "\n").utf8))
    exit(1)
}

exit(run(opts: opts))
