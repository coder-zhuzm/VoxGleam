# Mac 时间线试听：本机构建

这个入口只生成 **VoxGleam Timeline Audition Preview**。它不是普通客户端，也不是录音试装版；不要用旧的 Rack Capture Test 脚本替代。无需响度库、开发者证书或麦克风权限。

在包含本脚本的仓库根目录执行。第一条只检查，不下载、不创建构建目录；第二条需要联网，会在指定的**已有父目录**下新建独立目录。不要用 sudo。

```bash
bash ops-review/mac-timeline-audition-local-build/build.sh --check
bash ops-review/mac-timeline-audition-local-build/build.sh --build-only "$HOME"
```

需要 macOS 27.x、Apple Silicon 原生终端、已选择且配置完毕的完整 Xcode 27.x（macOS 27 SDK）、CMake ≥ 3.24 和 Ninja。脚本不会安装工具。若装有多个 Xcode，可用 `DEVELOPER_DIR` 指定对应版本，无需修改系统设置。

**构建什么：** 从官方仓库下载 [VoxGleam 固定验收版](https://github.com/coder-zhuzm/VoxGleam/commit/915000fb554275b1afeb6e9eb54b8e4fcf9d9a1c) 和 [JUCE 8.0.8](https://github.com/juce-framework/JUCE/commit/d6181bde38d858c283c3b7bf699ce6340c050b5d)，逐一核对提交，只构建独立 Release 试听目标。固定版本不是滚动的最新 main；不读取当前仓库的未提交改动。中途失败保留本次目录，不覆盖旧包。

**成功标志：** 最后给出本次 `.app` 的完整路径。脚本从实际产物核对应用标识、可执行文件名、单一 arm64 架构和无麦克风用途声明。不会启动应用、访问音频设备、安装、调用签名工具或公证。Apple 工具链可能给本机二进制附带临时签名；构建结果不是签名分发包，不需要修改系统安全设置。

**下一步才是实听：** 使用已登记的干湿双轨工程，自行打开上述试听应用，选择输出与选区，确认输出并准备；只有按「播放」才应出声。构建成功不代表已验证扬声器、耳机、窗口隐藏时停止或设备拔插。[试听应用的设备范围与操作边界](../../tests/desktop/timeline_audition_preview_mount_plan.md)
