// Actual optional Capture Test workspace with a synthetic bridge backend;
// no real Core Audio unit, hardware, TCC call, or take file.
#include "apps/desktop/mac_raw_capture_workspace.hpp"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
namespace app=desktop::mac_capture_app;
namespace mac=voxgleam::recording::mac_capture;
namespace fs=std::filesystem;
using app::t;
void check(bool ok,const char* why) {if(!ok) throw std::runtime_error(why);}
template<class C> C* find(Component& c,const std::function<bool(const C&)>& condition) {
    if (auto* p=dynamic_cast<C*>(&c); p && condition(*p)) return p;
    for (auto* child:c.getChildren())
        if (auto* q=find<C>(*child,condition)) return q;
    return nullptr;
}
template<class C> C& control(Component& c,const char* id) {
    auto* p=find<C>(c,[&](const auto& child){return child.getComponentID()==id;});
    check(p!=nullptr,"missing widget");
    return *p;
}
class Fake final : public mac::Backend {
    using Selected=voxgleam::recording::mac_raw::Selected;
public:
    mac::ui::Access authorization{mac::ui::Access::notDetermined};
    std::weak_ptr<mac::Prompt> prompt;
    unsigned requests{},lists{},starts{},aborts{},catalogMode{};
    bool held{},drainNow{};
    Selected exact;
    fs::path child;
    mac::ui::Access access() noexcept override {return authorization;}
    bool request(std::weak_ptr<mac::Prompt> p) noexcept override {
        ++requests;prompt=std::move(p);return true;
    }
    mac::endpoints::Snapshot readInputs() noexcept override {
        ++lists;
        if (catalogMode==1) return {true,{}};
        if (catalogMode==2) return {};
        return {true,{{"fixture-1",1,"Internal Mic",{1},{},mac::endpoints::Transport::builtIn,48000},
                      {"fixture-2",2,"Headset",{2},{},mac::endpoints::Transport::bluetooth,44100},
                      {"fixture-3",3,"BT voice",{1},{},mac::endpoints::Transport::bluetooth,16000},
                      {"fixture-4",4,"USB studio",{2},{},mac::endpoints::Transport::usb,96000},
                      {"fixture-5",5,"USB invalid PCM",{2},{},mac::endpoints::Transport::usb,48000}}};
    }
    bool supported(const Selected& selected) noexcept override {return selected.input.input!=5;}
    Open open(mac::Id,const Selected& choice,const fs::path& destination) noexcept override {
        exact=choice;child=destination;++starts;held=true;return Open::entered;
    }
    bool stop() noexcept override {return false;}
    void abort() noexcept override {++aborts;if(drainNow) held=false;}
    void service() noexcept override {}
    bool drained() const noexcept override {return !held;}
    std::optional<Result> result() noexcept override {return {};}
};

