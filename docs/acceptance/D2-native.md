# D2 Linux 原生窗口验收

验证对象：JUCE 8.0.8 Release 的实际 Linux x86-64 VoxGleam 原生桌面窗口，隔离 Xvfb，合成干声，无用户素材、无麦克风、不启动 WebView。窗体 1150×700，具备紧凑的波形、诊断和固定传输。

- 真实 GUI 生成四条匿名轨、同位置切换并点击「无偏好」，原合成 WAV SHA 不变；无偏好不能导出选中版本。
- 真窗口选择 B 后切换到 A 试听，再点击「导出所选」，导出仍为已记录的 B 并生成选区 WAV。正式版本弹出文件夹选择；GUI 测试用独立的预批准临时目录，**并未测试系统文件夹选择器的交互**。
- 独立 FFmpeg 对四条合成轨计量：均约 −20.5 LUFS（向 0.1 舍入），最大真峰约 −9.5 dBTP。导出回归验证所选：固定一条实际处理的 natural 版本后继续试听别的版本，最终仍导出 natural，真峰 −7.09 dBTP，原文件不变。另一项独立真实 GUI 测试导入 180 秒，从 103.235 秒选出 30 秒，选定 clear 并导出；与同范围同参数 CLI 比较会话逐字节一致，FFmpeg 复核导出约 −6.4 dBTP、源文件 SHA 不变。
- 在 Linux 云端不打开实际音频设备。播放器的样本级对齐、切换、循环和输入保护单独自动测。Windows WASAPI 路径及真实设备有待验证；窗口内当前会话可继续操作，关闭后重新打开桌面项目的自动恢复未实现。Studio One/R2 无本轮真机结论。
- Windows 原生清洁验证脚本已准备；当前没有执行，也不自动触发私有仓库计费。禁止借 MinGW 交叉编译或 Wine 冒充 Windows GUI 运行。

复现：构建时打开 `VOXGLEAM_BUILD_DESKTOP` 与 `VOXGLEAM_ENABLE_DESKTOP_SMOKE`，在隔离 Xvfb（本机测试提供的 X11 DISPLAY）、XTest 库和 FFmpeg 环境运行 `tests/desktop/xvfb_smoke.py`。按脚本参数传实际 GUI 二进制、标准库生成的合成 WAV 和新的输出目录；正式产品构建应关闭 smoke 选项。

工件证据：本轮 Linux 验证二进制 SHA‑256 `1241d488a5ec136d25a1d5a2ada2559f1e1b1e9e04a3dd81efa1a59c8ef2b7ca`；不同构建环境不保证二进制可复现。
