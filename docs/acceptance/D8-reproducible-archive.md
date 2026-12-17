# D8 · 本地可复现归档候选

只适用于已由本地 D8 暂存入口确认的冻结目录。本入口重新计算候选收据再形成归档计划。默认只输出计划，不写文件；只有显式指定现成的本地输出目录时才可生成 ZIP。它不联网、不改已安装的应用、不运行包内程序、不创建 Releases、不上传、不签名、不公证。

| 目标/组件 | 输入收据 | 候选内容 |
| --- | --- | --- |
| `windows-x64/desktop` | Windows 桌面独立收据 | GUI、相邻 meter、四份交付文档 |
| `windows-x64/cli` | Windows CLI 独立收据 | CLI、相邻 meter、相应四份文档 |
| `macos27-arm64/desktop` | Mac direct-link 暂存收据 | 单一 app bundle（含 meter）及四份交付文档 |

Windows 暂存见 [双端分包](D8-local-release-assets.md)，Mac 见 [本地计量依赖](D8-macos-bundled-meter.md)。需在对应候选版本源码仓使用 Python ≥3.10；Mac 归档入口需在 POSIX 环境核对实际执行位。不接收 Windows 混合工具构建目录、Mac CLI、VST3、检测程序、私有录像或录音。Mac 只做 ZIP 候选；DMG、发行者签名、公证、分发均是独立步骤，本入口不提供绕过或代替。

## Windows 免装运行库要求

标准 Windows ZIP 拒绝独立程序或相邻 `ebur128.dll` 对外部 VC++ 运行库的普通及延迟导入。暂存工具的诊断豁免只能列出前提，不能生成标准 ZIP。打包和下载端的离线验包分别重新检查这些二进制；仅改收据不能通过。建议以全新目录分别构建程序和 meter，使用 MSVC Release，且在首次 `project()` 前让 CMP0091 采用 NEW、`CMAKE_MSVC_RUNTIME_LIBRARY` 为 `MultiThreaded`。这项检查不代替干净系统实启动、签名或设备验证。

## 用法

先打印相对路径、大小、SHA-256、规范化权限、预期依赖和目标名称。收据与所有输出请存树外的独立新文件；非零退出时可能有空的 shell 重定向文件，不是有效收据。

```sh
python3 -B scripts/release/archive_candidate.py --target windows-x64 --component desktop \
  --stage local-stage/win-desktop --receipt records/win-desktop.json > records/archive-dry-run.json
```

由有权限的维护者在本机另行操作时，命令可加 `--write-zip-to local-candidates`。输出目录须已存在、是维护者控制的普通目录并位于暂存目录之外。文件名由工具固定为 `VoxGleam-<版本>-<目标>-<组件>.zip`，同名普通文件、符号链接或目录都不会被替换。请给独立重现比较预备两个空目录，勿覆盖旧候选。工具先在输出盘的私有临时目录写，关闭后重开逐项检查 ZIP 的顺序、属性、CRC 和 SHA-256，再通过不可覆盖的同盘硬链接创建最终名称。文件系统不支持安全创建时返回 `archive_exclusive_create_unavailable`，不使用可能覆盖现有文件的替代方案。

固定顺序是 ASCII 相对文件路径，时间使用 ZIP DOS 通用起点，所有内容为 ZIP32 不压缩，权限为 0644（Mac app 主程序 0755）。不从系统时区、用户名或输入文件修改时间生成附加字段，不带符号链接、不带目录记录及扩展属性。升版本或换资产的 ZIP 可以不同；同版本、同目标、同组件、同台账文件字节与同版本工具链应得到一致 ZIP SHA-256。收据自身的格式或空白仍会影响报告里的收据 SHA-256，不影响 ZIP 文件字节。

归档 SHA-256 用于比较内容，不能证明发布者或签名可信。默认 dry-run 没有归档摘要；显式本地保存后出的 SHA-256 仍只证明这份候选。macOS bundle 局部签名记录不能证明已签或公证；本入口不删除或修补二进制签名。候选始终 `distribution: blocked`。

## 集中验收（本增量未执行）

1. 先用各平台冻结夹具验证仅 dry-run 时磁盘无改动，默认不会有 ZIP。真实受批准的 Windows x64 GUI/CLI 两套和 Mac 27 arm64 direct-link 各用独立收据，核对清单没有交叉混入或遗漏。
2. 相同冻结夹具分别另存到两个新目录，核对 ZIP 字节、完整 SHA-256、每个成员的相对名/内容/属性完全一致。确保切换源文件 mtime 不改变结果。用目标平台保留权限的系统解包方式解到一次性目录，复用相应的 stage verify 比对收据，Mac 主程序的执行位应自动保留。解包后不等于可公测；原生启动、meter 加载与导出另验。
3. 负例：已存在的 ZIP/符号链接/目录、输出进入输入树、篡改或过期收据、错平台和组件、漏文件/增加未知文件、准备中变更内容、无法独占创建的存储、越权路径/链接。确认拒绝时旧资产不变，没有未经检查的同名最终 ZIP。中断遗留的私有临时目录不是候选，不能发布。
