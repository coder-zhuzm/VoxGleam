# 第三方依赖

VoxGleam 自有源码和配套文档采用 [MIT](../LICENSE)。第三方代码、SDK、素材和录音各按其来源条款；根目录许可证不替代这些许可，也不授予商标或另有条件的素材使用权。

- [JUCE 8.0.8](https://github.com/juce-framework/JUCE/releases/tag/8.0.8)，固定提交 `d6181bde38d858c283c3b7bf699ce6340c050b5d`，用于原生桌面及可选 VST3 构建。JUCE 不随本项目源码打包；[该版本的框架模块](https://github.com/juce-framework/JUCE/blob/d6181bde38d858c283c3b7bf699ce6340c050b5d/LICENSE.md)可按 AGPLv3 或 [JUCE 8 商业许可](https://juce.com/legal/juce-8-licence/)使用，内含其他各自许可的组件。构建产物由实际包含或链接的依赖及所选许可决定，不因本仓采用 MIT 而变成仅受 MIT 约束。
- **VST3 SDK**：可选插件使用上述 JUCE 版本对应的 SDK。对引用[该固定 SDK 许可文件](https://github.com/juce-framework/JUCE/blob/d6181bde38d858c283c3b7bf699ce6340c050b5d/modules/juce_audio_processors/format_types/VST3_SDK/LICENSE.txt)的文件，其列出 Steinberg 专有许可或 GPLv3；其他文件按各自声明。Steinberg [自 3.8 起的 MIT 条款](https://steinbergmedia.github.io/vst3_dev_portal/pages/VST%2B3%2BLicensing/Index.html)不替代本项目当前固定版本的条款，也不授予商标使用权。
- [libebur128](https://github.com/jiixyj/libebur128) 用于离线响度和真峰值，不进入音频回调；它有[独立的 MIT 版权与许可声明](https://github.com/jiixyj/libebur128/blob/master/COPYING)。若把具体构建的库随包分发，核对其版本、依赖与随包声明。近似 RMS 不是 LUFS。
- Python 3／Node.js 用于测试；不需要云端 API 或账户。验证器和编译工具不随本项目分发。合成例子由仓库测试和脚本产生，不含第三方演唱录音。[产品页素材与来源](publish-product-page.md)另见发布说明。
- **分发前**：逐个核对实际发布物所含或链接的依赖、SDK、素材及其许可和声明；如需商业许可、第三方授权、签名、公证等，应单独确认。源码开源不是安装包或预编译插件的分发验收。
