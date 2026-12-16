# D8 · 三端发布兼容性清单

这是只读审查，覆盖 Windows x64 桌面、Windows x64 CLI、macOS 27 arm64 桌面。不会创建包、写收据、启动程序或连接网络，只向 stdout 打印 JSON。保留三套不同目录和独立留存的 SHA-256；macOS 执行位要求工具运行在 POSIX 环境，Linux 上核对不等于 macOS 原生运行。与候选构建对应的源码仓是版本和依赖声明基线。

```sh
python3 -B scripts/release/compatibility_manifest.py \
  --win-desktop "$WIN_DESKTOP_STAGE" "$WIN_DESKTOP_RECEIPT" "$WIN_DESKTOP_RECEIPT_SHA256" \
  --win-cli "$WIN_CLI_STAGE" "$WIN_CLI_RECEIPT" "$WIN_CLI_RECEIPT_SHA256" \
  --mac-desktop "$MAC_STAGE" "$MAC_RECEIPT" "$MAC_RECEIPT_SHA256"
```

收据必须与冻结目录外独立留存的摘要一致。重新运行现有平台静态预检，逐项列相对路径、摘要和依赖；三个候选必须出自同版本和同一源提交声明，且使用相同的构建依赖声明。Windows 桌面及 CLI 必须带完全相同的 meter DLL 字节。拒绝交错暂存目录、重复证据路径、把收据放进暂存树、错误组件和未列明证据。从收据读取数据，不解读里面的路径为额外输入。

## 可选 ZIP 证据

每个 profile 可添加零到两条既有 [归档报告](D8-reproducible-archive.md) 与归档文件。每条均提供明确的路径和此前审查过的摘要；不要现场给未知文件计算摘要并当成信任。两次提供的 ZIP 和报告要分别来自不同路径，不能把同一路径重复记为证据。

```sh
# 追加到上面的命令；profile 仅 win-desktop、win-cli、mac-desktop。
--zip-evidence win-desktop "$ZIP_A" "$ZIP_A_SHA256" "$ZIP_A_RECEIPT" "$ZIP_A_RECEIPT_SHA256"
--zip-evidence win-desktop "$ZIP_B" "$ZIP_B_SHA256" "$ZIP_B_RECEIPT" "$ZIP_B_RECEIPT_SHA256"
```

工具不提取 ZIP，只只读重验确切名称、报告、受支持的 ZIP32 结构、逐成员权限和摘要以及完整归档 SHA-256。状态分别表示没有 ZIP 证据、只有一份已核对、两份已核对且摘要相同、或两份已核对但字节不同。两份文件哈希相同不证明是独立重建，也不证明 SDK、签名或发布者；独立构建来源另记。任何不符合暂存树的 ZIP、归档或报告均拒绝。

Mac 另附 [DMG 布局报告](D8-macos-dmg-readiness.md)，**不把 ZIP 结果当成 DMG 结果**。兼容性声明、原生加载、Windows/Mac 发布者签名、Mac 公证及人工批准各自保留未验证或未授权状态；Windows 不误要求 Mac 公证。收据不被授权为签名证明，实际镜像创建/挂载和发行不在本入口范围。所有输出始终阻断分发。

集中验收使用不可运行的 PE/Mach-O 夹具：完整三端、不写磁盘、单份/成对 ZIP、暂存收据和归档篡改、假签名、不同提交及交错路径。随后以已批准的真实暂存件和预先验证的收据只读对比。源码增量未运行验收，也未产生实际发布物。
