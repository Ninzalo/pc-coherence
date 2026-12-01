import Foundation
import Network
import RemoteWindowsCore

/// In-process fake media server for `--loopback` mode (task RW-C-006):
/// the mirror of the loopback fake host used by `MediaStreamSuite`
/// (`Tests/RemoteWindowsAppTests/MediaLoopbackSupport.swift`) — an
/// `NWListener` on an EPHEMERAL 127.0.0.1 port that runs the §9.2
/// handshake (verifying the client's 32-byte session-key MAC against
/// the injected session key) and then hands the open connection to the
/// probe's fixture-stream sender.
///
/// Loopback key material is derived in-process from fixed, public test
/// constants (same as the test suites) — never from the host, never
/// persisted, never logged.
final class LoopbackMediaServer {
    /// §9.2: verify the client's MAC with `sessionKey`, reply 0x01
    /// (accept) or 0x00 (reject).
    enum Mode {
        case accept(sessionKey: Data)
    }

    /// The bound ephemeral port (0 until `start()` succeeds).
    private(set) var port: UInt16 = 0
    /// The 16-byte host nonce the server sends (deterministic bytes —
    /// a machine ID, safe to surface).
    let nonce = Data((0..<16).map { UInt8($0) })
    /// Fired (on the server queue) once the handshake completed with
    /// an accept — the probe injects its frames here.
    var onChannelOpen: ((NWConnection) -> Void)?

    private var listener: NWListener?
    private let mode: Mode
    private let serverQueue = DispatchQueue(label: "mediaprobe.loopback.server")
    private let readySemaphore = DispatchSemaphore(value: 0)
    private var startFailure: Error?

    init(mode: Mode) { self.mode = mode }

    /// Blocks until the listener reaches `.ready` (ephemeral port
    /// known) or fails. The 27.2 Network overlay: `NWListener`'s init
    /// throws, `start(queue:)` takes no completion, and the bound port
    /// is read from `listener.port` once the state is `.ready`.
    func start() throws {
        let listener = try NWListener(using: .tcp, on: .any)
        self.listener = listener
        listener.newConnectionHandler = { [weak self] conn in
            self?.handle(conn)
        }
        listener.stateUpdateHandler = { [weak self] state in
            guard let self else { return }
            switch state {
            case .ready:
                self.port = self.listener?.port?.rawValue ?? 0
                self.readySemaphore.signal()
            case .failed(let error):
                self.startFailure = error
                self.readySemaphore.signal()
            case .setup, .waiting, .cancelled:
                break
            @unknown default:
                break
            }
        }
        listener.start(queue: serverQueue)
        readySemaphore.wait()
        if let startFailure { throw startFailure }
    }

    func stop() { listener?.cancel() }

    private func handle(_ conn: NWConnection) {
        conn.start(queue: serverQueue)
        conn.stateUpdateHandler = { [weak self] state in
            guard let self, case .ready = state else { return }
            self.runHandshake(conn)
        }
    }

    private func runHandshake(_ conn: NWConnection) {
        conn.send(content: nonce, completion: .contentProcessed { [weak self] _ in
            guard let self else { return }
            conn.receive(minimumIncompleteLength: 32, maximumLength: 32) { [weak self] data, _, _, _ in
                guard let self else { return }
                var result: UInt8 = 0x00
                if case .accept(let sessionKey) = self.mode, let data {
                    let expected = MediaChannel.sessionKeyMAC(
                        forHostNonce: self.nonce, sessionKey: sessionKey)
                    result = (data == expected) ? 0x01 : 0x00
                }
                conn.send(content: Data([result]),
                          completion: .contentProcessed { [weak self] _ in
                    if result == 0x01, case .accept = self?.mode {
                        self?.onChannelOpen?(conn)
                    }
                })
            }
        })
    }
}
