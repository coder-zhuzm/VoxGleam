# D8 · 桌面包封装前检查

仅供开发者在本地核对**已冻结、由自己控制的目录**。脚本不运行包内代码，不复制依赖、不联网、不安装、不签名、不更新、不发布。通过只表示静态检查符合下列约定，**不是公测许可**。

## 目录约定

两个目标的根目录都放相同的四种文档：`VERSION.txt` 仅写仓库 CMake 项目版本（当前 `0.1.0`），`LICENSE.txt`、`THIRD-PARTY-NOTICES.txt`、`QUICKSTART.txt` 分别写分发许可、第三方声明和快速上手。必须是非空 UTF-8 文本。脚本不判断内容是否充分，不能靠占位文件放行。

| 目标 | 必需内容（相对根） | 可选内容 |
| --- | --- | --- |
| Windows 10/11 x64 | `VoxGleam.exe`（GUI 子系统）、`ebur128.dll`，均 PE32+ x64 | `tools/voxgleam-cli.exe`（控制台子系统）与 `tools/ebur128.dll` 一起放或一起省略。两份 DLL 的哈希必须相同，不能拿 CLI 改名充当桌面端。 |
| macOS 27 Apple Silicon | `VoxGleam.app/Contents/` 下的 `Info.plist`、`MacOS/VoxGleam`、`Frameworks/libebur128.1.dylib`；后两项为薄 arm64 可执行文件和动态库，LC_BUILD_VERSION 指向 macOS，最低版本不高于 27.0 | 同一 Contents 下允许 `PkgInfo`、`Resources/Icon.icns`、`Resources/RecentFilesMenuTemplate.nib`、`_CodeSignature/CodeResources`。此配置不含 CLI。 |

Mac 的 CFBundleExecutable / Identifier / PackageType / ShortVersionString 分别对应 VoxGleam、app.voxgleam.desktop、APPL 和项目版本。主程序的拥有者执行位只在 POSIX 上检查。只接受表中路径和大小写，不接收符号链接、重解析点、硬链接、录音、日志、调试工具或插件。单文件上限 512 MiB，文档、plist、收据和读取的二进制头分别限 1 MiB。验证时不允许其他进程修改目录，不能用作对抗恶意文件系统的沙箱。

VST3 不属于桌面包。独立开发 CLI 也不属于此入口；应单独记录它和相邻 meter 的交付证据。新增运行库或资源应先审查许可、修改允许清单并补测试，不能直接把整个构建目录交付。

## 本地复验

Python 3.10+，仅标准库。在干净、与构建对应的仓库根目录执行（Bash / Git Bash 示例，暂存目录由开发者提前准备）：

```sh
python3 tests/release/test_preflight.py -v
commit=$(git rev-parse HEAD)
python3 scripts/release/preflight.py --target windows-x64 --stage stage/win --source-commit "$commit" > win-receipt.json
python3 scripts/release/preflight.py --target windows-x64 --stage stage/win --source-commit "$commit" --verify win-receipt.json
python3 scripts/release/preflight.py --target macos27-arm64 --stage stage/mac --source-commit "$commit" > mac-receipt.json
python3 scripts/release/preflight.py --target macos27-arm64 --stage stage/mac --source-commit "$commit" --verify mac-receipt.json
```

每条命令单独检查退出码。只保存退出码 0 的 UTF-8 收据，存放在暂存目录外的可信位置，不要覆盖已留存的基线。复验应在相同平台对实际待检查的另一份副本执行。退出码 1 表示检查失败，2 表示参数错误。清单只写相对路径，按路径列出文件长度和 SHA-256。收据被同时替换时，哈希不能证明来源。

- `sourceCommitClaim` 是调用者声明。依赖修订号来自仓库的 Windows cleanroom 脚本，只是预期值，不证明 Windows 或 Mac 成品确实使用这些版本。版本对照不解析 PE 版本资源。
- `header_checked` 仅核对头部；`not_included` 是未包含；`unchecked` 是未验证。未见嵌入签名记录不等于已检查所有签名方式；看见记录也可能是无效或临时签名。无论结果如何，`distribution` 均为 `blocked`。
- 二进制格式参考：[Microsoft PE/COFF](https://learn.microsoft.com/en-us/windows/win32/debug/pe-format)、[Apple Mach-O](https://github.com/apple-oss-distributions/xnu/blob/main/EXTERNAL_HEADERS/mach-o/loader.h)。

## 交付前仍需逐项留证

- [ ] 固定源提交、依赖来源、Release 参数与原生工具链，确认测试入口未编入。复核项目、JUCE、libebur128、队列等实际分发权与声明；插件另审 SDK 和宿主要求。
- [ ] 在无开发环境的 Windows 10/11 x64、macOS 27 arm64 核实运行库、meter ABI 和实际加载路径。Windows 不借用开发机的 DLL；Mac 目前按裸库名加载，把库放入 Frameworks 不等于能找到它。记录 GUI 启动、导入、响度、WAV 导出和退出重开结果，另验可选 CLI。
- [ ] 另验 VST3 包、宿主扫描、Studio One 6 与 R2 设备实时链路。未包含、未测试和测试失败分别记录。
- [ ] 打包、签名、公证、投放均须取得明确批准。签名后原生验证发布者、时间戳、信任链与平台公证，不更改 SmartScreen、Gatekeeper 等安全策略。未签名样本仅内部验证。
- [ ] 对最终内容重新生成收据，另记最终 ZIP / DMG 的 SHA-256，解包或挂载后复验，验证首次运行、卸载和回退。更新另行评审：用户确认、录音期间不更新、离线失败不破坏旧版，不能自动投放。

本入口的 Linux 回归为 9 个合成样本测试，不是原生应用测试。另用临时最小 GUI 和文档配合已有 MinGW x64 CLI、meter 做过静态复验，8 项文件摘要一致，控制台程序替换 GUI 被拒绝。未执行包内程序；没有以此证明产品 GUI、Mac 原生包、签名或公测已通过。
