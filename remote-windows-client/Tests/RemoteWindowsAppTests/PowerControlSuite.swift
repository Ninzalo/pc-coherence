// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

// MARK: - Power controls (task RW-C-010, role C-POWER, FR-08 client)

/// Model-level coverage of the FR-08 CLIENT power controls (completes
/// the power story with the host power adapter RW-H-015):
/// - SLEEP + SHUTDOWN each get a CONFIRMATION that NAMES the PC (the
///   paired host name) + warns about the effect (shutdown: unsaved data
///   lost; sleep: PC goes to sleep) BEFORE any request;
/// - CANCEL → NO `system_power_request` packet (fake transport counts);
/// - CONFIRM → exactly ONE request with the right action
///   (SLEEP/SHUTDOWN), fresh request_id + sequence;
/// - NO auto-retry: a failure result is REPORTED (host safe message
///   surfaced) and NO second request is sent automatically; an explicit
///   user re-invocation is the only retry path;
/// - PAIRED-ONLY: unpaired → controls disabled, no packet (the same
///   gate as input/window_action, RW-C-008);
/// - the previously-dropped `system_power_result` is now routed
///   paired-only through the real `SignalingClient` (fake transport).
/// The AppKit confirmation dialog (NSAlert in the AppController) is
/// code-reviewed (headless CLT, no display). NO test path triggers a
/// real power action — only the fake transport.
enum PowerControlSuite {

    private static func paired(_ session: FakeSession) throws {
        try session.driveToPairing()
        harness.expect(session.client.submitPairingCode(FakeSession.testCode),
                       "test pairing code must be accepted")
        try session.transport.deliver(FakeSession.pairingResult(accepted: true))
        harness.expectEqual(session.client.state, SignalingState.paired)
    }

    /// Count the `system_power_request` envelopes on the wire.
    private static func powerRequestCount(_ session: FakeSession) -> Int {
        session.transport.sentEnvelopes.filter {
            $0.kind == .systemPowerRequest
        }.count
    }

    /// Deliver a host `system_power_result`, as the Host would
    /// (echoing the request_id, PROTOCOL §3).
    private static func deliverResult(_ session: FakeSession,
                                      _ action: RWPowerAction,
                                      _ state: RWPowerResultState,
                                      errorCode: String = "",
                                      safeMessage: String = "",
                                      requestID: UInt32 = 2) throws {
        try session.transport.deliver(Envelope(
            kind: .systemPowerResult, requestID: requestID,
            payload: .systemPowerResult(SystemPowerResult(
                action: action, state: state,
                errorCode: errorCode, safeMessage: safeMessage))))
    }

