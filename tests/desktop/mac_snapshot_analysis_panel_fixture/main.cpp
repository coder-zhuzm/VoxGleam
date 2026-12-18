#include "apps/desktop/transient_analysis_panel.hpp"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
namespace lab=desktop::transient_analysis;
using lib=voxgleam::app::Pcm24Snapshot;

void check(bool b,const char* reason) { if(!b) throw std::runtime_error(reason); }
template<class T> T& control(Component& c,const String& id) {
    for(auto* child:c.getChildren())
        if(child->getComponentID()==id)
            if(auto* q=dynamic_cast<T*>(child)) return *q;
    throw std::runtime_error("missing component");
}

class Probe final : public lab::Provider {
public:
    struct Request { lab::Ticket ticket; std::stop_token token; Completion done; };
    std::optional<lab::Ticket> offer{lab::Ticket{4,7}};
    std::vector<Request> requests;
    std::optional<lab::Ticket> current() const noexcept override { return offer; }
    void request(lab::Ticket t,std::stop_token cancel,Completion done) override {
        requests.push_back({t,cancel,std::move(done)});
    }
};

lib::Owner data(unsigned seconds) {
    constexpr unsigned rate=44100;
    const auto byteCount=rate*seconds*3;
    std::vector<unsigned char> b(44+byteCount);
    auto tag=[&](unsigned offset,std::string_view text) { std::copy(text.begin(),text.end(),b.begin()+offset); };
    auto put=[&](unsigned offset,std::uint32_t n,unsigned count) {
        for(unsigned i=0;i<count;++i) b[offset+i]=static_cast<unsigned char>(n>>(i*8));
    };
    tag(0,"RIFF"); put(4,36+byteCount,4); tag(8,"WAVEfmt "); put(16,16,4);
    put(20,1,2); put(22,1,2); put(24,rate,4); put(28,3*rate,4); put(32,3,2); put(34,24,2);
    tag(36,"data"); put(40,byteCount,4);
    b[46]=0x20;
    lib::Builder owned(b.size());
    owned.append(b);
    return std::move(owned).seal();
}

