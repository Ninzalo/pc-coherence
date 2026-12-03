// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

// MARK: - Local scale + synchronized resize + full-screen (task
// RW-C-011, role C-WINDOWS/C-MEDIA, FR-04 client)

/// Model-level coverage of the FR-04 CLIENT resize story:
/// - LOCAL SCALE: the aspect-fit LETTERBOX transform (the documented
///   fit mode — no distortion, no cropping) as a pure function over a
///   range of content/frame sizes;
/// - STALE-FRAME SCALING: the SAME transform re-fits the last decoded
///   frame to the NEW content size during a resize transition (the
///   frame is scaled — never dropped, blacked out, or stretched);
/// - DPI: the client-points → remote-physical-px conversion (the
///   inverse of `RemoteWindowGeometry`'s host→client mapping) is
///   DPI-aware (100/150/200/25/400 percent, rounding, floor, bounds);
/// - SYNCHRONIZED RESIZE: the affordance commits EXACTLY ONE
///   `resize_request` with the right (window_id, remote-px size),
///   fresh request_id + sequence — PAIRED-ONLY (unpaired → none) and
///   CAPABILITY-GATED (no RESIZE in the host HELLO → none + disabled);
///   DEBOUNCED (a 100-step continuous resize yields ONE request at the
///   end, not per-pixel; an unchanged re-commit is a no-op; one
///   request in flight at a time); the typed `resize_ack` (including a
///   CLAMPED-DOWN applied size) updates the local model and is
///   reported (the previously-dropped `resize_ack` route regression);
/// - FULL-SCREEN: the per-window state-machine transition (windowed →
///   entering → fullScreen → exiting → windowed; a mid-transition
///   toggle is refused) — the AppKit `NSWindow.toggleFullScreen`
///   wiring is code-reviewed headless.
/// The AppKit layer (the "Resize Remote Window" / "Full Screen"
/// affordances, the NSWindow resize, the CAMetalLayer fit) is NOT RUN
/// headless (CLT, no display) — model + wire level unit-tested,
/// AppKit code-reviewed.
enum WindowResizeSuite {

    // MARK: Fakes / helpers

    /// Drive a session to PAIRED with a HOST HELLO carrying EXACTLY the
    /// given capabilities (the RW-H-020 capability gate under test).
    private static func pairedWithHostCapabilities(
        _ session: FakeSession, _ capabilities: [RWCapability]) throws {
        session.client.connect(host: "192.168.1.50", port: 47987)
        session.transport.fireReady()
        try session.transport.deliver(Envelope(kind: .hello,
            payload: .hello(Hello(productName: "windows-host",
                                  appVersion: "0.1.0",
                                  capabilities: capabilities))))
        try session.transport.deliver(Envelope(kind: .pairingChallenge,
            payload: .pairingChallenge(PairingChallenge(
                hostName: FakeSession.testHostName,
                challengeNonce: FakeSession.testNonce))))
        harness.expect(session.client.submitPairingCode(FakeSession.testCode),
                       "test pairing code must be accepted")
        try session.transport.deliver(FakeSession.pairingResult(accepted: true))
        harness.expectEqual(session.client.state, SignalingState.paired)
    }

    /// The default host (RW-H-020 merged): advertises RESIZE.
    private static func pairedResizeHost(_ session: FakeSession) throws {
        try pairedWithHostCapabilities(session, [.appCatalog, .launch,
                                                 .multiWindow, .input,
                                                 .resize, .power,
                                                 .auxiliaryWindows])
    }

    /// A known remote window record (DPI-aware geometry source).
    private static func record(windowID: String =
                                   "11111111-2222-3333-4444-555555555555",
                               widthPx: UInt32 = 1920, heightPx: UInt32 = 1080,
                               dpiScalePercent: UInt32 = 100) -> RemoteWindowRecord {
        RemoteWindowRecord(announce: WindowAnnounce(
            windowID: windowID, applicationSessionID: "sess", role: .main,
            widthPx: widthPx, heightPx: heightPx,
            dpiScalePercent: dpiScalePercent))
    }


    /// Assert a pixel-size conversion result (labeled tuples are not
    /// `Equatable` in a generic constraint — compare the fields).
    private static func expectPixels(_ got: (widthPx: UInt32, heightPx: UInt32)?,
                                     width: UInt32, height: UInt32,
                                     _ message: String) {
        harness.expect(got != nil, message)
        harness.expectEqual(got?.widthPx, width, message + " (width)")
        harness.expectEqual(got?.heightPx, height, message + " (height)")
    }

    /// Count the `resize_request` envelopes on the wire.
    private static func resizeRequestCount(_ session: FakeSession) -> Int {
        session.transport.sentEnvelopes.filter {
            $0.kind == .resizeRequest
        }.count
    }

