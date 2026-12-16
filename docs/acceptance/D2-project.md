# D2 本地工程保存与重开验收

Linux 原生 JUCE workstation（隔离 Xvfb）已经通过工程保存/打开处理入口。精确恢复 48 kHz 声音的 72,000…504,000 帧（9.000 秒）、目标及中文相对路径。旧偏好只作历史显示，设备未打开，试听没有自动恢复或播放。新文件发布不得覆盖现有工程。源 WAV 内容 SHA‑256 不变。

脚本同时拒绝路径穿越、绝对路径、音频缺失、设备名、重复/未知字段、未知版本、过大文件、非法范围、符号链接和已变化的源版本（11 类），以及目录外源音频和同名保存。没有复制音频或写外部目录权限。

运行方式：打开 `VOXGLEAM_BUILD_DESKTOP` 和 `VOXGLEAM_ENABLE_DESKTOP_SMOKE`，在已验证的隔离 X11 测试显示运行 `python3 tests/desktop/project_smoke.py <native-app> <synthetic-wav> <new-test-directory>`。测试实际程序的工程处理路径，测试参数只代选本地文件路径；并未测试系统原生文件选择器、Windows UI 或录音设备。
