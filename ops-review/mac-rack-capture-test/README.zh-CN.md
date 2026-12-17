# 声择 Mac 合体测试版：本机构建

**仅适用于 macOS 27 / Apple Silicon。** 在同一个测试版里使用分析试听、经典机架和单轨干声录音。它不做机架耳返或直播。普通版和上一版独立录音测试应用都保留；如果你正在测上一版，不必重装。

## 在终端构建

需要原生 arm64 终端、当前 Xcode 的 macOS SDK ≥ 27、CMake ≥ 3.24、Ninja、Python ≥ 3.10。下面的命令下载两份固定脚本，先验证 SHA-256，只在全新目录构建；不会启动应用、开麦或修改 Gatekeeper。

```bash
(
  set -e
  d="$(mktemp -d -t voxgleam-rack-capture)"
  cd "$d"
  base='https://raw.githubusercontent.com/coder-zhuzm/VoxGleam/dad0e4b6c2b35d22e68dcc7f310f6978354e05b3/ops-review/mac-rack-capture-test'
  for f in build-voxgleam-rack-capture-test.sh prepare_local_bundle.py; do
    curl -fsSL --proto '=https' --proto-redir '=https' -o "$f" "$base/$f"
  done
  printf '%s  %s\n' \
    'a7a1b6a19718fea730a95bd4fbda3d882889e7a9ba41ded039e99cb893f37920' 'build-voxgleam-rack-capture-test.sh' \
    '061df35ece38ba418c66ddaca3485fedab2d15c85488fa6e96b5dafec4de6857' 'prepare_local_bundle.py' | shasum -a 256 -c -
  /bin/bash ./build-voxgleam-rack-capture-test.sh --build-only
)
```

## 打开与测试

打开终端末尾打印的 `VoxGleam Rack Capture Test.app`。

- **试听：**分析页打开干声、生成对比，刷新并选择扬声器或耳机，点播放。切到机架前先断开试听输出。
- **录干声：**机架页进入「录音」，选明确的输入及一个通道，再选本地保存目录。授权和「开始录音」是两个操作。停止后核对新建的 `raw.wav` 为 24-bit PCM 单声道。
- **回旧版：**退出测试版，打开原来的应用。不覆盖旧 app 或工程，不需要修改系统安全设置。

[Apple Silicon 空闲开窗和退出](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49978239715)及[这条构建命令的原生验收](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49979047200)已通过。真实内建麦、耳机麦和扬声器未在这两组 CI 中操作。
