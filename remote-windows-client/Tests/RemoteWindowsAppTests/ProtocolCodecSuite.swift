// DEBUG-ONLY (task RW-C-017, role C-FOUND): this file belongs to the
// dev-only assertion-harness runner, which uses `@testable import
// RemoteWindowsCore`; SwiftPM passes -enable-testing only in the
// debug configuration, so this file is compiled out of release
// builds and main.swift compiles an honest stub instead — the
// FULL `swift build -c release` (all targets) passes.
#if DEBUG
import Foundation
@testable import RemoteWindowsCore

enum ProtocolCodecSuite {
    private static let uuid = "7c9e6679-7425-40de-944b-e07fc1f90ae7"

    static let cases: [Harness.Case] = [
        .case("roundTripHello") {
            let e = Envelope(kind: .hello, payload: .hello(Hello(
                productName: "macos-client", appVersion: "0.1.0",
                capabilities: [.appCatalog, .input, .resize])))
            let back = try ProtocolCodec.decodeEnvelope(try ProtocolCodec.encode(e))
            harness.expectEqual(back, e)
        },
        .case("roundTripWindowAnnounceAuxiliary") {
            let parent = "11111111-2222-4333-8444-555555555555"
            let e = Envelope(kind: .windowAnnounce, payload: .windowAnnounce(WindowAnnounce(
                windowID: uuid, applicationSessionID: "sess-0001",
                parentWindowID: parent, role: .filePicker, modal: true,
                visible: true, zOrder: 5, title: "Open", x: 100, y: 200,
                widthPx: 800, heightPx: 600, dpiScalePercent: 150,
                state: .normal)))
            let back = try ProtocolCodec.decodeEnvelope(try ProtocolCodec.encode(e))
            harness.expectEqual(back, e)
        },
        .case("roundTripInputKeyEventWithSequence") {
            let e = Envelope(kind: .inputEvent, sequence: 42,
                             payload: .inputEvent(InputEvent(windowID: uuid,
                                                              input: .key(KeyInput(
                                                                  windowsVk: 0x0C, // C
                                                                  modifierBits: 0x2, // control
                                                                  keyDown: true)))))
            let back = try ProtocolCodec.decodeEnvelope(try ProtocolCodec.encode(e))
            harness.expectEqual(back, e)
            harness.expectEqual(back.sequence, 42)
        },
        .case("roundTripPowerRequest") {
            let e = Envelope(kind: .systemPowerRequest, requestID: 7, sequence: 1,
                             payload: .systemPowerRequest(SystemPowerRequest(action: .sleep)))
            let back = try ProtocolCodec.decodeEnvelope(try ProtocolCodec.encode(e))
            harness.expectEqual(back, e)
        },
        .case("roundTripAppCatalog") {
            let e = Envelope(kind: .appCatalog, requestID: 3, payload: .appCatalog(AppCatalog(
                catalogRevision: 2,
                entries: [
                    AppEntry(appID: "explorer", displayName: "File Explorer",
                             type: .win32Shortcut, available: true),
                    AppEntry(appID: "user-added_1", displayName: "My Tool",
                             type: .userAdded, iconRef: "icon:1", available: false),
                ])))
            let back = try ProtocolCodec.decodeEnvelope(try ProtocolCodec.encode(e))
            harness.expectEqual(back, e)
        },
        .case("unknownFieldsIgnored") {
            let json = """
            {"schema_major":1,"schema_minor":0,"kind":"heartbeat","unknown_field":123,
             "payload":{"sender_time_ms":5,"also_unknown":true}}
            """.data(using: .utf8)!
            let e = try ProtocolCodec.decodeEnvelope(json)
            harness.expectEqual(e.payload, .heartbeat(Heartbeat(senderTimeMs: 5)))
            harness.expect(ProtocolValidation.validate(e).ok)
        },
        .case("absentOptionalsDecodeAsNil") {
            let json = """
            {"schema_major":1,"schema_minor":0,"kind":"launch_result","request_id":9,
             "payload":{"app_id":"a0123456789abcdef","state":"accepted"}}
            """.data(using: .utf8)!
            let e = try ProtocolCodec.decodeEnvelope(json)
            guard case .launchResult(let m) = e.payload else {
                try harness.fail("wrong payload type")
            }
            harness.expect(m.applicationSessionID == nil)
            harness.expectEqual(m.errorCode, "")
        },
        .case("malformedJsonRejected") {
            harness.expectCodecError("malformed_json") {
                try ProtocolCodec.decodeEnvelope(Data("not json".utf8))
            }
            harness.expectCodecError("malformed_json") {
                try ProtocolCodec.decodeEnvelope(Data("[1,2]".utf8))
            }
        },
        .case("unknownKindRejected") {
            let json = """
            {"schema_major":1,"schema_minor":0,"kind":"bogus","payload":{}}
            """.data(using: .utf8)!
            harness.expectCodecError("unknown_kind") {
                try ProtocolCodec.decodeEnvelope(json)
            }
        },
        .case("badUuidRejectedAtDecode") {
            let json = """
            {"schema_major":1,"schema_minor":0,"kind":"window_remove",
             "payload":{"window_id":"nope","reason":"closed"}}
            """.data(using: .utf8)!
            harness.expectCodecError("bad_uuid") {
                try ProtocolCodec.decodeEnvelope(json)
            }
        },
        .case("titleTooLongRejectedAtDecode") {
            let longTitle = String(repeating: "x", count: 513)
            let json = """
            {"schema_major":1,"schema_minor":0,"kind":"window_update",
             "payload":{"window_id":"\(uuid)","title":"\(longTitle)"}}
            """.data(using: .utf8)!
            harness.expectCodecError("title_too_long") {
                try ProtocolCodec.decodeEnvelope(json)
            }
        },
        .case("badOneofRejected") {
            let both = """
            {"schema_major":1,"schema_minor":0,"kind":"input_event","sequence":1,
             "payload":{"window_id":"\(uuid)",
                        "mouse":{"kind":"move","x":1,"y":2},
                        "key":{"windows_vk":1,"key_down":true}}}
            """.data(using: .utf8)!
            harness.expectCodecError("bad_oneof") {
                try ProtocolCodec.decodeEnvelope(both)
            }
            let neither = """
            {"schema_major":1,"schema_minor":0,"kind":"input_event","sequence":1,
             "payload":{"window_id":"\(uuid)"}}
            """.data(using: .utf8)!
            harness.expectCodecError("bad_oneof") {
                try ProtocolCodec.decodeEnvelope(neither)
            }
        },
        .case("fieldTypeRejected") {
            let json = """
            {"schema_major":1,"schema_minor":0,"kind":"heartbeat","payload":{"sender_time_ms":"5"}}
            """.data(using: .utf8)!
            harness.expectCodecError("field_type") {
                try ProtocolCodec.decodeEnvelope(json)
            }
        },
        .case("intOverflowRejected") {
            let json = """
            {"schema_major":1,"schema_minor":0,"kind":"resize_request","request_id":1,"sequence":1,
             "payload":{"window_id":"\(uuid)","client_width_px":4294967296,"client_height_px":10}}
            """.data(using: .utf8)!
            harness.expectCodecError("int_overflow") {
                try ProtocolCodec.decodeEnvelope(json)
            }
        },
        .case("unknownEnumRejected") {
            let json = """
            {"schema_major":1,"schema_minor":0,"kind":"system_power_request","request_id":1,"sequence":1,
             "payload":{"action":"reboot"}}
            """.data(using: .utf8)!
            harness.expectCodecError("invalid_enum") {
                try ProtocolCodec.decodeEnvelope(json)
            }
        },
        .case("validationRejectsSchemaMajorMismatch") {
            let e = Envelope(schemaMajor: 2, kind: .heartbeat,
                             payload: .heartbeat(Heartbeat(senderTimeMs: 1)))
            let r = ProtocolValidation.validate(e)
            harness.expect(!r.ok)
            harness.expectEqual(r.errorCode, "schema_major_must_be_1")
        },
        .case("validationRequiresRequestAndSequence") {
            let noReq = Envelope(kind: .launchApp,
                                 payload: .launchApp(LaunchApp(appID: "explorer")))
            harness.expectEqual(ProtocolValidation.validate(noReq).errorCode,
                                "missing_request_id")
            let noSeq = Envelope(kind: .inputEvent, sequence: nil,
                                 payload: .inputEvent(InputEvent(windowID: uuid,
                                                                 input: .key(KeyInput(
                                                                     windowsVk: 1, keyDown: true)))))
            harness.expectEqual(ProtocolValidation.validate(noSeq).errorCode,
                                "missing_sequence")
        },
        .case("validationRejectsUnspecifiedEnums") {
            let e = Envelope(kind: .windowRemove,
                             payload: .windowRemove(WindowRemove(windowID: uuid,
                                                                 reason: .unspecified)))
            harness.expectEqual(ProtocolValidation.validate(e).errorCode, "invalid_enum")
        },
        .case("validationRejectsWindowUpdateWithoutChange") {
            let e = Envelope(kind: .windowUpdate,
                             payload: .windowUpdate(WindowUpdate(windowID: uuid)))
            harness.expectEqual(ProtocolValidation.validate(e).errorCode, "empty_payload")
        },
        .case("validationRejectsFpsOutOfRange") {
            let e = Envelope(kind: .frameRateRequest, requestID: 1,
                             payload: .frameRateRequest(FrameRateRequest(
                                 windowID: uuid, targetFps: 241, reason: .focusChanged)))
            harness.expectEqual(ProtocolValidation.validate(e).errorCode, "fps_out_of_range")
        },

        // MARK: - FR-12 close_app / close_app_result (schema 0.2.0)

        .case("roundTripCloseAppWithSession") {
            let e = Envelope(kind: .closeApp, requestID: 11,
                             payload: .closeApp(CloseApp(
                                 appID: "a0123456789abcdef",
                                 applicationSessionID: "a1b2c3d4e5f64a7b8c9d0e1f2a3b4c5d")))
            let back = try ProtocolCodec.decodeEnvelope(try ProtocolCodec.encode(e))
            harness.expectEqual(back, e)
            // Presence semantics: the session id is EMITTED when present…
            let json = String(data: try ProtocolCodec.encode(e), encoding: .utf8)!
            harness.expect(json.contains("\"application_session_id\""))
            harness.expect(ProtocolValidation.validate(e).ok)
        },
        .case("roundTripCloseAppAbsentSessionStaysAbsent") {
            let e = Envelope(kind: .closeApp, requestID: 12,
                             payload: .closeApp(CloseApp(appID: "a0123456789abcdef")))
            let back = try ProtocolCodec.decodeEnvelope(try ProtocolCodec.encode(e))
            harness.expectEqual(back, e)
            // …and ABSENT on the wire when the client does not know it
            // (absence = no constraint — never an empty string).
            let json = String(data: try ProtocolCodec.encode(e), encoding: .utf8)!
            harness.expect(!json.contains("application_session_id"),
                           "absent session id must stay absent on the wire")
            guard case .closeApp(let m) = back.payload else {
                try harness.fail("expected the close_app payload")
            }
            harness.expect(m.applicationSessionID == nil)
            harness.expect(ProtocolValidation.validate(e).ok)
        },
        .case("roundTripCloseAppResult") {
            let e = Envelope(kind: .closeAppResult, requestID: 11,
                             payload: .closeAppResult(CloseAppResult(
                                 appID: "a0123456789abcdef", ok: false,
                                 errorCode: "close_refused",
                                 safeMessage: "The application did not exit within the close wait")))
            let back = try ProtocolCodec.decodeEnvelope(try ProtocolCodec.encode(e))
            harness.expectEqual(back, e)
            // ok = true shape: error_code / safe_message omitted on
            // the wire (empty on success per §11).
            let okE = Envelope(kind: .closeAppResult, requestID: 12,
                               payload: .closeAppResult(CloseAppResult(
                                   appID: "a0123456789abcdef", ok: true)))
            let okBack = try ProtocolCodec.decodeEnvelope(try ProtocolCodec.encode(okE))
            harness.expectEqual(okBack, okE)
            let okJson = String(data: try ProtocolCodec.encode(okE), encoding: .utf8)!
            harness.expect(!okJson.contains("error_code"))
            harness.expect(!okJson.contains("safe_message"))
            guard case .closeAppResult(let m) = okBack.payload else {
                try harness.fail("expected the close_app_result payload")
            }
            harness.expect(m.errorCode.isEmpty)
            harness.expect(m.safeMessage.isEmpty)
            harness.expect(ProtocolValidation.validate(okBack).ok)
        },
        .case("closeAppValidationLimits") {
            // session_id > 64 chars → invalid_session_id (the host's
            // bound; the 65-char shape is the shared golden vector
            // invalid_close_app_oversized_session_id.json).
            let longSession = String(repeating: "a", count: 65)
            let badSession = Envelope(kind: .closeApp, requestID: 1,
                                      payload: .closeApp(CloseApp(
                                          appID: "a0123456789abcdef",
                                          applicationSessionID: longSession)))
            let badSessionResult = ProtocolValidation.validate(badSession)
            harness.expect(!badSessionResult.ok)
            harness.expectEqual(badSessionResult.errorCode, "invalid_session_id")
            // An EMPTY session id (present but empty) is also illegal
            // (the host rule: non-empty, <= 64).
            let emptySession = Envelope(kind: .closeApp, requestID: 1,
                                        payload: .closeApp(CloseApp(
                                            appID: "a0123456789abcdef",
                                            applicationSessionID: "")))
            harness.expectEqual(ProtocolValidation.validate(emptySession).errorCode,
                                "invalid_session_id")
            // A bad app_id (not ^[A-Za-z0-9][A-Za-z0-9_-]{0,127}$).
            let badApp = Envelope(kind: .closeApp, requestID: 1,
                                  payload: .closeApp(CloseApp(appID: "-bad")))
            harness.expectEqual(ProtocolValidation.validate(badApp).errorCode,
                                "invalid_app_id")
            // close_app is a request: request_id is required…
            let noReq = Envelope(kind: .closeApp,
                                 payload: .closeApp(CloseApp(appID: "a0123456789abcdef")))
            harness.expectEqual(ProtocolValidation.validate(noReq).errorCode,
                                "missing_request_id")
            // …and close_app_result must ECHO one.
            let noReqResult = Envelope(kind: .closeAppResult,
                                       payload: .closeAppResult(CloseAppResult(
                                           appID: "a0123456789abcdef", ok: true)))
            harness.expectEqual(ProtocolValidation.validate(noReqResult).errorCode,
                                "missing_request_id")
            // result: error_code > 64 → invalid_error_code.
            let badCode = Envelope(kind: .closeAppResult, requestID: 1,
                                   payload: .closeAppResult(CloseAppResult(
                                       appID: "a0123456789abcdef", ok: false,
                                       errorCode: String(repeating: "x", count: 65))))
            harness.expectEqual(ProtocolValidation.validate(badCode).errorCode,
                                "invalid_error_code")
            // result: safe_message > 256 code points →
            // invalid_safe_message (the host's kMaxSafeMsg).
            let badMsg = Envelope(kind: .closeAppResult, requestID: 1,
                                  payload: .closeAppResult(CloseAppResult(
                                      appID: "a0123456789abcdef", ok: false,
                                      errorCode: "close_failed",
                                      safeMessage: String(repeating: "y", count: 257))))
            harness.expectEqual(ProtocolValidation.validate(badMsg).errorCode,
                                "invalid_safe_message")
        },
    ]
}
#endif
