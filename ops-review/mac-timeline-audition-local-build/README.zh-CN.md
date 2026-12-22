# Mac 时间线试听与湿声另存：本机构建

独立的 **VoxGleam Timeline Audition Preview** 可以把剪辑选区里的湿声另存为新的立体声 PCM24 WAV。另存不需要录音、选择输出设备或先试听；不会混入干声或伴奏，不覆盖原轨。这不是普通客户端或 Rack Capture Test。

## 构建

在包含**新版脚本**的仓库根目录，用 Apple Silicon 原生终端执行。需要 macOS 27.x、已配置的完整 Xcode 27.x（macOS 27 SDK）、CMake ≥ 3.24、Ninja 和 Git；不需要 sudo、响度库或开发者证书。多个 Xcode 可用 `DEVELOPER_DIR` 指定。

```bash
bash ops-review/mac-timeline-audition-local-build/build.sh --check
bash ops-review/mac-timeline-audition-local-build/build.sh --build-only "$HOME"
```

第一条只核对工具链，不联网、不创建目录；请确认输出的 **VoxGleam 源码锁定为 `f159867eaef3742a1a3eba7ae2a22fcfed57898a`**。第二条从官方仓库分别下载并核对[该版本源码](https://github.com/coder-zhuzm/VoxGleam/commit/f159867eaef3742a1a3eba7ae2a22fcfed57898a)和 [JUCE 8.0.8](https://github.com/juce-framework/JUCE/commit/d6181bde38d858c283c3b7bf699ce6340c050b5d)，只在指定的已有父目录下新建独立目录。旧包和当前检出的未提交代码不参与构建。

最后的「构建并核对成功（未启动）」和完整 `.app` 路径表示：应用标识、可执行文件、arm64 架构及无麦克风用途声明已核对。脚本不安装、不启动、不访问音频设备，不做 Developer ID 签名或公证；Apple 工具链可能附加本地临时签名。请使用输出路径里的应用，不要误开旧包。要复现不带湿声另存按钮的旧版，请使用[旧脚本及说明（源码锁定 `915000f`）](https://github.com/coder-zhuzm/VoxGleam/tree/f159867eaef3742a1a3eba7ae2a22fcfed57898a/ops-review/mac-timeline-audition-local-build)。

## 不接设备，验证另存

1. **准备素材。** 有本机已登记的干湿轨：打开上述应用 →「剪辑工作区」→「打开剪辑工作区」→「选择干湿轨素材…」，选择已登记的素材目录；用已确认素材新建剪辑，或打开与素材匹配的已有剪辑工程。没有素材时，在**专用、干净的本机测试账号**按[六秒左右声道样例](../mac-timeline-marker/README.zh-CN.md)的账号模式创建并验证样例，再在同一账号打开。样例不是长录音；隔离模式、复制的素材目录或单独一个 WAV 都不能代替登记。
2. **准备输出目录。** 在本机可写 APFS 卷上新建一个当前用户独占、权限恰为 0700、没有扩展 ACL 的空目录。若主目录在本机 APFS 上，可运行以下命令；记下完整路径，`ls -lde` 不应列出 ACL 条目。不要使用网络盘、同步目录或更改旧目录权限。

   ```bash
   out="$(mktemp -d "$HOME/VoxGleam-Wet.XXXXXXXX")" && printf '%s\n' "$out" && ls -lde "$out"
   ```

3. **输入范围。** 在「起始帧（含）」「结束帧（不含）」填工程时间线上的绝对帧号。六秒 48 kHz 样例填 **0、288000**。验证 **>180 秒**需要足够长的已登记工程，例如从 0 开始、至少 181 秒的 48 kHz 工程可填 **0、8688000**。试听的 180 秒上限不适用于另存；范围仍须在工程内，且输出不超过标准 RIFF WAV 上限。
4. **直接点「另存湿声选区…」。** 不用点「选定试听区间」、选输出或准备播放；如果正在播放，先暂停。在保存框按 **⌘⇧G** 前往第 2 步的目录，用新名字 `wet-check.wav` 保存。保持窗口打开，等待「选区湿声已另存。」。导出保留**选区内**各片段的相对位置和片段间静音；WAV 的第 0 帧就是选区起始帧，且不含供 DAW 自动对齐的项目时间戳。已存在的同名文件不会被替换。若选择取消，用「取消另存」或保存框的「取消」；若提示「已写入所选目录，当前路径未确认」，先核对原来选择的目录，不要当作失败再次导出。
5. **核对结果。** 在创建 `out` 的同一个终端执行 `/usr/bin/afinfo "$out/wet-check.wav"`。完整六秒样例应为 48 kHz、双声道、24 位 PCM、288000 帧；长选区的帧数应为「结束帧 − 起始帧」。这能验证文件格式与长度，不能代替扬声器、耳机、拔插或真实听感验收。

## 导入 Studio One 6：对齐选区起点

如果 VoxGleam 和 Studio One 使用同一个时间原点，记下导出起始帧与工程采样率，把导入后的事件起点放在 `起始帧 ÷ 采样率` 秒处；不要把非零起点选区默认放到歌曲开头。用相同采样率并关闭时间拉伸做位置核对。

可用六秒 48 kHz 样例核对：导出 `48000` 至 `240000` 帧（不含结束帧），应得到 192000 帧（4 秒），每秒依次是左声道、静音、右声道、双声道。在 48 kHz 的 Studio One Song 中，右键导入的音频事件 → **Spot** → **Timebase: Samples**，把 **Start** 设为 **48000**。若使用秒作时间基准，在同一时间原点填 **1.000 秒**。对照完整样例确认位置。[PreSonus 的 Studio One 6 Spot 演示](https://www.youtube.com/watch?v=-LgFbgNNgQM)。已验证 WAV 的选区相对位置，尚未在 Studio One 6 实测导入。

如需试听，再选择明确的输出设备及不超过 180 秒的范围，确认并准备后按「播放」。[试听应用的设备范围与操作边界](../../tests/desktop/timeline_audition_preview_mount_plan.md)