    static let cases: [Harness.Case] = [
        // MARK: Confirmation content (names the PC + warns) before any packet

        .case("confirmationNamesPCAndWarnsBeforeAnyPacket") {
            let s = FakeSession.make()
            try paired(s)
            let model = PowerControlModel(client: s.client)
            let sendsBefore = s.transport.sendCount

            // SHUT DOWN: names the PC, warns + unsaved-data warning.
            let shutdown = model.begin(action: .shutdown)
            harness.expect(shutdown != nil, "paired → confirmation built")
            harness.expectEqual(shutdown?.hostName, FakeSession.testHostName,
                                "the PC named is the paired host name")
            harness.expectEqual(
                shutdown?.title,
                "Shut down \(FakeSession.testHostName)",
                "title names the PC (substituted, not hardcoded)")
            harness.expectEqual(
                shutdown?.message,
                "This will shut down the Windows computer. "
                + "Any unsaved data will be lost.",
                "the effect warning includes the honest "
                + "unsaved-data warning")
            harness.expectEqual(model.phase,
                                .awaitingConfirmation(.shutdown),
                                "confirmation shown, request still pending")

            // SLEEP: names the PC, warns about the sleep effect.
            let sleep = model.begin(action: .sleep)
            harness.expectEqual(sleep?.title,
                                "Put \(FakeSession.testHostName) to sleep?")
            harness.expectEqual(sleep?.message,
                                "The Windows computer will go to sleep.")

            // CRITICAL: NO packet before the user confirms.
            harness.expectEqual(s.transport.sendCount, sendsBefore,
                                "begin() alone sends NOTHING")
            harness.expectEqual(powerRequestCount(s), 0,
                                "no system_power_request before confirm")
        },

        .case("cancelSendsNoPacket") {
            let s = FakeSession.make()
            try paired(s)
            let model = PowerControlModel(client: s.client)
            let sendsBefore = s.transport.sendCount
            _ = model.begin(action: .shutdown)
            // The user CANCELS the dialog.
            model.cancel()
            harness.expectEqual(model.phase, .idle,
                                "cancel returns the controls to idle")
            harness.expectEqual(s.transport.sendCount, sendsBefore,
                                "CANCEL → NO packet on the wire")
            harness.expectEqual(powerRequestCount(s), 0,
                                "zero system_power_request envelopes")
            // Canceling a non-pending phase is an honest no-op.
            model.cancel()
            harness.expectEqual(model.phase, .idle)
        },

        // MARK: Confirm → exactly one request, right action + IDs

        .case("confirmSendsOneRequestWithRightActionAndIDs") {
            let s = FakeSession.make()
            try paired(s)
            let model = PowerControlModel(client: s.client)
            // Same result wiring the AppController applies.
            s.client.onSystemPowerResult = { model.applyResult($0) }
            _ = model.begin(action: .shutdown)
            // CONFIRM.
            harness.expect(model.confirm(), "confirm sends the request")
            harness.expectEqual(powerRequestCount(s), 1,
                                "exactly ONE system_power_request")
            var env = s.transport.sentEnvelopes.last
            harness.expectEqual(env?.kind, RWKind.systemPowerRequest,
                                "the request envelope is on the wire")
            harness.expect(env?.requestID != nil,
                           "request_id required (PROTOCOL §3)")
            harness.expectEqual(env?.sequence, UInt64(0),
                                "sequence required, first of this "
                                + "connection")
            if case .systemPowerRequest(let m)? = env?.payload {
                harness.expectEqual(m.action, RWPowerAction.shutdown,
                                    "CONFIRM sends the RIGHT action "
                                    + "(SHUTDOWN)")
            } else {
                try harness.fail("expected a system_power_request payload")
            }
            harness.expectEqual(model.phase, .awaitingResult(.shutdown),
                                "one request in flight, result pending")
            // A second confirm without a new begin: nothing else goes
            // out (no duplicate request).
            harness.expect(!model.confirm(),
                           "confirm is only valid right after begin")
            harness.expectEqual(powerRequestCount(s), 1,
                                "still exactly one request")
            // SLEEP goes the same way with its own action — after the
            // first result is reported (no parallel power requests).
            let requestID = s.transport.sentEnvelopes.last?.requestID
            try deliverResult(s, .shutdown, .accepted,
                              safeMessage: "Shutdown requested",
                              requestID: requestID ?? 2)
            _ = model.begin(action: .sleep)
            harness.expect(model.confirm())
            env = s.transport.sentEnvelopes.last
            if case .systemPowerRequest(let m)? = env?.payload {
                harness.expectEqual(m.action, RWPowerAction.sleep,
                                    "CONFIRM sends the RIGHT action (SLEEP)")
            } else {
                try harness.fail("expected a sleep request payload")
            }
            harness.expectEqual(env?.sequence, UInt64(1),
                                "strictly increasing per connection")
        },

        // MARK: No auto-retry — failure reported, explicit retry only

        .case("failureResultReportedWithNoAutoRetry") {
            let s = FakeSession.make()
            try paired(s)
            let model = PowerControlModel(client: s.client)
            s.client.onSystemPowerResult = { model.applyResult($0) }
            _ = model.begin(action: .shutdown)
            harness.expect(model.confirm())
            harness.expectEqual(powerRequestCount(s), 1)
            // The host declines (e.g. SE_SHUTDOWN_NAME not granted —
            // RW-H-015: typed privilege_denied, no escalation).
            let requestID = s.transport.sentEnvelopes.last?.requestID
            try deliverResult(s, .shutdown, .denied,
                              errorCode: "privilege_denied",
                              safeMessage:
                                  "The host does not have shutdown privilege",
                              requestID: requestID ?? 2)
            // The failure is REPORTED (the host's safe message is
            // surfaced verbatim — machine codes stay out of resources).
            if case .reported(let result) = model.phase {
                harness.expectEqual(result.state, RWPowerResultState.denied)
                harness.expectEqual(result.errorCode, "privilege_denied")
            } else {
                try harness.fail("the failure must be reported")
            }
            harness.expectEqual(
                model.statusText(for: SystemPowerResult(
                    action: .shutdown, state: .denied,
                    errorCode: "privilege_denied",
                    safeMessage:
                        "The host does not have shutdown privilege")),
                "Power request denied: "
                + "The host does not have shutdown privilege",
                "the reported text carries the host's safe message")
            // NO auto-retry: exactly ONE request on the wire after the
            // failed result.
            harness.expectEqual(powerRequestCount(s), 1,
                                "NO second request sent automatically")
            // The user retries EXPLICITLY: re-invoking the control
            // re-shows the confirmation + re-sends (a fresh request).
            let retry = model.begin(action: .shutdown)
            harness.expect(retry != nil,
                           "after a reported failure the control "
                           + "can be re-invoked")
            harness.expectEqual(retry?.message,
                                "This will shut down the Windows computer. "
                                + "Any unsaved data will be lost.",
                                "the retry re-shows the SAME warning")
            harness.expect(model.confirm())
            harness.expectEqual(powerRequestCount(s), 2,
                                "the explicit retry sends a fresh "
                                + "request (the only retry path)")
        },

        .case("acceptedAndFailedResultsReportedHonestly") {
            let s = FakeSession.make()
            try paired(s)
            let model = PowerControlModel(client: s.client)
            s.client.onSystemPowerResult = { model.applyResult($0) }
            _ = model.begin(action: .sleep)
            harness.expect(model.confirm())
            let requestID = s.transport.sentEnvelopes.last?.requestID
            // ACCEPTED = the OS call was accepted (never that the
            // system is already asleep — RW-H-015). The host's
            // "Windows is entering sleep" message is surfaced.
            try deliverResult(s, .sleep, .accepted,
                              safeMessage: "Windows is entering sleep",
                              requestID: requestID ?? 2)
            if case .reported(let result) = model.phase {
                harness.expectEqual(result.state, RWPowerResultState.accepted)
            } else {
                try harness.fail("the accepted result must be reported")
            }
            harness.expectEqual(
                model.statusText(for: SystemPowerResult(
                    action: .sleep, state: .accepted,
                    safeMessage: "Windows is entering sleep")),
                "Power request accepted: Windows is entering sleep")
            // FAILED with no host safe message: the error code is the
            // honest fallback (nothing invented client-side).
            _ = model.begin(action: .shutdown)
            harness.expect(model.confirm())
            let requestID2 = s.transport.sentEnvelopes.last?.requestID
            try deliverResult(s, .shutdown, .failed,
                              errorCode: "api_failed",
                              requestID: requestID2 ?? 3)
            if case .reported(let result) = model.phase {
                harness.expectEqual(result.state, RWPowerResultState.failed)
            } else {
                try harness.fail("the failed result must be reported")
            }
            harness.expectEqual(
                model.statusText(for: SystemPowerResult(
                    action: .shutdown, state: .failed,
                    errorCode: "api_failed")),
                "Power request failed: api_failed",
                "no host message → the error code is the fallback")
            harness.expectEqual(powerRequestCount(s), 2,
                                "no auto-retry after a failed result")
        },

        // MARK: Paired-only (PROTOCOL §6; the RW-C-008 gate)

        .case("unpairedControlsDisabledAndSendNothing") {
            let s = FakeSession.make()
            let model = PowerControlModel(client: s.client)
            // Disconnected: controls disabled, no packet.
            harness.expect(!model.controlsEnabled,
                           "unpaired → controls disabled")
            harness.expectEqual(model.hostName, String?.none,
                                "no host name before pairing")
            harness.expect(model.begin(action: .sleep) == nil,
                           "unpaired → no confirmation, nothing sent")
            harness.expect(!model.confirm(),
                           "unpaired → confirm is a no-op")
            harness.expectEqual(s.transport.sendCount, 0,
                                "nothing on the wire")
            // Pairing (not paired): still disabled.
            try s.driveToPairing()
            harness.expect(!model.controlsEnabled,
                           "pairing ≠ paired → still disabled")
            harness.expect(model.begin(action: .shutdown) == nil)
            harness.expect(!s.client.sendSystemPowerRequest(.shutdown),
                           "the paired-only send itself is the "
                           + "authoritative gate (RW-C-008 pattern)")
            harness.expectEqual(powerRequestCount(s), 0,
                                "still nothing on the wire")
            // Paired: enabled + the host name is known.
            try s.transport.deliver(FakeSession.pairingResult(accepted: true))
            harness.expect(model.controlsEnabled, "paired → enabled")
            harness.expectEqual(model.hostName, FakeSession.testHostName)
        },

        // MARK: No parallel power requests

        .case("noParallelPowerRequestWhileAwaitingResult") {
            let s = FakeSession.make()
            try paired(s)
            let model = PowerControlModel(client: s.client)
            s.client.onSystemPowerResult = { model.applyResult($0) }
            _ = model.begin(action: .shutdown)
            harness.expect(model.confirm())
            // While the shutdown request is in flight, a second power
            // action is refused (duplicate power actions are dangerous;
            // one request → one result end to end).
            harness.expect(model.begin(action: .sleep) == nil,
                           "no second power request while one is "
                           + "in flight")
            harness.expectEqual(powerRequestCount(s), 1)
            // After the result is reported, the controls are open
            // again (explicit re-invocation).
            let requestID = s.transport.sentEnvelopes.last?.requestID
            try deliverResult(s, .shutdown, .accepted,
                              safeMessage: "Shutdown requested",
                              requestID: requestID ?? 2)
            harness.expect(model.begin(action: .sleep) != nil,
                           "after the result is reported, a new "
                           + "action can be confirmed")
        },

        // MARK: system_power_result routing (previously dropped)

        .case("systemPowerResultRoutedPairedOnlyNotDropped") {
            let s = FakeSession.make()
            var results: [SystemPowerResult] = []
            s.client.onSystemPowerResult = { results.append($0) }
            // BEFORE pairing: suppressed (control kinds are paired-only).
            s.client.connect(host: "10.0.0.7", port: 47987)
            try deliverResult(s, .sleep, .failed,
                              errorCode: "not_paired",
                              safeMessage: "Not paired", requestID: 1)
            harness.expectEqual(results.count, 0,
                                "suppressed before pairing")
            // AFTER pairing: routed (regression for the old
            // default:break that silently dropped this envelope).
            try paired(s)
            try deliverResult(s, .shutdown, .denied,
                              errorCode: "privilege_denied",
                              safeMessage: "The host does not have "
                              + "shutdown privilege", requestID: 7)
            harness.expectEqual(results.count, 1,
                                "routed to the callback")
            harness.expectEqual(results.first?.action, RWPowerAction.shutdown)
            harness.expectEqual(results.first?.state,
                                RWPowerResultState.denied)
            harness.expectEqual(results.first?.errorCode, "privilege_denied")
            harness.expectEqual(results.first?.safeMessage,
                                "The host does not have shutdown privilege")
        },

        // MARK: Session hygiene + L10n

        .case("resetClearsPendingPowerState") {
            let s = FakeSession.make()
            try paired(s)
            let model = PowerControlModel(client: s.client)
            _ = model.begin(action: .sleep)
            harness.expectEqual(model.phase, .awaitingConfirmation(.sleep))
            model.reset()
            harness.expectEqual(model.phase, .idle,
                                "no pending power request survives a "
                                + "re-pairing")
            // A fresh cycle works after the reset.
            harness.expect(model.begin(action: .sleep) != nil)
            harness.expect(model.confirm())
            harness.expectEqual(powerRequestCount(s), 1)
        },

        .case("l10nPowerKeysResolve") {
            // All power strings come from Localizable.en.json (plan
            // rule: centralized resources only); the PC name is
            // SUBSTITUTED, never hardcoded.
            harness.expectEqual(L10n.t("power.title"), "Power")
            harness.expectEqual(L10n.t("power.sleep.button"), "Sleep")
            harness.expectEqual(L10n.t("power.shutdown.button"), "Shut Down")
            harness.expectEqual(L10n.t("power.sleep.confirmTitle"),
                                "Put %@ to sleep?")
            harness.expectEqual(L10n.t("power.sleep.confirmMessage"),
                                "The Windows computer will go to sleep.")
            harness.expectEqual(L10n.t("power.shutdown.confirmTitle"),
                                "Shut down %@")
            harness.expectEqual(L10n.t("power.shutdown.confirmMessage"),
                                "This will shut down the Windows computer. "
                                + "Any unsaved data will be lost.")
            harness.expectEqual(L10n.t("power.confirm"), "Confirm")
            harness.expectEqual(L10n.t("power.cancel"), "Cancel")
            harness.expectEqual(L10n.t("power.status.pending"),
                                "Sending power request…")
            harness.expectEqual(L10n.t("power.result.accepted"),
                                "Power request accepted: %@")
            harness.expectEqual(L10n.t("power.result.denied"),
                                "Power request denied: %@")
            harness.expectEqual(L10n.t("power.result.failed"),
                                "Power request failed: %@")
            harness.expectEqual(L10n.t("power.unavailable"),
                                "Power controls are available only while "
                                + "paired with the Windows Host")
        },
    ]
}
#endif
