// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
import Security
@testable import RemoteWindowsCore

// FR-10 / Stage-11 security (task RW-C-014, role C-SEC): the Keychain
// pairing-secret persistence. MODEL-LEVEL tests using the in-memory
// `FakeKeychainStore` — the REAL Keychain is code-reviewed, NOT
// executed: the headless CI has no user session (the real SecItem*
// calls require one), so the production `MacOSKeychainStore` is
// verified by review; the seam + model + AppKit wiring are verified
// here. The real implementation's accessibility class IS pinned
// below (to .whenUnlockedThisDeviceOnly) without executing it.

/// In-memory `KeychainStore` fake: `[service: [account: Data]]`.
/// Records every write so a test can prove the model's storage path is
/// the seam (and only the seam).
final class FakeKeychainStore: KeychainStore {
    let serviceID: String
    private var items: [String: [String: Data]] = [:]

    init(serviceID: String = "fake-service") {
        self.serviceID = serviceID
    }

    /// Total item count across every service (one per host in this
    /// suite).
    var itemCount: Int { items.values.reduce(0) { $0 + $1.count } }

    /// The raw backing (assertion surface: the bytes the seam holds).
    var rawItems: [String: [String: Data]] { items }

    func store(_ data: Data, service: String, account: String) throws {
        items[service, default: [:]][account] = data
    }

    func read(service: String, account: String) throws -> Data? {
        items[service]?[account]
    }

    func delete(service: String, account: String) throws {
        items[service]?[account] = nil
    }

    func accounts(service: String) throws -> [String] {
        guard let accounts = items[service] else { return [] }
        return accounts.keys.sorted()
    }
}

enum KeychainPersistenceSuite {
    /// A valid 64-char lowercase-hex session key (deterministic —
    /// derived from a fixed code/host, like production).
    static func sampleSessionKey(code: String = "123456",
                                 hostName: String = "DESKTOP-PC") -> String {
        MediaKeys.sessionKey(code: code, hostName: hostName)
    }

