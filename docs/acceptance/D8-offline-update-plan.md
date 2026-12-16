# D8 · 本地升级候选和回退清单

这个入口只输出计划与可核对的回退文件列表，不是更新程序。无下载、远程请求、签名、包生成、复制备份、进程探测或安装动作。不会覆盖现有程序，不启动、停止或更新任何设备。工具即使成功，也始终输出 `updateAuthorized: false` 和 `distribution: blocked`。

## 输入和硬闸

1. 准备**两个彼此独立、已冻结、由维护者控制的暂存树**，旧树对应已留存收据，新树对应新版本。执行工具的代码仓须对应新版本契约。先取得两份独立 [Windows 分包收据](D8-local-release-assets.md) 或 [Mac direct-link 收据](D8-macos-bundled-meter.md)。只支持原布局，不把现实中的任意安装目录、签过的 Mac 包或清理过的旧目录当受支持输入。
2. 平台与组件要相同（Windows 桌面、Windows CLI 或 Mac 桌面），新版本必须严格更高。依赖预期提交改变或新增外部 VC Runtime 先决条件会拒绝，留给维护者单独评审。原有先决条件即便不变，也没有证明已安装。不能拿此入口做实际降级、强制更新或平台迁移。
3. 维护者须同时明确观察录音与推流都空闲，并在树外保存 UTF-8 本地记录。观察时间用真实 UTC，距计划开始和结束均不超过 120 秒，且不能是未来。不清楚、仍在录、仍在直播、内容变化或过期都不生成计划。这是**维护者的本地声明**，不是 transport 查验、停止/排空回执、租约或执行授权。

活动记录的形状如下，示例中的时间只是占位，必须用当下真实观察时间：

```json
{
  "schema": 1,
  "kind": "local_operator_observation",
  "observedAtUTC": "2026-12-16T10:00:00Z",
  "recording": "idle",
  "streaming": "idle"
}
```

在候选版本仓根执行。路径是示例，Mac 应使用 `--target macos27-arm64 --component desktop`；Windows CLI 使用 `--component cli`。

```sh
python3 -B scripts/release/plan_update.py --target windows-x64 --component desktop \
  --current-tree local-stage/current --current-receipt records/current.json \
  --candidate-tree local-stage/new --candidate-receipt records/candidate.json \
  --activity records/current-activity.json > records/update-plan.json
```

收据、观察记录和输出都应放暂存树外的专属位置。退出码 0 仅代表生成计划。失败时不要把 shell 重定向生成的空文件当作计划。不覆盖已有收据或计划；路径与数据只是本次离线核对，不能证明出自发布者。支持读取严格 UTF-8 JSON 并拒绝重复字段；结果不回显本机绝对路径。

## 回退如何验收

- 计划中的 `rollback.files` 是将来备份的准确相对文件清单、大小和 SHA-256；Mac 同时有主程序执行位。旧收据只当作已留存的本地基线，按它重读旧树**每个**文件并核对旧 `VERSION.txt`，不强行用新版本替代旧版。不收录录音、项目、用户设置、插件或凭据。
- 此时没有创建备份，`backupCreated` 和 `restoreTested` 均为 false。若将来另获授权执行，要先保留不可覆盖的独立副本，按清单重校全部文件、必要执行权限与平台元数据，在一次性副本上验证可恢复和可启动，然后才可能进入人工审批。恢复不能覆盖用户工程或破坏用户录音。
- 候选用原平台入口重新生成静态收据并比对。SHA-256 和证书标记不是受信签名。将来的执行器必须独立验证与这些确切资产摘要绑定的发行者和平台信任链、按平台要求验证公证等证据，并获得可信 transport owner 的**停止与排空回执**及重新确认未忙，最后取得对这对版本及摘要的明确人工确认。没有校验器、备份证据、回执或人工确认之一，不执行。当前没有放行开关、apply 命令、自动更新器或可信签名声明。

## 集中验收（本增量未运行）

- 正例：用同一平台/组件、相同依赖 pins 的两个真实或明确标记合成的独立 receipt fixtures，版本严格递增、活动声明新鲜。比对候选重算收据与计划的退回文件逐项摘要、Mac 执行位。确认旧树和候选树完全不改、无备份和更新动作。
- 负例：缺活动、空闲未知、录音中/推流中、观察过期/未来、观察在操作期间被替换；同版/降级、跨平台/跨组件、旧树和候选重叠、同目录收据、重复 JSON 键、链接、文件篡改/增删、旧版文本不一致、候选收据错样、改 pin、引入新 VC 先决条件。每种都应拒绝且不输出成功计划。
- 安全边界：构造仅声称“已签名/获准”的 JSON 不能授权，备份没有启动仍不得报备份可用。用真实平台构建、WAV 导出、发布审批、发布者信任与回退演练分别留证；本入口不能替代它们。
