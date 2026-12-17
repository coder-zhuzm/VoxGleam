# D6 · macOS 输入专用录音适配器

此候选不接入工作台，不参与产品构建，默认关闭。不用于分析页试听、回放、耳返或现有设备实验。离线合成验证可写 RAW 文件不代表真机可录。

## 平台边界

| 环节 | 行为 |
|---|---|
| 启动 | 由明确的录音动作、已选 UID/设备对象/单通道、独占录音许可和本地新目录共同授权。只读现有 AVFoundation 麦克风授权和非空用途声明；不请求权限、不使用默认设备、不要求扬声器。权限未知、未授予或无用途声明时拒绝。 |
| 只输入 | 明确禁用 AUHAL 输出 bus 0，再启用输入 bus 1，绑定所选设备。启动前复读输出禁用、输入启用、同一 UID/对象/输入流，以及硬件与客户端格式。设备系统配置不变；本地 AUHAL 向写入器交付已分通道的 Float32，写入选定通道的 PCM24。 |
| 当前覆盖范围 | 已知物理内建、USB、Bluetooth/Bluetooth LE 单输入流，44.1/48 kHz；不接受聚合或虚拟设备、未确认频道或其他采样率。低采样率蓝牙通话麦可能不支持，不能宣称蓝牙全覆盖。尚未在对应设备实测。 |
| 中断和停止 | 读取真实 Core Audio 样本时标，丢帧、坏缓冲区、设备/格式变化、权限撤销会废弃本次录音。Stop 等待采集回调确认停止边界，再停实例、排空回调/事件并复读权限和设备状态；未能正面证明关净时保持隔离并取消发布，不重试另一麦克风。 |

设计参考：[Apple TN2091 · AUHAL 输入](https://developer.apple.com/library/archive/technotes/tn2091/)、[Apple · macOS 媒体权限](https://developer.apple.com/documentation/bundleresources/requesting-authorization-for-media-capture-on-macos)。

## 编译与无设备验证

```sh
cmake -S tests/mac_raw_input -B build/mac-raw-shape
cmake --build build/mac-raw-shape
ctest --test-dir build/mac-raw-shape --output-on-failure

# Apple SDK 专用目标：只编译、链接，不运行、不构造 Recorder
cmake -S tests/mac_raw_input -B build/mac-raw-sdk -DVOXGLEAM_CHECK_MAC_RAW_INPUT_SDK=ON
cmake --build build/mac-raw-sdk --target vg_mac_raw_input_sdk_check
```

独立合成测试覆盖稀疏/坏/未对齐缓冲区、无效浮点样本时标、过期 epoch、停止后撤权、真实 PCM24 文件与帧数，完全不链接或启动原生设备。原生 SDK 目标不是录音真机测试。还需单独完成：签名应用的用途声明/麦克风授权，工作台全局传输互斥和用户可见录音入口，Apple Silicon 上内建、耳机/USB 麦的授权、拔线、并发、停止行为和完整安装验收。Win 本候选不改。
