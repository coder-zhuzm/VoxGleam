// Synthetic owned capture and output on the actual Raw Capture Workspace.
// No microphone, output device, permission dialog or user files.
#include "apps/desktop/mac_raw_capture_workspace.hpp"
#include "core/recording/native_printed_vocal_destination.hpp"
#include <cstdio>
#include <stdexcept>
namespace {
using namespace juce;
namespace app=desktop::mac_capture_app;
namespace rv=desktop::mac_vocal_pair_review;
namespace rec=voxgleam::recording;
namespace mac=rec::mac_capture;
namespace raw=rec::raw_input;
namespace pg=rec::native_printed_vocal_destination;
namespace fs=std::filesystem;
void check(bool ok,const char* name) {if(!ok) throw std::runtime_error(name);}
template<class C> C* find(Component& c,const std::function<bool(const C&)>& pred) {
    if(auto* p=dynamic_cast<C*>(&c);p && pred(*p)) return p;
    for(auto* child:c.getChildren()) if(auto* p=find<C>(*child,pred)) return p;
    return nullptr;
}
template<class C> C& id(Component& c,const char* name) {
    auto* found=find<C>(c,[&](const C& p){return p.getComponentID()==name;});check(found!=nullptr,name);return *found;
}
class FakeCapture final : public mac::Backend {
public:
    unsigned opens{};
    raw::RecordingKind recordingKind() const noexcept override {return raw::RecordingKind::rawAndPrintedVocal;}
    mac::ui::Access access() noexcept override {return mac::ui::Access::granted;}
    bool request(std::weak_ptr<mac::Prompt>) noexcept override {return false;}
    mac::endpoints::Snapshot readInputs() noexcept override {
        return {true,{{"fixture-source",11,"Fixture Input",{1},{},mac::endpoints::Transport::builtIn,48000}}};
    }
    bool supported(const rec::mac_raw::Selected&) noexcept override {return true;}
    Open open(mac::Id intent,const rec::mac_raw::Selected& selected,const fs::path& path) noexcept override try {
        ++opens;intent_=intent;choice_=selected.input;
        pg::fd::Fd dir(::open(path.parent_path().c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
        writer_=pg::Writer::begin({dir.get(),true},path,48000);
        const raw::Observation known{choice_,true,true,true};
        const raw::PrintedVocalProcessor p{48000,0,this,[](void*,rec::Samples v,std::span<float> l,std::span<float> r) noexcept {
            for(std::size_t i=0;i<v.size();++i) {l[i]=v[i]*.5f;r[i]=-v[i];}return true;
        }};
        lease_=take_.reserve(choice_,known,true);
        return lease_ && writer_ && take_.prepared(lease_,known) && take_.startPrinted(lease_,path,known,p,writer_) &&
            packet(10)==raw::Feed::queued?Open::entered:Open::mayOwn;
    } catch(...) {return Open::mayOwn;}
    bool stop() noexcept override {return take_.stop(lease_) && packet(14)==raw::Feed::stopBoundary;}
    void abort() noexcept override {take_.revoke(lease_);service();}
    void service() noexcept override try {
        if(!lease_ || take_.phase(lease_)==raw::Phase::capturing) return;
        auto r=take_.close(lease_,raw::Drain::closedAndDrained);
        if(!r) return;
        lease_=0; result_.emplace(Result{intent_,*r});
        if(writer_) if(auto proof=writer_->takeEvidence(*r)) result_->vocalPair=std::make_shared<const pg::Evidence>(std::move(*proof));
        writer_.reset();
    } catch(...) {std::abort();}
    bool drained() const noexcept override {return !lease_;}
    std::optional<Result> result() noexcept override {return std::exchange(result_,std::nullopt);}
private:
    raw::Feed packet(std::uint64_t at) noexcept {
        const std::array<float,4> v{.75f,-.5f,.25f,-.25f}; const std::array<rec::Samples,1> lanes{v};
        return take_.feed(lease_,{choice_.input,choice_.incarnation,at,lanes,true,false});
    }
    raw::Take take_;
    raw::Choice choice_;
    raw::Id lease_{},intent_{};
    std::shared_ptr<pg::Writer> writer_;
    std::optional<Result> result_;
};
struct FakeDriver {
    inline static unsigned lists{},opens{},closes{};
    inline static bool permitClose{};
    inline static rv::native::CallbackLease::Token callback{};
    rv::native::Snapshot snapshot() const noexcept {
        ++lists;
        return {true,{{"fixture-stereo",77,"Fixture Stereo",{},{2},rv::native::Transport::usb,48000}}};
    }
    bool start(const rv::native::Endpoint&,unsigned,rv::native::CallbackLease::Token token) noexcept {++opens;callback=token;return true;}
    bool running() const noexcept {return callback!=0;}
    bool close() noexcept {++closes;if(!permitClose) return false;callback=0;return true;}
};
class Fixture final : public Component,private Timer {
public:
    explicit Fixture(fs::path root):root_(std::move(root)),ws_(capture(),
            [this](const auto& p)->std::optional<app::FolderIdentity> {
                if(p!=root_) return {};
                return app::FolderIdentity{1,42};
            },false,true,true,std::make_unique<rv::Output<rv::native::OutputOwner<FakeDriver>>>()) {
        check(fs::is_empty(root_),"fixture requires an empty private folder");
        ws_.analysisReleased=[] {return true;};
        rv::Workspace::fixturePicker=[](std::size_t count,auto complete){check(count==1,"one exact stereo choice");complete(1);};
        addAndMakeVisible(ws_);setSize(900,510);startTimer(25);
    }
    ~Fixture() override {rv::Workspace::fixturePicker={};}
    void resized() override {ws_.setBounds(getLocalBounds());}
private:
    std::unique_ptr<mac::Backend> capture() {
        auto a=std::make_unique<FakeCapture>();src_=a.get();return a;
    }
    bool ready(const char* name) {auto& b=id<Button>(ws_,name);return b.isShowing() && b.isEnabled();}
    void press(const char* name) {
        auto& b=id<Button>(ws_,name);auto* a=b.getAccessibilityHandler();
        check(ready(name) && a && a->getActions().invoke(AccessibilityActionType::press),name);
    }
    bool chooseInput() {
        auto* d=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());if(!d || d->getComponentID()!="raw.input-dialog") return false;
        auto& input=id<ComboBox>(*d,"raw.input-dialog-device");auto& channel=id<ComboBox>(*d,"raw.input-dialog-channel");
        check(!input.getSelectedId(),"no microphone preselected");input.setSelectedId(1,sendNotificationSync);
        channel.setSelectedId(1,sendNotificationSync);auto* ok=d->getButton(app::t("确认输入"));
        check(ok && ok->isEnabled(),"exact input confirmation");ok->triggerClick();return true;
    }
    bool chooseFolder() {
        auto* d=Component::getCurrentlyModalComponent();if(!d) return false;
        auto* files=find<FileBrowserComponent>(*d,[](const auto&){return true;});if(!files) return false;
        const File target(root_.string());
        if(files->getSelectedFile(0)!=target) {files->setRoot(target.getParentDirectory());files->setFileName(target.getFileName());}
        auto* ok=find<TextButton>(*d,[&](const auto& b){return b.getButtonText()==files->getActionVerb();});
        if(!ok || !ok->isEnabled() || files->getSelectedFile(0)!=target) return false;
        ok->triggerClick();return true;
    }
    void timerCallback() override try {
        check(++ticks_<500,"fixture timed out");
        switch(step_) {
            case 0: check(ws_.enteredRack(true) && !FakeDriver::lists && !src_->opens,"mount inert");break;
            case 1: if(!ready("raw.input")) return;press("raw.input");break;
            case 2: if(!chooseInput()) return;break;
            case 3: if(!ready("raw.folder") || Component::getCurrentlyModalComponent()) return;press("raw.folder");break;
            case 4: if(!chooseFolder()) return;break;
            case 5: if(!ready("raw.record")) return;press("raw.record");
                check(src_->opens==1 && !FakeDriver::lists && !FakeDriver::opens,"recording opened only fake capture");break;
            case 6: if(!ready("raw.record")) return;press("raw.record");break;
            case 7: if(!ready("raw.review.load")) return;press("raw.review.load");
                check(!FakeDriver::lists && !FakeDriver::opens,"readback load is not device access");break;
            case 8: if(!ready("raw.review.output")) return;
                check(!ready("raw.review.play") && !FakeDriver::opens,"verified pair never chose default output");
                press("raw.review.output");check(FakeDriver::lists==1 && !FakeDriver::opens,"explicit row choice does not open output");break;
            case 9: if(!ready("raw.review.play")) return;press("raw.review.play");
                check(FakeDriver::opens==1 && FakeDriver::callback,"only explicit play opens output");
                {std::array<float,1> a{},b{};float* out[]{a.data(),b.data()};
                 check(rv::native::CallbackLease::render(FakeDriver::callback,out,2,1) && a[0]==.75f && b[0]==.75f,"exact raw frame");}
                break;
            case 10: if(!ready("raw.review.wet")) return;press("raw.review.wet");
                {std::array<float,1> a{},b{};float* out[]{a.data(),b.data()};
                 check(rv::native::CallbackLease::render(FakeDriver::callback,out,2,1) && a[0]==-.25f && b[0]==.5f,"wet stereo shares next cursor");}
                check(!ready("raw.record") && !ws_.allowsAnalysis(),"positive playback owns capture authority");
                ws_.requestAnalysis([this]{++back_;});
                check(!back_ && FakeDriver::closes==1 && !ws_.allowsAnalysis(),"Back holds under failed close");break;
            case 11:
                check(!back_ && FakeDriver::closes==1 && !ready("raw.record"),"timer must not retry or release after close failure");
                if(!ready("raw.review.stop")) return;
                FakeDriver::permitClose=true;
                press("raw.review.stop");break;
            case 12:
                if(!back_) return;
                check(back_==1 && FakeDriver::closes==2 && !FakeDriver::callback && ws_.allowsAnalysis(),"only fresh explicit retry releases Back");
                check(FakeDriver::opens==1 && src_->opens==1,"no replay or capture on close");
                check(!ready("raw.review.play"),"disposed generation stays inert");
                std::puts("PASS mounted paired review: explicit load/output/Play, stereo shared frame, capture fence and explicit failed-close retry");
                stopTimer();JUCEApplicationBase::getInstance()->quit();return;
        }
        ++step_;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"paired review mount step %u: %s\n",step_,e.what());
        FakeDriver::permitClose=true;stopTimer();JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);JUCEApplicationBase::getInstance()->quit();
    }
    fs::path root_;
    FakeCapture* src_{};
    app::Workspace ws_;
    unsigned ticks_{},step_{},back_{};
};
class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "VoxGleam synthetic paired review mount";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();check(args.size()==1,"pass an unused 0700 fixture directory");
        window_=std::make_unique<DocumentWindow>("Paired review synthetic fixture",Colours::black,0);
        window_->setContentOwned(new Fixture(fs::canonical(fs::path(args[0].toStdString()))),true);
        window_->centreWithSize(900,510);window_->setVisible(true);
    } catch(const std::exception& e) {
        std::fprintf(stderr,"paired review setup: %s\n",e.what());setApplicationReturnValue(1);quit();
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<DocumentWindow> window_;
};
}
START_JUCE_APPLICATION(App)
