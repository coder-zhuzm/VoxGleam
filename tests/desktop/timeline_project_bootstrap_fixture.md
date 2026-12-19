# 独立 Mac 剪辑工作区

默认关闭。只管理一个独立的剪辑工作区（可另存多份 .vgedits 和确认多组已登记素材）。不修改旧 .vgproject，不启动设备，不重建已有录音登记，不自动扫描。

1. 在 apps/desktop/main.cpp 中与机架按钮同一导航层加「剪辑工程」，仅编入启用 VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT 的独立 Mac 配置。在仍有录音或设备未释放时不得进入，也不要进入现有 enteredRack。
2. 页面显式选择「创建剪辑工作区」或「打开剪辑工作区」才在 app 生命周期内的懒建 Worker 上调用 mac_timeline_project_bootstrap::run(Action, stop_token)；退出或换项目撤销对应 stop_token。
3. 仅在 ready、同一页面请求和原试听/录音路径已释放时，在 JUCE 消息线程调用 mount(*result.project, worker)。离开页面先 Workspace::retire()。不要让后台结果自动打开新页面。
4. 后续显式录音登记用同一个已打开的 Project key、catalog 和 writer 适配器；与打开剪辑页分开。原始输入目录不能当登记目录；未登记的旧目录不反推。
5. exists 保留当前工作区，只提供显式「打开」。syncUnconfirmed / createdDuringCancellation 可能已生成，不当作没写入，不自动重试。权限、卷、目录、身份不合格时关闭入口，不回退其它位置。

Mac 路径来自有效账户，不使用 HOME。只在已有 Library/Application Support 下显式创建固定的 VoxGleam Timeline Preview；打开未初始化目录不创建。独占发布 workspace-v1 组，内含 0600 project.key 和本机 0700 paired-catalog。描述符原位复查；校验和只检查损坏，不防相同 UID 的任意写入。

    c++ -std=c++20 -pthread -O2 -Wall -Wextra -Werror -I. -Icore/dsp/include tests/desktop/timeline_project_bootstrap_fixture.cpp -o /tmp/vg-bootstrap
    /tmp/vg-bootstrap "$(mktemp -d /tmp/vg-bootstrap.XXXXXX)"

fixture 使用真实冷进程和临时私有目录，验证持久 key、独立 catalog、拒绝链接/损坏/覆盖及串行队列；不启动真实 Workbench、音频设备或账号目录解析。
