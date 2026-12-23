# VoxGleam · 声择

VoxGleam 是本地人声工作台。用同一段干声等响比较原声和处理版本，听完再决定是否导出。原录音不覆盖，不上传。

想把声卡或 Studio One 的声音发给另一位听众？[VoxGleam Link 双人远程调音室](apps/link/README.md) 可独立运行，用浏览器邀请对方实时监听、对比调音前后的录音。桌面端无需启动此服务。

## 能做什么

- **选段**：打开或拖入本地 44.1／48 kHz WAV；立体声手动选边，波形选区最多 3 分钟。
- **等响盲听**：比较原声与 EQ、压缩、去齿候选。先选偏好，再看处理；也可以选「无偏好」。
- **导出并保存工程**：选定才另存处理后的 WAV 和适用预设；重开本地工程可恢复选区，不自动播放。
- **审阅本地建议**：另做同选区的原声／草稿 A/B，不替换已有盲听或导出；确认后的参数可另存为独立 JSON。

## 开始使用

1. 按[桌面指南](docs/desktop.zh-CN.md)和[构建手册](docs/developer-guide.zh-CN.md)准备 C++20、CMake、固定版本的 JUCE 与 libebur128，从源码构建 `VoxGleamDesktop`。Windows x64 和 macOS 27 Apple Silicon 有原生构建记录；目前没有公开安装包。
2. 打开构建后的工作台，导入一段 WAV，在波形中选段并点「分析与盲听」。找不到更好的版本，选「无偏好」即可。

## 架构与边界

C++20 共用内核放在 `core/`，负责 WAV、分析和渲染；JUCE 原生桌面与命令行共用这条离线处理链路。VST3 单独构建，不是桌面前置条件。产品介绍由独立的静态站点提供，不是应用界面。[架构说明](docs/architecture.md) · [产品官网](https://coder-zhuzm.github.io/VoxGleam/)

## 文档

[开发状态与验证证据](docs/development-status.md) · [后续真机验收单](docs/acceptance/launch-checklist.zh-CN.md) · [浏览器本地试听](docs/local-audition.md)

## 许可

VoxGleam 自有源码和配套文档采用 [MIT 许可证](LICENSE)。第三方依赖及素材遵循各自条款，见[第三方依赖与许可](docs/third-party.md)。这不代表桌面安装包或预编译插件已获准公开分发。
