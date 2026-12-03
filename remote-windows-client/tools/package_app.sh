#!/bin/bash
# package_app.sh — deterministic release packaging for the macOS Client.
#
# WHAT IT DOES (packaging only — no smoke tests, no network, no credentials)
#   1. Release-builds the app:
#          swift build -c release --product RemoteWindowsApp
#      (product-scoped on purpose: the package's dev-only test-runner
#      executable `RemoteWindowsAppTests` uses `@testable import
#      RemoteWindowsCore` and does NOT compile in release mode — SwiftPM
#      does not pass -enable-testing in release, and Swift 6.4's explicit
#      module build rejects the import. That is a pre-existing package
#      property of the dev harness, not of the app; the shipped product
#      (RemoteWindowsApp + RemoteWindowsCore) compiles in release. The
#      app binary here is a genuine -O/WMO release build, never a debug
#      substitute.)
#   2. Assembles dist/RemoteWindows.app:
#        Contents/Info.plist                    (static, see below)
#        Contents/MacOS/RemoteWindowsApp        (release binary)
#        Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle/
#        Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle/
#      The SwiftPM resource bundle (carrying Localizable.en.json for the
#      L10n helper, which loads via Bundle.module) is copied in TWO
#      locations because the release Bundle.module accessor resolves
#      different candidates depending on launch mode (verified
#      empirically, macOS 27.2.1):
#        - launched via LaunchServices (`open App.app` / Finder):
#          Bundle.main.bundleURL = <App.app>, Bundle.main.resourceURL =
#          <App.app>/Contents/Resources  -> the Contents/Resources copy
#          is what resolves;
#        - executed directly (Contents/MacOS/RemoteWindowsApp):
#          Bundle.main.bundleURL = <App.app>/Contents/MacOS -> the
#          Contents/MacOS copy is what resolves.
#      Either copy missing = Bundle.module fatalError at startup (the app
#      builds its main window from L10n strings immediately).
#   3. Ad-hoc signs (nested code objects first, then the .app — codesign
#      rejects an unsigned nested bundle; `--deep` is deprecated):
#          codesign --force --sign - --timestamp=none <each .bundle>
#          codesign --force --sign - --timestamp=none App.app
#      and verifies:  codesign --verify --strict App.app
#      (Apple Developer ID signing / notarization is OUT OF SCOPE for
#      this MVP — see docs/RELEASE_NOTES.md.)
#   4. Emits the machine-readable artifact manifest: one
#          ARTIFACT name=<path> sha256=<hash>
#      line per file inside the .app (paths relative to the .app root,
#      LC_ALL=C sorted) — this per-file manifest is the CANONICAL
#      artifact record (it is content-addressed and reproducible) —
#      plus the .app.zip artifact line, plus a final
#          STATUS package_ok
#      (or STATUS package_failed reason=... and exit 1; package_ok is
#      never emitted without a complete manifest).
#
# USAGE (from the repo root or the client tree — paths resolve from this
# script's own location; no hardcoded machine paths):
#   sh tools/package_app.sh [--dist <dir>]
#
# OUTPUTS (under the dist dir, default <client tree>/dist/):
#   RemoteWindows.app                     the signed bundle
#   RemoteWindows-<40-hex-sha>.app.zip    ditto -c -k --sequesterRsrc --keepParent
#   release_build.log / codesign.log      build + signing logs (triage)
#   <40-hex-sha> = `git rev-parse HEAD` of the checkout being packaged.
#
# NOTE: the .app.zip hash is NOT guaranteed byte-reproducible across
# machines (archive metadata / mtimes); the per-file ARTIFACT manifest is
# the canonical, reproducible record.

set -u

fail() {
  echo "STATUS package_failed reason=$1"
  exit 1
}

CLIENT_ROOT="$(cd "$(dirname "$0")/.." && pwd)" || fail "cannot resolve client root"

DIST=""
while [ $# -gt 0 ]; do
  case "$1" in
    --dist)
      [ $# -ge 2 ] || fail "missing value for --dist"
      DIST="$2"
      shift 2
      ;;
    --dist=*)
      DIST="${1#--dist=}"
      shift
      ;;
    *)
      fail "unknown argument: $1"
      ;;
  esac
