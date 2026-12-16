cmake_minimum_required(VERSION 3.20)
project(remote_windows_host CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

# --- pinned vendored dependencies (see docs/DEPENDENCIES.md) -------------
add_subdirectory(vendor/googletest EXCLUDE_FROM_ALL)
# Make gtest_discover_tests() (GoogleTest.cmake) findable from subprojects.
list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/vendor/googletest)
add_library(nlohmann_json INTERFACE)
target_include_directories(nlohmann_json INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}/vendor/nlohmann_json/include)

# --- portable core (builds on macOS/Linux and Windows) -------------------
add_library(rwh_core STATIC
  core/sha256.cpp
  core/protocol_version.cpp
  core/protocol_types.cpp
  core/protocol_json.cpp
  core/protocol_validation.cpp
  core/fps_policy.cpp
  core/catalog.cpp
  core/catalog_service.cpp
  core/window_relationships.cpp
  core/window_registry.cpp
  core/input.cpp
  core/input_router.cpp
  core/pairing.cpp
  core/power_policy.cpp
  core/power_service.cpp
  core/window_control.cpp
  core/app_close_service.cpp
  core/resize_service.cpp
  core/frame_rate_service.cpp
  core/authorization.cpp
  core/capture_gate.cpp
  core/capture_session_manager.cpp
  core/source_ip_policy.cpp)
