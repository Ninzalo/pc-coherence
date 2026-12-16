# Unit tests — portable core + network. Run: ctest --output-on-failure.
find_package(Threads REQUIRED)
include(GoogleTest)

set(RWH_TESTS
  sha256_test
  protocol_version_test
  protocol_json_test
  validation_test
  fps_policy_test
  catalog_test
  catalog_service_test
  window_relationships_test
  window_registry_test
  # HI-BOX-CLOSE-FREEZE-PHASE3: the dispatch hand-off queue
  # (core/dispatch_queue.hpp) — bounded, scan-coalescing queue that
  # decouples the window-source hook thread from the sink pipeline
  # (scanner liveness becomes a dispatch-layer invariant). Pure
  # portable logic — runs on any host (house pattern cf.
  # cadence_redraw_test).
  dispatch_queue_test
  capture_pipeline_test
  input_test
  input_router_test
  window_action_test
  resize_service_test
  frame_rate_service_test
  # FR-12 (H-APPS, PROTOCOL §11, schema 0.2.0): the portable close_app
  # suite. app_close_service_test compiles the same app-layer session
  # state machine so the REAL request dispatch (unpaired close_app
  # denied with the typed result; paired close_app executed through the
  # fake IWindowControl + IProcessWaiter seams against the launch
  # registry, PROTOCOL §11 error mapping) is testable on any host.
  app_close_service_test
  pairing_test
  power_policy_test
  power_adapter_test
  # FR-08 / ADR-0004 (H-POWER, 2026-12-04 first-request denial fix):
  # the portable decision component behind the SE_SHUTDOWN_NAME gate
  # (core/power_privilege_decision.hpp) — raw Win32 facts in, typed
  # verdict out (PASS / privilege_denied / privilege_error:<internal>),
  # incl. THE REGRESSION: first-call held-but-disabled now passes.
  power_privilege_decision_test
  authorization_test
  framing_test
  signaling_e2e_test
  session_auth_test
  # HI-BOX-PAIRING-CODE-QUERY (H-FOUND): the portable pairing-code query
  # logic (app/PairingCodeQuery.*) — exact-match request contract,
  # garbage-gets-no-answer-and-no-mint, "code and nothing else"
  # validation, wire format, and the mint-if-absent path over the REAL
  # SignalingSessionHandler + loopback channel.
  pairing_code_query_test
  window_emission_test
  media_server_test
  media_key_lifecycle_test
  # RW-H-022 (H-NET/H-SEC): the malformed/oversized robustness suite + the
  # LAN source-IP hardening. source_ip_policy_test (the Option C admission
  # decision + Option A posture banner), signaling_robustness_test (raw
  # malformed/oversized bytes into the real signaling parse path), and
  # media_robustness_test (the real §9.4 header parse + AEAD tag check +
  # the MediaServer broken-frame_seq drop / §9.5 fresh-consumer keyframe).
  source_ip_policy_test
  signaling_robustness_test
  media_robustness_test
  # RW-H-023 (H-NET/H-MEDIA, host half): the PROTOCOL §9 media-channel
  # reliability suite. media_reconnect_test (media-channel AUTO-RECONNECT:
  # a paired client's dropped media channel is re-established by a FRESH
  # connection re-doing the §9.2 handshake under the EXISTING session key
  # — no re-pairing; the push resumes keyframe-first; ONE live media
  # connection per session (a newer same-key connection supersedes the
  # older, no double-push); the §9.2 gate + the RW-H-022 source-IP
  # allow-list are NOT weakened for a re-connection), media_multiwindow_load_test
  # (a bounded MULTI-WINDOW LOAD: N=4 windows shared at once, each window's
  # AUs routed to its OWN stream with no cross-corruption + per-window
  # FPS pacing per RW-H-021 is independent), and media_cleanup_test
  # (RESOURCE-CLEANUP: unsharing/closing a window frees its capture
  # surface + per-session encoder + the LatestFrameStore's retained
  # per-window state + the media stream — NO LEAKS; fixes a real
  # unbounded leak where the store kept each window's last frame +
  # keyframe anchor forever).
  media_reconnect_test
  media_multiwindow_load_test
  media_cleanup_test
  # HI-BOX-ENCODE-CRASH-FIX-V2 (H-MEDIA): portable regression test for the
  # NV12 conversion buffer sizing (core/nv12_convert.hpp) — the 2026-12-06
  # rwh-host encode crash (0xC0000374) was a heap-buffer-overflow for ODD
  # width/height. The conversion is pure arithmetic, so this runs on any
  # host (the win32 encoder .cpp is NOT RUN on macOS by design; the
  # Windows runner is its compile gate).
  nv12_convert_test
  # HI-BOX-NO-VIDEO-FIX-V3 (Fix 3): portable unit tests for the encoder
  # geometry normalization decision (core/encoder_geometry.hpp — even-up
  # pad mapping + NV12 buffer sizing) and the padded NV12 conversion.
  # The live DIAG (2026-12-07) had the UGREEN main at 913x607 (odd x
  # odd): the in-box 4:2:0 H.264 MFTs rejected the raw odd geometry at
  # SetOutputType/SetInputType (C00D3702 MF_E_OUT_OF_RANGE / C00D36B4
  # MF_E_INVALIDMEDIATYPE). Pure arithmetic — runs on any host; the
  # win32 encoder .cpp is NOT RUN on macOS by design.
  encoder_geometry_test
  # HI-BOX-DELIVERED-FRAME-GEOMETRY (issues #6/#7): portable unit tests
  # for the streamed-geometry contract (core/stream_geometry.hpp — the
  # WINDOW rect / WGC capture region, NOT the client rect) and the
  # input-mapping round-trip through the REAL InputRouter. Issue #6: the
  # record carried the client rect while WGC CreateForWindow captures
  # the full window, so the pool clamp cropped the delivered frame
  # (right/bottom sliced). Issue #7 (shared root cause): the client-rect
  # mapping origin offset every click by the non-client delta. Pure
  # geometry + routing arithmetic — runs on any host; the WGC live path
  # is pinned by win32_windows_registry_test (RecordGeometryIsTheWgcCaptureRegion).
  stream_geometry_test
  # HI-BOX-NO-VIDEO-FIX-V4 (Fix 1): portable unit tests for the WGC
  # cadence redraw-flag policy (core/cadence_redraw.hpp — async
  # RDW_INVALIDATE|RDW_ALLCHILDREN). The live DIAG (2026-12-07) had the
  # production cadence calling RedrawWindow(RDW_UPDATENOW|RDW_ERASE)
  # WITHOUT RDW_INVALIDATE: an empty update region -> no WM_PAINT ->
  # WGC delivered nothing but the initial composite (47,003 cadence
  # ticks -> 1 frame). Pure policy arithmetic — runs on any host; the
  # win32 cadence path is NOT RUN on macOS by design (the Windows
  # runner is its compile gate; the real-cadence WGC test in
  # win32_wgc_capture_test.cpp verifies the live path interactively).
  cadence_redraw_test
  # FIX-PROCESSWAITER-SYNCHRONIZE (H-CATALOG, 2026-12-13): portable
  # regression guard for the close_app bounded exit-wait process access
  # mask (core/exit_wait_access.hpp — house pattern cf.
  # cadence_redraw_test). The 2026-12-13 live gate (DESKTOP-PC session
  # 1): the pid-fallback OpenProcess in
  # win32/catalog/Win32ProcessWaiter.cpp used
  # PROCESS_QUERY_LIMITED_INFORMATION (0x1000) ONLY — a handle without
  # SYNCHRONIZE is not waitable, every WaitForSingleObjectEx slice
  # failed instantly (WAIT_FAILED -> StillRunning), and the 4 s exit-wait
  # budget drained in ~20 ms -> false close_refused @~320 ms for a LIVE
  # packaged app. The portable close_app suite could NOT catch this —
  # its fake IProcessWaiter cannot observe the real seam's access mask
  # (505/505 passed with the bug present). These tests pin the mask on
  # the Mac suite; the win32 seam itself is NOT RUN on macOS by design
  # (the Windows runner is its compile gate).
  exit_wait_access_test
  # FIX-UWP-ZERO-FRAME-WATCHDOG (H-MEDIA, 2026-12-13): the portable
  # zero-frame watchdog decision (core/zero_frame_watchdog.hpp —
  # fake-clock testable, house pattern cf. power_privilege_decision_test).
  # The 2026-12-13 live DIAG: background-launched UWP/XAML windows
  # delivered arrived=0 for 90+ s on a healthy session (frame_req
  # 5587-7734, arrived 0) — the null-frame path cannot catch a window
  # that never fires FrameArrived at all. The decision (15 s threshold +
  # two bounded 15 s stage windows -> re-activate, session refresh via
  # the existing bounded recycle path, give-up census) is pure injected-
  # time arithmetic; the Win32 adapter (fact collection + escalation
  # actions) is NOT RUN on macOS by design (the Windows runner is its
  # compile gate).
  zero_frame_watchdog_test
  # FIX-UWP-INITIAL-COMPOSITE-GRAB (H-MEDIA, 2026-12-13): the portable
  # one-shot initial-composite grab decision
  # (core/initial_composite_grab.hpp — fake-clock testable, house pattern
  # cf. zero_frame_watchdog_test). The 2026-12-13 live DIAG: a
  # background-launched UWP/XAML window composites EXACTLY ONCE (the
  # launch composite) then SUSPENDS; WGC (content-change-driven)
  # delivers arrived=0 for the whole session, so the client's first-frame
  # timeout fires with nothing emitted. Live probe: the one-time composite
  # IS reachable by PrintWindow(PW_RENDERFULLCONTENT) (a legible Calculator
  # from the suspended, cloaked CoreWindow), and interaction frames DO flow
  # through WGC when input lands — so the fix is a one-shot grab for the
  # first frame + the EXISTING WGC path for interaction updates. The
  # decision (arrived==0 at the grace deadline -> one-shot grab, latched;
  # arrived>=1 -> NEVER grab = the classic-streaming regression guard) is
  # pure injected-time arithmetic; the Win32 adapter (fact collection +
  # PrintWindow grab + frame emit) is NOT RUN on macOS by design (the
  # Windows runner is its compile gate).
  initial_composite_grab_test
  # FIX-PACKAGED-LINEAGE-ATTRIBUTION-2026-12-13 (H-FOUND): the portable
  # process-lineage decision (core/process_lineage.hpp) + the registry's
  # lineage anchor fallback. The 2026-12-13 live battery: packaged
  # (AppX) Notepad launched via ActivateApplication NEVER had its window
  # attributed to the launch session — the activation pid is a
  # broker/bootstrapper and the window lives in a child process, so the
  # exact-pid anchor heuristic could never match (session_empty gate
  # rejections for ~24 min / ~700 scan batches; window-owner pid 6628 vs
  # the session's activation pid). The decision (bounded depth/node
  # descendant scope over an injected pid->parent map) is pure
  # fake-tree testable; the Win32 adapter
  # (win32/catalog/Win32ProcessTree.cpp) is NOT RUN on macOS by design
  # (the Windows runner is its compile gate; house pattern cf.
  # zero_frame_watchdog_test).
  process_lineage_test
  # HI-BOX-GEOMETRY-AND-TRAY-FIX (#10, app/resources): the tray status
  # format regression pin — the REAL en-US.rc IDS_STATUS_FORMAT must use
  # wsprintf-compatible ordered conversions (%u x3), never positional
  # %1/%2/%3 (wsprintfW has no positional specifiers: the 2026-12-09
  # live tray status rendered the values EMPTY). Reads the .rc as plain
  # text — runs on any host (house pattern cf. protocol_json_test).
  tray_status_format_test
  # HI-BOX-CATALOG-PACKAGED-APPS (#9): the portable launch-gate decision
  # (core/launch_gate.hpp) + the composite catalog source
  # (core/catalog_source_composite.hpp). Issue #9: packaged (AppX) apps
  # like Notepad/Calculator were STRUCTURALLY INVISIBLE in the app
  # catalog (StartMenuSource enumerates only *.lnk; their Start Menu
  # presence is the virtual shell AppsFolder) AND the launcher's
  # allow-list refused every non-.lnk target, so a catalog-sourced
  # packaged app could never launch. The gate decision (PACKAGED +
  # well-formed AUMID -> activation; everything else keeps the .lnk
  # contract or is denied) and the multi-source merge + dedup are pure
  # logic — run on any host; the Win32 enumeration/activation adapters
  # are compile-gated on the Windows runner (packaged_app_source_test).
  launch_gate_test
  catalog_source_composite_test
  # DPI-AWARENESS FIX (host, D1b/D1d/D1h): the source-shape pins for the
  # Per-Monitor v2 application manifest embedded into the rwh-host
  # EXECUTABLE (app/resources/rwh-host.manifest, declared as an rwh-host
  # TARGET SOURCE in CMakeLists.txt — CMake feeds it to vs_link_exe
  # --manifests, merged into the single embedded RT_MANIFEST resource)
  # + the scope guard (the declaration
  # must NOT leak into any rwh_win32_* / rwh_core shared lib or shared
  # header — the test executables link those and must stay DPI-unaware so
  # the portable suite's fixed-box VirtualScreen assumptions hold) + the
  # no-change guard (input mapping math / VirtualScreen provider / frame
  # pool sizing / encoder geometry / resize bounds untouched — the fix
  # RESTORES the physical-pixel contract, it does not rewrite the math).
  # Real DPI virtualization needs the >100%-DPI device, so the pins read
  # the production TEXT (house pattern cf. the P1 pins in
  # capture_pipeline_test.cpp). The Win32 manifest embed itself is NOT RUN
  # on macOS by design (the Windows runner / MSVC compile gate is its
  # gate).
  dpi_awareness_test)

