// Drive the actual Rack -> Audio Devices workspace, never real Windows I/O.
#include "apps/desktop/direction_picker_workspace.hpp"
#include "apps/desktop/win_device_picker_panel.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
using namespace juce;
using namespace std::chrono_literals;
namespace wa=voxgleam::rack::wasapi;
namespace mic=desktop::winMicPrivacy;
using Picker=desktop::WinDevicePickerPanel;

String t(const char* s) {return String::fromUTF8(s);}
void need(bool ok,const char* what) {if(!ok) throw std::runtime_error(what);}
template <class C>
C* find(Component& root,const String& id={}) {
    if (auto* c=dynamic_cast<C*>(&root); c && (id.isEmpty() || c->getComponentID()==id)) return c;
    for (auto* child:root.getChildren())
        if (auto* p=find<C>(*child,id)) return p;
    return nullptr;
}
template<class C>
C& get(Component& root,const char* id) {
    auto* c=find<C>(root,id);
    need(c!=nullptr,id);
    return *c;
}
bool has(const Label& l,const char* s) { return l.getText().contains(t(s)); }

wa::CatalogRead fakeCatalog(std::stop_token) {
    using E=wa::RegistryEndpoint;
    using K=wa::EndpointKind;
    using F=wa::Flow;
    const std::array rows{
        E{F::capture,true,L"not-a-caption-A",{},L"Internal Microphone",{},false,K::microphone},
        E{F::capture,true,L"not-a-caption-B",{},L"USB Headset",{},false,K::headset},
        E{F::playback,true,L"not-a-caption-C",{},L"USB Headset",{},false,K::headphones},
    };
    return {{voxgleam::rack::InventoryStatus::ok},wa::EndpointCatalog::fromRegistry(rows)};
}
struct Faults {
    std::atomic<unsigned> refreshes{},calls{},cancellation{},completed{};
    std::atomic<unsigned> release{};
    wa::CatalogRead catalog(std::stop_token stop) {
        ++refreshes;
        return fakeCatalog(stop);
    }
    mic::Status permission(mic::ExplicitCheck& request,std::stop_token stop) {
        return mic::check(request,true,[&]{
            const auto n=++calls;
            if (n==2 || n==4 || n==5) {
                const auto timeout=std::chrono::steady_clock::now()+4s;
                while(release<n && std::chrono::steady_clock::now()<timeout) {
                    if (stop.stop_requested()) cancellation.store(n);
                    std::this_thread::sleep_for(2ms);
                }
            }
            ++completed;
            // Force the old read to return Allowed after being invalidated.
            return mic::Raw{mic::Observation::returnedEnum,n==3?2:4};
        });
    }
};
const auto fake=std::make_shared<Faults>();
Picker::Readers testReaders() {
    return {[keep=fake](std::stop_token s){return keep->catalog(s);},
            [keep=fake](mic::ExplicitCheck& c,std::stop_token s){return keep->permission(c,s);}};
}
using ProductionTraits=desktop::DirectionPickerTraits<Picker,&fakeCatalog>;
struct FixtureTraits final {
    using Page=Picker;
    static constexpr auto selectionOnly=ProductionTraits::selectionOnly;
    static constexpr auto title=ProductionTraits::title;
    static auto bounds(juce::Rectangle<int> r) {return ProductionTraits::bounds(r);}
    static void stop(Page& picker) {ProductionTraits::stop(picker);}
    static auto access() {return testReaders();}
};
using Work=desktop::ExclusiveRackWorkspace<FixtureTraits>;
using ExactConstructor=desktop::ExclusiveRackWorkspace<ProductionTraits>;

class Window final : public DocumentWindow {
public:
    Window():DocumentWindow("VoxGleam synthetic Windows device workspace",Colours::black,0) {}
    void closeButtonPressed() override { MessageManager::getInstance()->stopDispatchLoop(); }
};
class Proof final : private Timer {
public:
    Proof() {
        // Verify precisely the one-argument host constructor used by the
        // Windows desktop. Never show/click the native reader on Windows CI.
        ExactConstructor normal;
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER) && VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER && \
    defined(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC) && VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC
        need(find<TextButton>(normal,"winglobalmic.check"),"native two-opt-in host not mounted");
#else
        need(!find<TextButton>(normal,"winglobalmic.check"),"default host mounted a diagnostic");
#endif
        win.setContentNonOwned(&work,false);
        win.centreWithSize(760,330);
        win.setVisible(true);
        startTimer(15);
    }
    ~Proof() override {
        stopTimer();
        fake->release.store(100);
        win.clearContentComponent();
    }
    bool passed() const noexcept {return stage==12;}
