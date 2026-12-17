# D8 · 可审查的本地发布目录

不是公开版，不生成 ZIP/DMG，不上传、不自动更新，也不置入 CI。先在可信的冻结工作区中分别生成三个交付目录，收据存目录外。不同平台与产品都单独留存清单，不把开发目录当可分发成品。

| 目录 | 可交给下一阶段审查的内容 | 不在目录中 |
| --- | --- | --- |
| Windows x64 桌面 | `VoxGleam.exe`、相邻 `ebur128.dll`、四份发布文档 | CLI、插件、测试工具、系统库及 redistributable |
| Windows x64 CLI | `voxgleam-cli.exe`、相邻 `ebur128.dll`、四份发布文档 | GUI、插件、测试工具、系统库及 redistributable |
| macOS 27 arm64 桌面 | `VoxGleam.app` 与 bundle 内已绑定的 meter、四份发布文档 | CLI、插件、签名材料 |

Windows 独立 CLI 入口不替换原 [D8 便携版预检](D8-local-preflight.md)，后者仍可检验可选 `tools/` 同包形态。本 CLI 用实际已构建程序作为显式输入：从认定的桌面 Release 或 CLI Release 分别获取原件和核准摘要，不使用带 smoke/test 入口或未审查依赖的成品。CLI 构建原件可名为 `voxgleam.exe`，复制时才规范为 `voxgleam-cli.exe`。两个独立目录应使用同一份 pinned x64 meter 构建及同一个核准 SHA-256，工具不读取或写入其他发布物。文档目录只接受 `VERSION.txt`、`LICENSE.txt`、`THIRD-PARTY-NOTICES.txt`、`QUICKSTART.txt`；桌面、命令行各写对应的上手说明。

## Windows 暂存、复查及阻断原因

以下为 PowerShell 示例。设置 `$desktopExe`、`$desktopSha`、`$cliExe`、`$cliSha`、`$meterDll`、`$meterSha` 为已审查的本地产物路径及相应的核准 64 位十六进制小写 SHA-256，不能把对未知文件临时算出的哈希当作来源证明。现成的 `stage` 父目录必须已存在，三个输出目录需是新路径。逐条确认 `$LASTEXITCODE -eq 0`，如果某条失败不要继续，失败的重定向文件不是收据。

```powershell
$rev = git rev-parse HEAD
$pin = '67b33abe1558160ed76ada1322329b0e9e058b02'
$common = @('--source-commit', $rev, '--meter-commit', $pin, '--meter-sha256', $meterSha)
python scripts/release/stage_windows.py stage @common --package desktop --program $desktopExe --program-sha256 $desktopSha --meter $meterDll --docs release-docs/desktop --output stage/win-desktop > win-desktop.json
python scripts/release/stage_windows.py verify @common --package desktop --program-sha256 $desktopSha --stage stage/win-desktop > win-desktop-recheck.json
python scripts/release/stage_windows.py stage @common --package cli --program $cliExe --program-sha256 $cliSha --meter $meterDll --docs release-docs/cli --output stage/win-cli > win-cli.json
python scripts/release/stage_windows.py verify @common --package cli --program-sha256 $cliSha --stage stage/win-cli > win-cli-recheck.json
```

用同一终端设置核对每组收据内容或收据文件 SHA-256，两个分包的文件清单彼此不同。复查不写目录；暂存失败若留下结果不全的目录，禁止使用，另选新目录重试。未知文件、链接、可执行角色误放、架构错误、版本错位、摘要不符、伪/转发计量导出、PE 依赖表异常均阻断；证书表或哈希不作 Windows 发布者签名证据。

依赖门只读普通/延迟导入表，只接受列明的系统动态库名、有限的 UCRT API-set 名和相邻的准确 meter 名；其他导入返回 `unapproved_import:<name>`，由维护者结合厂商证据审查扩名单或重建，不能把同名未知库塞入目录。六个 meter 导出存在、是代码而非 forwarder，并不能代替运行期 ABI 验收。PE 表也找不到所有运行时 LoadLibrary 调用，必须在无开发工具的干净 Win10/11 验证。字段依据：[Microsoft PE/COFF](https://learn.microsoft.com/en-us/windows/win32/debug/pe-format)。

准确列出的 MSVC Release C/C++ 动态运行时不假设已装：默认报 `vc_runtime_prerequisite_not_declared`；如果维护者已批准把 x64 VC Runtime 作为外部先决条件、并在 QUICKSTART 说明，可在暂存及复查两次都加 `--allow-vc-runtime-prerequisite`。收据逐项列明所需 DLL，将其标为需要外部运行时，不是免安装版。调试 CRT 或未知运行时不可声明豁免。脚本不搜索本机/开发机的 DLL，不拷贝、不下载、不安装运行时，不改安全策略。若要求无外部先决条件，做独立的 Release 链接配置再验证，不由本工具改项目参数。

## Mac 沿用已有入口

按 [Mac direct-link 与暂存流程](D8-macos-bundled-meter.md) 准备已批准的 arm64 app 和 meter，用 `stage_macos.py stage / verify` 分别生成、复验 Mac 收据。本增量未改该流程。默认不是 bundle 模式。第四轮仅有 Linux ABI 同值和合成头检查，未验证 macOS 原生 SDK 链接、实际加载或签名。

## 一次集中验收（本增量未执行）

1. 先用合成 PE 样本覆盖正确普通/延迟导入、坏 RVA/重叠/无结束项、路径名或未知 DLL、调试和未声明 VC CRT、转发/不存在的 meter 导出。档案用新目录，确认拒绝不覆盖源件和旧暂存。
2. 再用已批准的真实 Windows x64 Release desktop/CLI/meter 分包，独立对照 `dumpbin /DEPENDENTS`、`dumpbin /IMPORTS` 与 `dumpbin /EXPORTS`，确认收据与文件摘要可复现；在干净 Win10/11 测试支持的依赖条件、启动、CLI 调用、WAV 导出和 meter 负例。不含真实发布包的目录不可计为通过。
3. Mac 用真实 pinned arm64 依赖及新的 direct-link app 对照 `otool -L`，实际加载、导入、测量、导出、一次性副本移除 meter 的负例。原生签名/公证、Windows 签名、封装、分发是后续独立批准事项。任何收据都保持 `distribution: blocked`。

## 已下载四件套的只读核对

从可信源码检出（版本和依赖钉住值须与候选包匹配）运行：

```sh
python3 -B scripts/release/verify_acceptance.py \
  --assets "附件目录" --target windows-x64 \
  --source-commit "完整提交SHA" --sums-sha256 "独立取得的SHA256SUMS摘要"
```

四个附件为桌面 ZIP、对应源码 TAR.GZ、`stage-receipt.json` 和 `SHA256SUMS`。
摘要应从构建方独立取得，不能用待验证文件自行生成并当作信任依据。工具只读检查
归档成员、二进制头、收据和关联源提交，不解包、不启动、不声称发布者身份可信。
系统签名、公证和目标机启动仍须独立验收。
