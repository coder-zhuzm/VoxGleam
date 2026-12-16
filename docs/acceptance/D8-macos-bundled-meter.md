# D8 · macOS 27 arm64 本地计量依赖

这是预发布检查，不是安装包、签名或公测。普通 macOS 桌面、CLI、VST3、Windows 和 Linux 默认构建不改行为；新路径仅用于 Apple Silicon 桌面显式 opt-in。

## 准备可信的两个本地产物

- 在有 macOS 27 SDK 的 Apple Silicon 开发环境使用已有 Ninja、Git、CMake 与 Python ≥3.10。只用已经准备好的干净源码。JUCE 对照 D8 原有 pin；libebur128 为 `67b33abe1558160ed76ada1322329b0e9e058b02`（1.2.6）。命令没有下载或安装依赖。
- 已有 pinned dylib 时，跳过下方依赖构建。传入实际普通文件而非 CMake 生成的 ABI/版本别名符号链接。记录已审查构建的 SHA-256，将其作为 `METER_SHA`；脚本不能从文件哈希推断源代码修订。
- 输入桌面 app 必须在编译时绑定唯一的强引用 `@loader_path/../Frameworks/libebur128.1.dylib`。旧版裸名 `dlopen` app 不通过，单纯将库塞入 Frameworks 不能修复。可用另一个 opt-in CMake 补丁生成该 app。

示例：`EBUR_SRC`、`JUCE_SRC` 是已存在的绝对本地路径。以下依赖构建示例使用 CMake 3.31；生成的 .dylib 名称仍须由原生构建确认为实际常规文件。

```sh
EBUR_COMMIT=67b33abe1558160ed76ada1322329b0e9e058b02
cmake -S "$EBUR_SRC" -B out/meter -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0 -DBUILD_SHARED_LIBS=ON -DENABLE_TESTS=OFF \
  '-DCMAKE_INSTALL_NAME_DIR=@loader_path/../Frameworks' -DCMAKE_BUILD_WITH_INSTALL_NAME_DIR=ON
cmake --build out/meter --target ebur128
# 将 METER、METER_SHA 指向上述已审查的普通文件及记录中的 SHA-256。
python3 -B scripts/release/stage_macos.py check-meter --meter "$METER" \
  --meter-commit "$EBUR_COMMIT" --meter-sha256 "$METER_SHA"

cmake -S . -B out/desktop -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0 -DBUILD_TESTING=OFF \
  -DVOXGLEAM_BUILD_DESKTOP=ON -DVOXGLEAM_BUILD_VST3=OFF \
  -DVOXGLEAM_ENABLE_DESKTOP_SMOKE=OFF -DVOXGLEAM_MAC_BUNDLED_METER=ON \
  -DVOXGLEAM_JUCE_SOURCE_DIR="$JUCE_SRC" -DVOXGLEAM_MAC_METER_SOURCE="$EBUR_SRC" \
  -DVOXGLEAM_MAC_METER_DYLIB="$METER" -DVOXGLEAM_MAC_METER_COMMIT="$EBUR_COMMIT" \
  -DVOXGLEAM_MAC_METER_SHA256="$METER_SHA"
cmake --build out/desktop --target VoxGleamDesktop
```

使用已审查、冻结的本地 CMake 和 linker 环境。上面命令不使用 Xcode generator 签名阶段、不运行 `codesign`，也不会改任何系统文件或应用。链接器自带的 arm64 临时签名记录不证明受信，更不证明公证。由编译器和 CMake 设置导出 dylib install name，不能用脚本事后改包内二进制路径。[CMake 生成期 install name](https://cmake.org/cmake/help/latest/prop_tgt/BUILD_WITH_INSTALL_NAME_DIR.html)；[Apple Mach-O 字段](https://github.com/apple-oss-distributions/xnu/blob/main/EXTERNAL_HEADERS/mach-o/loader.h)。

## 暂存和复查

先自行准备冻结的输入目录，根目录只有新 `VoxGleam.app` 与四份 [D8 交付文档](D8-local-preflight.md)。原 app 不应已封装 meter 或含有 `_CodeSignature` 资源；签过的分发包不走该入口。输出的父目录必须已存在，输出本身必须不存在且位于输入目录外。暂存仅在 POSIX 可运行，保留 app 主程序执行属性。此步骤不执行任何输入二进制。

```sh
rev=$(git rev-parse HEAD)
python3 -B scripts/release/stage_macos.py stage --input stage-input --output stage-mac \
  --meter "$METER" --meter-commit "$EBUR_COMMIT" --meter-sha256 "$METER_SHA" \
  --source-commit "$rev" > mac-stage-receipt.json
python3 -B scripts/release/stage_macos.py verify --stage stage-mac \
  --meter-commit "$EBUR_COMMIT" --meter-sha256 "$METER_SHA" --source-commit "$rev" \
  > mac-stage-recheck.json
cmp mac-stage-receipt.json mac-stage-recheck.json
python3 -B -m unittest discover -s tests/release -v
```

每条命令单独核对退出码，只保存成功收据在暂存目录外。若 I/O 中断留下部分输出，不得把它用于分发；向全新的空路径重试，不覆盖原路径。验收脚本允许预期的 Apple 系统库路径作为系统依赖，**不会复制系统库**；检查 app 与 meter 的 Mach-O 依赖表，拒绝其他外部动态库、RPATH、注入环境指令、错架构或弱引用。只检验链接声明，不是恶意二进制审计，也不证明系统级加载安全。Windows DLL 仍按原 D8 检查，不由本工具修改。

## 已测和原生闸门

Linux 下 9 项新黑盒用例和 9 项既有用例通过；合成 Mach-O 能验证布局和拒绝规则，不能证明能启动。Linux 精确 pinned 1.2.6 编译的实际依赖与同一输入做过 ABI 对照：旧路径和显式链接路径得到相同的 -15.0514 LUFS、-12.0357 dBTP；这个结果不是 Mac 原生链接或签名证据。

仍要在 macOS 27 arm64 上用原生 SDK 构建，使用 `otool -L` 独立核对精确绑定，从另一目录启动工具生成的 app（不使用 Homebrew meter 或 DYLD 覆盖），执行导入、响度测量、WAV 导出、退出重开。对一次性副本移除包内 meter，验证没有回退到机器上其他 meter，恢复只用已留证的副本。若 native 构建/加载失败，记录为阻塞，不要用禁用安全策略、外部库注入或照片代替验证。签名/公证、最终封装、分发均为独立批准事项，收据始终为 `distribution: blocked`。