    private static func deliverAck(_ session: FakeSession,
                                   _ ack: ResizeAck,
                                   requestID: UInt32 = 2) throws {
        try session.transport.deliver(Envelope(
            kind: .resizeAck, requestID: requestID,
            payload: .resizeAck(ack)))
    }

    // MARK: Cases

    static let cases: [Harness.Case] = [
        // MARK: Local scale — the aspect-fit letterbox pure transform

        .case("aspectFitLetterboxTransform") {
            let h9: CGSize = CGSize(width: 1280, height: 720)
            // 1) Exact fit: scale 1, the frame fills the content.
            do {
                let fit = VideoContentScale.aspectFit(
                    frameSize: h9, contentSize: h9)
                harness.expect(fit != nil, "exact fit must exist")
                harness.expectEqual(fit?.scaleFactor, 1.0,
                                    "exact fit scales by 1")
                harness.expectEqual(fit?.fitRect,
                                    CGRect(x: 0, y: 0, width: 1280, height: 720),
                                    "exact fit == the content rect")
            }
            // 2) Wider content than the frame's ratio → LETTERBOX BARS
            //    TOP/BOTTOM (the frame width fills, the height
            //    letterboxes, centered).
            do {
                let fit = VideoContentScale.aspectFit(
                    frameSize: h9, contentSize: CGSize(width: 800, height: 600))
                harness.expectEqual(fit?.scaleFactor, 0.625,
                                    "scale = min(800/1280, 600/720) = 0.625")
                harness.expectEqual(fit?.fitRect,
                                    CGRect(x: 0, y: 75, width: 800, height: 450),
                                    "letterboxed: 800×450 centered " +
                                    "vertically (75 pt bars)")
            }
            // 3) Taller content → BARs LEFT/RIGHT (the height fills).
            do {
                let fit = VideoContentScale.aspectFit(
                    frameSize: CGSize(width: 800, height: 600),
                    contentSize: CGSize(width: 1280, height: 720))
                harness.expectEqual(fit?.scaleFactor, 1.2,
                                    "scale = min(1.6, 1.2) = 1.2")
                harness.expectEqual(fit?.fitRect,
                                    CGRect(x: 160, y: 0, width: 960, height: 720),
                                    "letterboxed: 960×720 centered " +
                                    "horizontally (160 pt bars)")
            }
            // 4) Square content around a 16:9 frame (non-integer
            //    numbers — the transform is exact math, not ints).
            do {
                let fit = VideoContentScale.aspectFit(
                    frameSize: CGSize(width: 1920, height: 1080),
                    contentSize: CGSize(width: 100, height: 100))
                harness.expectEqual(fit?.scaleFactor,
                                    100.0 / 1920.0,
                                    "scale limited by the width")
                harness.expectEqual(fit?.fitRect.width, 100.0)
                harness.expectEqual(fit?.fitRect.height, 56.25,
                                    "16:9 preserved at 56.25 pt tall")
                harness.expectEqual(fit?.fitRect.origin.y, 21.875,
                                    "centered vertically")
            }
            // 5) UP-scaling (a small remote window in a large client
            //    window): still a uniform factor, still undistorted.
            do {
                let fit = VideoContentScale.aspectFit(
                    frameSize: CGSize(width: 160, height: 120),
                    contentSize: CGSize(width: 800, height: 600))
                harness.expectEqual(fit?.scaleFactor, 5.0,
                                    "up-scale by 5")
                harness.expectEqual(fit?.fitRect,
                                    CGRect(x: 0, y: 0, width: 800, height: 600))
            }
            // 6) WIDE frame in a 4:3 content (bars top/bottom).
            do {
                let fit = VideoContentScale.aspectFit(
                    frameSize: CGSize(width: 320, height: 180),
                    contentSize: CGSize(width: 400, height: 300))
                harness.expectEqual(fit?.scaleFactor, 1.25)
                harness.expectEqual(fit?.fitRect,
                                    CGRect(x: 0, y: 37.5,
                                           width: 400, height: 225))
            }
            // 7) TALL frame in a 4:3 content (bars left/right).
            do {
                let fit = VideoContentScale.aspectFit(
                    frameSize: CGSize(width: 180, height: 320),
                    contentSize: CGSize(width: 400, height: 300))
                harness.expectEqual(fit?.scaleFactor, 0.9375)
                harness.expectEqual(fit?.fitRect.width, 168.75)
                harness.expectEqual(fit?.fitRect.height, 300.0)
                harness.expectEqual(fit?.fitRect.origin.x, 115.625)
            }
            // 8) NO DISTORTION invariant across the whole matrix: the
            //    fitted aspect ratio == the frame's aspect ratio and
            //    BOTH axes scale by the SAME factor.
            let matrix: [(CGSize, CGSize)] = [
                (h9, h9),
                (h9, CGSize(width: 800, height: 600)),
                (CGSize(width: 800, height: 600), CGSize(width: 1280, height: 720)),
                (CGSize(width: 1920, height: 1080), CGSize(width: 100, height: 100)),
                (CGSize(width: 160, height: 120), CGSize(width: 800, height: 600)),
                (CGSize(width: 320, height: 180), CGSize(width: 400, height: 300)),
                (CGSize(width: 180, height: 320), CGSize(width: 400, height: 300)),
                (CGSize(width: 1, height: 1), CGSize(width: 640, height: 360)),
                (CGSize(width: 3840, height: 2160), CGSize(width: 470, height: 431)),
            ]
            for (frame, content) in matrix {
                guard let fit = VideoContentScale.aspectFit(
                    frameSize: frame, contentSize: content) else {
                    try harness.fail("matrix fit missing: \(frame) in \(content)")
                }
                let sx = fit.fitRect.width / frame.width
                let sy = fit.fitRect.height / frame.height
                harness.expect(abs(sx - sy) < 1e-9,
                               "aspect preserved (uniform scale) for " +
                               "\(frame) in \(content): \(sx) vs \(sy)")
                harness.expect(abs(sx - fit.scaleFactor) < 1e-9,
                               "scaleFactor matches the applied width " +
                               "scale for \(frame)")
                // The fit rect is inside the content rect.
                harness.expect(fit.fitRect.minX >= 0 && fit.fitRect.minY >= 0
                    && fit.fitRect.maxX <= content.width
                    && fit.fitRect.maxY <= content.height,
                               "fit rect inside content: \(frame) in \(content)")
            }
            // 9) Degenerate sizes → nil (no invalid transform; the
            //    caller keeps its last fit / the black cleared state).
            harness.expect(VideoContentScale.aspectFit(
                frameSize: CGSize(width: 0, height: 100),
                contentSize: CGSize(width: 100, height: 100)) == nil,
                "zero frame width → nil")
            harness.expect(VideoContentScale.aspectFit(
                frameSize: CGSize(width: 100, height: 100),
                contentSize: CGSize(width: 0, height: 100)) == nil,
                "zero content width → nil")
            harness.expect(VideoContentScale.aspectFit(
                frameSize: CGSize(width: 100, height: 100),
                contentSize: CGSize(width: -5, height: 100)) == nil,
                "negative content → nil")
        },

        // MARK: Stale-frame scaling (the resize transition)

        .case("staleFrameScalingRescalesToNewContentSize") {
            // The stale-frame contract: the LAST decoded frame (size
            // F) is re-fit to the NEW content size by the SAME pure
            // transform — the frame is SCALED to the new size (no
            // black flash, no dropped frame, no stretch), for a
            // resize in BOTH directions.
            let frame = CGSize(width: 1280, height: 720)  // the decoded frame
            let oldContent = CGSize(width: 1280, height: 720)
            let bigContent = CGSize(width: 960, height: 1200)  // a resize
            let smallContent = CGSize(width: 400, height: 300)
            for (name, to) in [("enlarging", CGSize(width: 2560, height: 1440)),
                               ("shrinking", smallContent),
                               ("reshape", bigContent)] {
                let before = VideoContentScale.aspectFit(
                    frameSize: frame, contentSize: oldContent)
                let after = VideoContentScale.aspectFit(
                    frameSize: frame, contentSize: to)
                harness.expect(before != nil && after != nil,
                               "\(name): the stale frame fits at BOTH " +
                               "sizes (never dropped)")
                // Aspect preserved at the NEW size (not stretched).
                let sx = after!.fitRect.width / frame.width
                let sy = after!.fitRect.height / frame.height
                harness.expect(abs(sx - sy) < 1e-9,
                               "\(name): the stale frame is scaled " +
                               "uniformly at the new size")
                // The scale actually changed with the content (the
                // frame was re-scaled, not blitted at the old size).
                harness.expect(abs(sx - before!.scaleFactor) > 1e-9,
                               "\(name): the fit re-scaled the stale " +
                               "frame to the new content")
            }
            // The stale frame at the new size is fully visible inside
            // the new content (letterbox, no crop).
            let after = VideoContentScale.aspectFit(
                frameSize: frame, contentSize: bigContent)!
            harness.expect(after.fitRect.minX >= 0 && after.fitRect.minY >= 0
                && after.fitRect.maxX <= bigContent.width
                && after.fitRect.maxY <= bigContent.height,
                           "the stale frame fits inside the resized " +
                           "content (no crop)")
        },

        // MARK: DPI — the client-points → remote-px conversion

        .case("remotePixelSizeConversionIsDPIAware") {
            // @100%: points == pixels.
            expectPixels(RemoteWindowGeometry.remotePixelSize(
                forClientSize: CGSize(width: 1280, height: 720),
                record: record(dpiScalePercent: 100)),
                width: 1280, height: 720, "100% identity")
            // @150%: points × 1.5 (a 1280×720-pt client window asks
            // for the 1920×1080-px remote window).
            expectPixels(RemoteWindowGeometry.remotePixelSize(
                forClientSize: CGSize(width: 1280, height: 720),
                record: record(dpiScalePercent: 150)),
                width: 1920, height: 1080, "150% × 1.5")
            // @200%: a 1920×1080-pt client window asks for a
            // 3840×2160-px remote window (the DPI is the window's own
            // — from its announced geometry).
            expectPixels(RemoteWindowGeometry.remotePixelSize(
                forClientSize: CGSize(width: 1920, height: 1080),
                record: record(dpiScalePercent: 200)),
                width: 3840, height: 2160, "200% × 2")
            // @25% (the wire floor): 1 pt = 0.25 px → the 1-px floor
            // applies (a 1 pt window is still a 1 px request, never 0
            // — the host rejects zero sizes).
            expectPixels(RemoteWindowGeometry.remotePixelSize(
                forClientSize: CGSize(width: 1, height: 1),
                record: record(dpiScalePercent: 25)),
                width: 1, height: 1, "25% floored at 1 px")
            // @400% (the wire ceiling): 10 pt = 40 px.
            expectPixels(RemoteWindowGeometry.remotePixelSize(
                forClientSize: CGSize(width: 10, height: 10),
                record: record(dpiScalePercent: 400)),
                width: 40, height: 40, "400% × 4")
            // Rounding (half away from zero): 100.5 pt @100% → 101 px;
            // 99 pt @150% = 148.5 → 149 px.
            expectPixels(RemoteWindowGeometry.remotePixelSize(
                forClientSize: CGSize(width: 100.5, height: 100),
                record: record(dpiScalePercent: 100)),
                width: 101, height: 100, "half-up rounding")
            expectPixels(RemoteWindowGeometry.remotePixelSize(
                forClientSize: CGSize(width: 99, height: 100),
                record: record(dpiScalePercent: 150)),
                width: 149, height: 150, "148.5 rounds to 149")
            // A 0 (absent) scale means 100 (mirrors `fromRecord`).
            expectPixels(RemoteWindowGeometry.remotePixelSize(
                forClientSize: CGSize(width: 640, height: 360),
                record: record(dpiScalePercent: 0)),
                width: 640, height: 360, "absent scale = 100%")
            // 24% is IN the wire bounds [1,1000] (Windows reports any
            // percent): accepted, with the 1-px floor.
            expectPixels(RemoteWindowGeometry.remotePixelSize(
                forClientSize: CGSize(width: 1, height: 2),
                record: record(dpiScalePercent: 24)),
                width: 1, height: 1, "24% is in bounds (floored)")
            // Honest failures: non-positive size, out-of-bounds scale.
            harness.expect(
                RemoteWindowGeometry.remotePixelSize(
                    forClientSize: CGSize(width: 0, height: 360),
                    record: record()) == nil,
                "zero width → nil (the host would reject it)")
            harness.expect(
                RemoteWindowGeometry.remotePixelSize(
                    forClientSize: CGSize(width: 640, height: -1),
                    record: record()) == nil,
                "negative height → nil")
            harness.expect(
                RemoteWindowGeometry.remotePixelSize(
                    forClientSize: CGSize(width: 640, height: 360),
                    record: record(dpiScalePercent: 1001)) == nil,
                "out-of-bounds scale (1001%) → nil")
            // Round-trip consistency with the host→client mapping:
            // fromRecord(1920×1080 px @150%) = 1280×720 pt, and the
            // inverse takes it back to 1920×1080 px.
            let rec = record(widthPx: 1920, heightPx: 1080, dpiScalePercent: 150)
            let geo = RemoteWindowGeometry.fromRecord(rec, clientScreenSize: .zero)
            let back = RemoteWindowGeometry.remotePixelSize(
                forClientSize: geo.size, record: rec)
            expectPixels(back, width: 1920, height: 1080,
                         "the conversion inverts fromRecord")
        },

        // MARK: Synchronized resize — the commit send

        .case("commitSendsOneResizeRequestWithRemotePixelSizeAndIDs") {
            let s = FakeSession.make()
            try pairedResizeHost(s)
            let model = RemoteWindowResizeController(client: s.client)
            let rec = record(widthPx: 1920, heightPx: 1080, dpiScalePercent: 150)
            // The user locally resized the window to 1000×600 pt and
            // commits: the request carries 1500×900 REMOTE px (×1.5
            // at the window's 150% DPI).
            let outcome = model.commitResize(
                for: "11111111-2222-3333-4444-555555555555",
                record: rec, size: CGSize(width: 1000, height: 600))
            harness.expectEqual(outcome, .sent, "paired + RESIZE → sent")
            harness.expectEqual(resizeRequestCount(s), 1,
                                "exactly ONE resize_request on the wire")
            harness.expectEqual(model.isInFlight, true,
                                "one request in flight, the ack pending")
            let env = s.transport.sentEnvelopes.last
            harness.expectEqual(env?.kind, RWKind.resizeRequest)
            harness.expect(env?.requestID != nil,
                           "request_id required (PROTOCOL §3)")
            harness.expectEqual(env?.sequence, UInt64(0),
                                "sequence required — the shared " +
                                "per-connection counter (first use)")
            if case .resizeRequest(let m)? = env?.payload {
                harness.expectEqual(m.windowID,
                                    "11111111-2222-3333-4444-555555555555",
                                    "the request targets the window")
                harness.expectEqual(m.clientWidthPx, UInt32(1500),
                                    "remote width = 1000 pt × 1.5 DPI")
                harness.expectEqual(m.clientHeightPx, UInt32(900),
                                    "remote height = 600 pt × 1.5 DPI")
            } else {
                try harness.fail("expected a resize_request payload")
            }
        },

        // MARK: Paired-only gate (PROTOCOL §6; the RW-C-008 pattern)

        .case("unpairedCommitsAreGatedAndSendNothing") {
            let s = FakeSession.make()
            let model = RemoteWindowResizeController(client: s.client)
            let rec = record()
            // Disconnected: gated, nothing on the wire.
            harness.expect(!model.controlsEnabled,
                           "unpaired → the affordance is disabled")
            harness.expectEqual(
                model.commitResize(for: rec.windowID, record: rec,
                                   size: CGSize(width: 640, height: 360)),
                .gated, "disconnected → gated")
            harness.expectEqual(resizeRequestCount(s), 0)
            // Pairing (not paired): still gated.
            try s.driveToPairing()
            harness.expect(!model.controlsEnabled,
                           "pairing ≠ paired → still gated")
            harness.expectEqual(
                model.commitResize(for: rec.windowID, record: rec,
                                   size: CGSize(width: 640, height: 360)),
                .gated, "pairing → gated")
            harness.expectEqual(resizeRequestCount(s), 0,
                                "still nothing on the wire")
            // The paired-only SEND itself is the authoritative gate:
            // even a direct call sends nothing unpaired.
            harness.expect(
                !s.client.sendResizeRequest(ResizeRequest(
                    windowID: rec.windowID, clientWidthPx: 640,
                    clientHeightPx: 360)),
                "the paired-only send is the backstop gate")
            harness.expectEqual(resizeRequestCount(s), 0)
            // Paired (+ RESIZE capability): enabled.
            try s.transport.deliver(FakeSession.pairingResult(accepted: true))
            harness.expect(model.controlsEnabled,
                           "paired + RESIZE → enabled")
        },

        // MARK: Capability gate (RW-H-020 — the host's HELLO)

        .case("hostWithoutResizeCapabilityGatesTheAffordance") {
            // A host that does NOT advertise `resize` (pre-RW-H-020):
            // the affordance is disabled and NO packet is ever sent.
            let s = FakeSession.make()
            try pairedWithHostCapabilities(
                s, [.appCatalog, .launch, .multiWindow, .input,
                    .power, .auxiliaryWindows])  // no .resize
            let model = RemoteWindowResizeController(client: s.client)
            let rec = record()
            harness.expect(!model.controlsEnabled,
                           "paired but NO resize capability → " +
                           "affordance disabled (hidden/disabled in the " +
                           "UI, the model is the backstop)")
            harness.expectEqual(
                model.commitResize(for: rec.windowID, record: rec,
                                   size: CGSize(width: 640, height: 360)),
                .gated, "capability gate → no packet")
            harness.expectEqual(resizeRequestCount(s), 0,
                                "zero resize_requests to a host " +
                                "without the capability")
            // Capability honesty both ways: the SAME session with a
            // host that DOES advertise `resize` sends.
            let s2 = FakeSession.make()
            try pairedResizeHost(s2)
            let model2 = RemoteWindowResizeController(client: s2.client)
            harness.expect(model2.controlsEnabled,
                           "the RESIZE-advertising host → enabled")
            let outcome = model2.commitResize(
                for: rec.windowID, record: rec,
                size: CGSize(width: 640, height: 360))
            harness.expectEqual(outcome, .sent)
            harness.expectEqual(resizeRequestCount(s2), 1)
        },

        // MARK: Debounce — one request per resize gesture

        .case("continuousResizeYieldsOneRequestAtTheEnd") {
            let s = FakeSession.make()
            try pairedResizeHost(s)
            let model = RemoteWindowResizeController(client: s.client)
            let rec = record()
            let id = rec.windowID
            // A 100-step continuous user resize (windowDidResize fires
            // per pixel-step): EVERY step only notes the size — NO
            // packet is sent for any of them (the per-pixel anti-
            // pattern would be 100 resize_requests).
            for step in 1...100 {
                model.noteLocalResize(
                    CGSize(width: 640 + CGFloat(step),
                           height: 360 + CGFloat(step / 2)),
                    for: id)
            }
            harness.expectEqual(resizeRequestCount(s), 0,
                                "100 resize steps → ZERO packets " +
                                "(noteLocalResize never sends)")
            harness.expectEqual(model.pendingSize(for: id),
                                CGSize(width: 740, height: 410),
                                "the last noted size is held")
            // The gesture ends: the affordance commits the FINAL size
            // — exactly ONE request.
            let outcome = model.commitResize(for: id, record: rec,
                                             size: CGSize(width: 740, height: 410))
            harness.expectEqual(outcome, .sent, "the commit sends")
            harness.expectEqual(resizeRequestCount(s), 1,
                                "ONE request per resize gesture")
            if case .resizeRequest(let m)? =
                s.transport.sentEnvelopes.last?.payload {
                harness.expectEqual(m.clientWidthPx, UInt32(740),
                                    "the request carries the FINAL " +
                                    "(740), not an intermediate size")
                harness.expectEqual(m.clientHeightPx, UInt32(410))
            }
            // An unchanged re-commit WHILE THE REQUEST IS IN FLIGHT is
            // refused by the one-request-at-a-time gate (the in-flight
            // check precedes the unchanged check) — and NO duplicate
            // request goes out.
            harness.expectEqual(
                model.commitResize(for: id, record: rec,
                                   size: CGSize(width: 740, height: 410)),
                .inFlight, "in-flight → refused (no duplicate packet)")
            harness.expectEqual(resizeRequestCount(s), 1)
            // The host acks; the round trip closes.
            s.client.onResizeAck = { model.applyAck($0) }
            try deliverAck(s, ResizeAck(windowID: id, ok: true,
                                        actualWidthPx: 740,
                                        actualHeightPx: 410,
                                        errorCode: ""),
                           requestID: s.transport.sentEnvelopes.last?.requestID ?? 2)
            // NOW the same-size re-commit is the debounce-tail no-op:
            // the last committed size is unchanged — no duplicate.
            harness.expectEqual(
                model.commitResize(for: id, record: rec,
                                   size: CGSize(width: 740, height: 410)),
                .unchanged, "same size after ack → no duplicate request")
            harness.expectEqual(resizeRequestCount(s), 1)
            // A NEW gesture (a different size) sends again.
            model.noteLocalResize(CGSize(width: 800, height: 450), for: id)
            let outcome2 = model.commitResize(for: id, record: rec,
                                              size: CGSize(width: 800, height: 450))
            harness.expectEqual(outcome2, .sent)
            harness.expectEqual(resizeRequestCount(s), 2,
                                "the next gesture sends the next " +
                                "request")
        },

        // MARK: One request in flight at a time + no auto-retry

        .case("noSecondRequestWhileInFlightAndNoAutoRetry") {
            let s = FakeSession.make()
            try pairedResizeHost(s)
            let model = RemoteWindowResizeController(client: s.client)
            let rec = record()
            let id = rec.windowID
            harness.expectEqual(model.commitResize(
                for: id, record: rec,
                size: CGSize(width: 700, height: 400)), .sent)
            // While the first request is in flight (its ack pending):
            // a second commit is refused — one request at a time.
            harness.expectEqual(model.commitResize(
                for: id, record: rec,
                size: CGSize(width: 800, height: 450)),
                .inFlight, "no parallel resize request")
            harness.expectEqual(resizeRequestCount(s), 1)
            // The host acks with a CLAMPED-DOWN size (the remote
            // window's minimum tracking size is larger than requested
            // — the host clamps and reports the applied size, RW-H-020).
            s.client.onResizeAck = { model.applyAck($0) }
            let requestID = s.transport.sentEnvelopes.last?.requestID
            try deliverAck(s, ResizeAck(windowID: id, ok: true,
                                        actualWidthPx: 720,
                                        actualHeightPx: 405,
                                        errorCode: ""),
                           requestID: requestID ?? 2)
            harness.expectEqual(model.phase,
                                .reported(ResizeAck(windowID: id, ok: true,
                                                    actualWidthPx: 720,
                                                    actualHeightPx: 405,
                                                    errorCode: "")),
                                "the typed ack closes the round trip")
            expectPixels(model.appliedSize(for: id), width: 720, height: 405,
                         "the APPLIED (post-clamp) size is the local model state")
            harness.expectEqual(
                model.statusText(),
                "Remote window resized to 720 × 405 px",
                "the clamped-down applied size is surfaced (L10n)")
            // NO auto-retry: exactly one request after the ack (the
            // user retries explicitly — a fresh commit).
            harness.expectEqual(resizeRequestCount(s), 1,
                                "no automatic resend after the ack")
            // The explicit retry (the user re-invokes with the current
            // size — here a DIFFERENT size, so it commits):
            harness.expectEqual(model.commitResize(
                for: id, record: rec,
                size: CGSize(width: 800, height: 450)),
                .sent, "the explicit re-invocation commits again")
            harness.expectEqual(resizeRequestCount(s), 2)
            // ...and the SAME size again while that second request is
            // in flight (its ack pending) is refused by the
            // one-request-at-a-time gate — still NO duplicate:
            harness.expectEqual(model.commitResize(
                for: id, record: rec,
                size: CGSize(width: 800, height: 450)),
                .inFlight, "no duplicate while the second request " +
                           "is in flight")
            harness.expectEqual(resizeRequestCount(s), 2)
        },

        // MARK: Failed acks are reported honestly

        .case("failedResizeAckIsReportedWithTheErrorCode") {
            let s = FakeSession.make()
            try pairedResizeHost(s)
            let model = RemoteWindowResizeController(client: s.client)
            let rec = record()
            let id = rec.windowID
            harness.expectEqual(model.commitResize(
                for: id, record: rec,
                size: CGSize(width: 640, height: 360)), .sent)
            s.client.onResizeAck = { model.applyAck($0) }
            // The host refuses (the window is gone — `not_found`; the
            // v0.1.0 ack carries NO safe message, so the error code is
            // the honest verbatim detail).
            let requestID = s.transport.sentEnvelopes.last?.requestID
            try deliverAck(s, ResizeAck(windowID: id, ok: false,
                                        actualWidthPx: 0, actualHeightPx: 0,
                                        errorCode: "not_found"),
                           requestID: requestID ?? 2)
            harness.expect(!model.isInFlight,
                           "the failed ack ends the in-flight phase")
            harness.expect(model.lastAck?.ok == false)
            harness.expect(model.appliedSize(for: id) == nil,
                           "a failed ack applies no size")
            harness.expectEqual(model.statusText(),
                                "Resizing the remote window failed: " +
                                "not_found",
                                "the failure is reported (the host's " +
                                "error code, machine-code-as-fallback)")
        },

        // MARK: resize_ack routing (previously dropped by default:)

        .case("resizeAckRoutedPairedOnlyNotDropped") {
            let s = FakeSession.make()
            var acks: [ResizeAck] = []
            s.client.onResizeAck = { acks.append($0) }
            let id = "11111111-2222-3333-4444-555555555555"
            // BEFORE pairing: suppressed (control kinds are paired-only).
            s.client.connect(host: "10.0.0.7", port: 47987)
            s.transport.fireReady()
            try deliverAck(s, ResizeAck(windowID: id, ok: true,
                                        actualWidthPx: 640,
                                        actualHeightPx: 360),
                           requestID: 1)
            harness.expectEqual(acks.count, 0,
                                "suppressed before pairing")
            // AFTER pairing: routed (regression for the old
            // `default: break` that silently dropped this envelope).
            try pairedResizeHost(s)
            try deliverAck(s, ResizeAck(windowID: id, ok: true,
                                        actualWidthPx: 640,
                                        actualHeightPx: 360),
                           requestID: 7)
            harness.expectEqual(acks.count, 1, "routed to the callback")
            harness.expectEqual(acks.first?.windowID, id)
            harness.expect(acks.first?.ok == true)
            harness.expectEqual(acks.first?.actualWidthPx, UInt32(640))
            harness.expectEqual(acks.first?.actualHeightPx, UInt32(360))
        },

        // MARK: Session hygiene

        .case("resetClearsResizeStateOnTeardown") {
            let s = FakeSession.make()
            try pairedResizeHost(s)
            let model = RemoteWindowResizeController(client: s.client)
            let rec = record()
            let id = rec.windowID
            harness.expectEqual(model.commitResize(
                for: id, record: rec,
                size: CGSize(width: 700, height: 400)), .sent)
            s.client.onResizeAck = { model.applyAck($0) }
            let requestID = s.transport.sentEnvelopes.last?.requestID
            try deliverAck(s, ResizeAck(windowID: id, ok: true,
                                        actualWidthPx: 700,
                                        actualHeightPx: 400,
                                        errorCode: ""),
                           requestID: requestID ?? 2)
            harness.expect(model.appliedSize(for: id) != nil)
            // Session teardown (disconnect / re-pairing): no pending
            // state survives (the same hygiene as power/dismissal).
            model.reset()
            harness.expectEqual(model.phase, .idle)
            harness.expect(model.appliedSize(for: id) == nil)
            harness.expectEqual(model.lastAck, nil)
            harness.expectEqual(model.statusText(), "")
            // The lastCommitted guard also reset: the SAME size now
            // commits fresh (a new connection, a new session).
            harness.expectEqual(model.commitResize(
                for: id, record: rec,
                size: CGSize(width: 700, height: 400)), .sent,
                "after reset the same size commits again")
        },

        // MARK: Full-screen state machine

        .case("fullScreenStateTransitionsAndToggleDecision") {
            let fs = WindowFullScreenState()
            // Windowed → the toggle decision is ENTER.
            harness.expectEqual(fs.state, WindowFullScreenState.State.windowed)
            harness.expectEqual(fs.toggleDecision(),
                                WindowFullScreenState.ToggleCommand.enter,
                                "windowed → enter")
            // willEnter (the NSWindow notification) → in transition; a
            // new toggle is REFUSED (the window is already moving).
            fs.willEnterFullScreen()
            harness.expectEqual(fs.state,
                                WindowFullScreenState.State.enteringFullScreen)
            harness.expect(fs.isInTransition, "the transition is in progress")
            harness.expect(fs.toggleDecision() == nil,
                           "mid-transition → no new command")
            // didEnter → fullScreen; the decision flips to EXIT.
            fs.didEnterFullScreen()
            harness.expectEqual(fs.state, WindowFullScreenState.State.fullScreen)
            harness.expect(fs.isFullScreen, "the window is full-screen")
            harness.expectEqual(fs.toggleDecision(),
                                WindowFullScreenState.ToggleCommand.exit,
                                "fullScreen → exit")
            // Exit: willExit → in transition (refused); didExit →
            // windowed (the decision is ENTER again).
            fs.willExitFullScreen()
            harness.expectEqual(fs.state,
                                WindowFullScreenState.State.exitingFullScreen)
            harness.expect(fs.toggleDecision() == nil)
            fs.didExitFullScreen()
            harness.expectEqual(fs.state, WindowFullScreenState.State.windowed)
            harness.expectEqual(fs.toggleDecision(),
                                WindowFullScreenState.ToggleCommand.enter)
            // The notifications are the TRUTH: an out-of-band transition
            // (the user pressed the green button directly / Mission
            // Control) still converges the machine — a willEnter while
            // (stale) fullScreen is accepted, not dropped.
            fs.willEnterFullScreen()
            harness.expectEqual(fs.state,
                                WindowFullScreenState.State.enteringFullScreen,
                                "out-of-band enter is tracked")
            fs.didEnterFullScreen()
            harness.expect(fs.isFullScreen)
            // Duplicate notifications are idempotent (no-op, not an
            // error).
            fs.didEnterFullScreen()
            harness.expect(fs.isFullScreen, "duplicate didEnter is a no-op")
            fs.willEnterFullScreen()
            fs.willEnterFullScreen()
            harness.expect(fs.isInTransition,
                           "duplicate willEnter is a no-op")
            // Reset (window removal / session teardown).
            fs.didExitFullScreen()
            fs.reset()
            harness.expectEqual(fs.state, WindowFullScreenState.State.windowed)
        },

        // MARK: L10n — every new string resolves

        .case("l10nResizeAndFullScreenKeysResolve") {
            harness.expectEqual(L10n.t("video.resize.title"),
                                "Remote Window Size")
            harness.expectEqual(
                L10n.t("video.resize.hint"),
                "Resize a remote window locally to the size you want, " +
                "then ask the Windows Host to apply it. The Host may " +
                "clamp the size; the applied size is shown below.")
            harness.expectEqual(L10n.t("video.resize.button"),
                                "Resize Remote Window")
            harness.expectEqual(L10n.t("video.resize.pending"),
                                "Resizing the remote window…")
            harness.expectEqual(L10n.t("video.resize.applied"),
                                "Remote window resized to %d × %d px")
            harness.expectEqual(L10n.t("video.resize.failed"),
                                "Resizing the remote window failed: %@")
            harness.expectEqual(
                L10n.t("video.resize.unavailable"),
                "Resizing the remote window is available only while " +
                "paired with a Windows Host that supports resize")
            harness.expectEqual(L10n.t("video.fullscreen.button"),
                                "Full Screen")
            harness.expectEqual(L10n.t("video.fullscreen.exitButton"),
                                "Exit Full Screen")
            harness.expectEqual(L10n.t("video.fullscreen.unavailable"),
                                "No remote window to full-screen")
        },
    ]
}
#endif
