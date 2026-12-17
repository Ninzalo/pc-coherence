// DEBUG-ONLY (packet P5, role C-WINDOWS): regression guards for the
// fullscreen-exit window-degradation defect (D1e probe, 2026-12-16,
// pc-coherence-diag/d1e_fullscreen_exit.md).
//
// Defect: entering and then exiting AppKit fullscreen on a video
// window degraded the window — after the exit it came back WITHOUT its
// titlebar and/or at the bare content-rect size/position (observed
// 452×354 = 678×531 ÷ 1.5, the raw RemoteWindowGeometry content rect),
// which blocked the window-move test. Two cooperating CLIENT-side gaps
// (the Windows Host is exonerated — purely client-side):
//
// 1. NO exit-restore contract — fullscreen is delegated to
//    NSWindow.toggleFullScreen, but nothing about the pre-fullscreen
//    window is saved on enter (windowWillEnterFullScreen) nor
//    re-asserted on exit (windowDidExitFullScreen only fed the state
//    machine + refreshed the button), so the exit depended 100% on
//    AppKit's internal restore surviving an uninterrupted transition.
// 2. UNGUARDED geometry reframe — VideoSurfaceView.update(title:
//    frame:) calls window.setFrame(window.frameRect(forContentRect:))
//    with no fullscreen guard, driven by every host re-announce /
//    window_update / applyPresentationPlan. frameRect(forContentRect:)
//    only adds the titlebar while the window is titled, so a reframe
//    landing during/after the exit transition reset the window to the
//    bare content rect (titlebar loss + reposition) and corrupted the
//    transition.
//
// WHY SOURCE-SHAPE PINS (house method — FIX-DECODE-OFF-MAIN 356a9fa,
// FIX-HOST-DPI-AWARENESS e584dc7): the defect lives in the App
// executable target (AppController.swift + VideoSurfaceView.swift);
// the test runner depends only on RemoteWindowsCore and CANNOT import
// the App executable target, and the real NSWindow fullscreen
// transition needs a live display (NOT RUN headless — CLT-only
// machine). The discriminating evidence is therefore a source-shape
// pin on the defect sites: it FAILS against the pre-fix shape (no
// enter capture; no exit restore; unguarded setFrame) and passes
// post-fix. The behavioral contract (the save/restore round-trip and
// the reframe guard through the REAL WindowFullScreenState type) is
// pinned by the cases added with the fix — the Core API they exercise
// did not exist pre-fix, so a behavioral RED in a COMPILING
// configuration is not possible for this App-target defect.
//
// CASES (1-4 are the pre-fix source-shape discriminators; 5-6 are the
// behavioral contract guards through the real Core type, added with
// the fix):
// 1. fullscreenEnterSavesThePreFullScreenWindow — capture half.
// 2. fullscreenExitRestoresTheSavedPreFullScreenWindow — assert half.
// 3. geometryReframeIsGuardedAgainstFullScreenState — the reframe guard.
// 4. reframeGuardIsWiredToThePerWindowFullScreenState — the wiring.
// 5. exitRestoreContractRoundTripsTheSavedSnapshot — behavioral: the
//    state captured on enter is EXACTLY what gets re-asserted on exit
//    (first-save-wins, consume-on-exit, fresh capture next episode).
// 6. reframeGuardBlocksFullScreenAndTransitionStates — behavioral: the
//    guard truth table (allowed ONLY when windowed) + reset hygiene.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

enum FullScreenExitRestoreSuite {
    // MARK: source-shape helpers

    /// Locate a production source file via #filePath (compile-time
    /// absolute path — CWD-independent). The test runner cannot import
    /// the App executable target, so the defect sites are pinned at
    /// the source level.
    static func sourceFile(_ relativePath: String) -> String? {
        let testsDir = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
        let packageRoot = testsDir.deletingLastPathComponent()
            .deletingLastPathComponent()
        let url = packageRoot.appendingPathComponent(relativePath)
        return try? String(contentsOf: url, encoding: .utf8)
    }

