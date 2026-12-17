# Mac 真机验收：保存干声后诊断

适用 Apple Silicon、macOS 27 的 **VoxGleam Rack Capture Test**。普通客户端默认没有这个入口。只在独立试装应用中验，不替换现有安装，也不更改 Gatekeeper 设置。

[原生 CI](https://github.com/coder-zhuzm/VoxGleam/actions/runs/50016976858) 已通过完整应用开窗、正常退出、合成录音保存交接与过期结果拒绝。下列内容需要实体设备，当作待验清单，不是通过记录。

## 用固定源码构建

使用 [测试对应的源码修订](https://github.com/coder-zhuzm/VoxGleam/commit/718458b1f160cda81f418782af956ed90b81b29e) 和 JUCE `d6181bde38d858c283c3b7bf699ce6340c050b5d`。在这份源码目录中执行，JUCE 指向已检出该修订的本地目录；使用新构建目录。需要 Xcode、CMake 和 Ninja。

```sh
JUCE=/absolute/path/to/juce
test "$(uname -m)" = arm64 &&
test "$(git -C "$JUCE" rev-parse HEAD)" = d6181bde38d858c283c3b7bf699ce6340c050b5d &&
cmake -S . -B build-mac-saved-take-proof -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0 -DCMAKE_OSX_SYSROOT=macosx \
  -DVOXGLEAM_BUILD_DESKTOP=ON -DVOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP=ON \
  -DVOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL=ON \
  -DVOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT=ON \
  -DVOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP=OFF -DVOXGLEAM_BUILD_MAC_LIVE_LAB=OFF \
  -DVOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE=OFF -DVOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER=OFF \
  -DVOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE=OFF -DVOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD=OFF \
  -DVOXGLEAM_ENABLE_DESKTOP_SMOKE=OFF -DVOXGLEAM_JUCE_SOURCE_DIR="$JUCE" &&
cmake --build build-mac-saved-take-proof --target VoxGleamDesktop --parallel 3
```

构建结果位于 `build-mac-saved-take-proof/apps/desktop/VoxGleamDesktop_artefacts/Release/VoxGleam Rack Capture Test.app`。不含 Developer ID 公证，不以关闭安全检查代替签名验收。

## 验收

1. 打开试装应用。在分析页载入一段非私密本地干声，记下选区。可先做一处未保存的编辑，确认切入录音不会径自丢弃编辑，再按界面指引保存一个测试副本或取消操作。
2. 在录音页明确选择内建麦克风及所用通道。另测一次耳机麦；若设备因采样率或输入格式不可选，记录 UI 原因，不切换系统默认值绕过。
3. 用系统目录选择器选一个专用、新建的本机 APFS 私有目录。比如 `mkdir -m 700 "$HOME/VoxGleam-Takes-Proof"`（如果目录已存在，改用新名称，不修改旧目录权限）。目录由本人拥有，无扩展 ACL，路径不经过符号链接。
4. 需要时按界面授权。**仅授权、选设备或选目录不应开录。** 明确点「开始录音」录 8–12 秒，停止并成功保存；应生成新目录及其 `raw.wav`。另做一轮“取消录音”，确认取消的本次录音不出现诊断入口。若验证拒绝权限，用 macOS 正常提示或系统设置，不重置全局权限。
5. 对已保存的一轮，点「录音诊断 → 使用本次录音」，手动选约 5 秒，点「诊断选段」。只应得到侧栏读数，不自动播放、导出或替换分析工程。可在诊断前后运行 `shasum -a 256 "/实际路径/raw.wav"`，两次摘要应一致。点「返回录音」，再回分析页，原工程和选区应仍在。
6. 记下系统版本、输入类型、采样率、录制保存、侧栏诊断和返回结果。若失败，提交报错文本与触发步骤即可；无需上传录音。

录音快照上限 180 秒，单次诊断选段最多 30 秒；这不是录音时长上限。此清单不涉及耳返、伴奏、推流或现有客户端升级。
