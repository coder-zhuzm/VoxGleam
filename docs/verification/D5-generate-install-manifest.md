# D5 · 开发方生成并核对候选安装清单

这个工具只把**同一次独立审过的第一方构建**转换成 C++ reader 接受的
[`VGINSTALL1`](D5-install-layout-manifest.md)。它不制作安装包、不运行 worker 或
插件、不发布、不改变验收 ZIP，也不授予扫描、运行或配置权限。

## 必须准备的独立输入

1. 由构建方明确选定的受控暂存根，按目标放好固定的插件目录和 worker 槽位。
   不能用用户安装目录或来源未知的 ZIP 逆推出“信任”。
2. 在暂存根外独立保留的审核 JSON，以及**在这次生成前**已确认的 JSON SHA-256。
   审核应绑定目标、源码提交、版本、构建 ID，以及每个已审文件的大小和 SHA-256。
   不从当前选中目录临时计算一份审核记录，再用它批准同一目录。
3. 从构建记录另行取得并明确输入目标、版本、源码提交和构建 ID。相同源码提交
   不代表同一构建。逐项核对已有审核，实际读到的字节不会变成新的审核事实。

审核记录为 UTF-8 JSON。下面是惰性 Windows 测试输入示例，哈希对应三字节文本，
不是发行物：

```json
{
  "schema": 1,
  "kind": "voxgleam-reviewed-d5-build",
  "target": "windows-x64",
  "version": "0.1.0",
  "source": "3333333333333333333333333333333333333333",
  "build": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
  "parts": {
    "binary": {
      "build": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
      "size": 3,
      "sha256": "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
    }
  },
  "worker": {
    "build": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
    "size": 3,
    "sha256": "268f277c6d766d31334fda0f7a5533a185598d269e61c76a805870244828a5f1"
  }
}
```

Mac 另需 `parts.plist`，可明确列入 `pkg-info`、`code-resources`；实际出现的包内
文件必须恰好是已审成员。审核 JSON 不接受自定义路径、批准字段或重复键。
Windows/Mac 相对位置由布局固定。

## 显式生成

在隔离的开发构建环境选择两个**不存在**的输出路径，均放在暂存根之外：

```sh
(
  set -C
  python3 -B scripts/release/d5_install_manifest.py \
    --build-root "$CONTROLLED_BUILD" \
    --review "$REVIEW_JSON_OUTSIDE_BUILD" --review-sha256 "$REVIEW_SHA_RETAINED_EARLIER" \
    --target "$REVIEWED_TARGET" --version "$REVIEWED_VERSION" \
    --source "$REVIEWED_COMMIT" --build "$REVIEWED_BUILD_ID" \
    > "$NEW_MANIFEST_PATH" 2> "$NEW_MANIFEST_SHA_RECORD"
)
```

成功退出后，stdout 是 LF 结尾的规范清单，stderr 只有
`manifestSha256=<64 位小写十六进制>`。把清单和后者**分别**交部署方留存，部署方经可信
路径取得摘要及同一构建元信息后再使用 C++ reader。不要把旁边的摘要当成自我证明。
任何输入拒绝都不输出清单或摘要；命令或输出管道失败时，不使用可能遗留的空文件。

脚本只量测指定包内已审成员和固定 worker 槽位，拒绝链接、未知成员、混合构建和
大小/摘要不符；对已打开文件和路径在读取前后重核身份并检查包结构变化。Windows
使用明确不跟随 reparse 的 Win32 句柄核对卷、file ID、大小、链接数和同源时间；
不会为了接受 .exe 文件而删掉身份比较，也不回退到普通路径读取。它不抗本机
有意的文件竞争，也不自行证明代码签名、架构正确、构建来源或发行许可。

## 惰性端到端测试

```sh
g++ -std=c++20 -O2 -I. -Wall -Wextra -Wpedantic -Werror \
  tests/rack/vst3_generated_manifest_fixture.cpp -o /tmp/vg-generated-manifest-reader
VG_D5_MANIFEST_READER=/tmp/vg-generated-manifest-reader \
  python3 -B -m unittest discover -s tests/release -p test_d5_install_manifest.py -v
```

测试用两个固定布局的惰性数据，对照独立已知 SHA 与实际 C++ reader；篡改清单会被
拒绝。没有提供 probe 时，Python 验收仍运行，C++ 交接单项显式跳过。
