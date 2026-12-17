# D1：长 WAV、共享用例和同步试听
- 试验：在 44.1/48 kHz 各做 180 s 单声道 WAV，选择 20 s；选区外放入故意的非有限样本。生成输出与独立 20 s WAV 同输入的比较音频逐字节一致，原文件 SHA256 和 mtime 不变。
- 同样验证立体声的显式声道：有内容的左声道和已知单声道夹具产生相同结果，静音右声道返回需补录；不选、越界选择禁止继续。报告或源版本漂移、取消、同名并发均测试。
- 播放器只持有内存中的 1–4 路等长单声道，始终同一个帧游标；切换使用约 8 ms 线性淡化，重复点击不会重启播放。回调不读文件、不分配缓冲或等待 UI。
- 验收：Linux Release CTest 7/7，包括长选区、既有 CLI、DSP、分配、重放、选中导出；单独播放器 ASan/UBSan 通过（LeakSanitizer 未验）。这不能证明 Windows 声卡/宿主兼容。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
# optional separate browser manifest regression
node --test tests/viewer/manifest.test.cjs
```

CLI 精确选区以帧为单位，零开始，最长 180 s：
```sh
./build/voxgleam audition --input 180s.wav --out run01 --start-frame 96000 --frame-count 960000 --goal clarity --seed 42
```
示例为 48 kHz，从 2 s 开始选 20 s。立体声加 `--channel 0`（左）或 `--channel 1`（右）；不会自动混合。输出是选区而非整首。真实 Windows 路径及实际第三方音频接口边界另行验收。
