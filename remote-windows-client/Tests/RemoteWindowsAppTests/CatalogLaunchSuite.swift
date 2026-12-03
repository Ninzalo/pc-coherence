// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

/// RW-C-002 (C-CATALOG): the launch lifecycle over the wire —
/// `launch_app` (paired-only, fresh request_id, no retry), `launch_result`
/// and `app_status` callbacks, and `app_catalog_changed` re-request
/// handling — driven through the same fake-transport pattern as
/// SignalingClientSuite. The AppKit catalog UI reads these decoded
/// payloads via `onLaunchResult`/`onAppStatus` on the main queue; the
/// UI itself is smoke-tested (tools/launch_smoke_test.sh) and
/// code-review-verified (no display in this environment).
enum CatalogLaunchSuite {
    static let testAppID = "notepad"
    /// 36-char host application_session_id shape (RW-H-008).
    static let sessionID = "a1b2c3d4e5f64a7b8c9d0e1f2a3b4c5d"

    static func launchResult(_ state: RWLaunchState,
                             appID: String = testAppID,
                             errorCode: String = "",
                             safeMessage: String = "",
                             sessionID: String? = nil) -> Envelope {
        Envelope(kind: .launchResult, requestID: 1,
                 payload: .launchResult(LaunchResult(
                     appID: appID, state: state, errorCode: errorCode,
                     safeMessage: safeMessage,
                     applicationSessionID: sessionID)))
    }

    static func appStatus(_ state: RWAppRunState,
                          appID: String = testAppID,
                          sessionID: String = "") -> Envelope {
        Envelope(kind: .appStatus,
                 payload: .appStatus(AppStatus(
                     appID: appID, state: state,
                     applicationSessionID: sessionID)))
    }

    /// Paired session with a two-entry catalog (one available, one not) —
    /// the real-catalog shape the host serves since RW-H-008.
    static func pairedWithCatalog() throws -> FakeSession {
        let s = FakeSession.make()
        try s.driveToPairing()
        harness.expect(s.client.submitPairingCode(FakeSession.testCode))
        try s.transport.deliver(FakeSession.pairingResult(accepted: true))
        harness.expectEqual(s.client.state, SignalingState.paired)
        try s.transport.deliver(Envelope(
            kind: .appCatalog, requestID: 1,
            payload: .appCatalog(AppCatalog(catalogRevision: 1, entries: [
                AppEntry(appID: "notepad", displayName: "Notepad",
                         type: .win32Shortcut),
                AppEntry(appID: "paint", displayName: "Paint",
                         type: .packaged, available: false),
            ]))))
        harness.expectEqual(s.client.catalog?.entries.count, 2)
        return s
    }

    /// Paired session whose Host HELLO does NOT advertise `launch`
    /// (the capability-honesty counterparty — the real host has
    /// advertised it since RW-H-019, but the client must gate on what
    /// the HELLO actually says).
    static func pairedWithoutLaunchCapability() throws -> FakeSession {
        let s = FakeSession.make()
        s.client.connect(host: "10.0.0.7", port: 47987)
        s.transport.fireReady()
        try s.transport.deliver(Envelope(kind: .hello, payload: .hello(Hello(
            productName: "windows-host",
            appVersion: "0.1.0",
            capabilities: [.appCatalog, .multiWindow, .input, .resize,
                           .power, .auxiliaryWindows]))))
        try s.transport.deliver(FakeSession.challenge())
        harness.expect(s.client.submitPairingCode(FakeSession.testCode))
        try s.transport.deliver(FakeSession.pairingResult(accepted: true))
        harness.expectEqual(s.client.state, SignalingState.paired)
        // The post-pairing catalog request (the client always asks; the
        // catalog story is RW-C-002) is answered with the two entries.
        try s.transport.deliver(Envelope(
            kind: .appCatalog, requestID: 1,
            payload: .appCatalog(AppCatalog(catalogRevision: 1, entries: [
                AppEntry(appID: "notepad", displayName: "Notepad",
                         type: .win32Shortcut),
                AppEntry(appID: "paint", displayName: "Paint",
                         type: .packaged, available: false),
            ]))))
        harness.expectEqual(s.client.catalog?.entries.count, 2)
        return s
    }

