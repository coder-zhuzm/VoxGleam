# VoxGleam · 声择验收交接

## Mac 首次试装（约 5 分钟）

适用：macOS 27、Apple Silicon，内部 ZIP 冻结于 [`ec56bf7`](https://github.com/coder-zhuzm/VoxGleam/commit/ec56bf720aa6304f474286b54cef6cde38709f45)。[原生构建及解包复验](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49873719985/job/153707807428)已通过，未做 Developer ID 签名、公证或用户 Mac 启动验证。这不是公开安装包。

1. 解压并双击 `VoxGleam.app`。系统拦截就停止，记录提示，不改安全设置。
2. 在「分析」页打开附带的 12 秒合成 WAV，保留默认全段。把「输出位置」设为一个空文件夹，点「分析与盲听」。
3. 此包没有应用内播放，也没有「定位试听目录」。在 Finder 手动进入刚选的输出位置，打开新建的 `VoxGleam-…` 子目录，只用系统播放器打开 `A.wav`、`B.wav` 等，选定前不要查看同目录的 `reveal.json`。回到应用选对应字母，点「选择并揭晓」→「导出所选」，确认新导出目录有 `selected.wav`，原 WAV 未变。选「无偏好」则不应生成所选导出。
4. 导出后再拖出一个非默认选区，记下起止时间（改变选区会清除当前盲听）。把 `.vgproject` 保存到源 WAV 所在目录。等到界面显示保存成功，按 `⌘Q` 完全退出，再重新启动应用，从空白工作台点「打开工程」。确认源 WAV 和选区恢复，没有自动播放。不要在同一窗口立刻重开刚保存的工程，那只会提示已打开，不验证恢复。不需要接声卡或打开 Studio One。

较新的[主分支构建](https://github.com/coder-zhuzm/VoxGleam/commit/5ef33f13700d64d6fbb04d8e20666a92a232afaf)才有「定位试听目录」。它只在 Finder 定位匿名 WAV 的目录，不会打开或播放音频。

## 开发验证记录（非本次试装范围）

以下包含早期基线 [`ac7c5a8`](https://github.com/coder-zhuzm/VoxGleam/commit/ac7c5a8a3f79b9eb76bb1d05d978e851d5c5d978)和[规划验证](https://app.notion.com/p/43827a782ef681f08d92d7d11d590a63)中的记录，不代表功能均在 ZIP 内。实时录音、伴奏实播、Routist R2、OBS 和 Studio One 6 有对应构建、设备及明确授权才另验。

### 既有能力与开发证据

| 范围 | 已有能力与证据 | 未放行／开发中 |
| --- | --- | --- |
| 产品：选段、盲听、导出 | 可打开或拖入本地 44.1／48 kHz WAV，立体声明确选边，干声选区最多 180 秒（另录环境声最多 30 秒），等响匿名比较、选定或无偏好。选定才另存 WAV／适用预设，源文件不覆盖、不上传。[桌面指南](../desktop.zh-CN.md) | 原生工作台回归有合成输入证据；目标机实际听音与真人偏好未验。不开麦，也不做换声、修音或分离。 |
| 工程与界面 | 分析工程恢复原相对路径、选区；旧偏好仅作说明，不自动播放或打开设备。分析与机架往返保留选区。[工程验收](D2-project.md) | 同一工作台内重开 .vgproject、保留选区及未保存保护已有自动化证据；实际按钮、系统级单实例唤醒和机架场景恢复不在此验收范围。 |
| D4：设备、调音 | WASAPI／Core Audio 只读枚举和实验入口有原生编译证据；端点与格式门槛、忙／掉线、表头和处理图有合成证据。四段 EQ 可拖节点或输入 Hz／dB／Q，保存的是停止态场景草稿，Linux JUCE 离屏实测。[机架基础](rack-foundations.md) · [四段 EQ](D4-four-band-eq.md) | 真实输入、监听、推子和效果在设备上的实际行为、30 分钟稳定性和延迟待验；ASIO 仍为选配项，未放行。 |
| D5：伴奏、场景 | WAV、AIFF 可本地预览；AIFF 有双端合成文件原生解码，FLAC 仅可选构建且已有 Linux 证据。伴奏循环、定位、重采样、闪避有软件证据；场景、槽位、备份恢复与录推锁有本地实现或回归。[伴奏验收](D4-backing-intake.md) · [机架基础](rack-foundations.md) | 波形不等于实播；MP3 尚无此入口证据。真实路由下的播放、闪避及场景恢复待验。 |
| D5：VST3 宿主 | 隔离停机宿主实际加载本次构建的本家 VST3，检验处理、状态及人工延迟对齐；扫描有独立工人和合成故障证据。[Windows 本家宿主](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49807830058/job/153456599820) · [Mac 本家宿主](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49802494291/job/153438029945) | 第三方四槽、插件原生窗、热切换、真实 PDC 与 DAW 尚未验收；独立扫描不等于运行时崩溃隔离。 |
| D6：录音、双路 | 监听／推流隔离、关闭耳返不影响另一路、PCM24 同步分轨、异钟、掉线和 44.1↔48 kHz 转换均有合成证据。转换只动外部输出副本，RAW／Dry／Wet／Mix 原采样率字节保留。普通真实路由仍拒绝异率。[合批证据](rack-foundations.md) | 实际话筒、双路监听、虚拟线、OBS、真实漂移和持续录制未验。真机验收时，RAW 必须是处理前的物理麦克风单声道，不能由对齐 Dry、伴奏或推流回路接管。 |
| D6：中断恢复 | 维护者 CLI 默认不启用；仅对有检查点且 writer 已确认停止的选定目录，先只读核验，再另存统一 PCM24 前缀，标为部分恢复。[恢复工具](D6-interrupted-recording-recovery.md) | **D6 面向操作者的离线恢复引导正在验收**。不能恢复无检查点旧录音、进行中的 take 或保证断电恢复；不覆盖原件。 |
| D7：本地建议 | 五秒试音特征、粘贴差异、明确应用／撤回、等响 A/B 有离线证据；确认后可「另存参数」为新 v1 JSON，仅白名单参数，不含音频、来源或输出增益，不覆盖、不自动应用。[另存参数](../verification/D7-save-accepted-offline-draft.md) | Windows／Mac 此增量只编译桌面和 JUCE 测试窗、实跑文件核心；交互证据来自 Linux。stdio MCP／loopback 的编译或合成验证不等于真实监听、令牌发放或工程写入；外部模型独立授权。 |
| D8：平台与发布 | Windows x64、macOS 27 Apple Silicon 原生工作台有 CI 证据。Mac 可选 M4A／ADTS AAC-LC 实际解码合成音频，仅波形；AUv2 只构建／元数据。候选清单、ZIP 比对、DMG 只读布局和临时仓回滚均有软件验证。[Mac AAC](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49800124073/job/153429790635) · [发布清单](D8-release-compatibility-manifest.md) | 没有对外安装包、DMG、签名、公证或自动更新放行；自有源码与配套文档采用 [MIT](../../LICENSE)，不替代[依赖许可与分发核验](../third-party.md)。Mac Intel ／更早系统后排；Windows Server 2022 CI 不代表 Win10／11 桌面兼容。 |

## 后续真机准备（不属于本次 Mac 首验）

用**隔离工程和新目录**、本地合成信号或获授权的录音，记录提交、实际 OS 小版本、CPU 架构、声卡和驱动。Windows 10 x64 和 Windows 11 x64 分别记录；Mac 用 macOS 27 Apple Silicon，不能以 Rosetta 或 Intel 样本替代。Routist R2 选物理麦克风输入，戴耳机低音量，先辨清并关闭硬件直通。仅在已授权的设备、现有权限、已独立授权的虚拟线和单独测试 OBS 场景上验。没有权限、设备或对应构建，记 **阻塞**，不临时安装驱动或改系统默认音频。

| 真机项 | 通过 | 失败就停止 |
| --- | --- | --- |
| 两端离线工作台 | 用系统选择器打开合成 WAV，选区 → 匿名试听 → 另存 → 工程重开；原 WAV 哈希不变，无偏好不生成所选导出。 | 自动播放、重开改变源文件／声道／选区、旧偏好可误导出。 |
| R2 路由与耳返 | 精确选设备、物理通道，连接后仍静音，另点确认才耳返。分别记录 44.1／48 kHz 与 128／256 帧驱动支持；对支持组合留 30 分钟和实测延迟。Stop、拔线、Studio One 占用、切页及退出后可核对静音；重新建立路由要有旧路由关闭并排空回执，再明确重试。 | 不支持的组合记阻塞；任一自动抢设备、换默认输出、旧包回放、未确认就收音／耳返，或关闭回执不明仍可再开，立即停。 |
| RAW、同步四轨、虚拟线／OBS | 单独确认录音和推流，以两种已知信号区分监听与推流。RAW 必须来自物理麦克风、是处理前单声道；改耳返、重连虚拟线和软件采样率副本不得更改 RAW。脉冲核对 RAW 时间基准及 Dry／Wet／Mix 对齐；掉线只中止相关路、重接不自动送音，短写／掉帧不可伪装成完整 take。 | RAW 出现伴奏、两路串音、错配输出仍发声、恢复覆盖来源，或未停 writer 仍尝试接管／恢复。 |
| Studio One 6 | 只用授权本家 x64／arm64 VST3 与隔离工程；记录准确版本、绿 Z 开／关、旁通、双实例保存重开、30 分钟与实测往返延迟。监听变化与原始干声分开核对。 | 插件路径或版本不符、误处理录制 RAW、爆音掉音、状态串实例。第三方插件、AUv2 安装或注册另批批准。 |
| 分发 | 经批准后才在干净 Win10／11 和 Mac 27 arm64 查依赖、启动和导出；Mac 核实 bundle 内 meter 实际加载。核对[项目／依赖许可](../third-party.md)、实际发布者签名、Mac 公证、最终包摘要和明确发布批准。更新还要有可恢复备份、停录停推／排空证据及再次确认。 | 缺任一独立证据就保持阻塞。SHA-256 不是签名。不得为验收关闭 SmartScreen／Gatekeeper、支付、签名、安装驱动或发布。 |

记录格式：`通过 / 失败 / 阻塞 + 提交 + 实际 OS/驱动 + 设备/通道 + 采样率/帧长 + 简短日志`。不附私人录音或凭据。细节见 [声卡验收表](audio-lab-handoff.md) 和 [Studio One/R2 实机单](../windows-smoke.zh-CN.md)。

## 可追溯的原生验证

- §33： [Mac 27 arm64 合批 51/51](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49823457276/job/153511924516)；[Windows Server 2022 合批 49/50](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49826799031/job/153523868989) 后，[恢复项目定向复测 1/1](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49831954121/job/153542037431)。Windows 恢复内部 5 项过，符号链接项因权限跳过。不能写成修后完整 Windows 合批全绿。
- §34： [Mac 27 arm64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49840728341/job/153573329217) 与 [Windows Server 2022 x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49840728341/job/153573329949) 的建议参数文件核心各 1/1；不算双端 GUI 点选、真实输入／监听或分发验收。