    static func appControllerSource() -> String? {
        sourceFile("Sources/RemoteWindowsApp/App/AppController.swift")
    }

    static func videoSurfaceViewSource() -> String? {
        sourceFile("Sources/RemoteWindowsApp/Video/VideoSurfaceView.swift")
    }

    /// Extract the body of the first function whose signature contains
    /// `signature` via depth-counted braces (line comments and string
    /// literals skipped; the pinned regions carry no block comments).
    /// Returns the text from after the signature through the matching
    /// close brace. Returns nil when the signature or the matching
    /// close is absent — callers treat that as a pin failure (the site
    /// moved and must be re-pinned, not silently skipped).
    static func funcBody(_ source: String, signature: String) -> String? {
        guard let marker = source.range(of: signature) else { return nil }
        var idx = marker.upperBound
        while idx < source.endIndex, source[idx] != "{" {
            idx = source.index(after: idx)
        }
        guard idx < source.endIndex else { return nil }
        var depth = 1
        var inString = false
        var inLineComment = false
        idx = source.index(after: idx)
        while idx < source.endIndex {
            let c = source[idx]
            if inLineComment {
                if c == "\n" { inLineComment = false }
            } else if inString {
                if c == "\\" {
                    idx = source.index(after: idx)
                } else if c == "\"" {
                    inString = false
                }
            } else {
                if c == "\"" {
                    inString = true
                } else if c == "/" {
                    let next = source.index(after: idx)
                    if next < source.endIndex && source[next] == "/" {
                        inLineComment = true
                    }
                } else if c == "{" {
                    depth += 1
                } else if c == "}" {
                    depth -= 1
                    if depth == 0 {
                        return String(source[marker.upperBound..<idx])
                    }
                }
            }
            idx = source.index(after: idx)
        }
        return nil
    }

    // MARK: cases