# session_auth_test additionally compiles the portable app-layer session
# state machine + logger (RW-H-004) so the full handler is testable on
# any host. window_emission_test (RW-H-017) compiles the same app-layer
# session state machine + the window lifecycle emitter so the REAL
# host->client push path (window_announce / window_remove to PAIRED
# signaling connections; unpaired clients receive nothing) is testable
# on any host. input_router_test (RW-H-018) compiles the same
# app-layer session state machine so the REAL request dispatch
# (unpaired input_event denied by the drop; paired input_event routed
# to the window registry HWND through the fake sink; HELLO capability
# honesty) is testable on any host. window_action_test (RW-H-019)
# compiles the same app-layer session state machine so the REAL
# request dispatch (unpaired window_action denied with the typed
# result; paired window_action executed through the fake IWindowControl
# + ICaptureSessionStopper seams with the registry-resolved target) is
# testable on any host. resize_service_test (RW-H-020, FR-04 host)
# compiles the same app-layer session state machine + the window
# lifecycle emitter so the REAL request dispatch (unpaired
# resize_request denied typed; paired resize_request executed through
# the fake IWindowResizeControl seam with the registry-resolved
# target, clamped to the documented bounds; the registry's geometry
# change re-announced to the paired client) is testable on any host.
# media_server_test compiles the
# portable app-layer media stores (RW-H-014: PairedKeyStore +
# LatestFrameStore).
# media_key_lifecycle_test (T2-DEBUG-1) compiles the portable app-layer
# session state machine + stores + logger so the REAL §9.2 paired-key
# accept path (SignalingSessionHandler key lifecycle + MediaServer
# handshake) is testable on any host. Other tests leave ${<t>_sources}
# empty.
set(session_auth_test_sources
    ../app/SessionAuth.cpp ../app/Logger.cpp ../app/PairedKeyStore.cpp)
