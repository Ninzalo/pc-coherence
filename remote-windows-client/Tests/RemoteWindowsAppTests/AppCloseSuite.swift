// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

/// FR-12 (PROTOCOL §11, schema 0.2.0): the close_app client state
/// machine — the paired-only close control (fresh request_id, one
/// request, no auto-retry), the result semantics (ok keeps the row
/// until the host's EXISTING `app_status` `closed` sweep — never an
/// optimistic clear; a failure is surfaced + retryable), and the sweep
/// as the authoritative "the app is gone" signal. Driven through the
/// same fake-transport pattern as CatalogLaunchSuite (which this suite
/// reuses for the paired-session + catalog helpers); the AppKit Close
/// column reads this model on the main queue (NOT RUN headless — the
// CLT has no display).
enum AppCloseSuite {
    static let testAppID = CatalogLaunchSuite.testAppID
    static let sessionID = CatalogLaunchSuite.sessionID

    /// Host `close_app_result` (the typed reply echoing request_id).
    static func closeResult(_ ok: Bool, errorCode: String = "",
                            safeMessage: String = "",
                            appID: String = testAppID,
                            requestID: UInt32 = 2) -> Envelope {
        Envelope(kind: .closeAppResult, requestID: requestID,
                 payload: .closeAppResult(CloseAppResult(
                     appID: appID, ok: ok, errorCode: errorCode,
                     safeMessage: safeMessage)))
    }

    /// The two models wired the way the AppKit layer wires them: the
    /// host's typed `launch_result` / `close_app_result` / `app_status`
    /// are applied to the launch model and the close model from the
    /// SAME callbacks (the AppKit `onAppStatus` handler applies both).
    static func wiredModels(_ s: FakeSession) -> (launch: CatalogLaunchModel,
                                                  close: AppCloseModel) {
        let launch = CatalogLaunchModel(client: s.client)
        if let catalog = s.client.catalog {
            launch.applyCatalog(catalog)
        }
        let close = AppCloseModel(client: s.client, launchModel: launch)
        s.client.onLaunchResult = { launch.applyLaunchResult($0) }
        s.client.onCloseAppResult = { close.applyCloseResult($0) }
        s.client.onAppStatus = { status in
            launch.applyAppStatus(status)
            close.applyAppStatus(status)
        }
        return (launch, close)
    }

    /// A paired session whose app is RUNNING (launch → started → the
    /// host's `app_status` `running` — the app is open, the session is
    /// tracked), together with the WIRE-UP that applied the transitions
    /// (the models are part of the result — the callbacks they own are
    /// the ones that saw the wire events).
    static func pairedWithRunningApp() throws -> (session: FakeSession,
                                                  launch: CatalogLaunchModel,
                                                  close: AppCloseModel) {
        let s = try CatalogLaunchSuite.pairedWithCatalog()
        let models = Self.wiredModels(s)
        _ = models.launch.launch(appID: testAppID)
        try s.transport.deliver(CatalogLaunchSuite.launchResult(
            .started, sessionID: sessionID))
        try s.transport.deliver(CatalogLaunchSuite.appStatus(
            .running, sessionID: sessionID))
        harness.expectEqual(models.launch.launchState(for: testAppID),
                            CatalogLaunchPhase.running(sessionID: sessionID),
                            "the fixture leaves the app running (tracked session)")
        return (s, models.launch, models.close)
    }

