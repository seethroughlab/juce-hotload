#!/usr/bin/env bash
# Builds and packages juce-hotload for Linux, on Linux (Ubuntu 22.04 or later, or alike) for this machine's
# architecture. Needs a C++20 compiler, CMake, Python 3, and the ALSA, X11 and Xvfb packages, on Ubuntu:
#
#   sudo apt-get install build-essential cmake python3 libasound2-dev libx11-dev xvfb
#   tools/package_linux.sh 0.1.0
#
# Output: dist/juce-hotload-<version>-Linux-<arch>.tar.gz: the two programs, the MIDI library and the licences, in
# one folder. The programs need glibc as new as the machine's that built them, so build on the oldest system to
# support.
set -euo pipefail
VERSION=${1:?usage: tools/package_linux.sh <version>}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD=${BUILD:-$ROOT/build-release}
cd "$ROOT"
grep -q "project(juce_hotload VERSION $VERSION " CMakeLists.txt || { echo "CMakeLists.txt is not at version $VERSION"; exit 1; }

cmake -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build "$BUILD" -j "$(nproc)"
# The chain tests take minutes; CI runs them. The window tests need a display: Xvfb's.
xvfb-run -a ctest --test-dir "$BUILD" --output-on-failure -E chain_tests

NAME=juce-hotload-$VERSION-Linux-$(uname -m)
OUT=$ROOT/dist/$NAME
rm -rf "$OUT" "$OUT.tar.gz"
mkdir -p "$OUT"
cp "$BUILD/juce-hotload" "$BUILD/juce-hotload-helper" "$OUT/"
strip "$OUT/juce-hotload" "$OUT/juce-hotload-helper"
cp -r "$BUILD/MIDI" "$OUT/MIDI"
cp LICENSE THIRD_PARTY_NOTICES.md README.md CHANGELOG.md "$OUT/"
tar -C "$ROOT/dist" -czf "$OUT.tar.gz" "$NAME"
(cd "$ROOT/dist" && sha256sum "$NAME.tar.gz" | tee "$NAME.tar.gz.sha256")
echo "$OUT.tar.gz"
