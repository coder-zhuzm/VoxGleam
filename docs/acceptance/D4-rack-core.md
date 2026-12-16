# D4 · 机架混音核心

这是不绑定设备的 C++ 混音层，尚未接入桌面机架、WASAPI 或 ASIO。现有离线工作台和 VST3 不走这段代码。

## 已实现

- 显式 mono 输入等量送左右；伴奏必须是立体声一对，左右独立。话筒、伴奏分别有推子、静音、独奏；主输出有推子和立即静音。静音优先于同一通道的独奏，两个通道同为独奏时可以一起听。
- 推子变化用有界的逐采样斜坡。未显式授权输出、主静音时立刻清零并复位，重新开启从静音渐入。无效参数清零；输入 NaN/Inf 静音。缓冲区长度不匹配、输出与输入重叠时返回错误且不改动缓冲区；设备层必须丢弃坏块，不能重播旧内容。
- 峰值表：话筒与伴奏是各自推子后峰值，主输出是保护后峰值。两声道使用同一比率二次缩放，输出限制为 −1 dBFS 样本峰。该保护没有时间常数、过采样或前瞻，不是正式母线限幅器，也不保证真峰值。

## 复测

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target vg_rack_mixer
ctest --test-dir build -R '^vg_rack_mixer$' --output-on-failure
```

合成输入测试覆盖 44.1/48 kHz × 128/256 帧、左右路由、推子/静音/独奏、峰值、缓冲区检查和 4096 块回调内普通 C++ 分配计数。此计数不覆盖系统或宿主分配，也不代表实际设备的延迟。设备选择、掉线后重连须明确确认、输入输出实测、效果模块和真实母线限幅仍待后续开发。

## 设备会话策略（模拟端点）

`RouteGate` 要求设备适配层提供已核实的物理组和两个端点身份，不通过设备名称猜测。只有明确选择、确认监听路由，再收到与选择完全相同的设备启动回执，才允许混音核输出。占用或掉线撤销会话；旧回执不能启用新会话，重连要重新选并确认，不会回退至扬声器。回归使用合成端点和实际便携混音核心，未调用 Windows 系统音频 API；真正的回调线程桥接和设备停流仍未测试。

## 话筒噪声门

独立 mono 噪声门，含阈值、固定 3 dB 开闭滞回、Hold/Range、平滑 Attack/Release。默认直通；Range=0 平滑回到透明。合成测试覆盖 44.1/48 kHz、持续小信号抑制、精确保持、切换和按不同块长处理一致；定向 ASan/UBSan 通过（未跑 LeakSanitizer）。尚未接到实际设备、混音画面或插件链。

## Windows 只读端点探针

构建时启用 `-DVOXGLEAM_BUILD_RACK_PROBE=ON`，运行 `voxgleam-rack-probe`。它用 Windows Core Audio 分开列举活动录音与播放端点，读取 [PnP Container ID](https://learn.microsoft.com/en-us/windows/win32/coreaudio/device-properties) 匹配可能来自同一设备的端点。没有分配容器 ID 或为系统/空值时不配对。不按名称配对，不请求默认设备，不启动麦克风或输出；日志只打印计数。

[原生 Windows CI](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49755142500)：MSVC 编译通过，混音与路由 CTest 2/2；系统枚举调用成功，runner 返回 0 个录音端点、0 个播放端点，因此尚未验证真实声卡上的容器配对和采集/播放。首次 CI 的 Windows SDK 外部 CLSID/IID 链接错误已改为使用 SDK 类型自带 UUID。

## 便携机架音频图

话筒噪声门 → 复用的高通/两段 EQ/压缩/去齿与输出增益 → 居中混音；伴奏保持立体声、绕过话筒效果。会话验证不通过、关输出或失联时不得输出；旧回调不能改变当前会话的斜坡和状态。原始输入只读、FX 用固定工作缓冲区；错误或重叠缓冲区需要宿主接收失败并丢块。Linux CTest 11/11，合成图专项 ASan/UBSan 通过（未测 LeakSanitizer）。这不包含真实设备回调线程桥接、四段 EQ、发送、母线真峰限幅或完整客户端界面。

## macOS 27 arm64 只读端点探针

[标准 xcode-27 runner](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49756344515)确认 macOS 27 / arm64 后构建原生探针，机架混音、会话路由、噪声门和话筒图 CTest 4/4。Core Audio 列出 2 个录音端点、2 个播放端点，没有符合规则的同一设备双向候选、未启动任何音频流。程序只读 [流配置](https://developer.apple.com/documentation/coreaudio/kaudiodevicepropertystreamconfiguration) 和 [设备 UID](https://developer.apple.com/documentation/coreaudio/kaudiodevicepropertydeviceuid)，排除聚合/虚拟设备，不猜默认输出，不记录设备 UID。此验证不能代替 Mac 客户端 GUI、CoreAudio 播放、R2、VST3/AU 或签名分发。

## 机架四段 EQ（DSP 层）

在机架话筒链独立加两段可调峰值 EQ，不改变旧试听预设或 VST3 JSON 格式。合成验证以 125/500/2200/8500 Hz 单独启用四个槽，44.1/48 kHz 每槽 +3 dB 响应在 ±0.06 dB 内；伴奏绕过话筒均衡，非法参数整组拒绝。机架界面的四段拖动控件和实际声卡回调未接。

## 伴奏准备与运输（独立模块）

接受解码后 44.1 / 48 kHz 单声道或平面双声道采样。在音频回调之外做 32 抽头 Blackman 窗 sinc 重采样，合成测试确认时长与左右声道、1 kHz 通带及 48→44.1 kHz 时接近源奈奎斯特的衰减。准备支持取消，单文件当前限制五分钟。声道不匹配和不支持的设备采样率拒绝；不改原采样。单声道由准备层明确复制到两边。

运输支持显式播放、暂停、定位、循环与尾部填零；挂载不自动播放。源缓冲须在卸载前保持有效且不可变。运输访问固定缓冲，不开文件或设备。任意切点尚无防爆音交叉淡化；这里没有桌面文件导入、格式解码、实际声卡播放或闪避联动。合成用例和定向 ASan/UBSan 通过。