class Fixture final : public Component,private Timer {
public:
    explicit Fixture(std::function<void(int)> finish)
        : finish_(std::move(finish)),probe_(std::make_shared<Probe>()),
          panel_(std::make_unique<lab::Panel>(probe_)),originalProject_(0xace),bytes_(data(48)) {
        addAndMakeVisible(*panel_);
        setSize(560,340);
        startTimer(20);
    }
    void resized() override { if(panel_) panel_->setBounds(getLocalBounds()); }
private:
    void timerCallback() override try {
        if(++checks_>450) throw std::runtime_error("timeout");
        const auto request=[&] { control<TextButton>(*panel_,"snapshot.open").onClick(); };
        const auto analyze=[&] { control<TextButton>(*panel_,"snapshot.analyze").onClick(); };
        const auto runEnabled=[&] { return control<TextButton>(*panel_,"snapshot.analyze").isEnabled(); };
        const auto state=[&] { return control<Label>(*panel_,"snapshot.status").getText(); };
        const auto contains=[&](const char* text) { return state().contains(String::fromUTF8(text)); };
        const auto reply=[&](unsigned i,lab::Ticket t) { probe_->requests.at(i).done(t,bytes_); };
        switch(step_) {
          case 0:
            check(probe_->requests.empty(),"opening panel requested capture without a click");
            request(); check(probe_->requests.size()==1,"explicit request missing");
            probe_->offer=lab::Ticket{5,8}; panel_->refresh();
            check(probe_->requests.front().token.stop_requested(),"recapture did not cancel");
            reply(0,{4,7});
            check(!runEnabled(),"late request populated waveform");
            request(); check(probe_->requests.size()==2,"replacement only after click");
            reply(1,{4,7});
            check(!runEnabled(),"wrong reply ticket populated waveform");
            request(); check(probe_->requests.size()==3,"replacement retry missing");
            reply(2,{5,8}); ++step_;
            break;
          case 1:
            if(!contains("最多 30 秒")) return;
            check(!runEnabled() && contains("打开干声"),"48-s range must stay selected with a longer-range route");
            check(control<Slider>(*panel_,"snapshot.last").getValue()==44100*48,"initial take silently trimmed");
            control<Slider>(*panel_,"snapshot.first").setValue(44100*5,sendNotificationSync);
            {
                auto& button=control<TextButton>(*panel_,"snapshot.limit-range");
                check(button.isShowing() && button.isEnabled() && !runEnabled(),"explicit choice missing");
                button.onClick();
                check(!button.isShowing() && runEnabled() && !contains("诊断完成") && probe_->requests.size()==3,
                      "quick range triggered processing, or failed to enable diagnosis");
                check(control<Slider>(*panel_,"snapshot.first").getValue()==44100*5 &&
                      control<Slider>(*panel_,"snapshot.last").getValue()==44100*35,
                      "quick range must start at chosen frame and end exactly 30 seconds later");
            }
            control<Slider>(*panel_,"snapshot.last").setValue(44100*48,sendNotificationSync);
            control<Slider>(*panel_,"snapshot.first").setValue(44100*47,sendNotificationSync);
            control<TextButton>(*panel_,"snapshot.limit-range").onClick();
            check(runEnabled() && control<Slider>(*panel_,"snapshot.first").getValue()==44100*47 &&
                  control<Slider>(*panel_,"snapshot.last").getValue()==44100*48,
                  "one-second tail moved or was padded by a stale quick action");
            control<Slider>(*panel_,"snapshot.first").setValue(0,sendNotificationSync);
            control<Slider>(*panel_,"snapshot.last").setValue(44100*8,sendNotificationSync);
            check(runEnabled(),"valid selection unavailable");
            analyze(); ++step_;
            break;
          case 2:
            if(!contains("诊断完成")) return;
            check(contains("0.250"),"wrong analyzed peak");
            control<Slider>(*panel_,"snapshot.first").setValue(1,sendNotificationSync);
            check(!contains("诊断完成"),"old result shown for a new range");
            analyze();
            // Same message thread: late worker callback cannot land before revocation.
            probe_->offer=lab::Ticket{6,9}; panel_->refresh(); ++step_;
            break;
          case 3:
            if(!control<TextButton>(*panel_,"snapshot.open").isEnabled()) return;
            check(!contains("诊断完成") && !runEnabled(),"stale diagnostic committed");
            check(originalProject_==0xace,"isolated panel changed sibling state");
            request(); check(probe_->requests.size()==4,"close-race request missing");
            panel_->close();
            check(probe_->requests[3].token.stop_requested(),"close did not cancel");
            reply(3,{6,9});
            check(!runEnabled(),"closed panel accepted reply");
            panel_.reset();
            reply(3,{6,9}); // callback after component destruction is inert
            std::puts("PASS 48s untrimmed, explicit 5-35s bounded selection, manual full-WAV route, diagnosis and stale/close fences");
            stopTimer(); finish_(0);
            break;
        }
    } catch(const std::exception& e) {
        std::fprintf(stderr,"%s\n",e.what());
        stopTimer(); finish_(1);
    }
    const std::function<void(int)> finish_;
    std::shared_ptr<Probe> probe_;
    std::unique_ptr<lab::Panel> panel_;
    const int originalProject_;
    lib::Owner bytes_;
    unsigned checks_{},step_{};
};

class App final : public JUCEApplication {
public:
    const String getApplicationName() override { return "VoxGleam Snapshot UI Fixture"; }
    const String getApplicationVersion() override { return "1"; }
    void initialise(const String&) override {
        win_=std::make_unique<DocumentWindow>("Synthetic Snapshot Fixture",Colours::black,
             DocumentWindow::allButtons);
        win_->setUsingNativeTitleBar(true);
        win_->setContentOwned(new Fixture([this](int code){setApplicationReturnValue(code);quit();}),true);
        win_->centreWithSize(560,340);
        win_->setVisible(true);
    }
    void shutdown() override { win_.reset(); }
private:
    std::unique_ptr<DocumentWindow> win_;
};
}
START_JUCE_APPLICATION(App)
