# VoxGleam

**本地人声工作台。等响盲听，选定再导出。**

从一段干声开始，在同一响度下比较原声与 EQ、压缩、去齿候选。先凭耳朵选，再看参数。喜欢就导出 WAV 和适用预设；没听到改善，点「无偏好」。原录音不覆盖、不上传。

[产品页源码](site/index.html) · [桌面使用指南](docs/desktop.zh-CN.md) · [构建与开发](docs/developer-guide.zh-CN.md) · [发布产品页](docs/publish-product-page.md)

> **开发预览** · Windows x64 已在 CI 完成原生构建、窗口开关与合成音频测试；macOS 27 / Apple Silicon 已过 arm64 构建和工程重开。尚未提供安装包，声卡、Studio One 6 和 Routist R2 未实机验收。

## 工作方式

1. **选一段**：打开或拖入本地 44.1/48 kHz WAV。立体声显式选左或右；从波形中拖选最多 30 秒。
2. **盲听**：选自然、清晰或温暖；生成与原声对齐的匿名版本。先选偏好（或无偏好），再揭晓处理。
3. **交回 DAW**：重新渲染所选 WAV，导出适用预设。也可保存本地工程，下次恢复原选区，不自动播放。

VoxGleam 做干声分析和效果对比。实时麦克风机架未交付；不做换声、修音或人声分离。

## 快速开始

有原生构建环境时可直接按[桌面指南](docs/desktop.zh-CN.md)编译 JUCE 工作台。只想验证处理流程，Linux 可先用下列命令生成一组**合成信号**的试听文件：

依赖：C++20、CMake ≥ 3.20、Python 3、libebur128（ABI 1）。Windows、macOS 和 VST3 构建细节见[开发手册](docs/developer-guide.zh-CN.md)。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
python3 examples/make_demo.py run-demo
./build/voxgleam audition --input run-demo/take.wav --out run-demo/session --goal natural --seed 42
```

结果在 `run-demo/session`。也可按[浏览器本地试听指南](docs/local-audition.md)打开会话；它和产品介绍页是两份独立的 HTML。

## 验证与协作

| 入口 | 已验证 | 尚未验证 |
| --- | --- | --- |
| 原生桌面 | Linux 实际窗口；Windows x64 原生构建、开关窗口和工程恢复；macOS 27 arm64 构建和工程恢复 | Windows/Mac 实际设备和原生文件选择器；Mac 机架界面 |
| 离线处理 | 合成 WAV、44.1/48 kHz、等响与真峰值 | 真人录音的听感与偏好 |
| 可选 VST3 | Linux 与 Windows x64：原生编译和隔离宿主 | Windows 插件原生窗口、Studio One 6、Routist R2 |

```bash
ctest --test-dir build --output-on-failure
node --test tests/viewer/manifest.test.cjs
```

[架构](docs/architecture.md) · [桌面验收](docs/acceptance/D2-project.md) · [macOS 验收](docs/acceptance/D3-macos27-arm64.md) · [Windows CI 验收](docs/acceptance/D3a-windows-cleanroom.md) · [VST3 验收](docs/acceptance/VG-05a.md) · [Windows 清单](docs/windows-smoke.zh-CN.md)

报告问题时，请带上提交号、系统、采样率和可复现步骤。优先附合成样本，不提交私人录音、日志凭据或供应商依赖源码。

## 许可

本项目尚未选定公开发布许可证。[第三方依赖与许可](docs/third-party.md)另列；请勿据此推定可以再分发本项目源码或预编译插件。
