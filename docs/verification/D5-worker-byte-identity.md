# D5 · 预留 worker 的只读文件核对

`checkInstalledWorkerBytes` 是可选的文件身份核对核心，不是扫码或启动入口。
调用方必须提供用户明确选择的绝对本地安装目录、按独立锚解析的
[布局清单](D5-install-layout-manifest.md)，和这次检查仍应绑定的外部清单 SHA-256。
清单不同就在碰文件前拒绝。只考虑清单规定的、安装根之内的固定相对 worker
位置，不搜索、遍历其他文件，也不回退到 PATH、缓存或另一个包。

它复用 [第一方文件核对](D5-file-identity.md) 对普通文件、大小和 SHA-256
的检查；对同一观察卷上的安装根与文件在只读校验前后核对原生身份。拒绝相对
或别名根、卷根、链接、非普通文件、跨卷、不能获取的身份和不匹配的字节。
Windows 还拒绝 reparse/offline 属性；Mac 要求系统报告本地卷；Linux 仅作为
开发验证，额外限制为 ext 系列、tmpfs 或 XFS，不对任意挂载作本地假设。

成功只表示 `byteMatch`。没有返回路径、句柄或执行凭证，不创建扫描票据，不读
相邻 VST3，也不授权任何功能。它不证明架构文件头、发行者、签名或运行时加载
安全，不持有能锁定未来访问的对象，不抵御本机有意替换再恢复的竞争。正式接入
仍要明确确认并绑定签名安装包、worker 的真实部署/进程身份、平台加载策略和
一次性扫描上下文；现有 Windows/Mac 验收包不包含这个预留 worker 入口。

## 独立验收

    g++ -std=c++20 -O2 -I. -Wall -Wextra -Wpedantic -Werror \
      tests/rack/vst3_worker_identity_test.cpp -o /tmp/vg-worker-byte-check
    /tmp/vg-worker-byte-check

夹具只在临时目录写三个字节，覆盖两个固定相对槽位。符号/硬链接夹具如果平台
权限明确不支持，会打印 SKIP；不将跳过当通过。没有执行合成文件或实际 worker。
