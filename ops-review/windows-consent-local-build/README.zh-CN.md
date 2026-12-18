# Windows 麦克风授权试验：本地源码构建（x64）

仅构建一个**供开发者检查 Windows 麦克风授权界面的本地试验版**。不是日常用的 Windows 客户端，不是安装包；若只想打开声择听歌，无需执行。此脚本不会启动 VoxGleam、打开麦克风、发起授权、修改系统设置或向仓库上传产物。

## 准备

使用 x64 Windows、64 位 Windows PowerShell 5.1（普通用户），预装 Git for Windows、CMake 3.24 或更高、Visual Studio 2022 或其 Build Tools（“使用 C++ 的桌面开发”、MSVC v143 x64 工具和 Windows SDK）。确认能用 HTTPS 访问 GitHub，临时目录有足够空间容纳三份源码和本地编译结果；不要求外接声卡。脚本不代装任何工具。真实测试环境见下方，包括尚未验证的平台。

## 1. 下载并核对脚本，不立即执行

```powershell
$ErrorActionPreference = 'Stop'
$trial = Join-Path ([IO.Path]::GetTempPath()) ('vg-recipe-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $trial
$recipe = Join-Path $trial 'build-win-consent.ps1'
$uri = 'https://raw.githubusercontent.com/coder-zhuzm/VoxGleam/1d62b8dd6e6954f6ce90f99ddf39abc24ed4a69b/ops-review/windows-consent-local-build/build-win-consent.ps1'
Invoke-WebRequest -UseBasicParsing -Uri $uri -OutFile $recipe
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $recipe).Hash -ne '5BA59132A2F48F11FEE4A515C60B679C5B2EA12D14F5996B82A460E922006150') {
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
| [VoxGleam](https://github.com/coder-zhuzm/VoxGleam/commit/c7b46de0004606d024092a87514345069d3c09d8) | `c7b46de0004606d024092a87514345069d3c09d8` |
| [JUCE](https://github.com/juce-framework/JUCE/commit/d6181bde38d858c283c3b7bf699ce6340c050b5d) | `d6181bde38d858c283c3b7bf699ce6340c050b5d` |
| [libebur128](https://github.com/jiixyj/libebur128/commit/67b33abe1558160ed76ada1322329b0e9e058b02) | `67b33abe1558160ed76ada1322329b0e9e058b02` |

三个来源均直接从 HTTPS 获取指定提交，并在检出前后核对提交号；不下载别人预编译的 VoxGleam、JUCE 应用或响度 DLL。应用和响度库由本机工具编译。这里的“固定”指三份源码及功能开关，不承诺不同工具链产生逐字节相同的 EXE。

[Windows Server 2022 x64 原生完整构建日志](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50222469608/job/154893041339)：PowerShell 5.1 运行仓库脚本，使用带空格的全新目录，MSVC 19.44 构建 EXE 和响度 DLL；检查 x64 PE 类型、同目录 DLL 与本地构建一致、同一 EXE 的链接映射确含授权适配器。测试另确认未识别的 `-Launch` 参数被拒绝且不产生构建目录。Windows Git 检出使用 CRLF，因此日志中的脚本哈希为 `8c4942661d8e1c643bc2c1c8572a65826ad4e24bfb9f43cba8b3afd21d9d99ce`；上方原始下载使用 LF。二者对应相同 Git blob：`8fe6ec4dfbbc289c079eddfa2228bac5ee945b56`。

**没有验证**：安装/签名、在你的 Windows 10/11/Server 桌面打开、系统实际弹窗、允许/拒绝、内建麦克风/耳机输入、录音和播放。构建成功不等于这些通过。不要用本地回执替代用户在真实设备上的判断，也不要将试验 EXE 当成正式发行版。

明确要进行人工授权检查时，请独立参照[开发试验验收单](../../docs/acceptance/D6-windows-mic-consent-host.zh-CN.md)；实际点击可能弹出 Windows 授权界面或改变此应用的授权状态。构建不自动进入该步。
