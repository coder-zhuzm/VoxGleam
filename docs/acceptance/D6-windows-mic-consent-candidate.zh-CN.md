# Windows 麦克风明示许可 · 开发候选

这不是录音入口，也不是 Windows 已授权。独立目录默认只编译和运行假端口测试。手动启用 `VOXGLEAM_COMPILE_WINDOWS_MIC_CONSENT_CANDIDATE` 只编译 WinRT 对象文件，不把原生端口链接到这里的测试或普通桌面构建。[独立前台检查配置](D6-windows-mic-consent-host.zh-CN.md)可另行显式启用，在目标 EXE 链接和托管该端口。CI 不调用系统权限 API、不激活设备、不读音频、不涉及用户设备。

- 由当前可见页面的按钮产生私有、一次性的短时动作凭据。原生端口仅接当前进程内、当前前台根窗口的 STA GUI 线程，并在实际 `RequestAccessAsync()` 前再次消耗同一动作。界面初始化、检测、刷新、定时器或系统回调都不能替代点击。
- Port 自己保留 `AppCapability.Create("microphone")` 得到的同一个对象和监听。只有该对象实际请求的终态 Allowed，并且随后再次调用它的 `CheckAccess()` 也为 Allowed，才得到一次观察。观察不是 Broker 的 Evidence，也不是设备的许可、授权票或录音能力。
- 监听只按负向处理：失效发生于请求或复查中就拒绝；若第一次系统允许也发生通知，必须重新显式点击，不会自动重试。取消、页面退出/复用、策略或设备代次变化、超过动作/询问/复查时限、状态不明都会失效；超时不代表系统提示已退出。直到端口确认旧请求终态，仍阻止发下一次。若在未知状态丢弃原生 Port，进程级槽保持关闭到退出，不猜测 OS 已结束。
- 同线程仍可发生 STA 重入。宿主必须和此候选保持进程级的同线程持有，不能在它自己的方法栈尚未退出时销毁它；其 View、用户、策略等代次要由真实宿主提供。WinRT 合规初始化、真机分发身份及真实系统权限仍应按 [许可与真机矩阵](D6-windows-recording-permission-gate.zh-CN.md) 验证。没有真实设备授权正例前，不接 Broker、设备或正式 ZIP。

合成测试与 SDK 检查均从 `tests/recording/windows_mic_consent_candidate` 单独配置。原生 SDK 的产品接口来源：[Microsoft AppCapability](https://learn.microsoft.com/en-us/uwp/api/windows.security.authorization.appcapabilityaccess.appcapability) · [请求的 UI 线程约束](https://learn.microsoft.com/en-us/uwp/api/windows.security.authorization.appcapabilityaccess.appcapability.requestaccessasync)。