    static let cases: [Harness.Case] = [
        .case("fullscreenEnterSavesThePreFullScreenWindow") {
            // P5 (D1e) exit-restore contract, CAPTURE half.
            // PRE-FIX: FAILS — windowWillEnterFullScreen only feeds the
            // state machine + refreshes the button; nothing about the
            // pre-fullscreen window is saved, so the exit has no
            // restore target.
            guard let source = appControllerSource() else {
                try harness.fail("cannot read AppController.swift via #filePath — "
                    + "the source-shape pin cannot run (re-pin, do not skip)")
            }
            guard let body = funcBody(source,
                                      signature: "func windowWillEnterFullScreen(_ notification: Notification)") else {
                try harness.fail("windowWillEnterFullScreen not found in "
                    + "AppController.swift — the fullscreen enter handler "
                    + "moved; re-pin this guard")
            }
            harness.expect(body.contains("willEnterFullScreen"),
                "the enter handler must still feed the state machine "
                + "(existing FR-04 contract)")
            harness.expectEqual(body.contains("savePreFullScreen"), true,
                "windowWillEnterFullScreen must SAVE the pre-fullscreen "
                + "frame + styleMask + titlebar visibility (P5 exit-restore "
                + "contract, capture half); pre-fix nothing is saved — "
                + "expected savePreFullScreen, got absence")
        },
        .case("fullscreenExitRestoresTheSavedPreFullScreenWindow") {
            // P5 (D1e) exit-restore contract, ASSERT half.
            // PRE-FIX: FAILS — windowDidExitFullScreen only feeds the
            // state machine + refreshes the button; the post-exit
            // window keeps whatever AppKit left (often the bare content
            // rect: titlebar loss + wrong size/position, D1e).
            guard let source = appControllerSource() else {
                try harness.fail("cannot read AppController.swift via #filePath — "
                    + "the source-shape pin cannot run (re-pin, do not skip)")
            }
            guard let body = funcBody(source,
                                      signature: "func windowDidExitFullScreen(_ notification: Notification)") else {
                try harness.fail("windowDidExitFullScreen not found in "
                    + "AppController.swift — the fullscreen exit handler "
                    + "moved; re-pin this guard")
            }
            harness.expect(body.contains("didExitFullScreen"),
                "the exit handler must still feed the state machine "
                + "(existing FR-04 contract)")
            harness.expectEqual(body.contains("takePreFullScreenRestore"), true,
                "windowDidExitFullScreen must consume the saved pre-"
                + "fullscreen snapshot (P5 exit-restore contract, assert "
                + "half); pre-fix nothing is restored — expected "
                + "takePreFullScreenRestore, got absence")
            harness.expectEqual(body.contains("setFrame"), true,
                "the exit must re-assert the saved FRAME rect (titlebar-"
                + "included); pre-fix the post-exit window keeps "
                + "AppKit's possibly-degraded frame")
            harness.expectEqual(body.contains("styleMask"), true,
                "the exit must re-assert the saved styleMask (titled "
                + "chrome); pre-fix the titlebar can be gone after exit")
            harness.expectEqual(body.contains("redrawLastFrame"), true,
                "the exit must re-render ONE clean frame at the restored "
                + "content size (P5 render hygiene); pre-fix a stale/"
                + "partial transition frame can persist")
        },
        .case("geometryReframeIsGuardedAgainstFullScreenState") {
            // P5 (D1e) unguarded-reframe fix, VideoSurfaceView side.
            // PRE-FIX: FAILS — update(title:frame:) calls setFrame
            // UNGUARDED: frameRect(forContentRect:) returns the bare
            // content rect against a borderless/full-screen window, so
            // a host re-announce landing during/after the exit
            // transition resets the window (titlebar loss +
            // reposition) and corrupts the transition.
            guard let source = videoSurfaceViewSource() else {
                try harness.fail("cannot read VideoSurfaceView.swift via #filePath — "
                    + "the source-shape pin cannot run (re-pin, do not skip)")
            }
            guard let body = funcBody(source,
                                      signature: "func update(title: String? = nil, frame: NSRect? = nil)") else {
                try harness.fail("update(title:frame:) not found in "
                    + "VideoSurfaceView.swift — the geometry reframe path "
                    + "moved; re-pin this guard")
            }
            harness.expect(body.contains("setFrame"),
                "the windowed reframe path must still setFrame (host "
                + "geometry tracking is the existing contract)")
            harness.expectEqual(body.contains("geometryReframeGuard"), true,
                "update(frame:) must consult the fullscreen guard before "
                + "setFrame (P5); pre-fix it calls setFrame "
                + "frameRect(forContentRect:) UNGUARDED — expected "
                + "geometryReframeGuard, got absence")
            if let guardRange = body.range(of: "geometryReframeGuard"),
               let setFrameRange = body.range(of: "setFrame") {
                harness.expect(guardRange.lowerBound < setFrameRange.lowerBound,
                    "the guard must be checked BEFORE setFrame — a "
                    + "post-hoc check cannot prevent the reframe")
            }
        },
        .case("reframeGuardIsWiredToThePerWindowFullScreenState") {
            // P5 (D1e): the guard must read the SAME per-window
            // WindowFullScreenState the delegate notifications feed
            // (wired at surface creation in handleWindowAnnounce).
            // PRE-FIX: FAILS — no guard exists to wire.
            guard let source = appControllerSource() else {
                try harness.fail("cannot read AppController.swift via #filePath — "
                    + "the source-shape pin cannot run (re-pin, do not skip)")
            }
            harness.expectEqual(source.contains("geometryReframeGuard ="), true,
                "the AppController must wire the surface's reframe guard "
                + "at creation; pre-fix no guard exists to wire")
            harness.expectEqual(source.contains("allowsGeometryReframe"), true,
                "the wired guard must consult the window's fullscreen "
                + "state (allowsGeometryReframe: false while .fullScreen "
                + "or in transition)")
        },
        .case("exitRestoreContractRoundTripsTheSavedSnapshot") {
            // Behavioral contract through the REAL WindowFullScreenState
            // (P5/D1e): the state captured on enter is EXACTLY what gets
            // re-asserted on exit — the exit-restore contract itself.
            let fs = WindowFullScreenState()
            // The pre-fullscreen window state (the D1e window shape:
            // 678×531 content + the 28pt titlebar = the 559 frame).
            let pre = PreFullScreenSnapshot(
                frame: CGRect(x: 100, y: 200, width: 678, height: 559),
                styleMaskRawValue: 0b1111,
                titlebarVisible: true)
            // ENTER: capture, then the delegate-fed transitions.
            fs.savePreFullScreen(pre)
            fs.willEnterFullScreen()
            fs.didEnterFullScreen()
            // A duplicate/out-of-band willEnter DURING the episode must
            // NOT overwrite the saved snapshot with the transitioning
            // (full-screen-sized) frame — first-save-wins.
            fs.savePreFullScreen(PreFullScreenSnapshot(
                frame: CGRect(x: 0, y: 0, width: 2560, height: 1440),
                styleMaskRawValue: 0,
                titlebarVisible: false))
            // EXIT: the delegate-fed transitions, then the restore is
            // consumed — and it is EXACTLY the pre-fullscreen snapshot.
            fs.willExitFullScreen()
            fs.didExitFullScreen()
            let restored = fs.takePreFullScreenRestore()
            harness.expectEqual(restored, pre,
                "the exit re-asserts EXACTLY the pre-fullscreen snapshot "
                + "captured on enter (frame + styleMask + titlebar); a "
                + "duplicate willEnter must not corrupt the restore target")
            harness.expectEqual(restored?.frame, pre.frame,
                "the restored frame rect is the saved (titlebar-included) frame")
            harness.expectEqual(restored?.titlebarVisible, true,
                "the restored snapshot records the titlebar as visible")
            harness.expect(fs.takePreFullScreenRestore() == nil,
                "the snapshot is CONSUMED on exit — no stale restore target")
            // A fresh enter episode captures a fresh windowed state.
            let pre2 = PreFullScreenSnapshot(
                frame: CGRect(x: 50, y: 60, width: 800, height: 628),
                styleMaskRawValue: 0b1111,
                titlebarVisible: true)
            fs.savePreFullScreen(pre2)
            harness.expectEqual(fs.takePreFullScreenRestore(), pre2,
                "the next enter captures the next windowed state")
        },
        .case("reframeGuardBlocksFullScreenAndTransitionStates") {
            // Behavioral contract through the REAL WindowFullScreenState
            // (P5/D1e): the geometry-reframe guard — the host-geometry
            // reframe path must NOT setFrame while the window is
            // full-screen or mid-transition (the unguarded setFrame IS
            // the degradation), and must be allowed when windowed.
            let fs = WindowFullScreenState()
            harness.expectEqual(fs.allowsGeometryReframe, true,
                "windowed → reframe allowed")
            fs.willEnterFullScreen()
            harness.expectEqual(fs.allowsGeometryReframe, false,
                "enteringFullScreen → reframe BLOCKED")
            fs.didEnterFullScreen()
            harness.expectEqual(fs.allowsGeometryReframe, false,
                "fullScreen → reframe BLOCKED")
            fs.willExitFullScreen()
            harness.expectEqual(fs.allowsGeometryReframe, false,
                "exitingFullScreen → reframe BLOCKED")
            fs.didExitFullScreen()
            harness.expectEqual(fs.allowsGeometryReframe, true,
                "windowed after exit → reframe allowed again")
            // Teardown hygiene: reset (window removal / session
            // teardown) clears the pending restore too — no state
            // outlives the window it describes.
            fs.savePreFullScreen(PreFullScreenSnapshot(
                frame: .zero, styleMaskRawValue: 0b1111, titlebarVisible: true))
            fs.reset()
            harness.expect(fs.takePreFullScreenRestore() == nil,
                "reset clears the pending restore (no state outlives the window)")
            harness.expectEqual(fs.allowsGeometryReframe, true,
                "reset → windowed → reframe allowed")
        },
    ]
}
#endif