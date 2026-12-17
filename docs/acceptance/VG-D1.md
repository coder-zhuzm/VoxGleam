# VoxGleam D1：长 WAV 只处理选中区间

在 48 kHz 的 180 秒单声道 WAV 中，从第 60 秒开始选 20 秒：

~~~sh
voxgleam audition --input vocal.wav --out audition01 --goal clarity --seed 42 --start-frame 2880000 --frame-count 960000
~~~

帧从 0 开始，区间不包括结束帧。干声长度上限为 180 秒；8 秒有效人声门槛不变。44.1 kHz 时每秒 44100 帧。拆成 analyze 和 render 时要在两条命令带同样选区。双声道 WAV 必须明确指定 --channel 0（左）或 1（右）；不做平均混音。环境声需要另录的同采样率单声道 WAV，最长 30 秒。输入为 RIFF PCM16/24 或 float32、44.1/48 kHz；不支持 RF64、非单/双声道、压缩与自动重采样。

CLI、应用共用 C++20 头文件 core/use_case/offline.hpp。应用在工作线程先 inspectWav(path)，取 SourceInfo（采样率、声道数、总帧数、revision），再构造 Request，传入 expectedRevision、range 和所选 channel，调用 execute(request, token)。检查 Outcome.status，成功才加载新会话，取消或失败不切换现有试听。路径是原生 filesystem::path，不需要 CLI 进程或 shell；UI 负责防止旧工作消息覆盖新一轮。

- 只读源 WAV。检查有限数量的 RIFF 头/块边界，再定位并分块解码选区；不会处理选区之外的音频。未选区的失真或非法 PCM 不会纳入本次分析。
- 探查与执行间以及返回前核对文件大小、修改时间；请求携带的修订还包含采样格式和布局。两步流程的规范化报告绑定选区/声道、源长度/大小/时间与选区实际 PCM 指纹，错配拒绝。修订用于意外变化检查，不替代有意伪造、网络共享锁或完整文件数字签名。
- 新会话先使用同一父目录中的独立 staging，完成并通过校验后原子移动，绝不替换已有目录。既有 analyze → render 使用单文件原子发布，只有完成标记 levels.json 出现后才算可盲听；进程硬崩溃可能留下不完整会话，须换新目录。取消是协作式：读、分析、计量和写入检查停止信号；一旦进入短暂的提交阶段，就等待发布结束以防半套结果。
- 使用 Linux renameat2、Windows MoveFileExW 或 macOS renamex_np 的不覆盖语义；不支持该语义的文件系统明确失败，不回退为可能覆盖的复制。受限网络共享未验。

## 云端回归

- 44.1 与 48 kHz 各一个 180 秒 float32 源，只选择 20 秒。选区前后相邻的各一个非有限样本均不影响选区，选区每条输出 WAV 与相同独立 20 秒素材逐字节一致。原始 SHA‑256 和修改时间完全不变。
- 左声道是相同素材、右声道静音：左声道的试听文件与单声道对照一致，右声道给补录诊断；拒绝未选声道、非法声道及跨声道报告。另用干净长源验证 180 秒可分析，多 1 帧则拒绝；环境声超过 30 秒也拒绝。保留错起点、错长度、越界和整数上边界检查。
- 调用真实 C++ API 对错误修订、预先取消、工作中取消以及两个并发写入同一新目录做回归。取消不发布目标目录，竞态只允许一方成功。
- Linux JUCE 合成回归：在 180 秒 WAV 上，从 20–40 秒拖右边到 50 秒，保持 20–50 秒；再拖过 30 秒旧上限、框内平移到文件头尾、按 Esc 取消、点击最后一帧、精确选区保存及同工程重开。见 `tests/desktop/wave_selection_fixture.cpp`（独立 JUCE 可执行文件，参数为全新空测试目录，不接硬件）。
- 以上不是 Windows 原生、真实唱段偏好、Studio One 或声卡实测。D1 未改变 VST3 处理链。

~~~sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure -R vg_long_selection
~~~