    /// The model wired the way the AppKit layer wires it (task
    /// RW-C-013): the received catalog is applied via `applyCatalog`,
    /// and the host's typed `launch_result` is routed to
    /// `applyLaunchResult`.
    static func wiredModel(_ s: FakeSession) -> CatalogLaunchModel {
        let model = CatalogLaunchModel(client: s.client)
        model.applyCatalog(s.client.catalog!)
        s.client.onLaunchResult = { model.applyLaunchResult($0) }
        return model
    }

    static let cases: [Harness.Case] = [
        .case("launchAppWhilePairedSendsOneLaunchAppEnvelope") {
            let s = try Self.pairedWithCatalog()
            let before = s.transport.sendCount
            harness.expect(s.client.launchApp(appID: Self.testAppID),
                           "launchApp must succeed while paired")
            harness.expectEqual(s.transport.sendCount, before + 1,
                                "exactly one launch_app per click (no retry)")
            let envelope = s.transport.sentEnvelopes.last
            harness.expectEqual(envelope?.kind, RWKind.launchApp)
            harness.expect(envelope?.requestID != nil,
                           "launch_app carries a fresh request_id")
            if case .launchApp(let m)? = envelope?.payload {
                harness.expectEqual(m.appID, Self.testAppID,
                                    "launch_app carries the app_id only — never paths")
            } else {
                try harness.fail("expected the launch_app payload")
            }
            // A second click is a second, distinct request (fresh id each).
            let firstID = envelope?.requestID
            harness.expect(s.client.launchApp(appID: Self.testAppID))
            let second = s.transport.sentEnvelopes.last
            harness.expectEqual(second?.kind, RWKind.launchApp)
            harness.expect(second?.requestID != firstID,
                           "each launch_app gets a fresh request_id")
        },
        .case("launchAppOutsidePairedSendsNothing") {
            let s = FakeSession.make()
            // disconnected
            harness.expect(!s.client.launchApp(appID: Self.testAppID))
            harness.expectEqual(s.transport.sendCount, 0)
            // connecting (transport ready, HELLO sent)
            s.client.connect(host: "10.0.0.7", port: 47987)
            s.transport.fireReady()
            harness.expect(!s.client.launchApp(appID: Self.testAppID))
            harness.expectEqual(s.transport.sendCount, 1, "only the HELLO")
            // pairing
            try s.transport.deliver(FakeSession.hostHello())
            try s.transport.deliver(FakeSession.challenge())
            harness.expectEqual(s.client.state, SignalingState.pairing)
            harness.expect(!s.client.launchApp(appID: Self.testAppID))
            harness.expectEqual(s.transport.sendCount, 1,
                                "nothing sent while pairing")
        },
        .case("launchResultStartedFiresCallbackWithDecodedPayload") {
            let s = try Self.pairedWithCatalog()
            var results: [LaunchResult] = []
            s.client.onLaunchResult = { results.append($0) }
            try s.transport.deliver(Self.launchResult(
                .started, sessionID: Self.sessionID))
            harness.expectEqual(results.count, 1, "onLaunchResult fired once")
            harness.expectEqual(results.first?.appID, Self.testAppID)
            harness.expectEqual(results.first?.state, RWLaunchState.started)
            harness.expectEqual(results.first?.applicationSessionID, Self.sessionID)
            harness.expectEqual(s.client.droppedMessageCount, 0)
        },
        .case("launchResultFailedUnknownAppIdSurfacesErrorCode") {
            let s = try Self.pairedWithCatalog()
            var results: [LaunchResult] = []
            s.client.onLaunchResult = { results.append($0) }
            try s.transport.deliver(Self.launchResult(
                .failed, errorCode: "unknown_app_id",
                safeMessage: "Unknown application"))
            harness.expectEqual(results.count, 1)
            harness.expectEqual(results.first?.state, RWLaunchState.failed)
            harness.expectEqual(results.first?.errorCode, "unknown_app_id")
            harness.expectEqual(results.first?.safeMessage, "Unknown application")
        },
        .case("launchResultWhileUnpairedIsNotSurfaced") {
            let s = FakeSession.make()
            var results: [LaunchResult] = []
            s.client.onLaunchResult = { results.append($0) }
            s.transport.deliverRaw(try Framing.encode(
                try ProtocolCodec.encode(Self.launchResult(
                    .started, sessionID: Self.sessionID))))
            harness.expectEqual(results.count, 0,
                                "no launch events while unpaired")
            harness.expectEqual(s.client.droppedMessageCount, 0,
                                "a well-formed envelope is not a decode drop")
        },
        .case("appStatusRunningAndClosedFireCallback") {
            let s = try Self.pairedWithCatalog()
            var statuses: [AppStatus] = []
            s.client.onAppStatus = { statuses.append($0) }
            try s.transport.deliver(Self.appStatus(
                .running, sessionID: Self.sessionID))
            try s.transport.deliver(Self.appStatus(.closed))
            harness.expectEqual(statuses.count, 2, "both statuses surfaced")
            harness.expectEqual(statuses.first?.state, RWAppRunState.running)
            harness.expectEqual(statuses.first?.applicationSessionID, Self.sessionID)
            harness.expectEqual(statuses.last?.state, RWAppRunState.closed)
        },
        .case("appCatalogChangedWhilePairedReRequestsCatalogNonForced") {
            let s = try Self.pairedWithCatalog()
            let before = s.transport.sendCount
            try s.transport.deliver(Envelope(
                kind: .appCatalogChanged,
                payload: .appCatalogChanged(AppCatalogChanged(catalogRevision: 2))))
            harness.expectEqual(s.transport.sendCount, before + 1,
                                "one app_catalog_request per change notice")
            let envelope = s.transport.sentEnvelopes.last
            harness.expectEqual(envelope?.kind, RWKind.appCatalogRequest)
            harness.expect(envelope?.requestID != nil,
                           "the re-request carries a fresh request_id")
            if case .appCatalogRequest(let m)? = envelope?.payload {
                harness.expect(!m.forceRescan,
                               "re-request is non-forced: the host already knows")
            } else {
                try harness.fail("expected the app_catalog_request payload")
            }
            // The fresh snapshot then refills the client catalog.
            try s.transport.deliver(Envelope(
                kind: .appCatalog, requestID: envelope?.requestID,
                payload: .appCatalog(AppCatalog(catalogRevision: 2, entries: [
                    AppEntry(appID: "notepad", displayName: "Notepad",
                             type: .win32Shortcut),
                    AppEntry(appID: "calc", displayName: "Calculator",
                             type: .packaged),
                ]))))
            harness.expectEqual(s.client.catalog?.catalogRevision, UInt32(2))
            harness.expectEqual(s.client.catalog?.entries.count, 2)
        },
        .case("appCatalogChangedWhileUnpairedSendsNothing") {
            let s = FakeSession.make()
            s.transport.deliverRaw(try Framing.encode(
                try ProtocolCodec.encode(Envelope(
                    kind: .appCatalogChanged,
                    payload: .appCatalogChanged(AppCatalogChanged(catalogRevision: 1))))))
            harness.expectEqual(s.transport.sendCount, 0,
                                "no catalog re-request while unpaired")
            harness.expectEqual(s.client.droppedMessageCount, 0)
        },

        // MARK: - FR-09 model tests (task RW-C-013: catalog display +
        // launch-by-app_id with the paired + capability gates)

        .case("catalogStoredDisplayedSortedAndClearedOnTeardown") {
            let s = try Self.pairedWithCatalog()
            let model = CatalogLaunchModel(client: s.client)
            // The AppKit layer applies the received catalog (onCatalog
            // → applyCatalog) — the model stores it wholesale.
            model.applyCatalog(s.client.catalog!)
            harness.expectEqual(model.entries.count, 2,
                                "the catalog is stored (paired session)")
            harness.expectEqual(model.catalogRevision, UInt32(1))
            // Display: the host's app names, sorted (localized compare),
            // rendered as data — never L10n keys.
            harness.expectEqual(model.visibleEntries.map { $0.displayName },
                                ["Notepad", "Paint"])
            // Teardown (the AppKit disconnect path calls reset): no
            // stale catalog or launch state survives the socket dying.
            model.beginLaunch(appID: "notepad")
            s.client.disconnect()
            model.reset()
            harness.expectEqual(model.entries.count, 0,
                                "teardown clears the catalog")
            harness.expectEqual(model.catalogRevision, UInt32(0))
            harness.expectEqual(model.launchState(for: "notepad"),
                                CatalogLaunchPhase.idle,
                                "teardown clears the launch state")
            // Re-pairing: the fresh catalog replaces the store
            // wholesale (no stale entries from the old session).
            s.client.connect(host: "192.168.1.50", port: 47987)
            s.transport.fireReady()
            try s.transport.deliver(FakeSession.hostHello())
            try s.transport.deliver(FakeSession.challenge())
            harness.expect(s.client.submitPairingCode(FakeSession.testCode))
            try s.transport.deliver(FakeSession.pairingResult(accepted: true))
            try s.transport.deliver(Envelope(
                kind: .appCatalog, requestID: 1,
                payload: .appCatalog(AppCatalog(catalogRevision: 2, entries: [
                    AppEntry(appID: "explorer", displayName: "File Explorer",
                             type: .win32Shortcut),
                ]))))
            model.applyCatalog(s.client.catalog!)
            harness.expectEqual(model.visibleEntries.map { $0.displayName },
                                ["File Explorer"],
                                "re-pairing shows the fresh catalog only")
            harness.expectEqual(model.catalogRevision, UInt32(2))
        },
        .case("launchGatedWithoutLaunchCapabilitySendsNothing") {
            let s = try Self.pairedWithoutLaunchCapability()
            let model = Self.wiredModel(s)
            // The capability gate reads the Host's HELLO: no `launch`
            // ⇒ the control is disabled (the same gate shape as the
            // RW-C-011 RESIZE affordance).
            harness.expect(!model.launchControlsEnabled,
                           "paired + a HELLO without `launch` ⇒ gated")
            let before = s.transport.sendCount
            harness.expectEqual(model.launch(appID: "notepad"),
                                CatalogLaunchModel.LaunchOutcome.gated)
            harness.expectEqual(s.transport.sendCount, before,
                                "capability gate: NO launch_app is ever sent")
            harness.expectEqual(model.launchState(for: "notepad"),
                                CatalogLaunchPhase.idle,
                                "a gated launch never enters `launching`")
        },
        .case("launchGatedWhileUnpairedSendsNothing") {
            let s = FakeSession.make()
            let model = CatalogLaunchModel(client: s.client)
            harness.expect(!model.launchControlsEnabled,
                           "disconnected ⇒ the launch control is disabled")
            // disconnected: no packet.
            harness.expectEqual(model.launch(appID: "notepad"),
                                CatalogLaunchModel.LaunchOutcome.gated)
            harness.expectEqual(s.transport.sendCount, 0)
            // connecting (the HELLO only) and pairing: still gated,
            // nothing beyond the handshake is sent.
            s.client.connect(host: "10.0.0.7", port: 47987)
            s.transport.fireReady()
            harness.expectEqual(model.launch(appID: "notepad"),
                                CatalogLaunchModel.LaunchOutcome.gated)
            try s.transport.deliver(FakeSession.hostHello())
            try s.transport.deliver(FakeSession.challenge())
            harness.expectEqual(s.client.state, SignalingState.pairing)
            harness.expect(!model.launchControlsEnabled,
                           "pairing ⇒ the launch control is disabled")
            let before = s.transport.sendCount
            harness.expectEqual(model.launch(appID: "notepad"),
                                CatalogLaunchModel.LaunchOutcome.gated)
            harness.expectEqual(s.transport.sendCount, before,
                                "unpaired: NO launch_app is ever sent")
        },
        .case("launchWhilePairedWithCapabilitySendsOneLaunchApp") {
            let s = try Self.pairedWithCatalog()
            let model = Self.wiredModel(s)
            harness.expect(model.launchControlsEnabled,
                           "paired + the Host advertised `launch` ⇒ enabled")
            let before = s.transport.sendCount
            harness.expectEqual(model.launch(appID: "notepad"),
                                CatalogLaunchModel.LaunchOutcome.sent)
            harness.expectEqual(s.transport.sendCount, before + 1,
                                "exactly one launch_app per click")
            let envelope = s.transport.sentEnvelopes.last
            harness.expectEqual(envelope?.kind, RWKind.launchApp)
            harness.expect(envelope?.requestID != nil,
                           "launch_app carries a fresh request_id")
            if case .launchApp(let m)? = envelope?.payload {
                harness.expectEqual(m.appID, Self.testAppID,
                                    "launch_app carries the app_id only")
            } else {
                try harness.fail("expected the launch_app payload")
            }
            // The client-side phase is `launching` until the host says
            // more (accepted/starting keep it; started confirms it).
            harness.expectEqual(model.launchState(for: Self.testAppID),
                                CatalogLaunchPhase.launching)
        },
        .case("launchUnknownOrUnavailableEntrySendsNothing") {
            let s = try Self.pairedWithCatalog()
            let model = Self.wiredModel(s)
            let before = s.transport.sendCount
            // Not in the catalog at all (the allow-list gate is the
            // host's too: it would answer unknown_app_id — but the
            // client never sends for an unknown id).
            harness.expectEqual(model.launch(appID: "app-nope"),
                                CatalogLaunchModel.LaunchOutcome.unavailable)
            harness.expectEqual(model.launch(appID: ""),
                                CatalogLaunchModel.LaunchOutcome.unavailable)
            // In the catalog but the Host marked it unavailable.
            harness.expectEqual(model.launch(appID: "paint"),
                                CatalogLaunchModel.LaunchOutcome.unavailable)
            harness.expectEqual(s.transport.sendCount, before,
                                "unknown/unavailable: NO launch_app is sent")
            harness.expectEqual(model.launchState(for: Self.testAppID),
                                CatalogLaunchPhase.idle)
        },
        .case("launchResultStartedUpdatesPhaseOnlyNoWindowNoResend") {
            let s = try Self.pairedWithCatalog()
            let model = Self.wiredModel(s)
            harness.expectEqual(model.launch(appID: Self.testAppID),
                                CatalogLaunchModel.LaunchOutcome.sent)
            let before = s.transport.sendCount
            try s.transport.deliver(Self.launchResult(
                .started, sessionID: Self.sessionID))
            // Success: the phase records the host's `started` + the
            // application session id…
            harness.expectEqual(model.launchState(for: Self.testAppID),
                                CatalogLaunchPhase.started(sessionID: Self.sessionID))
            // …and the model does NOTHING else: it creates, tracks, and
            // touches NO window (one writer — the Host's window_announce /
            // window_update drive the existing presentation path, the
            // same discipline as resize/full-screen, RW-C-011) and it
            // resends NOTHING (one request → one result).
            harness.expectEqual(s.transport.sendCount, before,
                                "a launch result triggers no resend")
            harness.expectEqual(model.entries.count, 2,
                                "a launch result does not mutate the catalog")
        },
        .case("launchResultFailedKeepsVerbatimMessageAndNoAutoRetry") {
            let s = try Self.pairedWithCatalog()
            let model = Self.wiredModel(s)
            harness.expectEqual(model.launch(appID: Self.testAppID),
                                CatalogLaunchModel.LaunchOutcome.sent)
            let afterFirst = s.transport.sendCount
            try s.transport.deliver(Self.launchResult(
                .failed, errorCode: "unknown_app_id",
                safeMessage: "Unknown application"))
            // Failure: the host's safe message is kept VERBATIM for
            // display (machine codes stay out of resources)…
            harness.expectEqual(model.launchState(for: Self.testAppID),
                                CatalogLaunchPhase.failed(
                                    safeMessage: "Unknown application"))
            // …and NO auto-retry: nothing is resent after the result.
            harness.expectEqual(s.transport.sendCount, afterFirst,
                                "no auto-retry after a failed launch_result")
            // One EXPLICIT retry = the user launches again = exactly one
            // more request (a fresh request_id).
            harness.expectEqual(model.launch(appID: Self.testAppID),
                                CatalogLaunchModel.LaunchOutcome.sent)
            harness.expectEqual(s.transport.sendCount, afterFirst + 1,
                                "the explicit retry sends exactly one more launch_app")
            harness.expectEqual(model.launchState(for: Self.testAppID),
                                CatalogLaunchPhase.launching,
                                "the retry re-enters `launching`")
            // A failed result with NO safe message falls back to the
            // (safe-to-show) machine error code.
            try s.transport.deliver(Self.launchResult(
                .failed, errorCode: "launch_failed"))
            harness.expectEqual(model.launchState(for: Self.testAppID),
                                CatalogLaunchPhase.failed(
                                    safeMessage: "launch_failed"))
        },
    ]
}
#endif
