import Foundation

/// Client-local per-host application "favorites" (task HI-BOX-FAV-01,
/// role C-FOUND).
///
/// SCOPE: client-local ONLY. Favorites are a per-user convenience over
/// the Host's catalog — an allow-list of opaque, host-specific `app_id`
/// strings. Nothing about favorites touches the wire: the protocol is
/// unchanged (no host awareness, no catalog interaction), and the
/// display names are NEVER persisted (only the `app_id`s — the Host's
/// catalog is the source of truth for names and for whether an id
/// still exists).
///
/// PERSISTENCE: one small JSON file,
/// `~/Library/Application Support/RemoteWindows/favorites.json`,
/// shaped `{ "<hostKey>": ["app-id", ...], ... }`. The host key is the
/// SAME identity the Remembered Hosts feature uses for a host
/// (`RememberedHostsModel.accountID` = `hostName|address:port`) — the
/// same host reached at a different endpoint is a different favorites
/// list, exactly like a different remembered-host entry. The file is
/// NOT session material and carries no secrets (it is a local
/// allow-list of catalog ids).
///
/// ROBUSTNESS: missing file → empty; unreadable/malformed JSON →
/// empty (silent — a corrupted local preference never crashes the
/// Client and never surfaces a spurious error); a favorite whose
/// `app_id` the Host no longer serves is simply never shown (the
/// catalog shrinks; stale favorites are inert, handled by the
/// `applyFavoritesFilter` below, never an error). Writes are
/// atomic-ish: the new content goes to a temp file in the same
/// directory and is then ATOMICALLY REPLACED over the destination
/// (a crash mid-save leaves either the old or the new file — never
/// a torn one).
///
/// AppKit-free and unit-tested (URL-injected initializer; production
/// uses `defaultFileURL`). Main-queue-only in the app (the same
/// convention as the other session models — the AppKit layer calls it
/// from main-queue callbacks only).
public final class FavoritesStore {

    /// The JSON file's default location:
    /// `~/Library/Application Support/RemoteWindows/favorites.json`
    /// (product-name directory, matching the `RemoteWindows` binary /
    /// `com.pc-coherence.remotewindows` bundle family; created on
    /// first save when missing).
    public static var defaultFileURL: URL {
        let base = FileManager.default
            .urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
                .appendingPathComponent("Library/Application Support",
                                       isDirectory: true)
        return base.appendingPathComponent("RemoteWindows", isDirectory: true)
            .appendingPathComponent("favorites.json")
    }

    private let fileURL: URL
    /// hostKey → ordered app_id list (insertion order = the order the
    /// user favorited them; the UI sorts the catalog itself, so the
    /// stored order is only a stable tiebreak).
    private var byHost: [String: [String]] = [:]

    /// Single initializer with the production default file path:
    /// `~/Library/Application Support/RemoteWindows/favorites.json`.
    /// Tests inject a temp `fileURL` (the file is read once at init —
    /// missing/corrupt ⇒ empty).
    public init(fileURL: URL = FavoritesStore.defaultFileURL) {
        self.fileURL = fileURL
        load()
    }

    // MARK: Queries

    /// The favorited app ids for one host, in stored (insertion)
    /// order. Unknown/never-favorited hosts get an honest empty list.
    public func favorites(for hostKey: String) -> [String] {
        byHost[hostKey] ?? []
    }

    public func isFavorite(_ appID: String, for hostKey: String) -> Bool {
        !appID.isEmpty && (byHost[hostKey] ?? []).contains(appID)
    }

    /// Every host with at least one favorite (sorted — the
    /// deterministic surface for tests/diagnostics).
    public var hostKeys: [String] { byHost.keys.sorted() }

    // MARK: Mutation (each successful change is persisted immediately)

    /// Add a favorite (idempotent: re-adding a favorite is a no-op).
    /// Empty app ids are rejected (they can never match a real
    /// catalog entry). Returns the new membership state.
    @discardableResult
    public func add(_ appID: String, for hostKey: String) -> Bool {
        guard !appID.isEmpty else { return false }
        var list = byHost[hostKey] ?? []
        guard !list.contains(appID) else { return true }
        list.append(appID)
        byHost[hostKey] = list
        save()
        return true
    }

