#pragma once
#include "core/rack/scene_assembly.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace desktop {
// Immutable, message-thread view. No executable paths, file access, or
// authority are available here. The workspace owns both confirmation steps.
class SceneCatalogView final : public juce::Component,private juce::ListBoxModel {
    using Status=voxgleam::rack::scene::ConfigurationStatus;
    using Phase=voxgleam::rack::scene::CatalogPhase;
    using Key=voxgleam::rack::scene::PluginKey;
public:
    struct Row {
        Key key;
        juce::String label;
        Status status;
    };
    static juce::String t(const char* text) { return juce::String::fromUTF8(text); }

    SceneCatalogView(Phase phase,std::vector<Row> rows):rows_(std::move(rows)) {
        const auto message=phase==Phase::pending?t("等待目录核验，本窗口不会发起扫描"):
            phase==Phase::unavailable?t("本会话没有可核验的目录；不代表此电脑未安装插件"):
            rows_.empty()?t("当前已核验目录没有插件条目；这不是装机清单"):
                juce::String(int(rows_.size()))+t(" 条目录记录 · 仅用于场景配置");
        caption_.setText(message,juce::dontSendNotification);
        caption_.setComponentID("rackscene.catalog-caption");
        addAndMakeVisible(caption_);
        if (!rows_.empty()) {
            list_.setTitle(t("已核验目录；选中一行查看精确身份和许可"));
            list_.setComponentID("rackscene.catalog-list");
            list_.setRowHeight(31);
            list_.setColour(juce::ListBox::backgroundColourId,juce::Colour::fromRGB(15,25,28));
            list_.setColour(juce::ListBox::outlineColourId,juce::Colour::fromRGB(53,72,75));
            list_.setOutlineThickness(1);
            list_.setExplicitFocusOrder(1);
            list_.setModel(this);
            addAndMakeVisible(list_);
            identity_.setTitle(t("所选插件的精确身份"));
            identity_.setComponentID("rackscene.catalog-identity");
            identity_.setMultiLine(true,false);
            identity_.setReadOnly(true);
            identity_.setScrollbarsShown(false);
            identity_.setFont(juce::Font(juce::FontOptions(12)));
            identity_.setExplicitFocusOrder(2);
            identity_.setText(t("选中一行查看精确身份。"));
            addAndMakeVisible(identity_);
        }
        setSize(510,rows_.empty()?30:242);
    }
    ~SceneCatalogView() override { onSelection={}; list_.setModel(nullptr); }
    std::function<void()> onSelection;
    [[nodiscard]] std::optional<Row> selected() const {
        const auto index=list_.getSelectedRow();
        if (index<0 || static_cast<std::size_t>(index)>=rows_.size()) return {};
        return rows_[static_cast<std::size_t>(index)];
    }
    template<std::size_t N>
    static juce::String hex(const std::array<std::uint8_t,N>& bytes) {
        juce::String out;
        for (auto byte:bytes) out+=juce::String::toHexString(static_cast<int>(byte)).paddedLeft('0',2);
        return out;
    }
    static juce::String identity(const Key& key) {
        return "UID: "+hex(key.uid)+"\nSHA-256: "+hex(key.sha256);
    }
    void resized() override {
        auto bounds=getLocalBounds();
        caption_.setBounds(bounds.removeFromTop(27));
        if (rows_.empty()) return;
        identity_.setBounds(bounds.removeFromBottom(56));
        bounds.removeFromBottom(7);
        list_.setBounds(bounds);
    }

private:
    static juce::String statusText(Status state) {
        switch (state) {
            case Status::unverified: return t("未核验");
            case Status::collision: return t("身份重复");
            case Status::notApproved: return t("未获配置许可");
            case Status::temporary: return t("本会话许可");
            case Status::independent: return t("独立许可");
        }
        return {};
    }
    int getNumRows() override { return static_cast<int>(rows_.size()); }
    juce::String getNameForRow(int index) override {
        if (index<0 || index>=getNumRows()) return {};
        const auto& row=rows_[static_cast<std::size_t>(index)];
        return row.label+t("：")+statusText(row.status);
    }
    juce::String getTooltipForRow(int index) override { return getNameForRow(index); }
    void paintListBoxItem(int index,juce::Graphics& g,int w,int h,bool selected) override {
        if (index<0 || index>=getNumRows()) return;
        const auto& row=rows_[static_cast<std::size_t>(index)];
        if (selected) g.fillAll(juce::Colour::fromRGB(49,79,61));
        g.setColour(juce::Colour::fromRGB(225,236,231));
        g.setFont(14.f);
        juce::Rectangle<int> bounds(10,0,w-20,h);
        const auto right=bounds.removeFromRight(110);
        bounds.removeFromRight(8);
        g.drawFittedText(row.label,bounds,juce::Justification::centredLeft,1);
        g.setColour(juce::Colour::fromRGB(191,216,206));
        g.drawFittedText(statusText(row.status),right,juce::Justification::centredRight,1);
    }
    void selectedRowsChanged(int) override {
        const auto row=selected();
        identity_.setText(row?identity(row->key):t("选中一行查看精确身份。"),false);
        if (onSelection) onSelection();
    }
    std::vector<Row> rows_;
    juce::Label caption_;
    juce::ListBox list_;
    juce::TextEditor identity_;
};
}
