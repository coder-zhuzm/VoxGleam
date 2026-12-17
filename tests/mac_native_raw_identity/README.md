# 普通 RAW 写入器的可选身份交接

从现有 raw_input::Take 启动，复用 StemTake 的队列、非实时样本打包和正向停止／关闭。特定 Mac 客户端将来可通过核心 Bridge 提供已明确选中的持有目录描述符，换用此非覆盖发布后端。当前界面没有传入该许可，普通录音与恢复分支不变。长录音照常保存，超过 180 秒不发可选分析回执，而不是截断录音。

夹具用实际核心录音状态机、合成 PCM 和已有只读快照检查，不打开设备、不申请系统权限。测试目录须为空的本机私有目录；Apple Silicon 要求本地 APFS。

    d="$(mktemp -d)"
    c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I. tests/mac_native_raw_identity/producer.cpp -o "$d/check"
    mkdir "$d/test"
    "$d/check" "$d/test"

真实 UI 仍须保留主动点击、分析工程不覆盖、迟到回执拒绝及麦克风权限验收。此改动没有增加 UI、自动导入或默认启用入口。
