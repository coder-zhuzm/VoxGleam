#include "reviewed_engineering_profile.hpp"

namespace {
namespace ep=vg_mounted_reviewed_fixture;
namespace ju=juce;

template<class T> T& get(ju::Component& host,const char* key) {
    auto* p=dynamic_cast<T*>(host.findChildWithID(key));
    check(p!=nullptr,key);
    return *p;
}
void pump(int ms=25) {ju::MessageManager::getInstance()->runDispatchLoopUntil(ms);}
template<class F> void until(F ready,const char* what) {
    const auto quit=std::chrono::steady_clock::now()+std::chrono::seconds(4);
    while(!ready() && std::chrono::steady_clock::now()<quit) pump();
    check(ready(),what);
}
void pointer(ju::Button& b,bool down) {
    const auto time=ju::Time::getCurrentTime();
    const ju::Point<float> point{8,8};
    ju::MouseEvent event(ju::Desktop::getInstance().getMainMouseSource(),point,
        ju::ModifierKeys(down?ju::ModifierKeys::leftButtonModifier:0),
        0,0,0,0,0,&b,&b,time,point,time,1,false);
    auto& target=static_cast<ju::Component&>(b);
    if(down) target.mouseDown(event); else target.mouseUp(event);
}
void click(ju::Button& b,bool dispatch=true) {
    check(b.isShowing() && b.isEnabled(),"button unavailable at expected route");
    pointer(b,true);
    pointer(b,false);
    if(dispatch) pump();
}
std::size_t entries(const w::fs::path& dir) {
    return std::distance(w::fs::directory_iterator(dir),w::fs::directory_iterator{});
}
void marker(const w::fs::path& at) {
    std::ofstream f(at,std::ios::binary);
    f<<"fixture marker";
    f.close();
    check(bool(f),"test marker did not write");
}

void run() {
    Temp temp;
    const auto empty=temp.p/"explicit-existing-empty",occupied=temp.p/"already-occupied";
    check(w::fs::create_directory(empty) && w::fs::create_directory(occupied),"disposable fixture paths");
    marker(occupied/"existing.txt");
    ju::DocumentWindow window("Windows reviewed capture engineering fixture",ju::Colours::black,0);
    ep::Profile profile(empty,occupied);
    window.setBounds(50,50,730,335);
    window.setContentNonOwned(&profile,false);
    window.setVisible(true);
    pump();
    auto& host=get<ep::pane::Host>(profile,"engineering.reviewed.host");
    auto& start=get<ju::Button>(host,"winReviewedCapture.start");
    auto& note=get<ju::Label>(profile,"engineering.reviewed.folder.note");
    auto& banner=get<ju::Label>(profile,"engineering.reviewed.banner");
    auto& open=get<ju::Button>(profile,"engineering.reviewed.open");
    auto& back=get<ju::Button>(profile,"engineering.reviewed.back");
    auto& choices=get<ju::ComboBox>(profile,"engineering.reviewed.folder.choices");
    auto& confirm=get<ju::Button>(profile,"engineering.reviewed.folder.confirm");
    auto action=[&](const char* name)->ju::Button& {return get<ju::Button>(host,name);};
    const auto verifyNoCapture=[&]{
        start.triggerClick();
        pump();
        check(!start.isEnabled() && !profile.anyCaptureCalls() &&
              !profile.bridge().view().mayStop && profile.bridge().view().publishedRaw.empty(),
              "engineering route enabled input transport or reported recording");
    };
    check(!host.isShowing() && profile.canClose() && banner.isShowing() &&
          banner.getText().contains(ju::String::fromUTF8("不写 WAV")),"initial engineering route was ambiguous");
    until([&]{return open.isEnabled();},"shown engineering Home did not activate navigation");
    click(open);
    check(host.isShowing() && back.isEnabled() && !open.isEnabled() && !choices.isShowing(),
          "embedded real reviewed Host not mounted");
    click(action("winReviewedCapture.refresh"));
    auto& devices=get<ju::ComboBox>(host,"winReviewedCapture.devices");
    until([&]{return devices.isEnabled() && devices.getNumItems()==2;},"review-only devices list");
    check(!devices.getSelectedId(),"fixture assumed a default input");
    devices.setSelectedId(devices.getItemId(1),ju::sendNotificationSync);
    click(action("winReviewedCapture.pick"));
    click(action("winReviewedCapture.authorize"));
    auto& review=action("winReviewedCapture.review");
    until([&]{return review.isEnabled();},"explicit synthetic permission didn't lead to review");
    click(review);
    auto& channel=get<ju::ComboBox>(host,"winReviewedCapture.channel");
    until([&]{return channel.isEnabled() && channel.getNumItems()==2;},"retained fake format didn't render");
    channel.setSelectedId(channel.getItemId(1),ju::sendNotificationSync);
    click(action("winReviewedCapture.channel-confirm"));

    const auto choose=[&](int item) {
        click(action("winReviewedCapture.folder"));
        check(choices.isShowing() && !choices.getSelectedId() && !confirm.isEnabled(),
              "chooser selected/defaulted a directory or skipped confirmation");
        choices.setSelectedId(item,ju::sendNotificationSync);
        check(confirm.isEnabled(),"explicit folder candidate not reflected");
    };
    choose(2);
    click(confirm);
    check(profile.bridge().view().folder.empty() && !profile.hasReviewedFixtureFolder() &&
          note.getText().contains(ju::String::fromUTF8("未通过")),
          "actual occupied temp directory accepted or leftover proof survived");
    verifyNoCapture();
    choose(1);
    // A real file appears after the explicit click but before the chooser's
    // queued result reaches the retained directory query.
    click(confirm,false);
    marker(empty/"appeared.txt");
    pump();
    check(profile.bridge().view().folder.empty() && !profile.hasReviewedFixtureFolder() &&
          entries(empty)==1,"late content slipped through real empty-folder query");
    verifyNoCapture();
    check(w::fs::remove(empty/"appeared.txt"),"remove only the disposable test marker");
    choose(1);
    click(confirm);
    check(profile.hasReviewedFixtureFolder() && profile.bridge().view().folder==empty &&
          note.getText().contains(ju::String::fromUTF8("核对时为空")) && entries(empty)==0,
          "explicit actual empty temp path and opaque proof did not reach real Host");
    verifyNoCapture();
    // The receipt was empty at observation; later content is not permission
    // and this route cannot arm a capture or publish a WAV in either case.
    marker(empty/"after-review.txt");
    verifyNoCapture();
    check(entries(empty)==1 && entries(occupied)==1,"mounted engineering profile wrote files");

    choose(1);
    click(confirm,false);       // pending result was queued, not delivered
    click(back,false);          // actual navigation invalidates pending and held proof
    pump();
    until([&]{return profile.canClose() && open.isEnabled();},"leaving did not settle held review");
    check(!host.isShowing() && !choices.isShowing() && !profile.hasReviewedFixtureFolder() &&
          profile.bridge().view().folder.empty(),"late picker survived route exit");
    click(open);
    check(host.isShowing() && !choices.isShowing() && !profile.hasReviewedFixtureFolder() &&
          profile.bridge().view().folder.empty(),"remount resurrected old folder receipt");
    verifyNoCapture();
    click(back);
    until([&]{return profile.canClose();},"final engineering shutdown");
    window.clearContentComponent();
    check(entries(empty)==1 && entries(occupied)==1 && !w::fs::exists(empty/"raw.wav"),
          "engineering teardown touched the test folder");
    std::puts("PASS Windows engineering Home > actual reviewed host > explicit rooted temp folder; occupied/late denied, fresh empty bound, Back/remount revokes, no permission/audio/WAV");
}
}
int main() try {
    ju::ScopedJuceInitialiser_GUI gui;
    run();
    return 0;
} catch(const std::exception& e) {std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
