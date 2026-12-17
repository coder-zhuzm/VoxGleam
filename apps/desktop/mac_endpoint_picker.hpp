#pragma once
#include "core/rack/mac_endpoint_registry.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <thread>
#include <utility>

namespace desktop {
namespace mac_picker {
using namespace voxgleam::rack::mac_endpoints;
inline juce::String t(const char* s) { return juce::String::fromUTF8(s); }
inline juce::String displayName(const Endpoint& row) {
    auto raw=t(row.name.c_str());
    if (row.uid.empty() || raw.containsIgnoreCase(t(row.uid.c_str()))) return {};
    juce::String name;
    auto text=raw.getCharPointer();
    while (!text.isEmpty() && name.length()<80) {
        const auto c=text.getAndAdvance();
        if (c<32 || (c>=127 && c<=159) || (c>=0x200b && c<=0x200f) ||
            (c>=0x2028 && c<=0x202e) || (c>=0x2066 && c<=0x2069)) continue;
        name+=juce::String::charToString(c);
    }
    name=name.trim();
    return name.containsIgnoreCase(t(row.uid.c_str()))?juce::String{}:name;
}
inline juce::String description(const Endpoint& row,Side side) {
    juce::String text;
    switch (row.transport) {
        case Transport::builtIn: text=t("内建"); break;
        case Transport::usb: text="USB"; break;
        case Transport::bluetooth: text=t("蓝牙"); break;
        case Transport::aggregate: text=t("聚合"); break;
        case Transport::virtualDevice: text=t("虚拟"); break;
        case Transport::other: text="Core Audio"; break;
    }
    text+=t(" · ")+juce::String(row.port(side).channels)+t(" 声道");
    if (row.rate) text+=t(" · ")+juce::String(row.rate)+" Hz";
    return text;
}
}

// Non-Lab device picker. The live rack's duplex owner is deliberately not
// constructed here. No scanning on construction/entry or opening on selection.
class MacEndpointPicker final : public juce::Component, private juce::AsyncUpdater {
    using Snapshot=voxgleam::rack::mac_endpoints::Snapshot;
    using Side=voxgleam::rack::mac_endpoints::Side;
    using Endpoint=voxgleam::rack::mac_endpoints::Endpoint;
    static juce::String t(const char* s) { return mac_picker::t(s); }
public:
    using Reader=Snapshot(*)(std::stop_token) noexcept;
    explicit MacEndpointPicker(Reader read):reader_(read) {
        addAndMakeVisible(refresh_);
        refresh_.setButtonText(t("刷新设备"));
        refresh_.onClick=[this]{ refresh(); };
        addAndMakeVisible(status_);
        for (auto* field:{&input_,&output_}) {
            const auto title=field==&input_?t("输入"):t("输出");
            addAndMakeVisible(field->title);
            field->title.setText(title,juce::dontSendNotification);
            addAndMakeVisible(field->box);
            field->box.setTitle(title+t("设备"));
            field->box.setTextWhenNothingSelected(t("选择")+title+t("设备…"));
            field->box.onChange=[this] { if (!leaving_ && !busy_) describe(); };
        }
        clear();
        status(t("刷新后分别选择输入和输出。不会打开麦克风或播放声音。"));
    }
    ~MacEndpointPicker() override {
        worker_.request_stop();
        if (worker_.joinable()) worker_.join();
        cancelPendingUpdate();
    }
    void leave() {
        leaving_=true;
        worker_.request_stop();
        clear();
        refresh_.setEnabled(false);
    }
    [[nodiscard]] bool mayLeave() const noexcept { return leaving_ && !busy_; }
    void entered() {
        if (busy_ || !leaving_) return;
        leaving_=false;
        refresh_.setEnabled(true);
        status(t("请刷新设备后重新选择。"));
    }
    void resized() override {
        auto area=getLocalBounds().reduced(10);
        auto top=area.removeFromTop(32);
        refresh_.setBounds(top.removeFromLeft(104));
        status_.setBounds(top.withTrimmedLeft(8));
        for (auto* field:{&input_,&output_}) {
            area.removeFromTop(12);
            auto row=area.removeFromTop(34);
            field->title.setBounds(row.removeFromLeft(52));
            field->box.setBounds(row);
        }
    }
private:
    struct Field {
        juce::Label title;
        juce::ComboBox box;
        std::vector<std::uint32_t> objects;
        std::uint32_t selected() const {
            const auto id=static_cast<std::size_t>(box.getSelectedId());
            return id && id<=objects.size()?objects[id-1]:0;
        }
        void clear() {
            box.hidePopup();
            box.clear(juce::dontSendNotification);
            box.setEnabled(false);
            objects.clear();
        }
    };
    void status(const juce::String& message) {
        status_.setText(message,juce::dontSendNotification);
    }
    void clear() {
        input_.clear();
        output_.clear();
        current_={};
    }
    void refresh() {
        if (busy_ || leaving_ || !reader_) return;
        busy_=true;
        refresh_.setEnabled(false);
        input_.box.setEnabled(false);
        output_.box.setEnabled(false);
        status(t("正在读取系统音频设备…"));
        try {
            worker_=std::jthread([this](std::stop_token stop) {
                next_=reader_(stop);
                triggerAsyncUpdate();
            });
        } catch (...) {
            busy_=false;
            clear();
            refresh_.setEnabled(true);
            status(t("读取失败，请重试。"));
        }
    }
    void populate(Field& field,Side side) {
        const auto keep=next_.retain(side,current_.lookup(side,field.selected()));
        field.clear();
        if (!next_.ok) return;
        for (const auto& item:next_.rows) {
            if (!item.port(side).channels || !next_.lookup(side,item.object)) continue;
            const auto name=mac_picker::displayName(item);
            if (name.isEmpty()) continue;
            field.objects.push_back(item.object);
            const auto id=static_cast<int>(field.objects.size());
            field.box.addItem(juce::String(id)+"  "+name+t(" · ")+mac_picker::description(item,side),id);
            if (item.object==keep) field.box.setSelectedId(id,juce::dontSendNotification);
        }
        field.box.setEnabled(!field.objects.empty());
    }
    void handleAsyncUpdate() override {
        worker_.join();
        busy_=false;
        if (leaving_) { next_={}; return; }
        const auto before=input_.selected() || output_.selected();
        const auto oldIn=input_.selected(),oldOut=output_.selected();
        populate(input_,Side::input);
        populate(output_,Side::output);
        current_=std::exchange(next_,{});
        refresh_.setEnabled(true);
        if (!current_.ok) status(t("读取失败，已清空选择。请重试。"));
        else if (before && (oldIn!=input_.selected() || oldOut!=output_.selected()))
            status(t("设备已变化，请重新选择。未切换到系统默认设备。"));
        else describe();
    }
    void describe() {
        const auto in=input_.selected(),out=output_.selected();
        if (input_.objects.empty() && output_.objects.empty()) status(t("未发现可识别的输入或输出设备。"));
        else if (input_.objects.empty()) status(t("未发现输入，可单独选择输出。未连接。"));
        else if (output_.objects.empty()) status(t("未发现输出，可单独选择输入。未连接。"));
        else if (in && out && in!=out) status(t("已分别选择 · 未连接或同步设备，耳返关闭。"));
        else if (in || out) status(t("仅选择 · 未采集、播放或开启耳返。"));
        else status(t("按 macOS 报告的通道列出设备。仅选择，未连接。"));
    }
    Reader reader_{};
    juce::TextButton refresh_;
    juce::Label status_;
    Field input_,output_;
    Snapshot current_,next_;
    bool busy_{},leaving_{};
    std::jthread worker_;
};

}
