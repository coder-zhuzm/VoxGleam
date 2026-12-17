#!/bin/bash
# VoxGleam · 声择 | Mac 本机构建；不会安装依赖、获取已发布的应用或关闭安全检查。
set -euo pipefail
umask 077
export LC_ALL=C
export PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
src_pin=0484ca8456f22c780c73335b82e9608928d5a2d8
juce_pin=d6181bde38d858c283c3b7bf699ce6340c050b5d
meter_pin=67b33abe1558160ed76ada1322329b0e9e058b02
fail() { printf 'VoxGleam：%s\n' "$*" >&2; exit 1; }
launch=1
if [[ "$#" == 1 && "$1" == --build-only ]]; then launch=0
elif [[ "$#" != 0 ]]; then fail '用法：bash build-voxgleam-mac.sh [--build-only]'; fi
[[ "$(uname -s)" == Darwin && "$(uname -m)" == arm64 ]] ||
    fail '需要 Apple Silicon Mac 的原生终端。'
os="$(/usr/bin/sw_vers -productVersion)"
[[ "${os%%.*}" =~ ^[0-9]+$ ]] && (( ${os%%.*} >= 27 )) || fail '需要 macOS 27 或以上。'
/usr/bin/xcode-select -p >/dev/null 2>&1 || fail '缺少 Apple 命令行开发工具，未自动安装。'
sdk="$(/usr/bin/xcrun --sdk macosx --show-sdk-version 2>/dev/null)" ||
    fail '现有 Apple 开发工具不可用，请先检查所选 Xcode 或命令行工具。'
[[ "${sdk%%.*}" =~ ^[0-9]+$ ]] && (( ${sdk%%.*} >= 27 )) ||
    fail "当前 macOS SDK 为 $sdk，需要 27 或以上。"
for tool in cmake ninja python3; do
    command -v "$tool" >/dev/null || fail "缺少 $tool，未自动安装。"
done
python3 -B -c 'import sys;sys.exit(sys.version_info < (3,10))' ||
    fail '需要 Python 3.10 或以上，未自动安装。'
cmake_version="$(cmake --version)"
cmake_version="${cmake_version%%$'\n'*}"
[[ "$cmake_version" =~ ^cmake\ version\ ([0-9]+)\.([0-9]+)\. ]] ||
    fail '无法识别 CMake 版本。'
if (( BASH_REMATCH[1] < 3 || (BASH_REMATCH[1] == 3 && BASH_REMATCH[2] < 24) )); then
    fail '需要 CMake 3.24 或以上，未自动安装。'
fi
ninja --version >/dev/null || fail 'Ninja 无法运行。'
/usr/bin/git --version >/dev/null || fail 'Apple Git 无法运行。'
[[ -n "${HOME:-}" && -d "$HOME" && -w "$HOME" ]] || fail '用户目录不存在或不可写。'
home="$(cd "$HOME"; pwd -P)"
work="$(/usr/bin/mktemp -d "$home/VoxGleam-local.XXXXXXXX")"
trap 'rc=$?; if (( rc != 0 )); then printf "本次构建未完成；没有覆盖既有安装。日志可检查：%s\n" "$work" >&2; fi' EXIT
printf '独立构建目录：%s\n' "$work"
# 只在构建子进程中屏蔽环境注入和 Git 用户配置，不修改任一系统设置。
unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_INSERT_LIBRARIES \
      CC CXX CMAKE_GENERATOR CMAKE_TOOLCHAIN_FILE \
      GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_CONFIG_PARAMETERS GIT_CONFIG_COUNT \
      GIT_OBJECT_DIRECTORY GIT_ALTERNATE_OBJECT_DIRECTORIES GIT_TEMPLATE_DIR GIT_ASKPASS \
      GIT_TRACE GIT_TRACE_PACKET GIT_TRACE_CURL GIT_CURL_VERBOSE
export GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null GIT_TERMINAL_PROMPT=0
git_local() {
    /usr/bin/git -c credential.helper= -c core.hooksPath=/dev/null -c protocol.file.allow=never "$@"
}
check_pin() {
    local dir="$1" pin="$2"
    [[ "$(git_local -C "$dir" rev-parse HEAD)" == "$pin" ]] || fail '源码版本不符。'
    [[ -z "$(git_local -C "$dir" status --porcelain --untracked-files=all)" ]] ||
        fail '源码目录有非预期改动。'
}
fetch_pin() {
    local dir="$1" origin="$2" pin="$3"
    git_local init --quiet "$dir"
    git_local -C "$dir" fetch --quiet --depth 1 --no-tags "$origin" "$pin"
    git_local -C "$dir" checkout --quiet --detach FETCH_HEAD
    check_pin "$dir" "$pin"
}
echo '下载三个固定版本的公开源代码；不下载预编译应用。'
src="$work/source"
juce="$work/JUCE"
meter="$work/libebur128"
fetch_pin "$src" https://github.com/coder-zhuzm/VoxGleam.git "$src_pin"
fetch_pin "$juce" https://github.com/juce-framework/JUCE.git "$juce_pin"
fetch_pin "$meter" https://github.com/jiixyj/libebur128.git "$meter_pin"
flags=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64
       -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0)
