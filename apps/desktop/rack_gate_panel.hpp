#pragma once
#include "apps/desktop/slider_editor_status.hpp"
#include "core/rack/gate.hpp"
#include <array>
#include <functional>

namespace desktop {
// No audio device or live signal. The chart runs the same mono gate as the
// engine over a fixed, generated level ramp, never over the user's recording.
class RackGatePanel final : public juce::Component {
public:
    using Settings=voxgleam::rack::GateSettings;
    using Apply=std::function<bool(const Settings& displayed,const Settings& proposed)>;
    Apply onSaveDraft;

    RackGatePanel() {
        setTitle(t("噪声门 · 合成响应预览"));
        setup(0,"threshold",t("阈值")," dB",-72,-6,.1,&Settings::thresholdDb);
        setup(1,"range",t("衰减")," dB",0,60,.1,&Settings::rangeDb);
        setup(2,"attack",t("起音")," ms",.25,50,.25,&Settings::attackMs);
        setup(3,"hold",t("保持")," ms",0,600,1,&Settings::holdMs);
        setup(4,"release",t("释放")," ms",3,1000,1,&Settings::releaseMs);
        addAndMakeVisible(enable_);
        enable_.setComponentID("rackgate.enable");
        enable_.setButtonText(t("启用噪声门"));
        enable_.onClick=[this] {
            if (editable_) draft_.enabled=enable_.getToggleState();
            error_=false; refresh();
        };
        addAndMakeVisible(reset_);
        reset_.setComponentID("rackgate.reset");
        reset_.setButtonText(t("还原"));
        reset_.onClick=[this] {
            if (editable_) { draft_=base_; error_=false; refresh(); }
        };
        addChildComponent(save_);
        save_.setComponentID("rackgate.save");
        save_.setButtonText(t("保存草稿"));
        save_.setTooltip(t("仅更新当前场景中的噪声门，不启动监听"));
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
    // Without a scene owner this remains a local illustration, with no save
    // verb. A change of owner state must not retarget unsaved adjustments.
    void follow(const Settings& scene,bool allowed) {
        if (bound_ && base_==scene && editable_==allowed) return;
        for (auto& slider:sliders_) slider.hideTextBox(true);
        bound_=true;
        base_=draft_=scene;
        editable_=allowed;
        error_=false;
        refresh();
    }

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
            else sliders_[i].setBounds(row.withTrimmedLeft(37).withSizeKeepingCentre(
                juce::jmax(0,row.getWidth()-37),juce::jmin(26,row.getHeight())));
        }
    }

