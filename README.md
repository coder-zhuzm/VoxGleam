# VoxGleam

给 Studio One 用户做的人声处理原型：**先对同一条干声做等响试听，再决定要不要加 EQ、压缩或去齿**。主入口是原生桌面工作台；另保留命令行、静态试听页和可选 VST3 效果器。默认全本地，不需要账号、不上传录音。不是 RVC/SVC 换声、自动修音、音源分离或直播机架。

## 当前范围

| 项目 | 状态 |
|---|---|
| WAV 读取、原声/固定 EQ、报告 (VG‑00/01) | Linux 云端测试通过 |
| 干声诊断、共享 DSP、候选生成、等响渲染 (VG‑02/03/04) | Linux 两采样率自动验收通过；合成夹具，不代表真人音质 |
| 原生桌面工作台 (D1/D2) | Linux GUI 已测实际导入、匿名候选、揭晓、无偏好与选择导出；项目重开恢复和 Windows 仍未通过验收。详见 [桌面说明](docs/desktop.zh-CN.md) |
| 本地盲听页 | 已接 CLI 会话文件；清单、错误边界、揭晓映射已测 |
| 最小 VST3 与宿主验证 | Linux VST3 已链接；pluginval 10 级、54 组宿主矩阵、预设应用/撤回测试通过。见 [记录](docs/acceptance/VG-05a.md) |
| Windows / Studio One 6 / R2 | 尚未实机验证。详见 [真机清单](docs/windows-smoke.zh-CN.md) |

不在正式工程或直播时首次试用。先用测试工程及耳机安全音量。原始干声留作训练用，不用音色处理版覆盖。

## 原生桌面工作台（开发快照）

打开 WAV，在波形上选取最多 30 秒后生成比较。选择 A–D、记录无偏好或揭晓后导出；未知来源、错误格式或设备失败不擅自更换输出。项目未提供 Windows 成品包。与 Studio One 共存时，VoxGleam 只在你选择试听输出后请求播放，不打开录音输入。

Windows 使用 VS 2022 x64 原生工具链、Windows SDK、固定 JUCE 8.0.8 和同架构 libebur128：

```powershell
cmake -S . -B build-desktop -G "Visual Studio 17 2022" -A x64 -DVOXGLEAM_BUILD_DESKTOP=ON -DVOXGLEAM_BUILD_VST3=OFF -DBUILD_TESTING=OFF "-DVOXGLEAM_JUCE_SOURCE_DIR=$PWD/juce-dependency"
cmake --build build-desktop --config Release --target VoxGleamDesktop
```

这条路径不依赖 VST3 或 Studio One；将可信的 x64 计量 DLL 放在 GUI 可执行文件旁。若有 Windows 环境，可用 [清洁环境验证脚本](scripts/windows-desktop-cleanroom.ps1) 自动构建/测试。随仓提供的 [手动 Actions 示例](docs/verification/windows-cleanroom.yaml.example) 未启用或运行，不会自动消耗额度。Windows 样机不得用 Linux 验证声明代替。

## 1. 构建离线工具

依赖：C++20、CMake ≥3.20；开启测试时需要 Python 3。离线试听运行时需要 libebur128 1.2.6+（ABI 1）。FFmpeg 可选，用于独立检测响度/真峰值，非处理依赖。

