// Actual read-only device page controls with an injected capture list.
// Never read a real device list, request permission, or create a stream.
#include "apps/desktop/win_device_picker_panel.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <stdexcept>
namespace cap=voxgleam::recording::windows_capture;
namespace sel=voxgleam::recording::windows_capture_selector;
namespace wa=voxgleam::rack::wasapi;
using namespace std::chrono_literals;
namespace {
void need(bool okay,const char* why){if(!okay)throw std::runtime_error(why);}
#ifndef _WIN32
class Executor final : public cap::RefreshExecutor {
    std::vector<std::thread> workers_;
public:
    ~Executor() override {for(auto& thread:workers_) thread.join();}
    bool submit(std::shared_ptr<cap::RefreshWork> work) noexcept override {
        try {
            workers_.emplace_back([work=std::move(work)]{
                work->read();
                work->retired();
            });
            return true;
        } catch (...) {return false;}
    }
};
#endif
class Reader final : public cap::RefreshReader {
public:
    explicit Reader(std::thread::id owner):owner_(owner){}
    sel::Read read(const sel::Refresh& ticket) override {
        if (std::this_thread::get_id()==owner_ || !ticket.claim()) return {};
        const auto n=++reads;
        const auto deadline=std::chrono::steady_clock::now()+3s;
        while (release.load()<n && std::chrono::steady_clock::now()<deadline)
            std::this_thread::sleep_for(1ms);
        if (n==2 && !ticket.active()) cancelSeen=true;
        if (n==4 && !ticket.active()) leaveSeen=true;
        return {sel::Status::listed,{
            {L"device-raw-secret-A",L"同名麦克风",true,true},
            {L"device-raw-secret-B",L"同名麦克风",true,true},
            {L"device-raw-secret-C",L"被禁用设备",false,true},
            {L"virtual-not-capture",L"非录音端点",true,false}},0};
    }
    std::atomic<unsigned> reads{},release{};
    std::atomic_bool cancelSeen{},leaveSeen{};
private:
    const std::thread::id owner_;
};
template<class T>
T& control(juce::Component& root,const char* id) {
    if(auto* child=root.findChildWithID(id)) {
        if(auto* result=dynamic_cast<T*>(child))return *result;
    }
    for(auto* sub:root.getChildren())if(auto* nested=sub->findChildWithID(id))
        if(auto* result=dynamic_cast<T*>(nested))return *result;
    throw std::runtime_error(id);
}
template<class Pred>
void waitFor(Pred ready,const char* why) {
    const auto limit=std::chrono::steady_clock::now()+3s;
    while(!ready() && std::chrono::steady_clock::now()<limit)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(15);
    need(ready(),why);
}
juce::String t(const char* s) {return juce::String::fromUTF8(s);}
void run() {
    std::atomic<unsigned> directionReads{};
    auto readDirection=[&](std::stop_token){++directionReads;return wa::CatalogRead{};};
    auto reader=std::make_shared<Reader>(std::this_thread::get_id());
#ifdef _WIN32
    auto executor=cap::systemRefreshExecutor();
#else
    auto executor=std::make_shared<Executor>();
#endif
    desktop::WinDevicePickerPanel page(desktop::WinDevicePickerPanel::Readers{readDirection,{}, {reader,executor}});
    page.setBounds(20,20,780,330);
    page.addToDesktop(juce::ComponentPeer::windowHasTitleBar);
    page.setVisible(true);
    auto& ask=control<juce::TextButton>(page,"winCapturePreview.refresh");
    auto& cancel=control<juce::TextButton>(page,"winCapturePreview.cancel");
    auto& list=control<juce::ComboBox>(page,"winCapturePreview.list");
    auto& note=control<juce::Label>(page,"winCapturePreview.status");
    auto& out=control<juce::ComboBox>(page,"winDevice.output");
    need(ask.isEnabled()&&!list.isEnabled()&&!reader->reads&&!directionReads,"appearance read automatically");
    ask.onClick();
    waitFor([&]{return reader->reads==1;},"no worker");
    need(!ask.isEnabled()&&cancel.isEnabled()&&!list.getNumItems(),"partial or unguarded enumeration");
    reader->release=1;
    waitFor([&]{return list.getNumItems()==2;},"valid rows never appeared");
    const auto first=list.getItemId(0);
    const auto second=list.getItemId(1);
    need(first>0&&second>0&&first!=second&&list.getItemText(0)!=list.getItemText(1)&&
         !list.getSelectedId()&&!list.getItemText(0).contains("device-raw-secret"),"identity leak or defaulted selection");
    list.setSelectedId(second,juce::sendNotificationSync);
    need(list.getSelectedId()==second&&note.getText().contains(t("未连接或录音"))&&!out.getNumItems()&&!directionReads,
         "selection side effects or missing preview-only state");

    ask.onClick();
    waitFor([&]{return reader->reads==2;},"cancel start");
    need(!list.getSelectedId()&&!list.getNumItems(),"refresh carried old selection");
    cancel.onClick();
    reader->release=2;
    waitFor([&]{return ask.isEnabled();},"canceled task did not retire");
    need(reader->cancelSeen&&!list.getNumItems()&&note.getText().contains(t("已取消")),"late canceled rows displayed");

    ask.onClick();
    waitFor([&]{return reader->reads==3;},"manual retry");
    reader->release=3;
    waitFor([&]{return list.getNumItems()==2;},"manual retry never returned");
    const auto newId=list.getItemId(0);
    need(newId>second&&!list.getSelectedId(),"menu ID recycled");
    list.setSelectedId(first,juce::sendNotificationSync);
    need(!list.getSelectedId(),"old menu ID selected a current row");
    page.invalidateDeviceInventory();
    need(!list.getNumItems()&&note.getText().contains(t("失效")),"inventory invalidation failed");

    ask.onClick();
    waitFor([&]{return reader->reads==4;},"leave start");
    page.leave();
    need(page.mayLeave()&&!ask.isEnabled(),"readonly task blocked navigation");
    page.setVisible(false);
    page.entered();
    page.setVisible(true);
    need(!ask.isEnabled()&&!list.getNumItems(),"reentry accepted pending callback or started discovery");
    reader->release=4;
    waitFor([&]{return ask.isEnabled();},"old task did not retire after reentry");
    need(reader->leaveSeen&&!list.getNumItems()&&reader->reads==4&&!directionReads,"closed view published or auto-retried");
    std::puts("PASS Windows read-only microphone preview actual controls: startup idle, exact rows, cancel, stale ID, leave/reentry, no output or permission use");
}
}
int main() try {
    juce::ScopedJuceInitialiser_GUI gui;
    run();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
