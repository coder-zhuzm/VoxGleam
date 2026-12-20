# 无麦克风的时间线试听样例

给 Apple Silicon / macOS 27 的独立 **Timeline Audition Preview** 准备一份本机登记的测试素材。工具只写固定的合成立体声样例，使用真实工作区、素材登记、目录核对和试听准备代码；不启动产品、不枚举设备、不播放或录音。不是导入工具：不接受任意音频、路径、项目键或登记记录。

**先在仓库根目录编译。** 测试工具不是安装包，独立于普通客户端：

```bash
qa="$(mktemp -d)"
xcrun clang++ -std=c++20 -arch arm64 -mmacosx-version-min=27.0 -O2 -Wall -Wextra -Werror -pthread \
  -I. -Icore/dsp/include ops-review/mac-timeline-marker/marker.cpp -o "$qa/marker"
```

**仅做自动验证：** 在全新私有临时目录运行，不接触账号的项目。两次执行分属不同进程：第二次重新打开工作区，在独立登记库校验 RAW/Wet 两个原始文件，走真实选区、渲染和准备；只允许假输出，开流视为失败。这一模式生成的目录不能直接被正式应用打开，也不要挪到另一个工程。

```bash
d="$(mktemp -d)"
(cd "$d" && "$qa/marker" --create-isolated && "$qa/marker" --verify-isolated)
```

**需要人工实听时：仅在专用、干净的 Mac 测试账号**执行以下两条。先确认当前是可用于测试的独立账号，不要用日常账号、sudo、环境变量 HOME 重定向或网络磁盘。必须在该账号真实的 Application Support 执行；工具只创建全新的固定子目录，如果同名目录已存在则拒绝，不读取、合并、覆盖或清理旧工程。失败时不会自动清理；不要为了重试删除已有项目。

```bash
(cd "$HOME/Library/Application Support" && "$qa/marker" --create-for-disposable-mac-account)
(cd "$HOME/Library/Application Support" && "$qa/marker" --verify-disposable-mac-account)
```

同一账号内，打开[独立试听版](../mac-timeline-audition-local-build/README.zh-CN.md) → 剪辑工作区 → 打开已有工作区。点击选择已登记素材，打开目录选择器后按 **⌘⇧G**，输入 `~/Library/Application Support/VoxGleam Timeline Preview/Stereo Marker 48k`，选择目录本身，再点「用已确认素材新建剪辑」。普通 WAV、复制的目录或从另一台 Mac 搬来的 ZIP 不能代替这个流程。

先把耳机音量调低，选择明确的双声道 48 kHz 输出；选定区间 **0 至 288000 帧**（结束帧不含），准备后再按播放。预期 6 秒：**静音 → 左 440 Hz → 静音 → 右 660 Hz → 左右同时 → 静音**，每段 1 秒，边沿 10 ms 淡入淡出，每个活动声道峰值约 −24 dBFS。左右单独出现时应只听见对应侧；如启用了系统单声道辅助功能，不能据此判定左右声道。准备、隐藏后恢复窗口、拔掉设备不应自行出声。自动检查不代替真机听感和设备切换验收。

可选回归（Python 3.8+）：在仓库根目录运行 `python3 ops-review/mac-timeline-marker/check.py "$qa/marker"`，全程只用新的临时目录。独立检查左右频率、静音、峰值和淡入淡出，另验冷重开、重复创建不改原文件，以及复制全部文件后不能冒充原始双轨。
