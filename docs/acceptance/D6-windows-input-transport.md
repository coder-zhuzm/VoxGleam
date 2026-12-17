# D6 · Windows 输入专用传输候选

本候选默认关闭，没有桌面、Live Lab 或发行包入口。它提供一个 Windows WASAPI 采集传输和 D6 RAW 写入接缝，不包含真实设备运行或产品录音验收。

- 真正的所有者须从同一显式选择的 WinRT DeviceInformation 采集接口，取得该次授权操作**实际返回**的 IAudioClient，并在其 COM 所有者线程转交唯一路由。必须持有可信的当前系统权限证据和确切代次证明；激活结果的文字、一个已经释放了客户端的回执、旧 MMDevice ID、设备名、同容器或系统默认都不能作为替代。现有授权候选释放 IAudioClient，尚未与这个入口联通。普通未打包 Win10/11 ZIP 的许可、端点和系统对话框行为仍未验证。
- 「授予访问」不自动开始文件录制。需另有本次明确的 Start 动作，消耗一次控制凭据。启动前检查接口、代次、权限、目标新目录及原生 44.1/48 kHz Float32。Windows 可选实现仅初始化共享事件驱动的已知 capture client，获取 IAudioCaptureClient 后才可能调用 Start；不找备用设备，不变更系统默认、不打开 render、loopback、耳返或推流。Native handle、可信权限更新来源和控件仍待实际所有者整合。
- 在一个所有者线程依次等待和取回原生包，每个成功的 GetBuffer 都先配对 ReleaseBuffer，随后才允许磁盘排队消费、停止或关闭。只做解交错和已知静音补零，不重采样、不做增益和混音。未知时间、非连续、过大、尺寸错误、驱动拒绝、权限/身份失效均不能发布。若某驱动把第一包标记不连续，也拒绝此轮，如实交由真机门槛验证，不推算缺失时标或默认放行。
- 正常 Stop 在下一有效原生包起点封账，之后须确认 Stop、Reset、采集 COM 服务和事件退出才发布单轨 PCM24 `raw.wav`。无下一包、受损、未可信关闭均不发布。有缓冲借据未确认或关闭失败则隔离并保留租约；宿主不得销毁、替换该所有者或复用输入，不能按定时器把它当作停止成功。本候选不声称在失效时可以清理任意第三方驱动。
- 证据只来自 Linux UBSan 确定性假包驱动（含逐样本 PCM24 和规范化帧数、Release 顺序、拒绝设备/权限、无包 Stop、停止回执和隔离）及 Windows x64 SDK 交叉链接。MSVC 独立项目也只执行合成端口，不访问 Windows 设备。真实 Win10/11 停止/拔线、蓝牙/USB/内建输入、政策变化、长录与线程边界仍待验证。

Microsoft 参考：[共享事件驱动采集](https://learn.microsoft.com/en-us/windows/win32/coreaudio/capturesharedeventdriven) · [WASAPI 初始化约束](https://learn.microsoft.com/windows/win32/api/audioclient/nf-audioclient-iaudioclient-initialize) · [采集包与释放](https://learn.microsoft.com/windows/win32/api/audioclient/nf-audioclient-iaudiocaptureclient-getbuffer) · [Stop 后 Reset](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-reset)。

```powershell
cmake -S tests/recording/windows_input_transport_msvc -B build-win-input-transport -A x64
cmake --build build-win-input-transport --config Release
ctest --test-dir build-win-input-transport -C Release --output-on-failure
```