# HI-BOX-PAIRING-CODE-QUERY: the query service + the same app-layer
# session state machine so the mint-if-absent path runs over the REAL
# SignalingSessionHandler on any host.
set(pairing_code_query_test_sources
    ../app/PairingCodeQuery.cpp ../app/SessionAuth.cpp
    ../app/Logger.cpp ../app/PairedKeyStore.cpp)
set(input_router_test_sources
    ../app/SessionAuth.cpp ../app/Logger.cpp ../app/PairedKeyStore.cpp)
set(window_action_test_sources
    ../app/SessionAuth.cpp ../app/Logger.cpp ../app/PairedKeyStore.cpp)
set(resize_service_test_sources
    ../app/SessionAuth.cpp ../app/Logger.cpp ../app/PairedKeyStore.cpp
    ../app/window_emitter.cpp)
set(frame_rate_service_test_sources
    ../app/SessionAuth.cpp ../app/Logger.cpp ../app/PairedKeyStore.cpp
    ../app/LatestFrameStore.cpp)
# FR-12 (H-APPS): the close_app dispatch portion compiles the same
# app-layer session state machine (paired-only gating + typed
# close_app_result reply).
set(app_close_service_test_sources
    ../app/SessionAuth.cpp ../app/Logger.cpp ../app/PairedKeyStore.cpp)
