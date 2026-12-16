# D3a · Windows x64 桌面工作台构建验证

和 [Studio One 6 / Routist R2 验证](../windows-smoke.zh-CN.md) 分开。运行器只接触合成 WAV，不安装驱动、不打开麦克风、不上传可执行文件。

## 验证范围

| 检查 | 要求 |
| --- | --- |
| 构建 | MSVC 2022 x64 原生桌面和 CLI；JUCE 8.0.8 与 libebur128 1.2.6 均核 SHA |
| CPU 路径 | CTest 全部执行；CLI 生成 2–4 个候选，响度差 ≤0.5 LU、真峰值 ≤−1 dBTP，源 WAV 的 SHA-256 不变 |
| 窗口启动 | 原生窗口可创建、标题可见、能正常退出；此项不等价于完整的 Windows GUI A/B、文件对话框或声卡 |
| 用户环境 | 只在隔离测试机验证真实输出设备、设备拔插、其他程序占用、录音与监听。测试机有 Studio One 6/R2 时再走 D3b |

## 尝试记录

- [首次原生构建](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49747368795)：JUCE 源码和构建依赖就绪，CLI 链接；桌面编译因 Windows 宽字符路径接口和 Win32 / JUCE 的 `Rectangle` 名称冲突失败。没有进入 CTest 或启动窗口。
- [修复后复测](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49747775632)：改用 JUCE 返回的宽字符指针直接构造 Windows 路径，限定 `juce::Rectangle`。Windows-2022 / MSVC x64 验证通过：原生桌面与 CLI 链接；CTest 7/7；CLI 合成 WAV 生成四条等响轨，源文件 SHA-256 不变；桌面窗口可打开并正常退出。CI 未上传程序。
- Linux 对同一修复重新编译：CTest 7/7；隔离 Xvfb 原生窗口再次验证工程保存、9 秒选区重开、11 类异常拒绝。

## 工程重开专项

[Windows 原生应用专项复测](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49750378028)：12 秒合成 WAV，中文相对文件名；保存、打开并精确恢复 9 秒选区。旧偏好只显示，不恢复输出设备或试听；拒绝覆盖，原 WAV 的 SHA-256 不变。11 类非法输入全部拒绝，包括符号链接和源文件版本改变。第一次专项的旧偏好夹具因 Windows 文本模式改写 LF 为 CRLF 被正确拒绝；改为按字节写，复测全绿。Linux 同一测试也通过。

运行方式：给 `scripts/windows-desktop-cleanroom.ps1` 添加 `-ProjectSmoke`，只在可交互测试环境使用。构建启用测试入口，**不要分发此测试构建**。脚本直接调用原生程序的工程处理入口，不自动点击系统文件选择器，也不验证音频输出。

**未通过的发布门槛仍待验证：** Windows 窗口内完整 GUI 流程、本机文件选择器、声卡及掉线/占用、Studio One 6/VST3/R2 实机监听。
