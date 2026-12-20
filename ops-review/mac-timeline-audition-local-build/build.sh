#!/bin/bash
# Private build from immutable public sources, not the capture/desktop app.
set -euo pipefail
umask 077
export LC_ALL=C
source_sha=f159867eaef3742a1a3eba7ae2a22fcfed57898a
juce_sha=d6181bde38d858c283c3b7bf699ce6340c050b5d
name='VoxGleam Timeline Audition Preview'
target=VoxGleamTimelineAuditionPreview
usage() { printf '%s\n' '用法：bash build.sh --check | --build-only <已有输出父目录>'; }
fail() { printf '时间线试听：%s\n' "$*" >&2; exit 1; }
case "${1:-}" in
  --help) [[ $# == 1 ]] || { usage >&2; exit 2; }; usage; exit 0 ;;
  --check) [[ $# == 1 ]] || { usage >&2; exit 2; } ;;
  --build-only) [[ $# == 2 && -n "$2" ]] || { usage >&2; exit 2; } ;;
  *) usage >&2; exit 2 ;;
esac
[[ "$(/usr/bin/uname -s)" == Darwin && "$(/usr/bin/uname -m)" == arm64 ]] ||
  fail '需要 Apple Silicon Mac 原生终端（非 Rosetta）。'
os=$(/usr/bin/sw_vers -productVersion)
[[ "${os%%.*}" == 27 ]] || fail "需要 macOS 27.x，当前为 $os。"
xc=$(/usr/bin/xcodebuild -version) || fail '请先选择完整的 Xcode 27，不能只用 Command Line Tools。'
[[ "$xc" =~ ^Xcode[[:space:]]27([.[:space:]]|$) ]] || fail "需要 Xcode 27.x，当前为 ${xc%%$'\n'*}。"
sdk=$(/usr/bin/xcrun --sdk macosx --show-sdk-version)
[[ "${sdk%%.*}" == 27 ]] || fail "需要 macOS 27.x SDK，当前为 $sdk。"
sdk_path=$(/usr/bin/xcrun --sdk macosx --show-sdk-path)
[[ -d "$sdk_path" ]] || fail 'SDK 路径不可用。'
clang=$(/usr/bin/xcrun --sdk macosx --find clang)
clangxx=$(/usr/bin/xcrun --sdk macosx --find clang++)
export PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
command -v cmake >/dev/null || fail '缺少 cmake。'
command -v ninja >/dev/null || fail '缺少 ninja。'
cv=$(cmake --version); cv=${cv%%$'\n'*}
[[ "$cv" =~ ^cmake[[:space:]]version[[:space:]]([0-9]+)\.([0-9]+) ]] || fail '无法识别 CMake 版本。'
(( BASH_REMATCH[1] > 3 || (BASH_REMATCH[1] == 3 && BASH_REMATCH[2] >= 24) )) ||
  fail '需要 CMake 3.24 或以上。'
nv=$(ninja --version); /usr/bin/git --version >/dev/null
printf '%s\n' "工具链：macOS $os，${xc%%$'\n'*}，SDK $sdk，$cv，Ninja $nv"
printf '目标：%s（含剪辑湿声另存）\n源码锁定：VoxGleam %s · JUCE %s\n' "$name" "$source_sha" "$juce_sha"
[[ "$1" != --check ]] || exit 0
parent=$(cd -- "$2" && pwd -P) || fail '输出父目录不存在。'
work=$(/usr/bin/mktemp -d "$parent/VoxGleam-timeline.XXXXXXXX") || fail '新建独立构建目录失败。'
printf '本次构建目录：%s\n' "$work"
# Keep selected tools; do not inherit arbitrary compiler, preset or Git overrides.
clean=(/usr/bin/env -i "PATH=$PATH" "HOME=$HOME" "TMPDIR=${TMPDIR:-/tmp}" LC_ALL=C)
if [[ -n "${DEVELOPER_DIR:-}" ]]; then clean+=("DEVELOPER_DIR=$DEVELOPER_DIR"); fi
git_local() {
  "${clean[@]}" GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null GIT_TERMINAL_PROMPT=0 GIT_ALLOW_PROTOCOL=https \
    /usr/bin/git -c credential.helper= -c core.hooksPath=/dev/null -c http.followRedirects=false "$@"
}
fetch_pin() {
  local dest=$1 url=$2 pin=$3
  git_local init --quiet --template= "$dest"
  git_local -C "$dest" fetch --quiet --depth=1 --no-tags "$url" "$pin"
  git_local -C "$dest" checkout --quiet --detach FETCH_HEAD
  [[ "$(git_local -C "$dest" rev-parse HEAD)" == "$pin" ]] || fail '源码版本与固定提交不符。'
}
fetch_pin "$work/source" https://github.com/coder-zhuzm/VoxGleam.git "$source_sha"
fetch_pin "$work/JUCE" https://github.com/juce-framework/JUCE.git "$juce_sha"
build="$work/build"
"${clean[@]}" cmake -S "$work/source" -B "$build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0 \
  "-DCMAKE_OSX_SYSROOT=$sdk_path" "-DCMAKE_C_COMPILER=$clang" "-DCMAKE_CXX_COMPILER=$clangxx" \
  -DBUILD_TESTING=OFF -DVOXGLEAM_BUILD_DESKTOP=OFF -DVOXGLEAM_BUILD_VST3=OFF \
  -DVOXGLEAM_BUILD_MAC_TIMELINE_AUDITION_PREVIEW=ON "-DVOXGLEAM_JUCE_SOURCE_DIR=$work/JUCE"
"${clean[@]}" cmake --build "$build" --target "$target" --parallel 2
app="$build/apps/timeline-audition-preview/${target}_artefacts/Release/$name.app"
plist="$app/Contents/Info.plist"
bin="$app/Contents/MacOS/$name"
[[ -f "$plist" && -x "$bin" && -f "$bin" ]] || fail '没有生成预期的 .app 或可执行文件。'
/usr/bin/plutil -lint "$plist" >/dev/null || fail 'Info.plist 无效。'
[[ "$(/usr/libexec/PlistBuddy -c 'Print CFBundleIdentifier' "$plist")" == app.voxgleam.timeline-audition-preview &&
   "$(/usr/libexec/PlistBuddy -c 'Print CFBundleExecutable' "$plist")" == "$name" &&
   "$(/usr/bin/lipo -archs "$bin")" == arm64 ]] || fail '应用标识、可执行文件名或架构不符。'
if /usr/libexec/PlistBuddy -c 'Print NSMicrophoneUsageDescription' "$plist" >/dev/null 2>&1; then
  fail '预期仅播放的包却声明了麦克风权限。'
fi
printf '构建并核对成功（未启动）：%s\nVoxGleam %s · JUCE %s\n' "$app" "$source_sha" "$juce_sha"
