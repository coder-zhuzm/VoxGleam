# VoxGleam · 声熠：独立桌面工作台 · D2

这是双击运行的原生 JUCE 桌面应用，不是 WebView、CLI 包装器或 Studio One 插件。Studio One VST3 仍单独构建和使用。

1. 打开或拖入本地单声道/立体声 WAV。立体声必须点选左或右；不自动平均或猜测声道。
2. 一次最多选 **180 秒**。打开时先选中前 180 秒，不足则选整段。拖动两端调整边界，拖动框内平移；在框外、全选状态的波形内部或按住 Shift 拖动可重新选段。按 Esc 放弃本次拖动。生成试听后，单击选区内可定位。另选的环境声需为同采样率的单声道 WAV，最多 30 秒。
3. 选「自然 / 清晰 / 温暖」作为候选优先方向，不调节处理力度；实际候选由分析和去重决定。选择输出位置后，点「分析与盲听」。程序在所选目录下创建新的会话，不覆盖已有项目或原始 WAV，也不上传音频。长文件只抽样绘图，分析与试听渲染只解码选区。
4. Windows 版刷新并确定听音设备，再点「播放」。仅使用共享 WASAPI 输出；不打开麦克风、不更改系统默认设备，掉线后不自动改用其他设备。设备不支持本次 WAV 的采样率会报错。Mac 没有应用内播放。分析后可点「定位试听目录」打开仅含匿名 WAV 副本的子目录，再用系统播放器试听；Linux 可复制该子目录路径。副本留在所选输出位置，原会话文件不变。Linux 构建未启用本机音频设备访问。
5. A–D 是经过等响校验的对齐版本，切换共用时间位置。先点「选择并揭晓」或「无偏好」，再看处理身份。只有选出偏好时可「导出所选」：从原始选区重新渲染，生成 selected.wav、适用的预设和导出记录；不把试听响度补偿写入复用预设。无偏好不导出。本地开发可直接读磁盘文件，因此这是界面盲听，不是加密封存。没有合格版本时仅显示诊断。

**目前不做：** 实时麦克风、R2 录音、虚拟音频线、ASIO 独占、自动调整 Studio One 参数、原版长音频不裁切播放。预览 WAV 含试听响度补偿，不作训练原轨。

## 构建

使用项目已固定的 JUCE 8.0.8 checkout。正式 Windows 用 VS 2022 x64 / MSVC；该版本原生头文件明确拒绝 MinGW。不需要 WebView SDK、Node 或浏览器运行。请用受信任的 x64 libebur128（≥1.2.6、ABI 1）作同目录 DLL；缺失时无法生成等响盲听。

~~~powershell
cmake -S . -B build-desktop -G "Visual Studio 17 2022" -A x64 -DVOXGLEAM_BUILD_DESKTOP=ON -DVOXGLEAM_JUCE_SOURCE_DIR=C:/src/JUCE -DVOXGLEAM_DESKTOP_EBUR128_DLL=C:/src/libebur128/ebur128.dll
cmake --build build-desktop --config Release --target VoxGleamDesktop
~~~

产物：build-desktop/apps/desktop/VoxGleamDesktop_artefacts/Release/VoxGleam.exe，与 ebur128.dll 一起放在用户目录。正式安装、签名分发不在这轮验证范围。

Linux 原生界面构建使用 -DVOXGLEAM_BUILD_DESKTOP=ON。选配 -DVOXGLEAM_ENABLE_DESKTOP_SMOKE=ON 仅用于 Xvfb 运行 tests/desktop/xvfb_smoke.py；正式包不启用。运行脚本用合成 WAV，不代表人声听感测试。设备掉线、独占/共享冲突和 Studio One / R2 并行仍需要 Windows 真机验证。

## 工程保存与重开

工作台左侧「保存工程」显式写入一个新的 .vgproject 文件。建议用默认的干声同目录；也可选干声和环境声共有的上级目录。工程只记录目录内的相对 WAV 路径、源版本、选区、声道、目标和上次偏好，不复制音频。新工程不覆盖旧文件，没有自动保存。重开校验完成后才更换工作台的文件与选区。旧偏好只作说明，须重新生成和投票方可导出；不会重开旧试听、恢复声卡或自动播放。移动工程时，把引用的音频按原目录结构一起移动并保留修改时间；音频找不到、已改动或文件格式不受支持时安全拒绝。不要手工编辑工程文件。
