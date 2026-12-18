# VoxGleam 开发状态与验证证据

核对基线：[main `d144aef7`，2026-12-16 UTC](https://github.com/coder-zhuzm/VoxGleam/commit/d144aef7dd76bf5ad84e56664fb5972367827bbc)。这是开发与验收记录，不是发布公告。这里只把设备 SDK 编译、合成回归、原生文件操作和真实设备载入按原证据分别列出。项目尚无公开安装包。

## 2026-12-17 · 当前可选客户端与验收边界

- 核对源码基线：[`729048f`](https://github.com/coder-zhuzm/VoxGleam/commit/729048f36c8c6b4b2c3862e101da80090ff1f91a)。普通客户端仍不自动开启麦克风、监听或推流；下述可选构建不等于公开安装包。
- **Mac 27 / Apple Silicon：**独立录音版及「经典机架＋录音」合体版均为默认关闭的可选构建，有各自的应用身份。合体版可在一个应用内做分析试听和本地单轨干声录制，不是实时机架耳返。已验证编辑未保存时阻止切页、退出等待读线程和音频释放分别确认、不会在权限回执后自动开录。[合体原生空闲开窗与退出](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49978239715) · [本机构建验证](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49979047200) · [可选构建说明](https://github.com/coder-zhuzm/VoxGleam/blob/1c0ca67441eef7e6d4dac86d38f3e46c081c38bc/ops-review/mac-rack-capture-test/README.zh-CN.md)。未用真实扬声器、麦克风或耳麦验证。
- **Mac 合体试听候选：**[macOS 27.0.1 Apple Silicon Release](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50195995295/job/154805061839)将录音、录后诊断和分析页输出编进同一可选应用；核对 arm64、合体版应用 ID 和麦克风用途声明，合成对齐试听 1/1。没有启动合体窗口、点选 A–D 或连接麦克风、扬声器和耳机，本批无安装包。
- **Windows x64：**可选设备页可显式检查同一应用的系统麦克风状态，只读、不请求权限、不猜默认设备。[MSVC 构建及合成状态](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49978087443)。单通道 PCM24 WAV 在 [原生 Windows 模拟录音](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49978335649) 写盘验证。另有 [同一已授权客户端的只读录前格式检查](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49978859856) 和 [预审、录音分开的新旧交接测试](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49979690319)。Windows 真实系统授权、设备格式以及应用录音路径仍未验，不可凭状态文字放行。
- **离线选择与试听：**最多选择 180 秒干声；选框变动及播放位置按样本验证。Mac 合成播放链确认 A/B/C/D 切换确实切到不同 PCM，浏览器快速切换保留位置与暂停状态。Linux 以源码 `89062ca` 运行核心 **57/57**、匿名试听页 **11/11**；合成样本不代表真实设备与听感。
- **录音边界，源码 `2364daa`：**原采样率 WAV 保留 8/16/24/32 kHz，与普通 `raw.wav` 分开；[双端合成 writer 各 4/4](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49981258030)。Mac [SDK 链接及模式／时钟模拟](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49983754462/job/154070796533)与[私有本机目录不覆盖保存 4/4](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49983961641/job/154071491485)是独立候选，尚未挂载到试装版、真实耳麦或文件选择器。Windows [同一输入复核 MSVC 纯模拟 1/1](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49983961641/job/154071490934)拒绝过期授权、同名替代或不同请求；[真实系统授权](acceptance/D6-windows-recording-permission-gate.zh-CN.md)未取得，仍不启用正式录音。
- **Mac 合体试装源码：**最新成功保存的录音旁可手动点「复制录音路径」。新录音、保存失败或离开后清除旧回执，不会自动导入或播放。[macOS 27 Apple Silicon 构建](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49988939634/job/154087629634)通过；Linux 的隔离 JUCE 窗口实测中文与空格路径、无点击不改剪贴板及旧回执清除，独立录音版亦回归。已交本机构建仍固定到原提交，不为此单独更新。

- **Windows 输入列表失效：**[Windows Server 2022 和 Ubuntu Release](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50203554839)均通过合成回归：拔出设备拒绝旧选项，未选设备离开不切走已选设备。未申请操作系统权限、打开真实设备或接通正式客户端录音。

- **Mac 应用内试听：**聚焦匿名 A–D 按钮时可用左右键切换可用试听轨，不调用播放或揭晓、不重置播放头。[Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50203539953/job/154830406635)通过合体候选构建与工作台按键路由用例；未操作物理键盘或用音频设备实听，未打包。

- **Windows 试听输出防误选：**[MSVC x64 Release 桌面构建和合成回归](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50203610815/job/154830644599)通过。重名有歧义、扫描结果变化或可能误开输入时拒绝启动，不改用默认设备。未用实际耳机、扬声器或拔插验收。

- **Windows 输入后台刷新接缝：**[Windows Server 2022 与 Ubuntu Release](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50204396162)通过。仅供可选的格式预审流程；专用单槽 Windows 线程池返回的数据须匹配当前请求，取消或离页后丢弃。Windows SDK 已编译链接，未接桌面控件、实际设备、权限或录音。

- **Mac A–D 按钮到音频样本：**[Apple Silicon 工作台夹具](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50204094250/job/154832231619)逐个调用四个按钮，合成输出的 PCM 确实切换，游标不重置，暂停保持静音；设备掉线不回退。这里不等于真实扬声器／耳机听感，未打包。

- **Mac 合体试装本机构建：**[固定源码与 SHA-256 下载说明](../ops-review/mac-snapshot-local-build/README.zh-CN.md)已备妥，[同一脚本](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50204790192/job/154834504554)在 macOS 27.0.1 Apple Silicon 生成带内置响度库与本机签名封印的 arm64 应用。未开窗、接设备、录放或公证；不是公开安装包。

- **Windows 录音输入预览：**可选设备页显式刷新才显示麦克风接口，同名按行区分，取消／离页拒绝旧结果。[Windows 和 Linux 实窗](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50205908402)通过合成数据回归，Windows 可选客户端也完成原生链接。默认关闭；不请求授权、不开流、无新包，未验证真实硬件。

- **Windows 明示授权开发候选：**[Windows 与 Linux](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50207197300)各通过 15 项合成用例，Windows 还编译对应 SDK 对象；模拟当前点击、同一权限对象及撤销／晚回调。候选独立，未接 Workbench、Broker、真实授权或录音。

- **Windows 同进程授权试验入口：**[Windows Server 2022 原生验证](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50216055403/job/154871931987)确认专用 `VoxGleam.exe` 链入 WinRT 适配器，模拟页面测试验证只有当前显式点击才可请求、旧点击失效、同对象复查、撤销和关闭。默认关闭，CI 未启动该 EXE 的真实请求，不接录音和设备、不发包。见[开发配置与验证边界](acceptance/D6-windows-mic-consent-host.zh-CN.md)。

- **Mac 试听设备切换：**[Apple Silicon 工作台回归](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50225542421/job/154903055853)先复现选择后立即播放被迟到通知断开，再验证修复及可选 AUHAL 应用链接。未改变手动断开与无默认回退的要求；未以实体耳机或扬声器试听。

- **Windows 确切输入行与授权试验：**独立配置从 WinRT 列表显式选择麦克风，同名设备、换回原行或刷新后旧点击不触发授权。[Windows Server 2022 x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50225524964/job/154902998834)验证同一 EXE 链接与假端口实窗。不开真实系统授权、不接设备录音，不改变普通版和之前冻结的试验说明。

- **分析页撤销选区：**「撤销选区」恢复同一文件和声道的上一个精确起止帧，不恢复旧试听、不会改写原 WAV。[macOS 27 Apple Silicon 原生工作台](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50236899541/job/154939938268)对照旧版后，以合成双声道 WAV 验证拖动松手和按钮撤销。[Windows Server 2022 x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50237630434/job/154942318073)标准 EXE 构建及同一合成控件回归通过；没有启动正式 EXE、连接设备或发安装包。

### Windows 便携 ZIP 与麦克风许可夹具

- Windows 常规 ZIP 的打包和下载验包都核查程序与计量 DLL 的普通及延迟导入；诊断暂存可报告外部 VC++ 依赖，但不能因此生成常规 ZIP。原运行库版的两份真实二进制被拦；已交付的静态 VC++ 版两份二进制通过重新暂存、只在本地生成常规 ZIP、解包前重扫。未重新打包发布或修改已交付版本。[维护流程](acceptance/D8-reproducible-archive.md)
- [Windows Server 2022 合批](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50003985931/job/154136814255)：SDK 类型检查编译，授权协调器合成用例 8/8；打包回归 43 项通过、23 项因 POSIX 权限或链接条件跳过。Linux 复跑打包回归 66/66。隔离权限夹具没有调用权限对话框、打开麦克风或接入客户端，不代表 Windows 10／11 录放已验。
- 本批另复测 44.1／48 kHz 的 180 秒干声边界、30 秒环境声边界及本地配套试听页 11/11，已同步验收清单。未更改官网、README 或现有客户端行为。

### Mac 单轨干声交接（隔离候选）

- [macOS 27.0.1 / Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50004843446/job/154139662236) 上通过只读快照 10 项、写入身份 8 项、写入到快照 2 项；Linux 对应测试也通过。44.1／48 kHz 原始 PCM24 输出与现有写入器逐字节一致，同名替换（即使内容相同）、过期、活动写入和部分改写不产生可导入快照。
- 两端仍是隔离夹具，不是现有普通录音写入器或工作台功能。现有客户端仍只提供「复制录音路径」，没有自动导入。正式「在分析中打开」还需要普通录音写入器提供同一文件身份，以及分析页从不可变源读取而不是按路径重开；真实设备、权限和界面切换留待单验。[夹具说明](../tests/mac_raw_producer_proof/README.md)

- [macOS 27 Apple Silicon 联测](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50005645147/job/154142371817)与 Linux 复测通过：10 秒合成录音由写入端交接为不可变内存源，移开原 WAV 路径并关闭原描述符之后，仍能从精确的 8 秒选区得到同一份样本和诊断。覆盖两采样率的 PCM24 读取一致性、取消、三个过期边界和同名替换；不接工作台、不生成报告或导出、不调用录音设备。当前还需要客户端接入后的未保存保护和权限／设备验收。

- [可选内存诊断入口](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50006049150/job/154143686913)通过 Apple Silicon 编译与运行，Linux 同批通过。入口要求同一音频摘要和精确选区，临时诊断最多 30 秒，超限拒绝、不截短；普通干声分析 180 秒限制不变。不创建报告、工程或导出，当前未接客户端，也不改变现有录音。落地时仍须在工作线程与界面提交两处确认同一操作、选区和取消状态。

### Mac 录音后诊断（默认关闭的合体试装）

- 仅「经典机架＋录音」可选构建，同时显式打开 `VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL` 才有入口。用原生选择器选定本机 APFS 私有目录（本人拥有、0700、无扩展 ACL、路径不经过符号链接），手动开录，主动停止并成功保存后，才可点「录音诊断 → 使用本次录音」。快照上限 180 秒，诊断选段最多 30 秒；超限不截短，也不影响普通保存。诊断不替换当前工程、重写原 WAV、自动导入或导出。
- [macOS 27.0.1／Apple Silicon 同提交四项验证](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50009966767)：完整合体应用原生编译链接及目录身份回归；真实 JUCE 窗口内的合成选段、诊断、关闭和过期回调；写入器、精确文件身份、PCM24 快照和分析联测。相同内容的同名文件替换仍被拒绝。另通过 Linux 目录身份回归。
- [补充原生联测](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50016976858)：实际录音写入器、桥接和诊断入口用合成输入走通，原文件同名同内容替换与失效回调均被拦截。完整试装应用独立开窗并正常退出。未打开麦克风、未调用 Finder 选择器。
- **待真机：**在真实 Finder 目录选择器、麦克风权限和实际输入设备下走完「录制 → 停止保存 → 选择片段 → 诊断 → 返回录音」，确认既有工程的未保存编辑和原始 WAV 均不变。上面的原生窗口和文件回归用的是合成输入，没有打开物理麦克风；本批不发布安装包。

下方保留此前各批证据，较早的“未接入”指该批状态。

## 已进入主线的里程碑（日期为 UTC）

| 日期／提交 | 已验证 | 不能据此认定 |
| --- | --- | --- |
| 2026-12-16 · [`07449b1`](https://github.com/coder-zhuzm/VoxGleam/commit/07449b1331c38c8721e0ffcc87d549f585da0c7d) | [原生桌面合批](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49784468059)覆盖 Windows x64 与 Mac Apple Silicon：用合成 WAV 核对中文相对路径工程重开、离线处理及静音机架往返。Linux 实际 Workbench 窗口验证离线建议、同选区等响 A/B、目录选择与取消；换源、改选区或关闭后不会接纳迟到结果，旧盲听与导出文件不变。[资源范围](acceptance/rack-foundations.md) | 不代表本机音频、真人听感或双端原生文件选择器已验证。 |
| 2026-12-16 · [`f83de77`](https://github.com/coder-zhuzm/VoxGleam/commit/f83de77ececc58f8b63c6fc8f5947067943b32b7) | 本地伴奏波形最长 5 分钟，支持 WAV／AIFF，取消或无效替换保留旧预览。WAV 有 Linux 选择器证据；AIFF 在 Windows、Mac、Linux 有合成文件回归；FLAC 仅可选构建并有 Linux 证据。[Mac 原生 AAC](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49800124073)实际解码合成 M4A／ADTS AAC-LC。 | 波形不等于伴奏实播。默认机架不开麦、不播放伴奏；录音和推流在路由未就绪时锁定。详见[伴奏验收](acceptance/D4-backing-intake.md)。 |
| 2026-12-16 · [`fb8f1bb`](https://github.com/coder-zhuzm/VoxGleam/commit/fb8f1bb3c4234926067e63d15a170c22aedab353)／[`3b559cf`](https://github.com/coder-zhuzm/VoxGleam/commit/3b559cf08c217110df90b323702b6480f1b1d46d) | 本家 VST3 在 Linux、[Mac](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49802494291/job/153438029945)和 [Windows](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49807830058/job/153456599820)获得离线载入、处理和对齐证据；Mac AUv2 仅构建和检查元数据。场景、录音／输出页已有接线；设备安全、场景状态、分轨、双母线及本地参数审阅有合成回归。 | 未关闭插件原生窗口、DAW 托管或第三方插件验收；未打开真实话筒或推流。 |
| 2026-12-16 · [`cfb4fd0`](https://github.com/coder-zhuzm/VoxGleam/commit/cfb4fd057d70ccdfcf4f4df45cb9b7120cc94eb1) | [四段 EQ](acceptance/D4-four-band-eq.md)实测 Linux JUCE 离屏控件，修改的是停止态草稿。[录音恢复](acceptance/D6-interrupted-recording-recovery.md)只可选地核验已停止目录的检查点并另存部分副本。合成长录验证断线、重新确认、原始 PCM24 不变；44.1↔48 kHz 转换只用在软件台架外部输出副本。 | 未测实时 EQ 热切换、设备听感、断电恢复、实机长录或 OBS。真实设备路径仍拒绝异率。 |
| 2026-12-16 · [`ac7c5a8`](https://github.com/coder-zhuzm/VoxGleam/commit/ac7c5a8a3f79b9eb76bb1d05d978e851d5c5d978) | 确认后的建议参数可另存为新的 v1 JSON。Linux 用实际 JUCE 窗口和应用内选择器验证键盘、取消、另存与来源变化拒绝；[Windows、Mac 定向 CI](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49840728341)编译工作台及夹具，文件核心各 1/1。 | Windows、Mac 这批未操作该界面。单独 JSON 不含音频、来源和输出增益，不自动应用；等响 A/B 不等于选择偏好或同意另存。 |

### 源音、盲听和建议 A/B 分开留证

- 匿名盲听是独立会话，先决定偏好再揭晓；没有偏好，不生成所选导出。所选 WAV 从原选区重渲染，不把试听响度补偿写入可复用预设。
- 本地建议的标注 A/B 用同一条源音、选区和所选声道；**A 是原声参考，B 是已确认草稿的处理版**。试听文件允许各自衰减，最终再检响度差和真峰值；这一对不参与原盲听，不写入原始 WAV，不产生可复用预设。[代码与阈值](../core/use_case/suggestion_draft.hpp#L117-L183) · [另存说明](verification/D7-save-accepted-offline-draft.md)。
- 云端回归用合成 WAV。离线选段、等响与真峰值可核验；不能据此宣称真人录音听感更好。维护问题优先用合成样本，附提交、系统、采样率和步骤，不提交私有录音、凭据或依赖源码。

### 实验入口和当前证据

- Windows／Mac 可选设备页默认关闭，仅到只读枚举／原生构建；Windows WASAPI 耳返实验仅编译链接，未启动。关闭、拔线、耳返、R2、虚拟线及 Studio One 按[声卡验收单](acceptance/audio-lab-handoff.md)独立测试。
- 四段 EQ、部分录音恢复及异率这批：[Mac 27 arm64 51/51](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49823457276)，Linux 51/51；[Windows Server 2022 原合批 49/50](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49826799031)，唯一失败的恢复项目修后[专项 1/1](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49831954121)。Windows 恢复内部 5 项通过、符号链接项因权限跳过；不是一次修后全量回归。Windows 10／11 桌面与实际驱动要单列；Mac Intel 和更早系统不在当前目标。
- [发布预检](acceptance/D8-release-compatibility-manifest.md)只核对候选 ZIP 字节与 DMG 布局；未创建公开安装包、未签名、未公证、未放行分发或自动更新。[验收交接](acceptance/launch-checklist.zh-CN.md)列明实机和授权门槛；不要求现在接设备测试。自有源码与配套文档采用 [MIT](../LICENSE)，[第三方依赖与分发条件](third-party.md)另列。

## 维护入口

- [桌面指南](desktop.zh-CN.md) · [构建手册](developer-guide.zh-CN.md) · [架构](architecture.md)
- [桌面工程验收](acceptance/D2-project.md) · [macOS 27 验收](acceptance/D3-macos27-arm64.md) · [Windows CI 验收](acceptance/D3a-windows-cleanroom.md) · [VST3 验收](acceptance/VG-05a.md) · [Windows／Studio One 实机清单](windows-smoke.zh-CN.md)
- 没有录音也可按[构建手册](developer-guide.zh-CN.md)用 `examples/make_demo.py` 生成合成输入，再用 CLI 生成本地会话；[浏览器本地试听](local-audition.md)与[产品官网](https://coder-zhuzm.github.io/VoxGleam/)是两个独立页面。[静态站源码](../site/index.html) · [产品页发布说明](publish-product-page.md)
- 已构建后，维护者可分别运行 `ctest --test-dir build --output-on-failure` 与 `node --test tests/viewer/manifest.test.cjs`；这里不新增 CI 或部署步骤。

## 2026-12-17 · 工程重开与离线录音恢复引导

- 同一工作台内重新打开相同工程，保留选区、A/B 和当前位置。切换前有未保存保护，取消或保存副本失败不会切走。Linux 的 Workbench 合成夹具实跑；[Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49845857497/job/153591530593)、[macOS 27 arm64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49854180780/job/153621336248) 实跑原生工程保存／重开及 11 个拒绝场景，不等于系统对话框点击或跨进程单实例验收。
- `scripts/recording/recover_take.py guided` 为明确选定且已停止的检查点目录展示可恢复时长和音轨，只有人工确认才写部分副本，不覆盖原件。Linux 与 macOS 各 11/11；Windows 定向项内 6 项通过、其余 5 项因平台条件跳过。不是桌面恢复功能，也不保证断电、真声卡或正在写入的录音。
- Mac 的正式复测等待测试程序输出完整状态行，避免把半行当成工程失败；不改变产品行为。双端覆盖来自分别的定向运行，不是旧全量复跑。

## 2026-12-17 · 单实例启动守卫（默认关闭）

- 固定平台身份，只允许主实例打开工作台；第二次启动只尝试系统级激活已验证的同一应用，不转发文件、命令行参数或 URL，身份未知失败即止。默认构建不启用。
- [Windows x64 原生编译](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49855797088/job/153627026111)和[macOS 27 Apple Silicon 原生编译](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49857184661/job/153647302105)通过。两端各运行了 2 个纯启动策略测试；macOS 另过 23 项纯身份判断。没有实际打开工作台，不是操作系统窗口唤醒、最小化还原、跨登录边界或快速双开实测；这些必须在隔离真机验证后才能考虑默认启用。

## 2026-12-17 · 客户端四项离线改进

- 伴奏 Ogg Vorbis 波形预览默认关闭；可选启用后支持受限的 44.1/48 kHz 单／双声道输入，不播放、不修改源文件。Ogg Opus、MP3、假后缀、损坏或超限输入不通过专用检测。
- 设备页把格式来源、单缓冲／共享周期与端到端延迟分开；未测量不显示为实测，数据过期不保留数字。没有连接实际声卡。
- 可从本地打开受限制的 v1 建议参数文件，先审阅再手动应用；取消、无效或过期的选择不替换草稿。
- 离线分析工作台仅在确认没有音频输出路由时保护未保存工程：取消或另存失败留在原工程，成功另存副本才退出。Windows 暂停／归零后仍持有输出路由时不走这个新逻辑；实时机架、录音和推流退出路径未更改。
- [Windows 原生构建和测试](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49861415504/job/153646934755)及 [macOS 27 arm64 定向复测](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49861415504/job/153659450315)均通过：两种实编码 Vorbis、拒绝输入及 WAV/AIFF 回归，另有参数与时序两项 CTest。Linux 实际 JUCE 对话框验证参数往返与离线退出；未验证 Windows／Mac 实机点击、播放、延迟或设备。单实例守卫继续默认关闭。

## 2026-12-17 · MP3 文件结构验证底座（未连接客户端）

- 独立头检查仅验证有限的 MPEG-1 Layer III 帧结构；只检查首帧的 Xing、Info、VBRI 标记，不能排除同格式拼接。可信的已打开文件长度和版本复查由调用方负责。不能当作音频内容、解码、播放或全文件完整性验证；没有可靠帧数时，完整帧边界截断可能与合法短文件无法区分。
- Linux CTest 合批 3/3（帧结构、设备时序、建议快照），另验真实合成的 44.1 kHz 单声道 CBR 与 48 kHz 双声道 VBR；独立 AddressSanitizer／UBSan 通过（未启用泄漏检测）。五分钟用例共 12,505 次读取请求、50,180 B 请求量；MinGW x64 仅语法检查，不是原生测试。未在客户端开放 MP3，不改变验收包基线或网站功能。

## 2026-12-17 · 一次性内部 Mac 客户端验收包

- [原生验收构建](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49873719985/job/153707807428)固定使用 `ec56bf720aa6304f474286b54cef6cde38709f45`；macOS 27 Apple Silicon 的 `VoxGleam.app`、包内 `libebur128`、冻结源码／第三方声明及 ZIP 解包复验通过。Ogg Vorbis 在这个候选中仅用于波形预览，FLAC／MP3／VST3／AU 不包含。
- 只交付未公开草稿，不是公开发布、Developer ID 签名、Apple 公证或真机安装验证。本轮未打 Windows，也没有安装、播放器、声卡、第三方宿主或自动更新验收。

## 2026-12-17 · Windows 分析回放静音回执（默认关闭）

- 把显式暂停和写完一整个全零应用缓冲分开。输出路由或暂停代次变了，旧回调即使晚到也不能授权；自然播完或旧的归零动作不会产生这类授权。
- [Windows x64 原生验证](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49884505705/job/153728684237)：单独启用观察代码后编译桌面，另运行合成回执、设备时序和建议快照，共 3/3。没有启动桌面、连接声卡或确认 WASAPI 输出已排空。
- 默认构建不启用，未接退出界面；不改变现行退出行为、Mac 验收包或官网功能。

## 2026-12-17 · 外部盲听文件入口

- Mac 明示应用内播放尚未启用。分析成功后，手动点「定位试听目录」可在 Finder 定位当前匿名 WAV；Linux 复制对应路径。不会主动打开音频，也不会先揭晓候选。生成前、结果过期、轨道缺失或链接时不提供旧文件。Windows 既有输出路径不变。
- [macOS 27 Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49899591792/job/153782517152)和 [Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49899591792/job/153782517815)原生编译通过。Linux 两轮真实 JUCE 窗口用合成 WAV 验证定位、三种缺失／链接拒绝、拖选失效、匿名选择与导出，原 WAV 不变。未验证 Mac Finder 实际呈现、系统试听或音频硬件；已交的 Mac 验收包不变。

## 2026-12-17 · Apple MP3 软件解码夹具（未接客户端）

- [原生隔离验证](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49900335758/job/153785217491)通过。仅使用固定 Apple 软件解码类型，44.1 kHz 单声道 CBR 与 48 kHz 双声道 VBR 的合成样例分别解出 24,192／25,344 帧；坏签名与截断输入在建解码器前拒绝。没有设备、播放器、自动回退或通用文件支持测试。
- 开发者可在配套 macOS 27 Apple Silicon 工具链运行 `python3 -B tests/desktop/vg_apple_mp3_preview_runner.py`。不是产品功能，不改现有包。

## 2026-12-17 · 严格 MP3 波形候选（未接产品）

- 同一个只读本地文件只生成一份最多 16 MiB 的压缩快照，路径与文件版本在解码前后都复核，回调只访问快照。完整耗尽输入和输出、得到精确名义帧数才返回波形。不做 gapless 裁剪，不把名义时长当原始演唱时长，也不声称能检测所有压缩载荷损坏。
- [macOS 27 Apple Silicon 候选验证](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49907242500/job/153810324095)：实际运行这个适配器，两个合成正例分别生成 24,192 帧单声道和 25,344 帧双声道，对比双声道波形；错误签名、截断、两种符号链接、预先取消均拒绝，源未改。Linux 严格 C++20 五组通过，另过 ASan／UBSan（未测泄漏）；两种不同编码的合成文件只验证帧传输，不算 Apple 解码样本。
- 不连接工作台、构建或现有验收包。系统解码调用的进程内停止只能协作；要给真实文件入口提供硬超时，仍需独立进程与取消后不回填的证据。

## 2026-12-17 · Linux 子进程超时回收证明（合成）

- 独立开发夹具只启动当前二进制的固定合成子模式。用限长版本回执和任务代次，超时、取消、崩溃、部分或过长回包不能更新结果。尝试发信号前必须确认仍拥有子进程；已无所有权或无法确认时，不发信号或再次回收。
- Linux/glibc 独立单回收者，严格构建与 UBSan 各 14 项通过；继承自动回收设置的启动器另过 15 项。只覆盖已启动的直接合成子进程，无解码、音频、系统级沙箱、后代或 macOS 运行质量承诺。
- 维护者在 Linux 可手动运行 `c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -pthread tests/desktop/vg_mp3_worker_lifecycle_proof.cpp -o /tmp/vg-worker-proof && /tmp/vg-worker-proof`。不加入默认 CMake 或用户验收包。

## 2026-12-17 · macOS 子进程超时回收证明（合成）

- 仅在私有本地目录，固定自家测试程序的子模式，核对实际映像与父子两端文件描述符。超时、取消、错代次或不完整回执不提交；确认当前仍拥有直接子进程才发信号。不是对同 UID 路径竞争的保证，也不是 OS 沙箱或后代进程管理。
- [macOS 27 Apple Silicon 原生运行](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49917056026/job/153845463511)：正常启动 14 项，继承自动回收配置且伪造 argv[0] 的启动 15 项，另验直接调用子模式没有正确描述符时拒绝。仅独立合成夹具，未启动桌面或解码器，也不改变已交 Mac ZIP。

## 2026-12-17 · 空态可试用本地合成示例

- 无素材时点「试用合成示例」，选择保存目录后，应用生成 12 秒 48 kHz 单声道 PCM16 WAV，走普通导入与波形绘制。不需要下载、麦克风或已有音频。不自动分析或播放；不覆盖目录中已有文件，已有输出设置保留。
- 生成和扫描完成前，取消或切到机架都不会自动装入迟到结果，也不会改掉输出设置；若文件已成功提交，取消自动导入不会删除该示例。目录选择阶段取消不写入。
- Linux 无烟测开关的真实窗口两轮通过：空态、取消选择、波形、四条等响匿名候选、选定和另存，源 WAV 不变；另验生成与扫描中取消、坏文件、已打开工程不替换。 [macOS 27 arm64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49919115324/job/153852674529)与 [Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49919115324/job/153852675164)原生编译通过，不是两端 GUI 或声卡验收。已交的 Mac 草稿仍保持原包。

## 2026-12-17 · 更换干声前保护当前工作

- 工作台已有干声时，选择或拖入新 WAV 先校验，再确认；坏文件、取消或另存副本失败，不会丢掉原工程、选区或盲听。新文件在确认期间消失或版本变化也不提交。明确确认或成功另存后才更换，首次导入不弹窗。原录音与已有工程文件不覆盖。
- Linux：无烟测开关实窗的文件选择、取消和确认替换通过；另验八项 Workbench 回调与异步场景，以及既有工程重开回归。未验证桌面系统拖拽协议或跨平台快捷键。[macOS 27 Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49926391337/job/153878251754)和 [Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49926391337/job/153878252145)原生编译通过，非两端 GUI 或音频验收。已交的 Mac ZIP 不变。

## 2026-12-17 · 外部试听目录只放匿名 WAV

- Mac 主动点「定位试听目录」时，打开新建的匿名试听子目录，不定位到含揭晓信息的会话上级目录。Linux 手动复制同一类子目录路径。只放校验过的字母 WAV 副本，不改变 CLI 的会话文件、揭晓、预设或原 WAV；副本保留在所选输出位置。不是文件加密或系统访问控制。
- 同一会话重复点击复用目录；缺档、意外文件、取消、切机架或迟到结果不触发过期的外部动作。Linux 无烟测开关实窗验证了初始无目录、主动创建、重复复用、等响四轨及揭晓／导出；并通过独立队列测试和严格 C++20／UBSan 六组夹具。原合成源未改变。
- [macOS 27 Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49934804626/job/153907399084)和 [Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49934804626/job/153907398447)原生编译通过；Mac 也运行同一 helper 的六组合成测试，未打开 Finder 或音频设备。验收 ZIP 保持冻结，不含此改动。

## 2026-12-17 · 离线集中回归与真机边界

- 干净检出 [aa6678b](https://github.com/coder-zhuzm/VoxGleam/commit/aa6678b87c52b34ad887f5a76714b03dc07beec5)，Linux Release 配置用合成素材集中跑完 CTest **51/51**。覆盖 WAV 导入与长选区、等响盲听和导出、离线建议与参数校验、DSP、录音恢复和软件路由。另从同一检出独立运行匿名试听目录六组夹具，全通过。未启音频设备、加载第三方插件或发布安装包。
- [Mac 首验清单](acceptance/launch-checklist.zh-CN.md)适用于此前交付的冻结 ZIP：macOS 27 Apple Silicon 上启动、整段示例生成 A/B、系统播放器试听、新 WAV 导出和完全退出后重开工程。现有包未做 Developer ID 签名或 Apple 公证，也未在用户 Mac 启动验证；不包含冻结后的改动。
- 下一步分开验：真实 Routist R2／Windows WASAPI 或 Mac Core Audio 的耳返、录音和拔插恢复；Studio One 6／第三方插件以及 OBS／双设备路由；正式发布前的签名、公证和系统安装。Windows 本次仅原生构建验证，未交安装包。MP3 实验和未接线的控制功能不算产品发布能力。

## 2026-12-17 · 设备外继续落地（第一批候选）

- Mac 机架：点击开启耳返前重新核对选定的物理输入和回调活性；输入消失或回调超时仍静音，旧确认作废。刷新设备只保留仍完全匹配的选择，重新检查权限和占用，不自动连接。合成 HAL 已验，不代表真机。
- 插件：隔离扫描会话记住失败路径，精确匹配当前回执才允许显式复扫。扫描崩溃、超时和恢复有合成证据；不等同桌面黑名单持久化、第三方插件宿主或运行期隔离。
- 分轨：保存回执记录逐轨削波采样数和时长，失败、取消或掉线不显示旧成功结果；Linux 生产桥接和界面用合成 WAV 验过，未接真实声卡或 OBS。
- 离线建议：越界参数显示合法范围并选中待修正值，重复或不允许的键可定位；修改要重新校验，仍须单独应用。Linux JUCE 实窗已验，不会联系模型服务。
- 下载核验：新增四件套[只读核验](acceptance/D8-local-release-assets.md)，不解包、不启动。开发机发布相关单测 44/44；两平台合成附件搭配对应产品提交的实际源码归档通过，未读取已交付的 Mac 草稿包。
- Windows x64 冻结候选 [bd1e3a7](https://github.com/coder-zhuzm/VoxGleam/commit/bd1e3a7418878bff782cc963106c553881c2505d) 在 [Windows Server 2022 原生 CI](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49944797152/job/153941711551) 通过 Release 构建、ZIP 解包、桌面启动退出和独立 CLI 四轨等响生成。该运行未上传 ZIP，未验证 Win10／11 目标机。此候选与本节最新源码不同，已发 Mac ZIP 不变。后续 Windows 盲听新增独立的路径复制入口，Linux 已复测共用逻辑。

### 首批源码集中验收

- 干净检出首批 `fe13d0c` 在 Linux Release 过 **51/51**。Windows 原生编译查到匿名试听共用头缺失，`ff34690` 已修复。完整原生重跑 [Windows](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49946705975/job/153948118192)在 JUCE 消息循环通过五组真实剪贴板和目录隔离测试，未打开音频设备；[Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49946705975/job/153948118667)原生编译及五项合成回归通过。验证工作流保留在独立分支。
- 冻结 Windows 候选随后以未发布草稿交付，[Windows 原生构建及四件套核对](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49946319754/job/153946954542)完成。两平台已有草稿均用授权账户实际取回并独立复核 ZIP、二进制头、摘要和完整源提交。未启动下载后的应用或改包；该验证不替代签名、用户真机启动或设备、DAW、OBS 验收。

## 2026-12-17 · 第二批开发验收要点

- Mac 机架时间：只有回调进展才更新估算，过期即撤显示；不把 owner 轮询当成设备活性。[Mac arm64 SDK 与 7 项离线回归](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49945751160/job/153944912385)通过。已有 Live Lab 校验 4/12 项与其历史冻结配置不同，校验值未动，不能启用或算设备放行。
- 第三方插件：可选终端检查工具保留单次明确授权；经校验的候选只有明确确认完整 UID／SHA 后才可加入当前会话配置。未配置生产桌面的可信扫描源，批准配置不授予加载。同名候选的短码仅供分辨，实际选择仍绑定完整身份。合成 Linux 实窗验证取消、刷新失效和批准后手动添加。
- 录音恢复：`recover_take.py verify --output <目录>` 只读复核部分副本；导出前读回失败不记完成。单次中断恢复开关默认关闭，只绑定当前明确就绪的录音租期；实际 WAV 和检查点的源帧、短写、掉线保护仅通过合成及 Linux JUCE 测试，产品未接通生产设备租期。
- 离线建议：手动复制已应用白名单参数，继续下一轮，复制格式不能当建议导入；文件校验错误只显示白名单和可靠行号，待确认时禁试听旧版。Linux 实窗和 9 个合成 CLI 样例通过；[可选手动模板](../contrib/agent-skills/voxgleam-offline-advice/README.md)不会自动安装或联网，真实 Codex／Claude 会话和听感待另验。
- 离线事务检查：在隔离演练目录可独立复核候选与旧备份，不切换安装、不清锁、不执行升级。两份 D8 检查器合计 54 个合成测试通过，不是实际安装／升级测试。
- 两个平台已交付草稿均用授权账户实际下载四件套，并从可信源码运行 `verify_acceptance.py`：Windows 的 PE、Mac 的 arm64 Mach-O，以及 ZIP 成员、附件摘要与完整源码提交一致。只读复核没有安装、运行下载的应用或更改任何草稿。
- Mac 伴奏待换入期间，先停播但保留原缓存；读失败或提交前取消可回到原曲，切换提交后不跨设备租期回填。Linux 合成回调分别验证两个不同 WAV、明确 Stop／Play、丢弃迟到结果。对伴奏切换的 17 个受测合成回调，普通 C++ `new/delete` 未触及，不能外推到驱动或其他分配。
- 集中 Linux Release CTest **53/53**（新增伴奏替换、插件配置关卡两项）；离线建议原生 JUCE 测试验证待确认时不可回听旧版。

### 第二批集中验收完成

- 干净检出 `8877e57`，对应首批主分支后的 50 个 Git 文件与冻结变更清单逐项一致，Linux Release CTest **53/53**。两平台均完成原生桌面构建；[Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49948083706/job/153952759481) 6/6、[macOS 27 Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49948083706/job/153952760324) 10/10，覆盖场景批准、扫描隔离、分轨恢复、打包预检；Mac 另含伴奏替换和耳返合成回调。未接真实输入／输出设备，未安装第三方插件，未调用外部模型。
- [Windows 冻结包首次验收](acceptance/windows-x64-first-run.zh-CN.md)只验证离线工作台；Mac 冻结包沿用既有清单。两份验收包不含本批源码，未替换。

## 2026-12-18 · 插件槽位身份详情

- [macOS 27 Apple Silicon 原生桌面与合成控件](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50238817739/job/154946184688)通过。槽位可只读查看并复制完整 UID／SHA-256，区分版本未核验、未许可和身份冲突；不扫描、授权、加载插件，不改场景。Windows/Linux 未单独运行新夹具。

## 2026-12-17 · 自家 VST3 包的只读身份核对

- 人工明确选择的一个自家 VST3 包，按独立构建的完整成员与 SHA-256 清单复核路径和文件；拒绝硬链接、路径替换、异常成员与链接，不扫描其他目录、不执行、不授予配置或加载权限。它不是代码签名核验或隔离沙箱，尚未接生产扫描入口。
- [Windows x64 固定盘和 junction 检验](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49948936126/job/153955619262)及 [macOS 27 arm64 本地卷和符号链接检验](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49948936126/job/153955619642)均以惰性文件通过。Linux 严编、UBSan 与相同检查通过。所有检查均未载入任何插件。

## 2026-12-17 · Mac 建议文件窗口验收

- [Mac 27.0.1 Apple Silicon 的独立复验](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49949461342/job/153957390150)实际打开 JUCE 测试窗和应用自有文件选择器，走过参数定位、高亮和焦点、非法文件拒绝、取消与过期、明示应用、撤回和另存。首次真实前台焦点断言失败；这次仅补测试窗口的前台初始化，没有移除断言或修改产品代码。
- Linux 独立 Xvfb 实窗亦通过；无交互桌面会明确跳过，不能作为通过。测试只用隔离目录，不会读取剪贴板或连接模型、音频设备；不是系统 Finder／资源管理器的验收。Windows 这组专用窗口测试未跑，已交付包不变。

## 2026-12-17 · 自家 VST3 安装布局清单

- 只读解析由独立构建摘要锚定的 Windows x64／macOS 27 arm64 固定清单，校验同一目标、版本、源码和构建身份。插件成员与扫描助手声明分开返回，仍共享同一已核对清单；拒绝陌生路径、字段和混合构建。不会读装机目录、运行助手、加载插件或授予批准。冻结验收包未纳入本机制。
- Linux 注册回归 2/2，惰性本地样例验证与文件核验的接续；[Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49950135548/job/153959668131)和 [Mac 27 arm64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49950135548/job/153959667158)各自取得原生通过。仍没有可信助手与正式安装布局的实际接线，无真实插件运行。

## 2026-12-17 · 伴奏加载状态与扫描助手只读核对

- Mac 伴奏的已加载文件与待换入文件分别显示；读取、停播和释放进度由实际回执驱动，只在当前有效连接确实保留旧文件时显示「保留」。失败、取消或旧连接不会让新文件名替代旧音频。播放须再手动点击，界面只展示文件名。
- [Mac 27 arm64 原生构建](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49950901457/job/153962286251)运行合成 PCM 替换和无窗口 JUCE 组件测试；Linux JUCE 组件也通过。未接音频设备，不是 macOS 完整界面操作或听感验收。
- 扫描助手新增只读字节核对：仅检查用户选择的本地安装根下该清单的固定槽位，把摘要与外部锚绑定；不运行助手、不返回可执行凭证、不等于签名或启动授权。[Windows／Mac 原生](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49951104289)各 3/3，惰性文件；Linux 与伴奏改动合批 **56/56**。正式扫描入口与加载策略未接通，冻结验收包未更改。

## 2026-12-17 · Windows 试听时的退出保护

- Windows 分析页仍持有试听输出时，退出不会直接丢掉在途文件操作、独立草稿或未保存工程。可先完成处理或保存；也可明确点「断开试听输出」后再次退出，原先的未保存确认仍适用。断开只调用既有应用侧关闭流程，并清空设备选择，不刷新、不换默认设备、不自动重连；归零仍只改变播放位置。
- [Windows x64 原生构建与退出保护测试](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49951856126/job/153965451724)通过；Linux 严格编译覆盖 128 组策略组合和内存播放器暂停、归零、EOF 等边界。未打开真实 WASAPI 输出，未声明驱动缓冲排空，默认不启用试验性回执。实时机架和冻结验收包均未改。

## 2026-12-17 · 自家插件安装清单生成闭环

- [构建方显式生成器](verification/D5-generate-install-manifest.md)读取独立已审记录和摘要，与固定布局实际成员逐一复核，再输出规范清单和单独校验值。不会用当前目录给自己授权，不安装、不签名、不运行扫描助手或插件，不接入正常打包。
- 首轮 Windows 原生发现路径和打开句柄的 Python 属性比较会误拒同一文件；Windows 路径快照和真实读取改为同源原生 no-follow 句柄，大小、链接数、卷、文件身份、时间与已审摘要均保留核验。复验 [Windows 9/9](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49955333285/job/153977012100)、[Mac 27 arm64 9/9](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49955333285/job/153977012968)，Windows 另通过 32 次跨进程生成与真实链接拒绝。Linux 常规发布 CTest 包含真实 C++ 消费器，63/63；均为惰性构建数据，未运行 helper、加载目标或发布。

## 2026-12-17 · 插件不可用时另存场景副本

- [场景备份修复](acceptance/D5-scene-safe-copy.md)会列出当前会话不可用的所有插件槽。显式确认后只从新副本的当前配置清空这些槽；不会移位、覆盖原备份、修改编辑中的配置或自定义库，也不会批准、替换或加载插件。副本可重新打开预览，不会自动应用。
- Linux 集中回归 **56/56**，独立 JUCE 窗实测文件选择、完整槽位预览、取消、不写入原目录、成功另存／重新打开，以及路由许可变化后迟到选择不落盘。[Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49957374669/job/153983836180)与 [Mac 27.0.1 Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49957374669/job/153983836571)分别完成原生桌面构建和 2/2 无设备核心测试，未在这两端操作该窗口。冻结试装包未改，未连接真实声卡或第三方宿主，不保证识别所有映射网络卷。

## 2026-12-17 · 伴奏 MP3 波形的两段独立验证

- [Mac 27 Apple Silicon 原生解码](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49957086988/job/153982865609)：固定合成单声道 CBR 和双声道 VBR 在自有子进程实际解码；父端只接收定长波形数据。测试子进程在真实解码后人为停住，取消或超时均回收子进程并保留之前预览。文件被替换或选择代次过期时拒绝回填；不等于可中断所有系统 I/O。
- [Linux JUCE 独立界面夹具](../tests/desktop/mp3_rack_panel_fixture/README.md)使用实际 RackPanel 画出真 WAV，并用模拟回包测试预览替换、取消、超时、过期选择和离开机架；不使用真实 MP3 解码、系统文件选择器或输出设备。两段测试相互独立，不能合称产品端到端验证。
- 运行原生解码夹具：`python3 -B tests/desktop/vg_mac_mp3_preview_composition_runner.py`（Mac 27 arm64，需已安装 Xcode 工具，无参数）。默认桌面、导入类型、冻结试装包和播放路径均未改。尚无真实文件导入或系统沙箱验证。

### 追加：原生解码和真实伴奏界面合测

- [Apple Silicon／macOS 27.0.1 原生测试](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50037167497/job/154249707162)首次把固定 Apple MP3 解码子进程和实际 JUCE RackPanel 串在同一个独立夹具。合成双声道 MP3 替换预览并重新绘制；错误签名、取消、超时、过期选择和离开机架时保留已接受的波形，旧回执不回填。无原生文件选择器、播放或音频设备。仅开发回归，不加入正式客户端、默认构建或试装包。

- [可选入口与通信边界的原生回归](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50052530641)：Mac Apple Silicon 下明确注入监督解码器才在伴奏选择器显示 MP3；继续通过实际波形、取消、错误回包和过期结果检查。Linux 严格 C++20 验证仅解码、定长的独立工作进程协议。没有在正式应用中注入解码器，也未提供用户文件处理的独立进程或启用播放。

- [选中文件到原生解码回执](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50054815010/job/154310193869)：Apple Silicon 合成单声道、双声道分别从定长只读快照解码，父侧只收同一代次及预期格式的结果；短包、取消、旧代次、同名同内容替换和回执重放均拒绝。此测试在同一验证进程内驱动两侧接口，不等于已部署或签名独立解码器；正式应用仍不开放 MP3。

- [独立解码进程测试](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50066684211/job/154351147986)：Apple Silicon 上单次子进程通过标准输入接收有长度上限的合成 MP3 字节，原生解出单／双声道；截断、尾随数据、无效包等八类不返回结果。只在开发夹具运行，未加入应用构建；不代表已验证正式签名身份、硬超时后的子进程回收或安装包。

- [独立进程退出回归](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50071537584/job/154368041885)：Apple Silicon 上 Python 测试器只在完整 EOF、正确回包且本次子进程正常退出并回收后接收波形；取消、超时、异常信号退出、截断请求均无可接收结果。截断回包只在接收规则上用合成字节验证；本批未验证桌面程序自己的监管器或正式签名。

- [监管策略、Mac 通信和签名拒绝回归](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50084127725)：Ubuntu 与 Apple Silicon 均通过 C++ 有界回包、绝对时限、取消和所有权检查（模拟子进程）；Mac 另测真实本地套接字的半关闭、EOF 和断开写入，以及签名预检拒绝缺失、未签名、错误策略或不符路径。未验证有效发行签名的正例、运行中助手身份或正式客户端联动，入口仍未开放。

- [Mac 原生回收与通信联测](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50097007356/job/154458234453)：直接子进程正常和失败退出、取消及单次回收均通过；另一夹具接真实本地套接字与 C++ 监管策略，确认分片完整、截断、超时和取消。后者用模拟子进程状态，还不是签名后的实际解码进程和客户端接线。

- [Mac MP3 原生整链](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50099951615/job/154490287275)：macOS 27.0.1 Apple Silicon 上，固定测试助手通过真实套接字解码单、双声道样本，并由 C++ 监管完成回包与回收；过期回执、取消和单次使用检查通过，两份源文件未改变。只新增验证夹具，未接正式签名助手或启用客户端入口。

- [Mac MP3 等待策略复验](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50114410560/job/154519655473)：有读写进展时不额外等待；时钟夹具验证空转等待、绝对时限和取消，Apple Silicon 上的真实解码助手整链回归通过。未测用户机器端到端延迟，客户端入口未开启。

- [等待策略常规回归](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50118139218)：已接入标准 CTest；macOS、Windows、Linux 的 Release 构建均实际运行同一用例并通过。该用例不需要音频设备，不代表 Windows 或 Linux 客户端支持 MP3。

## 2026-12-17 · 本地浏览器盲听的音轨核对

- [本地试听](local-audition.md)在出现 A–D 按钮、播放器或揭晓入口前，逐轨核对现有 v1 清单的采样率、帧数和 WAV 文件头；任一轨损坏或长度不符就不加载整组。更换文件时会释放先前 URL，旧选择与旧播放回执不能回填当前页面。
- Node **9/9**；真实 Chromium 用未改动的 Release CLI 生成四条合成轨，验证 12 秒媒体元数据、切换、明示揭晓、截断一轨时整组拒绝及重新导入；源素材和原始输出摘要不变，全程未播放。只核验格式和长度，不重新测响度，不能判断同格式同长度的换轨。不改官网、桌面、CLI 或试装包。

## 2026-12-17 · 机架、场景、分轨和建议界面合批

- [噪声门](acceptance/D4-gate-draft.md)现在可修改阈值、衰减、起音、保持和释放，用真实算法显示 48 kHz 合成响应，并可保存到本会话草稿；不会开启设备，也不等于实时监听。
- [自定义场景](acceptance/D5-scene-safe-copy.md)可一次查看当前会话不可用的槽位，另存不覆盖的修复副本，再按需单独召回；不会批准插件、应用原配置或改动未触及的槽。
- 分轨可先预览音轨和声道；成功写盘后另显示实际文件、目录和削波数。一次新录制或失败不会把旧清单显示成新结果，修改待录音轨也不重写已经保存的清单。
- [建议工作台](verification/D7-save-accepted-offline-draft.md)能放弃下一份预览而保留上次已确认草稿及其 A/B。旧确认和放弃回调都不会作用于后来的同名预览。
- Linux 同批 CTest **56/56**、浏览器逻辑 **9/9**；四块均有隔离 JUCE 实窗和合成用例。原生 [Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49968763652/job/154021569284) 与 [Mac 27.0.1 Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49968763652/job/154021569586)均完成桌面编译和 **6/6** 无设备测试。初次波次 CI 缺响度库，重跑用同批源码及固定 libebur128 1.2.6 通过原测试，不是放宽测试。未验证真实硬件、这两端实窗交互、Studio One 或 OBS；冻结试装包保持原样。

## 2026-12-17 · 选区回弹、3 分钟选区与第二批桌面改进

- [分析页的帧精度选区](acceptance/VG-D1.md)现在按住边缘调整、框内拖动平移，松手沿用预览；可用 Shift 重选、Esc 取消。原来把手只是外观、松手忽略最后的位置且再截到 30 秒。干声选区现为最多 180 秒，另录的环境声仍为 30 秒；CLI、工程、匿名试听、文件导出和配套浏览器一起核对。旧版 30 秒以内的 v1 文件仍可读，旧浏览器页无法保证载入新版长选区。
- [混响与延迟发送](acceptance/D4-sends-draft.md)支持本会话草稿与合成湿声响应；[插件目录](acceptance/D5-scene-catalog.md)显示具体身份和许可、可单独撤回本会话许可及逐槽移除不可用项；分轨页区分路由、目录和单路授权；建议页针对数字写法和已停用 EQ 给出字段级错误提示。没有新增真实设备、推流、模型或第三方插件的运行许可。
- Linux 合批 CTest **56/56**、Node **9/9**，另以合成 WAV 实测 JUCE 拖边、平移、工程重开、四轨等响、导出及 Chromium 试听。180 秒和边界都覆盖 44.1/48 kHz，原文件不变。[Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49969794418/job/154024942118)和 [Mac 27.0.1 Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49969794418/job/154024942468)分别完成桌面构建和 **10/10** 无设备测试，未在这两端真机拖动或接音频。旧下载包和原先固定源码的 Mac 构建命令不自动更新。

## 2026-12-17 · 双端输入／输出选择入口（仅目录）

- [机架音频设备](acceptance/D4-direction-picker-workspace.md)新增长期默认关闭的 `VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER`。用户可主动刷新后分别选择操作系统列出的输入和输出；不依赖 USB 专用声卡或输入输出同容器，但不会音频开流、申请麦克风权限、选用系统默认或把这套选择接给另一页。附带的旧 Windows 分析页 WASAPI 试听路径保持不变。
- Linux 以注入目录验证两套真实 JUCE 控件。[Mac 27 Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49970415919/job/154027015617)与 [Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49970415919/job/154027016052)分别完成开启选项的原生桌面构建和合成注册表检查；未打开、录制或播放真实设备。两端下一阶段的明确输出和单路录音仍独立验证。不改变冻结试装包。

## 2026-12-17 · Mac 分析试听、本地单麦写盘基础与建议快照

- Apple Silicon 可选构建以 `VOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT=ON` 开启分析页的 Core Audio 输出，默认关闭。明确选择当前有效的输出后，按播放才建立输出；设备变化或关闭失败时，拒绝回落系统默认设备，阻止误切页。可和只读设备目录一起编译，但两套选择各有用途。不带麦克风用途声明，不是实时耳返。
- [输入专用录音所有者](acceptance/D6-input-only-recording.md)无需任意输出或耳返即可把单个已选通道写为 mono PCM24；用合成信号实际写盘并逐样本比对。授权、设备、时间戳、回执失效都要拒绝发布。在未接平台入口与用户许可前，不表示普通客户端可从内建麦克风开始录音。
- [本地只读建议工具](verification/D7-suggestion-review-cli.md)可比较显式传入的已保存草稿与下一份建议。只读输入文件流，报告明确不绑定当前工程、不应用、不启动模型、不自动加载任何工程。
- 合批 Linux CTest **57/57**、浏览器逻辑 **9/9**；[Mac 27.0.1 Apple Silicon](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49971205329/job/154029632960)两项可选开关原生编译链接，[Windows x64](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49971205329/job/154029632673)方向选择器原生编译链接；各自 **2/2** 合成录音与 **32** 项离线建议 CLI 测试通过。Mac 监听输出在 Linux 以惰性 Workbench 和合成缓冲检验关闭、失败和迟到回调。未打开或录制麦克风、扬声器真机，未更新先前验收包或构建命令。

## 2026-12-17 · 单麦录音的平台 SDK 接缝（未连接工作台）

- [Mac](acceptance/D6-mac-capture-only-adapter.md)新增独立 AUHAL 输入适配。规定输出总线关闭，只接受用户明确选择且系统权限已确认的输入；以原生 SDK 编译链接，并在合成层验证帧格式、时标和拒绝过期输入。未打开真实麦克风，未接入客户端。
- [Windows 原始数据接缝](acceptance/D6-windows-raw-adapter.md)从所选输入的合成数据写原始单声道 PCM24，另有[独立显式授权候选](acceptance/D6-windows-explicit-mic-activation.md)。后者只接收系统提供的设备接口路径，不借用旧目录的端点 ID 或名称；还缺该接口选择器和真机权限/录音接入。原生验证仅使用模拟授权回执和封包，没有激活实际麦克风。
- [原生验证](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49972024556)在 Apple Silicon 上编译并链接独立 Objective-C++ SDK 目标，合成 **1/1**；Windows MSVC 链接两个独立端点/授权目标并各 **1/1**。前一次 Mac 缺少本项目 DSP 头路径，补全后按原用例重跑。普通桌面构建不会开启这两条捕获适配，尚未验证实录、权限弹窗或堵截用户真机掉线；试装包未更换。