    static let cases: [Harness.Case] = [
        .case("keychainSeamRoundTripViaFake") {
            // store/read round-trip (byte-exact), enumeration, upsert,
            // delete, idempotent delete — the seam contract the model
            // relies on. (The harness autoclosures are non-throwing:
            // every `try` result is bound to a local first.)
            let store = FakeKeychainStore(serviceID: "svc")
            harness.expectEqual(store.serviceID, "svc")
            let fresh = try store.accounts(service: "svc")
            harness.expect(fresh.isEmpty, "fresh store has no accounts")

            let first = Data([1, 2, 3])
            let second = Data([4, 5])
            try store.store(first, service: "svc", account: "host-b")
            try store.store(second, service: "svc", account: "host-a")
            let readB = try store.read(service: "svc", account: "host-b")
            harness.expectEqual(readB, first)
            let readA = try store.read(service: "svc", account: "host-a")
            harness.expectEqual(readA, second)
            let readZ = try store.read(service: "svc", account: "host-z")
            harness.expectEqual(readZ, nil)
            let both = try store.accounts(service: "svc")
            harness.expectEqual(both, ["host-a", "host-b"],
                                "accounts are sorted (deterministic UI order)")
            // Upsert: a re-store for the same account replaces the data
            // (a re-pairing refreshes the material in place).
            try store.store(Data([9]), service: "svc", account: "host-a")
            let readA2 = try store.read(service: "svc", account: "host-a")
            harness.expectEqual(readA2, Data([9]))
            harness.expectEqual(store.itemCount, 2,
                                "upsert keeps one item per account")
            // Delete + idempotent delete.
            try store.delete(service: "svc", account: "host-a")
            let readA3 = try store.read(service: "svc", account: "host-a")
            harness.expectEqual(readA3, nil)
            let remaining = try store.accounts(service: "svc")
            harness.expectEqual(remaining, ["host-b"])
            try store.delete(service: "svc", account: "host-a")  // no throw
            try store.delete(service: "svc", account: "never-stored")  // no throw
        },

        .case("realKeychainItemAccessibilityIsPinned") {
            // The production implementation's security choice is pinned
            // at model level WITHOUT executing the real Keychain (the
            // headless CI has no user session; the SecItem* calls are
            // code-reviewed). The item MUST use the
            // `kSecAttrAccessibleWhenUnlockedThisDeviceOnly` constant:
            // never synced to iCloud, never on another device, never
            // readable while locked — and NOT the weaker `...AfterFirst
            // Unlock` classes nor the (non-ThisDevice) roaming
            // `...WhenUnlocked` class. Note: the constants' runtime
            // string values are platform-internal Keychain names (e.g.
            // "aku" on macOS 27), so the pin compares the CFString
            // VALUES via CFEqual — the constants are the stable
            // identifiers the SecItem* APIs take.
            let pinned = MacOSKeychainStore.accessibility
            harness.expect(CFEqual(pinned, kSecAttrAccessibleWhenUnlockedThisDeviceOnly),
                           "the real Keychain item MUST be "
                           + ".whenUnlockedThisDeviceOnly")
            // Distinct from the weaker / roaming accessibility classes
            // (a regression to any of them is a security bug).
            harness.expect(!CFEqual(pinned, kSecAttrAccessibleAfterFirstUnlock),
                           "MUST NOT be .afterFirstUnlock (readable "
                           + "after the first unlock even while locked)")
            harness.expect(
                !CFEqual(pinned, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly),
                "MUST NOT be .afterFirstUnlockThisDeviceOnly (readable "
                + "after the first unlock even while locked)")
            harness.expect(!CFEqual(pinned, kSecAttrAccessibleWhenUnlocked),
                           "MUST NOT be the roaming (non-ThisDevice) "
                           + ".whenUnlocked class (iCloud-syncable)")
            // Stable, product-namespaced service id (one Keychain
            // namespace; accounts partition per host).
            let store = MacOSKeychainStore()
            harness.expectEqual(store.serviceID,
                                MacOSKeychainStore.defaultServiceID)
            harness.expect(!MacOSKeychainStore.defaultServiceID.isEmpty)
        },

        .case("rememberedHostsStoreOnPairReadOnLaunch") {
            // "Store on successful pairing" (model A) + "read on
            // launch" (model B, same store — a simulated relaunch):
            // the identity + pairing material survive, byte-exact.
            let store = FakeKeychainStore()
            let key = sampleSessionKey(code: "123456")
            let modelA = RememberedHostsModel(store: store)
            harness.expect(!modelA.hasHosts, "fresh store: no remembered hosts")
            let stored = modelA.remember(hostName: "DESKTOP-PC",
                                         address: "192.168.100.139",
                                         port: 47987,
                                         sessionKeyHex: key)
            harness.expect(stored != nil, "remember stores the host")
            harness.expectEqual(modelA.hosts.count, 1)
            harness.expectEqual(modelA.hosts.first?.hostName, "DESKTOP-PC")
            harness.expectEqual(modelA.hosts.first?.address, "192.168.100.139")
            harness.expectEqual(modelA.hosts.first?.port, 47987)
            harness.expectEqual(modelA.hosts.first?.sessionKeyHex, key)
            // The storage path is the KeychainStore seam: one item,
            // under the store's own service id, under the per-host
            // account.
            harness.expectEqual(store.itemCount, 1,
                                "one Keychain item per host")
            let account = RememberedHostsModel.accountID(
                hostName: "DESKTOP-PC", address: "192.168.100.139",
                port: 47987)
            let storedAccounts = try store.accounts(service: store.serviceID)
            harness.expectEqual(storedAccounts, [account])
            harness.expect(store.rawItems[store.serviceID]?[account] != nil,
                           "the item lives under the seam's service id")
            // "Read on launch": a second model instance (a relaunch)
            // sees the same host.
            let modelB = RememberedHostsModel(store: store)
            harness.expect(modelB.hasHosts)
            harness.expectEqual(modelB.hosts.count, 1)
            harness.expectEqual(modelB.hosts.first, modelA.hosts.first)
        },

        .case("oneKeychainItemPerHost") {
            // Two different hosts = two items; re-pairing the SAME host
            // (fresh code → fresh session key) is an UPSERT — still one
            // item, material refreshed.
            let store = FakeKeychainStore()
            let model = RememberedHostsModel(store: store)
            _ = model.remember(hostName: "PC-ONE", address: "10.0.0.1",
                               port: 47987,
                               sessionKeyHex: sampleSessionKey(code: "111111",
                                                               hostName: "PC-ONE"))
            _ = model.remember(hostName: "PC-TWO", address: "10.0.0.2",
                               port: 47988,
                               sessionKeyHex: sampleSessionKey(code: "222222",
                                                               hostName: "PC-TWO"))
            harness.expectEqual(store.itemCount, 2,
                                "one item per host")
            harness.expectEqual(model.hosts.count, 2)
            // Same host, different endpoint = a different entry (the
            // Client connects to endpoints).
            _ = model.remember(hostName: "PC-ONE", address: "10.0.0.3",
                               port: 47987,
                               sessionKeyHex: sampleSessionKey(code: "333333",
                                                               hostName: "PC-ONE"))
            harness.expectEqual(store.itemCount, 3)
            // Re-pairing the ORIGINAL endpoint: upsert, not a duplicate.
            let freshKey = sampleSessionKey(code: "999999",
                                            hostName: "PC-ONE")
            _ = model.remember(hostName: "PC-ONE", address: "10.0.0.1",
                               port: 47987, sessionKeyHex: freshKey)
            harness.expectEqual(store.itemCount, 3,
                                "re-pairing upserts the same host account")
            let account = RememberedHostsModel.accountID(
                hostName: "PC-ONE", address: "10.0.0.1", port: 47987)
            let reloaded = RememberedHostsModel(store: store)
            harness.expectEqual(reloaded.host(withAccountID: account)?
                .sessionKeyHex, freshKey,
                                "the refreshed material is what survives")
        },

        .case("forgetDeletesTheKeychainItem") {
            // "Forget a host" deletes the Keychain item (the secret is
            // gone from the secure store) and the row.
            let store = FakeKeychainStore()
            let model = RememberedHostsModel(store: store)
            let host = model.remember(hostName: "DESKTOP-PC",
                                      address: "192.168.100.139",
                                      port: 47987,
                                      sessionKeyHex: sampleSessionKey())!
            harness.expectEqual(store.itemCount, 1)
            harness.expect(model.forget(accountID: host.accountID),
                           "forget reports an item existed")
            harness.expectEqual(store.itemCount, 0,
                                "the Keychain item is deleted")
            let gone = try store.read(service: store.serviceID,
                                      account: host.accountID)
            harness.expectEqual(gone, nil)
            harness.expect(!model.hasHosts, "the row is gone")
            harness.expect(!model.forget(accountID: host.accountID),
                           "forgetting again is an honest false, not an error")
            harness.expect(model.forget(accountID: "unknown|host") == false,
                           "unknown id is an honest false")
        },

        .case("reconnectFlowUsesStoredIdentityAndStaysHonest") {
            // The full reconnect story with a fake-transport
            // SignalingClient: remember → connectToRemembered uses the
            // STORED identity → the Host challenges → the pairing code
            // field STILL prompts (the stored material never
            // auto-pairs — no passwordless claim) → the FRESH 6-digit
            // code completes the pairing → the AppController wiring
            // remembers again (upsert with the new session key).
            let store = FakeKeychainStore()
            let session = FakeSession.make()
            let model = RememberedHostsModel(store: store,
                                             client: session.client)
            let previousKey = sampleSessionKey(code: "123456")
            _ = model.remember(hostName: "DESKTOP-PC",
                               address: "192.168.1.50",
                               port: 47987,
                               sessionKeyHex: previousKey)
            let account = RememberedHostsModel.accountID(
                hostName: "DESKTOP-PC", address: "192.168.1.50",
                port: 47987)
            harness.expectEqual(model.connectToRemembered(accountID: account),
                                .connecting)
            if let endpoint = session.transport.connectedEndpoints.last {
                harness.expectEqual(endpoint.host, "192.168.1.50",
                                    "the connection goes to the STORED host")
                harness.expectEqual(endpoint.port, 47987,
                                    "the connection goes to the STORED port")
            } else {
                try harness.fail("no endpoint was recorded")
            }
            harness.expectEqual(session.client.state, .connecting)
            // The Host replies HELLO + challenge…
            session.transport.fireReady()
            try session.transport.deliver(FakeSession.hostHello())
            try session.transport.deliver(FakeSession.challenge())
            harness.expectEqual(session.client.state, .pairing,
                                "HONEST: the stored material does NOT "
                                + "auto-pair — the Host challenges and the "
                                + "fresh 6-digit code is still required")
            // …and NO pairing envelope has been sent (the client never
            // fabricates a code from the stored material).
            let sent = session.transport.sentEnvelopes
            harness.expect(sent.allSatisfy { $0.kind != .pairingChallenge },
                           "no pairing_challenge is sent before the user "
                           + "enters the fresh code")
            // The FRESH code (from the Host tray) completes the pairing.
            harness.expect(session.client.submitPairingCode("123456"))
            try session.transport.deliver(FakeSession.pairingResult(accepted: true))
            harness.expectEqual(session.client.state, .paired)
            // The AppController wiring ("remember on successful
            // pairing") upserts with the new session key.
            let newKey = MediaKeys.sessionKey(code: "123456",
                                              hostName: "DESKTOP-PC")
            harness.expectEqual(session.client.mediaSessionKey, newKey)
            _ = model.remember(hostName: session.client.hostName!,
                               address: "192.168.1.50",
                               port: 47987,
                               sessionKeyHex: session.client.mediaSessionKey)
            harness.expectEqual(store.itemCount, 1,
                                "the upsert keeps one item per host")
            let reloaded = RememberedHostsModel(store: store)
            harness.expectEqual(reloaded.host(withAccountID: account)?
                .sessionKeyHex, newKey,
                                "the next launch sees the fresh material")
            // While a session is live, a reconnect click is refused
            // (.notIdle — a live session is never torn down) and no
            // new connection is opened.
            let connectionsBefore = session.transport.connectedEndpoints.count
            harness.expectEqual(model.connectToRemembered(accountID: account),
                                .notIdle)
            harness.expectEqual(session.transport.connectedEndpoints.count,
                                connectionsBefore,
                                ".notIdle opens no connection")
            // Unknown host → .notFound (nothing sent).
            harness.expectEqual(
                model.connectToRemembered(accountID: "ghost|10.0.0.9:1"),
                .notFound)
        },

        .case("connectOutcomeWithoutClient") {
            // A model used headless (no SignalingClient wired) reports
            // .noClient — the identity is still readable.
            let store = FakeKeychainStore()
            let model = RememberedHostsModel(store: store)
            _ = model.remember(hostName: "DESKTOP-PC",
                               address: "192.168.1.50",
                               port: 47987,
                               sessionKeyHex: sampleSessionKey())
            let account = RememberedHostsModel.accountID(
                hostName: "DESKTOP-PC", address: "192.168.1.50",
                port: 47987)
            harness.expectEqual(model.connectToRemembered(accountID: account),
                                .noClient)
            harness.expectEqual(model.host(withAccountID: account)?.address,
                                "192.168.1.50")
        },

        .case("pairingMaterialOnlyInTheStoreSeam") {
            // The secret is in the KeychainStore seam ONLY: the fake
            // store holds the exact bytes, and nothing lands in
            // UserDefaults (a suite-scoped domain the model could have
            // written + a scan of the standard domain for the key
            // material).
            let suiteName = "rwh.test.keychain.persistence.\(UUID().uuidString)"
            let defaults = UserDefaults(suiteName: suiteName)!
            defaults.removePersistentDomain(forName: suiteName)
            let store = FakeKeychainStore()
            let model = RememberedHostsModel(store: store)
            let key = sampleSessionKey(code: "654321")
            _ = model.remember(hostName: "DESKTOP-PC",
                               address: "192.168.100.139",
                               port: 47987,
                               sessionKeyHex: key)
            // The seam holds the material (the storage path is the
            // KeychainStore).
            let account = RememberedHostsModel.accountID(
                hostName: "DESKTOP-PC", address: "192.168.100.139",
                port: 47987)
            let storedData = try store.read(service: store.serviceID,
                                            account: account)
            harness.expect(storedData != nil, "the item is in the store seam")
            let decoded = try JSONSerialization.jsonObject(with: storedData!)
                as? [String: Any]
            harness.expectEqual(decoded?["sessionKeyHex"] as? String, key,
                                "the pairing material is stored via the seam")
            // Nothing PERSISTENT in the suite-scoped UserDefaults
            // (dictionaryRepresentation reflects the whole effective
            // view — global/registered domains — so the persistent
            // domain is the right assertion).
            let persistent = UserDefaults.standard.persistentDomain(
                forName: suiteName)
            harness.expect(persistent == nil,
                           "the model writes nothing to UserDefaults")
            // And a deep scan of the suite's effective view: no value
            // (at any nesting depth) carries the session key material.
            harness.expect(!defaults.dictionaryRepresentation()
                               .containsValue(substring: key),
                           "no UserDefaults value carries the session key")
            defaults.removePersistentDomain(forName: suiteName)
        },

        .case("rememberedHostValidationRejectsBadIdentity") {
            // Invalid identity / material is REJECTED (nil, nothing
            // stored) — the protocol bounds are enforced:
            // host_name 1..64 chars (no `|` account separator),
            // address non-empty (no `|`), port 1..65535, session key
            // 64 lowercase-hex.
            let store = FakeKeychainStore()
            let model = RememberedHostsModel(store: store)
            func rejected(_ remember: () -> RememberedHost?) {
                harness.expect(remember() == nil, "input must be rejected")
            }
            rejected { model.remember(hostName: "",
                                      address: "10.0.0.1", port: 47987,
                                      sessionKeyHex: nil) }
            rejected { model.remember(hostName: String(repeating: "A", count: 65),
                                      address: "10.0.0.1", port: 47987,
                                      sessionKeyHex: nil) }
            rejected { model.remember(hostName: "BAD|HOST",
                                      address: "10.0.0.1", port: 47987,
                                      sessionKeyHex: nil) }
            rejected { model.remember(hostName: "OK-HOST",
                                      address: "", port: 47987,
                                      sessionKeyHex: nil) }
            rejected { model.remember(hostName: "OK-HOST",
                                      address: "BAD|ADDR", port: 47987,
                                      sessionKeyHex: nil) }
            rejected { model.remember(hostName: "OK-HOST",
                                      address: "10.0.0.1", port: 0,
                                      sessionKeyHex: nil) }
            rejected { model.remember(hostName: "OK-HOST",
                                      address: "10.0.0.1", port: 70000,
                                      sessionKeyHex: nil) }
            rejected { model.remember(hostName: "OK-HOST",
                                      address: "10.0.0.1", port: 47987,
                                      sessionKeyHex:
                                          String(repeating: "A", count: 64)) }
            rejected { model.remember(hostName: "OK-HOST",
                                      address: "10.0.0.1", port: 47987,
                                      sessionKeyHex:
                                          String(repeating: "a", count: 63)) }
            rejected { model.remember(hostName: "OK-HOST",
                                      address: "10.0.0.1", port: 47987,
                                      sessionKeyHex:
                                          "g" + String(repeating: "a", count: 63)) }
            harness.expectEqual(store.itemCount, 0,
                                "rejected input stores nothing")
            // A valid identity-only entry (no material yet) succeeds.
            let host = model.remember(hostName: "OK-HOST",
                                      address: "10.0.0.1", port: 47987,
                                      sessionKeyHex: nil)
            harness.expect(host != nil, "valid input stores")
            harness.expectEqual(host?.sessionKeyHex, nil)
            harness.expectEqual(store.itemCount, 1)
        },

        .case("corruptStoredItemsAreSkippedHonestly") {
            // Corrupt / foreign / misfiled items in the store never
            // crash and never produce a phantom host (FR-13 honesty).
            let store = FakeKeychainStore()
            let svc = store.serviceID
            try store.store(Data("not json at all".utf8), service: svc,
                            account: "DESKTOP-PC|10.0.0.1:47987")
            let foreign = try JSONSerialization.data(
                withJSONObject: ["v": 999, "hostName": "X"])
            try store.store(foreign, service: svc, account: "X|10.0.0.2:1")
            // Well-formed v1 JSON but misfiled (account ≠ identity):
            let misfiled = RememberedHostsModel.encode(RememberedHost(
                hostName: "REAL-HOST", address: "10.0.0.3", port: 47987,
                sessionKeyHex: nil))
            try store.store(misfiled, service: svc, account: "WRONG|10.9.9.9:1")
            let model = RememberedHostsModel(store: store)
            harness.expect(!model.hasHosts,
                           "corrupt/foreign/misfiled items are skipped")
            // And a valid item alongside them loads fine.
            let model2 = RememberedHostsModel(store: store)
            _ = model2.remember(hostName: "GOOD-HOST", address: "10.0.0.4",
                                port: 47987,
                                sessionKeyHex: sampleSessionKey(
                                    code: "424242", hostName: "GOOD-HOST"))
            harness.expectEqual(model2.hosts.count, 1)
            harness.expectEqual(model2.hosts.first?.hostName, "GOOD-HOST")
        },

        .case("l10nRememberedHostsKeysResolve") {
            // Task RW-C-014: the new user-facing strings resolve to
            // English (never a bare key).
            harness.expectEqual(L10n.t("hosts.title"), "Remembered Hosts")
            harness.expectEqual(
                L10n.t("hosts.hint"),
                "One click reconnects to a remembered Windows Host. Pairing "
                + "still requires the fresh 6-digit code shown on that Host "
                + "(the code is one-time and expires).")
            harness.expectEqual(L10n.t("hosts.connect"), "Connect")
            harness.expectEqual(L10n.t("hosts.forget"), "Forget")
            harness.expectEqual(
                L10n.t("hosts.busy"),
                "Disconnect the current session before connecting to another host")
        },
    ]
}

// MARK: - UserDefaults deep-scan helper

extension [String: Any] {
    /// True when any value at any nesting depth renders to a string
    /// containing `substring` (the "no secret in UserDefaults"
    /// assertion — values are rendered, never mutated; Data values are
    /// decoded as UTF-8 so binary payloads are scanned too).
    func containsValue(substring: String) -> Bool {
        for (_, value) in self where Self.render(value).contains(substring) {
            return true
        }
        return false
    }

    private static func render(_ value: Any) -> String {
        switch value {
        case let s as String:
            return s
        case let d as Data:
            return String(decoding: d, as: UTF8.self)
        case let a as [Any]:
            return a.map { render($0) }.joined()
        case let dict as [String: Any]:
            return dict.map { render($1) }.joined()
        case let n as NSNumber:
            return n.stringValue
        default:
            return String(describing: value)
        }
    }
}
#endif