    /// Remove a favorite (idempotent: removing a non-favorite is a
    /// no-op). A host left with zero favorites loses its key (no
    /// empty entries in the file / in `hostKeys`). Returns the new
    /// membership state.
    @discardableResult
    public func remove(_ appID: String, for hostKey: String) -> Bool {
        var list = byHost[hostKey] ?? []
        guard let index = list.firstIndex(of: appID) else { return false }
        list.remove(at: index)
        if list.isEmpty {
            byHost[hostKey] = nil
        } else {
            byHost[hostKey] = list
        }
        save()
        return false
    }

    /// The per-row star toggle: add if absent, remove if present.
    /// Returns the NEW membership state (the UI mirrors it on the
    /// row).
    @discardableResult
    public func toggle(_ appID: String, for hostKey: String) -> Bool {
        if isFavorite(appID, for: hostKey) {
            _ = remove(appID, for: hostKey)
            return false
        }
        // The reported state is ADD's (an empty app id is rejected
        // there — the toggle then honestly reports "not favorite").
        return add(appID, for: hostKey)
    }

    // MARK: Filtering (the "favorites ∩ search" decision)

    /// Restrict an ALREADY search-filtered + sorted entry list to the
    /// given favorites. A favorite whose `app_id` is no longer in the
    /// catalog is simply absent from the result — a Host's catalog
    /// may shrink (entries removed between revisions); stale
    /// favorites are inert, never an error. Order-preserving (the
    /// caller sorts; this is a pure filter).
    public static func applyFavoritesFilter(_ entries: [AppEntry],
                                            favorites: Set<String>) -> [AppEntry] {
        guard !favorites.isEmpty else { return [] }
        return entries.filter { favorites.contains($0.appID) }
    }

    // MARK: Persistence

    private func load() {
        byHost = Self.decode(try? Data(contentsOf: fileURL)) ?? [:]
    }

    /// Atomic-ish save: write the temp file (in the SAME directory —
    /// same volume, so the replace is a real atomic rename) and
    /// replace the destination over it. A failure at any step leaves
    /// the previous file intact (the in-memory state stays the
    /// source of truth; the next save retries).
    private func save() {
        guard let data = Self.encode(byHost) else { return }
        let directory = fileURL.deletingLastPathComponent()
        do {
            try FileManager.default.createDirectory(
                at: directory, withIntermediateDirectories: true)
        } catch {
            return  // nowhere to write: keep the in-memory state, no crash
        }
        let temp = directory.appendingPathComponent(
            fileURL.lastPathComponent + ".tmp")
        do {
            try data.write(to: temp, options: .atomic)
            _ = try FileManager.default.replaceItemAt(fileURL, withItemAt: temp)
        } catch {
            try? FileManager.default.removeItem(at: temp)
        }
    }

    /// `{ "<hostKey>": ["app-id", ...], ... }` (sorted keys —
    /// stable bytes for the same state).
    static func encode(_ byHost: [String: [String]]) -> Data? {
        try? JSONSerialization.data(withJSONObject: byHost, options: [.sortedKeys])
    }

    /// Decode the file; `nil` when absent, unreadable, or not the
    /// documented shape (a JSON object whose values are arrays of
    /// strings). Corrupt ⇒ nil ⇒ the store starts empty — never a
    /// crash, never a phantom favorite.
    static func decode(_ data: Data?) -> [String: [String]]? {
        guard let data,
              let obj = try? JSONSerialization.jsonObject(with: data)
                  as? [String: [String]]
        else { return nil }
        // The cast above already rejects any host whose value is not
        // a [String] (corrupt ⇒ the whole file starts empty, the
        // documented behavior). Here we only normalize: drop empty
        // ids (they can never match a catalog entry) and hosts left
        // empty by that filter.
        var clean: [String: [String]] = [:]
        for (hostKey, ids) in obj {
            let kept = ids.filter { !$0.isEmpty }
            if !kept.isEmpty { clean[hostKey] = kept }
        }
        return clean
    }
}
