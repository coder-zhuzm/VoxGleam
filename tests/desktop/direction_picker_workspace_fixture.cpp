// Both real navigation surfaces are exercised with synthetic metadata.
// No native reader, default endpoint selection, device, or permission API.
#include "apps/desktop/direction_picker_workspace.hpp"
#include "apps/desktop/mac_endpoint_picker.hpp"
#include "apps/desktop/win_device_picker_panel.hpp"
#include <atomic>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
using namespace std::chrono_literals;
namespace ma=voxgleam::rack::mac_endpoints;
namespace wa=voxgleam::rack::wasapi;
namespace rack=voxgleam::rack;
String t(const char* str) {return String::fromUTF8(str);}
void check(bool ok,const char* message) {if(!ok) throw std::runtime_error(message);}

struct Gate {
    std::atomic<int> reads{};
    std::atomic<bool> cancelled{},release{};
    void mockDelay(std::stop_token stop) noexcept {
        if (++reads!=2) return;
        const auto end=std::chrono::steady_clock::now()+3s;
        while (std::chrono::steady_clock::now()<end && !release) {
            if (stop.stop_requested()) cancelled=true;
            std::this_thread::sleep_for(1ms);
        }
    }
};
Gate windows,mac;
ma::Snapshot readMac(std::stop_token stop) noexcept {
    mac.mockDelay(stop);
    return {true,{{"mock-mac-input",31,"Internal Mic",{1},{},ma::Transport::builtIn,48000},
                  {"mock-mac-output",32,"BT Headset",{},{2},ma::Transport::bluetooth,44100}}};
}
wa::CatalogRead readWin(std::stop_token stop) noexcept {
    windows.mockDelay(stop);
    constexpr wa::ContainerId builtIn{1,2,3,{4}},headset{5,6,7,{8}};
    const std::array rows{
        wa::RegistryEndpoint{wa::Flow::capture,true,L"mock-win-input",{},L"Internal Mic",builtIn,false,wa::EndpointKind::microphone},
        wa::RegistryEndpoint{wa::Flow::playback,true,L"mock-win-output",{},L"BT Headset",headset,false,wa::EndpointKind::headphones},
    };
    return {{rack::InventoryStatus::ok},wa::EndpointCatalog::fromRegistry(rows)};
}
using Mac=desktop::ExclusiveRackWorkspace<desktop::DirectionPickerTraits<desktop::MacEndpointPicker,&readMac>>;
using Win=desktop::ExclusiveRackWorkspace<desktop::DirectionPickerTraits<desktop::WinDevicePickerPanel,&readWin>>;

