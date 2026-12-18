#include "apps/desktop/windows_reviewed_capture_host.hpp"
#include "tests/windows_capture_bridge/reviewed_capture_fake.hpp"

namespace {
namespace host=desktop::windows_reviewed_capture;
namespace ju=juce;
struct Reader final : w::RefreshReader {
    explicit Reader(std::shared_ptr<SDK> sdk):sdk_(std::move(sdk)) {}
    w::sel::Read read(const w::sel::Refresh& ticket) override {
        ++reads;
        return sdk_->read(ticket);
    }
    std::shared_ptr<SDK> sdk_;
    std::atomic_uint reads{};
};
struct Executor final : w::RefreshExecutor {
    bool submit(std::shared_ptr<w::RefreshWork> job) noexcept override try {
        std::thread([work=std::move(job)]{work->read();work->retired();}).detach();
        return true;
    } catch (...) {return false;}
};
struct Lease final : w::Bridge::TransportLease {
    std::atomic_bool valid{true};
    bool current() const noexcept override {return valid.load();}
};
void pump(int ms=20) {ju::MessageManager::getInstance()->runDispatchLoopUntil(ms);}
template<class Fn> void wait(Fn condition,const char* why) {
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(4);
    while(!condition() && std::chrono::steady_clock::now()<until) pump();
    check(condition(),why);
}
void pointer(ju::Button& b,bool down) {
    const ju::Point<float> point{8,8};
    const auto time=ju::Time::getCurrentTime();
    ju::MouseEvent event(ju::Desktop::getInstance().getMainMouseSource(),point,
        ju::ModifierKeys(down?ju::ModifierKeys::leftButtonModifier:0),
        0,0,0,0,0,&b,&b,time,point,time,1,false);
    auto& target=static_cast<ju::Component&>(b);
    if(down) target.mouseDown(event); else target.mouseUp(event);
}
void click(ju::Button& b) {
    check(b.isEnabled() && b.isShowing(),"action not available");
    pointer(b,true);pointer(b,false);pump();
}
template<class T> T& control(host::Host& view,const char* id) {
    auto* p=dynamic_cast<T*>(view.findChildWithID("winReviewedCapture."+ju::String(id)));
    check(p!=nullptr,id);
    return *p;
}

void run() {
    Temp temp;
    auto sdk=std::make_shared<SDK>();
    const auto reader=std::make_shared<Reader>(sdk);
    const auto permission=std::make_shared<Grant>();
    sdk->guard=permission;
    const auto lease=std::make_shared<Lease>();
    auto bridge=std::make_shared<w::Bridge>(sdk,std::make_shared<Cookies>(),permission,true,
        w::Mode::retainedReviewCandidate,w::RefreshPorts{reader,std::make_shared<Executor>()});
    ju::DocumentWindow window("Reviewed Windows capture fixture",ju::Colours::black,0);
    window.setBounds(20,20,680,245);

    {
        host::Host disabled(bridge);
        window.setContentNonOwned(&disabled,false);
        window.setVisible(true);pump();
        check(!disabled.mount() && !control<ju::Button>(disabled,"refresh").isEnabled() &&
              !reader->reads,"default host was not inert");
        window.clearContentComponent();
    }
    host::Host::Services::Complete pending;
    unsigned exclusiveRequests{};
    host::Host live(bridge,{
        [&](auto completed){pending=std::move(completed);},
        [&]{++exclusiveRequests;return lease;}},true);
    window.setContentNonOwned(&live,false);
    window.setVisible(true);pump();
    check(live.mount() && !reader->reads,"mount performed enumeration");

    auto button=[&](const char* id)->ju::Button&{return control<ju::Button>(live,id);};
    auto& devices=control<ju::ComboBox>(live,"devices");
    auto& channel=control<ju::ComboBox>(live,"channel");
    auto& start=button("start");
    auto& refresh=button("refresh");
    auto& folder=button("folder");
    refresh.triggerClick();pump(120);
    check(!reader->reads,"triggerClick obtained recording gesture");

    auto reviewInput=[&](bool staleSubmission=false) {
        const auto portsBefore=sdk->state.ports.load();
        click(refresh);
        wait([&]{return devices.getNumItems()==2 && devices.isEnabled();},"two exact devices missing");
        check(devices.getSelectedId()==0 && devices.getItemText(0)!=devices.getItemText(1) &&
              !button("authorize").isEnabled() && !start.isEnabled() && !channel.getNumItems(),
              "default input/ambiguous labels or premature consent");
        devices.setSelectedId(devices.getItemId(1),ju::sendNotificationSync);
        check(!button("authorize").isEnabled(),"menu selected a device before confirmation");
        click(button("pick"));
        check(bridge->selectedUnformattedRow().has_value() && !channel.getNumItems() &&
              !button("review").isEnabled(),"selection assumed format or opened the device");
        if(staleSubmission) {
            sdk->injectSubmissionRace=true;
            click(button("authorize"));
            wait([&]{return button("authorize").isEnabled() && bridge->mayLeave();},"stale policy did not retire");
            check(sdk->blockedSubmissions==1 && !button("review").isEnabled() && !bridge->verifiedFormat() &&
                  sdk->state.ports==portsBefore,"revoked submission exposed review or a client");
        }
        click(button("authorize"));
        wait([&]{return button("review").isEnabled();},"explicit permission didn't offer review");
        check(sdk->state.ports==portsBefore && !channel.getNumItems() && !start.isEnabled(),"permission started capture");
        click(button("review"));
        wait([&]{return channel.getNumItems()==2 && channel.isEnabled();},"did not show retained-client format");
        check(bridge->verifiedFormat()==stereo && !channel.getSelectedId() && !folder.isEnabled() &&
              !start.isEnabled(),"format implied a default channel or recording");
        channel.setSelectedId(channel.getItemId(1),ju::sendNotificationSync);
        check(!folder.isEnabled() && !start.isEnabled(),"channel menu bypassed confirmation");
        click(button("channel-confirm"));
        check(folder.isEnabled() && !start.isEnabled(),"channel didn't lead to explicit destination");
    };
    reviewInput(true);
    click(folder);
    check(bool(pending) && !start.isEnabled(),"missing pending folder gate");
    const auto stale=std::exchange(pending,{});
    click(button("cancel"));
    stale({temp.p,true,true});
    check(!start.isEnabled() && bridge->view().folder.empty(),"cancel accepted late folder");
    click(folder);
    std::exchange(pending,{})({temp.p,true,false});
    check(!start.isEnabled() && bridge->view().folder.empty(),"unverified folder authorized recording");
    click(folder);
    std::exchange(pending,{})({temp.p,true,true});
    check(start.isEnabled() && !sdk->state.started && !exclusiveRequests,"folder started recording");
    lease->valid=false;
    click(start);
    check(exclusiveRequests==1 && !sdk->state.started,"lost output ownership started capture");
    lease->valid=true;
    click(start);
    wait([&]{return button("stop").isEnabled();},"did not start the real Bridge");
    sdk->state.packets=1;
    wait([&]{return sdk->state.released==1;},"recorded packet not pulled");
    click(button("stop"));
    sdk->state.packets=2;
    wait([&]{return !bridge->view().publishedRaw.empty() && refresh.isEnabled();},"PCM did not publish after exact Stop");

    const auto path=bridge->view().publishedRaw;
    std::ifstream wav(path,std::ios::binary);
    const std::vector<unsigned char> b{std::istreambuf_iterator<char>(wav),{}};
    wav.close();
    check(path.parent_path().parent_path()==temp.p && path.filename()=="raw.wav" &&
          b.size()==50 && b.at(22)==1 && b.at(24)==0x80 && b.at(25)==0xbb &&
          b.at(34)==24 && b.at(46)==0x40 && b.at(49)==0xc0 &&
          sdk->state.started==1 && !sdk->legacyShapeCalls && !sdk->legacyTakes,
          "actual viewed channel and exact native PCM did not survive to file");

    reviewInput();
    click(folder);
    const auto removed=std::exchange(pending,{});
    const auto selected=bridge->selectedUnformattedRow();
    check(bool(selected),"no explicit selected identity for remove");
    bridge->remove(selected->catalog,selected->object);
    removed({temp.p,true,true});
    wait([&]{return bridge->mayLeave();},"unplug route didn't drain");
    check(!start.isEnabled() && !bridge->verifiedFormat() && sdk->state.started==1,
          "late chooser bound a disconnected microphone");

    reviewInput();
    click(folder);
    std::exchange(pending,{})({temp.p,true,true});
    check(start.isEnabled(),"fresh choice not armed");
    pointer(start,true);
    ++permission->revision;
    wait([&]{return !start.isEnabled() && bridge->mayLeave();},"old permission didn't disable start");
    pointer(start,false);
    live.unmount();
    wait([&]{return live.mayRelease();},"active owner did not drain");
    check(sdk->state.started==1 && exclusiveRequests==2 &&
          std::distance(w::fs::directory_iterator(temp.p),w::fs::directory_iterator{})==1,
          "stale permission click started capture or overwrote a file");
    window.clearContentComponent();
    std::puts("PASS mounted reviewed Windows JUCE host: exact nondefault input, separate consent/review/channel/folder/start, mono PCM24 at 48k, canceled/lost leases do not publish");
}
}
int main() try {
    ju::ScopedJuceInitialiser_GUI gui;
    run();
    return 0;
} catch(const std::exception& e) {std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
