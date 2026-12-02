import Foundation

// FR-10 / Stage-11 security (task RW-C-014, role C-SEC): the AppKit-free
// model for remembered hosts — the "read on launch / store on successful
// pairing / forget deletes" state over the `KeychainStore` seam, plus
// the reconnect action.
//
// WHAT IS PERSISTED (assessed against the v0.1.0 protocol + the Host's
// `core/pairing.cpp` / `app/SessionAuth.cpp` — see docs/STATUS.md):
// - HOST IDENTITY: `hostName` (from the pairing challenge; 1..64 chars,
//   the protocol bound) + `address` + `port` (the endpoint the user
//   connected to). This is what makes a one-click reconnect offerable
//   (the Client pre-fills the identity and opens the connection).
// - PAIRING MATERIAL: `sessionKeyHex` — the §9.3 media session key
//   (`hex(sha256("rwh-pairing-v1|<code>|<hostName>"))`) derived when the
//   last pairing was accepted (the Client's only pairing-derived secret;
//   the media channel's AES-256-GCM keys derive from it).
//
// HONEST SCOPE (no passwordless claim): the v0.1.0 protocol carries NO
// host-issued long-lived credential — `PairingResult` is
// accepted/error_code/safe_message only — and the Host's per-connection
// `SessionAuth` starts every new signaling connection UNPAIRED and
// re-issues the challenge: pairing ALWAYS requires the FRESH one-time
// 6-digit code (single use, TTL 300 s) shown on the Host. The RW-H-022
// source-IP allow-list admits a previously-paired IP's socket at accept
// time (even after the code window closes) but does NOT waive the code.
// The stored material therefore never goes on the wire in this version:
// it is persisted in the Keychain (never a plaintext file, never
// UserDefaults, never a log) so the Client's pairing secret lives in
// the secure store, and a future host-issued credential (a protocol
// change — CONTRACT request, separate task) has a home. A re-pairing
// refreshes the material (upsert for the same host account).
public struct RememberedHost: Equatable {
    public var hostName: String
    public var address: String
    public var port: Int
    /// The §9.3 session key (64 lowercase-hex chars) of the last
    /// successful pairing, or `nil` for an identity-only entry. Never
    /// logged.
    public var sessionKeyHex: String?
    /// Stable per-host Keychain account (one item per host).
    public var accountID: String {
        RememberedHostsModel.accountID(hostName: hostName,
                                       address: address,
                                       port: port)
    }
}

/// Typed, stable errors for the remembered-hosts model (the UI surfaces
/// them via generic L10n text — machine values never reach the user).
public enum RememberedHostsError: Error, Equatable {
    /// Empty, > 64 chars (the protocol `host_name` bound), or contains
    /// the `|` account separator.
    case invalidHostName
    /// Empty, > 255 chars, or contains the `|` account separator.
    case invalidAddress
    /// Not in 1...65535.
    case invalidPort
    /// Present but not a 64-char lowercase-hex session key.
    case invalidSessionKey
    /// The `KeychainStore` reported a failure.
    case storeFailed
}

/// Remembered-host state over a `KeychainStore` (unit-testable with the
/// in-memory fake; production uses `MacOSKeychainStore`).
public final class RememberedHostsModel {

    /// The outcome of "connect to a remembered host". The HONEST result
    /// is `.connecting` → the Host challenges and the pairing code field
    /// prompts for the FRESH 6-digit code (the stored material never
    /// auto-pairs — see the file header).
    public enum ConnectOutcome: Equatable {
        /// The client began connecting to the stored endpoint. The Host
        /// will challenge; the user must enter the fresh 6-digit code.
        case connecting
        /// No remembered host with that account (it was forgotten).
        case notFound
        /// A session is active (connecting/pairing/paired/rejected/
        /// locked): connecting to another host would tear it down, so
        /// the action refuses — the user Disconnects first.
        case notIdle
        /// No `SignalingClient` was configured (the model is being used
        /// headless / before wiring).
        case noClient
    }

    private let store: KeychainStore
    private let client: SignalingClient?
    private var storedHosts: [RememberedHost]

    public init(store: KeychainStore, client: SignalingClient? = nil) {
        self.store = store
        self.client = client
        self.storedHosts = Self.loadHosts(from: store)
    }

    /// Every remembered host (read on launch from the store), sorted by
    /// account id (deterministic UI order).
    public var hosts: [RememberedHost] { storedHosts }

    public var hasHosts: Bool { !storedHosts.isEmpty }

    public func host(withAccountID id: String) -> RememberedHost? {
        storedHosts.first { $0.accountID == id }
    }

    /// "Remember on successful pairing": store (or refresh) the host's
    /// identity + the last pairing's session key. Returns the stored
    /// host, or `nil` when the input fails validation or the store
    /// rejects the write (nothing is stored, nothing is invented).
    @discardableResult
    public func remember(hostName: String,
                         address: String,
                         port: Int,
                         sessionKeyHex: String?) -> RememberedHost? {
        guard Self.isValidHostName(hostName) else { return nil }
        guard Self.isValidAddress(address) else { return nil }
        guard (1...65535).contains(port) else { return nil }
        if let key = sessionKeyHex, !Self.isValidSessionKeyHex(key) {
            return nil
        }
        let host = RememberedHost(hostName: hostName, address: address,
                                  port: port, sessionKeyHex: sessionKeyHex)
        do {
            try store.store(Self.encode(host),
                            service: store.serviceID,
                            account: host.accountID)
        } catch {
            return nil
        }
        replaceOrAppend(host)
        return host
    }

