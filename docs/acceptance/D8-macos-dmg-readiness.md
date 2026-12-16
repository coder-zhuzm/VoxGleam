# D8 · macOS DMG 布局就绪报告

这是只读的布局报告，不是 DMG 构建或公测。只接受 [现有 Mac direct-link 预检](D8-macos-bundled-meter.md) 的桌面收据及同一份冻结的暂存树；在有真实执行位的 POSIX 文件系统上核对。传入独立记录的收据 SHA-256，不把对陌生收据临时计算的哈希当可信来源。

```sh
python3 -B scripts/release/dmg_readiness.py --stage stage/mac-desktop \
  --receipt records/mac-desktop.json --expected-receipt-sha256 "$RECEIPT_SHA256"
```

报告重新核对现有收据，列出未来镜像内部的相对路径、文件摘要、独立文档及准确的 VoxGleam.app 预备布局。输入必须是单一普通 macOS arm64 app 与直接绑定在 Frameworks 内的 meter，并匹配版本、交付文档、实际执行位和签名状态未被假定的静态收据。不放入 Applications 别名、多余组件、工具或视频录音。只打印 JSON，不运行 shell 或本地 SDK 命令、不改系统设置、不读取设备、不访问网络、不创建或挂载镜像。

静态布局正确不会开通任何发布状态。原生运行、meter 加载、签名信任链、公证、最终镜像构建检验及明确的人工发布批准均属独立闸门，永远标为未验证或未授权。现有收据对应内部候选，不可重用为签过后的新字节、镜像或最终发布证据。

集中验收先用不可运行的 arm64 Mach-O 样本验证只读清单、锚点拒绝、冒充签名及错误架构；随后在有授权的真实 Mac 上对新编译且尚未发布的暂存树只读核对，确认输出只指向该候选。此增量没运行这些验收，也没建或挂载 DMG。
