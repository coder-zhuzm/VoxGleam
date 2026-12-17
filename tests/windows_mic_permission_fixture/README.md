# Windows 麦克风许可协调器（隔离夹具）

仅在本目录手动构建。协调器使用串行送入的合成回执，不是 PermissionSource；不修改 Broker、工作台或打包。不会激活设备、注册真实监听、调用系统授权或采集。

- 只有显式请求后，同一请求、同一应用/用户/能力对象/监听/页面/设备目录/实例/策略代次的终态 Allowed，再经单独发起的当前状态读取 Allowed，才返回一次合成观察。监听事件只失效，不升级。新读数不复用旧观察。
- 取消、超时、通知或换代使当前结果不可用，但不会假定系统请求已结束。旧请求返回终态前不发下一次；重复或错序回执不影响当前请求。
- 代次及串行事件顺序均由调用方提供；本夹具没有校验实际 WinRT 对象、事件源、挂起/恢复通知或目标进程签名。即使类型编译通过，也仍须按 [Windows 许可门槛](../../docs/acceptance/D6-windows-recording-permission-gate.zh-CN.md)走真机矩阵。

合成验证：

```sh
cmake -S tests/windows_mic_permission_fixture -B build/vg-win-permission
cmake --build build/vg-win-permission
ctest --test-dir build/vg-win-permission --output-on-failure
```

原生 Windows x64 VS 开发终端（需 Windows SDK 与 C++/WinRT 头）：

```powershell
cmake -S tests/windows_mic_permission_fixture -B build/vg-win-permission -A x64 -DVOXGLEAM_CHECK_WINRT_PERMISSION_TYPES=ON
cmake --build build/vg-win-permission --config Release
ctest --test-dir build/vg-win-permission -C Release --output-on-failure
```

SDK 目标是仅含未求值表达式的对象库，CTest 只运行不链接 SDK 的合成目标。