    /// "Forget a host": deletes the Keychain item (SecItemDelete in the
    /// real store) and drops it from the list. Returns whether an item
    /// existed (an unknown id is an honest `false`, not an error).
    @discardableResult
    public func forget(accountID: String) -> Bool {
        guard storedHosts.contains(where: { $0.accountID == accountID }) else {
            return false
        }
        do {
            try store.delete(service: store.serviceID, account: accountID)
        } catch {
            return false
        }
        storedHosts.removeAll { $0.accountID == accountID }
        return true
    }

    /// "Connect to a remembered host": uses the STORED identity to
    /// initiate the connection (`client.connect(host:port:)`). HONEST:
    /// the stored material does NOT complete the pairing — the Host
    /// challenges and the fresh 6-digit code is still required (see the
    /// file header). The material is carried along for the future
    /// credential flow; it is never sent in this version.
    public func connectToRemembered(accountID: String) -> ConnectOutcome {
        guard let host = host(withAccountID: accountID) else {
            return .notFound
        }
        guard let client else { return .noClient }
        guard client.state == .disconnected else { return .notIdle }
        client.connect(host: host.address, port: host.port)
        return .connecting
    }

    // MARK: Identity + encoding

    /// The per-host Keychain account: `hostName|address:port`. One item
    /// per (host name, endpoint) — the same host reached at a different
    /// address is a different entry (the Client connects to endpoints,
    /// not to abstract hosts). `|` is forbidden in hostName/address
    /// (validation) so the concatenation is collision-free.
    public static func accountID(hostName: String,
                                 address: String,
                                 port: Int) -> String {
        "\(hostName)|\(address):\(port)"
    }

    static func encode(_ host: RememberedHost) -> Data {
        var obj: [String: Any] = [
            "v": 1,
            "hostName": host.hostName,
            "address": host.address,
            "port": host.port,
        ]
        if let key = host.sessionKeyHex {
            obj["sessionKeyHex"] = key
        }
        return try! JSONSerialization.data(withJSONObject: obj,
                                           options: [.sortedKeys])
    }

    /// Decode one stored item; `nil` when the item is not the documented
    /// v1 shape (corrupt/foreign items are skipped honestly — never a
    /// crash, never a phantom host).
    static func decode(_ data: Data) -> RememberedHost? {
        guard let obj = try? JSONSerialization.jsonObject(with: data)
                as? [String: Any],
              obj["v"] as? Int == 1,
              let hostName = obj["hostName"] as? String,
              let address = obj["address"] as? String,
              let port = obj["port"] as? Int
        else { return nil }
        guard Self.isValidHostName(hostName), Self.isValidAddress(address),
              (1...65535).contains(port) else { return nil }
        // Absent `sessionKeyHex` = an identity-only entry (nil is valid).
        let key = obj["sessionKeyHex"] as? String
        if let key, !Self.isValidSessionKeyHex(key) { return nil }
        return RememberedHost(hostName: hostName, address: address,
                              port: port, sessionKeyHex: key)
    }

    static func loadHosts(from store: KeychainStore) -> [RememberedHost] {
        let service = store.serviceID
        let accounts: [String]
        do {
            accounts = try store.accounts(service: service)
        } catch {
            return []
        }
        var loaded: [RememberedHost] = []
        for account in accounts {
            guard let data = try? store.read(service: service, account: account),
                  let host = decode(data),
                  host.accountID == account else {
                continue  // corrupt/foreign/misfiled item: skip honestly
            }
            loaded.append(host)
        }
        return loaded.sorted { $0.accountID < $1.accountID }
    }

    private func replaceOrAppend(_ host: RememberedHost) {
        if let index = storedHosts.firstIndex(where: { $0.accountID == host.accountID }) {
            storedHosts[index] = host
        } else {
            storedHosts.append(host)
            storedHosts.sort { $0.accountID < $1.accountID }
        }
    }

    // MARK: Validation (mirrors the protocol bounds)

    static func isValidHostName(_ hostName: String) -> Bool {
        !hostName.isEmpty && hostName.count <= 64
            && !hostName.contains("|")
    }

    static func isValidAddress(_ address: String) -> Bool {
        !address.isEmpty && address.count <= 255
            && !address.contains("|")
    }

    /// 64 lowercase-hex chars (the §9.3 session key format — the same
    /// rule as `MediaKeys.validateSessionKeyHex`; uppercase rejected).
    static func isValidSessionKeyHex(_ hex: String) -> Bool {
        guard hex.count == 64 else { return false }
        for scalar in hex.unicodeScalars {
            if ("0"..."9").contains(scalar) || ("a"..."f").contains(scalar) {
                continue
            }
            return false
        }
        return true
    }
}
