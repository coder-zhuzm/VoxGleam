# D6 · Windows 确切输入客户端交接候选

本候选默认关闭，不接现有设备页、Live Lab 或发行包。它补齐候选中的原生客户端所有权移交，不表示普通 Win10/11 ZIP 已能录音。

1. 用户选的是系统 WinRT 音频采集目录发出的确切接口身份和代次，不是名称、匹配到的输出、默认麦、loopback 或由 MMDevice 字符串推算的路径。用户明确授权后，窗口 STA 才可提交针对该接口的 `ActivateAudioInterfaceAsync`。这套回调只接这一请求的结果，在取得真实 IAudioClient 后不重开设备。
2. `DeviceAccessInformation.CurrentStatus` 与 `AppCapability.CheckAccess` 都有文档，但没有证据表明可以在**当前未打包 Win32 ZIP、两代 Windows 及企业策略矩阵**下把其中任一返回值安全当作无提示的确切麦克风许可。因此没有安装系统许可读取器，不查注册表，也不把 HRESULT、应用勾选或这次 COM 对象出现当成许可。候选要求外部可信的、不弹窗的许可提供者，必须与本次 nonce、同一目录和输入世代、当前政策修订吻合；缺失、未知、已拒绝或换代关闭。测试提供者只在惰性用例使用。
3. 确认可以保留时，原生回调只注册实际返回的这一个 IAudioClient 到 COM GIT，随后释放本地引用。不会把裸 COM 指针越过公寓。候选保活登记的 MTA；另一次明确点击「开始录音」后，已初始化 MTA 的采集所有者按单次 cookie 取回，擦除 GIT 登记，再复核当前授权。重复 Start、权威变化、设备失效或撤销均不能交付。登记撤销不明时隔离，不尝试另开输入。
4. 权限更改、拔线、选择或窗口失效必须由真实宿主在发生时转发；取消已回调的授权会立刻撤销保留对象，取消等待中的请求则继续占用本次会话直至 Windows 确认回调，迟到成功不能启动录音。已交付给输入传输的对象由同一个 MTA 采集所有者持有直至原生关闭；不会凭时间、权限弹窗结果或已写的样本宣布关闭。正在录音的许可撤销不自动恢复。
5. Native handoff 仅交付候选 input port，不调用 Initialize、Start 或 GetBuffer；真实开始和停止仍由独立输入 transport 负责。尚无实际宿主调用点、权限权威来源、用户 UI 或真机兼容证据。源代码与单独 SDK 测试不具有普通安装包的设备权限。

参考：[设备访问状态](https://learn.microsoft.com/en-us/uwp/api/windows.devices.enumeration.deviceaccessinformation) · [Win32 桌面隐私策略](https://learn.microsoft.com/en-us/windows/client-management/manage-desktop-app-privacy-access) · [ActivateAudioInterfaceAsync](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nf-mmdeviceapi-activateaudiointerfaceasync) · [COM 跨公寓 GIT](https://learn.microsoft.com/en-us/windows/win32/com/accessing-interfaces-across-apartments) · [MTA 保活](https://learn.microsoft.com/en-us/windows/win32/api/combaseapi/nf-combaseapi-coincrementmtausage)。

Linux UBSan 仅用替代权限/COM cookie 测试单次确切交接、重复拒绝、授权/Start 分离、政策换代、等待取消、迟到、拔线、未确认清除隔离。Windows x64 SDK 交叉编译/链接验证，**未执行系统授权或访问设备**。MSVC 项目同样只执行假的许可与 cookie 验收：

```powershell
cmake -S tests/recording/windows_input_handoff_msvc -B build-win-input-handoff -A x64
cmake --build build-win-input-handoff --config Release
ctest --test-dir build-win-input-handoff -C Release --output-on-failure
```
