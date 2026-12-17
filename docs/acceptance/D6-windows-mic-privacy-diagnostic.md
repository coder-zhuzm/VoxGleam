# D6 · Windows 麦克风许可只读诊断

独立工具默认关闭，不连接工作台、采集 transport 或权限证据源。它只在单次显式检查后调用 `AppCapability.Create("microphone").CheckAccess()`，返回 `Allowed`、`UserPromptRequired`、`Denied`、`NotDeclared`、`Unsupported` 或 `Unknown`。不读取或输出设备/用户/软件标识、不创建音频 COM 对象、不枚举端点、不发起授权提示、不改设置、不访问隐私注册表。成功 HRESULT 但无可识别枚举，不会变成 Allowed；检查失败亦不会被误判为用户拒绝。

## 先验普通 Win32，再考虑试验包

- Microsoft 明确将 [CheckAccess 的结果枚举](https://learn.microsoft.com/en-us/uwp/api/windows.security.authorization.appcapabilityaccess.appcapabilityaccessstatus) 区分为已允许、需询问、用户/系统拒绝、未声明，检查本身不会提示。该 API 从 Win10 1903（18362）开始；[Chromium 当前 Windows 源码](https://raw.githubusercontent.com/chromium/chromium/main/chrome/browser/permissions/system/system_media_source_win.cc) 也用麦 AppCapability 判断系统级状态，失败与需要询问不算 Allowed。这是值得先测的 API，不证明当前未签未打包 ZIP 在各版本和企业策略下有同样结果。Microsoft 的 [未打包桌面逐应用隐私策略文档](https://learn.microsoft.com/en-us/windows/client-management/manage-desktop-app-privacy-access) 明确针对 Win11 24H2+，不能外推至 Win10。
- 独立诊断结果只属于运行它的 EXE／所属应用包。在目标 Win10 22H2 与 Win11 24H2+ 各自用实际测试应用主体对照同意、桌面总开关关闭、设备总开关关闭、企业限制、禁用/不可用和不提示；其他 EXE、小工具或测试证书签出的不同主体的 Allowed 不能授予普通 ZIP。诊断通过后仍需以同一主体、同一选中的 WinRT 采集接口、同一代次和明确的开始操作，验证独立输入打开/拒绝/撤销。系统的应用级 Allowed 不是已查验某个物理输入，更不能改写真实驱动拒绝。
- 备选是**另一个私有测试 MSIX AppContainer**，而非把普通 ZIP 换壳。Microsoft 将应用能力契约主要用于有包身份/适用沙箱的程序；[C++ Win32 AppContainer MSIX](https://learn.microsoft.com/en-us/windows/msix/msix-container) 可显式配置低权限，另在 manifest 声明 [microphone DeviceCapability](https://learn.microsoft.com/en-us/windows/apps/develop/devices-sensors/enable-device-capabilities)。普通 full-trust MSIX 或 sparse package 的包身份不替代这个验证。若用 `uap10:TrustLevel="appContainer"`，以 Win10 2004（19041）及之后为试验范围；别与 Win11 24H2 的现代 Win32 isolation 支持门槛混淆。下一批若获授权，单独做 test-only manifest、私有证书流程说明和权限状态探针，不改当前 JUCE 程序或生产发布。测试包可用 [Windows SDK 工具与零费用自签证书](https://learn.microsoft.com/en-us/windows/apps/dev-tools/winapp-cli/security) 在隔离测试机试装；证书信任、安装与系统弹窗独立审批，不对个人设备自动改信任或隐私。真正的请求按钮只在用户明确授权后考虑 [RequestAccessAsync](https://learn.microsoft.com/en-us/uwp/api/windows.security.authorization.appcapabilityaccess.appcapability.requestaccessasync)，不作为本诊断的一部分，也不启动录音。该包许可仅是它自己的，不可借给原 EXE。

## 无设备验收和人工边界

Linux 只跑假状态映射和一次性检查门槛；无 AppCapability 类型定义的 SDK 不被当作真 Windows ABI 验收。下面原生 MSVC 项目强制使用官方 AppCapability SDK 头、编译和链接实际只读入口，但 CTest **只验证假输入，不调用 WinRT**。可构建（不运行）私有控制台工具的开关是 `-DVG_BUILD_PRIVATE_WINDOWS_MIC_CHECK=ON`；需要另一轮明确授权才能在隔离 Windows 上以 `--check-microphone-privacy` 做一次单纯状态核查。真实设备、隐私开关、企业策略和应用身份的交叉验证均仍待实机；正式录音保持关闭。

```powershell
cmake -S tests/recording/windows_mic_privacy_diagnostic_msvc -B build-win-mic-privacy -A x64
cmake --build build-win-mic-privacy --config Release
ctest --test-dir build-win-mic-privacy -C Release --output-on-failure
```
