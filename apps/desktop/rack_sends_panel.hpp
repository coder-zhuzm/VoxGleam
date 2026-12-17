#pragma once
#include "apps/desktop/slider_editor_status.hpp"
#include "core/rack/send_draft.hpp"
#include <functional>
#include <memory>

namespace desktop {
// Edits stopped scene parameters, not live return levels. There is no file
// picker or audio output in the synthetic impulse response.
class RackSendsPanel final : public juce::Component {
public:
    using Draft=voxgleam::rack::SendDraft;
    using Apply=std::function<bool(const Draft& displayed,const Draft& proposed)>;
    Apply onSaveDraft;

    RackSendsPanel() {
        using namespace voxgleam::rack;
        setTitle(t("混响 / 延迟发送草稿"));
        setup(0,"delay",t("延迟发送")," %",0,100);
        setup(1,"room",t("混响发送")," %",0,100);
        setup(2,"delayMs",t("延迟时间")," ms",minDelayMs,maxDelayMs);
        setup(3,"delayFeedback",t("延迟反馈")," %",0,juce::roundToInt(maxDelayFeedback*100.f));
        setup(4,"roomFeedback",t("混响反馈")," %",0,juce::roundToInt(maxRoomFeedback*100.f));
        addAndMakeVisible(enable_);
        enable_.setComponentID("racksends.enable");
        enable_.setButtonText(t("启用发送草稿"));
        enable_.onClick=[this] {
            if (editable_) draft_.amounts.enabled=enable_.getToggleState();
            error_=false; refresh();
        };
        addAndMakeVisible(reset_);
        reset_.setComponentID("racksends.reset");
        reset_.setButtonText(t("还原"));
        reset_.onClick=[this] {
            if (editable_) { draft_=base_; error_=false; refresh(); }
        };
        addChildComponent(save_);
        save_.setComponentID("racksends.save");
        save_.setButtonText(t("保存草稿"));
        save_.setTooltip(t("只更新当前场景的发送参数，不开始监听"));
        save_.onClick=[this] {
            if (!bound_ || !editable_ || draft_==base_ || !onSaveDraft) return;
            error_=!onSaveDraft(base_,draft_);
            if (!error_) base_=draft_;
            refresh();
        };
        refresh();
    }
    [[nodiscard]] bool hasUncommittedEdits() const {
        if(bound_ && draft_!=base_) return true;
        for(const auto& slider:sliders_) if(hasPendingSliderText(slider)) return true;
        return false;
    }
    void follow(const Draft& scene,bool allowed) {
        if (bound_ && base_==scene && editable_==allowed) return;
        for (auto& slider:sliders_) slider.hideTextBox(true);
        bound_=true;
        editable_=allowed;
        base_=draft_=scene;
        error_=false;
        refresh();
    }
    [[nodiscard]] juce::String summary(bool delay) const {
        if (!draft_.amounts.enabled) return t("关闭");
        if (delay) return juce::String(juce::roundToInt(draft_.amounts.delay*100.f))+"%";
        return juce::String(juce::roundToInt(draft_.amounts.room*100.f))+"%";
    }
    std::function<void()> onDraftChanged;

