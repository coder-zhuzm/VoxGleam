# 声择 Mac 合体试装：本机构建与验收

适用 **macOS 27 / Apple Silicon**。在同一个本地测试应用里检查匿名 A–D 试听、单轨干声录制和保存后的选段诊断。不是实时耳返、直播或公开安装包。之前的 ZIP 不会更新；如果手上正开着旧测试版，先退出它，再手动打开这次构建目录里的应用。

本版包含设备选择修复：选定输出后立即点「播放」，迟到的选择通知不会再关掉刚选的输出。仍不会代选设备，也不会自动回退到默认扬声器。

[旧版试装说明](https://github.com/coder-zhuzm/VoxGleam/blob/de890b6d3566260011a36d552f66a770d5257faa/ops-review/mac-snapshot-local-build/README.zh-CN.md)仍保持原脚本和源码校验。

## 构建

需要原生 arm64 终端、已选择的 Xcode 或 Apple 命令行工具及 macOS SDK 27 或以上、CMake 3.24+、Ninja 和 Python 3.10+。已安装的不需要重装。脚本只取得 [声择固定源码](https://github.com/coder-zhuzm/VoxGleam/commit/bf740c7ea6835019966c77639347c06a87bf9c74)、固定 JUCE 8.0.8 和 libebur128 1.2.6 源码，在用户目录新建独立构建目录。不会下载预编译应用、安装依赖、覆盖既有应用或启动麦克风。

```bash
(
  set -e
  d="$(mktemp -d -t voxgleam-mac-trial)"
  cd "$d"
  base='https://raw.githubusercontent.com/coder-zhuzm/VoxGleam/bade6ebd33d08c900aea10b662af9fbb2cc70103/ops-review/mac-snapshot-local-build'
  for f in build-voxgleam-mac-trial.sh prepare_local_bundle.py; do
    curl -fsSL --proto '=https' --proto-redir '=https' -o "$f" "$base/$f"
  done
  printf '%s  %s\n' \
    '8137cccdf377756fd4f91ad9d850fe41971eac7a48f71f97ff93090585f0ff3a' 'build-voxgleam-mac-trial.sh' \
    '061df35ece38ba418c66ddaca3485fedab2d15c85488fa6e96b5dafec4de6857' 'prepare_local_bundle.py' | shasum -a 256 -c -
  /bin/bash ./build-voxgleam-mac-trial.sh --build-only
)
```

终端最后会打印 `VoxGleam Rack Capture Test.app` 的完整路径。构建阶段只对新产物做本机完整性封印（ad-hoc 签名），没有 Developer ID 签名或 Apple 公证，不应转发给他人。若系统仍拦截，保留提示原文，不更改安全设置。

## 四步真机验收

1. **打开和播放。** 在 Finder 打开刚构建的应用。空白「分析」页可点「试用合成示例」，生成并打开约 12 秒本地 WAV；也可用非私密的 WAV。生成盲听后点「刷新输出设备」，明确选内建扬声器或耳机再点播放；选设备不应自动播放。没有打开其他试听输出时，选定后立刻点播放，确认声音不会刚开始就停。切换设备时，旧输出应先关闭，再由你点播放启用新设备。把音量调低起听。
2. **切 A–D。** 在同一段点至少两个可用字母，再聚焦一个匿名按钮用左右方向键切换。播放位置不应跳回；暂停后切换应无声、不自动继续。候选不足四条时不补轨。若听不出差异或没声音，记录实际可选字母、输出设备类型、播放头是否在走。进录音前先断开试听输出。
3. **录一轮。** 进「机架与录音」选择实际内建麦克风和通道，指定全新的私有本机 APFS 目录（例如 `mktemp -d "$HOME/VoxGleam-Takes.XXXXXXXX"`，目录模式应为 0700）。授权不等于开始录音。主动录 8–12 秒、停止，确认保存为新的单轨 `raw.wav`。有耳机麦就单独验，不自动回退到别的设备。
4. **诊断和返回。** 点「录音诊断 → 使用本次录音」，手选约 5 秒，再点「诊断选段」。只有侧栏读数，不应替换工程、写回或自动播放干声。可在前后各做一次 `shasum -a 256 "/实际路径/raw.wav"`；结果应一致。返回分析页核对原来的选区。

**单独复测选区回弹：**12 秒示例只测播放。打开至少 48 秒的非私密 WAV，在普通「分析」页拖选 5–45 秒，松手后确认起止位置仍保留。普通干声分析上限 180 秒；「录音诊断」侧栏的 30 秒是设计限制。

[构建脚本原样复验](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50227749389/job/154910223742)仅覆盖 Apple Silicon、应用身份、内置响度库、缓存开关和本机封印，没有开窗、调用设备或记录音频。上面是待真机验收，不是通过记录。不需要上传录音，失败只回报步骤和错误提示。
