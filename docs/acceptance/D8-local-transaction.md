# D8 · 独立事务仓升级/回退演练

在自己控制的本地临时目录中演练。脚本只创建自己的双槽仓与日志，不把任何内容复制进当前操作系统应用目录，不读取或启动进程，不涉及下载、签名、公证、安装、归档、发布或真正的升级。收据始终 `installedApplicationChanged: false`、`updateAuthorized: false`、`distribution: blocked`。

依赖 [本地升级计划](D8-offline-update-plan.md) 与既有 Windows 分包/Mac direct-link 验证入口。新候选须与运行脚本的源码版本契约一致；旧版以它留存的收据为准。支持同目标和同组件的严格升级，不把跨组件的候选变成合法流转。

## 仓状态

仓名必须以 `voxgleam-local-txn-` 开头，父目录已存在且受你控制。应用和用户资料不是该父目录的一部分。两个槽以同级目录分开：`slots/base`、`slots/candidate`。每槽包括精确复制的 `receipt.json` 与 `tree/`。原件保存不动。只对仓内 `state.json` 用同目录原子替换切换指针，不替换任何程序或槽内容。

| 操作 | 状态变化 | 激活指针 |
| --- | --- | --- |
| `init` | 新建仓，校验并复制旧版为基线 | base |
| `prepare` | 重算升级计划和新收据，校验并复制候选 | base |
| `commit` | 校验两槽和候选，显式提交 | candidate |
| `rollback` | 校验两槽和旧备份，显式回退 | base |

一次性事务只运行一轮，回退后保留两槽，不删除或复用。后续演练建新仓。每个动作必须使用上一步输出的 `stateSHA256` 绑定日志；另确认本次要操作的原始收据 SHA-256。两种摘要都应从审查过的独立记录获得，不从失信目录临时取值来绕过阻断。候选在准备、提交和回退时都重新走平台验证；旧备用槽每次完整重哈希，使用的是候选出现前留存的旧收据。缺少 backup、额外或丢失槽、版本错误、哈希变化或受污染的候选均不授权切换。

`prepare/commit/rollback` 前后检查新鲜的录音、推流空闲记录。它只是维护者的本地声明，不是 transport owner 的停止/排空或真实机器状态。实际产品升级仍须有独立发布者信任、可信运行状态和明确人工批准；本工具没有产品 apply 入口。

## 命令形状（未运行）

在候选源码仓中，以独立的临时旧树、新树和已保存收据替换变量；示例 Windows 桌面，CLI 用 `--component cli`，Mac 用 `--target macos27-arm64 --component desktop`。各项退出码都须核对，再把返回的日志 SHA 记到树外的不可覆盖记录。活动记录使用 [既有计划格式](D8-offline-update-plan.md)，每个动作都须基于真实的新鲜观察。

```sh
t=local-lab/voxgleam-local-txn-demo
python3 -B scripts/release/transaction_update.py init --store "$t" --target windows-x64 --component desktop \
  --current-tree "$OLD_TREE" --current-receipt "$OLD_RECEIPT" --confirm-receipt-sha256 "$OLD_RECEIPT_SHA"
python3 -B scripts/release/transaction_update.py prepare --store "$t" --expect-state-sha256 "$INIT_STATE_SHA" \
  --candidate-tree "$NEW_TREE" --candidate-receipt "$NEW_RECEIPT" --confirm-receipt-sha256 "$NEW_RECEIPT_SHA" --activity "$OBSERVED_IDLE"
python3 -B scripts/release/transaction_update.py commit --store "$t" --expect-state-sha256 "$PREPARED_STATE_SHA" \
  --confirm-receipt-sha256 "$NEW_RECEIPT_SHA" --activity "$OBSERVED_IDLE"
python3 -B scripts/release/transaction_update.py rollback --store "$t" --expect-state-sha256 "$COMMITTED_STATE_SHA" \
  --confirm-receipt-sha256 "$OLD_RECEIPT_SHA" --activity "$OBSERVED_IDLE"
```

为避免并行写，有专用独占锁。遇到中途停止、锁残留、日志可见性不明、已建候选槽但没有相符日志或失去外部锚点时，停止并保留仓作排查，使用独立原件另建仓；不要清锁后强行续写。日志单文件切换不是文件系统事务：POSIX 尝试同步新文件和目录，Windows 不承诺断电持久性。之后每次仍要重验收据和备用，不能把原子可见性当成断电证明。此演练也不备份或回退用户的工程、设置和录音。

## 集中验收

- 用两版已明确标记合成的独立临时夹具，确认初始化、准备、提交、回退的 `activeSlot` 依次为 `base/base/candidate/base`、generation 依次 `0/1/2/3`。重算比对两个原件、两个槽和旧备份字节，确认实际外部应用完全未访问或更改。Mac 还需核对包内执行位。
- 在一次性副本分别改候选/备份二进制、基线收据、日志，移除 base/文件，增加未知槽文件，覆盖确认摘要，复用已用过的日志锚点，保持锁、过期/不明活动、模拟候选复制中断和尝试重复提交/回退。均应不切换指针，无作用外溢；如果故障发生于原子替换之后，须凭实际日志判定，不能猜。
- 现阶段没有跑源码或测试，也没有实际备份、部署、签名或发布。真实平台的产品应用、签名、运行状态和故障恢复验证继续独立记录。
