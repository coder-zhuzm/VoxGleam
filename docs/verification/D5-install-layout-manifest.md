# D5 · 安装布局清单（未接入发布或扫描）

这是第一方插件布局的只读声明，不是安装回执、扫描审批或执行凭据。D8
[发布兼容性清单](../acceptance/D8-release-compatibility-manifest.md)仍不包括
VST3，[私有构建核对](D5-file-identity.md)也不是可分发 worker 的信任根。开发方可用
[独立生成器](D5-generate-install-manifest.md)创建候选清单；默认构建和发布不调用它，
现有验收包不包括本清单。

## 独立锚先于解析

[解析器](../../core/rack/vst3_install_manifest.hpp)的调用方传入明确选择的清单流，
以及独立保存的预期目标、数值版本、Git 源提交、该次构建的非零 32 字节身份和预期
清单 SHA-256。不要从同一个包内的清单或旁边的 checksum 构造预期锚。清单哈希相同
只证明字节匹配预先锚定的声明，不验证来源签名、实际安装内容或操作系统策略。

- 只接受 `VGINSTALL1`。最多 4096 字节、ASCII、LF 结尾；固定行顺序、单个 ASCII
  空格、十进制大小、规范小写十六进制。未知、重复、缺失、乱序和多余行拒绝。
- 必须依次给出 `target`、`version`、`source`、`build`、`bundle`；随后为
  `part ROLE BUILD-ID BYTES SHA256` 行，最后恰好一条
  `worker RELATIVE-PATH BUILD-ID BYTES SHA256`。
- 每个成员和 worker 的构建身份必须与独立锚完全一致。即便来自同一个 Git 提交，也
  不允许拿另一份构建来混搭；写清单的人必须以真实构建输入为前提。没有检测被信任的
  构建方虚假标注的能力。
- Windows 仅 `binary`。Mac 固定顺序为必选 `binary` 和 `plist`，然后是可选
  `pkg-info`、`code-resources`；成员路径由只读 `BuildRoster` 策略固定。
  worker ≤16 MiB，不能与插件二进制使用同一摘要。

保留相对位置仅用于此未启用的布局契约，**不是当前安装包内容**：

| 目标 | 第一方插件目录 | 隔离 worker（仅文件声明） |
| --- | --- | --- |
| `windows-x64` | `plugins/VoxGleam.vst3` | `tools/voxgleam-vst3-scan-worker.exe` |
| `macos27-arm64` | `VoxGleam.app/Contents/PlugIns/VoxGleam.vst3` | `VoxGleam.app/Contents/Helpers/voxgleam-vst3-scan-worker` |

解析输出分开：相对插件位置和 `BuildRoster` 给人工选择后的只读核验；worker
相对位置、预期大小和摘要仅是另一个声明，独立传递时携带所属清单 SHA-256。
消费两部分时要保留并匹配同一清单摘要。解析器不跟随这些路径、不探测安装目录，
不量测 worker、不产生扫描票据，也不批准配置或执行。未来仍需独立验证打包的 worker
签名、实际文件/加载路径与字节、保留其原生身份，以及在明确批准后领用一次扫描；
不得以本清单跳过场景配置批准。

## 本地合成测试

    g++ -std=c++20 -O2 -I. -Wall -Wextra -Wpedantic -Werror \
      tests/rack/vst3_install_manifest_test.cpp -o /tmp/vg-install-manifest
    /tmp/vg-install-manifest

两套正例的清单摘要由独立 SHA-256 计算固定。结构负例在测试中重算摘要以单独证明拒绝
格式和混合构建。文件交接测试只写三个字节的合成文件并重新核对，不下载或运行 VST3。