private:
    void go() {++stage; deadline=std::chrono::steady_clock::now()+4s;}
    void timerCallback() override try {
        need(std::chrono::steady_clock::now()<deadline,"timeout");
        auto& tab=get<TextButton>(work,"rack.workspace.devices");
        auto& check=get<TextButton>(work,"winglobalmic.check");
        auto& refresh=get<TextButton>(work,"winDevice.refresh");
        auto& input=get<ComboBox>(work,"winDevice.input");
        auto& output=get<ComboBox>(work,"winDevice.output");
        auto& status=get<Label>(work,"winglobalmic.status");
        auto& choice=get<Label>(work,"winglobalmic.selection");
        auto& picker=*find<Picker>(work);
        const auto& model=picker.selection();
        const auto silent=[&] {
            return !work.armEnabled() && work.state()==voxgleam::rack::PanelState::disconnected &&
                   !model.opensAudio() && model.microphoneAccess()==wa::DevicePicker::MicrophoneAccess::notChecked;
        };
        need(silent(),"a system status changed a capture grant or audio route");
        switch(stage) {
            case 0:
                work.enteredRack(false);
                tab.onClick();
                need(!tab.isEnabled() && !check.isShowing() && !refresh.isShowing(),"bypassed Analysis release");
                work.enteredRack(true);
                tab.onClick();
                need(win.getPeer() && check.isShowing() && check.isEnabled(),
                    "working Check affordance not shown after opening device tab");
                need(!fake->calls && !fake->refreshes && has(status,"尚未检查") && has(choice,"未选择输入"),
                    "mounted panel ran an implicit read");
                need(check.getScreenBounds().getY()>input.getScreenBounds().getBottom(),
                    "Check button overlaps the existing device controls");
                check.onClick(); check.onClick();
                break;
            case 1:
                if(!check.isEnabled()) return;
                need(fake->calls==1 && !fake->refreshes && !input.getSelectedId() && !output.getSelectedId() &&
                    has(status,"已允许本应用") && has(status,"不是设备授权"),
                    "explicit global check needed hardware or changed picker");
                refresh.onClick();
                need(has(status,"尚未检查"),"refresh retained completed status");
                break;
            case 2:
                if(model.state()!=wa::DevicePicker::State::listed) return;
                need(fake->refreshes==1 && input.getNumItems()==2 && output.getNumItems()==1 &&
                    !input.getSelectedId() && !output.getSelectedId(),"fixture catalog auto-selected/crossed directions");
                input.setSelectedId(input.getItemId(0),sendNotificationSync);
                need(has(choice,"Internal Microphone") && !has(choice,"not-a-caption") && fake->calls==1,
                    "host failed to display sanitized exact capture row or silently queried");
                check.onClick();
                break;
            case 3:
                if(fake->calls!=2) return;
                refresh.onClick(); // real host event, not a test-only call to the presenter
                need(!input.getSelectedId() && !check.isEnabled() && has(status,"已取消") &&
                    has(choice,"未选择输入"),"started refresh did not cancel old check / clear old context");
                break;
            case 4:
                if(fake->cancellation!=2 || model.state()!=wa::DevicePicker::State::listed) return;
                input.setSelectedId(input.getItemId(1),sendNotificationSync);
                output.setSelectedId(output.getItemId(0),sendNotificationSync);
                need(has(choice,"USB Headset") && has(choice,"耳麦") && !has(choice,"耳机") && fake->calls==2,
                    "output selection shadowed the capture row or queried system status");
                fake->release.store(2);
                break;
            case 5:
                if(!check.isEnabled()) return;
                need(has(status,"尚未检查") && input.getSelectedId() && output.getSelectedId() &&
                    model.selected(wa::Flow::capture)==static_cast<unsigned>(input.getSelectedId()),
                    "stale Allowed changed an explicit direction/status");
                check.onClick();
                break;
            case 6:
                if(!check.isEnabled()) return;
                need(fake->calls==3 && has(status,"已拒绝") && has(choice,"USB Headset"),
                    "fresh system deny not shown");
                output.setSelectedId(0,sendNotificationSync);
                need(has(status,"已拒绝") && has(choice,"USB Headset") && input.getSelectedId(),
                    "output-only change invalidated/retargeted input context");
                check.onClick();
                break;
            case 7:
                if(fake->calls!=4) return;
                picker.invalidateDeviceInventory(); // real host hook for topology invalidation
                need(!input.getSelectedId() && has(choice,"未选择输入") &&
                    has(status,"已取消") && fake->refreshes==2,"topology changed without cancel / cleared input");
                break;
            case 8:
                if(fake->cancellation!=4) return;
                fake->release.store(4);
                if(!check.isEnabled()) return;
                need(has(status,"尚未检查"),"topology accepted late result");
                check.onClick();
                break;
            case 9:
                if(fake->calls!=5) return;
                departStarted=std::chrono::steady_clock::now();
                work.requestQuit([this]{++departed;});
                // The actual Rack departure must disable any new check while waiting.
                need(!check.isShowing() && !check.isEnabled(),"departure still allows a system read");
                check.onClick();
                break;
            case 10:
                if(!departed || fake->cancellation!=5) return;
                need(departed==1 && fake->completed==4 &&
                    std::chrono::steady_clock::now()-departStarted<850ms,
                    "quit waited on the non-cancellable status worker");
                work.enteredRack(true);
                tab.onClick();
                need(check.isShowing() && !check.isEnabled() && has(status,"已取消") && !input.getSelectedId(),
                    "re-entry revived old permission or picked a device");
                fake->release.store(5);
                // A second timer phase will prove a late completion cannot repaint.
                ++stage;
                return;
            case 11:
                if(!check.isEnabled()) return;
                need(fake->calls==5 && fake->refreshes==2 && has(status,"尚未检查") &&
                    has(choice,"未选择输入") && !input.getSelectedId(),
                    "late completion reopened stale state or re-read resources");
                ++stage;
                std::puts("PASS Windows Rack -> Audio Devices hosts same-process system microphone status: opt-in, no implicit action, exact choice, refresh/topology/quit cancellation, stale replies rejected");
                stopTimer();
                MessageManager::getInstance()->stopDispatchLoop();
                return;
            default: return;
        }
        go();
    } catch(const std::exception& e) {
        std::fprintf(stderr,"FAIL stage %u: %s\n",stage,e.what());
        stopTimer();
        MessageManager::getInstance()->stopDispatchLoop();
    }
    Work work;
    Window win;
    unsigned stage{},departed{};
    std::chrono::steady_clock::time_point deadline=std::chrono::steady_clock::now()+4s,departStarted;
};
}
int main() {
    juce::ScopedJuceInitialiser_GUI gui;
    try {
        Proof proof;
        juce::MessageManager::getInstance()->runDispatchLoop();
        return proof.passed()?0:1;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"FAIL %s\n",e.what());
        return 1;
    }
}
