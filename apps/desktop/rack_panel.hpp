#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/rack/endpoint_inventory.hpp"
#include <thread>
#include <functional>

namespace desktop {
class RackPanel final : public juce::Component {
    using PanelState = voxgleam::rack::PanelState;
public:
    RackPanel() {
        using namespace juce;
        addAndMakeVisible(check_);
        addAndMakeVisible(notArmed_);
        addAndMakeVisible(state_);
        addAndMakeVisible(detail_);
        check_.setButtonText(t("刷新设备"));
        check_.setTitle(t("只读取 Windows 音频端点，不打开设备"));
        check_.onClick = [this] { scan(); };
        notArmed_.setButtonText(t("开始监听"));
        notArmed_.setTitle(t("实时设备尚未接入"));
        notArmed_.setEnabled(false);
        state_.setFont(Font(FontOptions(15.0f, Font::bold)));
        detail_.setFont(Font(FontOptions(12.0f)));
        detail_.setMinimumHorizontalScale(.8f);
        update();
    }
    ~RackPanel() override { worker_.request_stop(); }

    void leave() {
        ++generation_;
        worker_.request_stop();
        guard_.reset();
        update();
    }
    // A trusted, already-explicitly opened native route adapter will own this
    // transition in a later slice. Endpoint inventory never calls it.
    void showOccupied() { guard_.occupiedByOwner(); update(); }
    [[nodiscard]] voxgleam::rack::PanelState state() const { return guard_.state(); }
    [[nodiscard]] bool armEnabled() const { return notArmed_.isEnabled(); }

    void paint(juce::Graphics& g) override {
        using namespace juce;
        g.fillAll(dark);
        auto r = getLocalBounds().reduced(9,7);
        const auto toolbar=r.removeFromTop(41);
        shell(g,toolbar);
        auto subtitle=r.removeFromTop(24);
        label(g,t("实时处理与路由   /   DSP 与控件仅预览"),subtitle.reduced(8,0), subdued,11.5f);
        auto tail = r.removeFromBottom(28);
        label(g,t("监听：关闭    推流：未连接    不会切换到系统默认设备。"),tail.reduced(8,0),subdued,12.f);
        auto eq = r.removeFromBottom(juce::jlimit(122,212,getHeight()/3));
        r.removeFromBottom(6);
        auto mic = r.removeFromLeft(juce::jlimit(140,205,getWidth()/5));
        r.removeFromLeft(6);
        auto output = r.removeFromRight(juce::jlimit(162,248,getWidth()/4));
        r.removeFromRight(6);
        auto sends = r.removeFromRight(juce::jlimit(107,143,getWidth()/8+12));
        r.removeFromRight(6);

        shell(g,mic); shell(g,r); shell(g,sends); shell(g,output); shell(g,eq);
        auto a=body(g,mic,t("麦克风"),t("未开启"));
        row(g,a.removeFromTop(26),t("噪声门"),t("未启用"));
        row(g,a.removeFromTop(26),t("均衡"),t("未启用"));
        row(g,a.removeFromTop(26),t("压缩"),t("未启用"));
        row(g,a.removeFromTop(26),t("去齿"),t("未启用"));
        row(g,a.removeFromTop(26),"VST3",t("未加载"));
        a.removeFromTop(6);
        meter(g,a.reduced(a.getWidth()/5,0));

        auto b=body(g,r,t("伴奏"),{});
        const auto bFooter=b.removeFromBottom(28);
        mesh(g,b,12,8);
        label(g,t("未加载伴奏"),b,subdued,14.f,Justification::centred);
        label(g,"00:00.000",bFooter.reduced(5,0),subdued,12.f);
        label(g,t("未播放"),bFooter.reduced(5,0),subdued,11.f,Justification::centredRight);

        auto c=body(g,sends,t("发送"),{});
        dial(g,c.removeFromTop(c.getHeight()/2),t("混响"));
        dial(g,c,t("延迟"));

        auto d=body(g,output,t("输出"),{});
        auto pair = d.removeFromLeft(d.getWidth()/2);
        strip(g,pair,t("监听"),t("已停止"));
        strip(g,d,t("推流"),t("未连接"));

        auto e=body(g,eq,t("均衡"),t("未启用"));
        const auto controls=e.removeFromRight(juce::jlimit(225,334,getWidth()/3));
        e.removeFromRight(6);
        auto axis=e.removeFromBottom(17);
        constexpr const char* freqs[]{"40", "100", "200", "500", "1k", "2k", "5k", "10k"};
        for (int i=0;i<8;++i)
            label(g,freqs[i],axis.withX(axis.getX()+axis.getWidth()*i/8).withWidth(axis.getWidth()/8),
                  subdued,9.5f,Justification::centred);
        mesh(g,e,16,8);
        g.setColour(rail);
        g.drawHorizontalLine(e.getCentreY(),static_cast<float>(e.getX()),static_cast<float>(e.getRight()));
        auto p=controls;
        row(g,p.removeFromTop(26),"HPF",t("未启用"));
        row(g,p.removeFromTop(26),t("峰值 EQ 1"),t("未启用"));
        row(g,p.removeFromTop(26),t("峰值 EQ 2"),t("未启用"));
    }

