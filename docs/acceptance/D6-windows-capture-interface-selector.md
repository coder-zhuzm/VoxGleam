# D6 · Windows 采集接口身份发行

本模块仍不接普通桌面按钮、录音或 Live Lab。主机将来收到「刷新麦克风」后，用 `Session::begin(true)` 取得单次读取票，并在专用 WinRT MTA worker 调用 `readNativeAfterRefresh`。构造、显示页面、切换选择、断线或刷新失败都不自动重试；宿主收到退出或拓扑失效须主动 `invalidate()`，该模块不订阅真实硬件事件。

- WinRT SDK 只调用 [MediaDevice.GetAudioCaptureSelector](https://learn.microsoft.com/en-us/uwp/api/windows.media.devices.mediadevice) 与 [DeviceInformation.FindAllAsync(AQS)](https://learn.microsoft.com/en-us/uwp/api/windows.devices.enumeration.deviceinformation.findallasync)，不读取系统默认设备或渲染设备，只取捕获匹配结果的 `IsEnabled`、`Id` 和名称。AQS 默认的 [DeviceInterface Kind](https://learn.microsoft.com/en-us/uwp/api/windows.devices.enumeration.deviceinformationkind) 返回设备接口路径。不能用名称、容器或解析旧 MMDevice `GetId` 假造这个接口路径。
- 成功只代表该次读取观察到了活动接口元数据，不证明录音许可、麦克风可开或真实音频。权限拒绝、WinRT 类或身份不可用、异步等待超时、取消作独立状态处理。不设置权限，不展示系统同意框，不调用任何激活、流初始化、播放、监听、录音或取样 API。异步查询开始后的等待上限为 5 秒；这不是阻塞中的系统同步调用或取消完成的强制回执。
- 每次读取重新发代次；只有真实明确选择该列表中的行才发行 `mic_activation::Target`。同名设备保留不同精确接口路径，不显示或存储路径；禁用、非 capture 来源、重复身份、默认 GUID、虚拟环回路径拒绝。刷新开始即撤销所有旧 Target 副本，旧结果、序号和正在等候的授权成功不能沿用。重启后不还原之前的选择。
- 以后「录音」时直接把此 Target 交给显式授权 Gate。整个生产路径需要用同一个可信捕获接口申请并接住 **这次实际返回** 的客户端，把该客户端和其当前代次映射到通用 `raw_input::Take` 的逻辑输入 lease，再用已验证的 Windows 包/采样边界接缝。不把此 WinRT 路径交给旧 MMDevice 方案按 `GetId` 复核，两种路径不能按字符串或标签互换。当前授权候选仍释放接口，真实客户端所有权、格式、读帧和停止/排空尚未联通。
- Microsoft 记录这些 WinRT API 属 Windows 10 的 Universal API Contract v1，同时 [桌面 WinRT 限制清单](https://learn.microsoft.com/windows/apps/desktop/modernize/desktop-to-uwp-supported-api)并非穷尽。本模块没有验证现有未签未打包 ZIP、不同 Windows 10/11 版本和企业隐私策略下的实机行为，不承诺支持；系统接口不可用、拒绝或未知时保持关闭。

Linux UBSan 验证使用完全合成读端：同名精确选择、禁用、重复/环回/默认拒绝、代次失效、拒绝/超时、旧选择激活回执被抛弃。Windows x64 WinRT SDK 交叉编译并链接通过，**不运行真实枚举**。独立 MSVC 复验项目也只运行合成 provider：

```powershell
cmake -S tests/recording/windows_capture_selector_msvc -B build-win-capture-selector -A x64
cmake --build build-win-capture-selector --config Release
ctest --test-dir build-win-capture-selector -C Release --output-on-failure
```
