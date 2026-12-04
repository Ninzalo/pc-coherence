# macOS Client — Release Notes

## v0.1.0 (MVP)

**Scope.** The macOS Client is a native AppKit remote-desktop client for
macOS 13+, built as the SwiftPM package `RemoteWindows` (library
`RemoteWindowsCore` + executable `RemoteWindowsApp`). It pairs with a
Windows Host over one-time-code pairing (PROTOCOL §6: an unpaired
client can do nothing), connects over signaling + control
(`SignalingClient`, TCP 47987), receives the PROTOCOL §9 media channel
(TCP 47988, AES-256-GCM, keyframe-first,
bounded auto-reconnect with the existing session key after a §9.6
drop, honest `.mediaLost` after the bounded budget) and decodes H.264
through VideoToolbox (`VTDecompressionSession` per window). It presents
remote windows with their relationship graph (z-order, modality, DPI-
aware geometry), routes mouse/keyboard input to the focused remote
window with Mac-shortcut adaptation (FR-08), supports per-window
resize / full-screen / local scale, per-window + global frame-rate
targets with a bounded automatic policy and a measured readout
(FR-06), typed SLEEP/SHUTDOWN power actions behind a confirmation
dialog that names the PC, named-app launch from the Host's allow-listed
catalog (FR-09), and remembered hosts with pairing secrets stored in
the real macOS Keychain (`.whenUnlockedThisDeviceOnly`, never synced,
never readable while locked — FR-10). This release ships it as a
proper, ad-hoc-signed `RemoteWindows.app` bundle produced by
`tools/package_app.sh` (previously the MVP ran as a bare SwiftPM
executable). The Windows peer is the Windows Host (sibling tree
`remote-windows-host/`; its packaging is the other half of this
release — RW-H-024, on main).

**Protocol.** PROTOCOL contract **v0.1.0** — canonical schema
`remote-windows-host/protocol/remote_windows.proto`, sha256
`e1875235490e50dd0354229e42e441cb2b044f318492f7578ee3e7c3ba92c57c`
(verified at release in BOTH trees; the Client holds a pinned,
checksum-verified snapshot in `Protocol/Contract/`). No protocol
change in this release.

**Build configuration.** Release = SwiftPM `-c release` (Swift 6.4.2:
`-O` + whole-module-optimization). Built and packaged on macOS 27.2.1
with the **Swift Command Line Tools only (no full Xcode)** — the CLT
ships the Swift compiler + SDK, which is sufficient for this pure-
SwiftPM package (no Xcode-only frameworks are used; the XCTest
framework is the only Xcode-only dependency in the repo and it is NOT
used — the test runner is a plain executable with a minimal assertion
harness, see `docs/STATUS.md` "Environment deviation").

**Build commands (exact).**

Release build + package (works from the repo root or the client tree —
the script resolves its own location; `--dist <dir>` overrides the
output dir, default `remote-windows-client/dist/`):

```
sh remote-windows-client/tools/package_app.sh
```

The script's exact build invocation (recorded in the script header):

```
swift build -c release --product RemoteWindowsApp
```

