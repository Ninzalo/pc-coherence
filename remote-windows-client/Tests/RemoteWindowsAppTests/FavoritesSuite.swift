// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

/// HI-BOX-FAV-01 (role C-FOUND): client-local per-host catalog
/// favorites — the URL-injected JSON preference store (temp paths),
/// add/remove/toggle, per-host isolation, corrupt/missing file ⇒
/// empty (never a crash), atomic-replace saves, and the favorites ∩
/// search filter composed with `CatalogLaunchModel.visibleEntries`.
/// The AppKit UI (the "Favorites" checkbox + the per-row star
/// column) is NOT unit-testable here (headless CLT, no display) —
/// the model + filter it drives are.
enum FavoritesSuite {
    /// A unique temp directory per case (created on demand, removed
    /// on scope exit — no cross-case collisions in the temp dir).
    final class TempDir {
        let url: URL
        init() {
            url = FileManager.default.temporaryDirectory
                .appendingPathComponent("FavoritesSuite-\(UUID().uuidString)",
                                       isDirectory: true)
            try? FileManager.default.createDirectory(
                at: url, withIntermediateDirectories: true)
        }
        func file() -> URL {
            url.appendingPathComponent("favorites.json")
        }
        deinit {
            try? FileManager.default.removeItem(at: url)
        }
    }

    /// The real Remembered-Hosts key shape for two hosts (same
    /// `hostName|address:port` format the UI uses).
    static let hostA = "HOST-A|10.0.0.7:47987"
    static let hostB = "HOST-B|10.0.0.8:47987"

