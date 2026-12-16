# D4 · Windows 只读端点选择与复核契约

`core/rack/wasapi_catalog.hpp` 提供 Windows 录入／输出端点目录。工作台原有「刷新设备」和 CLI 仍只报告数量。新目录不是设备选择界面，不打开音频流，也不把候选呈现为可用、空闲或已连接。

## 身份与范围

- 逐个确认录入／输出方向和 Active 状态；通过只读属性读取 PnP 容器、友好名称与可选的 Windows StableId。候选必须是同一有效容器内两个不同端点。空／系统容器、重复当前 ID、重复 StableId、错误方向、已失效状态或关键属性不明皆不用于选配。同名端点各有不同界面编号；选择保存的是不解析、区分大小写的端点身份，而非名称或编号。数量报告可以含尚无稳定身份的同组候选。
- [Microsoft 对端点 ID 的说明](https://learn.microsoft.com/en-us/windows/win32/coreaudio/endpoint-id-strings)区分普通 `GetId` 与 Windows 11 24H2 起可用的 [StableId 属性](https://learn.microsoft.com/en-us/windows/win32/coreaudio/pkey-audioendpoint-stableid)。StableId 可能缺失或变化；即使存在，也不跳过复核当前安装 ID。普通 ID 不冒充长期稳定身份。
- Windows 10／较早 Windows 11 或未提供 StableId 的端点，只有调用者明确建立存活的 `CatalogSession` 才可进入会话限定候选。选择和复核须使用同一会话租约；不能跨会话保存、恢复、默认切换或自动重连。吊销或销毁所有者会立即使旧租约、选择和绑定失效。未来的真实设备所有者必须在拓扑、默认或设备计划变化时明确吊销；本切片不注册设备通知或启动任何设备。
- 显式 `choose` 后，`revalidateSelection` 会重新枚举、复核稳定身份（若有）、本次 `GetId`、方向及容器。任何身份改变要求重新选；不会用同名设备、其他输出或默认端点替代。失败返回无结果，不写 OS 设置、不记录端点字符串、显示名称或容器 UUID。只读探针仍只输出数量或固定阶段与 HRESULT。

## 非保证项

[Windows PnP 容器](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/devpkey-device-containerid)是设备节点分组元数据。相同容器不证明两个通道共享采样时钟，也不证明真实硬件类别、独占状态、格式支持或可开始录音。将来实际流启动仍需要独立用户确认、在设备所有者线程序列化复核、实际格式及通道确认、无默认回退、失败静音，以及 R2 真机验收。当前结果仅为元数据绑定，不能用它解锁 `RouteGate` 或宣称占用状态。

## 验收

`vg_wasapi_catalog` 使用合成注册表覆盖同名端点、跨组／反向、重命名和排序改变、当前或稳定 ID 改变、无效容器、断开、重复／模糊 ID、会话限定回退、租约吊销、旧运行无法续用和不降级。Linux 运行的是合成数据。独立 Windows x64 只读探针可交叉构建；本轮未调用真机音频设备。StableId 属性键来自 [Microsoft SDK 的 mmdeviceapi.h](https://github.com/microsoft/win32metadata/blob/main/generation/WinSDK/RecompiledIdlHeaders/um/mmdeviceapi.h)，无需新 SDK 导入库即可请求此可选属性。
