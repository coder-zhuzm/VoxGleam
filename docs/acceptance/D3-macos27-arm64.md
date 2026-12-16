# macOS 27 / Apple Silicon · 原生客户端验证

首轮验证在 macOS 27.0.1 上发现 libc++ 的文件时间计数为 128 位，不能直接送入标准流。修改为完整十进制编码、不截断，并复用到报告与工程文件；Linux/Windows 原先的十进制字节和版本判定保持一致。仍不承诺跨操作系统移动工程后原始文件的版本令牌相同。

[原生 Apple Silicon CI](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49757174196) 使用 GitHub 标准 xcode-27 runner；实际核验 macOS 27.0.1、Xcode 27、arm64 架构。桌面 .app 与 CLI 均编译为 arm64。CTest 11/11；测试入口驱动的真实原生 App 保存并重开中文文件名工程，精确恢复 9 秒选区，旧偏好不自动播放；拒绝覆盖和 11 类异常，原始合成 WAV 未改。

## 尚未验收

- 这轮是 D3 分析工作台；D4 机架界面还需当前主分支的 Mac 回归。
- 未验证原生文件选择器、Core Audio 播放/麦克风、不保证任何真实声卡或 Studio One 兼容。
- 未验证 AU、Mac VST3、安装、签名、公证、升级或 Intel Mac/较旧 macOS。没有上传应用工件。