template<class C> C* child(Component& root,const String& id) {
    if (auto* c=dynamic_cast<C*>(&root); c && c->getComponentID()==id) return c;
    for (auto* item:root.getChildren())
        if (auto* c=child<C>(*item,id)) return c;
    return nullptr;
}
template<class C> C& need(Component& root,const String& id) {
    auto* c=child<C>(root,id);
    check(c!=nullptr,"missing control");
    return *c;
}
class Probe final : public Component,private Timer {
public:
    Probe() {
        addAndMakeVisible(mac_);
        addChildComponent(win_);
        setSize(760,400);
        startTimer(15);
    }
    ~Probe() override {stopTimer();mac.release=true;windows.release=true;}
    void resized() override {mac_.setBounds(getLocalBounds());win_.setBounds(getLocalBounds());}
private:
    template<class Work> bool run(Work& panel,Gate& gate,const String& prefix) {
        auto& device=need<Button>(panel,"rack.workspace.devices");
        auto& classic=need<Button>(panel,"rack.workspace.classic");
        auto& refresh=need<Button>(panel,prefix+".refresh");
        auto& input=need<ComboBox>(panel,prefix+".input");
        auto& output=need<ComboBox>(panel,prefix+".output");
        auto& note=need<Label>(panel,prefix+".status");
        auto& wait=need<Label>(panel,"rack.workspace.wait");
        check(!panel.armEnabled() && panel.state()==rack::PanelState::disconnected,
              "read-only entry affected route state");
        switch (step_) {
            case 0:
                panel.enteredRack(false);
                check(device.isShowing() && !device.isEnabled() && !refresh.isShowing() && !gate.reads,
                      "entry bypassed Analysis stop or started inventory");
                panel.enteredRack(true);
                check(device.isEnabled(),"read-only entry not visible after Analysis release");
                device.onClick();
                check(!gate.reads && refresh.isShowing() && !input.getSelectedId() && !output.getSelectedId() &&
                      !input.isEnabled() && !output.isEnabled(),"entry selected default or read inventory");
                refresh.onClick();
                break;
            case 1:
                if (!input.isEnabled() || !output.isEnabled()) return false;
                check(gate.reads==1 && input.getNumItems()==1 && output.getNumItems()==1 &&
                      !input.getSelectedId() && !output.getSelectedId(),"refresh selected a default or crossed directions");
                input.setSelectedId(input.getItemId(0),sendNotificationSync);
                check(input.getText().contains("Internal Mic") && !output.getSelectedId() &&
                      note.getText().contains(t("仅选择，未启动")),"input gesture selected output or started audio");
                output.setSelectedId(output.getItemId(0),sendNotificationSync);
                check(output.getText().contains("BT Headset") && !output.getText().contains("mock-") &&
                      note.getText().contains(t("仅选择，未启动")),"explicit output choice missing or misleading");
                refresh.onClick(); // slow second read
                break;
            case 2:
                if (gate.reads!=2) return false;
                panel.requestAnalysis([this]{++analysis_;});
                check(wait.isShowing() && wait.getText().contains(t("设备列表读取")) &&
                      !device.isEnabled() && !classic.isEnabled() && !analysis_,"left while inventory still outstanding");
                break;
            case 3:
                if (!gate.cancelled) return false;
                check(!analysis_,"cancel request was treated as worker completion");
                gate.release=true;
                break;
            case 4:
                if (!analysis_) return false;
                check(analysis_==1 && !refresh.isShowing() && !device.isEnabled(),"late result mutated Analysis departure");
                panel.enteredRack(true);
                device.onClick();
                check(refresh.isShowing() && refresh.isEnabled() && !input.getNumItems() &&
                      !output.getNumItems() && !input.getSelectedId() && !output.getSelectedId() &&
                      gate.reads==2,"stale inventory or automatic reopening on re-entry");
                classic.onClick();
                break;
            case 5:
                if (refresh.isShowing()) return false;
                check(classic.isEnabled() && device.isEnabled() && gate.reads==2,"could not return to classic rack");
                break;
        }
        ++step_;
        return step_==6;
    }
    void timerCallback() override try {
        check(++ticks_<600,"workspace fixture timeout");
        if (part_==0 && run(mac_,mac,"macDevice")) {
            std::puts("PASS Mac read-only device tab: idle at entry, exact independent choices, wait for cancellation, no Analysis carryover");
            ++part_; step_=analysis_=0;
            mac_.setVisible(false);
            win_.setVisible(true);
        } else if (part_==1 && run(win_,windows,"winDevice")) {
            std::puts("PASS Win read-only device tab: idle at entry, exact independent choices, wait for cancellation, no Analysis carryover");
            stopTimer();
            JUCEApplicationBase::getInstance()->quit();
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr,"picker workspace part %u step %u: %s\n",part_,step_,error.what());
        stopTimer();
        JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);
        JUCEApplicationBase::getInstance()->quit();
    }
    Mac mac_;
    Win win_;
    unsigned ticks_{},part_{},step_{},analysis_{};
};
class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "Read-only direction picker workspace fixture";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override {
        window_=std::make_unique<DocumentWindow>("Synthetic device workspace",Colours::black,0);
        window_->setContentOwned(new Probe,true);
        window_->centreWithSize(760,400);
        window_->setVisible(true);
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<DocumentWindow> window_;
};
}
START_JUCE_APPLICATION(App)