**Why the packaging command is product-scoped — and the FULL release
build (RESOLVED by RW-C-017).** `tools/package_app.sh` keeps the
PRODUCT-scoped command (`swift build -c release --product
RemoteWindowsApp`) on purpose: a packaging tool builds exactly what it
ships, and that recorded command is UNCHANGED by RW-C-017. The
previously recorded pre-existing finding — the FULL `swift build
-c release` (all targets) did NOT compile on clean main, failing on
the dev-only test-runner executable `RemoteWindowsAppTests` (`@testable
import RemoteWindowsCore`; SwiftPM passes `-enable-testing` only in the
debug configuration, so Swift 6.4's explicit module build rejected the
import: `unable to resolve Swift module dependency to a compatible
module: 'RemoteWindowsCore'`) — is RESOLVED and MERGED to main @
`514e62d8c0db268540d01b1c6dc109b939941460` (branch
`agent/C-FOUND/RW-C-017`, base main @ `e9565a3` — full clean release
build verified): the
dev-only runner is now a DEBUG-CONFIGURATION runner — the 27
runner-coupled files in `Tests/RemoteWindowsAppTests/` (the 26
`@testable` files + `VideoConstructionSuite`, which uses the runner's
debug-only `harness` global) are wrapped in `#if DEBUG ... #endif`, and
`main.swift` compiles an honest one-line release stub (exit 0) in the
release configuration. The debug build compiles the SAME source (same
suites, same order, same output — 2317 checks / 25 suites / 0
failures, identical to the main baseline). `RemoteWindowsCore` and the
app product are UNTOUCHED (no public API growth): the packaged product
binary is byte-identical to the merged-main record —
`Contents/MacOS/RemoteWindowsApp` sha256
`b99a9f517a7afdedfd0663e5642036adeb8c2ba9954e195ed0e3f89c91f36a62`.
EVIDENCE (clean, on the branch): `swift package clean && swift build
-c release` → exit 0, `Build complete!` (FULL build, ALL targets);
`swift build` → exit 0; `swift run RemoteWindowsAppTests` → `TOTAL:
2317 checks across 25 suites, 0 failure(s)` (exit 0); `swift run
-c release RemoteWindowsAppTests` → the honest stub line, exit 0;
`sh tools/package_app.sh` → exit 0, `STATUS package_ok`, all 15
per-file `ARTIFACT` hashes byte-identical to the record below (the zip
line differs per the documented mtime caveat). The packaged binary
remains a genuine -O/WMO release build — never a debug substitute. See
`docs/STATUS.md`, RW-C-017 entry, for the full evidence.

Debug/verification baselines (unchanged by this release):

```
cd remote-windows-client
swift build                                   # exit 0
swift run RemoteWindowsAppTests               # 2317 checks, 25 suites, exit 0
swift run RemoteWindowsMediaProbe --loopback  # 60 decoded / 0 errors / 0 dropped, exit 0
```

**The .app bundle.** `tools/package_app.sh` assembles
`dist/RemoteWindows.app`:

```
RemoteWindows.app/
  Contents/
    Info.plist
    MacOS/
      RemoteWindowsApp                            (release binary)
      RemoteWindows_RemoteWindowsCore.bundle/     (resource bundle copy A)
    Resources/
      RemoteWindows_RemoteWindowsCore.bundle/     (resource bundle copy B)
    _CodeSignature/                               (from ad-hoc signing)
```

The resource bundle carries `Localizable.en.json` for the `L10n`
helper, which loads it via SwiftPM's `Bundle.module`. The RELEASE
`Bundle.module` accessor (the `#if DEBUG` env-var override is
inactive) resolves, in order: `Bundle.main.resourceURL`,
`Bundle(for:).resourceURL`, `Bundle.main.bundleURL` — and
`fatalError`s if none hit. Those candidates DIFFER by launch mode
(verified empirically on macOS 27.2.1): launched via LaunchServices
(`open` / Finder) `bundleURL` = the `.app` root and `resourceURL` =
`Contents/Resources` → copy B (Contents/Resources) resolves; executed
directly (`Contents/MacOS/RemoteWindowsApp`) `bundleURL` =
`Contents/MacOS` → copy A resolves. The app builds its main window
from L10n strings at launch, so a missing bundle = crash at startup —
the 4-second liveness smoke test is therefore a real
resource-resolution test (it passed for BOTH launch modes; see
`docs/STATUS.md` RW-C-016 entry).

`Info.plist` (static, written by the script; `plutil -lint` clean):
`CFBundleIdentifier com.pc-coherence.remotewindows`,
`CFBundleName RemoteWindows`, `CFBundleDisplayName "Remote Windows
Client"`, `CFBundleExecutable RemoteWindowsApp`,
`CFBundlePackageType APPL`, `CFBundleShortVersionString 0.1.0`,
`CFBundleVersion 0.1.0`, `LSMinimumSystemVersion 13.0`,
`NSHighResolutionCapable true`, `CFBundleInfoDictionaryVersion 6.0`,
`CFBundleDevelopmentRegion en`. **No `CFBundleIconFile`** — there is
no `.icns` asset in the repo and none was fabricated. No entitlements
file: the app is NOT sandboxed (the Keychain uses
`.whenUnlockedThisDeviceOnly`; outbound LAN TCP needs no entitlement).

