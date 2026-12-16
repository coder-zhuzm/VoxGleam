#!/usr/bin/env bash
set -euo pipefail
src=ec56bf720aa6304f474286b54cef6cde38709f45
js=d6181bde38d858c283c3b7bf699ce6340c050b5d
ms=67b33abe1558160ed76ada1322329b0e9e058b02
[[ "$(git -C "$1" rev-parse HEAD)" == "$src" ]]
[[ "$(sw_vers -productVersion)" == 27.* && "$(uname -m)" == arm64 ]]
umask 077
recipe_dir="$(cd "$(dirname "$0")"; pwd -P)"
sourcedir="$(cd "$1"; pwd -P)"
cd "$sourcedir"
q="$(mktemp -d "$(cd "$RUNNER_TEMP"; pwd -P)/vox-draft.XXXXXX")"
git clone --depth 1 --branch 8.0.8 https://github.com/juce-framework/JUCE.git "$q/juce"
git clone --depth 1 --branch v1.2.6 https://github.com/jiixyj/libebur128.git "$q/meter"
[[ "$(git -C "$q/juce" rev-parse HEAD)" == "$js" ]]
[[ "$(git -C "$q/meter" rev-parse HEAD)" == "$ms" ]]
cmake -S "$q/meter" -B "$q/mbuild" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0 -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED_LIBS=ON -DENABLE_TESTS=OFF '-DCMAKE_INSTALL_NAME_DIR=@loader_path/../Frameworks' -DCMAKE_BUILD_WITH_INSTALL_NAME_DIR=ON
cmake --build "$q/mbuild" --parallel 2 --target ebur128
p="$(find "$q/mbuild" -type f -name 'libebur128*.dylib' -print)"
[[ -f "$p" && ! -L "$p" ]]
msha="$(shasum -a 256 "$p" | cut -d' ' -f1)"
python3 -B scripts/release/stage_macos.py check-meter --meter "$p" --meter-commit "$ms" --meter-sha256 "$msha"
cmake -S . -B "$q/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0 -DBUILD_TESTING=OFF -DVOXGLEAM_BUILD_DESKTOP=ON -DVOXGLEAM_BUILD_VST3=OFF -DVOXGLEAM_BUILD_MAC_PLUGIN_FIXTURES=OFF -DVOXGLEAM_ENABLE_DESKTOP_SMOKE=OFF -DVOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD=OFF -DVOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE=OFF -DVOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW=ON -DVOXGLEAM_MAC_BUNDLED_METER=ON "-DVOXGLEAM_JUCE_SOURCE_DIR=$q/juce" "-DVOXGLEAM_MAC_METER_SOURCE=$q/meter" "-DVOXGLEAM_MAC_METER_DYLIB=$p" "-DVOXGLEAM_MAC_METER_COMMIT=$ms" "-DVOXGLEAM_MAC_METER_SHA256=$msha"
cmake --build "$q/build" --parallel 2 --target VoxGleamDesktop
app="$q/build/apps/desktop/VoxGleamDesktop_artefacts/Release/VoxGleam.app"
program="$app/Contents/MacOS/VoxGleam"
[[ "$(lipo -archs "$program")" == arm64 ]]
otool -L "$program"
mkdir "$q/input" "$q/archive"
ditto "$app" "$q/input/VoxGleam.app"
version="$(sed -nE 's/^project\(VoxGleam VERSION ([0-9]+\.[0-9]+\.[0-9]+).*$/\1/p' CMakeLists.txt)"
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
printf '%s\n' "$version" > "$q/input/VERSION.txt"
printf 'VoxGleam Mac 27 Apple Silicon development acceptance only.\nNo Developer ID signing or Apple notarization; default Gatekeeper launch is not verified.\nNo VST/AU, FLAC or MP3; Ogg Vorbis is waveform-only.\nSource commit: %s\n' "$src" > "$q/input/QUICKSTART.txt"
bash "$recipe_dir/assemble-mac-licensing.sh" --project "$PWD" --juce "$q/juce" --meter-source "$q/meter" --meter-dylib "$p" --stage "$q/input" --licenses "$recipe_dir/licenses" --build-recipe "$recipe_dir/build-mac-acceptance.sh" --out "$q/metadata"
python3 -B scripts/release/stage_macos.py stage --input "$q/input" --output "$q/stage" --meter "$p" --meter-commit "$ms" --meter-sha256 "$msha" --source-commit "$src" > "$q/receipt.json"
python3 -B scripts/release/stage_macos.py verify --stage "$q/stage" --meter-commit "$ms" --meter-sha256 "$msha" --source-commit "$src" > "$q/recheck.json"
cmp "$q/receipt.json" "$q/recheck.json"
python3 -B scripts/release/preflight.py --target macos27-arm64 --stage "$q/stage" --source-commit "$src" > "$q/preflight.json"
python3 -B scripts/release/archive_candidate.py --target macos27-arm64 --component desktop --stage "$q/stage" --receipt "$q/receipt.json" --write-zip-to "$q/archive"
candidate="$(find "$q/archive" -maxdepth 1 -type f -name '*.zip' -print)"
[[ -f "$candidate" ]]
unzip -tq "$candidate"
shasum -a 256 "$candidate"

binary="VoxGleam-$version-macos27-arm64-${src:0:12}-desktop.zip"
src_asset="VoxGleam-corresponding-source-${src:0:12}.tar.gz"
mkdir "$q/assets" "$q/unpack" "$q/metadata/license-inputs"
cp "$recipe_dir"/licenses/*.txt "$q/metadata/license-inputs/"
cp "$recipe_dir/assemble-mac-licensing.sh" "$q/metadata/"
/usr/bin/ditto -x -k "$candidate" "$q/unpack"
python3 -B scripts/release/stage_macos.py verify --stage "$q/unpack" --meter-commit "$ms" --meter-sha256 "$msha" --source-commit "$src" > "$q/unpack-receipt.json"
cmp "$q/receipt.json" "$q/unpack-receipt.json"
mv "$candidate" "$q/assets/$binary"
cp "$q/receipt.json" "$q/assets/stage-receipt.json"
tar -czf "$q/assets/$src_asset" -C "$q/metadata" .
(
  cd "$q/assets"
  shasum -a 256 "$binary" "$src_asset" stage-receipt.json > SHA256SUMS
)
echo "VOX_DRAFT_WORK=$q" >> "$GITHUB_ENV"
echo "VOX_DRAFT_BINARY=$binary" >> "$GITHUB_ENV"
echo "VOX_DRAFT_SOURCE_ASSET=$src_asset" >> "$GITHUB_ENV"
printf 'Frozen source %s built, staged and validated after ZIP extraction. Draft upload is a separate gated step.\n' "$src"
