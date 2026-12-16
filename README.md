# VoxGleam

**本地人声工作台。等响盲听，选定再导出。**

从一段干声开始，在同一响度下比较原声与 EQ、压缩、去齿候选。先凭耳朵选，再看参数。喜欢就导出 WAV 和适用预设；没听到改善，点「无偏好」。原录音不覆盖、不上传。

[产品官网](https://coder-zhuzm.github.io/VoxGleam/) · [官网源码](site/index.html) · [桌面使用指南](docs/desktop.zh-CN.md) · [构建与开发](docs/developer-guide.zh-CN.md) · [发布产品页](docs/publish-product-page.md)

> **开发预览** · Windows x64 与 macOS 27 Apple Silicon 原生工作台已在 CI 验证。尚无安装包，真实声卡、Studio One 6 和 Routist R2 未验收。Intel Mac 和更早的 macOS 不是当前验证目标。

## 工作方式

1. **选一段**：打开或拖入本地 44.1/48 kHz WAV。立体声显式选左或右；从波形中拖选最多 30 秒。
2. **盲听**：选自然、清晰或温暖；生成与原声对齐的匿名版本。先选偏好（或无偏好），再揭晓处理。
3. **交回 DAW**：重新渲染所选 WAV，导出适用预设。也可保存本地工程，下次恢复原选区，不自动播放。

「机架」已可导入最长 5 分钟的单声道或立体声 WAV、AIFF 并预览波形（FLAC 为可选构建；Mac 可选 AAC-LC 的 M4A/ADTS 波形预览，不是播放）。无效替换或取消不会清掉已有伴奏。场景配置与录音输出页已接入；录音、推流在路由未准备时锁定。**机架还不能用麦克风或播放伴奏**。分析页可审阅本地建议、手动生成同选区的等响 A/B 文件，不改变已有盲听或导出，也不自动播放。确认建议后可将参数[另存成独立 JSON](docs/verification/D7-save-accepted-offline-draft.md)，不会自动应用。VoxGleam 不做换声、修音或人声分离。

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
| 原生桌面 | [Windows x64 合批](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49826799031)及[恢复定向复测](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49831954121)、[macOS 27 arm64 51/51](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49823457276)、Linux 51/51；原生构建与本地项目回归 | 真实声卡、系统文件选择器 |
| 实验设备页 | Mac 与 Windows 可选只读页已通过原生构建，默认关闭；Windows 耳返实验目标只编译、未启动 | 实际耳返、断线静音与释放重开，见[声卡验收清单](docs/acceptance/audio-lab-handoff.md) |
| 机架伴奏 | Linux 实际选择器验过 WAV；AIFF 读取通过 Windows、Mac 和 Linux 回归，可选 FLAC 通过 Linux 回归，Mac 可选 M4A/ADTS 通过原生合成样本；[验收记录](docs/acceptance/D4-backing-intake.md) | 机架实际播放、话筒输入、录音和推流 |
| 机架内核 | 设备安全检查、场景状态、24-bit 分轨、双母线及本地参数审阅完成合成回归；Linux、Mac 与 Windows 验过自家 VST3 的离线对齐；Mac AUv2 仍只验构建和元数据；[运行范围](docs/acceptance/rack-foundations.md) | 连接声卡、托管第三方插件或在工作台用这些功能 |
| 四段 EQ | [机架草稿](docs/acceptance/D4-four-band-eq.md)：拖节点或输入 Hz/dB/Q，停止态显式保存场景草稿；Linux 组件离屏实测 | 实时设备听感与热切换 |
| 录音恢复 | [维护者工具](docs/acceptance/D6-interrupted-recording-recovery.md)：仅已停止且有检查点的录音，新建部分恢复副本；默认不开，不是桌面功能 | 真断电、正在录制或无检查点的旧 WAV |
| 录音与外部输出 | 合成长录、断开静音、重审重开、原始 PCM24 逐字节一致；44.1↔48 kHz 转换仅软件台架验证，真实设备路径仍拒绝异率 | 真机长录、OBS、真实输出设备 |
| 发布预检 | [本地兼容性清单](docs/acceptance/D8-release-compatibility-manifest.md)，校验候选 ZIP 字节和 DMG 布局 | 安装包、签名、公证、发布 |
| 离线处理 | 合成 WAV、44.1/48 kHz、等响与真峰值 | 真人录音的听感与偏好 |
| 可选插件 | 本家 VST3 已验 Windows、Mac 与 Linux 的离线处理；Mac AUv2 仅验构建和元数据 | 插件原生窗口、DAW 托管、AUv2 实际加载 |

```bash
ctest --test-dir build --output-on-failure
node --test tests/viewer/manifest.test.cjs
```

[架构](docs/architecture.md) · [桌面验收](docs/acceptance/D2-project.md) · [macOS 验收](docs/acceptance/D3-macos27-arm64.md) · [Windows CI 验收](docs/acceptance/D3a-windows-cleanroom.md) · [VST3 验收](docs/acceptance/VG-05a.md) · [Windows 清单](docs/windows-smoke.zh-CN.md)

报告问题时，请带上提交号、系统、采样率和可复现步骤。优先附合成样本，不提交私人录音、日志凭据或供应商依赖源码。

## 许可

本项目尚未选定公开发布许可证。[第三方依赖与许可](docs/third-party.md)另列；请勿据此推定可以再分发本项目源码或预编译插件。