    void paint(juce::Graphics& g) override {
        g.setFont(juce::Font(juce::FontOptions(12.f)));
        g.setColour(text_);
        auto heading=getLocalBounds().reduced(10,5).removeFromTop(26);
        g.drawText(t("噪声门"),heading.removeFromLeft(55),juce::Justification::centredLeft);
        const auto note=error_?t("未保存 · 场景已变更或锁定"):!editable_?t("已锁定"):
            !bound_?t("仅本地预览"):draft_!=base_?t("未保存 · 离开机架将还原"):t("场景草稿");
        g.setColour(error_?juce::Colour::fromRGB(247,199,116):muted_);
        g.drawFittedText(note,heading.withTrimmedRight(150),juce::Justification::centredLeft,1);
        for (auto& slider:sliders_) {
            const auto r=slider.getBounds();
            g.drawText(slider.getTitle(),r.getX()-37,r.getY(),37,r.getHeight(),juce::Justification::centredLeft);
        }
        auto graph=plot_;
        g.setFont(juce::Font(juce::FontOptions(11.f)));
        g.drawFittedText(t("合成增益 · 48 kHz · 输入从 −72 升至 −3 dBFS 后静音"),
                         graph.removeFromTop(16),juce::Justification::centredLeft,1);
        auto axis=graph.removeFromBottom(16).withTrimmedLeft(38);
        g.drawText("0",axis,juce::Justification::centredLeft);
        g.drawText("0.8 s",axis.getX()+axis.getWidth()*8/25-20,axis.getY(),40,16,juce::Justification::centred);
        g.drawText("2.5 s",axis,juce::Justification::centredRight);
        auto scale=graph.removeFromLeft(38);
        g.drawText("0 dB",scale,juce::Justification::topLeft);
        g.drawText("-60 dB",scale,juce::Justification::bottomLeft);
        if (graph.isEmpty()) return;
        g.setColour(juce::Colour::fromRGB(11,22,25));
        g.fillRect(graph);
        g.setColour(accent_.withAlpha(.12f));
        g.fillRect(graph.getX(),graph.getY(),graph.getWidth()*8/25,graph.getHeight());
        juce::Path trace;
        for (unsigned i=0;i<gainDb_.size();++i) {
            const auto x=graph.getX()+float(i)*graph.getWidth()/(gainDb_.size()-1);
            const auto y=graph.getY()+1-gainDb_[i]/60.f*(graph.getHeight()-2);
            if (!i) trace.startNewSubPath(x,y); else trace.lineTo(x,y);
        }
        g.setColour(editable_?accent_:muted_);
        g.strokePath(trace,juce::PathStrokeType(1.6f));
    }

private:
    static juce::String t(const char* s) { return juce::String::fromUTF8(s); }
    void setup(unsigned i,const char* id,juce::String name,const char* units,
               double min,double max,double step,float Settings::*field) {
        auto& s=sliders_[i];
        addAndMakeVisible(s);
        s.setComponentID(juce::String("rackgate.")+id);
        s.setTitle(name);
        s.setWantsKeyboardFocus(true);
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight,false,76,21);
        s.setTextValueSuffix(units);
        s.setRange(min,max,step);
        s.setColour(juce::Slider::trackColourId,accent_.withAlpha(.62f));
        s.onValueChange=[this,i,field] {
            if (editable_) {
                draft_.*field=static_cast<float>(sliders_[i].getValue());
                error_=false;
            }
            refresh();
        };
    }
    void refresh() {
        const auto silent=juce::dontSendNotification;
        const float values[]{draft_.thresholdDb,draft_.rangeDb,draft_.attackMs,draft_.holdMs,draft_.releaseMs};
        for (unsigned i=0;i<sliders_.size();++i) {
            sliders_[i].setValue(values[i],silent);
            sliders_[i].setEnabled(editable_);
        }
        enable_.setToggleState(draft_.enabled,silent);
        enable_.setEnabled(editable_);
        reset_.setEnabled(editable_ && draft_!=base_);
        save_.setVisible(bound_ && bool(onSaveDraft));
        save_.setEnabled(editable_ && draft_!=base_ && bool(onSaveDraft));

        // 5 ms bins. Last 1.7 s covers maximum hold + release.
        voxgleam::rack::NoiseGate gate;
        gainDb_.fill(0);
        if (draft_.enabled && draft_.rangeDb>0 && gate.configure(48000,draft_)) {
            std::array<float,240> block;
            for (unsigned i=0;i<gainDb_.size();++i) {
                block.fill(i<160?std::pow(10.f,(-72.f+69.f*i/159.f)/20.f):0.f);
                gate.process(block);
                gainDb_[i]=std::clamp(20.f*std::log10(std::max(.001f,gate.linearGain())),-60.f,0.f);
            }
        }
        repaint();
    }
    inline static const auto text_=juce::Colour::fromRGB(225,236,231),
        muted_=juce::Colour::fromRGB(156,175,174),accent_=juce::Colour::fromRGB(170,233,163);
    Settings base_,draft_;
    std::array<float,500> gainDb_{};
    std::array<juce::Slider,5> sliders_;
    juce::ToggleButton enable_;
    juce::TextButton reset_,save_;
    juce::Rectangle<int> plot_;
    bool bound_{},editable_{true},error_{};
};
}
