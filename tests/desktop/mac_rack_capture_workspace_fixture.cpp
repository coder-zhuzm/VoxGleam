// Real Rack and Capture views; no consent APIs or hardware. The legacy
// read worker stays held after observing cancellation until the test lets it exit.
#include "apps/desktop/mac_rack_capture_workspace.hpp"
#include <atomic>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
using namespace std::chrono_literals;
namespace cap=desktop::mac_capture_app;
namespace mac=voxgleam::recording::mac_capture;
namespace rack=voxgleam::rack;
void check(bool ok,const char* msg) {if(!ok) throw std::runtime_error(msg);}
template<class C> C* lookup(Component& parent,const String& id) {
    if (auto* cast=dynamic_cast<C*>(&parent); cast && cast->getComponentID()==id) return cast;
    for (auto* child:parent.getChildren()) if (auto* c=lookup<C>(*child,id)) return c;
    return nullptr;
}
class ProbeBackend final : public mac::Backend {
    using Selected=voxgleam::recording::mac_raw::Selected;
public:
    unsigned permissionReads{},requests{},lists{},starts{},aborts{};
    bool granted{},held{},release{};
    mac::ui::Access access() noexcept override {
        ++permissionReads;
        return granted?mac::ui::Access::granted:mac::ui::Access::notDetermined;
    }
    bool request(std::weak_ptr<mac::Prompt>) noexcept override {++requests;return false;}
    mac::endpoints::Snapshot readInputs() noexcept override {
        ++lists;return {true,{{"synthetic-only",42,"Built-in Mic",{2},{},mac::endpoints::Transport::builtIn,48000}}};
    }
    bool supported(const Selected& input) noexcept override {return input.input.input==42;}
    Open open(mac::Id,const Selected& input,const mac::fs::path&) noexcept override {
        if (input.input.input!=42 || input.input.monoChannel!=1) return Open::notOpened;
        ++starts;held=true;return Open::entered;
    }
    bool stop() noexcept override {return false;}
    void abort() noexcept override {++aborts;if(release) held=false;}
    void service() noexcept override {}
    bool drained() const noexcept override {return !held;}
    std::optional<Result> result() noexcept override {return {};}

};
class Fixture final : public Component,private Timer {
public:
    explicit Fixture(mac::fs::path root):root_(std::move(root)),workspace_(desktop::RackPanel::Readers{
        [this](std::stop_token stop) -> desktop::RackPanel::Inventory {
            ++reads_;
            for (unsigned i=0;i<2500 && !release_;++i) {
                if (stop.stop_requested()) cancelSeen_=true;
                std::this_thread::sleep_for(1ms);
            }
            return {rack::InventoryStatus::ok,1,1,1};
        }, {}} ,
        [](const desktop::RackWithScenes& classic,bool quitting) {
            return !classic.mayLeaveDrafts(quitting);
        },backend(),[this](const auto& p)->std::optional<cap::FolderIdentity>{
            return p==root_?std::optional{cap::FolderIdentity{1,3}}:std::nullopt;
        }) {
        check(mac::fs::is_empty(root_),"private empty folder required");
        addAndMakeVisible(workspace_);
        workspace_.analysisReleased=[this]{return outputClosed_;};
        workspace_.onBlocked=[this](const auto& text){blocked_=text;};
        setSize(930,510);
        startTimer(25);
    }
    ~Fixture() override {release_=true;stopTimer();}
    void resized() override {workspace_.setBounds(getLocalBounds());}
private:
    std::unique_ptr<mac::Backend> backend() {
        auto ptr=std::make_unique<ProbeBackend>();
        probe_=ptr.get();return ptr;
    }
    Button& button(const char* id) {
        auto* b=lookup<Button>(workspace_,id);
        check(b!=nullptr,"missing button");return *b;
    }
    bool enabled(const char* id) {auto& b=button(id);return b.isShowing() && b.isEnabled();}
    void click(const char* id) {check(enabled(id),"inactive click");button(id).onClick();}
    void rawClick(const char* id) {
        auto* access=button(id).getAccessibilityHandler();
        check(enabled(id) && access && access->getActions().invoke(AccessibilityActionType::press),
              "raw action unavailable");
    }
    bool chooseInput() {
        auto* modal=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());
        if (!modal || modal->getComponentID()!="raw.input-dialog") return false;
        auto* input=lookup<ComboBox>(*modal,"raw.input-dialog-device");
        auto* channel=lookup<ComboBox>(*modal,"raw.input-dialog-channel");
        check(input && channel && !input->getSelectedId() && !channel->getSelectedId(),"input defaulted");
        input->setSelectedId(1,sendNotificationSync);
        channel->setSelectedId(2,sendNotificationSync);
        modal->triggerButtonClick(cap::t("确认输入"));return true;
    }
    bool chooseFolder() {
        auto* modal=Component::getCurrentlyModalComponent();
        if (!modal) return false;
        const auto find=[](Component& area,const auto& test,const auto& self)->Component* {
            if(test(area)) return &area;
            for (auto* c:area.getChildren()) if(auto* found=self(*c,test,self)) return found;
            return nullptr;
        };
        auto* files=static_cast<FileBrowserComponent*>(find(*modal,[](auto& c){
            return dynamic_cast<FileBrowserComponent*>(&c)!=nullptr;
        },find));
        if (!files) return false;
        const File wanted(root_.string());
        if (files->getSelectedFile(0)!=wanted) {
            files->setRoot(wanted.getParentDirectory());files->setFileName(wanted.getFileName());
        }
        auto* send=static_cast<TextButton*>(find(*modal,[&](auto& c){
            auto* b=dynamic_cast<TextButton*>(&c);
            return b && b->getButtonText()==files->getActionVerb();
        },find));
        if (!send || !send->isEnabled() || files->getSelectedFile(0)!=wanted) return false;
        send->triggerClick();return true;
    }
    void timerCallback() override try {
        check(++ticks_<350,"fixture timeout");
        auto* threshold=lookup<Slider>(workspace_,"rackgate.threshold");
        check(threshold!=nullptr,"missing gate draft");
        switch(step_) {
            case 0:
                check(!reads_ && !probe_->permissionReads && workspace_.allowsAnalysis(),"start read or mounted a device");
                check(!workspace_.enteredRack(true),"unproved Analysis released");
                outputClosed_=true;
                check(workspace_.enteredRack(true) && !workspace_.allowsAnalysis(),"Classic didn't enter");
                click("rackvoice.gate");
                break;
            case 1:
                if(!threshold->isShowing()) return;
                value_=threshold->getValue()+3;
                threshold->setValue(value_,sendNotificationSync);
                check(enabled("rackgate.save"),"expected a real gate draft");
                click("mac.rackcapture.capture");
                check(!blocked_.isEmpty() && threshold->isShowing() && threshold->getValue()==value_ &&
                      !probe_->permissionReads,"dirty rack was hidden or discarded");
                click("rackgate.save");
                break;
            case 2:
                if(enabled("rackgate.save")) return;
                outputClosed_=false;
                click("mac.rackcapture.capture");
                check(!probe_->permissionReads && threshold->isShowing(),"unclosed Analysis admitted capture");
                outputClosed_=true;
                click("rack.inventory");
                break;
            case 3:
                if(reads_!=1) return;
                click("mac.rackcapture.capture");
                break;
            case 4:
                if(!cancelSeen_) return;
                check(threshold->isShowing() && !threshold->isEnabled() && !probe_->permissionReads,
                      "used cancellation request as reader receipt");
                click("mac.rackcapture.stay");
                release_=true;
                break;
            case 5:
                if(!enabled("rack.inventory")) return;
                check(!probe_->permissionReads && threshold->getValue()==value_,"stay queued capture or lost saved draft");
                release_=cancelSeen_=false;
                click("rack.inventory");
                break;
            case 6:
                if(reads_!=2) return;
                click("mac.rackcapture.capture");
                break;
            case 7:
                if(!cancelSeen_) return;
                release_=true;
                break;
            case 8:
                if(!enabled("mac.rackcapture.capture")) return;
                check(!probe_->permissionReads && threshold->isShowing() && threshold->getValue()==value_,
                      "late read implicitly opened Capture or changed the scene");
                click("mac.rackcapture.capture");
                break;
            case 9:
                if(!button("raw.permission").isShowing()) return;
                check(probe_->permissionReads && !probe_->requests && !probe_->lists && !probe_->starts &&
                      !threshold->isShowing() && !workspace_.allowsAnalysis(),"Capture page initiated work or kept Classic active");
                button("rack.inventory").triggerClick(); // queued gesture from a disabled classic page
                probe_->granted=true;
                break;
            case 10:
                if (!enabled("raw.input")) return;
                check(reads_==2 && !probe_->requests && !probe_->starts,"old reader or permission reply started I/O");
                rawClick("raw.input");break;
            case 11: if (!chooseInput()) return; break;
            case 12:
                if(!enabled("raw.folder")) return;
                rawClick("raw.folder");break;
            case 13: if(!chooseFolder()) return; break;
            case 14:
                if(!enabled("raw.record")) return;
                check(!probe_->starts && reads_==2,"input and folder gestures implicitly recorded");
                outputClosed_=false;
                rawClick("raw.record");
                check(!probe_->starts,"a stale Analysis release minted a lease");
                outputClosed_=true;
                rawClick("raw.record");
                check(probe_->starts==1 && probe_->held && !workspace_.allowsAnalysis(),"explicit fake Record did not take lease");
                workspace_.requestAnalysis([this]{++analysis_;});
                click("mac.rackcapture.classic");
                check(!analysis_ && !probe_->aborts,"leave implicitly discarded the capture");
                break;
            case 15:
                if(!enabled("raw.cancel")) return;
                rawClick("raw.cancel");
                workspace_.requestAnalysis([this]{++analysis_;});
                check(probe_->aborts && probe_->held && !workspace_.allowsAnalysis() && !analysis_,
                      "revocation fabricated a native close receipt");
                break;
            case 16:
                check(!workspace_.allowsAnalysis() && !analysis_,"timer released a held lease");
                probe_->release=true;
                break;
            case 17:
                if(!analysis_) return;
                check(analysis_==1 && workspace_.allowsAnalysis() && !probe_->held && !probe_->requests &&
                      reads_==2 && mac::fs::is_empty(root_),"return before drain, device access or a default data write");
                blocked_.clear();
                workspace_.requestQuit([this]{++quit_;});
                check(!quit_ && blocked_.contains(cap::t("场景备份")),"unbacked Rack edits accepted Quit");
                check(workspace_.enteredRack(true) && threshold->getValue()==value_,"round trip lost saved rack settings");
                stopTimer();
                std::puts("PASS Mac combined workspace: real rack views, dirty edits fenced, explicit reader drain and stay, no delayed capture or permissions, lease retained until close, unbacked Quit fenced");
                JUCEApplicationBase::getInstance()->quit();
                break;
        }
        ++step_;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"rack-capture step %u: %s\n",step_,e.what());
        release_=true;stopTimer();JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);
        JUCEApplicationBase::getInstance()->quit();
    }
    mac::fs::path root_;
    ProbeBackend* probe_{};
    std::atomic<unsigned> reads_{};
    std::atomic<bool> release_{},cancelSeen_{};
    bool outputClosed_{};
    cap::RackCaptureWorkspace workspace_;
    String blocked_;
    unsigned ticks_{},step_{},analysis_{},quit_{};
    double value_{};
};
class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "Rack Capture Test workspace fixture";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();
        check(args.size()==1,"must provide an empty disposable directory");
        w_=std::make_unique<DocumentWindow>("Rack Capture workspace",Colours::black,0);
        w_->setContentOwned(new Fixture(mac::fs::canonical(mac::fs::path(args[0].toStdString()))),true);
        w_->centreWithSize(930,510);w_->setVisible(true);
    } catch(const std::exception& e) {
        std::fprintf(stderr,"rack-capture fixture setup: %s\n",e.what());
        setApplicationReturnValue(1);quit();
    }
    void shutdown() override {w_.reset();}
private:
    std::unique_ptr<DocumentWindow> w_;
};
}
START_JUCE_APPLICATION(App)
