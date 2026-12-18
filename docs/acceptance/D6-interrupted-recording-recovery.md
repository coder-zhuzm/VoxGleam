# D6 · 录音中断后恢复副本

默认关闭。桌面「录音与输出」有「中断恢复 · 本次额外写盘」开关，仅在已准备的采集路由与明确选定的本地目录下可选；每次开始都消耗这一次选择，不随工程保存或恢复。默认构建尚未接入可用的生产声卡录音路由，本入口用合成回调验收，并不启用设备或改变授权。命令行恢复不会寻找任何文件，也不能修复普通 WAV、旧录音目录、已发布录音或进行中的录音。不自动恢复、监听、启动插件、联网或转换格式。

- 非实时 writer 将每条已写 PCM24 payload 的 SHA-256 增量记录。一批全轨写入且已过约一秒的检查间隔时，刷新并同步被选轨，再写正式的密封 checkpoint。停止正常完成前也存最后一个 checkpoint。这里“同步”是写磁盘接口，不宣称断电持久性。
- 恢复只认明确选出的普通本地 `.voxgleam-take-…` 目录，以专用身份、采样率、起始帧、共同完整帧数、已选 stem、字节数和 SHA-256 约束。设备图的起始帧是录到的第一块回调的实际源采样位置，不是按钮点击时间。raw 是原始单声道；dry 原样独立，绝不互代。
- 已写入但未被正式 checkpoint 承认的尾部不会进副本，也不按最短文件长度推算。只有在正式 checkpoint 与所有前缀正确时，才能忽略撕裂或多余的暂存 checkpoint。正式 checkpoint 撕裂、任何前缀短少或摘要不一致、意外文件、别名/链接都会拒绝。
- 原录音因主动取消或已知错误而走正常清理时保持原策略；此入口针对**未执行正常清理**而留下的中断快照，不承诺从程序已删文件中恢复。正常 opt-in 完成会保留小的 checkpoint 作诊断，最终目录不接受中断恢复。

## 先查看，再明确导出

在已经确认录音 writer 完全停止、且由自己控制的本地冻结目录操作。工具不查询系统进程或设备，`--writer-stopped` 由维护者据实确认，不是进程锁的替代。不能证明停止就不要导出；这也不是对抗有恶意并发写入者的文件系统沙箱。如路径经过系统别名（例如 Mac 的 `/var`），应明确选择实际目录而非别名。

```sh
python3 -B scripts/recording/recover_take.py inspect --stage "$STOPPED_STAGE"
python3 -B scripts/recording/recover_take.py recover --stage "$STOPPED_STAGE" \
  --writer-stopped --confirm-review-sha256 "$REVIEW_SHA256" --output "$NEW_NAME-recovered"
```

`inspect` 只读。导出会重验查看时的摘要和身份，写入全新的同机独立目录并再次重验。文件从已核准的 PCM24 前缀复制、修正 RIFF 长度和奇字节填充，输入不改，也不覆盖任何目标。只有整个副本核对完后，才独占创建 `RECOVERED-PARTIAL.json`。不能可靠创建标记时停止，不把无标记目录当可用；失败遗留的新目录要由操作者单独复核，不自动删除或继续。标记始终 `completeTake: false`，也不表示旧录制会话完整、平台签名或真实设备复测过。

上限为各记录 8 KiB、最多六个目录条目、合计 2 GiB 输入；按 64 KiB 块处理，不读整段进内存。验证可能多次读取同一个已核准前缀。不支持新建/同目录不可覆盖硬链接语义的本地文件系统会拒绝完成标记。默认不扫描任何父目录的其他录音。

引导模式 `python3 -B scripts/recording/recover_take.py guided` 在确认前显示每条音轨将忽略的未校验尾部字节（如有），以及新 WAV 和部分副本清单的合计文件大小。已封口 WAV 的奇数长度 RIFF 填充字节不是尾部音频。未校验字节不等于可恢复帧数或丢失时长。

导出前若目标文件系统报告的剩余空间连上述文件大小都放不下，返回 `insufficient_recovery_space`，不创建目标目录。这个数不含目录与文件系统分配开销，不是空间预约：剩余空间或配额仍可能在写入时不足（`recovery_storage_full`）。请保留源，释放空间或另选卷，并使用新目标名；没有完成标记的遗留目录不要当作可用副本。若无法读取剩余空间，原有逐文件写入、同步、读回复核流程照常执行。

## 另存或移动后，如何认出正确副本

在第一次只读 `inspect` 时，独立保留输出里的 **`checkpointSHA256`**；使用 `guided` 时，导出成功后的终端回执也会显示这个源检查点指纹。它标识正式检查点（录音标识、采样范围、轨道及前缀摘要）；`reviewSHA256` 用于导出前确认，不是同一个值。在另一台电脑上也可用先前保留的指纹核对副本，无需访问源目录：

```sh
python3 -B scripts/recording/recover_take.py verify --output "$COPY" \
  --expect-checkpoint-sha256 "$CHECKPOINT_SHA256"
```

返回 `matchedCheckpointSHA256` 表示选对了检查点，且所有 WAV 已重新逐轨核对。若报 `unexpected_recovery_checkpoint`，不要当作所选录音使用；核对目录和先前独立保存的指纹。没有先前的指纹时，可省略该选项，仅检验副本和自身清单是否一致，不能区分两份各自完好的录音。从待验副本抄出的指纹不构成独立核对。这两种检查均不写盘，不证明录音完整、源身份真实性或检查点之后仍有可恢复音频。

## 复验

```sh
c++ -std=c++20 -I . tests/recording/recover_take_fixture.cpp -o /tmp/vg-recover-fixture
VOX_RECOVERY_FIXTURE=/tmp/vg-recover-fixture python3 -B tests/recording/test_recover_take.py -v
```

夹具用真实 writer 写合成 PCM24，复制确定帧的静止阶段来模拟中断；不杀进程、不接设备。负例包含撕裂检查点、前缀哈希差异、缺字节、未列文件、符号链接、查看后变化与已占目标。原 StemTake 默认捕获/取消/短写回归单独保留。Linux 代码与合成帧验收不是实体输入、Windows/macOS 原生运行或断电恢复证据。
