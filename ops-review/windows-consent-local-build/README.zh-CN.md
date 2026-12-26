# Windows 精确输入行授权试验：本地源码构建（x64）

仅构建一个**先在 WinRT 录音输入预览中选择精确设备行，再检查 Windows 应用级麦克风授权的开发试验版**。不是日常用的 Windows 客户端，不是安装包；若只想打开声熠听歌，无需执行。此脚本不会启动 VoxGleam、打开麦克风、发起授权、修改系统设置或向仓库上传产物。

## 准备

使用 x64 Windows、64 位 Windows PowerShell 5.1（普通用户），预装 Git for Windows、CMake 3.24 或更高、Visual Studio 2022 或其 Build Tools（“使用 C++ 的桌面开发”、MSVC v143 x64 工具和 Windows SDK）。确认能用 HTTPS 访问 GitHub，临时目录有足够空间容纳三份源码和本地编译结果；不要求外接声卡。脚本不代装任何工具。真实测试环境见下方，包括尚未验证的平台。

## 1. 下载并核对脚本，不立即执行

```powershell
$ErrorActionPreference = 'Stop'
$trial = Join-Path ([IO.Path]::GetTempPath()) ('vg-recipe-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $trial
$recipe = Join-Path $trial 'build-win-consent.ps1'
$uri = 'https://raw.githubusercontent.com/coder-zhuzm/VoxGleam/e86c0eb73d20534f4fd2922f47a3636dd9bda929/ops-review/windows-consent-local-build/build-win-consent.ps1'
Invoke-WebRequest -UseBasicParsing -Uri $uri -OutFile $recipe
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $recipe).Hash -ne 'DC74EAD8299A87792498E4876EA53ECD47F5D27017ACDCA551319C1381A1394B') {
  throw 'Script checksum mismatch. Stop.'
}
notepad.exe $recipe
```

核对无误、看过脚本后再执行。哈希针对以上地址下载的原始 LF 字节；不要用文本编辑器另存后再校验。如果工具没装、下载不完整、哈希不符或系统策略不允许运行，请停在这一步。**不要为试验降低执行策略，也不需要管理员权限。**

## 2. 只构建，查看结果

在同一个 PowerShell 窗口执行：

```powershell
& $recipe -BuildOnly
```

成功的最后两行分别给出 `VoxGleam.exe` 和 `build-receipt.json` 的绝对路径。保留 EXE 与同目录的 `ebur128.dll`；回执包含三个源码版本、EXE/DLL 的本地 SHA-256，以及已检查和未检查的范围。脚本使用独立的 `%TEMP%\vg-consent-…` 目录，不改已有客户端，每次执行都从头构建。失败时不要使用残余 EXE，可保留第一条错误和脚本打印的目录排查。试完后可手动删除脚本报告的**本次**目录。

## 固定的输入与验证边界

| 输入 | 固定 Git 提交 |
| --- | --- |
| [VoxGleam](https://github.com/coder-zhuzm/VoxGleam/commit/b81412513a661913012462e288a2a3c9c2ac6d8a) | `b81412513a661913012462e288a2a3c9c2ac6d8a` |
| [JUCE](https://github.com/juce-framework/JUCE/commit/d6181bde38d858c283c3b7bf699ce6340c050b5d) | `d6181bde38d858c283c3b7bf699ce6340c050b5d` |
| [libebur128](https://github.com/jiixyj/libebur128/commit/67b33abe1558160ed76ada1322329b0e9e058b02) | `67b33abe1558160ed76ada1322329b0e9e058b02` |

三个来源均直接从 HTTPS 获取指定提交，并在检出前后核对提交号；不下载别人预编译的 VoxGleam、JUCE 应用或响度 DLL。应用和响度库由本机工具编译。这里的“固定”指三份源码及功能开关，不承诺不同工具链产生逐字节相同的 EXE。

[Windows Server 2022 x64 原生完整构建日志](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50226721651/job/154906887036)：PowerShell 5.1 下载上面的固定脚本，核对 LF 原始文件的 SHA-256 并匹配 Git blob `75192e04fb4ab013f1c461df23b0de90826c83cc`，直接用这份文件在带空格的全新目录里原生构建。脚本检查 x64 EXE/DLL、同目录响度 DLL 与本地构建一致，并要求**同一 VoxGleam.exe** 的链接映射里同时存在 WinRT 精确设备列表与原生授权适配器。未识别的 `-Launch` 参数被拒绝，未产生构建目录，也未启动 EXE。

旧的[冻结脚本](https://raw.githubusercontent.com/coder-zhuzm/VoxGleam/1d62b8dd6e6954f6ce90f99ddf39abc24ed4a69b/ops-review/windows-consent-local-build/build-win-consent.ps1)仍可按旧哈希复现，它只用通用 MMDevice 选择作为确认上下文。新配方启用了精确输入行，只有在「录音输入预览」手动选中一个 WinRT 行才解锁授权检查；选中普通输入列表不能解锁。Windows 授权仍是**应用级**，不代表所选硬件可录音。已有本地构建、普通客户端和发行包不会自动更新。

**没有验证**：安装/签名、在你的 Windows 10/11/Server 桌面打开、系统实际弹窗、允许/拒绝、内建麦克风/耳机输入、录音和播放。构建成功不等于这些通过。不要用本地回执替代用户在真实设备上的判断，也不要将试验 EXE 当成正式发行版。

明确要进行人工授权检查时，请独立参照[开发试验验收单](../../docs/acceptance/D6-windows-mic-consent-host.zh-CN.md)；实际点击可能弹出 Windows 授权界面或改变此应用的授权状态。构建不自动进入该步。

## 私测新版：双轨只读预览 + 同一应用权限页（x64）

上面的冻结下载版**没有**双轨预览。要测试新版，使用含本节的仓库检出，先审阅同目录脚本；不传新参数仍复现原来的许可试验。从仓库根目录、普通 x64 Windows PowerShell 中执行：

```powershell
& '.\ops-review\windows-consent-local-build\build-win-consent.ps1' -BuildOnly -PairedReview
```

新版固定产品源码 [915000f](https://github.com/coder-zhuzm/VoxGleam/commit/915000fb554275b1afeb6e9eb54b8e4fcf9d9a1c)。构建脚本验证 **Release|x64 的 VoxGleamDesktop** 同时包含精确设备行、前台应用级许可宿主、目录只读检查和双轨预览，排除注入的测试夹具；仍检查本机 x64 EXE、配套响度 DLL、同目标原生链接映射。保留输出的本地回执，确认 `profile` 为 `windows-x64-local-paired-review-readonly`。这不是微软签名、运行时包身份或任何权限证明。

- **「双轨录音预览」**：只读核对输入和保存目录，不索取授权；开始录音不可用。不应期待得到 WAV。
- **同一 EXE 的许可页**：与双轨页分开。若另行决定实测，按[应用级许可验收清单](../../docs/acceptance/D6-windows-mic-consent-host.zh-CN.md)操作；不要用独立测试程序或别的分发身份代替。即便同一对象复查允许，仍不足以证明指定麦克风能录音。
- 只想检查脚本判别规则，可运行 `& '.\ops-review\windows-consent-local-build\test-paired-review-profile.ps1'`。它只解析本地配方并在临时 MSBuild XML 上检查 10 种情形，不编译、不运行产品，也不证明 Windows 10/11 真机已通过。
