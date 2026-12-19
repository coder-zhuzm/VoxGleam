#include "apps/desktop/mac_raw_capture_workspace.hpp"
#include "core/recording/native_printed_vocal_destination.hpp"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <algorithm>
#include <atomic>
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
    fs::path lastGroup;
    raw::RecordingKind recordingKind() const noexcept override {return raw::RecordingKind::rawAndPrintedVocal;}
    mac::ui::Access access() noexcept override {return mac::ui::Access::granted;}
    bool request(std::weak_ptr<mac::Prompt>) noexcept override {return false;}
    mac::endpoints::Snapshot readInputs() noexcept override {
        return {true,{{"fixture-source",11,"Fixture Input",{1},{},mac::endpoints::Transport::builtIn,48000}}};
    }
    bool supported(const rec::mac_raw::Selected&) noexcept override {return true;}
    Open open(mac::Id,const rec::mac_raw::Selected&,const fs::path&) noexcept override {return Open::notOpened;}
    Open openWithLongWetOrigin(mac::Id intent,const rec::mac_raw::Selected& selected,const fs::path& path,
                                                  mac::Opening key) noexcept override try {
        ++opens;intent_=intent;choice_=selected.input;lastGroup=path;
        pg::fd::Fd dir(::open(path.parent_path().c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
        writer_=pg::Writer::begin({dir.get(),true},path,48000);
        const raw::Observation known{choice_,true,true,true};
        const raw::PrintedVocalProcessor p{48000,0,this,[](void*,rec::Samples v,std::span<float> l,std::span<float> r) noexcept {
            for(std::size_t i=0;i<v.size();++i) {l[i]=v[i]*.5f;r[i]=-v[i];}return true;
        }};
        lease_=take_.reserve(choice_,known,true);
        bound_=mac::ScopedLongWetArchive::Bound::bind(std::move(key),intent_,lease_,writer_);
        if(!lease_ || !writer_ || !bound_ || !take_.prepared(lease_,known) ||
           !take_.startPrinted(lease_,path,known,p,writer_)) return Open::mayOwn;
        for(unsigned pos=0;pos<frames;) {
             const auto n=std::min<unsigned>(2048,frames-pos);
             if(packet(10+pos,n)!=raw::Feed::queued) return Open::mayOwn;
             take_.service(lease_);
             pos+=n;
        }
        return Open::entered;
    } catch(...) {return Open::mayOwn;}
    bool stop() noexcept override {return take_.stop(lease_) && packet(10+frames,1)==raw::Feed::stopBoundary;}
    void abort() noexcept override {take_.revoke(lease_);service();}
    void service() noexcept override try {
        if(!lease_ || take_.phase(lease_)==raw::Phase::capturing) return;
        auto r=take_.close(lease_,raw::Drain::closedAndDrained);
        if(!r) return;
        lease_=0; result_.emplace(Result{intent_,*r});
        if(bound_) result_->wetArchive=bound_->finish(*r);
        bound_.reset();
        if(writer_ && writer_->takeEvidence(*r)) std::abort(); // long readback must stay unavailable
        writer_.reset();
    } catch(...) {std::abort();}
    bool drained() const noexcept override {return !lease_;}
    std::optional<Result> result() noexcept override {return std::exchange(result_,std::nullopt);}
private:
    raw::Feed packet(std::uint64_t at,unsigned n) noexcept {
        std::array<float,2048> v{};
        for(unsigned i=0;i<n;++i)v[i]=float(int((at+i)%19)-9)/16.f;
        const std::array<rec::Samples,1> lanes{rec::Samples(v).first(n)};
        return take_.feed(lease_,{choice_.input,choice_.incarnation,at,lanes,true,false});
    }
    static constexpr unsigned frames=48000u*180u+1u;
    std::optional<mac::ScopedLongWetArchive::Bound> bound_;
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
    explicit Fixture(fs::path root):root_(std::move(root)),exports_(root_/"out"),ws_(capture(),
            [this](const auto& p)->std::optional<app::FolderIdentity> {
                if(p!=root_) return {};
                return app::FolderIdentity{1,42};
            },false,true,true,std::make_unique<rv::Output<rv::native::OutputOwner<FakeDriver>>>()) {
        check(fs::is_empty(root_) && ::mkdir(exports_.c_str(),0700)==0,"private, empty scratch directory");
        ws_.analysisReleased=[] {return true;};
        desktop::mac_whole_wet_export::Dialog::fixturePicker=[this](auto done){save_=std::move(done);};
        addAndMakeVisible(ws_);setSize(900,550);startTimer(25);
    }
    ~Fixture() override {desktop::mac_whole_wet_export::Dialog::fixturePicker={};}
    void resized() override {ws_.setBounds(getLocalBounds());}
private:
    std::unique_ptr<mac::Backend> capture() {
        auto a=std::make_unique<FakeCapture>();src_=a.get();return a;
    }
    static std::string fingerprint(const fs::path& file) {
        std::ifstream in(file,std::ios::binary);check(bool(in),"fixture path is readable");
        rec::recovery::Sha256 sha;std::array<char,65536> block;
        while(in.read(block.data(),block.size()) || in.gcount()>0)
            sha.update(std::span<const char>{block.data(),static_cast<std::size_t>(in.gcount())});
        check(in.eof(),"no short read");
        return sha.digest();
    }
    bool ready(const char* name) {auto& b=id<Button>(ws_,name);return b.isShowing() && b.isEnabled();}
    static void click(Button& b) {
        auto* a=b.getAccessibilityHandler();
        check(b.isShowing() && b.isEnabled() && a && a->getActions().invoke(AccessibilityActionType::press),
              "authorized button press");
    }
    void press(const char* name) {click(id<Button>(ws_,name));}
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

    bool note(const char* status) {
        return id<Label>(ws_,"raw.review.output-status").getText().contains(app::t(status));
    }
    void answer(const fs::path& file={}) {
        auto callback=std::exchange(save_,{});check(bool(callback),"fresh chooser returned");
        callback(file.empty()?File{}:File(file.string()));
    }
    void timerCallback() override try {
        check(++ticks_<1000,"fixture timed out");
        const auto whole="raw.review.export-whole";
        switch(step_) {
            case 0:
                check(ws_.enteredRack(true) && !FakeDriver::opens && !src_->opens && !save_,"mount inert");
                check(!ready(whole),"no save before capture");break;
            case 1: if(!ready("raw.input")) return;press("raw.input");break;
            case 2: if(!chooseInput()) return;break;
            case 3:
                if(!ready("raw.folder") || Component::getCurrentlyModalComponent()) return;
                press("raw.folder");break;
            case 4: if(!chooseFolder()) return;break;
            case 5: if(!ready("raw.record")) return;press("raw.record");break;
            case 6:
                if(!ready("raw.record")) return;
                check(!ready(whole),"no save while capture owned");press("raw.record");break;
            case 7:
                if(!ready(whole)) return;
                check(!ready("raw.review.load") && !ready("raw.review.export") &&
                      id<Label>(ws_,"raw.review.source-status").getText().contains(app::t("超过 3 分钟")),
                      "no widened memory-bounded readback");
                check(fs::is_empty(exports_) && !save_ && !FakeDriver::opens && !FakeDriver::lists,"publication did not auto-export");
                rawSha_=fingerprint(src_->lastGroup/"raw.wav");wetSha_=fingerprint(src_->lastGroup/"wet.wav");
                press(whole);break;
            case 8:
                if(!save_) return;
                check(!ready(whole) && fs::is_empty(exports_),"chooser alone never exports");answer();break;
            case 9: if(!note("已取消")) return;check(fs::is_empty(exports_),"no cancel write");press(whole);break;
            case 10: if(!save_) return;answer(exports_/"whole.wav");break;
            case 11:
                if(!note("整轨湿声已另存")) return;
                check(fs::file_size(exports_/"whole.wav")==44+6*(48000*180+1) &&
                      fingerprint(exports_/"whole.wav")==wetSha_,"180s+1 frame exact stereo Wet output");
                check(fingerprint(src_->lastGroup/"raw.wav")==rawSha_ &&
                      fingerprint(src_->lastGroup/"wet.wav")==wetSha_,"recorded originals unchanged");
                press(whole);break;
            case 12: if(!save_) return;answer(exports_/"whole.wav");break;
            case 13:
                if(!note("没有覆盖")) return;
                check(fingerprint(exports_/"whole.wav")==wetSha_,"collision preserves exact output");
                press(whole);break;
            case 14:
                if(!save_) return;
                ws_.requestAnalysis([this]{++back_;});answer(exports_/"late.wav");break;
            case 15:
                if(!back_) return;
                check(back_==1 && ws_.allowsAnalysis() && !fs::exists(exports_/"late.wav") &&
                      std::distance(fs::directory_iterator(exports_),fs::directory_iterator{})==1,
                      "Back retires chooser; no stale export");
                check(!FakeDriver::opens && !FakeDriver::lists && src_->opens==1,"no additional device operation");
                std::puts("PASS mounted whole Wet export: 8,640,001 frames exact PCM24, explicit/cancelled/stale chooser, collision, 180s playback cap, originals unchanged.");
                stopTimer();JUCEApplicationBase::getInstance()->quit();return;
        }
        ++step_;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"Whole Wet export mount step %u: %s\n",step_,e.what());
        stopTimer();JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);JUCEApplicationBase::getInstance()->quit();
    }
    fs::path root_,exports_;
    std::string rawSha_,wetSha_;
    std::function<void(File)> save_;
    FakeCapture* src_{};
    app::Workspace ws_;
    unsigned ticks_{},step_{},back_{};
};
class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "VoxGleam synthetic whole Wet export mount";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();check(args.size()==1,"pass an unused 0700 fixture directory");
        window_=std::make_unique<DocumentWindow>("Whole Wet export synthetic fixture",Colours::black,0);
        window_->setContentOwned(new Fixture(fs::canonical(fs::path(args[0].toStdString()))),true);
        window_->centreWithSize(900,510);window_->setVisible(true);
    } catch(const std::exception& e) {
        std::fprintf(stderr,"Whole Wet export setup: %s\n",e.what());setApplicationReturnValue(1);quit();
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<DocumentWindow> window_;
};
}
START_JUCE_APPLICATION(App)
