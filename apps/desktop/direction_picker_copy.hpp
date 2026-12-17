#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace desktop::direction_copy {
inline juce::String t(const char* text) { return juce::String::fromUTF8(text); }
// Selection is independent for the two directions. Neither a matching name
// nor a common physical enclosure proves that a live pair can be opened.
inline juce::String selection(bool inputs,bool outputs,bool input,bool output) {
    if (input && output) return t("已选择输入和输出 · 仅选择，未启动");
    if (input) return t("已选择输入 · 仅选择，未启动");
    if (output) return t("已选择输出 · 仅选择，未启动");
    if (!inputs && !outputs) return t("本次未找到可选择的输入或输出");
    if (!inputs) return t("本次没有可选输入，可单独选择输出");
    if (!outputs) return t("本次没有可选输出，可单独选择输入");
    return t("可分别选择输入和输出 · 未启动");
}
}
