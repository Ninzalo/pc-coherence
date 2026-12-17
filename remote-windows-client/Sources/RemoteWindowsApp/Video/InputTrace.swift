import AppKit
import Foundation
import os.log
import RemoteWindowsCore

/// P3c DIAGNOSTIC (branch diag/p3c-coordinate-trace): the CLIENT half
/// of the env-gated per-event coordinate trace for the mouse-input
/// path. The defect under investigation: foreground clicks ARE
/// captured, forwarded, and injected on the Host, yet produce no
/// remote effect — a systematic scale/origin/DPI mapping error. These
/// traces make ONE physical click followable from the capture point
/// through the geometry snapshot IN USE to the wire payload (and the
/// re-announce reframe path that can poison the geometry snapshot).
///
/// GATE: `RWH_INPUT_TRACE=1` (exact match) enables; unset/anything
/// else = OFF (every helper returns immediately — zero log output,
/// zero behavior change). The variable is read ONCE per process
/// (`static let`): turn it on by RESTARTING the client with the
/// variable set, not by mutating the environment live.
///
/// LEVEL: os_log `.info` — the `.debug` level is UNRETRIEVABLE on this
/// setup even with `log show --debug` (saved P3c finding); `.info` IS
/// retrievable with `log show --info`.
///
/// CONTENT POLICY (structured-logs rule): coordinates, geometry,
/// window ids, and flags ONLY — never window contents, typed text, or
/// secrets. The debug gate is the explicit permission for coordinate
/// values; everything else stays excluded.
enum InputTrace {
    static let enabled: Bool =
        (ProcessInfo.processInfo.environment["RWH_INPUT_TRACE"] ?? "") == "1"

    static let log = Logger(subsystem: "com.pc-coherence.remotewindows",
                            category: "InputTrace")

    /// One captured mouse event: the view/capture point, the geometry
    /// snapshot IN USE (the letterbox fit rect + scale the mapper
    /// inverse-maps through, the frame size, the DPI percent — or
    /// `none` when no frame has been presented yet), and the wire
    /// payload actually produced (x/y + kind + button + wheel).
    static func logMouse(windowID: String, kind: RWMouseKind,
                         button: RWMouseButton, viewPoint: CGPoint,
                         viewSize: CGSize,
                         geometry: InputRenderGeometry?,
                         input: InputEvent) {
        guard enabled, case .mouse(let m) = input.input else { return }
        let fitDesc: String
        if let fit = geometry?.contentFit {
            fitDesc = "(\(Int(fit.fitRect.minX)),\(Int(fit.fitRect.minY))) "
                + "\(Int(fit.fitRect.width))x\(Int(fit.fitRect.height))"
                + " scale=\(String(format: "%.4f", fit.scaleFactor))"
        } else {
            fitDesc = "none"
        }
        log.info("""
            mouse.capture window=\(windowID, privacy: .public) \
            kind=\(kind.rawValue, privacy: .public) \
            button=\(button.rawValue, privacy: .public) \
            view_pt=(\(Int(viewPoint.x)),\(Int(viewPoint.y)), privacy: .public) \
            view_size=\(Int(viewSize.width))x\(Int(viewSize.height), privacy: .public) \
            fit=\(fitDesc, privacy: .public) \
            frame=\(Int(geometry?.frameSize.width ?? 0))x\(Int(geometry?.frameSize.height ?? 0), privacy: .public) \
            dpi=\(geometry?.dpiScalePercent ?? 0, privacy: .public) \
            wire=(\(m.x),\(m.y), privacy: .public) \
            wheel=\(m.wheelDelta, privacy: .public)
            """)
    }

    /// The wire payload ACTUALLY SENT (post routing gate): the client
    /// half of the end-to-end correlation with the Host's
    /// `input.trace` line (same window id + same wire x/y).
    static func logSend(windowID: String, input: InputEvent) {
        guard enabled, case .mouse(let m) = input.input else { return }
        log.info("""
            mouse.send window=\(windowID, privacy: .public) \
            kind=\(m.kind.rawValue, privacy: .public) \
            button=\(m.button.rawValue, privacy: .public) \
            wire=(\(m.x),\(m.y), privacy: .public) \
            wheel=\(m.wheelDelta, privacy: .public)
            """)
    }

    /// A mouse event the routing gate DROPPED (unpaired / no plan /
    /// modally blocked): rules the client out when the Host shows no
    /// `input.trace` line for a captured event.
    static func logDrop(windowID: String, input: InputEvent,
                        paired: Bool,
                        decision: RemoteInputDecision?) {
        guard enabled, case .mouse(let m) = input.input else { return }
        log.info("""
            mouse.drop window=\(windowID, privacy: .public) \
            paired=\(paired, privacy: .public) \
            decision=\(decision.map { String(describing: $0) } ?? "noplan", privacy: .public) \
            kind=\(m.kind.rawValue, privacy: .public) \
            wire=(\(m.x),\(m.y), privacy: .public)
            """)
    }

    /// A re-announce reframe of a video window (RW-C-007 / RW-H-017):
    /// APPLIED (with the window's ACTUAL post-setFrame content rect —
    /// a reframe toward primary-screen geometry while the window lives
    /// on another display is the stale-geometry suspect) or BLOCKED by
    /// the P5/D1e fullscreen guard (the window keeps its CURRENT frame
    /// while the Host may believe it moved).
    static func logReframe(windowID: String, target: NSRect,
                           blocked: Bool,
                           actualContent: NSRect? = nil) {
        guard enabled else { return }
        let targetDesc = "(\(Int(target.origin.x)),\(Int(target.origin.y))) "
            + "\(Int(target.width))x\(Int(target.height))"
        if blocked {
            log.info("""
                window.reframe_blocked window=\(windowID, privacy: .public) \
                target=\(targetDesc, privacy: .public)
                """)
        } else {
            let actual = actualContent.map {
                "(\(Int($0.origin.x)),\(Int($0.origin.y))) "
                    + "\(Int($0.width))x\(Int($0.height))"
            } ?? "unknown"
            log.info("""
                window.reframe_applied window=\(windowID, privacy: .public) \
                target=\(targetDesc, privacy: .public) \
                actual_content=\(actual, privacy: .public)
                """)
        }
    }
}