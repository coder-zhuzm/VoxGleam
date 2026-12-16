# 第三方依赖

- [JUCE 8.0.8](https://github.com/juce-framework/JUCE/releases/tag/8.0.8)，固定提交 `d6181bde38d858c283c3b7bf699ce6340c050b5d`，供 VST3 构建使用。JUCE 本身及其许可文件不打包进本项目源码。若未来分发插件，需根据用途复核 [JUCE 许可](https://juce.com/get-juce/) 和 VST3 相关条款。
- [libebur128](https://github.com/jiixyj/libebur128) 用于离线响度和真峰值，不进入音频回调。README 列出具体验证环境；不将近似 RMS 写成 LUFS。
- Python 3/Node.js 用于测试；不需要云端 API 或账户。验证器和编译工具没有随本项目分发。合成例子由仓库测试/脚本产生，不含任何第三方演唱录音。
- 未指定开源许可或公开发布授权。私有仓库与第三方代码许可证不是一回事。
