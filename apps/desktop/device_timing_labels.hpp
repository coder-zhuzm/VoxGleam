#pragma once
#include "apps/desktop/device_timing.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace desktop::device_timing {
inline juce::String text(const char* value) { return juce::String::fromUTF8(value); }
inline juce::String measuredUnknown() { return text("端到端实测：未测"); }
inline juce::String sourceFormula(const Estimate& value) {
    switch (value.source) {
        case Source::coreAudioCatalog:
            return text("Core Audio 目录：kAudioDevicePropertyBufferFrameSize ÷ kAudioDevicePropertyNominalSampleRate × 1000。不是端到端延迟。");
        case Source::coreAudioVerifiedBlock:
            return text("已核验的同设备回调格式：每块帧数 ÷ 采样率 × 1000。不是端到端延迟。");
        case Source::wasapiSharedPeriod:
            return text("WASAPI IAudioClient3：当前共享引擎周期帧数 ÷ 共享格式采样率 × 1000。不是端到端延迟。");
        default: return {};
    }
}
inline juce::String duration(const Estimate& value) {
    return text("≈ ")+juce::String(value.milliseconds,2)+" ms";
}
inline void presentMac(juce::Label& format,juce::Label& timing,unsigned physicalInput,
                       const std::optional<Estimate>& value,bool needsRefresh,bool selected) {
    if (value && (value->source==Source::coreAudioCatalog || value->source==Source::coreAudioVerifiedBlock)) {
        const auto live=value->source==Source::coreAudioVerifiedBlock;
        const auto prefix=live?text("已核验回调格式  "):text("目录名义格式  ");
        format.setText(prefix+juce::String(value->rate)+text(" Hz / ")+juce::String(value->frames)+
                       text(" 帧 / 输入 ")+juce::String(physicalInput)+
                       (live?text(" / 双声道输出"):juce::String{}),juce::dontSendNotification);
        timing.setText((live?text("单块 "):text("名义单缓冲 "))+duration(*value)+"  ·  "+
                       measuredUnknown(),juce::dontSendNotification);
        timing.setTooltip(sourceFormula(*value));
    } else {
        format.setText(needsRefresh?text("名义格式已过期 · 刷新设备"):
            selected?text("当前格式未核对"):text("未选择声卡及物理输入"),juce::dontSendNotification);
        timing.setText(text("缓冲时长：未知  ·  ")+measuredUnknown(),juce::dontSendNotification);
        timing.setTooltip(measuredUnknown());
    }
}
inline void presentWindows(juce::Label& endpoint,const char* label,unsigned channels,
                           const std::optional<Estimate>& value,bool needsInspect,unsigned rejectedRate=0) {
    if (value && value->source==Source::wasapiSharedPeriod && channels && channels<=32) {
        endpoint.setText(text(label)+text("  ·  ")+juce::String(value->rate)+text(" Hz / ")+
            juce::String(channels)+text(" 声道 / FP32  ·  共享周期 ")+juce::String(value->frames)+
            text(" 帧 ")+duration(*value),juce::dontSendNotification);
        endpoint.setTooltip(sourceFormula(*value));
    } else if (!needsInspect && rejectedRate>=8000 && rejectedRate<=384000 && channels && channels<=32) {
        endpoint.setText(text(label)+text("  ·  驱动读数 ")+juce::String(rejectedRate)+text(" Hz / ")+
                         juce::String(channels)+text(" 声道  ·  未通过核对"),juce::dontSendNotification);
        endpoint.setTooltip(measuredUnknown());
    } else {
        endpoint.setText(text(label)+(needsInspect?text("  ·  格式已过期，重新查格式"):
                                      text("  ·  共享格式未核对")),juce::dontSendNotification);
        endpoint.setTooltip(measuredUnknown());
    }
}
}