    void resized() override {
        auto r=getLocalBounds().reduced(19,12).removeFromTop(31);
        notArmed_.setBounds(r.removeFromRight(112));
        r.removeFromRight(6);
        check_.setBounds(r.removeFromRight(96));
        state_.setBounds(r.removeFromLeft(140));
        detail_.setBounds(r.reduced(4,0));
    }
private:
    static juce::String t(const char* text) { return juce::String::fromUTF8(text); }
    inline static const auto dark = juce::Colour::fromRGB(15,25,28);
    inline static const auto face = juce::Colour::fromRGB(20,32,35);
    inline static const auto well = juce::Colour::fromRGB(11,22,25);
    inline static const auto rail = juce::Colour::fromRGB(53,72,75);
    inline static const auto paper = juce::Colour::fromRGB(225,236,231);
    inline static const auto subdued = juce::Colour::fromRGB(156,175,174);
    inline static const auto caution = juce::Colour::fromRGB(247,199,116);
    using Rect = juce::Rectangle<int>;
    static void label(juce::Graphics& g,const juce::String& s,Rect r,juce::Colour colour,float size,
                      juce::Justification j=juce::Justification::centredLeft) {
        g.setColour(colour);
        g.setFont(size);
        g.drawFittedText(s,r,j,1,.78f);
    }
    static void shell(juce::Graphics& g,Rect r) {
        g.setColour(face); g.fillRect(r);
        g.setColour(rail); g.drawRect(r,1);
    }
    static Rect body(juce::Graphics& g,Rect r,const juce::String& title,const juce::String& subtitle) {
        auto header=r.removeFromTop(29);
        label(g,title,header.reduced(9,0),paper,13.f);
        label(g,subtitle,header.reduced(9,0),subdued,11.f,juce::Justification::centredRight);
        g.setColour(rail);
        g.drawHorizontalLine(header.getBottom(),static_cast<float>(header.getX()),static_cast<float>(header.getRight()));
        return r.reduced(8,7);
    }
    static void row(juce::Graphics& g,Rect r,const juce::String& a,const juce::String& b) {
        if (r.isEmpty()) return;
        r=r.reduced(0,1);
        g.setColour(well); g.fillRoundedRectangle(r.toFloat(),3.f);
        label(g,a,r.reduced(8,0),subdued,11.5f);
        label(g,b,r.reduced(8,0),subdued,10.5f,juce::Justification::centredRight);
    }
    static void mesh(juce::Graphics& g,Rect r,int across,int down) {
        g.setColour(well); g.fillRect(r);
        g.setColour(rail.withAlpha(.40f));
        for(int i=0;i<=across;++i)
            g.drawVerticalLine(r.getX()+r.getWidth()*i/across,static_cast<float>(r.getY()),static_cast<float>(r.getBottom()));
        for(int i=0;i<=down;++i)
            g.drawHorizontalLine(r.getY()+r.getHeight()*i/down,static_cast<float>(r.getX()),static_cast<float>(r.getRight()));
    }
    static void meter(juce::Graphics& g,Rect r) {
        if (r.getWidth()<22 || r.getHeight()<32) return;
        const auto shaft=r.removeFromRight(18).reduced(1,2);
        const auto slider=r.removeFromRight(10).reduced(3,3);
        g.setColour(well); g.fillRect(shaft); g.fillRect(slider);
        g.setColour(rail.withAlpha(.52f));
        const int step=juce::jmax(2,shaft.getHeight()/24);
        for(int y=shaft.getY()+2;y<shaft.getBottom()-2;y+=step)
            g.drawHorizontalLine(y,static_cast<float>(shaft.getX()+2),static_cast<float>(shaft.getRight()-2));
        constexpr const char* marks[]{"0", "-6", "-12", "-24", "-48"};
        for(int i=0;i<5;++i)
            label(g,marks[i],r.withY(r.getY()+r.getHeight()*i/5).withHeight(13),subdued,10.f,juce::Justification::centredRight);
        label(g,"--",r.removeFromBottom(13),subdued,10.f,juce::Justification::centredRight);
    }
    static void strip(juce::Graphics& g,Rect r,const juce::String& title,const juce::String& status) {
        label(g,title,r.removeFromTop(23),paper,12.f,juce::Justification::centred);
        label(g,status,r.removeFromTop(19),subdued,11.f,juce::Justification::centred);
        meter(g,r.reduced(juce::jmax(1,r.getWidth()/7),1));
    }
    static void dial(juce::Graphics& g,Rect r,const juce::String& name) {
        label(g,name,r.removeFromTop(24).reduced(5,0),subdued,12.f);
        label(g,t("未启用"),r.removeFromBottom(20),subdued,10.5f,juce::Justification::centred);
        const auto size=juce::jmax(1,juce::jmin(r.getWidth()-14,r.getHeight()-4,54));
        auto disc=r.withSizeKeepingCentre(size,size).toFloat();
        g.setColour(well); g.fillEllipse(disc);
        g.setColour(rail); g.drawEllipse(disc,1.4f);
        g.drawLine(disc.getCentreX(),disc.getCentreY(),disc.getX()+disc.getWidth()*.28f,
                   disc.getY()+disc.getHeight()*.57f,1.3f);
    }
    void scan() {
        if (inFlight_) return;
        if (worker_.joinable()) worker_.join();
        const auto epoch=++generation_;
        guard_.checking();
        inFlight_=true;
        update();
        worker_=std::jthread([safe=juce::Component::SafePointer<RackPanel>(this),epoch](std::stop_token stop) {
            const auto answer=voxgleam::rack::readEndpointInventory(stop);
            juce::MessageManager::callAsync([safe,epoch,answer] {
                if (!safe) return;
                safe->inFlight_=false;
                if (safe->generation_==epoch) safe->guard_.observed(answer);
                safe->update();
            });
        });
    }
    void update() {
        const auto state=guard_.state();
        const auto observation=guard_.inventory();
        auto title=t("设备未连接"), detail=t("仅预览。机架未申请麦克风或输出。");
        switch(state) {
            case PanelState::disconnected: break;
            case PanelState::checking: title=t("正在枚举"); detail=t("只读取端点清单，不打开设备。"); break;
            case PanelState::candidates:
                title=t("检测到候选端点");
                detail=juce::String(static_cast<juce::int64>(observation.candidatePairs))+t(" 对同组候选；未验证可用性，未打开。");
                break;
            case PanelState::noPair:
                title=t("未找到同组端点");
                detail=t("保留关闭；未选择默认设备或重新路由。");
                break;
            case PanelState::occupied:
                title=t("设备被占用");
                detail=t("监听保持关闭。不会接管其他应用或选择默认输出。");
                break;
            case PanelState::fault:
                title=t("设备读取失败");
                detail=t("保持关闭。请确认声卡连接后手动刷新。");
                break;
            case PanelState::unsupported:
                title=t("未启用设备读取");
                detail=t("非 Windows 构建只显示机架，不打开音频设备。");
                break;
        }
        state_.setColour(juce::Label::textColourId,state==PanelState::occupied||state==PanelState::fault?caution:paper);
        state_.setText(title,juce::dontSendNotification);
        detail_.setColour(juce::Label::textColourId,subdued);
        detail_.setText(detail,juce::dontSendNotification);
        check_.setEnabled(!inFlight_ && state!=PanelState::occupied);
        notArmed_.setEnabled(guard_.mayActivate());
        if (onStateChanged) onStateChanged(state);
    }
    voxgleam::rack::PanelGuard guard_;
    juce::TextButton check_,notArmed_;
    juce::Label state_,detail_;
    uint64_t generation_{};
    bool inFlight_{};
    std::jthread worker_;
public:
    std::function<void(PanelState)> onStateChanged;
};
}