    static let cases: [Harness.Case] = [
        .case("closeWhilePairedSendsOneCloseAppWithFreshRequestID") {
            let fixture = try Self.pairedWithRunningApp()
            let s = fixture.session
            let close = fixture.close
            let before = s.transport.sendCount
            harness.expect(close.closeControlsEnabled,
                           "paired ⇒ the close control is enabled")
            harness.expect(close.closeEnabled(appID: Self.testAppID),
                           "paired + the app is open ⇒ the Close button is enabled")
            harness.expectEqual(close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.sent)
            harness.expectEqual(s.transport.sendCount, before + 1,
                                "exactly one close_app per click (no retry)")
            let envelope = s.transport.sentEnvelopes.last
            harness.expectEqual(envelope?.kind, RWKind.closeApp)
            harness.expect(envelope?.requestID != nil,
                           "close_app carries a fresh request_id")
            harness.expectEqual(envelope?.sequence, nil,
                                "close_app carries NO sequence (PROTOCOL §3)")
            if case .closeApp(let m)? = envelope?.payload {
                harness.expectEqual(m.appID, Self.testAppID,
                                    "close_app carries the app_id")
                harness.expectEqual(m.applicationSessionID, Self.sessionID,
                                    "the tracked session id is the stale-session guard")
            } else {
                try harness.fail("expected the close_app payload")
            }
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.pendingResult)
            // A second click while the result is pending changes
            // NOTHING (one request, one result — no auto-retry).
            let afterFirst = s.transport.sendCount
            harness.expectEqual(close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.alreadyPending)
            harness.expectEqual(s.transport.sendCount, afterFirst,
                                "a second click while pending sends nothing")
            // The Close button is disabled while pending.
            harness.expect(!close.closeEnabled(appID: Self.testAppID))
        },
        .case("closeOutsidePairedSendsNothing") {
            let s = FakeSession.make()
            let models = Self.wiredModels(s)
            // The app cannot even be "open" while unpaired (no launch);
            // the GATE itself is the check (gated is decided before
            // open-ness).
            // disconnected: no packet.
            harness.expect(!models.close.closeControlsEnabled,
                           "disconnected ⇒ the close control is disabled")
            harness.expectEqual(models.close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.gated)
            harness.expectEqual(s.transport.sendCount, 0)
            // connecting (the HELLO only) and pairing: still gated.
            s.client.connect(host: "10.0.0.7", port: 47987)
            s.transport.fireReady()
            harness.expectEqual(models.close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.gated)
            try s.transport.deliver(FakeSession.hostHello())
            try s.transport.deliver(FakeSession.challenge())
            harness.expectEqual(s.client.state, SignalingState.pairing)
            let before = s.transport.sendCount
            harness.expectEqual(models.close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.gated)
            harness.expectEqual(s.transport.sendCount, before,
                                "unpaired: NO close_app is ever sent")
            // The raw SignalingClient send is gated the same way.
            harness.expect(!s.client.closeApp(appID: Self.testAppID))
            harness.expectEqual(s.transport.sendCount, before)
        },
        .case("closeWhileAppNotOpenSendsNothing") {
            let s = try CatalogLaunchSuite.pairedWithCatalog()
            let models = Self.wiredModels(s)
            let before = s.transport.sendCount
            // Paired, but the app was never launched (phase idle):
            // not open, nothing is sent (the Close button is disabled
            // for such rows — this is the backstop).
            harness.expect(!models.close.isOpen(appID: Self.testAppID))
            harness.expect(!models.close.closeEnabled(appID: Self.testAppID))
            harness.expectEqual(models.close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.notOpen)
            harness.expectEqual(s.transport.sendCount, before)
            // Also while launching (the process is not started yet):
            // the launch request goes out, but NO close_app does.
            harness.expectEqual(models.launch.launch(appID: Self.testAppID),
                                CatalogLaunchModel.LaunchOutcome.sent)
            let afterLaunch = s.transport.sendCount
            harness.expectEqual(s.transport.sendCount, before + 1)
            harness.expect(!models.close.isOpen(appID: Self.testAppID),
                           "`launching` is not open yet")
            harness.expectEqual(models.close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.notOpen)
            harness.expectEqual(s.transport.sendCount, afterLaunch,
                                "the launch request only — nothing else")
        },
        .case("closeOkKeepsRowUntilClosedSweep") {
            let fixture = try Self.pairedWithRunningApp()
            let s = fixture.session
            let launch = fixture.launch
            let close = fixture.close
            harness.expectEqual(close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.sent)
            let afterRequest = s.transport.sendCount
            // ok = true: the row is NOT cleared — `closing` (awaiting
            // the host's existing `app_status` `closed` sweep), and NO
            // resend (one request → one result).
            try s.transport.deliver(Self.closeResult(true, requestID: 2))
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.closing)
            harness.expectEqual(launch.launchState(for: Self.testAppID),
                                CatalogLaunchPhase.running(sessionID: Self.sessionID),
                                "ok keeps the row as-is (the app is still running)")
            harness.expect(!close.closeEnabled(appID: Self.testAppID),
                           "the button stays disabled until the sweep")
            harness.expectEqual(s.transport.sendCount, afterRequest,
                                "no resend after the ok result")
            // The host's sweep arrives: the authoritative "the app is
            // gone" signal — the close state clears AND the launch
            // phase flips to idle (the button is then simply disabled
            // again because the app is no longer open).
            try s.transport.deliver(CatalogLaunchSuite.appStatus(.closed))
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.idle)
            harness.expectEqual(launch.launchState(for: Self.testAppID),
                                CatalogLaunchPhase.idle)
            harness.expect(!close.closeEnabled(appID: Self.testAppID),
                           "idle app ⇒ the Close button is disabled")
        },
        .case("closeFailureSurfacesSafeMessageAndReEnables") {
            let fixture = try Self.pairedWithRunningApp()
            let s = fixture.session
            let close = fixture.close
            harness.expectEqual(close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.sent)
            let afterRequest = s.transport.sendCount
            // ok = false: the host's safe message is kept VERBATIM for
            // display, the app is still running, and the close is
            // RETRYABLE (the button is re-enabled). NO auto-retry:
            // nothing is resent.
            try s.transport.deliver(Self.closeResult(
                false, errorCode: "close_refused",
                safeMessage: "The application did not exit within the close wait",
                requestID: 2))
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.failed(
                                    safeMessage: "The application did not exit within the close wait"))
            harness.expect(close.closeEnabled(appID: Self.testAppID),
                           "failure ⇒ the Close button is re-enabled (the app is still running)")
            harness.expectEqual(s.transport.sendCount, afterRequest,
                                "no auto-retry after a failed close_app_result")
            // One EXPLICIT retry = the user clicks Close again = exactly
            // one more request (a fresh request_id).
            let firstID = s.transport.sentEnvelopes.last?.requestID
            harness.expectEqual(close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.sent)
            harness.expectEqual(s.transport.sendCount, afterRequest + 1,
                                "the explicit retry sends exactly one more close_app")
            let secondID = s.transport.sentEnvelopes.last?.requestID
            harness.expect(secondID != firstID,
                           "the retry gets a fresh request_id")
            // A failed result with NO safe message falls back to the
            // (safe-to-show) machine error code.
            try s.transport.deliver(Self.closeResult(
                false, errorCode: "close_failed", requestID: 3))
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.failed(safeMessage: "close_failed"))
        },
        .case("lateCloseResultAfterSweepIsIgnored") {
            let fixture = try Self.pairedWithRunningApp()
            let s = fixture.session
            let launch = fixture.launch
            let close = fixture.close
            harness.expectEqual(close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.sent)
            try s.transport.deliver(Self.closeResult(true, requestID: 2))
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.closing)
            // The sweep arrives (the app is gone)…
            try s.transport.deliver(CatalogLaunchSuite.appStatus(.closed))
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.idle)
            // …and a LATE duplicate result must NOT re-enter state
            // (one request → one result; stale replies are ignored).
            try s.transport.deliver(Self.closeResult(true, requestID: 2))
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.idle,
                                "a late duplicate result is ignored after the sweep")
            harness.expectEqual(launch.launchState(for: Self.testAppID),
                                CatalogLaunchPhase.idle)
        },
        .case("closeResultWhileUnpairedIsNotSurfaced") {
            let s = FakeSession.make()
            let models = Self.wiredModels(s)
            // The client only routes control results while paired (the
            // same discipline as launch_result).
            s.transport.deliverRaw(try Framing.encode(
                try ProtocolCodec.encode(Self.closeResult(
                    true, requestID: 2))))
            harness.expectEqual(models.close.closeState(for: Self.testAppID),
                                AppClosePhase.idle,
                                "no close events while unpaired")
            harness.expectEqual(s.client.droppedMessageCount, 0,
                                "a well-formed envelope is not a decode drop")
        },
        .case("closeCarriesSessionFromLaunchPhaseOrAbsentWhenUnknown") {
            let fixture = try Self.pairedWithRunningApp()
            let s = fixture.session
            let close = fixture.close
            // A `running` phase carries the session → the request does
            // too (the stale-session guard).
            harness.expectEqual(close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.sent)
            if case .closeApp(let m)? = s.transport.sentEnvelopes.last?.payload {
                harness.expectEqual(m.applicationSessionID, Self.sessionID)
            } else {
                try harness.fail("expected the close_app payload")
            }
            // Teardown + re-pair: a FRESH app whose launch result
            // carried NO session id (`started` with nil): the request
            // must leave the field ABSENT (presence semantics), not
            // empty.
            s.client.disconnect()
            fixture.launch.reset()
            fixture.close.reset()
            try Self.repair(s)
            let models2 = Self.wiredModels(s)
            _ = models2.launch.launch(appID: Self.testAppID)
            try s.transport.deliver(CatalogLaunchSuite.launchResult(
                .started, sessionID: nil))
            harness.expectEqual(models2.close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.sent)
            if case .closeApp(let m)? = s.transport.sentEnvelopes.last?.payload {
                harness.expect(m.applicationSessionID == nil,
                               "unknown session ⇒ the field is absent, not empty")
            } else {
                try harness.fail("expected the close_app payload")
            }
        },
        .case("resetClearsCloseState") {
            let fixture = try Self.pairedWithRunningApp()
            let s = fixture.session
            let close = fixture.close
            harness.expectEqual(close.close(appID: Self.testAppID),
                                AppCloseModel.CloseOutcome.sent)
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.pendingResult)
            // Teardown (the AppKit disconnect path calls reset — the
            // same hygiene as the launch model): no in-flight close
            // survives a re-pairing.
            s.client.disconnect()
            fixture.launch.reset()
            close.reset()
            harness.expectEqual(close.closeState(for: Self.testAppID),
                                AppClosePhase.idle)
            harness.expect(!close.closeControlsEnabled)
        },
    ]

    /// Re-pair an already-wired session after a disconnect (the same
    /// shape as CatalogLaunchSuite's re-pairing case): a fresh HELLO /
    /// challenge / code / acceptance / catalog.
    private static func repair(_ s: FakeSession) throws {
        s.client.connect(host: "10.0.0.7", port: 47987)
        s.transport.fireReady()
        try s.transport.deliver(FakeSession.hostHello())
        try s.transport.deliver(FakeSession.challenge())
        harness.expect(s.client.submitPairingCode(FakeSession.testCode))
        try s.transport.deliver(FakeSession.pairingResult(accepted: true))
        harness.expectEqual(s.client.state, SignalingState.paired)
        try s.transport.deliver(Envelope(
            kind: .appCatalog, requestID: 1,
            payload: .appCatalog(AppCatalog(catalogRevision: 1, entries: [
                AppEntry(appID: Self.testAppID, displayName: "Notepad",
                         type: .win32Shortcut),
            ]))))
    }
}
#endif
