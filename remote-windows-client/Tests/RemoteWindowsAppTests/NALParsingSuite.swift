// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

/// NAL parsing regression tests for `VideoPipeline.parseNalUnits` and
/// `annexBToAVCC` (RW-C-006).
///
/// Why this suite exists: the production host encodes H.264 in Annex-B
/// with 4-byte start codes (0x00000001). The original `parseNalUnits`
/// normalized only the FIRST 4-byte code to 3-byte; every later 4-byte
/// code matched its last 3 bytes (0x000001), so the code's leading zero
/// was appended to the preceding NAL — corrupting the SPS/PPS the
/// format description is built from and failing every decode. The probe
/// loopback fixture (x264 output, all 4-byte codes) reproduced the bug
/// before the fix; these cases pin the fix.
enum NALParsingSuite {
    static let sps: [UInt8] = [0x67, 0xAA, 0xBB]
    static let pps: [UInt8] = [0x68, 0xCC, 0xDD]
    static let slice: [UInt8] = [0x65, 0x11, 0x22]

    static let cases: [Harness.Case] = [
        .case("parseNalUnits: all 3-byte start codes") {
            let bytes: [UInt8] =
                [0x00, 0x00, 0x01] + sps +
                [0x00, 0x00, 0x01] + pps +
                [0x00, 0x00, 0x01] + slice
            let parsed = VideoPipeline.parseNalUnits(Data(bytes))
            harness.expectEqual(parsed.sps, Data(sps), "SPS mismatch")
            harness.expectEqual(parsed.pps, Data(pps), "PPS mismatch")
            harness.expect(parsed.hasIDR, "IDR slice not detected")
        },
        .case("parseNalUnits: all 4-byte start codes (regression)") {
            let bytes: [UInt8] =
                [0x00, 0x00, 0x00, 0x01] + sps +
                [0x00, 0x00, 0x00, 0x01] + pps +
                [0x00, 0x00, 0x00, 0x01] + slice
            let parsed = VideoPipeline.parseNalUnits(Data(bytes))
            harness.expectEqual(parsed.sps, Data(sps),
                          "SPS must not absorb the leading zero of the next 4-byte start code")
            harness.expectEqual(parsed.pps, Data(pps),
                          "PPS must not absorb the leading zero of the next 4-byte start code")
            harness.expect(parsed.hasIDR, "IDR slice not detected")
        },
        .case("parseNalUnits: mixed 3- and 4-byte start codes") {
            let bytes: [UInt8] =
                [0x00, 0x00, 0x00, 0x01] + sps +
                [0x00, 0x00, 0x01] + pps +
                [0x00, 0x00, 0x00, 0x01] + slice
            let parsed = VideoPipeline.parseNalUnits(Data(bytes))
            harness.expectEqual(parsed.sps, Data(sps), "SPS mismatch")
            harness.expectEqual(parsed.pps, Data(pps), "PPS mismatch")
            harness.expect(parsed.hasIDR, "IDR slice not detected")
        },
        .case("annexBToAVCC: 4-byte start codes become length-prefixed units") {
            let bytes: [UInt8] =
                [0x00, 0x00, 0x00, 0x01] + sps +
                [0x00, 0x00, 0x00, 0x01] + pps
            let expected: [UInt8] =
                [0x00, 0x00, 0x00, 0x03] + sps +
                [0x00, 0x00, 0x00, 0x03] + pps
            harness.expectEqual(VideoPipeline.annexBToAVCC(Data(bytes)), Data(expected),
                          "AVCC conversion mismatch")
        },
    ]
}
#endif