    static let cases: [Harness.Case] = [
        .case("missingFileStartsEmpty") {
            let dir = TempDir()
            let store = FavoritesStore(fileURL: dir.file())
            harness.expectEqual(store.favorites(for: hostA), [],
                                "no file ⇒ an honest empty list")
            harness.expect(!store.isFavorite("notepad", for: hostA))
            harness.expectEqual(store.hostKeys, [])
        },
        .case("addRemoveTogglePersistsAcrossReloads") {
            // Write → reload: the state survives a "restart" (a
            // fresh store instance over the same file).
            let dir = TempDir()
            let url = dir.file()
            let first = FavoritesStore(fileURL: url)
            harness.expectEqual(first.toggle("notepad", for: hostA), true,
                                "toggle adds when absent")
            harness.expectEqual(first.toggle("paint", for: hostA), true)
            harness.expectEqual(first.toggle("notepad", for: hostA), false,
                                "toggle removes when present")
            harness.expect(first.isFavorite("paint", for: hostA))
            harness.expect(!first.isFavorite("notepad", for: hostA))
            harness.expectEqual(first.favorites(for: hostA), ["paint"],
                                "the removal keeps the rest")
            let second = FavoritesStore(fileURL: url)
            harness.expectEqual(second.favorites(for: hostA), ["paint"],
                                "reload recovers the persisted state")
            harness.expect(second.isFavorite("paint", for: hostA))
            // Explicit add/remove + idempotence (re-add / re-remove
            // are honest no-ops with the right reported state).
            harness.expectEqual(second.add("calculator", for: hostA), true)
            harness.expectEqual(second.add("calculator", for: hostA), true,
                                "re-adding a favorite reports favorite")
            harness.expectEqual(second.remove("calculator", for: hostA), false)
            harness.expectEqual(second.remove("calculator", for: hostA), false,
                                "re-removing a non-favorite reports not favorite")
            let third = FavoritesStore(fileURL: url)
            harness.expectEqual(third.favorites(for: hostA), ["paint"],
                                "add+remove leaves the file state unchanged")
        },
        .case("perHostIsolation") {
            let dir = TempDir()
            let url = dir.file()
            let store = FavoritesStore(fileURL: url)
            // The same app_id on two hosts (app ids are opaque and
            // host-specific — one id can be a different app per
            // host; the lists must not leak across hosts).
            _ = store.add("notepad", for: hostA)
            harness.expect(store.isFavorite("notepad", for: hostA))
            harness.expect(!store.isFavorite("notepad", for: hostB),
                           "host B has no favorites yet")
            _ = store.add("paint", for: hostB)
            harness.expectEqual(store.favorites(for: hostA), ["notepad"],
                                "host A is untouched by host B's add")
            harness.expectEqual(store.favorites(for: hostB), ["paint"])
            harness.expectEqual(store.toggle("notepad", for: hostB), true,
                                "the same id is independently favoritable per host")
            harness.expectEqual(store.toggle("notepad", for: hostA), false,
                                "unfavorite on host A")
            harness.expect(!store.isFavorite("notepad", for: hostA))
            harness.expect(store.isFavorite("notepad", for: hostB),
                           "host B's favorite for the same id survives")
            // The isolation holds across a reload.
            let reloaded = FavoritesStore(fileURL: url)
            harness.expectEqual(reloaded.favorites(for: hostA), [],
                                "the emptied host loses its key (no empty entries)")
            harness.expectEqual(reloaded.favorites(for: hostB), ["paint", "notepad"],
                                "host B: insertion order (paint first, notepad added by the toggle)")
            harness.expectEqual(reloaded.hostKeys, [hostB])
        },
        .case("corruptOrOddJSONStartsEmpty") {
            let dir = TempDir()
            let url = dir.file()
            // Unparseable garbage.
            try? Data("{ this is not json".utf8).write(to: url)
            let s1 = FavoritesStore(fileURL: url)
            harness.expectEqual(s1.hostKeys, [], "garbage bytes ⇒ empty")
            // Top-level array (not an object).
            try? Data("[\"notepad\"]".utf8).write(to: url)
            let s2 = FavoritesStore(fileURL: url)
            harness.expectEqual(s2.hostKeys, [], "top-level array ⇒ empty")
            // An object whose value is not an array of strings.
            try? Data("{\"HOST-A\": \"notepad\"}".utf8).write(to: url)
            let s3 = FavoritesStore(fileURL: url)
            harness.expectEqual(s3.hostKeys, [], "non-array value ⇒ empty")
            try? Data("{\"HOST-A\": [1, 2]}".utf8).write(to: url)
            let s4 = FavoritesStore(fileURL: url)
            harness.expectEqual(s4.hostKeys, [], "non-string ids ⇒ empty")
            // An empty file is honest too.
            try? Data("".utf8).write(to: url)
            let s5 = FavoritesStore(fileURL: url)
            harness.expectEqual(s5.hostKeys, [], "empty file ⇒ empty")
            // Empty ids are normalized away (they can never match a
            // catalog entry) — the clean part still loads. (The file
            // key is the bare "HOST-A" — this case asserts the DECODE
            // normalization, not the real host-key shape.)
            try? Data("{\"HOST-A\": [\"\", \"notepad\"]}".utf8).write(to: url)
            let s6 = FavoritesStore(fileURL: url)
            harness.expectEqual(s6.favorites(for: "HOST-A"), ["notepad"],
                                "empty ids dropped, the rest loads")
        },
        .case("saveCreatesDirectoryAndLeavesNoTempFile") {
            // The parent directory chain does not exist yet — the
            // production default path shape (…/RemoteWindows/favorites.json).
            let dir = TempDir()
            let url = dir.url
                .appendingPathComponent("RemoteWindows", isDirectory: true)
                .appendingPathComponent("favorites.json")
            let store = FavoritesStore(fileURL: url)
            _ = store.add("notepad", for: hostA)
            let data = try? Data(contentsOf: url)
            harness.expect(data != nil,
                           "the save created the directory chain + file")
            // The atomic replace leaves NO temp file behind.
            let contents = (try? FileManager.default.contentsOfDirectory(
                atPath: url.deletingLastPathComponent().path)) ?? []
            harness.expectEqual(contents, ["favorites.json"],
                                "atomic replace leaves no .tmp behind")
            // Deterministic bytes: an idempotent re-add (no state
            // change, no rewrite) leaves the file byte-identical.
            let bytes1 = try? Data(contentsOf: url)
            _ = store.add("notepad", for: hostA)  // no-op: already a favorite
            let bytes2 = try? Data(contentsOf: url)
            harness.expectEqual(bytes1, bytes2,
                                "no state change ⇒ byte-identical file")
            // …and it decodes back to the same state.
            let reloaded = FavoritesStore(fileURL: url)
            harness.expectEqual(reloaded.favorites(for: hostA), ["notepad"])
        },
        .case("emptyAppIDRejected") {
            let dir = TempDir()
            let store = FavoritesStore(fileURL: dir.file())
            harness.expectEqual(store.add("", for: hostA), false,
                                "empty id: never added")
            harness.expect(!store.isFavorite("", for: hostA))
            harness.expectEqual(store.toggle("", for: hostA), false,
                                "empty id: the toggle stays a no-op")
            harness.expectEqual(store.favorites(for: hostA), [])
        },
        .case("favoritesFilterIntersectSearch") {
            // The filter decision at model level: the Host's catalog
            // (the real-catalog shape) + the search text (the model's
            // existing case-insensitive substring filter) + the
            // favorites set.
            let session = FakeSession.make()
            let model = CatalogLaunchModel(client: session.client)
            model.applyCatalog(AppCatalog(catalogRevision: 1, entries: [
                AppEntry(appID: "notepad", displayName: "Notepad",
                         type: .win32Shortcut),
                AppEntry(appID: "paint", displayName: "Paint",
                         type: .packaged),
                AppEntry(appID: "wordpad", displayName: "WordPad",
                         type: .win32Shortcut),
                AppEntry(appID: "calculator", displayName: "Calculator",
                         type: .packaged, available: false),
            ]))
            // "gone" is a STALE favorite (the Host removed the app) —
            // it must be inert, never an error.
            let favorites: Set<String> = ["notepad", "wordpad", "gone"]
            // No search: favorites ∩ catalog (the model's sorted
            // order preserved: Calculator, Notepad, Paint, WordPad).
            harness.expectEqual(
                FavoritesStore.applyFavoritesFilter(
                    model.visibleEntries, favorites: favorites).map { $0.appID },
                ["notepad", "wordpad"],
                "favorites ∩ catalog, stale id inert")
            // Search "pad" (case-insensitive): Notepad + WordPad
            // match; the intersection keeps both.
            model.searchText = "pad"
            harness.expectEqual(
                FavoritesStore.applyFavoritesFilter(
                    model.visibleEntries, favorites: favorites).map { $0.appID },
                ["notepad", "wordpad"], "favorites ∩ search match")
            // A search that matches no favorite: an honest ∅.
            model.searchText = "paint"
            harness.expectEqual(
                FavoritesStore.applyFavoritesFilter(
                    model.visibleEntries, favorites: favorites), [],
                "favorites ∩ search = ∅ is honest, not an error")
            // Empty favorites set: ∅ (never a crash).
            harness.expectEqual(
                FavoritesStore.applyFavoritesFilter(
                    model.visibleEntries, favorites: []), [])
            model.searchText = ""
        },
        .case("removedFavoriteIsGracefullyInert") {
            // Persisted favorites for a host whose catalog then
            // SHRINKS (the Host removed an entry in a new revision):
            // the filter simply does not show the removed app; the
            // stored list keeps it (it is not a client error to own)
            // and it reappears if the Host serves it again.
            let dir = TempDir()
            let store = FavoritesStore(fileURL: dir.file())
            _ = store.add("notepad", for: hostA)
            _ = store.add("paint", for: hostA)
            _ = store.add("wordpad", for: hostA)
            let session = FakeSession.make()
            let model = CatalogLaunchModel(client: session.client)
            model.applyCatalog(AppCatalog(catalogRevision: 2, entries: [
                AppEntry(appID: "notepad", displayName: "Notepad",
                         type: .win32Shortcut),
                AppEntry(appID: "wordpad", displayName: "WordPad",
                         type: .win32Shortcut),
            ]))
            let visible = FavoritesStore.applyFavoritesFilter(
                model.visibleEntries,
                favorites: Set(store.favorites(for: hostA)))
            harness.expectEqual(visible.map { $0.appID },
                                ["notepad", "wordpad"],
                                "the removed app is simply not shown")
            harness.expectEqual(store.favorites(for: hostA),
                                ["notepad", "paint", "wordpad"],
                                "the stale favorite is still stored (it is inert, not deleted)")
        },
    ]
}
#endif
