# D4 · Windows / macOS 独立输入和输出选择

可选构建：在正常桌面编译参数上加入 `-DVOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER=ON`。默认关闭，不属于先前的验收包。与原 Windows 实验设备页、Mac 设备实验页和本地 Audio Lab 互斥。支持的平台链接现有的 Core Audio / Core Foundation 或 Windows COM / UUID，不启用麦克风权限声明。

进入「机架 → 音频设备」，点「刷新设备」，再分别选择输入和输出。未刷新、未选中或设备列表失效时不尝试使用默认设备。不调用采集、播放或耳返，提示「仅选择，未启动」。即使两个端点来自同一副耳麦，也不表示实际可配对或具有稳定时钟。需要真机采集、输出和耳返验收的能力不在此开关内。

两端只列本机操作系统报告的方向。Windows 使用本会话的 WASAPI 清单代次；列表刷新废弃旧选项。Mac 使用 Core Audio 每方向通道信息；显式刷新只保留仍可对应到同一 UID、对象和方向属性的选择。离开设备页撤销读取、清空选择；迟到结果不会填入新页面。Windows 分析页原有独立的试听输出下拉未改；机架所选设备不交给分析播放或录音链。

合成验收可使用 Linux 的 `-DVOXGLEAM_BUILD_DIRECTION_PICKER_WORKSPACE_FIXTURE=ON`（保持上述真实入口关闭），构建 `VGDirectionPickerWorkspaceFixture` 后在临时显示环境运行。两个真实 JUCE 页面均注入纯元数据，检查进入不读设备、不预选、手动刷新、输入输出互不联动、离开时等读取结束，以及重新进入不带回旧选择。窗口不作真机或双端原生 SDK 通过的证明。