**Signing.** Ad-hoc: the nested resource bundles are signed first
(codesign rejects an unsigned nested code object; `--deep` is
deprecated), then the .app — `codesign --force --sign -
--timestamp=none`. `codesign --verify --strict` passes ("valid on
disk", "satisfies its Designated Requirement"); `codesign -dvv`:
`Identifier=com.pc-coherence.remotewindows`,
`Format=app bundle with Mach-O thin (arm64)`, `flags=0x2(adhoc)`,
`Signature=adhoc`.

**Artifact manifest.** The script emits, per run: `BASE_SHA=<40-hex>`
(git HEAD of the packaged checkout), `DIST=<abs path>`, one
`ARTIFACT name=<path> sha256=<hash>` line per file inside the .app
(paths relative to the .app root, `LC_ALL=C` sorted), the zip artifact
line, and a final `STATUS package_ok` (or `STATUS package_failed
reason=...` + exit 1 — `package_ok` is never emitted without a
complete manifest). The **per-file manifest is the CANONICAL,
reproducible record** (content-addressed; verified: two independent
runs at the same tree state produced byte-identical per-file hashes).
The `.app.zip` is `ditto -c -k --sequesterRsrc --keepParent
RemoteWindows.app RemoteWindows-<40-hex-sha>.app.zip`; the ZIP HASH
IS NOT GUARANTEED REPRODUCIBLE across runs/machines (archive metadata
/ file mtimes — empirically: same-SHA runs gave identical per-file
hashes but different zip hashes). The verbatim manifest below is from
the actual run at base SHA `4047ac68` (the per-file lines are
invariant at any branch head with the same tree state; the zip name
carries the SHA of the checkout that produced it):

```
BASE_SHA=4047ac68df12e0fef8d442559f739f63ac9bdb88
DIST=/Users/nnzlgg/pc-coherence/remote-windows-client/dist
ARTIFACT name=Contents/Info.plist sha256=57ad63eaf9ff3ea185333030c14352e577d2b27d2b5060146db7e295fdb718f2
ARTIFACT name=Contents/MacOS/RemoteWindowsApp sha256=b99a9f517a7afdedfd0663e5642036adeb8c2ba9954e195ed0e3f89c91f36a62
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/Info.plist sha256=643b37d000b45eeca6a4654ad23a0850b227812994c8f158043ff1172b0e9b12
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/Resources/Localizable.en.json sha256=1f82344568cd747603849e896b3dbbf8641ac1b111e292af7d36b37c065bae90
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeDirectory sha256=6185b8254545f7a7e730979eec83054d036de7df311517cf9cfd6c0897de0e33
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeRequirements sha256=987920904eab650e75788c054aa0b0524e6a80bfc71aa32df8d237a61743f986
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeResources sha256=2aa0dee2ba3e18d27a826d0730347b3a3036b394a2136ad82936feba3c805c9b
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeSignature sha256=e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/Info.plist sha256=643b37d000b45eeca6a4654ad23a0850b227812994c8f158043ff1172b0e9b12
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/Resources/Localizable.en.json sha256=1f82344568cd747603849e896b3dbbf8641ac1b111e292af7d36b37c065bae90
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeDirectory sha256=6185b8254545f7a7e730979eec83054d036de7df311517cf9cfd6c0897de0e33
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeRequirements sha256=987920904eab650e75788c054aa0b0524e6a80bfc71aa32df8d237a61743f986
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeResources sha256=2aa0dee2ba3e18d27a826d0730347b3a3036b394a2136ad82936feba3c805c9b
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeSignature sha256=e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
ARTIFACT name=Contents/_CodeSignature/CodeResources sha256=479348c6442705a34d05a3e432f6e8cf6d17f88f08a28838eaf95164e4a8d14c
ARTIFACT name=RemoteWindows-4047ac68df12e0fef8d442559f739f63ac9bdb88.app.zip sha256=1f4d0dcf241b6f20e0d24308c0c0d4ac7b5c52c833538f974d1a6571985f23f2
STATUS package_ok
```

**Current-state manifest (main
`82c450cd98e605a8ec99f8d8a80c755cd0bf017e`, 2026-12-04).** The on-disk
`dist/RemoteWindows.app` (produced by `tools/package_app.sh` at that
checkout — ad-hoc signed, `codesign --verify --strict` "valid on disk"
/ "satisfies its Designated Requirement") now carries the post-v0.1.0
fixes (UI fix + favorites). Per-file sha256 recomputed from the
on-disk bundle on 2026-12-04 (same layout and `LC_ALL=C` order as the
script's output):

```
BASE_SHA=82c450cd98e605a8ec99f8d8a80c755cd0bf017e
DIST=/Users/nnzlgg/pc-coherence/remote-windows-client/dist
ARTIFACT name=Contents/Info.plist sha256=57ad63eaf9ff3ea185333030c14352e577d2b27d2b5060146db7e295fdb718f2
ARTIFACT name=Contents/MacOS/RemoteWindowsApp sha256=0b921911d7952538ffbf160becb485c72e141383ef44ae62feeda96be24ba80b
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/Info.plist sha256=643b37d000b45eeca6a4654ad23a0850b227812994c8f158043ff1172b0e9b12
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/Resources/Localizable.en.json sha256=635c8f1ec2e304d06d44d45e831fa3449f6d268fd1e9d06467afc52a0637d068
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeDirectory sha256=44b35e5fe37f177d88fc5c2d9021b8bf538e9c39ac3fecfb4f20ad23d28e1efd
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeRequirements sha256=987920904eab650e75788c054aa0b0524e6a80bfc71aa32df8d237a61743f986
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeResources sha256=bc64959cb7a2bcca40306ea95a626d35b23cdfcfc49cfff31e9dde7301c846f7
ARTIFACT name=Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeSignature sha256=e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/Info.plist sha256=643b37d000b45eeca6a4654ad23a0850b227812994c8f158043ff1172b0e9b12
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/Resources/Localizable.en.json sha256=635c8f1ec2e304d06d44d45e831fa3449f6d268fd1e9d06467afc52a0637d068
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeDirectory sha256=44b35e5fe37f177d88fc5c2d9021b8bf538e9c39ac3fecfb4f20ad23d28e1efd
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeRequirements sha256=987920904eab650e75788c054aa0b0524e6a80bfc71aa32df8d237a61743f986
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeResources sha256=bc64959cb7a2bcca40306ea95a626d35b23cdfcfc49cfff31e9dde7301c846f7
ARTIFACT name=Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/Contents/_CodeSignature/CodeSignature sha256=e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
ARTIFACT name=Contents/_CodeSignature/CodeResources sha256=f7f86349097cbd157d802647160963bca3f8029ebbc4c6a4899be19324039f84
ARTIFACT name=RemoteWindows-82c450cd98e605a8ec99f8d8a80c755cd0bf017e.app.zip sha256=91e4954ece457fee307da0d8bc0737a3b9e4460a241ccc120c6a4f24f3c711cf
```

(The zip line is the ON-DISK value; per the mtime caveat above the zip
hash is not reproducible — the archive was re-created after the
82c450c commit, and its CONTENT is verified: the
`Contents/MacOS/RemoteWindowsApp` inside hashes to `0b921911…` above.
The per-file lines are the canonical record.)

**Ports / network posture.** LAN-only. TCP **47987** = signaling +
control (pairing-gated), TCP **47988** = encrypted media
(AES-256-GCM). The Client is a pure TCP client: it dials only the
user-entered host address; no DNS-to-internet requirement, no HTTP,
no telemetry, no update checks — no internet dependency anywhere on
the connect/pair/stream path.

**Signing & distribution limitation (honest).** This MVP release is
**ad-hoc signed only** — no Apple Developer ID, no notarization, no
entitlements. Consequence (Gatekeeper): a bundle built and run on the
same Mac runs fine; on ANOTHER Mac, Gatekeeper blocks an app from an
unidentified developer until the user right-click → Open (or
re-signs it). **Distribution to other Macs requires Developer ID
signing + notarization — future work, explicitly out of scope for
this MVP.**

**Known limitations (honest, v0.1.0 MVP).**

- **Real WGC-capture E2E over the LAN is NOT run** — WGC consent is a
  one-time USER action at the PC (per-image, session-0-incompatible).
  Live capture → H.264 → §9 media → VideoToolbox decode → display on a
  real Mac is a HUMAN-gated acceptance item (HUMAN:E2E); the headless
  loopback probe (60 decoded / 0 errors) proves the decode path only.
- **Multi-window display verification is HUMAN-gated** — z-order,
  dialogs above parents, modality, DPI-aware geometry on a real macOS
  display have not been visually accepted (HUMAN:DISPLAY; the build
  machine is headless — UI rendering NOT RUN).
- **Real power actions are NOT run** — the typed SLEEP/SHUTDOWN path
  is unit-verified (typed request → confirmation → one
  `system_power_request`; the real OS action is a separate
  HUMAN-gated acceptance item).
- **Named-app launch acceptance is HUMAN-gated** — launching a real
  Start-Menu app by app_id, verifying it runs, its windows are
  captured/shared, and dismissal works (HUMAN:APPS).
- **MacBook Client compatibility smoke is NOT run** — the MacBook is
  the Client's secondary supported target (Mac mini is primary);
  pending a separate smoke.
- The **signaling/control channel (47987) is plaintext** (pairing
  handshake HMAC-authenticated, media AES-256-GCM; TLS upgrade of
  47987 is the documented next hardening step — Host `SECURITY.md`,
  ADR-0001).
- **No Developer ID / notarization** (above) — local builds run;
  cross-machine distribution is future work.
- **The app writes no long-term log** — structured state is visible in
  the UI status lines (see `TROUBLESHOOTING.md` §7); crash triage is
  via Console.app / crash reports.

## Post-v0.1.0 — human-in-the-box fixes (2026-12-03/04, MERGED to main)

The first real-hardware run (2026-12-03/04, DESKTOP-PC ↔ Mac mini)
surfaced three in-box defects; all three are fixed and MERGED (full
evidence in each tree's `docs/STATUS.md`):

- **HI-BOX-UI-FIX @ `b2ef690a38c07829d7059487bffcdf0dd146a46f`**
  (Client): main-window content now scrolls in an `NSScrollView`
  (the Applications catalog was below the fold, unreachable) + the
  media status label refreshes when the media channel opens.
- **HI-BOX-VIDEO-FIX @ `6b9e7dba0276f3de8edeced6f495a30ff389ad2f`**
  (Host): the capture share-gate is re-evaluated on EVERY visibility
  transition (hidden→visible windows are now shared — before the fix
  they stayed permanently blank, zero frames, no WGC consent prompt);
  a WGC periodic frame request (dedicated RedrawWindow-cadence thread)
  makes static windows emit frames at the target rate (WGC delivers
  frames on content change only); resume-time surface-start failures
  are now logged (`capture.resume_failed`). This ROTATED the
  production host image — the NEW image needs its own one-time WGC
  consent grant (per-image) in the interactive session.
- **HI-BOX-FAV-01 @ `a0bdc1dbcb14603eb0cdbc40a3703849b34f24c4`**
  (Client): per-host Favorites filter + per-row star toggle in the
  Applications catalog (client-local, per-host persistence, +49 test
  checks → 2366/0).

**Current-state artifacts (2026-12-04, main
`82c450cd98e605a8ec99f8d8a80c755cd0bf017e`):** Client —
`dist/RemoteWindows.app/Contents/MacOS/RemoteWindowsApp` sha256
`0b921911d7952538ffbf160becb485c72e141383ef44ae62feeda96be24ba80b` +
`dist/RemoteWindows-82c450cd98e605a8ec99f8d8a80c755cd0bf017e.app.zip`
sha256
`91e4954ece457fee307da0d8bc0737a3b9e4460a241ccc120c6a4f24f3c711cf`
(current-state manifest above); Host —
`C:\rwh\release\6b9e7dba0276f3de8edeced6f495a30ff389ad2f\rwh-host.exe`
sha256
`66f6aecab21bfcff27a889ed88494aad2f1f41918926fbe090e66ff8127d34be`.
DESKTOP-PC was shut down on 2026-12-04 (explicit user request); the
human re-run (the last open acceptance item) is PENDING — the
step-by-step procedure is in `USER-ACTIONS.md` at the repo root.
