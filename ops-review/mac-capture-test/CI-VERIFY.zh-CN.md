# 仅在负责人放行后验证冻结脚本

候选源码：aab3285a9bb67f2aa310a3af2cb780965ac77968。原生 job 未通过前，保留 AWAITING_VERIFIED_CAPTURE_SOURCE，以下命令不执行。产品的隔离原生 CI 先证明确切源码能编译；此处最后再单独验证同一版将要交付的构建脚本，不用录音、mic 权限、真实设备或普通版重构建。

- **本地只读预检**：需要原生 arm64 shell、macOS 27（27.2.1 符合系统版本门槛）、当前选中的 Xcode 能提供 macOS SDK 27 或以上，以及现有 CMake ≥ 3.24、Ninja、Python ≥ 3.10。Xcode 路径存在不代表 SDK 可用。以下只检查，不下载、不改默认 Xcode、不装工具：

      uname -m; /usr/bin/sw_vers -productVersion
      /usr/bin/xcode-select -p; /usr/bin/xcrun --sdk macosx --show-sdk-version
      command -v cmake ninja python3
      cmake --version; ninja --version; python3 --version

- **编译依赖**：只用现有 Xcode 的系统 AudioUnit、AudioToolbox、Foundation、AVFoundation 与 CoreAudio 等框架，CMake 选 macosx SDK，deployment target 固定 27.0。只构建新 Capture Test 目标和同一份固定源码的 libebur128；JUCE、响度库来自既定官方 SHA，直接 fetch 失败即停。普通工作台旧 app、其他工作区编译缓存、Homebrew 临时库、用户已装插件、InstaBox 都不是依赖；不要另构建默认 app 或重复跑 CMake 的 all 目标。不要为了“跳过一轮”复制旧 app 或旧动态库来冒充这个新变体。
- **冻结与跑一次**：在独立验证分支/checkout 中，仅当精确源码原生 PASS 后由负责人将 src_pin 解锁为同一 SHA；记录两个同版脚本的独立 SHA-256、不可变提交与源码树。真正的验证用已经冻结的脚本，不能在 job 临时 sed 换 pin，也不改入口参数或给用户安装。用 xcode-27 的独立工作机，checkout 不持久化凭据、contents:read、不上传包。运行以下步骤前，先对照负责人已核的两个脚本 SHA；变量 handoff 指向该冻结 checkout 的 ops-review/mac-capture-test。

      set -euo pipefail
      : "$handoff" "$RUNNER_TEMP"
      /usr/sbin/spctl --status | grep -Fx 'assessments enabled'
      home="$(mktemp -d "$RUNNER_TEMP/Vox Capture home.XXXXXXXX")"
      old="$home/Applications/VoxGleam.app/Contents/MacOS/VoxGleam"
      prior="$home/VoxGleam-local.prior/VoxGleam.app/Contents/MacOS/VoxGleam"
      project="$home/Documents/Existing draft.vgproject"
      mkdir -p "$(dirname "$old")" "$(dirname "$prior")" "$(dirname "$project")"
      printf '%s\n' "prior main app" > "$old"
      printf '%s\n' "prior local build" > "$prior"
      printf '%s\n' "synthetic untouched project" > "$project"
      /usr/bin/shasum -a 256 "$old" "$prior" "$project" > "$home/before.sha256"
      HOME="$home" /bin/bash "$handoff/build-voxgleam-capture-test.sh" --build-only
      work="$(find "$home" -maxdepth 1 -mindepth 1 -type d -name 'VoxGleam-capture-local.*' -print)"
      [[ -d "$work" ]]
      [[ "$(/usr/bin/git -C "$work/source" rev-parse HEAD)" == aab3285a9bb67f2aa310a3af2cb780965ac77968 ]]
      app="$work/VoxGleam Capture Test.app"
      /usr/bin/codesign --verify --deep --strict "$app"
      [[ "$(/usr/bin/xcrun lipo -archs "$app/Contents/MacOS/VoxGleam Capture Test")" == arm64 ]]
      /usr/bin/xcrun otool -L "$app/Contents/MacOS/VoxGleam Capture Test" |
          grep -F '@loader_path/../Frameworks/libebur128.1.dylib'
      /usr/bin/shasum -a 256 -c "$home/before.sha256"
      /usr/sbin/spctl --status | grep -Fx 'assessments enabled'

- **本轮修复的证据**：读取上述同一个工作目录的 CMakeCache 检查 Capture Test ON、所有冲突 profile 和分析播放 OFF；用 ninja -C "$work/desktop-build" -t commands VoxGleamDesktop 读真实命令而不再编译。产品 main.cpp 要含 VOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP=1 与 VOXGLEAM_BUILD_MAC_RAW_INPUT=1。只有 core/recording/mac_raw_input.mm 和 core/recording/mac_capture_bridge.mm 的编译命令同时带 -fobjc-arc、-fblocks；JUCE ObjC++ 源不带此两源的专用 ARC 标记。核对 sealed-audit.json 为 capture-test bundleId、mic 用途声明且 runtime=not_started，最终 plist 无其他 capture/camera 等权限用途声明。旧应用与旧工程只用哨兵，不触及用户机器。
- **停在这里**：不在脚本 job 调用 open、可执行文件、麦克风权限接口或音频设备。若前置原生 job 已独立观察过空闲窗口，无需再次做 GUI；如果负责人要求额外证据，单独使用不碰按钮的观察器或注入假输入的夹具，不在编译脚本加自动开窗。任何检查失败只保留日志和旧版。
