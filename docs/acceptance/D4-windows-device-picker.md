# D4 · Windows 输入和输出选择

## 当前使用

- Windows 冻结体验包 `bd1e3a741887` 与核对时主线 `5dd1aabe` 的「机架 → 刷新设备」只显示数量和同组候选，不列名称，也不自动开始。原来提供单独选择器的 Windows 实验页是默认关闭的编译选项；即便启用，耳返也受同容器候选、格式和可信权限限制。这不是分析页的离线试听出错。
- 已有的离线试听仍在「分析」。生成盲听后，刷新输出、明确选择一个输出、再按播放。它走 JUCE WASAPI 共享模式，只开输出，不使用麦克风；内建扬声器、连接电脑的耳机/音响由系统驱动列出，不保证任意格式可播。「停止」暂停并退回开头；「断开试听」会关闭输出。切换输出和系统设备变动时旧播放关闭，不自动切换到系统默认。该路径不是录音、伴奏实时路由或耳返。
- 新 Windows 选择面板是一个供主机架挂载的**只读**入口，未写入冻结包。主动点「刷新设备」后，按输入和输出独立列出 Windows 报告的活动端点。内建麦、耳麦输入、扬声器、耳机/外接音响和数字输出是否出现，取决于系统和驱动。名称来自驱动，类别是提示，不用于推断物理内建、权限或声卡时钟。选择只保留在本次列表，不启动声音；刷新、离开或收到拔线/拓扑失效时清空，不回落到默认端点。

## 接线与边界

默认 Windows 桌面目标已链接 `endpoint_inventory_windows.cpp`；挂载 `WinDevicePickerPanel` 不需要打开实验开关。构造与显示不触发扫描，刷新按钮才运行元数据 worker。父页面离开或收到可信设备变化回执，须在消息线程调用 `invalidateDeviceInventory()`。该面板不自行订阅系统设备事件，若宿主未接通知，只能通过手动刷新清除陈旧选项。目录访问失败时不可重用旧列表；仅知道目录可读并不能推断麦克风隐私授权。

现有离线播放后端的 JUCE 接口按其私有扫描表中的名称创建设备，不能将此面板的友好名、序号或组编号传进去。不做模糊匹配。后续需实现一个只读目录签发、当前会话限定的精确播放端点证据，并在独立输出所有者内用 `IMMDeviceEnumerator::GetDevice` 按所选 ID 重新确认 eRender、ACTIVE 和当前代次；只有用户明确按播放后才激活。复用输出保护和对齐播放器，验证停止、切换、拔线静音/关闭及不回落默认；值守监听、麦克风捕获和跨设备时钟则另行验收。配对检查及实验授权未改。

依据：[活动端点筛选](https://learn.microsoft.com/en-us/windows/desktop/api/Mmdeviceapi/nf-mmdeviceapi-immdeviceenumerator-enumaudioendpoints) · [Windows 设备形态属性](https://learn.microsoft.com/en-us/windows/win32/coreaudio/pkey-audioendpoint-formfactor) · [精确端点 ID](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nf-mmdeviceapi-immdevice-getid)。

## 验证

Linux 合成数据覆盖内建、蓝牙耳麦、外接扬声器、USB 与 HDMI，验证独立输入/输出、重名、错误方向、未知容器、权限失败、迟到刷新、拔线失效、不自动选择和旧实验配对的回归。隔离的 JUCE 窗口只注入模拟目录，覆盖真实控件选取与失效。Windows SDK 翻译单元和惰性样例已交叉编译为 Windows x64，不等于原生 MSVC 或真机验证。原生 Windows x64 Developer Command Prompt 复验（只编译、链接并运行惰性假数据）：

```powershell
cmake -S tests/rack/windows_device_picker_msvc -B build-win-picker -A x64
cmake --build build-win-picker --config Release
ctest --test-dir build-win-picker -C Release --output-on-failure
```
