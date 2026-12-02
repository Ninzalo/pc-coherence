import Foundation
import Security

// FR-10 / Stage-11 security (task RW-C-014, role C-SEC): the secure-store
// seam for per-host pairing material. The production implementation
// (`MacOSKeychainStore`) backs every item with the macOS Keychain; the
// headless unit tests use an in-memory fake (the real Keychain requires a
// user session and is code-reviewed, NOT test-executed — see
// docs/STATUS.md).
//
// Security invariants (this file is the ONLY persistence path for
// pairing material in the Client):
// - Items are `kSecClassGenericPassword` with
//   `kSecAttrService` = the store's stable service ID and
//   `kSecAttrAccount` = a per-host account id (one item per host).
// - `kSecAttrAccessible = kSecAttrAccessibleWhenUnlockedThisDeviceOnly`:
//   the secret is readable ONLY while THIS device is unlocked. It is
//   NEVER synced to iCloud, NEVER copied to another device, and NEVER
//   readable from a locked/standby state. Deliberately NOT
//   `.afterFirstUnlock` (a pairing secret must not outlive the lock)
//   and NOT any non-`ThisDevice` class (it must never roam).
// - The secret bytes go to the Keychain only: never a plaintext file,
//   never UserDefaults (UserDefaults is not a secure store), never a
//   log (content policy, AGENTS.md rule 9 — no API in this file logs).

/// The secure per-(service, account) store seam.
public protocol KeychainStore {
    /// The stable service identity under which every item of this store
    /// is written (the Keychain's `kSecAttrService`). Callers pass the
    /// store's own ID; the parameter (rather than a hidden constant)
    /// keeps a wrong-service misuse visible at the call site and in
    /// tests.
    var serviceID: String { get }

    /// Write (or replace) the item for `account` under `service`.
    /// The write is atomic from the caller's view: a pre-existing item
    /// is updated in place, never left behind.
    func store(_ data: Data, service: String, account: String) throws

    /// Read the item for `account` under `service`; `nil` when absent.
    func read(service: String, account: String) throws -> Data?

    /// Delete the item for `account` under `service`. Idempotent:
    /// deleting an absent item succeeds.
    func delete(service: String, account: String) throws

    /// Every account currently stored under `service`, sorted (the
    /// "read on launch" enumeration). Empty when the store is empty.
    func accounts(service: String) throws -> [String]
}

/// Keychain-level failures, surfaced without the raw OSStatus value
/// leaking into user-facing text (the code is a stable machine value;
/// the UI never shows it verbatim — L10n generic messages only).
public enum KeychainError: Error, Equatable {
    case storeFailed(OSStatus)
}

/// The production `KeychainStore`: one `kSecClassGenericPassword` item
/// per (service, account) in the user's login Keychain.
///
/// CODE-REVIEWED (not test-executed): the headless unit suite runs on a
/// machine without a user session, so every model-level test uses the
/// in-memory `FakeKeychainStore`. The Security calls below are the
/// standard SecItem* pattern and are verified by review:
/// - `store`: `SecItemAdd` with the accessibility attribute in the add
///   query; on `errSecDuplicateItem` a `SecItemUpdate` of
///   `kSecValueData` (a re-pairing with the same host refreshes the
///   material in place; the accessibility attributes are the ones set
///   at add time and are not weakened by the update).
/// - `read`: `SecItemCopyMatching` with `kSecReturnData` +
///   `kSecMatchLimitOne`; `errSecItemNotFound` → `nil`.
/// - `delete`: `SecItemDelete`; `errSecItemNotFound` → success
///   (idempotent "forget").
/// - `accounts`: `SecItemCopyMatching` with `kSecReturnAttribute` +
///   `kSecMatchLimitAll` + `kSecAttrAccount` (the "read on launch"
///   enumeration).
public struct MacOSKeychainStore: KeychainStore {
    public let serviceID: String

    /// Stable app-wide service ID (one Keychain namespace for the
    /// product; the per-host `account` partitions within it).
    public static let defaultServiceID = "com.pc-coherence.macos-client.pairing"

    /// The accessibility class every item is written with. Exposed so a
    /// model-level test can PIN the real implementation's choice to
    /// `.whenUnlockedThisDeviceOnly` without executing the real
    /// Keychain (headless CI has no user session).
    public static let accessibility: CFString =
        kSecAttrAccessibleWhenUnlockedThisDeviceOnly

    public init(serviceID: String = MacOSKeychainStore.defaultServiceID) {
        self.serviceID = serviceID
    }

    public func store(_ data: Data, service: String, account: String) throws {
        let query = baseQuery(service: service, account: account)
        var addAttributes = query
        addAttributes[kSecAttrAccessible as String] =
            MacOSKeychainStore.accessibility
        addAttributes[kSecValueData as String] = data
        let addStatus = SecItemAdd(addAttributes as CFDictionary, nil)
        if addStatus == errSecDuplicateItem {
            // Item exists: refresh its data (upsert — a re-pairing
            // overwrites the previous material for the same host).
            let status = SecItemUpdate(
                query as CFDictionary,
                [kSecValueData as String: data] as CFDictionary)
            guard status == errSecSuccess else {
                throw KeychainError.storeFailed(status)
            }
        } else {
            guard addStatus == errSecSuccess else {
                throw KeychainError.storeFailed(addStatus)
            }
        }
    }

    public func read(service: String, account: String) throws -> Data? {
        var query = baseQuery(service: service, account: account)
        query[kSecReturnData as String] = kCFBooleanTrue
        query[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: AnyObject?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        guard status == errSecSuccess, let data = result as? Data else {
            throw KeychainError.storeFailed(status)
        }
        return data
    }

    public func delete(service: String, account: String) throws {
        let status = SecItemDelete(baseQuery(service: service, account: account)
                                    as CFDictionary)
        // errSecItemNotFound = already forgotten: success (idempotent).
        guard status == errSecSuccess || status == errSecItemNotFound else {
            throw KeychainError.storeFailed(status)
        }
    }

    public func accounts(service: String) throws -> [String] {
        var query = baseQuery(service: service, account: nil)
        query[kSecReturnAttributes as String] = kCFBooleanTrue
        query[kSecMatchLimit as String] = kSecMatchLimitAll
        var result: AnyObject?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound { return [] }
        guard status == errSecSuccess,
              let items = result as? [[String: AnyObject]] else {
            throw KeychainError.storeFailed(status)
        }
        var found = Set<String>()
        for item in items {
            if let account = item[kSecAttrAccount as String] as? String {
                found.insert(account)
            }
        }
        return Array(found).sorted()
    }

    private func baseQuery(service: String, account: String?) -> [String: Any] {
        var query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
        ]
        if let account {
            query[kSecAttrAccount as String] = account
        }
        return query
    }
}