class Fixture final : public Component,private Timer {
public:
    explicit Fixture(fs::path root):root_(std::move(root)),ws_(backend(),
            [this](const auto& path)->std::optional<app::FolderIdentity>{
                if(path!=root_) return {};
                return app::FolderIdentity{1,folderNode_};
            },false) {
        check(fs::is_empty(root_),"expected a disposable empty fixture folder");
        // Ownership is retained even after revocation. Setting the next
        // Workbench view to Analysis cannot release an outstanding token.
        app::Authority gate;
        check(gate.analysisAvailable() && !gate.acquire() && gate.begin(),"ownership startup");
        auto lease=gate.acquire();
        check(lease && lease->current() && !gate.acquire() && !gate.analysisAvailable(),"dual ownership");
        gate.retire();
        check(!lease->current() && !gate.analysisAvailable() && !gate.begin(),"revocation pretended to drain");
        lease.reset();
        check(gate.analysisAvailable(),"confirmed token retirement not observed");
        ws_.analysisReleased=[this]{return renderReallyClosed_;};
        addAndMakeVisible(ws_);
        setSize(820,450);
        startTimer(18);
    }
    void resized() override {ws_.setBounds(getLocalBounds());}
private:
    std::unique_ptr<mac::Backend> backend() {
        auto value=std::make_unique<Fake>(); native_=value.get();return value;
    }
    bool canPress(const char* id) {auto& b=control<Button>(ws_,id);return b.isShowing() && b.isEnabled();}
    void press(const char* id) {
        auto& b=control<Button>(ws_,id);
        auto* a=b.getAccessibilityHandler();
        check(canPress(id) && a && a->getActions().invoke(AccessibilityActionType::press),"gesture refused");
    }
    bool chooseDirectory() {
        auto* dialog=Component::getCurrentlyModalComponent();
        if (!dialog) return false;
        auto* files=find<FileBrowserComponent>(*dialog,[](const auto&){return true;});
        if (!files) return false;
        const File wanted(root_.string());
        if (files->getSelectedFile(0)!=wanted) {
            files->setRoot(wanted.getParentDirectory());
            files->setFileName(wanted.getFileName());
        }
        auto* confirm=find<TextButton>(*dialog,[&](const auto& b){return b.getButtonText()==files->getActionVerb();});
        if (!confirm || !confirm->isEnabled() || files->getSelectedFile(0)!=wanted) return false;
        confirm->triggerClick();
        return true;
    }
    bool noInputDialog(const char* reason) {
        auto* modal=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());
        if (!modal || modal->getComponentID()!="raw.input-dialog") return false;
        auto& input=control<ComboBox>(*modal,"raw.input-dialog-device");
        auto& status=control<Label>(*modal,"raw.input-dialog-status");
        auto* confirm=modal->getButton(t("确认输入"));
        check(confirm && !confirm->isEnabled() && !input.isEnabled() && status.getText().contains(t(reason)),
              "empty/error state shows selectable input or wrong label");
        modal->triggerButtonClick(t("取消"));return true;
    }
    bool withInputDialog() {
        auto* modal=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());
        if (!modal || modal->getComponentID()!="raw.input-dialog") return false;
        auto& input=control<ComboBox>(*modal,"raw.input-dialog-device");
        auto& channel=control<ComboBox>(*modal,"raw.input-dialog-channel");
        auto* confirm=modal->getButton(t("确认输入"));
        check(confirm && !confirm->isEnabled() && !input.getSelectedId() && !channel.isEnabled(),
              "default input or channel exposed as selected");
        const auto missing=[&](int row,const char* name,const char* rate,const char* reason) {
            const auto text=input.getItemText(row-1);
            check(text.contains(name) && text.contains(rate) && text.contains(t("不可录")),"input was hidden or mislabeled");
            input.setSelectedId(row,sendNotificationSync);
            check(!channel.getNumItems() && !channel.isEnabled() && !confirm->isEnabled() &&
                  control<Label>(*modal,"raw.input-dialog-status").getText().contains(t(reason)) && !native_->starts,
                  "unsupported input exposed an actionable choice");
        };
        missing(3,"BT voice","16000 Hz","采样率不支持");
        missing(4,"USB studio","96000 Hz","采样率不支持");
        missing(5,"USB invalid PCM","48000 Hz","流格式");
        input.setSelectedId(2,sendNotificationSync);
        check(!confirm->isEnabled() && channel.isEnabled() && channel.getNumItems()==2 && !channel.getSelectedId(),
              "input selection activated or preselected a channel");
        channel.setSelectedId(2,sendNotificationSync);
        check(confirm->isEnabled(),"explicit channel didn't enable confirmation");
        confirm->triggerClick();
        return true;
    }
    void timerCallback() override try {
        check(++ticks_<700,"synthetic test timeout");
        switch (step_) {
            case 0:
                check(ws_.allowsAnalysis() && !native_->lists && !native_->requests && !native_->starts,
                      "mount opened a native path");
                check(!ws_.enteredRack(true) && ws_.allowsAnalysis(),"unreleased Analysis admitted Capture");
                renderReallyClosed_=true;
                check(!ws_.enteredRack(false) && ws_.allowsAnalysis(),"negative receipt ignored");
                check(ws_.enteredRack(true) && !ws_.allowsAnalysis(),"recording view didn't block Analysis");
                break;
            case 1:
                if (!canPress("raw.permission")) return;
                press("raw.permission");
                check(native_->requests==1 && !native_->starts && !native_->lists,"permission gesture opened input");
                check(!native_->prompt.expired(),"missing fake authorization");
                native_->prompt.lock()->finish();
                break;
            case 2:
                // The reply alone cannot open or grant; only the fresh OS observation does.
                check(!native_->starts,"permission reply implicitly opened");
                native_->authorization=mac::ui::Access::granted;
                break;
            case 3:
                if (!canPress("raw.input")) return;
                native_->catalogMode=1;
                press("raw.input");
                break;
            case 4: if (!noInputDialog("本次未检测到输入设备")) return; break;
            case 5:
                if (Component::getCurrentlyModalComponent() || !canPress("raw.input")) return;
                native_->catalogMode=2;
                press("raw.input");
                break;
            case 6: if (!noInputDialog("未能读取系统输入目录")) return; break;
            case 7:
                if (Component::getCurrentlyModalComponent() || !canPress("raw.input")) return;
                native_->catalogMode=0;
                press("raw.input");
                break;
            case 8: if (!withInputDialog()) return; break;
            case 9:
                if (!control<Label>(ws_,"raw.input-state").getText().contains(t("通道 2"))) return;
                check(!native_->starts && !canPress("raw.record"),"input confirmation recorded");
                press("raw.folder");
                break;
            case 10: if (!chooseDirectory()) return; break;
            case 11:
                if (!canPress("raw.record")) return;
                renderReallyClosed_=false;
                press("raw.record");
                check(!native_->starts,"fresh Analysis ownership not rechecked at Record");
                renderReallyClosed_=true;
                ++folderNode_;
                press("raw.record");
                check(!native_->starts,"replaced folder still authorized");
                press("raw.folder");
                break;
            case 12: if (!chooseDirectory()) return; break;
            case 13:
                if (!canPress("raw.record")) return;
                check(!native_->starts,"folder confirmation recorded");
                press("raw.record");
                check(native_->starts==1 && native_->held && native_->exact.input.input==2 &&
                      native_->exact.input.monoChannel==1 && native_->child.parent_path()==root_ &&
                      fs::is_empty(root_),"incorrect recording intent or wrote a file");
                ws_.requestAnalysis([this]{++analysis_;});
                ws_.requestQuit([this]{++quit_;});
                check(!analysis_ && !quit_ && !native_->aborts &&
                      control<Label>(ws_,"raw.workspace-note").getText().contains(t("停止并保存")),
                      "navigation silently discarded or released an active take");
                break;
            case 14:
                if (!canPress("raw.cancel")) return;
                press("raw.cancel");
                check(native_->aborts && native_->held,"cancel fabricated close");
                ws_.requestAnalysis([this]{++analysis_;});
                ws_.requestQuit([this]{++quit_;});
                check(!ws_.allowsAnalysis() && !analysis_ && !quit_ && !ws_.enteredRack(true),
                      "held capture allowed navigation, quit or remount");
                break;
            case 15:
                check(!ws_.allowsAnalysis() && !analysis_ && !quit_,"timer manufactured a drain");
                native_->drainNow=true;
                break;
            case 16:
                if (!quit_) return;
                check(!analysis_ && quit_==1 && ws_.allowsAnalysis() && !native_->held,
                      "quit did not supersede navigation after drain");
                check(ws_.enteredRack(true) && !canPress("raw.record") && native_->starts==1,
                      "remount restored old device, location or recording");
                ws_.requestAnalysis([this]{++analysis_;});
                check(analysis_==1 && ws_.allowsAnalysis(),"idle view wouldn't retire after confirm");
                stopTimer();
                std::puts("PASS Capture Test workspace: empty/unreadable/unsupported inputs explained, exact channel, explicit permission/location/record, rechecked Analysis and directory, cancel/drain/quit and inert remount");
                JUCEApplicationBase::getInstance()->quit();
                break;
        }
        ++step_;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"capture workspace step %u: %s\n",step_,e.what());
        stopTimer();
        JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);
        JUCEApplicationBase::getInstance()->quit();
    }
    fs::path root_;
    Fake* native_{};
    app::Workspace ws_;
    std::uint64_t folderNode_{2};
    bool renderReallyClosed_{};
    unsigned step_{},ticks_{},analysis_{},quit_{};
};
class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "Capture workspace fixture";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();
        check(args.size()==1,"pass an empty, disposable absolute folder");
        window_=std::make_unique<DocumentWindow>("Capture Test workspace fixture",Colours::black,0);
        window_->setContentOwned(new Fixture(fs::canonical(fs::path(args[0].toStdString()))),true);
        window_->centreWithSize(820,450);
        window_->setVisible(true);
    } catch(const std::exception& e) {
        std::fprintf(stderr,"capture workspace setup: %s\n",e.what());setApplicationReturnValue(1);quit();
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<DocumentWindow> window_;
};
}
START_JUCE_APPLICATION(App)
