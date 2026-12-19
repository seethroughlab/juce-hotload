#!/bin/zsh
# Builds, signs, notarizes and packages juce-hotload for macOS.
#
#   tools/release.sh 0.1.0                  # the version must match CMakeLists.txt's project(VERSION)
#   tools/release.sh 0.1.0 --no-notarize    # everything but Apple's notary service (a quick local check)
#
# Needs the "Developer ID Application" identity below in the keychain, and notarization credentials stored once as
# a keychain profile (xcrun notarytool store-credentials NAME; $JUCE_HOTLOAD_NOTARY_PROFILE, default "antiphon").
# Runs on a Mac of the team's, never in public CI. Output: dist/juce-hotload-<version>-macOS.dmg, notarized and
# stapled, with the app (Apple silicon and Intel) and the licences.
set -euo pipefail

VERSION=${1:?usage: tools/release.sh <version> [--no-notarize]}
NOTARIZE=1
for arg in "${@:2}"; do
  case $arg in
    --no-notarize) NOTARIZE=0 ;;
    *) print "unknown option: $arg"; exit 1 ;;
  esac
done
IDENTITY=${JUCE_HOTLOAD_IDENTITY:-"Developer ID Application: See-through Lab LLC (7JL9RZ9C8P)"}
PROFILE=${JUCE_HOTLOAD_NOTARY_PROFILE:-antiphon}
ROOT=${0:A:h:h}
BUILD=$ROOT/build-release
DIST=$ROOT/dist
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
step() { print -P "\n%B== $1%b" }

cd "$ROOT"
grep -q "project(juce_hotload VERSION $VERSION " CMakeLists.txt || { print "CMakeLists.txt is not at version $VERSION"; exit 1; }
[[ -z $(git status --porcelain) ]] || { print "the working tree has changes: commit them first"; exit 1; }
security find-identity -v -p codesigning | grep -q "$IDENTITY" || { print "no signing identity: $IDENTITY"; exit 1; }
if (( NOTARIZE )); then
  xcrun notarytool history --keychain-profile "$PROFILE" >/dev/null || { print "no notarytool profile '$PROFILE'"; exit 1; }
fi

step "build (Release, Apple silicon and Intel)"
cmake -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" -DBUILD_TESTING=ON
cmake --build "$BUILD" -j 8

step "test"
ctest --test-dir "$BUILD" --output-on-failure -E chain_tests   # the chain tests take minutes; CI runs them

APP=$WORK/juce-hotload.app
ditto "$BUILD/juce-hotload.app" "$APP"
cp LICENSE "$APP/Contents/Resources/LICENSE.txt"
cp THIRD_PARTY_NOTICES.md "$APP/Contents/Resources/THIRD_PARTY_NOTICES.md"

step "sign (inside out, hardened runtime, secure timestamp)"
codesign --force --timestamp --options runtime --entitlements window/helper.entitlements \
         --sign "$IDENTITY" "$APP/Contents/Helpers/juce-hotload-helper"
codesign --force --timestamp --options runtime --entitlements window/engine.entitlements \
         --sign "$IDENTITY" "$APP/Contents/Helpers/juce-hotload"
codesign --force --timestamp --options runtime --sign "$IDENTITY" "$APP"
codesign --verify --deep --strict --verbose=2 "$APP"

if (( NOTARIZE )); then
  step "notarize the app"
  ditto -c -k --keepParent "$APP" "$WORK/app.zip"
  xcrun notarytool submit "$WORK/app.zip" --keychain-profile "$PROFILE" --wait
  xcrun stapler staple "$APP"
fi

step "make the disk image"
mkdir -p "$DIST" "$WORK/dmg"
ditto "$APP" "$WORK/dmg/juce-hotload.app"
ln -s /Applications "$WORK/dmg/Applications"
DMG=$DIST/juce-hotload-$VERSION-macOS.dmg
rm -f "$DMG"
hdiutil create -quiet -volname "juce-hotload $VERSION" -srcfolder "$WORK/dmg" -fs HFS+ -format UDZO "$DMG"
codesign --force --timestamp --sign "$IDENTITY" "$DMG"

if (( NOTARIZE )); then
  step "notarize the disk image"
  xcrun notarytool submit "$DMG" --keychain-profile "$PROFILE" --wait
  xcrun stapler staple "$DMG"
  step "check as Gatekeeper will"
  xcrun stapler validate "$DMG"
  spctl --assess --type execute --verbose=2 "$APP"
  spctl --assess --type open --context context:primary-signature --verbose=2 "$DMG"
fi

shasum -a 256 "$DMG" | tee "$DMG.sha256"
print "\n$DMG"
