# VG-05a 插件验证与 VG-06 有限应用流程

**Linux x86-64 和 Windows x64 已通过隔离宿主测试，不等于 Studio One 6 验收。** 同一份 DSP 用于离线渲染和插件。默认直通。插件不打开声卡、不分析麦克风、不播放候选文件，不把盲听素材送往宿主。

## 用户流程（限隔离工程）

1. 先在离线试听页选结果，揭晓后找到对应的 `preset-natural.json`、`preset-clear.json` 或 `preset-warm.json`。只导入自己生成的独立预设；`presets.json`、音频、试听电平和随机编号不导入。
2. 在**工程副本**插入插件，关掉 Test EQ。停止播放及录音，切断直播、静音监听并关闭自动化写入。用 **Import preset JSON** 载入，或 **Select dry** 选择直通。此时只显示待选 ID 和相对输出增益，声音不变。关编辑器即丢弃待选项。
3. 确认状态和余量无误，勾选隔离确认框，再按 **Apply**。**Undo** 可撤回上次应用，也需确认。控制器只接受最近 1 秒内宿主报告已停止且未录音的状态；宿主停播就暂停处理或未提供进度时会锁定，这是保守限制。没有可靠的全局直播或自动化写入检测，不得在直播中试用。这个门禁只管应用/撤回，不拦截宿主自身的工程状态恢复及 Test EQ 自动化。
4. 提交是一次插件内部状态变化并通知宿主，**不是**写入整套可自动化旋钮。重开工程可回读参数、稳定 ID 和一级撤回；不保存 WAV、文件路径或试听顺序。导入之后若宿主状态或测试参数改变，则旧选择失效，需重选。遇到未知状态请勿覆盖原工程；64 KiB 以内的未知状态原样保留并锁定，超限拒绝。Test EQ 是单独的 +3 dB / 2.8 kHz 测试开关，启用时替代整条处理链，不与之叠加。
5. 恢复监听前先降低音量并检查峰值，输入变响时要重查。导入增益来自离线校准，不包括全局试听衰减，不提供实时真峰限幅。插件尚未实现内置采样、分析、盲听与伴奏路由。

## 已测证据

JUCE 8.0.8，固定提交 `d6181bde38d858c283c3b7bf699ce6340c050b5d`；GCC 14，CMake 3.31.6 + Ninja，Linux Release。测试工件 `VoxGleam.vst3/Contents/x86_64-linux/VoxGleam.so` SHA-256：`880fa43d229c2703cfc5e401d0fa64d8d6f6e8d15f8cccdba2bf179e63aec0f8`。不保证不同构建机生成相同哈希。

- [pluginval 1.0.4 日志](pluginval-linux.txt)：strictness 10，seed 12345，跳过 GUI，扫描、加载、状态、总线、自动化和参数压力通过。不是 Steinberg 官方 validator、Windows、macOS 或 GUI 验收。
- [Pedalboard 0.9.19 + NumPy 2.3.5 日志](plugin-host-linux.txt)：装载真实 VST3。44.1 / 48 / 96 kHz × 32 / 64 / 128 / 256 / 512 / 1024 帧 × 单声道 / 只左 / 只右 = 54 组。默认直通逐样本一致，2.8 kHz 测试 EQ 稳态增益 +3.000 dB；另测两个实例状态互换与 100 次切换。插件报告 0 samples 不代表硬件往返延迟为 0。
- C++ `vg_plugin_controls`：用合成数据产生的真实 CLI 预设，模拟宿主停播、播放、录音和未知状态，验证不确认不提交、失效选择拒绝、DSP 实际改变信号、保存恢复、100 次应用/撤回及未知状态保护。没有自动点按原生文件选择器。

## Windows x64 证据

[Windows Server 2022 / MSVC 原生验证](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49754416127)：控制器 CTest 1/1；pluginval 1.0.4 严格度 5 从外层 VST3 包加载，通过无 GUI 检查；Pedalboard 0.9.19 从 `Contents/x86_64-win/VoxGleam.vst3` 加载真实二进制，54 组信号、两实例状态互换和 100 次切换均通过，默认逐样本直通，检测 EQ 为 +3.000 dB。首次向 Pedalboard 传外层目录时该宿主扫描失败；两种入口分开验证。没有测试插件原生窗口、Studio One、R2 或真实设备，也没有分发构建物。

## 复测

Linux 常见构建依赖：C++20、CMake、Ninja、Python 3、pkg-config、X11/Xext/Xrandr/Xinerama/Xcursor/Xcomposite/Xrender、FreeType、Fontconfig、ALSA 开发包。预先准备固定 JUCE 源及独立的 pluginval 和 Python 宿主环境。
```sh
cmake -S . -B build-vst3 -G Ninja -DCMAKE_BUILD_TYPE=Release -DVOXGLEAM_BUILD_VST3=ON -DVOXGLEAM_JUCE_SOURCE_DIR=/path/to/JUCE
cmake --build build-vst3 --target VoxGleamPlugin_VST3 vg_plugin_controls -j2
ctest --test-dir build-vst3 -R vg_plugin_controls --output-on-failure
v="$PWD/build-vst3/plugins/vst3/VoxGleamPlugin_artefacts/Release/VST3/VoxGleam.vst3"
python3 tests/plugin/host_smoke.py "$v"
pluginval --strictness-level 10 --skip-gui-tests --random-seed 12345 --sample-rates 44100,48000,96000 --block-sizes 32,64,128,256,512,1024 --validate "$v"
```

Windows 请使用 VS 2022 x64、Windows SDK、Python 3、Git 和 CMake；JUCE 8.0.8 明确不支持 MinGW，Windows 命令行工具的交叉编译结果不是 VST3。先按根 README 构建，再在隔离工程按 [真机清单](../windows-smoke.zh-CN.md) 检查窗口、预设应用/撤回、保存重开、绿 Z、干录及 R2。任何失败都不要在正式工程试。