echo '构建本地响度库和桌面应用。'
cmake -S "$meter" -B "$work/meter-build" "${flags[@]}" \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED_LIBS=ON -DENABLE_TESTS=OFF \
    '-DCMAKE_INSTALL_NAME_DIR=@loader_path/../Frameworks' -DCMAKE_BUILD_WITH_INSTALL_NAME_DIR=ON
cmake --build "$work/meter-build" --target ebur128 --parallel 2
lib="$work/meter-build/libebur128.1.2.6.dylib"
[[ -f "$lib" && ! -L "$lib" ]] || fail '找不到刚编译的响度库。'
meter_sha="$(/usr/bin/shasum -a 256 "$lib" | /usr/bin/awk '{print $1}')"
stage_script="$src/scripts/release/stage_macos.py"
python3 -B "$stage_script" check-meter --meter "$lib" --meter-commit "$meter_pin" --meter-sha256 "$meter_sha"
cmake -S "$src" -B "$work/desktop-build" "${flags[@]}" -DBUILD_TESTING=OFF \
    -DVOXGLEAM_BUILD_DESKTOP=ON -DVOXGLEAM_BUILD_VST3=OFF -DVOXGLEAM_BUILD_MAC_PLUGIN_FIXTURES=OFF \
    -DVOXGLEAM_ENABLE_DESKTOP_SMOKE=OFF -DVOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD=OFF \
    -DVOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE=OFF -DVOXGLEAM_BUILD_MAC_LIVE_LAB=OFF \
    -DVOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER=ON -DVOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT=ON \
    -DVOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW=ON \
    -DVOXGLEAM_MAC_BUNDLED_METER=ON "-DVOXGLEAM_JUCE_SOURCE_DIR=$juce" \
    "-DVOXGLEAM_MAC_METER_SOURCE=$meter" "-DVOXGLEAM_MAC_METER_DYLIB=$lib" \
    "-DVOXGLEAM_MAC_METER_COMMIT=$meter_pin" "-DVOXGLEAM_MAC_METER_SHA256=$meter_sha"
cmake --build "$work/desktop-build" --target VoxGleamDesktop --parallel 2
check_pin "$src" "$src_pin"
check_pin "$juce" "$juce_pin"
check_pin "$meter" "$meter_pin"
input="$work/input"
mkdir "$input"
built="$work/desktop-build/apps/desktop/VoxGleamDesktop_artefacts/Release/VoxGleam.app"
[[ -d "$built" && ! -L "$built" ]] || fail '没有找到刚编译的 .app。'
/usr/bin/ditto "$built" "$input/VoxGleam.app"
cp "$src/LICENSE" "$input/LICENSE.txt"
printf '0.1.0\n' > "$input/VERSION.txt"
printf 'VoxGleam local source build. No distribution. Source: %s\n' "$src_pin" > "$input/QUICKSTART.txt"
cat "$juce/LICENSE.md" "$meter/COPYING" > "$input/THIRD-PARTY-NOTICES.txt"
stage="$work/stage"
stage_args=(--meter-commit "$meter_pin" --meter-sha256 "$meter_sha" --source-commit "$src_pin")
python3 -B "$stage_script" stage --input "$input" --output "$stage" --meter "$lib" "${stage_args[@]}" > "$work/stage-receipt.json"
python3 -B "$stage_script" verify --stage "$stage" "${stage_args[@]}" > "$work/stage-recheck.json"
cmp "$work/stage-receipt.json" "$work/stage-recheck.json"
# 完整封印仅应用于这次在本机从源码构建的新产物。没有开发者证书，也不用于分发。
app="$stage/VoxGleam.app"
# 此构建只列出输入、只在应用内明确操作后试听输出，不能请求录音权限。
python3 -B - "$app/Contents/Info.plist" <<'PY_PLIST'
import plistlib
import sys
with open(sys.argv[1], "rb") as stream:
    plist = plistlib.load(stream)
if not isinstance(plist, dict) or any(key in plist for key in (
    "NSMicrophoneUsageDescription", "NSAudioCaptureUsageDescription",
)):
    sys.exit("VoxGleam：应用声明了音频输入权限，已拒绝完成构建。")
PY_PLIST
/usr/bin/codesign --force --sign - "$app/Contents/Frameworks/libebur128.1.dylib"
/usr/bin/codesign --force --sign - "$app"
/usr/bin/codesign --verify --deep --strict --verbose=2 "$app"
[[ -s "$app/Contents/_CodeSignature/CodeResources" ]] || fail '没有生成完整的本地应用封印。'
target="$work/VoxGleam.app"
[[ ! -e "$target" && ! -L "$target" ]] || fail '目标存在，未覆盖。'
/bin/mv -n "$app" "$target"
[[ ! -e "$app" && -d "$target" ]] || fail '未能把新应用移到自己的工作目录。'
/usr/bin/codesign --verify --deep --strict "$target"
printf '本地应用：%s\n' "$target"
if (( launch )); then
    /usr/bin/open "$target" || fail '系统没有打开本地应用；请保留原始提示，不要更改安全设置。'
fi
