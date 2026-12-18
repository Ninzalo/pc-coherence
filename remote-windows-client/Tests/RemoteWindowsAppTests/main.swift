import Foundation

// Client test runner (see Harness.swift for the rationale: no XCTest in a
// Command-Line-Tools-only environment). Exit code 0 = all suites pass.
// Unbuffered stdout: `swift run ... | tail` must not swallow per-case
// output if a case ever hangs (block-buffered pipes lose it on kill).
//
// DEBUG-ONLY RUNNER (task RW-C-017, role C-FOUND): the suites use
// `@testable import RemoteWindowsCore`, and SwiftPM passes -enable-testing
// only in the debug configuration, so the suite files are wrapped in
// `#if DEBUG` and the release configuration compiles the honest stub
// below instead — the FULL `swift build -c release` (all targets) passes.
#if DEBUG
setvbuf(stdout, nil, _IONBF, 0)

let harness = Harness()

harness.runAll(L10nSuite.cases)
harness.runAll(PreferencesSuite.cases)
harness.runAll(ProtocolCodecSuite.cases)
harness.runAll(ProtocolVectorSuite.cases)
harness.runAll(FramingSuite.cases)
harness.runAll(SignalingClientSuite.cases)
harness.runAll(CatalogLaunchSuite.cases)
harness.runAll(AppCloseSuite.cases)
harness.runAll(FavoritesSuite.cases)
harness.runAll(MediaFramingSuite.cases)
harness.runAll(MediaKeysSuite.cases)
harness.runAll(MediaAeadSuite.cases)
harness.runAll(MediaHandshakeSuite.cases)
harness.runAll(MediaStreamSuite.cases)
harness.runAll(MediaDeliveryStatsSuite.cases)
harness.runAll(MediaTelemetryLogSuite.cases)
harness.runAll(VideoConstructionSuite.cases)
harness.runAll(VideoPresentationSuite.cases)
harness.runAll(VideoDecodeFeedSuite.cases)
harness.runAll(VideoDecodeThroughputSuite.cases)
harness.runAll(NALParsingSuite.cases)
harness.runAll(ShortcutAdaptationSuite.cases)
harness.runAll(ShortcutAdaptationPipelineSuite.cases)
harness.runAll(WindowRelationshipSuite.cases)
harness.runAll(WindowPresentationSuite.cases)
harness.runAll(InputRoutingSuite.cases)
harness.runAll(WindowDismissalSuite.cases)
harness.runAll(PowerControlSuite.cases)
harness.runAll(WindowResizeSuite.cases)
harness.runAll(FullScreenExitRestoreSuite.cases)
harness.runAll(VideoCropModeSuite.cases)
harness.runAll(FrameRateControlSuite.cases)
harness.runAll(KeychainPersistenceSuite.cases)
harness.runAll(MediaReconnectSuite.cases)
harness.runAll(MenuBarStateSuite.cases)

let total = harness.checks
print("")
print("TOTAL: \(total) checks across 26 suites, \(harness.failures) failure(s)")
exit(harness.failures == 0 ? 0 : 1)
#else
print("RemoteWindowsAppTests is a debug-configuration test runner; build in debug (swift run RemoteWindowsAppTests) to run the suites.")
exit(0)
#endif
