#!/bin/bash
# Builds an isolated ARM64 SDK link check. No app is built/launched. Native
# permission/AudioUnit functions are never called by the synthetic fixture.
set -euo pipefail
test "$(uname -s)" = Darwin
test "$(uname -m)" = arm64
case "$(xcrun --sdk macosx --show-sdk-version)" in 27|27.*) ;; *) exit 2 ;; esac
root=$(cd "$(dirname "$0")/../.." && pwd)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/voxgleam-capture-link.XXXXXX")
echo "Proof binaries: $scratch"
cd "$root"
cxx=(xcrun --sdk macosx clang++ -std=c++20 -arch arm64 -I. -Icore/dsp/include)
"${cxx[@]}" tests/mac_capture_bridge/bridge.cpp -o "$scratch/bridge-fixture"
"${cxx[@]}" -DVOXGLEAM_BUILD_MAC_RAW_INPUT=1 tests/mac_capture_bridge/bridge.cpp -o "$scratch/bridge-identity-fixture"
"$scratch/bridge-identity-fixture"
"$scratch/bridge-fixture"
"${cxx[@]}" -DVOXGLEAM_BUILD_MAC_RAW_INPUT=1 -fobjc-arc -dynamiclib \
  core/recording/mac_capture_bridge.mm core/recording/mac_raw_input.mm \
  -framework AVFoundation -framework Foundation -framework AudioToolbox \
  -framework AudioUnit -framework CoreAudio -framework CoreFoundation \
  -o "$scratch/libVoxGleamMacCaptureLinkCheck.dylib"
file "$scratch/libVoxGleamMacCaptureLinkCheck.dylib"
nm -u "$scratch/libVoxGleamMacCaptureLinkCheck.dylib" >"$scratch/native-symbols.txt"
grep '_OBJC_CLASS_$_AVCaptureDevice' "$scratch/native-symbols.txt"
grep '_AudioUnitRender' "$scratch/native-symbols.txt"
echo "PASS arm64 Mac capture bridge linked; no device, microphone or permission dialog was opened."