    void resized() override {
        auto r=getLocalBounds().reduced(10,5);
        auto head=r.removeFromTop(26);
        save_.setBounds(head.removeFromRight(84));
        head.removeFromRight(4);
        reset_.setBounds(head.removeFromRight(56));
        plot_=r.removeFromLeft(r.getWidth()*2/5).reduced(2,4);
        r.removeFromLeft(10);
        const int width=r.getWidth()/2, height=r.getHeight()/3;
        for (int i=0;i<6;++i) {
            auto row=juce::Rectangle<int>(r.getX()+width*(i%2),r.getY()+height*(i/2),width,height)
                          .reduced(3,1);
            if (i==5) enable_.setBounds(row);
            else sliders_[i].setBounds(row.withTrimmedLeft(59).withSizeKeepingCentre(
                juce::jmax(0,row.getWidth()-59),juce::jmin(26,row.getHeight())));
        }
    }
    void paint(juce::Graphics& g) override {
        g.setColour(paper_);
        g.setFont(juce::Font(juce::FontOptions(12.f)));
        auto header=getLocalBounds().reduced(10,5).removeFromTop(26);
        g.drawFittedText(t("发送"),header.removeFromLeft(48),juce::Justification::centredLeft,1);
        const auto note=error_?t("未保存 · 场景已变更或锁定"):!editable_?t("已锁定"):
            !bound_?t("仅本地预览"):draft_!=base_?t("未保存 · 离开机架将还原"):t("场景草稿");
        g.setColour(error_?juce::Colour::fromRGB(247,199,116):muted_);
        g.drawFittedText(note,header.withTrimmedRight(150),juce::Justification::centredLeft,1);
        g.setColour(paper_);
        for (const auto& slider:sliders_) {
            const auto r=slider.getBounds();
            g.drawFittedText(slider.getTitle(),r.getX()-59,r.getY(),59,r.getHeight(),juce::Justification::centredLeft,1);
        }
        auto plot=plot_;
        g.setFont(juce::Font(juce::FontOptions(11.f)));
        g.setColour(muted_);
        g.drawFittedText(t("合成湿声峰值 · 48 kHz · 不播放"),plot.removeFromTop(15),juce::Justification::centredLeft,1);
        auto axis=plot.removeFromBottom(15).withTrimmedLeft(61);
        g.drawText("0",axis,juce::Justification::centredLeft);
        g.drawText("1 s",axis.getX()+axis.getWidth()/3-15,axis.getY(),30,15,juce::Justification::centred);
        g.drawText("2 s",axis.getX()+axis.getWidth()*2/3-15,axis.getY(),30,15,juce::Justification::centred);
        g.drawText("3 s",axis,juce::Justification::centredRight);
        auto delay=plot.removeFromTop(plot.getHeight()/2).reduced(0,1);
        peaks(g,delay,t("延迟"),mint_,true);
        peaks(g,plot.reduced(0,1),t("混响"),gold_,false);
    }
private:
    static juce::String t(const char* s) { return juce::String::fromUTF8(s); }
    void setup(unsigned i,const char* id,juce::String name,const char* units,double min,double max) {
        auto& s=sliders_[i];
        addAndMakeVisible(s);
        s.setComponentID(juce::String("racksends.")+id);
        s.setTitle(name);
        s.setWantsKeyboardFocus(true);
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight,false,66,21);
        s.setTextValueSuffix(units);
        s.setRange(min,max,1);
        s.setColour(juce::Slider::trackColourId,mint_.withAlpha(.62f));
        s.onValueChange=[this,i] {
            if (editable_) {
                const double value=sliders_[i].getValue();
                const auto fraction=static_cast<float>(value/100.);
                switch (i) {
                    case 0: draft_.amounts.delay=fraction; break;
                    case 1: draft_.amounts.room=fraction; break;
                    case 2: draft_.settings.delayMs=static_cast<unsigned>(value); break;
                    case 3: draft_.settings.delayFeedback=fraction; break;
                    case 4: draft_.settings.roomFeedback=fraction; break;
                }
                error_=false;
            }
            refresh();
        };
    }
    void peaks(juce::Graphics& g,juce::Rectangle<int> r,const juce::String& title,juce::Colour tint,bool delay) const {
        g.setColour(tint);
        auto axis=r.removeFromLeft(61);
        g.drawFittedText(title,axis.removeFromLeft(28),juce::Justification::centredLeft,1);
        g.setColour(muted_);
        g.drawText("0 dB",axis,juce::Justification::topRight);
        g.drawText("-60",axis,juce::Justification::bottomRight);
        if (r.isEmpty()) return;
        g.setColour(juce::Colour::fromRGB(11,22,25));
        g.fillRect(r);
        g.setColour(tint.withAlpha(.17f));
        g.drawHorizontalLine(r.getCentreY(),float(r.getX()),float(r.getRight()));
        for (int i:{1,2}) g.drawVerticalLine(r.getX()+i*r.getWidth()/3,float(r.getY()),float(r.getBottom()));
        g.setColour(editable_?tint:muted_);
        for (unsigned i=0;i<response_.peaks.size();++i) {
            const auto& v=response_.peaks[i];
            const auto value=delay?v.delay:v.room;
            if (value<=.001f) continue;
            const auto unit=1.f+std::clamp(20.f*std::log10(value)/60.f,-1.f,0.f);
            const auto x=r.getX()+static_cast<int>((.5+i)*r.getWidth()/response_.peaks.size());
            g.drawVerticalLine(x,r.getBottom()-unit*r.getHeight(),float(r.getBottom()));
        }
    }
    void refresh() {
        const auto silent=juce::dontSendNotification;
        const double values[]{draft_.amounts.delay*100.,draft_.amounts.room*100.,
            static_cast<double>(draft_.settings.delayMs),draft_.settings.delayFeedback*100.,draft_.settings.roomFeedback*100.};
        for (unsigned i=0;i<sliders_.size();++i) {
            sliders_[i].setValue(values[i],silent);
            sliders_[i].setEnabled(editable_);
        }
        enable_.setToggleState(draft_.amounts.enabled,silent);
        enable_.setEnabled(editable_);
        reset_.setEnabled(editable_ && draft_!=base_);
        save_.setVisible(bound_ && bool(onSaveDraft));
        save_.setEnabled(editable_ && draft_!=base_ && bool(onSaveDraft));
        if (draft_!=rendered_) {
            if (!dsp_ && draft_.amounts.enabled) dsp_=std::make_unique<voxgleam::rack::Sends>();
            if (dsp_) response_=voxgleam::rack::previewSends(*dsp_,draft_);
            rendered_=draft_;
        }
        repaint();
        if (onDraftChanged) onDraftChanged();
    }
    inline static const auto paper_=juce::Colour::fromRGB(225,236,231),
        muted_=juce::Colour::fromRGB(156,175,174),mint_=juce::Colour::fromRGB(170,233,163),
        gold_=juce::Colour::fromRGB(247,199,116);
    Draft base_,draft_,rendered_;
    std::unique_ptr<voxgleam::rack::Sends> dsp_;
    voxgleam::rack::SendPreview response_;
    std::array<juce::Slider,5> sliders_;
    juce::ToggleButton enable_;
    juce::TextButton reset_,save_;
    juce::Rectangle<int> plot_;
    bool bound_{},editable_{true},error_{};
};
}
