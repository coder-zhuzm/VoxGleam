// SPDX-License-Identifier: MIT
// Standalone GUI, fake output inventory. Only juce::juce_gui_basics.
#include "apps/desktop/timeline_mac_output_chooser.hpp"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
namespace g=voxgleam::desktop::timeline_mac_output_graph;
namespace ep=g::ep;
void expect(bool yes,const char* why){if(!yes)throw std::runtime_error(why);}
class Probe final:public Component,private Timer {
public:
    Probe() {
        auto host=g::chooserPorts(owner_,serial_.queue(),[this] {
            const auto now=owner_->selected();selected_.store(now?now->endpoint:0);
        });
        ui_=std::make_unique<g::OutputChooser>(std::move(host));
        addAndMakeVisible(*ui_);setSize(480,g::OutputChooser::preferredHeight);startTimer(20);
    }
    ~Probe() override {ui_.reset();serial_.stop();}
    void resized() override {if(ui_)ui_->setBounds(getLocalBounds());}
private:
    template<class T>T& find(const char* id) {
        for(auto* child:ui_->getChildren())
            if(child->getComponentID()==id)if(auto* t=dynamic_cast<T*>(child))return *t;
        throw std::runtime_error(id);
    }
    void press(const char* id) {
        auto& button=find<Button>(id);auto* accessibility=button.getAccessibilityHandler();
        expect(button.isShowing()&&button.isEnabled()&&accessibility&&
               accessibility->getActions().invoke(AccessibilityActionType::press),id);
    }
    void timerCallback() override try {
        expect(++ticks_<=300,"synthetic output chooser timeout");
        auto& combo=find<ComboBox>("timeline.output.rows");
        auto& confirm=find<Button>("timeline.output.confirm");
        switch(step_) {
            case 0:
                if(!ui_->isShowing())return;
                expect(!scans_.load()&&!selected_.load()&&!combo.isShowing()&&!confirm.isEnabled(),"mounting is inert");
                press("timeline.output.open");break;
            case 1:
                if(combo.getNumItems()!=2)return;
                expect(scans_==1&&!selected_&&!combo.getSelectedId()&&!confirm.isEnabled(),"opened explicitly, no default selection");
                combo.setSelectedId(2,sendNotificationSync);
                expect(confirm.isEnabled()&&!selected_,"choosing a display row cannot authorize output");
                press("timeline.output.confirm");break;
            case 2:
                if(!selected_ || combo.isShowing())return;
                expect(selected_==15&&scans_==1,"confirm reaches exact output key");
                press("timeline.output.open");break;
            case 3:
                if(!combo.isShowing() || combo.getNumItems()!=2 || scans_!=2)return;
                combo.setSelectedId(1,sendNotificationSync);
                expect(confirm.isEnabled()&&selected_==15,"different unconfirmed row does not replace output");
                press("timeline.output.refresh");break;
            case 4:
                if(combo.getNumItems()!=2 || scans_!=3)return;
                expect(!combo.getSelectedId()&&!confirm.isEnabled()&&selected_==15,"refresh drops prior candidate only");
                press("timeline.output.cancel");break;
            case 5:
                if(combo.isShowing())return;
                expect(scans_==3&&selected_==15,"cancel has no inventory or output effect");
                setVisible(false);setVisible(true); // ancestor visibility; no implicit open
                break;
            case 6:
                expect(scans_==3&&selected_==15&&!combo.isShowing(),"hide/reopen alone still inert");
                std::puts("PASS mounted explicit output chooser: Open, Refresh, no default, confirm exact row, dismiss");
                stopTimer();JUCEApplicationBase::getInstance()->quit();return;
        }
        ++step_;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"mount chooser step %u: %s\n",step_,e.what());
        stopTimer();JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);JUCEApplicationBase::getInstance()->quit();
    }
    std::atomic<unsigned> scans_{},selected_{};
    std::stop_source life_;
    std::shared_ptr<g::Coordinator> owner_=std::make_shared<g::Coordinator>(
        g::route::Graph{7,9,15,life_.get_token()},48000,[this](std::stop_token stop){
            if(stop.stop_requested())return ep::Snapshot{};
            ++scans_;
            return ep::Snapshot{true,{{"local.speaker",14,"Same name",{},{2,1},ep::Transport::builtIn,48000},
                                       {"local.headset",15,"Same name",{},{2,1},ep::Transport::bluetooth,48000}}};
        });
    voxgleam::desktop::timeline_project_executor::Serial serial_;
    std::unique_ptr<g::OutputChooser> ui_;
    unsigned ticks_{},step_{};
};
class App final:public JUCEApplication {
    const String getApplicationName()override{return "VoxGleam Synthetic Output Chooser";}
    const String getApplicationVersion()override{return "1";}
    void initialise(const String&)override{
        w_=std::make_unique<DocumentWindow>("Synthetic output chooser",Colours::black,0);
        w_->setContentOwned(new Probe,true);
        w_->centreWithSize(480,g::OutputChooser::preferredHeight+26);w_->setVisible(true);
    }
    void shutdown()override{w_.reset();}
    std::unique_ptr<DocumentWindow> w_;
};
}
START_JUCE_APPLICATION(App)
