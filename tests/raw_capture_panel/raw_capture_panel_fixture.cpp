#include "apps/desktop/raw_capture_panel.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace juce;
namespace panel=desktop::raw_capture_panel;
namespace ui=panel::capture;
namespace raw=ui::raw;
using panel::Action;

constexpr raw::Choice chosen{10,1,1,48000,2,1};
constexpr raw::Observation observed{chosen,true,true,true};
#ifdef _WIN32
const std::filesystem::path parent=u8"C:/Fixture/合成录音位置";
#else
const std::filesystem::path parent=u8"/fixture/合成录音位置";
#endif
const auto dest=parent/"Take-preview";

String txt(const char* x) {return String::fromUTF8(x);}
void check(bool yes,const char* why) {if(!yes) throw std::runtime_error(why);}

// Entirely synthetic. Paths and final receipts are display values only;
// no directories, files, actual OS dialogs or handles are opened here.
struct Fake final : panel::Port {
    explicit Fake(ui::Platform platform) : flow(platform,true) {
        flow.appear();
        (void)flow.observePermission({++revision,platform==ui::Platform::mac?
            ui::Access::notDetermined:ui::Access::unknown});
    }
    ui::Workflow flow;
    ui::Id revision{},prompt{},folder{},take{};
    unsigned inputRequests{}, startRequests{}, cancelRequests{},settingsRequests{};
    std::function<void()> beforeRequestExit;
    [[nodiscard]] panel::Display snapshot() const override {return {flow.view(),txt("合成麦克风"),true};}
    void request(Action a,ui::Id version) override {
        check(version==flow.view().version,"owner received a stale displayed revision");
        switch(a) {
            case Action::authorize: prompt=flow.askPermission(version,true); check(bool(prompt),"no prompt intent"); break;
            case Action::settings: ++settingsRequests; break; // DO NOT open OS settings from fixture
            case Action::chooseInput: ++inputRequests; check(flow.chooseInput(version,observed),"cannot select input"); break;
            case Action::chooseFolder: folder=flow.chooseFolder(version,true); check(bool(folder),"no picker intent"); break;
            case Action::start: {
                const auto pending=flow.record(version,true,observed,{revision,ui::Access::granted});
                check(bool(pending),"no start intent");
                ++startRequests;
                take=pending->intent;
                break;
            }
            case Action::stop: check(flow.stop(version,true)==take,"stale stop"); break;
            case Action::cancel: check(flow.cancel(version,true).has_value(),"cannot cancel"); ++cancelRequests;break;
            default: throw std::runtime_error("unknown action");
        }
        if(beforeRequestExit) beforeRequestExit();
    }
    void grant() {check(flow.finishPermission(prompt,{++revision,ui::Access::granted}),"async permission");}
    void directory() {check(flow.finishFolder(folder,parent,true,true),"async destination");}
    void opened() {check(flow.started(take),"async open");}
    void finish(bool saved) {
        const raw::Finished done=saved?raw::Finished{1,raw::Phase::sealed,
            {voxgleam::recording::TakeStatus::published,20,{}},300,320}:raw::Finished{};
        check(flow.closed(take,raw::Drain::closedAndDrained,done,saved?dest:std::filesystem::path{}),"done");
    }
};

