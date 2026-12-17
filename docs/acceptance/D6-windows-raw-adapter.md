# D6 · Windows 单输入原始录音接缝

本轮仅新增可插入接缝，**当前普通 ZIP 不可用此功能录制真实麦克风**。不增加或开启设备工作区、Live Lab、渲染端、loopback、音频播放、监听、权限请求或系统默认回落。

1. 必须用明确选择的输入所在的同一 MMDevice 目录、该次刷新独占的 `CatalogSession` 签发 `CaptureChoice`。需要作用域同时覆盖本列表与其后真正打开的输入。离开、刷新、拓扑变更时撤销；刻意不把旧序号、驱动名称或 GUID 当成稳定引用。不要求输出设备或同容器配对。
2. `checkCaptureIdentity` 用已选 ID 调 `GetDevice`，重新读并精确核对确切当前 ID、已知 StableId、方向 `eCapture` 和 `DEVICE_STATE_ACTIVE`；不会枚举输出或开启音频。返回的是元数据，不是麦克风许可或打开回执。
3. `authorize` 要求当前明确的 Start 意图、可信且已授予的系统权限、复核身份和合法输入规格，缺一不可。启动所有者应消耗一次与该选择绑定的操作，不重用确认、超时或旧回执。运行中的权限/拓扑撤销必须令本次录音失效，不能换设备。Win32 当前没有已经在本 ZIP/系统矩阵上验证可用的非提示权限提供者，因此不接入实际设备 Start，不检查注册表推断授权。
4. 将来在用户明确点击「录音」后，平台可以走其受支持的系统同意流程，不能把这一点用于预检。在文档适用的路径，`ActivateAudioInterfaceAsync` 可以出现系统同意界面；其设备接口路径的来源、包身份、权限拒绝、系统版本及取消后迟到回执需实测，不能把 MMDevice 格式/设备存在或应用勾选框视为系统允许。批准和读取操作均不得放宽 Win32 隐私及企业策略。
5. Windows 适配的包形状只接受已实证协商到原生共享引擎的 44.1/48 kHz Float32，不用采样率/格式自动转换。输入只有所选 `eCapture`。将交错的样本整理为预分配平面供 D6 核心使用，不做增益、重采样、混音或监听。已知静音包写零；未知时间戳、断点、越界、无效尺寸或格式/身份改变使 take 失效，拒绝分割大包或发明时钟。
6. 未来平台所有者须每次平衡 GetBuffer/ReleaseBuffer。正常 Stop 等下一有效原生包的真实起点，且所有输入服务、缓冲、线程与设备通知确实关闭/排空后，才能交 `closedAndDrained` 发布 `raw.wav`。只等定时器、线程还没退出、失效后超时等不能发关闭回执；断开、权限撤销、设备格式变化没有发布结果。普通输出分析保持独立，不走本接缝。

来源：[ActivateAudioInterfaceAsync 与用户同意](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nf-mmdeviceapi-activateaudiointerfaceasync) · [Win32 桌面隐私策略](https://learn.microsoft.com/en-us/windows/client-management/manage-desktop-app-privacy-access) · [WASAPI Capture GetBuffer、位置与标志](https://learn.microsoft.com/windows/win32/api/audioclient/nf-audioclient-iaudiocaptureclient-getbuffer)。

Linux 惰性测试涵盖无输出配对的内建麦/耳机、隐私未知/拒绝、重名 ID 换代、通道及逐样本 PCM24、静音、断点、停止和确认排空。Windows x64 SDK 交叉编译/链接，只说明二进制可构建；未运行真实 Windows。原生 MSVC 复验依然只用惰性包，不调用原生设备查询：

```powershell
cmake -S tests/recording/windows_raw_input_msvc -B build-win-raw-input -A x64
cmake --build build-win-raw-input --config Release
ctest --test-dir build-win-raw-input -C Release --output-on-failure
```