target_include_directories(rwh_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(rwh_core PUBLIC nlohmann_json)

# --- portable LAN signaling (TCP framing + server/client) ----------------
add_library(rwh_network STATIC
  network/tcp_socket.cpp
  network/framing.cpp
  network/signaling_server.cpp
  network/signaling_client.cpp
  network/media_server.cpp)
target_link_libraries(rwh_network PUBLIC rwh_core rwh_media)

# --- portable media core (RW-H-007, PROTOCOL §9) --------------------------
# Binary framing, per-window stream keys (§9.3), stream registry (§9.5),
# HMAC-SHA256 (§9.2 handshake). Builds and unit-tests on any host.
add_library(rwh_media STATIC
  media/media_framing.cpp
  media/stream_keys.cpp
  media/stream_registry.cpp
  media/hmac_sha256.cpp)
target_link_libraries(rwh_media PUBLIC rwh_core)
if(WIN32)
  # Windows CNG AES-256-GCM backend (WIN32-only translation unit; the
  # class is declared in media/aead_cng.hpp under #ifdef _WIN32).
  target_sources(rwh_media PRIVATE media/aead_cng.cpp)
  target_link_libraries(rwh_media PRIVATE bcrypt)
endif()

# --- portable probe binary (dev/test helper; also used to prove a remote
#     build/test runner end-to-end: serve on Windows, connect from macOS)
add_executable(rwh-signaling-probe app/signaling_probe.cpp)
target_link_libraries(rwh-signaling-probe PRIVATE rwh_network)

# --- Windows-only targets --------------------------------------------------
# Win32 adapters (capture, windows, input, power, catalog) compile only with
# MSVC + Windows SDK. They are intentionally absent from the portable build;
# see docs/STATUS.md (NOT RUN on macOS).

# Win32 catalog adapters (RW-H-009): Start Menu IShellLinkW scan,
# allow-listed ShellExecuteExW launcher, OpenProcess liveness probe.
# FR-12: Win32ProcessWaiter — the bounded process-exit wait seam
# (core::IProcessWaiter) for graceful close_app (WaitForSingleObjectEx
# on the retained launch handle; never a TerminateProcess).
if(WIN32)
  add_library(rwh_win32_catalog STATIC
    win32/catalog/StartMenuSource.cpp
    win32/catalog/PackagedAppSource.cpp
    win32/catalog/Win32Launcher.cpp
    win32/catalog/Win32ProcessProbe.cpp
    win32/catalog/Win32ProcessTree.cpp
    win32/catalog/Win32ProcessWaiter.cpp)
  # oleaut32: PackagedAppSource uses the Shell.Application typed dispatch
  # (BSTR/Variant APIs: SysAllocString/SysFreeString/VariantInit/
  # VariantClear) — HI-BOX-CATALOG-PACKAGED-APPS (#9).
  target_link_libraries(rwh_win32_catalog PUBLIC rwh_core ole32 oleaut32 shell32)
endif()

# Win32 window source (RW-H-010 Stage 2, H-WINDOWS): SetWinEventHook hook
# thread + periodic EnumWindows reconciliation scan feeding the portable
# WindowRegistry (core/window_registry.hpp). Windows-only: there is no
# macOS port of this target (NOT RUN on macOS by design).
# Win32WindowControl (RW-H-019, H-WINDOWS, Stage 3A source-side
# dismissal): the real SetForegroundWindow / ShowWindow / PostMessage
# WM_CLOSE surface of the portable core::IWindowControl seam
# (core/window_control.hpp) — the safe-close contract is in the header
# (PostMessage WM_CLOSE + bounded decision wait; NEVER DestroyWindow /
# terminate).
# Win32WindowResize (RW-H-020, H-WINDOWS, plan FR-04 host half): the
# real WM_GETMINMAXINFO / MonitorFromWindow bound queries + the real
# SetWindowPos SIZE-ONLY resize (SWP_NOMOVE — the position is NOT
# changed) surface of the portable core::IWindowResizeControl seam
# (core/resize_service.hpp).
if(WIN32)
  # HI-BOX-WGC-CLOAK-FIX: Win32DwmCloak.cpp (the DWM cloak-state query —
  # DWMWA_CLOAKED; a cloaked window is IsWindowVisible=TRUE but NOT
  # composited, WGC: 0 frames) joins the target; dwmapi links
  # DwmGetWindowAttribute.
  add_library(rwh_win32_windows STATIC
      win32/windows/Win32DwmCloak.cpp
      win32/windows/Win32WindowSource.cpp
      win32/windows/Win32WindowControl.cpp
      win32/windows/Win32WindowResize.cpp)
  target_link_libraries(rwh_win32_windows PUBLIC rwh_core user32 dwmapi)
endif()

# Win32 input-injection adapter (RW-H-018, H-INPUT, FR-05 host): the
# real SetForegroundWindow + SendInput surface of the portable
# core::ISendInputSink seam (core/input_sink.hpp) — the target window
# is brought to the foreground (documented approach incl. the
# AttachThreadInput foreground-lock escalation + session-0 limitation,
# see the header) and the router-mapped actions (0..65535 absolute
# mouse, VK keyboard, wheel lines x WHEEL_DELTA) are injected.
# Windows-only: there is no macOS port of this target (NOT RUN on
# macOS by design).
if(WIN32)
  add_library(rwh_win32_input STATIC win32/input/Win32SendInput.cpp)
  target_link_libraries(rwh_win32_input PUBLIC rwh_core user32)
endif()

# Win32 WGC capture adapter (RW-H-011 Stage 2, H-MEDIA): the
# Windows.Graphics.Capture implementation of the portable
# core::ICaptureSurfaceSource seam (per-window GraphicsCaptureItem +
# free-threaded D3D11 frame pool + per-surface worker thread, consent
# gate via GraphicsCaptureAccess::RequestAccessAsync). Windows-only:
# there is no macOS port of this target (NOT RUN on macOS by design).
if(WIN32)
  add_library(rwh_win32_capture STATIC win32/capture/WgcCaptureSource.cpp)
  # dxguid: SDK 10.0.26100.0 moved DXGI IIDs out of the headers —
  # IID_IDXGIDevice (used for the raw QI into the WGC device's DXGI
  # view) is now provided only by dxguid.lib (verified with dumpbin:
  # absent from dxgi.lib and d3d11.lib).
  # gdi32: FIX-UWP-INITIAL-COMPOSITE-GRAB — the one-shot PrintWindow
  # composition grab (CreateDIBSection / CreateCompatibleDC /
  # SelectObject / DeleteDC / DeleteObject) needs the GDI import lib.
  # user32 (PrintWindow / GetDC / ReleaseDC / RedrawWindow) is already
  # linked transitively via the rwh-host executable's link line.
  target_link_libraries(rwh_win32_capture
                        PUBLIC rwh_core d3d11 dwmapi windowsapp dxguid
                        gdi32)
endif()

# Win32 H.264 encoder backend (RW-H-012, H-MEDIA): in-box Media
# Foundation H.264 encoder MFT client implementing the portable
# core::IVideoEncoder seam (CPU BGRA in from the capture adapter,
# annex-B access units out — the merged client decode contract).
# Windows-only: there is no macOS port of this target (NOT RUN on
# macOS by design).
if(WIN32)
  add_library(rwh_win32_video STATIC win32/video/h264_encoder_mf.cpp)
  target_link_libraries(rwh_win32_video
                        PUBLIC rwh_core mfplat mf mfuuid d3d11 d3d12 dxgi
                        ole32 oleaut32)
endif()

# Win32 power adapter (RW-H-015, H-POWER, FR-08): the documented
# SetSuspendState / InitiateSystemShutdownExW path behind the portable
# core::PowerExecutor seam + the SE_SHUTDOWN_NAME token gate. Windows-
# only: there is no macOS port of this target (NOT RUN on macOS by
# design). Unit tests NEVER invoke the real power actions (mock
# executor) — see tests/win32_power_smoke_test.cpp for the safety
# contract.
if(WIN32)
  add_library(rwh_win32_power STATIC
    win32/power/Win32PrivilegeChecker.cpp
    win32/power/Win32PowerAction.cpp)
  # powrprof: SetSuspendState (SDK 10.0.26100 declares it in um\powrprof.h;
  # the import lib is powrprof.lib). advapi32: the token/privilege gate
  # (OpenProcessToken / AdjustTokenPrivileges) + InitiateSystemShutdownExW.
  target_link_libraries(rwh_win32_power PUBLIC rwh_core advapi32 powrprof)
endif()

# Windows Host application shell (H-FOUND, plan section 4.1). Console
# subsystem (selftest output must be capturable by the build/test runner);
# Win32 + .rc resources, MSVC only.
if(WIN32)
  add_executable(rwh-host
    app/main.cpp
    app/AppController.cpp
    app/PairingCodeQuery.cpp
    app/SessionAuth.cpp
    app/TrayController.cpp
    app/Logger.cpp
    app/PairedKeyStore.cpp
    app/LatestFrameStore.cpp
    app/window_emitter.cpp
    app/Win32PairingCodePipe.cpp
    app/resources/en-US.rc
    app/resources/rwh-host.manifest.rc)
  # RW-H-014: production media pipeline — the real MF H.264 backend
  # (rwh_win32_video), WGC capture (rwh_win32_capture), window
  # discovery (rwh_win32_windows), and the PROTOCOL §9 media channel
  # (rwh_media: framing/keys/registry/AeadCng).
  target_link_libraries(rwh-host PRIVATE
    rwh_network rwh_media rwh_win32_catalog rwh_win32_capture
    rwh_win32_input rwh_win32_video rwh_win32_windows rwh_win32_power
    bcrypt shell32 user32)
  # DPI-AWARENESS FIX (host, D1b/D1d/D1h): embed the Per-Monitor v2
  # application manifest (app/resources/rwh-host.manifest) into the
  # rwh-host EXECUTABLE ONLY, as an RT_MANIFEST resource (id 1, type 24)
  # compiled from app/resources/rwh-host.manifest.rc — the proven
  # .rc -> rc.exe -> .res -> link path en-US.rc already uses. The previous
  # raw linker-manifest route (/MANIFEST:EMBED + /MANIFESTINPUT as link
  # options) is NOT honored by CMake+Ninja+MSVC — the MSVC compile gate
  # (2026-12-16) caught mt.exe c10100a7 (EMPTY manifest-input list) and
  # the linked image carrying no RT_MANIFEST — so it is removed; the
  # resource-only route needs no /MANIFEST link flag and the exe carries
  # exactly one manifest. The manifest applies at PROCESS LOAD — before
  # any static init, window creation, or geometry read — so
  # GetWindowRect / GetSystemMetrics return PHYSICAL pixels on >100%
  # displays, restoring the physical-pixel geometry contract the
  # capture/input/resize paths already specify (the host was
  # DPI-unaware: those returned virtualized LOGICAL values, breaking
  # mouse landing / announce-crop sizing / resize — D1h). SCOPE
  # CONSTRAINT (binding): the manifest + its .rc resource live on the
  # rwh-host EXECUTABLE target ONLY — NEVER on a rwh_win32_* / rwh_core
  # shared lib or shared header; the test executables link those and must
  # stay DPI-unaware so the portable suite's fixed-box VirtualScreen
  # assumptions hold (pinned by tests/dpi_awareness_test.cpp). app/resources
  # is on the target's include path so rc.exe resolves the bare manifest
  # reference: RC's documented search order for resource files is current
  # directory -> /i -> INCLUDE, and CMake+Ninja run rc.exe with cwd = build
  # root (the .rc's own directory is not in that order).
  target_include_directories(rwh-host PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/app/resources)
endif()

enable_testing()
add_subdirectory(tests)
