# Mac 关联双轨录音试装

仅在独立 Mac 27 / Apple Silicon 配置启用：
- VOXGLEAM_BUILD_DESKTOP=ON
- VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP=ON
- VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE=ON
- VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION=ON

新试装应用 app.voxgleam.desktop.linked-pair-recorder-preview，和纯文件剪辑工程试装为两个独立配置。无需开回放、监听、输出试装或第三方插件宿主。

1. 先在剪辑工程试装版显式创建工作区。录音试装只允许打开已有工作区，不创建。
2. 在录音页点「选择已有剪辑工作区」，核对短号后点「确认关联」。不选择、取消或过期回调都不能打开录音。实际录音仍需原有麦克风权限、设备和保存目录，并明确按下 Record。
3. 使用已选的本地录音目录。原始干湿轨完整关闭后才尝试登记。普通文件保存和已登记是不同状态；登记未确认落盘时应在剪辑工作区选择原目录核对，不覆盖原文件。
4. 停止/取消确认后只撤销本次 take；返回/取消关联撤销整个关联，不自动转到另一个工作区或退回未登记模式。

## 验证

用 root 开发环境的固定 JUCE；另启 BUILD_TESTING=ON 和 VOXGLEAM_BUILD_MAC_CAPTURE_PROJECT_MOUNT_FIXTURE=ON 构建 VGMacCaptureProjectFixture。执行该夹具时只传一个空 0700 临时目录，不启动录音试装应用。夹具用真实临时本机工作区与合成选择，验证在挂载时不读取、只显式打开、取消/确认及撤销。夹具不会开音频设备，不替代真实发布后登记的原生实现验收。mac_capture_project_selection_fixture.cpp 是无 GUI 的一次性授权模型回归。
