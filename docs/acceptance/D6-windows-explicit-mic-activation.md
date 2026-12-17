# D6 · Windows 麦克风显式授权候选

本候选默认关闭，没有挂入普通桌面、设备页或录音页。只为未来「用户点击录音 → 系统在需要时询问 → 回传 IAudioClient 取得结果」准备边界，不打开音频流，不采样、不播放、不写音频文件，也不判断当前普通 ZIP 已有授权。

- [Microsoft WASAPI 的接口激活文档](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nf-mmdeviceapi-activateaudiointerfaceasync)说明初次麦克风激活可能展示系统同意对话框。候选要求显式的本次录音操作、前台窗口所在线程的 STA 和独立候选开关。既不在刷新/选择设备时触发，也不在打开程序、重新连接或重试时触发。
- API 参数是来自系统的**设备接口 ID**，通常由 DeviceInformation/MediaDevice 给出。原有 Win32 方向目录中的 [MMDevice endpoint ID](https://learn.microsoft.com/en-us/windows/win32/coreaudio/endpoint-id-strings) 不能拼出接口路径。只允许未来由 Windows 可信的活动音频采集接口选择器签发同一目录内的精确选择，不按名称、序号、同容器或未知 ID 做映射；拒绝默认 GUID、虚拟 loopback、重复路径与过期选择。该选择器尚未接入现有 ZIP。
- 成功回执只说该次系统操作返回了 IAudioClient。候选检查并在原 callback 线程释放接口，没有 `Initialize`、`Start`、`GetBuffer`、`SetDefault`，不能用成功回执填已有麦克风权限或宣称真机可录。下一轮须在同一受信任、同一精确输入下完成设备所有权、格式、系统权限和 D6 关闭/排空交接；若普通 Win32 的受支持路径未证实则继续关闭。
- 拒绝、系统取消、错误线程和无法触发原生对话框均明确失败。用户取消后不假定 Windows 弹窗立即关闭；一直等待该请求实际回调，不允许并行再开另一条。迟到、重复、选项撤销、目录换代的成功回执不会生效。无回调时不靠计时器解锁，避免累积隐私弹窗。
- [Win32 桌面隐私策略](https://learn.microsoft.com/en-us/windows/client-management/manage-desktop-app-privacy-access)对不同打包与签名状态有区别，仍需在目标 Win10/11 授权、拒绝、隐私关闭、取消和过期选择上实测；不读注册表推断，不更改系统隐私设置。现有离线分析输出不受影响。

Linux 验证用多线程伪系统回调；Windows x64 通过 SDK 交叉编译和链接。默认构建没有调用该 API；原生 MSVC 复验仍只运行模拟回执，不能替代实际权限对话框验收：

```powershell
cmake -S tests/recording/windows_mic_activation_msvc -B build-win-mic-activation -A x64
cmake --build build-win-mic-activation --config Release
ctest --test-dir build-win-mic-activation -C Release --output-on-failure
```