set(media_server_test_sources
    ../app/PairedKeyStore.cpp ../app/LatestFrameStore.cpp)
set(window_emission_test_sources
    ../app/SessionAuth.cpp ../app/Logger.cpp ../app/PairedKeyStore.cpp
    ../app/window_emitter.cpp)
set(media_key_lifecycle_test_sources
    ../app/SessionAuth.cpp ../app/Logger.cpp ../app/PairedKeyStore.cpp
    ../app/LatestFrameStore.cpp)
# RW-H-023 (H-NET/H-MEDIA): the resource-cleanup test compiles the REAL
# app-layer media store (LatestFrameStore) — the encode sink whose
# per-window state the fix frees on unshare. media_reconnect_test and
# media_multiwindow_load_test need no app sources (they use fake frame /
# key / shared providers + the portable core directly).
set(media_cleanup_test_sources
    ../app/LatestFrameStore.cpp)

foreach(t ${RWH_TESTS})
  add_executable(${t} ${t}.cpp ${${t}_sources})
  target_link_libraries(${t} PRIVATE
    rwh_network
    GTest::gtest
    GTest::gtest_main
    Threads::Threads)
  target_compile_definitions(${t} PRIVATE
    RWH_TEST_VECTORS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../protocol/test-vectors")
  gtest_discover_tests(${t} DISCOVERY_TIMEOUT 30)
endforeach()

# HI-BOX-GEOMETRY-AND-TRAY-FIX (#10): tray_status_format_test reads the
# REAL app resource file — point it at the resources dir (en-US.rc is
# plain text; no Win32 resource compile needed).
target_compile_definitions(tray_status_format_test PRIVATE
  RWH_TEST_RESOURCES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../app/resources")

# P1 (delivery-layer gap-episode fix): capture_pipeline_test carries the
# source-shape pins for the Win32-only encoder seam (app/PacedMfH264Encoder.hpp,
# win32/video/h264_encoder_mf.cpp, app/AppController.cpp). Those files do NOT
# compile on macOS (house rule — AGENTS.md), so the seam behavior cannot be
# executed portably; the pins read the production TEXT (RWH_TEST_HOST_SRC_DIR
# = the remote-windows-host tree root).
target_compile_definitions(capture_pipeline_test PRIVATE
  RWH_TEST_HOST_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")

# DPI-AWARENESS FIX (host): dpi_awareness_test reads the production TEXT
# (CMakeLists.txt + app/resources/rwh-host.manifest) — point it
# at the remote-windows-host tree root, same as capture_pipeline_test.
target_compile_definitions(dpi_awareness_test PRIVATE
  RWH_TEST_HOST_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")

# --- portable media core tests (RW-H-007, PROTOCOL §9) --------------------
set(RWH_MEDIA_TESTS
  media_framing_test
  media_stream_keys_test
  media_stream_registry_test
  hmac_sha256_test)
foreach(t ${RWH_MEDIA_TESTS})
  add_executable(${t} ${t}.cpp)
  target_link_libraries(${t} PRIVATE
    rwh_media
    GTest::gtest
    GTest::gtest_main
    Threads::Threads)
  target_compile_definitions(${t} PRIVATE
    RWH_TEST_VECTORS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../protocol/test-vectors")
  gtest_discover_tests(${t} DISCOVERY_TIMEOUT 30)
endforeach()

# Windows CNG AES-256-GCM backend test (RW-H-007). Created ONLY on Windows:
# media/aead_cng.cpp (and this test) must NOT compile on macOS.
if(WIN32)
  add_executable(media_aead_cng_test media_aead_cng_test.cpp)
  target_link_libraries(media_aead_cng_test PRIVATE
    rwh_media
    bcrypt
    GTest::gtest
    GTest::gtest_main
    Threads::Threads)
  target_compile_definitions(media_aead_cng_test PRIVATE
    RWH_TEST_VECTORS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../protocol/test-vectors")
  gtest_discover_tests(media_aead_cng_test DISCOVERY_TIMEOUT 30)
endif()

# Win32 catalog adapters tests (RW-H-009; HI-BOX-CATALOG-PACKAGED-APPS
# adds packaged_app_source_test). Created ONLY on Windows:
# win32/catalog/*.cpp (and these tests) must NOT compile on macOS.
if(WIN32)
  foreach(t startmenu_source_test win32_launcher_test packaged_app_source_test)
    add_executable(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE
      rwh_win32_catalog
      GTest::gtest
      GTest::gtest_main
      Threads::Threads)
    gtest_discover_tests(${t} DISCOVERY_TIMEOUT 30)
  endforeach()
endif()

# Win32 window-source integration test (RW-H-010 Stage 2, H-WINDOWS).
# Created ONLY on Windows: win32/windows/*.cpp (and this test) must NOT
# compile on macOS. Hermetic: the process creates its own top-level +
# owned dialog windows and cleans them up (see the file header). The test
# provides its own main() (no gtest_main).
if(WIN32)
  add_executable(win32_windows_registry_test win32_windows_registry_test.cpp)
  target_link_libraries(win32_windows_registry_test PRIVATE
    rwh_win32_windows
    GTest::gtest
    Threads::Threads
    user32)
  gtest_discover_tests(win32_windows_registry_test DISCOVERY_TIMEOUT 30)
endif()

# Win32 WGC capture integration test (RW-H-011 Stage 2, H-MEDIA).
# Created ONLY on Windows: win32/capture/*.cpp (and this test) must NOT
# compile on macOS. Hermetic + consent-gated: the process creates its
# OWN top-level window and drives the real WGC adapter through the
# portable manager; if consent is not granted (a USER ACTION), the typed
# ConsentRequired path is asserted and the live-capture assertions
# GTEST_SKIP; all waits are bounded (the test can never hang on UI).
if(WIN32)
  add_executable(win32_wgc_capture_test
    win32_wgc_capture_test.cpp
    ../app/PairedKeyStore.cpp
    ../app/LatestFrameStore.cpp)
  target_link_libraries(win32_wgc_capture_test PRIVATE
    rwh_network
    rwh_media
    rwh_win32_capture
    rwh_win32_windows
    rwh_win32_video
    bcrypt
    GTest::gtest
    Threads::Threads
    gdi32
    user32)
  gtest_discover_tests(win32_wgc_capture_test DISCOVERY_TIMEOUT 30)
endif()

# Win32 H.264 encoder backend tests (RW-H-012, H-MEDIA). Created ONLY
# on Windows: win32/video/*.cpp (and this test) must NOT compile on
# macOS. Session-context dependent (measured): the availability test
# ALWAYS runs and reports the measured candidate list; the encode
# tests GTEST_SKIP with a clear reason when no in-box encoder produces
# output in this session context (headless session 0) — the full
# byte-level path is verified interactively via schtasks. All waits
# are bounded (the test can never hang).
if(WIN32)
  add_executable(win32_h264_encoder_test win32_h264_encoder_test.cpp)
  target_link_libraries(win32_h264_encoder_test PRIVATE
    rwh_win32_video
    GTest::gtest
    GTest::gtest_main
    Threads::Threads)
  gtest_discover_tests(win32_h264_encoder_test DISCOVERY_TIMEOUT 30)
endif()

# HI-BOX-NO-VIDEO-FIX-V5 (H-FOUND): the SUSTAINED encoder + media-
# channel delivery gate — the acceptance criterion for "video will
# flow" (the 2026-12-07 no-video run: 56 encoded -> packets_sent=1,
# 1621 obsolete_drops, client 0 fps). An in-process client-like
# consumer reads the REAL MediaServer channel (real CNG AES-256-GCM,
# real §9.2 handshake, real §9.4 framing, real drop-obsolete
# LatestFrameStore) while the PRODUCTION encoder wrapper
# (app::PacedMfH264Encoder over the in-box MF H.264 backend) encodes
# a synthetic 30 fps feed at the production geometry. Gated behind
# RWH_SUSTAINED_DELIVERY=1 (90+ s by design — the default ctest run
# skips it; run it interactive via schtasks per the house pattern).
# Created ONLY on Windows: the MF backend + the real CNG AEAD are
# Win32; NOT RUN on macOS by design (AGENTS.md). All waits are
# bounded (the test can never hang).
if(WIN32)
  add_executable(win32_sustained_delivery_test
    win32_sustained_delivery_test.cpp
    ../app/PairedKeyStore.cpp
    ../app/LatestFrameStore.cpp)
  target_link_libraries(win32_sustained_delivery_test PRIVATE
    rwh_network
    rwh_media
    rwh_win32_video
    bcrypt
    psapi
    GTest::gtest
    GTest::gtest_main
    Threads::Threads)
  gtest_discover_tests(win32_sustained_delivery_test DISCOVERY_TIMEOUT 30)
endif()

# Win32 power adapter smoke test (RW-H-015, H-POWER, FR-08). Created
# ONLY on Windows: win32/power/*.cpp (and this test) must NOT compile
# on macOS. SAFETY: constructs the real adapters and runs the privilege
# check (a token query on the test process only) but NEVER invokes a
# real power action — the request flow is covered by the portable
# power_adapter_test with a mocked executor.
if(WIN32)
  add_executable(win32_power_smoke_test win32_power_smoke_test.cpp)
  target_link_libraries(win32_power_smoke_test PRIVATE
    rwh_win32_power
    GTest::gtest
    GTest::gtest_main
    Threads::Threads)
  gtest_discover_tests(win32_power_smoke_test DISCOVERY_TIMEOUT 30)
endif()

# Win32 input-injection adapter smoke test (RW-H-018, H-INPUT, FR-05
# host). Created ONLY on Windows: win32/input/*.cpp (and this test)
# must NOT compile on macOS. SAFETY: construct-only — asserts the INPUT
# struct buildInput fills for every action kind (flags, coordinates,
# wheel x WHEEL_DELTA, extended-key flags) + HwndFromKey token parsing;
# it NEVER calls SendInput (no live input into the user's session) and
# only feeds malformed tokens to bringToFront (they fail the parse
# before any Win32 call). The real injection path is NOT RUN by the
# test suite (production path of the interactive-session host).
if(WIN32)
  add_executable(win32_input_smoke_test win32_input_smoke_test.cpp)
  target_link_libraries(win32_input_smoke_test PRIVATE
    rwh_win32_input
    GTest::gtest
    GTest::gtest_main
    Threads::Threads)
  gtest_discover_tests(win32_input_smoke_test DISCOVERY_TIMEOUT 30)
endif()

# Win32 window-action adapter smoke test (RW-H-019, H-WINDOWS, Stage 3A
# source-side dismissal). Created ONLY on Windows: win32/windows/
# Win32WindowControl.cpp (and this test) must NOT compile on macOS.
# SAFETY: construct-only — asserts the PostMessage WM_CLOSE parameter
# build (WM_CLOSE, 0, 0), the ShowWindow SW_MINIMIZE/SW_RESTORE command
# mapping, and that malformed handle tokens fail the parse BEFORE any
# Win32 call (never a wild handle). It NEVER calls SetForegroundWindow
# / ShowWindow / PostMessage with a valid token — no real window
# control ever reaches the user's interactive session from the test
# suite. The real execution path (on live windows) is NOT RUN by the
# test suite (production path of the interactive-session host); the
# portable logic over a fake seam is covered by window_action_test.
if(WIN32)
  add_executable(win32_window_control_smoke_test
    win32_window_control_smoke_test.cpp)
  target_link_libraries(win32_window_control_smoke_test PRIVATE
    rwh_win32_windows
    GTest::gtest
    GTest::gtest_main
    Threads::Threads
    user32)
  gtest_discover_tests(win32_window_control_smoke_test DISCOVERY_TIMEOUT 30)
endif()

# Win32 window-resize adapter smoke test (RW-H-020, H-WINDOWS, plan
# FR-04 host half). Created ONLY on Windows: win32/windows/
# Win32WindowResize.cpp (and this test) must NOT compile on macOS.
# SAFETY: construct-only — asserts the SetWindowPos parameter build
# for a resize (SIZE ONLY: SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE,
# width/height passthrough, current position carried + ignored under
# SWP_NOMOVE) and that malformed handle tokens fail the parse BEFORE
# any Win32 call (querySizeBounds / resizeWindow fed ONLY malformed
# tokens — never a valid one, which would resize a REAL window in the
# user's session). The real execution path (SetWindowPos on a live
# window) is NOT RUN by the test suite (production path of the
# interactive-session host); the portable logic over a fake seam is
# covered by resize_service_test, and the real programmatic-resize
# DETECTION (the registry picks up the new geometry) is covered
# hermetically on the test process's OWN window by
# win32_windows_registry_test.
if(WIN32)
  add_executable(win32_window_resize_smoke_test
    win32_window_resize_smoke_test.cpp)
  target_link_libraries(win32_window_resize_smoke_test PRIVATE
    rwh_win32_windows
    GTest::gtest
    GTest::gtest_main
    Threads::Threads
    user32)
  gtest_discover_tests(win32_window_resize_smoke_test DISCOVERY_TIMEOUT 30)
endif()

# Win32 production-path media integration test (RW-H-014, H-FOUND).
# Created ONLY on Windows: win32/capture + win32/video + the Win32 MFT
# wrapper (and this test) must NOT compile on macOS. Hermetic +
# consent-gated + session-context aware: the process creates its OWN
# top-level window and drives the REAL production pipeline (WGC
# capture -> paced in-box MF H.264 -> PROTOCOL §9 media channel with
# real CNG AES-256-GCM); if consent is not granted (a USER ACTION,
# B4) or WGC delivers no frames in this session context (headless
# session 0), the live assertions GTEST_SKIP with the measured reason.
# All waits are bounded (the test can never hang on UI or the MFT).
if(WIN32)
  add_executable(win32_media_e2e_test
    win32_media_e2e_test.cpp
    ../app/PairedKeyStore.cpp
    ../app/LatestFrameStore.cpp)
  target_link_libraries(win32_media_e2e_test PRIVATE
    rwh_network
    rwh_media
    rwh_win32_capture
    rwh_win32_video
    rwh_win32_windows
    bcrypt
    GTest::gtest
    GTest::gtest_main
    Threads::Threads
    gdi32
    user32)
  gtest_discover_tests(win32_media_e2e_test DISCOVERY_TIMEOUT 60)
endif()

# Win32 localhost pairing-code pipe transport test (HI-BOX-PAIRING-
# CODE-QUERY, H-FOUND). Created ONLY on Windows: app/Win32PairingCodePipe.cpp
# (and this test) must NOT compile on macOS. Hermetic: a TEST pipe name
# (never the production pipe — a running host is never touched or
# collided with), a fake code provider (never a real pairing code
# path), and bounded waits (the test can never hang). SAFETY: no host
# process is started or stopped; no registry or settings are touched;
# the only kernel object is a test-named pipe the test creates and
# destroys. The portable query logic is covered on any host by
# pairing_code_query_test.
if(WIN32)
  add_executable(win32_pairing_code_pipe_test
    win32_pairing_code_pipe_test.cpp
    ../app/Win32PairingCodePipe.cpp
    ../app/PairingCodeQuery.cpp)
  target_link_libraries(win32_pairing_code_pipe_test PRIVATE
    rwh_core
    GTest::gtest
    GTest::gtest_main
    Threads::Threads)
  gtest_discover_tests(win32_pairing_code_pipe_test DISCOVERY_TIMEOUT 30)
endif()
