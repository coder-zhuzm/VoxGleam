#pragma once
#include "apps/desktop/slider_editor_status.hpp"
#include "core/rack/four_band_eq.hpp"
#include <functional>

namespace desktop {
namespace rackEq=voxgleam::rack::four_eq;

class FourBandEqPanel final : public juce::Component {
public:
    using Apply=std::function<bool(const rackEq::Bands& expected,const rackEq::Bands& changed)>;
    Apply onSaveDraft;

    FourBandEqPanel() {
        addAndMakeVisible(saved_); addAndMakeVisible(bypass_); addAndMakeVisible(reset_);
        bypass_.setTitle(t("旁通四段峰值均衡，撤回仅在当前编辑会话有效"));
        saved_.setButtonText(t("保存草稿"));
        reset_.setButtonText(t("还原"));
        for (unsigned i=0;i<band_.size();++i) {
            auto& button=band_[i];
            addAndMakeVisible(button);
            button.setButtonText(juce::String(i+1));
            button.setTitle(t("均衡频段 ")+juce::String(i+1));
            button.setToggleable(true);
            button.setWantsKeyboardFocus(true);
            button.onClick=[this,i]{ select(i); };
        }
        setup(freq_,t("频率")," Hz",rackEq::minHz,rackEq::maxHz,1);
        freq_.setSkewFactorFromMidPoint(800);
        setup(gain_,t("增益")," dB",rackEq::minGain,rackEq::maxGain,.1);
        setup(q_,t("Q 值")," Q",rackEq::minQ,rackEq::maxQ,.01);
        const auto edit=[this] { changed({freq_.getValue(),q_.getValue(),gain_.getValue()}); };
        freq_.onValueChange=edit; gain_.onValueChange=edit; q_.onValueChange=edit;
        bypass_.onClick=[this] {
            if (editable_ && draft_.flipBypass()) {error_=false; refresh();}
        };
        reset_.onClick=[this] { if (editable_) {draft_.reset(); error_=false; refresh();} };
        saved_.onClick=[this] {
            if (!editable_ || !draft_.dirty() || !onSaveDraft) return;
            if (onSaveDraft(draft_.base(),draft_.values())) {draft_.committed(); error_=false;}
            else error_=true;
            refresh();
        };
        setTitle(t("四段均衡场景草稿"));
        refresh();
    }
    [[nodiscard]] bool hasUncommittedEdits() const {
        return draft_.hasUncommittedEdits() || hasPendingSliderText(freq_) ||
               hasPendingSliderText(gain_) || hasPendingSliderText(q_);
    }
    void follow(const rackEq::Bands& scene,bool allowed) {
        const auto change=draft_.sync(scene);
        if (change) {error_=false; drag_=false;}
        if (editable_!=allowed || change) {
            editable_=allowed;
            if (!editable_) drag_=false;
            refresh();
        }
    }
    void resized() override {
        auto r=getLocalBounds().reduced(8,5);
        auto header=r.removeFromTop(25);
        saved_.setBounds(header.removeFromRight(84));
        header.removeFromRight(4);
        reset_.setBounds(header.removeFromRight(56));
        header.removeFromRight(4);
        bypass_.setBounds(header.removeFromRight(110));
        auto edit=r.removeFromRight(juce::jlimit(215,300,getWidth()/3));
        r.removeFromRight(9);
        auto selectors=edit.removeFromTop(25);
        for (auto& button:band_) {
            button.setBounds(selectors.removeFromLeft(38).reduced(1,1));
            selectors.removeFromLeft(3);
        }
        freq_.setBounds(edit.removeFromTop(24).reduced(0,2));
        gain_.setBounds(edit.removeFromTop(24).reduced(0,2));
        q_.setBounds(edit.removeFromTop(24).reduced(0,2));
        r.removeFromBottom(18);
        graph_=r.withTrimmedLeft(31).withTrimmedTop(3);
    }
    void paint(juce::Graphics& g) override {
        auto label=getLocalBounds().removeFromTop(29).reduced(9,0);
        g.setColour(paper_);
        g.setFont(juce::Font(juce::FontOptions(13.f)));
        g.drawFittedText(t("均衡"),label.removeFromLeft(40),juce::Justification::centredLeft,1);
        const auto name=error_?t("未保存 · 场景变更或锁定"):
            !editable_?t("已锁定"):draft_.dirty()?t("草稿 · 未保存"):t("场景草稿");
        g.setColour(error_?caution_:muted_);
        g.setFont(juce::Font(juce::FontOptions(11.f)));
        g.drawFittedText(name,label.removeFromLeft(175),juce::Justification::centredLeft,1);
        if (graph_.getHeight()<15 || graph_.getWidth()<45) return;
        g.setColour(well_); g.fillRect(graph_);
        const auto graph=graph_.toFloat();
        constexpr std::array<double,6> divisions{40,100,250,1000,4000,16000};
        const char* tags[]{"40","100","250","1k","4k","16k"};
        for (unsigned i=0;i<divisions.size();++i) {
            const auto x=point(divisions[i],0).x;
            g.setColour(grid_);
            g.drawVerticalLine(juce::roundToInt(x),graph.getY(),graph.getBottom());
            g.setColour(muted_);
            const auto lx=juce::jlimit(graph_.getX(),graph_.getRight()-31,juce::roundToInt(x)-15);
            g.drawFittedText(tags[i],lx,graph_.getBottom()+1,31,15,juce::Justification::centred,1);
        }
        for (int db:{12,6,0,-6,-12}) {
            const auto y=point(1000,db).y;
            g.setColour(db==0?muted_.withAlpha(.7f):grid_);
            g.drawHorizontalLine(juce::roundToInt(y),graph.getX(),graph.getRight());
            g.setColour(muted_);
            g.drawFittedText((db>0?juce::String("+"):juce::String{})+juce::String(db),
                             graph_.getX()-31,juce::roundToInt(y)-6,26,12,juce::Justification::centredRight,1);
        }
        g.setColour(muted_);
        g.drawText("48 kHz",graph_.reduced(5,3).removeFromTop(12),juce::Justification::topRight);
        const juce::Graphics::ScopedSaveState drawClip(g);
        g.reduceClipRegion(graph_.expanded(2,2));
        const rackEq::Response response(draft_.values(),48000);
        juce::Path curve;
        for (unsigned i=0;i<=192;++i) {
            const auto hz=rackEq::frequencyAt(double(i)/192);
            const auto p=point(hz,response.at(hz));
            if (!i) curve.startNewSubPath(p); else curve.lineTo(p);
        }
        g.setColour(isEnabled()&&editable_?accent_:muted_);
        g.strokePath(curve,juce::PathStrokeType(1.65f));
        for (unsigned i=0;i<band_.size();++i) if (i!=selected_) handle(g,i,false);
        handle(g,selected_,true);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (!editable_ || !graph_.expanded(9,10).contains(e.getPosition())) return;
        auto best=selected_;
        auto distance=location(best).getDistanceFrom(e.position);
        for (unsigned i=0;i<band_.size();++i) {
            const auto next=location(i).getDistanceFrom(e.position);
            if (next<distance) {best=i; distance=next;}
        }
        if (distance>17.f) return;
        select(best);
        drag_=true;
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (!editable_ || !drag_ || graph_.isEmpty()) return;
        auto v=draft_.values()[selected_];
        v.hz=std::round(rackEq::frequencyAt((e.position.x-graph_.getX())/graph_.getWidth()));
        const auto db=rackEq::graphMaxDb*(1.-2.*(e.position.y-graph_.getY())/graph_.getHeight());
        v.db=std::round(10.*std::clamp(db,rackEq::minGain,rackEq::maxGain))/10.;
        changed(v);
    }
    void mouseUp(const juce::MouseEvent&) override { drag_=false; }
private:
    static juce::String t(const char* s){return juce::String::fromUTF8(s);}
    void setup(juce::Slider& s,juce::String name,juce::String units,double first,double last,double step) {
        addAndMakeVisible(s);
        s.setTitle(name);
        s.setTooltip(name);
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight,false,71,19);
        s.setTextValueSuffix(units);
        s.setRange(first,last,step);
        s.setWantsKeyboardFocus(true);
        s.setColour(juce::Slider::trackColourId,accent_.withAlpha(.62f));
    }
    juce::Point<float> point(double hz,double db) const noexcept {
        const auto x=graph_.getX()+rackEq::frequencyUnit(hz)*graph_.getWidth();
        const auto y=graph_.getY()+.5*(1.-std::clamp(db/rackEq::graphMaxDb,-1.,1.))*graph_.getHeight();
        return {static_cast<float>(x),static_cast<float>(y)};
    }
    juce::Point<float> location(unsigned i) const noexcept {
        const auto b=draft_.values()[i];
        return point(b.hz?b.hz:1000,b.db);
    }
    void handle(juce::Graphics& g,unsigned i,bool active) const {
        const auto p=location(i);
        juce::Rectangle<float> dot{p.x-7,p.y-7,14,14};
        const auto c=active?accent_:muted_;
        g.setColour(active && editable_?c:well_);
        g.fillEllipse(dot);
        g.setColour(c);
        g.drawEllipse(dot,1.1f);
        g.setColour(active && editable_?well_:paper_);
        g.drawText(juce::String(i+1),dot.toNearestInt(),juce::Justification::centred);
    }
    void select(unsigned i) {selected_=i; refresh();}
    void changed(voxgleam::dsp::Eq value) {
        if (editable_ && draft_.set(selected_,value)) {error_=false; refresh();}
    }
    void refresh() {
        const auto b=draft_.values()[selected_];
        freq_.setValue(b.hz?b.hz:1000,juce::dontSendNotification);
        gain_.setValue(b.db,juce::dontSendNotification);
        q_.setValue(b.q,juce::dontSendNotification);
        for (unsigned i=0;i<band_.size();++i) band_[i].setToggleState(i==selected_,juce::dontSendNotification);
        freq_.setEnabled(editable_); gain_.setEnabled(editable_); q_.setEnabled(editable_);
        bypass_.setEnabled(editable_ && draft_.mayBypass());
        bypass_.setButtonText(draft_.locallyBypassed()?t("撤回旁通"):t("旁通四段"));
        reset_.setEnabled(editable_ && draft_.dirty());
        saved_.setEnabled(editable_ && draft_.dirty() && bool(onSaveDraft));
        repaint();
    }
    inline static const auto paper_=juce::Colour::fromRGB(225,236,231),
        muted_=juce::Colour::fromRGB(156,175,174),well_=juce::Colour::fromRGB(11,22,25),
        accent_=juce::Colour::fromRGB(170,233,163),grid_=juce::Colour::fromRGB(45,63,65),
        caution_=juce::Colour::fromRGB(247,199,116);
    rackEq::Draft draft_;
    std::array<juce::TextButton,4> band_;
    juce::TextButton saved_,reset_,bypass_;
    juce::Slider freq_,gain_,q_;
    juce::Rectangle<int> graph_;
    unsigned selected_{};
    bool editable_{},drag_{},error_{};
};
}
