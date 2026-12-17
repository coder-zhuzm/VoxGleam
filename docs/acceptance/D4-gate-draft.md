# D4 · 噪声门草稿

机架 → 设备机架 → 麦克风 → 噪声门。启用后可调阈值、衰减、起音、保持和释放。关闭开关或将衰减设为 0，曲线回到 0 dB。切回四段均衡保留当前编辑；「还原」回到本次编辑前的参数。离开机架或场景锁定时未保存的调整会还原。

曲线是 48 kHz 下真实 NoiseGate 算法对合成信号的增益响应：信号从 −72 dBFS 逐步升至 −3 dBFS，0.8 秒后静音，至 2.5 秒结束，每 5 ms 取一个增益值。不读取或处理用户声音，不代表实时监听、底噪测量或最佳参数。

「保存草稿」只更新本次会话的工作配置。重启后复用需在场景配置中另行备份、恢复。输入状态不明、正在录音或推流、场景已变更时拒绝写入；不会改动四段均衡、插件槽或另存的场景。

验证：Linux 隔离 Xvfb 下的 JUCE 窗口，程序触发真实控件及文本编辑器；测试见 `tests/desktop/rack_gate_fixture.cpp`，链接 JUCE 8.0.8 的 gui_basics 和 audio_formats，不链接设备模块。覆盖曲线像素变化、衰减为 0、还原、EQ 往返、显式保存、内存备份编解码、迟到点击和锁定。未验证 Windows/macOS 系统交互、声卡、实时切换或听感。

复验（Linux，使用固定 JUCE 8.0.8 和已配置的桌面构建依赖）：

```sh
cmake -S . -B build-gate -DVOXGLEAM_BUILD_DESKTOP=ON -DBUILD_TESTING=ON   -DVOXGLEAM_BUILD_RACK_GATE_FIXTURE=ON -DVOXGLEAM_JUCE_SOURCE_DIR=/path/to/JUCE
cmake --build build-gate --target vg_rack_gate_fixture
xvfb-run -a ./build-gate/apps/desktop/vg_rack_gate_fixture
```
