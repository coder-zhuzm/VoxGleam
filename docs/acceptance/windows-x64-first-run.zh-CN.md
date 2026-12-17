# Windows x64 首次验收（内部候选）

适用：冻结源码 `bd1e3a741887` 的桌面 ZIP，包含 `VoxGleam.exe` 和同目录 `ebur128.dll`，不包含 VST3。GitHub Windows Server 2022 已原生验证解包、桌面启动和退出、独立 CLI 的合成试听；未验证目标 Win10/11，不是签名发行版。

1. 从获准的 GitHub Releases 草稿下载 ZIP 和 SHA256SUMS；比较 PowerShell `Get-FileHash .\VoxGleam-0.1.0-windows-x64-bd1e3a741887-desktop.zip -Algorithm SHA256` 和可信摘要。完整解压到新目录，把 EXE 和 DLL 留在同一目录。若 SmartScreen 或防护软件拦截，不要关闭防护，把确切提示记下来。
2. 双击 VoxGleam.exe；分析页点「试用合成示例」，选一个空目录，默认选区不要截短。另选空「输出位置」，点「分析与盲听」。只有主动选输出并播放才会开启软件输出；不需要麦克风。
3. 有普通扬声器或耳机，可从「刷新输出设备」选它，切换 A/B 后播放。不用应用输出时，从刚选的输出目录进入 `VoxGleam-…`，用系统播放器只打开 A.wav、B.wav 等；选定前别打开 reveal.json。该冻结版本没有单独的 Windows「复制试听目录路径」按钮。
4. 选字母→「选择并揭晓」→「导出所选」，确认新目录的 selected.wav，原 WAV 不改。选无偏好，不应生成所选导出。改变选区，保存 .vgproject，完全退出再打开，并从空白工作台重开工程确认选区恢复。

仅做离线工作台首验。Studio One、Routist R2、OBS、插件、实时和长时稳定性不计入本轮；不改系统安全或音频默认设置。
