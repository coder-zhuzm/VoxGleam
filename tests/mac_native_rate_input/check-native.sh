#!/bin/bash
# Only fake data runs. The SDK adapter is linked but never loaded/executed.
set -euo pipefail
test "$(uname -s)" = Darwin
test "$(uname -m)" = arm64
case "$(xcrun --sdk macosx --show-sdk-version)" in 27|27.*) ;; *) exit 2 ;; esac
root=$(cd "$(dirname "$0")/../.." && pwd)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/voxgleam-native-input-link.XXXXXX")
echo "Proof binaries: $scratch"
cd "$root"
cxx=(xcrun --sdk macosx clang++ -std=c++20 -arch arm64 -I. -Wall -Wextra -Wpedantic -Werror)
"${cxx[@]}" tests/mac_native_rate_input/fixture.cpp -o "$scratch/fixture"
"$scratch/fixture"
"${cxx[@]}" -DVOXGLEAM_BUILD_MAC_NATIVE_RATE_INPUT_PROBE=1 -dynamiclib \
  core/recording/mac_native_rate_input_sdk.mm \
  -framework AudioToolbox -framework AudioUnit -framework CoreAudio -framework CoreFoundation \
  -o "$scratch/libVoxGleamMacNativeInputProbe.dylib"
file "$scratch/libVoxGleamMacNativeInputProbe.dylib"
nm -u "$scratch/libVoxGleamMacNativeInputProbe.dylib" > "$scratch/symbols"
grep -Eq '(^|[[:space:]])_AudioObjectGetPropertyData$' "$scratch/symbols"
grep -Eq '(^|[[:space:]])_AudioUnitGetProperty$' "$scratch/symbols"
if grep -Ei 'AudioObjectSet|AudioUnitSet|AudioDeviceStart|AudioOutputUnitStart|AudioUnitRender|AudioUnitInitialize|AudioComponentInstanceNew|AVCapture|AVAudio|DeviceCreate|TapCreate' "$scratch/symbols"; then
  echo "Unexpected device-control, permission or I/O symbol" >&2
  exit 1
fi
echo "PASS arm64 Mac native-rate input metadata adapter linked; no native code executed."
