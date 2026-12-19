#!/usr/bin/env bash
# Builds and packages juce-hotload for Windows, from Git Bash with Visual Studio 2022 installed.
#
#   tools/package_windows.sh 0.1.0
#
# Output: dist/juce-hotload-<version>-Windows.zip: the two programs, the MIDI library and the licences, in one
# folder. Not code-signed (no Windows certificate yet), so Windows may warn about an unknown publisher.
set -euo pipefail
VERSION=${1:?usage: tools/package_windows.sh <version>}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD=$ROOT/build-release
cd "$ROOT"
grep -q "project(juce_hotload VERSION $VERSION " CMakeLists.txt || { echo "CMakeLists.txt is not at version $VERSION"; exit 1; }

cmake -S . -B "$BUILD" -G "Visual Studio 17 2022" -A x64 -DBUILD_TESTING=ON
cmake --build "$BUILD" --config Release -j 8
ctest --test-dir "$BUILD" -C Release --output-on-failure -E chain_tests   # the chain tests take minutes; CI runs them

NAME=juce-hotload-$VERSION-Windows
OUT=$ROOT/dist/$NAME
rm -rf "$OUT" "$OUT.zip"
mkdir -p "$OUT"
cp "$BUILD/Release/juce-hotload.exe" "$BUILD/Release/juce-hotload-helper.exe" "$OUT/"
cp -r "$BUILD/MIDI" "$OUT/MIDI"
cp LICENSE "$OUT/LICENSE.txt"
cp THIRD_PARTY_NOTICES.md README.md CHANGELOG.md "$OUT/"
(cd "$ROOT/dist" && powershell -NoProfile -Command "Compress-Archive -Path '$NAME' -DestinationPath '$NAME.zip' -Force")
sha256sum "$OUT.zip" | tee "$OUT.zip.sha256"
echo "$OUT.zip"