- Debian/Ubuntu：安装对应发行版的 C++ 工具链、`cmake`、`python3`、`libebur128-1`（名称以发行版为准）。装 `ffmpeg` 可加交叉验收。
- Windows：使用 Visual Studio 2022 的 C++ 桌面工作负载。将可信的 64 位 `ebur128.dll`、`libebur128.dll` 或 `libebur128-1.dll` 放到生成的 `voxgleam.exe` 旁；Windows 离线链路还未实机验证。
- macOS：需要工具链可找到 ABI 1 的 `libebur128.1.dylib`；本版未实测 macOS。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 2
ctest --test-dir build -C Release --output-on-failure
node --test tests/viewer/manifest.test.cjs
```

Visual Studio 多配置生成器下，命令行程序通常在 `build/Release/voxgleam.exe`。只编译基础工具而不在当前机器跑响度测试，可用 `-DVOXGLEAM_TEST_OFFLINE=OFF`；这不等于响度测试通过。

## 2. 从一段干声开始

从 DAW 导出 15–30 秒单声道 WAV，保留自然换气。可另录一段同设备、同增益的环境声；未提供或环境样本明显不可靠时，不把低音量段猜成底噪。

```sh
./build/voxgleam audition --input take.wav --room room.wav --goal clarity --out run01 --seed 42
```

没有干声时，可先生成纯合成的输入跑一遍：`python3 examples/make_demo.py run-demo`，再用其中的 `take.wav` 和 `room.wav`。这不是人声听感验收。

不测底噪时省略 `--room room.wav`。目标可选 `natural`、`clarity`、`warmth`。亦可拆成两步：

```sh
./build/voxgleam analyze --input take.wav --out run02
./build/voxgleam render --input take.wav --report run02/analysis.json --goal natural --out run02 --seed 42
```

分析和试听入口要求单段最多 30 秒。输入为单声道 canonical RIFF/WAVE（PCM16/24 或 IEEE float32，44.1/48 kHz，单个输入上限 64 MiB）。不支持隐式双声道合并、RF64 或任意采样率转换；遇到不支持的封装请在 DAW 显式导出。离线响度比较建议同一份输入、同一构建/测量库版本；指定 seed 用于重现同一构建的映射，不能替代留出片段。

### 试听和参数选用

- 主要输出是 `analysis.json`、`presets.json`、`levels.json`、`reveal.json` 和 A–D WAV（数量可变）。原声为无效果参照，试听响度补偿另存；较少可用候选时不硬凑四份。单个预设格式见 [JSON Schema](contracts/preset.v1.schema.json)。
- 直接打开 `apps/audition/index.html`，同时选择同一目录的两个试听清单和全部 A–D WAV。先选偏好、再揭晓；可选「没有偏好」。详见 [本地盲听](docs/local-audition.md)。
- 两版最终响度差目标不超过 **0.5 LU**，真峰值不超过 **−1 dBTP**；这是对本轮 WAV 的测量，不是未来实时输入的限峰保证。没有可信输入或运行时测量库时不伪造结果。
- 处理保留项目原件；仍在使用原来的下游混响/伴奏时，决定前再合听。CLI 预设与插件接入范围以插件验收记录为准。

## 3. 构建 VST3 (Windows x64 目标)

需 Visual Studio 2022 C++ 桌面工作负载、Windows SDK、CMake。外部 JUCE 固定 8.0.8 / `d6181bde38d858c283c3b7bf699ce6340c050b5d`；不要把依赖源码或用户录音上传到这个项目仓库。

```powershell
git clone --branch 8.0.8 --depth 1 https://github.com/juce-framework/JUCE.git juce-dependency
git -C juce-dependency rev-parse HEAD
cmake -S . -B build-vst3 -G "Visual Studio 17 2022" -A x64 -DBUILD_TESTING=OFF -DVOXGLEAM_BUILD_VST3=ON "-DVOXGLEAM_JUCE_SOURCE_DIR=$PWD/juce-dependency"
cmake --build build-vst3 --config Release --target VoxGleamPlugin_VST3
```

也可运行 `./scripts/build-vst3.ps1 -Juce ./juce-dependency`，脚本会检查 JUCE 提交。构建不会替你安装插件、不修改驱动或 Studio One 设置。不要把 Linux VST3 放入 Windows 宿主。导入 `preset-*.json` 只暂存，仅在宿主明确停播未录音和用户确认隔离项目后应用或撤回。正式使用前执行 [Studio One 6/R2 真机检查](docs/windows-smoke.zh-CN.md)，尤其是绿 Z 开关前后的监听和原始干录。此仓库未承诺可直播或任意第三方插件联动。

## 4. 目录、测试和隐私

- `apps/cli`：离线入口；`apps/audition`：不联网的静态试听页。
- `core/analysis`、`core/recommend`、`core/dsp`：测量、候选和处理。
- `plugins/vst3`：JUCE 宿主适配；设备、混音和路由仍由宿主管理。
- `tests`：WAV 边界、DSP、等响、公平比较和多实例等回归；`examples` 仅合成信号。
- [架构和放行条件](docs/architecture.md) · [第三方依赖与许可证说明](docs/third-party.md) · [原方案（Notion）](https://app.notion.com/p/43827a782ef681e19597f26c03054b9e)

启动阶段保留 VG‑01 老用法：`voxgleam --input take.wav --out smoke01` 输出 `dry.wav`、`eq.wav`、`report.json`；它不是等响盲听。私有人声、第三方依赖、构建缓存、授权资料和密钥均不提交。

## 5. 常见问题

- **没有可用候选／返回 3？** 看 `analysis.json` 的状态与警告。过短、纯噪声、严重平顶或候选没有实质差异时，不应该生成一组看起来完整的盲听文件。
- **报告和音频不匹配？** `render` 用原巡检报告核对输入；修剪、重采样或重新导出之后，请重新 `analyze`。
- **试听增益能直接填进插件吗？** 不要。选中后使用对应 `preset-*.json`（插件支持范围见验收记录），其中的 `outputDb` 是处理自身的输出增益；不要再叠加只属于试听 WAV 的 `reveal.gainDb`。
- **运行时报缺测量库？** 基础 WAV 命令仍可使用；为 `render` / `audition` 安装匹配 ABI 的 libebur128，再用新目录重跑。
- **峰值合规，就能在直播里放心用？** 不等于。峰值只测本轮 WAV；实时直播还要过宿主路径、动态输入和持续稳定性验证。
