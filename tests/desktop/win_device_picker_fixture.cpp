// A real JUCE window driven by synthetic MMDevice rows only. Tests exact
// input/output controls even on a Linux runner without any Windows service.
#include "apps/desktop/win_device_picker_panel.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
using namespace std::chrono_literals;
namespace wa=voxgleam::rack::wasapi;
namespace rack=voxgleam::rack;
using State=wa::DevicePicker::State;
void need(bool yes,const char* reason) { if (!yes) throw std::runtime_error(reason); }
template<class C> C& control(Component& root,const char* id) {
    for (auto* child:root.getChildren())
        if (child->getComponentID()==id)
            if (auto* c=dynamic_cast<C*>(child)) return *c;
    throw std::runtime_error("component missing");
}
class Window final : public DocumentWindow {
public:
    Window():DocumentWindow("VoxGleam exact-selector fixture",Colours::black,0) {}
    void closeButtonPressed() override { MessageManager::getInstance()->stopDispatchLoop(); }
};
class Test final : private Timer {
public:
    Test():panel_([this](std::stop_token stop) {
        const auto n=++scans_;
        if (n==2) {
            for (auto i=0;i<200 && !stop.stop_requested();++i) std::this_thread::sleep_for(2ms);
            // Deliver a successful-but-stale result after cancellation.
        }
        if (n==3) return wa::CatalogRead{{rack::InventoryStatus::failed,0,0,0,"fixture",wa::DevicePicker::deniedCode},{}};
        constexpr wa::ContainerId laptop{1,2,3,{4}},headphones{5,6,7,{8}};
        const std::array rows{
            wa::RegistryEndpoint{wa::Flow::capture,true,L"fixture-in",{},L"Microphone Array",laptop,false,wa::EndpointKind::microphone},
            wa::RegistryEndpoint{wa::Flow::playback,true,L"fixture-out",{},L"Headphones",headphones,false,wa::EndpointKind::headphones},
        };
        return wa::CatalogRead{{rack::InventoryStatus::ok},wa::EndpointCatalog::fromRegistry(rows)};
    }) {
        panel_.setSize(720,90);
        window_.setContentNonOwned(&panel_,true);
        window_.centreWithSize(720,90);
        window_.setVisible(true);
        startTimer(10);
    }
    ~Test() override { stopTimer(); window_.clearContentComponent(); }
    bool passed() const noexcept { return stage_==4; }
private:
    void timerCallback() override {
        try {
            need(std::chrono::steady_clock::now()<until_,"device-picker fixture timed out");
            auto& refresh=control<TextButton>(panel_,"winDevice.refresh");
            auto& input=control<ComboBox>(panel_,"winDevice.input");
            auto& output=control<ComboBox>(panel_,"winDevice.output");
            auto& note=control<Label>(panel_,"winDevice.status");
            const auto& model=panel_.selection();
            switch (stage_) {
                case 0:
                    need(panel_.getPeer() && refresh.isShowing() && !scans_ && !input.isEnabled() &&
                         !output.isEnabled() && model.state()==State::idle,"default inspected or selected devices");
                    refresh.onClick(); ++stage_; return;
                case 1:
                    if (model.state()!=State::listed) return;
                    need(input.getNumItems()==1 && output.getNumItems()==1 && !input.getSelectedId() &&
                         !output.getSelectedId(),"separate empty explicit choices");
                    input.setSelectedId(input.getItemId(0),sendNotificationSync);
                    output.setSelectedId(output.getItemId(0),sendNotificationSync);
                    need(scans_==1 && model.selected(wa::Flow::capture) && model.selected(wa::Flow::playback) &&
                         model.containerHint()==wa::ContainerRelation::different &&
                         note.getText().contains(String::fromUTF8("未启用")),"cannot select independent metadata rows");
                    refresh.onClick();
                    need(model.state()==State::scanning && !input.getSelectedId() && !output.getSelectedId(),
                         "refresh did not immediately revoke old selection");
                    panel_.invalidateDeviceInventory(); ++stage_; return;
                case 2:
                    if (!refresh.isEnabled()) return;
                    need(model.state()==State::expired && !input.isEnabled() && !output.isEnabled(),
                         "stale async success resurrected expired choices");
                    refresh.onClick(); ++stage_; return;
                case 3:
                    if (!refresh.isEnabled()) return;
                    need(scans_==3 && model.state()==State::denied && !input.isEnabled() && !output.isEnabled(),
                         "permission failure should fail closed");
                    ++stage_;
                    std::puts("PASS JUCE window: no startup read, explicit independent pick, late refresh revoked, access denied no route");
                    stopTimer();
                    MessageManager::getInstance()->stopDispatchLoop();
                    return;
                default: return;
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr,"FAIL %s\n",e.what());
            stopTimer();
            MessageManager::getInstance()->stopDispatchLoop();
        }
    }
    std::atomic<unsigned> scans_{};
    ::desktop::WinDevicePickerPanel panel_;
    Window window_;
    unsigned stage_{};
    std::chrono::steady_clock::time_point until_=std::chrono::steady_clock::now()+5s;
};
}
int main() {
    ScopedJuceInitialiser_GUI gui;
    Test t;
    MessageManager::getInstance()->runDispatchLoop();
    return t.passed()?0:1;
}
