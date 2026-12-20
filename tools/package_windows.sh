#!/usr/bin/env bash
# Builds and packages juce-hotload for Windows, from Git Bash with Visual Studio 2022 or later installed.
#
#   tools/package_windows.sh 0.1.0
#
# Output: dist/juce-hotload-<version>-Windows.zip: the two programs, the MIDI library and the licences, in one
# folder. The zip this makes is not code-signed: releases are built and signed by .github/workflows/release-windows.yml
# (CODE_SIGNING_POLICY.md).
set -euo pipefail
VERSION=${1:?usage: tools/package_windows.sh <version>}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD=$ROOT/build-release
cd "$ROOT"
grep -q "project(juce_hotload VERSION $VERSION " CMakeLists.txt || { echo "CMakeLists.txt is not at version $VERSION"; exit 1; }

# The newest Visual Studio installed (2022 or later), or $CMAKE_GENERATOR.
cmake -S . -B "$BUILD" -A x64 -DBUILD_TESTING=ON
cmake --build "$BUILD" --config Release -j 8
# The chain tests take minutes; CI runs them. A failed suite gets one more try, as in CI (shared runners stall).
ctest --test-dir "$BUILD" -C Release --output-on-failure -E chain_tests --repeat until-pass:2

NAME=juce-hotload-$VERSION-Windows
OUT=$ROOT/dist/$NAME
rm -rf "$OUT" "$OUT.zip"
mkdir -p "$OUT"
cp "$BUILD/Release/juce-hotload.exe" "$BUILD/Release/juce-hotload-helper.exe" "$OUT/"
cp -r "$BUILD/MIDI" "$OUT/MIDI"
cp LICENSE "$OUT/LICENSE.txt"
cp THIRD_PARTY_NOTICES.md README.md CHANGELOG.md "$OUT/"
# NO_ZIP=1 stops here: the release workflow has the programs signed first, then zips the folder.
if [ "${NO_ZIP:-}" = 1 ]; then echo "$OUT"; exit 0; fi
# Windows' own tar (bsdtar, in Windows 10 and later), not PowerShell's Compress-Archive: Windows PowerShell 5 writes
# the paths in the zip with backslashes, which some unzip tools on macOS and Linux turn into odd file names.
(cd "$ROOT/dist" && "$SYSTEMROOT/System32/tar.exe" -a -cf "$NAME.zip" "$NAME")
sha256sum "$OUT.zip" | tee "$OUT.zip.sha256"
echo "$OUT.zip"
