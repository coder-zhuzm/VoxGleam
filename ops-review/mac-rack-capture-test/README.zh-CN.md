# Mac 本机构建：Rack Capture Test（本机脚本待验）

产品源码 ae5056045ce1bc8400ab250dbe751a24bcbcaed6 已通过原生 arm64 编译与空闲开窗、正常退出；未启动任何音频设备。[原生证据](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49978239715/job/154052792512)。本机构建脚本已固定为同一源码，但仍待该脚本自己的只构建验收和负责人放行；不要发给用户。若后续选择合并交付，可一次构建验证「分析试听」与「录音」，不重建之前两个产品。候选变了就重新审核，不使用浮动分支或其他网址。

- 只用现有原生 arm64、macOS 27、已选 Xcode 的 SDK ≥ 27 与 CMake/Ninja/Python。固定已有 JUCE、libebur128 源码 pin，只编译新变体，不拿旧 app 或旧二进制来代验。
- 放行后唯一脚本入口：bash build-voxgleam-rack-capture-test.sh --build-only。脚本与 prepare_local_bundle.py 必须来自同一冻结提交。只在新的 ~/VoxGleam-rack-capture-local.XXXXXXXX 内产生 VoxGleam Rack Capture Test.app，身份 app.voxgleam.desktop.rack-capture-test；完全不启动、安装、录音、试听或请求权限。Ad-hoc 只封印新本机产物，不是付费签名、下载包或发版，不覆盖正常版、旧 Capture Test、工程，不改 Gatekeeper。
- 原生门槛：xcode-27 隔离 HOME，先验 Gatekeeper 开启，放置普通应用、旧 Capture Test 和工程的合成哨兵；核对冻结脚本和精确源码 SHA，按上述唯一入口编译一次。查真实构建缓存与 ninja 命令：Rack Capture ON、Mac Analysis Output ON、standalone raw app 和旧设备页/Lab/预览启动试验 OFF；mac_raw_input.mm 与 mac_capture_bridge.mm 的 ARC 仍限于两文件。核对 app 名、arm64/内置固定 meter 的加载路径、单一预期 mic 用途键及本地封印；比较哨兵 SHA 并再次核对 Gatekeeper。该 job 不开 app、不开设备；已有原生空窗证明或设备假夹具可以作为单独证据，不重复构建或操作 I/O。

需要真机验收时另行批准。正常启动无自动音频：在分析页导入合成 WAV，明确选输出后点击播放，再断开；在同一个 app 的录音页单独验证显式麦克风授权、精确输入/通道、停止后 24-bit PCM 单声道 raw.wav，以及录音中退出或拔线的提示和关闭。分析试听不等于机架监听或推流。普通版与旧 Capture Test 保留，可退出合并版后从 Finder 回去，不用删除或改变安全设置。