done
[ -n "$DIST" ] || DIST="$CLIENT_ROOT/dist"
case "$DIST" in
  /*) ;;
  *) DIST="$PWD/$DIST" ;;
esac

command -v swift >/dev/null 2>&1 || fail "swift toolchain not found (need macOS Command Line Tools)"
BASE_SHA="$(git -C "$CLIENT_ROOT" rev-parse HEAD 2>/dev/null)" || fail "not a git checkout (need a base SHA for the artifact name)"

echo "BASE_SHA=$BASE_SHA"
echo "DIST=$DIST"

cd "$CLIENT_ROOT" || fail "cannot cd to $CLIENT_ROOT"
mkdir -p "$DIST" || fail "cannot create dist dir: $DIST"

# --- 1. release build -----------------------------------------------------
swift build -c release --product RemoteWindowsApp \
  > "$DIST/release_build.log" 2>&1 \
  || fail "release build failed (log: $DIST/release_build.log)"

BIN_PATH="$(swift build -c release --product RemoteWindowsApp --show-bin-path 2>/dev/null)" \
  || fail "could not determine release bin path"
[ -n "$BIN_PATH" ] || fail "empty release bin path"

BIN="$BIN_PATH/RemoteWindowsApp"
[ -x "$BIN" ] || fail "release binary not found: $BIN"

RB="$BIN_PATH/RemoteWindows_RemoteWindowsCore.bundle"
[ -d "$RB" ] || fail "SwiftPM resource bundle not found: $RB"
L10N_COUNT="$(find "$RB" -type f -name 'Localizable.en.json' | wc -l | tr -d ' ')"
[ "$L10N_COUNT" = "1" ] || fail "Localizable.en.json not found (or duplicated) in the resource bundle"

# --- 2. assemble the .app --------------------------------------------------
APP="$DIST/RemoteWindows.app"
rm -rf "$APP" || fail "cannot remove old $APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" \
  || fail "cannot create bundle directories"

cp "$BIN" "$APP/Contents/MacOS/RemoteWindowsApp" \
  || fail "copying release binary into the bundle"
cp -R "$RB" "$APP/Contents/MacOS/" \
  || fail "copying resource bundle (MacOS location)"
cp -R "$RB" "$APP/Contents/Resources/" \
  || fail "copying resource bundle (Resources location)"

cat > "$APP/Contents/Info.plist" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleDevelopmentRegion</key>
	<string>en</string>
	<key>CFBundleExecutable</key>
	<string>RemoteWindowsApp</string>
	<key>CFBundleIdentifier</key>
	<string>com.pc-coherence.remotewindows</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>CFBundleName</key>
	<string>RemoteWindows</string>
	<key>CFBundleDisplayName</key>
	<string>Remote Windows Client</string>
	<key>CFBundlePackageType</key>
	<string>APPL</string>
	<key>CFBundleShortVersionString</key>
	<string>0.1.0</string>
	<key>CFBundleVersion</key>
	<string>0.1.0</string>
	<key>LSMinimumSystemVersion</key>
	<string>13.0</string>
	<key>NSHighResolutionCapable</key>
	<true/>
</dict>
</plist>
EOF

plutil -lint "$APP/Contents/Info.plist" > /dev/null 2>&1 \
  || fail "Info.plist failed plutil lint"

# --- 3. ad-hoc sign + verify ----------------------------------------------
# Nested code objects (the resource bundles) must be signed before the
# outer .app; --deep is deprecated, so sign each explicitly.
codesign --force --sign - --timestamp=none \
  "$APP/Contents/MacOS/RemoteWindows_RemoteWindowsCore.bundle" \
  > "$DIST/codesign.log" 2>&1 \
  || fail "ad-hoc codesign of MacOS resource bundle failed (log: $DIST/codesign.log)"
codesign --force --sign - --timestamp=none \
  "$APP/Contents/Resources/RemoteWindows_RemoteWindowsCore.bundle" \
  >> "$DIST/codesign.log" 2>&1 \
  || fail "ad-hoc codesign of Resources resource bundle failed (log: $DIST/codesign.log)"
codesign --force --sign - --timestamp=none "$APP" \
  >> "$DIST/codesign.log" 2>&1 \
  || fail "ad-hoc codesign failed (log: $DIST/codesign.log)"
codesign --verify --strict --verbose=2 "$APP" >> "$DIST/codesign.log" 2>&1 \
  || fail "codesign verification failed (log: $DIST/codesign.log)"

# --- 4. artifact manifest (per-file SHA256 — canonical) --------------------
FILE_LIST="$DIST/.filelist.$$"
(
  cd "$APP" || exit 1
  find . -type f | sed 's|^\./||' | LC_ALL=C sort
) > "$FILE_LIST" || fail "listing .app contents failed"

while IFS= read -r f; do
  [ -n "$f" ] || continue
  h="$(shasum -a 256 "$APP/$f" | awk '{print $1}')" || fail "sha256 failed for $f"
  [ -n "$h" ] || fail "sha256 failed for $f"
  echo "ARTIFACT name=$f sha256=$h"
done < "$FILE_LIST"
rm -f "$FILE_LIST" || fail "cleanup of $FILE_LIST failed"

# --- 5. zip artifact -------------------------------------------------------
ZIP_NAME="RemoteWindows-$BASE_SHA.app.zip"
rm -f "$DIST/$ZIP_NAME"
( cd "$DIST" && ditto -c -k --sequesterRsrc --keepParent RemoteWindows.app "$ZIP_NAME" ) \
  || fail "ditto zip failed"
ZIP_HASH="$(shasum -a 256 "$DIST/$ZIP_NAME" | awk '{print $1}')"
[ -n "$ZIP_HASH" ] || fail "sha256 failed for $ZIP_NAME"
echo "ARTIFACT name=$ZIP_NAME sha256=$ZIP_HASH"

echo "STATUS package_ok"
