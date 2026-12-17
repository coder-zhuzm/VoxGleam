// GUI-only JUCE test using an injected synthetic registry, never Core Audio.
#include "apps/desktop/mac_endpoint_picker.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>

namespace {
using namespace voxgleam::rack::mac_endpoints;
std::atomic<int> calls{};
Snapshot readMock(std::stop_token stop) noexcept {
    const auto pass=++calls;
    if (pass==4) return {};
    if (pass==5) {
        while (!stop.stop_requested()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Snapshot data{true,{{"uid1",11,"Built-in Mic",{1},{},Transport::builtIn,48000},
                        {"uid2",22,"Speaker",{},{2},Transport::builtIn,48000},
                        {"uid3",33,"Headset",{1},{2},Transport::bluetooth,44100},
                        {"uid4",44,"Speaker",{},{2},Transport::usb,44100},
                        {"uid5",55,"No audio",{},{},Transport::other,0},
                        {"uid6",66,"Leak uid6",{1},{},Transport::usb,44100}}};
    if (pass==2) std::reverse(data.rows.begin(),data.rows.end());
    if (pass==3) data.rows[0].uid="new";
    return data;
}

struct Test final : private juce::Timer {
    desktop::MacEndpointPicker page{&readMock};
    juce::TextButton* refresh{};
    juce::ComboBox *in{},*out{};
    int step{},ticks{},error{};
    void start() {
        page.setSize(810,246);
        for (auto* child:page.getChildren()) {
            if (auto* button=dynamic_cast<juce::TextButton*>(child)) refresh=button;
            if (auto* box=dynamic_cast<juce::ComboBox*>(child)) {
                if (box->getTitle()==juce::String::fromUTF8("输入设备")) in=box;
                if (box->getTitle()==juce::String::fromUTF8("输出设备")) out=box;
            }
        }
        startTimer(5);
    }
    void finish(int code) {
        error=code;
        stopTimer();
        juce::MessageManager::getInstance()->stopDispatchLoop();
    }
    void timerCallback() override {
        if (!refresh || !in || !out || in->getBounds().intersects(out->getBounds())) return finish(1);
        if (++ticks>800) return finish(2);
        if (step<5 && !refresh->isEnabled()) return;
        switch (step) {
            case 0:
                if (calls || in->isEnabled() || out->isEnabled()) return finish(3);
                break;
            case 1:
                if (in->getNumItems()!=2 || out->getNumItems()!=3 || in->getSelectedId() ||
                    out->getSelectedId() || !in->isEnabled() || !out->isEnabled()) return finish(4);
                in->setSelectedId(1,juce::sendNotificationSync);
                out->setSelectedId(1,juce::sendNotificationSync);
                if (calls!=1 || !in->getText().contains("Mic") || !out->getText().contains("Speaker") ||
                    out->getText().contains("USB")) return finish(5);
                break;
            case 2:
                if (in->getSelectedId()!=2 || out->getSelectedId()!=3) return finish(6);
                break;
            case 3:
                if (in->getSelectedId() || out->getSelectedId()!=1) return finish(7);
                break;
            case 4:
                if (in->getNumItems() || out->getNumItems()) return finish(8);
                break;
            case 5:
                if (calls!=5) return;
                page.leave();
                ++step;
                return;
            case 6:
                if (!page.mayLeave()) return;
                page.entered();
                if (in->isEnabled() || out->isEnabled() || !refresh->isEnabled() || calls!=5)
                    return finish(9);
                std::puts("PASS JUCE lazy scan, two direction menus, no defaults/UID leak, exact retention, "
                          "fail closed, late result ignored, no auto-reopen");
                return finish(0);
        }
        ++step;
        refresh->onClick();
        if (in->isEnabled() || out->isEnabled() || refresh->isEnabled()) finish(10);
    }
};
}
int main() {
    juce::ScopedJuceInitialiser_GUI gui;
    Test test;
    test.start();
    juce::MessageManager::getInstance()->runDispatchLoop();
    return test.error;
}
