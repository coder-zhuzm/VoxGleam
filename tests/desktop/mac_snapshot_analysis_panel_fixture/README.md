# 瞬态录音诊断侧面板（独立试验）

普通客户端不注册入口。启用 `VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL` 的 Mac 机架录音测试版会在「录音诊断」中挂载该面板；本夹具注入纯内存合成 Provider，不选路径、不访问麦克风和音频设备、不替换工程、不生成报告、不保存、不导出、不播放。

Provider 的身份由宿主维持非复用的 capture/context 代次，current 为消息线程的即时无副作用查询。用户点「使用本次录音」才发一次带取消令牌的请求；完成回调必须回到 JUCE 消息线程，回显同一个 Ticket，并且直到应用或撤销前该身份保持可查询。录音换代或 Analysis 上下文变化后立即调用 refresh，离开该侧面板时调用 close 并不再复用实例。Provider 交出的 Snapshot Owner 已完成生产侧完整性校验；它不隐式授予文件打开、系统权限或播放。

波形保持全长，初始选区保持全长，超过诊断的 30 秒限制时必须明确缩短，不截断。可从当前选段起点明确取 30 秒，或调整起止帧滑块。更长选段可在普通「分析 → 打开干声」手动选择保存的 WAV；侧栏不传文件、不跳页。诊断结果仅为侧面板内的简要读数。取消/失效清掉侧面板，不改动现有工作台。原生真机挂载、选择器动线、项目和录音连接均不在本夹具范围。

```sh
cmake -S tests/desktop/mac_snapshot_analysis_panel_fixture -B build/vg-snapshot-ui \
    -DVOXGLEAM_JUCE_SOURCE=/path/to/pinned-JUCE
cmake --build build/vg-snapshot-ui --config Release --target VGSnapshotAnalysisPanelFixture
```

用私有图形会话运行生成的 VGSnapshotAnalysisPanelFixture（Mac 为 .app 内实际可执行文件；Linux 可用 Xvfb），自动完成并以 0 退出。它通过一个实际 JUCE 窗口直接触发按钮绑定，使用合成 PCM，检查晚到回执、不同 Ticket、48 秒全长未截断、从 5 秒明确选择至 35 秒、精确选区、真实诊断结果、切换时的已排队结果和窗口关闭，不等于原生鼠标事件或产品手工验收。
