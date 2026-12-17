// Real JUCE window, fake Windows picker catalog and permission results.
// No COM, no actual permission API, device, output or external process.
#include "apps/desktop/win_device_picker_panel.hpp"
#include "apps/desktop/win_mic_privacy_panel.hpp"
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
using namespace juce;
using namespace std::chrono_literals;
namespace wa=voxgleam::rack::wasapi;
namespace app=voxgleam::rack;
namespace mic=desktop::winMicPrivacy;
using Privacy=desktop::WinMicPrivacyPanel;
void need(bool ok,const char* why){if (!ok) throw std::runtime_error(why);}
template<class C> C& child(Component& root,const char* id) {
    for (auto* c:root.getChildren())
        if (c->getComponentID()==id)
            if (auto* out=dynamic_cast<C*>(c)) return *out;
    throw std::runtime_error("component missing");
}
class Window final : public DocumentWindow {
public:
    Window():DocumentWindow("VoxGleam private system-status fixture",Colours::black,0) {}
    void closeButtonPressed() override { MessageManager::getInstance()->stopDispatchLoop(); }
};
class Host final : public Component {
public:
    Host(): picker([](std::stop_token) {
        const std::array rows{
            wa::RegistryEndpoint{wa::Flow::capture,true,L"fixture-capture-one",{},L"Built-in Microphone",{},false,wa::EndpointKind::microphone},
            wa::RegistryEndpoint{wa::Flow::capture,true,L"fixture-capture-two",{},L"USB Headset",{},false,wa::EndpointKind::headset},
        };
        return wa::CatalogRead{{app::InventoryStatus::ok},wa::EndpointCatalog::fromRegistry(rows)};
    }) {addAndMakeVisible(picker);}
    void resized() override {
        auto box=getLocalBounds();
        picker.setBounds(box.removeFromTop(85));
        if (view) view->setBounds(box.removeFromTop(105));
    }
    void mount(Privacy::Reader read) {
        view=std::make_unique<Privacy>(std::move(read));
        addAndMakeVisible(*view);
        resized();
    }
    void unmount() {view.reset();}
    // Mimic only the root's future UI composition: copy presentation facts,
    // never set picker selection inside the privacy panel/provider.
    void syncLabel() {
        const auto& choice=picker.selection();
        const auto slot=choice.selected(wa::Flow::capture);
        String label;
        if (slot) label=String(choice.rows()[slot-1].label().c_str());
        view->followSelection({choice.revision(),slot,label});
    }
    desktop::WinDevicePickerPanel picker;
    std::unique_ptr<Privacy> view;
};
struct Fake {
    std::atomic<unsigned> used{},completed{};
    std::atomic_bool releaseSecond{},releaseFourth{},sawSecondCancel{},sawFourthCancel{};
    [[nodiscard]] mic::Status read(mic::ExplicitCheck& action,std::stop_token stop) {
        return mic::check(action,true,[&] {
            const auto n=++used;
            if (n==2 || n==4) {
                auto& resumed=n==2?releaseSecond:releaseFourth;
                auto& cancelled=n==2?sawSecondCancel:sawFourthCancel;
                const auto until=std::chrono::steady_clock::now()+4s;
                while(!resumed.load() && std::chrono::steady_clock::now()<until) {
                    if (stop.stop_requested()) cancelled.store(true);
                    std::this_thread::sleep_for(2ms);
                }
            }
            ++completed;
            // Even a stale read returns Allowed, so the widget must discard.
            return mic::Raw{mic::Observation::returnedEnum,n==3?2:4};
        });
    }
};
class Proof final : private Timer {
public:
    Proof() {
        panelWithFake();
        host.setSize(760,200);
        window.setContentNonOwned(&host,true);
        window.centreWithSize(760,200);
        window.setVisible(true);
        startTimer(12);
    }
    ~Proof() override {
        stopTimer();
        state->releaseSecond.store(true);
        state->releaseFourth.store(true);
        window.clearContentComponent();
    }
    bool passed() const noexcept {return stage==10;}
private:
    void panelWithFake() {
        host.mount([keep=state](mic::ExplicitCheck& action,std::stop_token stop) {return keep->read(action,stop);});
    }
    auto btn() -> TextButton& {return child<TextButton>(*host.view,"winglobalmic.check");}
    auto amount() -> String {return child<Label>(*host.view,"winglobalmic.status").getText();}
    auto inputLine() -> String {return child<Label>(*host.view,"winglobalmic.selection").getText();}
    static bool has(const String& msg,const char* word) {return msg.contains(String::fromUTF8(word));}
    void go() {++stage; deadline=std::chrono::steady_clock::now()+4s;}
    void timerCallback() override {
        try {
            need(std::chrono::steady_clock::now()<deadline,"JUCE microphone diagnostics timed out");
            auto& input=child<ComboBox>(host.picker,"winDevice.input");
            const auto& model=host.picker.selection();
            switch(stage) {
                case 0:
                    need(host.getPeer() && host.view->isShowing() && btn().isEnabled() && !state->used &&
                         has(amount(),"尚未检查") && has(inputLine(),"未选择输入"),"mount queried or needs device");
                    btn().onClick();
                    btn().onClick(); // disabled button with a stale programmatic callback
                    go(); return;
                case 1:
                    if (!btn().isEnabled()) return;
                    need(state->used==1 && has(amount(),"已允许本应用") && has(amount(),"不是设备授权") &&
                         !input.getSelectedId() && model.state()==wa::DevicePicker::State::idle,"global result changed picker");
                    host.view->invalidate(); // explicit refresh hook, before async picker result
                    child<TextButton>(host.picker,"winDevice.refresh").onClick();
                    go(); return;
                case 2:
                    if (model.state()!=wa::DevicePicker::State::listed) return;
                    need(input.getNumItems()==2 && !input.getSelectedId(),"fake endpoints not ready");
                    input.setSelectedId(input.getItemId(0),sendNotificationSync);
                    host.syncLabel();
                    need(inputLine().contains("Built-in Microphone") && state->used==1 &&
                         has(amount(),"尚未检查"),"selection silently queried or mapped wrong endpoint");
                    btn().onClick();
                    go(); return;
                case 3:
                    if (state->used!=2) return;
                    host.view->invalidate(); // refresh notification alone, no selection change yet
                    need(!btn().isEnabled() && inputLine().contains("Built-in Microphone") &&
                         has(amount(),"已取消"),"refresh did not revoke ongoing check without changing selection");
                    input.setSelectedId(input.getItemId(1),sendNotificationSync);
                    host.syncLabel();
                    need(inputLine().contains("USB Headset") && state->used==2,
                         "selection did not update informational label or ran an implicit new check");
                    go(); return;
                case 4:
                    if (!state->sawSecondCancel) return;
                    state->releaseSecond.store(true);
                    go(); return;
                case 5:
                    if (!btn().isEnabled()) return;
                    need(state->used==2 && has(amount(),"尚未检查") && inputLine().contains("USB Headset") &&
                         model.selected(wa::Flow::capture)==static_cast<unsigned>(input.getSelectedId()),
                         "late Allow result repainted / current input changed");
                    btn().onClick(); go(); return;
                case 6:
                    if (!btn().isEnabled()) return;
                    need(state->used==3 && has(amount(),"已拒绝") && inputLine().contains("USB Headset"),
                         "fresh global denied misrepresented");
                    btn().onClick(); go(); return;
                case 7: {
                    if (state->used!=4) return;
                    const auto began=std::chrono::steady_clock::now();
                    host.unmount(); // must not wait for intentionally sleeping provider
                    need(std::chrono::steady_clock::now()-began<350ms,
                         "panel destruction blocked on the uninterruptible status worker");
                    panelWithFake();
                    host.syncLabel();
                    need(btn().isEnabled() && state->used==4 && has(amount(),"尚未检查") &&
                         inputLine().contains("USB Headset"),"closing waited/reused permission/selection");
                    go(); return;
                }
                case 8:
                    if (!state->sawFourthCancel) return;
                    state->releaseFourth.store(true);
                    go(); return;
                case 9:
                    if (state->completed!=4) return;
                    need(btn().isEnabled() && state->used==4 && has(amount(),"尚未检查") &&
                         inputLine().contains("USB Headset"),"late old widget result repainted new widget");
                    ++stage;
                    stopTimer(); MessageManager::getInstance()->stopDispatchLoop();
                    std::puts("PASS JUCE same-process privacy panel: no mount/hardware query, one click, global Allowed/denied, exact picker untouched, refresh cancellation, discarded late result, nonblocking close");
                    return;
                default: return;
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr,"FAIL %s\n",e.what());
            stopTimer(); MessageManager::getInstance()->stopDispatchLoop();
        }
    }
    std::shared_ptr<Fake> state=std::make_shared<Fake>();
    Host host;
    Window window;
    unsigned stage{};
    std::chrono::steady_clock::time_point deadline=std::chrono::steady_clock::now()+4s;
};
}
int main() {
    ScopedJuceInitialiser_GUI gui;
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER) && VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER
    // Verify the optional provider can be formed; DO NOT invoke it.
    if (!Privacy::sameExecutableReader()) return 1;
#else
    if (Privacy::sameExecutableReader()) return 1;
#endif
    Proof test;
    MessageManager::getInstance()->runDispatchLoop();
    return test.passed()?0:1;
}