struct Fixture final : Component {
    std::shared_ptr<Fake> fake=std::make_shared<Fake>(ui::Platform::mac);
    std::unique_ptr<panel::RawCapturePanel> controls=std::make_unique<panel::RawCapturePanel>(fake);
    Fixture() {addAndMakeVisible(*controls);setSize(740,296);}
    void resized() override {if(controls) controls->setBounds(getLocalBounds());}
    template<class T> T& child(const char* id) {
        auto* c=dynamic_cast<T*>(controls->findChildWithID(id));
        check(c!=nullptr,id);
        return *c;
    }
    auto& label(const char* id){return child<Label>(id);}
    auto& button(const char* id){return child<TextButton>(id);}
    void key(const char* id,int code=KeyPress::spaceKey,bool release=true) {
        auto& b=child<panel::detail::Button>(id);
        SafePointer<panel::detail::Button> guard(&b);
        b.keyPressed(KeyPress(code));
        if(guard && release) guard->keyStateChanged(false);
    }
    void run() {
        controls->refresh();
        check(controls->getTitle()==txt("录制原始干声") && button("raw.permission").isEnabled() &&
              !button("raw.record").isEnabled(),"initial actions");
        key("raw.record");
        check(!fake->startRequests,"disabled Record sent an action");
        key("raw.input",KeyPress::returnKey);
        check(label("raw.status").getText()==txt("麦克风已选 · 尚不能录音") && fake->inputRequests==1,
              "selected does not imply ready");
        key("raw.permission");
        check(label("raw.permission-state").getText()==txt("等待系统授权") &&
              !button("raw.permission").isEnabled(),"pending access UI");
        fake->grant();
        controls->refresh();
        check(label("raw.permission-state").getText()==txt("已授权") && !button("raw.record").isEnabled() &&
              !fake->startRequests,"grant callback must not start");
        key("raw.folder");
        fake->directory();
        controls->refresh();
        auto& path=child<TextEditor>("raw.path");
        check(path.isReadOnly() && path.getText().contains(txt("合成录音位置")) &&
              button("raw.record").isEnabled() && !fake->startRequests,"chosen path, no auto-start");
        path.setHighlightedRegion({0,4});
        controls->refresh();
        check(path.getHighlightedRegion().getLength()==4,"timer refresh broke copy selection");
        const auto a=label("raw.status").getText();
        check(a==txt("已准备 · 等待开始"),"ready without open");

        // Real widget keeps displayed revision: no gesture over stale render
        // may activate the newer port state even if it still qualifies.
        check(fake->flow.chooseInput(fake->flow.view().version,observed),"invalidate displayed snapshot");
        key("raw.record");
        check(!fake->startRequests && button("raw.record").isEnabled(),"stale rendered start forwarded");
        key("raw.record",KeyPress::returnKey,false);
        key("raw.record",KeyPress::returnKey,false);
        check(!fake->startRequests,"keyboard auto-repeat acted before release");
        child<panel::detail::Button>("raw.record").keyStateChanged(false);
        check(fake->startRequests==1 && label("raw.status").getText()==txt("正在准备录音"),"start intent");
        fake->opened();
        controls->refresh();
        check(button("raw.record").getButtonText()==txt("停止并保存") &&
              button("raw.record").getTitle()==txt("停止并保存") &&
              label("raw.status").getText()==txt("录音中 · 原始干声"),"live transport status");
        key("raw.record",KeyPress::returnKey);
        check(label("raw.status").getText()==txt("正在停止 · 等待保存") &&
              !child<TextEditor>("raw.saved-path").isVisible(),"stop before receipt");
        fake->finish(true);
        controls->refresh();
        check(label("raw.status").getText()==txt("已保存 · raw.wav") &&
              child<TextEditor>("raw.saved-path").getText().endsWith("raw.wav"),"saved receipt");
        key("raw.record");
        check(!child<TextEditor>("raw.saved-path").isVisible() &&
              child<TextEditor>("raw.saved-path").isEmpty(),"new take leaked stale path");
        fake->opened();
        controls->refresh();
        key("raw.cancel");
        check(label("raw.status").getText()==txt("正在取消 · 不保存"),"cancel UI");
        fake->finish(false);
        controls->refresh();
        check(label("raw.status").getText()==txt("未保存录音"),"failure UI");
        (void)fake->flow.observePermission({++fake->revision,ui::Access::denied});
        controls->refresh();
        check(label("raw.permission-state").getText()==txt("系统已拒绝") &&
              !button("raw.record").isEnabled() && button("raw.permission").getButtonText()==txt("查看系统设置"),
              "denied state and available settings action");
        key("raw.permission");
        check(fake->settingsRequests==1 && fake->startRequests==2,"settings is not start");

        controls->setVisible(false);
        key("raw.input");
        check(fake->inputRequests==1,"hidden view accepted an action");
        controls->setVisible(true);
        fake.reset();
        controls->refresh();
        check(!button("raw.permission").isEnabled() && !button("raw.input").isEnabled() &&
              child<TextEditor>("raw.path").isEmpty() && label("raw.status").getText()==txt("录音未接入"),
              "dead port left state or edge");
        fake=std::make_shared<Fake>(ui::Platform::windows);
        controls=std::make_unique<panel::RawCapturePanel>(fake);
        addAndMakeVisible(*controls);
        resized();controls->refresh();
        check(label("raw.permission-state").getText()==txt("权限未确认") &&
              button("raw.permission").getButtonText()==txt("查看系统设置") && !button("raw.record").isEnabled(),
              "unknown Windows permission only offers settings");
        fake->beforeRequestExit=[this]{controls.reset();};
        key("raw.permission");
        check(!controls && fake->settingsRequests==1 && !fake->startRequests,"synchronous deletion safety");
        std::cout<<"PASS JUCE raw panel: separate actions, keyboard, stale view, denied/windows unknown, symbolic local path, "
                    "repeat-safe transport, failed/receipt, port and panel lifetime\n";
    }
};

class Window final : public DocumentWindow {
public:
    Window() : DocumentWindow("VoxGleam raw capture panel fixture",Colours::black,closeButton) {
        setContentOwned(new Fixture,true);
        centreWithSize(740,320);
        setVisible(true);
    }
    void closeButtonPressed() override {JUCEApplication::getInstance()->systemRequestedQuit();}
    Fixture& fixture() {return *static_cast<Fixture*>(getContentComponent());}
};
class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "VoxGleam Raw Capture Panel Fixture";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override {
        window_=std::make_unique<Window>();
        if(getCommandLineParameterArray().contains("--checks")) {
            Timer::callAfterDelay(150,[this]{
                try {window_->fixture().run();}
                catch(const std::exception& e) {std::cerr<<e.what()<<'\n';setApplicationReturnValue(2);}
                quit();
            });
        }
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<Window> window_;
};
}
START_JUCE_APPLICATION(App)
