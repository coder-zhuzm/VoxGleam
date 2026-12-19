// Synthetic recording on the actual optional backing export workspace.
// No microphone, output device, permission dialog or user files.
#include "apps/desktop/mac_raw_capture_workspace.hpp"
#include "core/recording/native_printed_vocal_destination.hpp"
#include <cstdio>
#include <fstream>
#include <iterator>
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
    Open open(mac::Id intent,const rec::mac_raw::Selected& selected,const fs::path& path) noexcept override try {
        ++opens;intent_=intent;choice_=selected.input;lastGroup=path;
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
    explicit Fixture(fs::path root):root_(std::move(root)),exports_(root_/"out"),bed_(root_/"bed.wav"),ws_(capture(),
            [this](const auto& p)->std::optional<app::FolderIdentity> {
                if(p!=root_) return {};
                return app::FolderIdentity{1,42};
            },false,true,true,std::make_unique<rv::Output<rv::native::OutputOwner<FakeDriver>>>()) {
        check(fs::is_empty(root_) && ::mkdir(exports_.c_str(),0700)==0,"private, empty scratch directory");
        const std::array<unsigned char,18> pcm{0,0,8,0,0,16, 0,0,16,0,0,248, 0,0,24,0,0,8};
        const auto header=rec::pcm24::header(48000,2,pcm.size());
        std::ofstream file(bed_,std::ios::binary);
        file.write(header.data(),static_cast<std::streamsize>(header.size()));
        file.write(reinterpret_cast<const char*>(pcm.data()),static_cast<std::streamsize>(pcm.size()));
        file.close();check(bool(file),"known synthetic backing source");
        bedBytes_=bytes(bed_);
        ws_.analysisReleased=[] {return true;};
        desktop::mac_vocal_pair_export::Dialog::fixturePicker=[this](auto done){save_=std::move(done);};
        desktop::mac_wet_backing_review::Review::fixturePicker=[this](auto done){backing_=std::move(done);};
        addAndMakeVisible(ws_);setSize(900,550);startTimer(25);
    }
    ~Fixture() override {
        desktop::mac_vocal_pair_export::Dialog::fixturePicker={};
        desktop::mac_wet_backing_review::Review::fixturePicker={};
    }
    void resized() override {ws_.setBounds(getLocalBounds());}
private:
    std::unique_ptr<mac::Backend> capture() {
        auto a=std::make_unique<FakeCapture>();src_=a.get();return a;
    }
    static std::vector<unsigned char> bytes(const fs::path& file) {
        std::ifstream in(file,std::ios::binary);
        check(bool(in),"fixture file must exist");
        return {std::istreambuf_iterator<char>(in),{}};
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

    AlertWindow* editor() {
        auto* box=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());
        return box && box->getComponentID()=="wet.export.range"?box:nullptr;
    }
    void pickBacking() {click(id<Button>(*editor(),"backing.choose"));}
    void offset(const char* v) {
        auto& editorBox=id<TextEditor>(*editor(),"backing.offset");
        editorBox.setText(v,true);editorBox.onTextChange();
    }
    Button& confirm() {
        auto* b=editor()->getButton(app::t("选择另存位置…"));
        check(bool(b),"file commit is separate and explicit");
        return *b;
    }
    bool setRange() {
        auto* d=editor();if(!d) return false;
        auto* begin=d->getTextEditor("wet.in"),*end=d->getTextEditor("wet.out");
        check(begin && end,"real exact range controls");
        begin->setText("0.000020",true);end->setText("0.000060",true);begin->onTextChange();
        return true;
    }
    bool heading(const char* status) {
        return editor() && id<Label>(*editor(),"backing.status").getText().contains(app::t(status));
    }
    bool note(const char* status) {
        return id<Label>(ws_,"raw.review.output-status").getText().contains(app::t(status));
    }
    static void answer(std::function<void(File)>& picker,const fs::path& file) {
        auto p=std::exchange(picker,{});check(bool(p),"fresh dedicated chooser callback");
        p(file.empty()?File{}:File(file.string()));
    }
    static constexpr std::array<unsigned char,12> early{0,0,0xf0,0,0,0x38,0,0,0x28,0,0,0xe8};
    static constexpr std::array<unsigned char,12> late{0,0,0xe0,0,0,0x40,0,0,0x18,0,0,0xf0};
    static constexpr std::array<unsigned char,12> wet{0,0,0xe0,0,0,0x40,0,0,0x10,0,0,0xe0};
    void verify(const char* name,const std::array<unsigned char,12>& expected) {
        const auto out=bytes(exports_/name);
        check(out.size()==56 && out[22]==2 && out[34]==24 && out[40]==12 &&
            std::equal(expected.begin(),expected.end(),out.begin()+44),
            "independent PCM24 oracle: stereo samples, exact Wet duration, no implicit normalization");
        check(!FakeDriver::opens && !FakeDriver::lists && src_->opens==1 &&
              id<Slider>(ws_,"raw.review.position").getMaximum()==4. &&
              id<Slider>(ws_,"raw.review.position").getValue()==0.,
              "neither import nor export starts audio or moves the original review cursor");
        check(bytes(src_->lastGroup/"raw.wav")==rawBytes_ && bytes(src_->lastGroup/"wet.wav")==wetBytes_,
              "neither original vocal file was changed");
    }
    void timerCallback() override try {
        check(++ticks_<1050,"fixture timed out");
        switch(step_) {
            case 0: check(ws_.enteredRack(true) && !FakeDriver::opens && !src_->opens,"mount inert");break;
            case 1: if(!ready("raw.input")) return;press("raw.input");break;
            case 2: if(!chooseInput()) return;break;
            case 3: if(!ready("raw.folder") || Component::getCurrentlyModalComponent()) return;press("raw.folder");break;
            case 4: if(!chooseFolder()) return;break;
            case 5: if(!ready("raw.record")) return;press("raw.record");break;
            case 6: if(!ready("raw.record")) return;press("raw.record");break;
            case 7: if(!ready("raw.review.load")) return;
                rawBytes_=bytes(src_->lastGroup/"raw.wav");wetBytes_=bytes(src_->lastGroup/"wet.wav");
                press("raw.review.load");break;
            case 8: if(!ready("raw.review.export")) return;press("raw.review.export");break;
            case 9: if(!setRange()) return;pickBacking();break;
            case 10: if(!backing_) return;answer(backing_,src_->lastGroup/"raw.wav");break;
            case 11: if(!heading("来源无法确认")) return;
                check(!confirm().isEnabled() && fs::is_empty(exports_),"actual RAW object cannot be rebound to backing");
                pickBacking();break;
            case 12: if(!backing_) return;
                fs::create_hard_link(src_->lastGroup/"wet.wav",root_/"alias.wav");
                answer(backing_,root_/"alias.wav");break;
            case 13: if(!heading("链接")) return;
                check(!confirm().isEnabled(),"hardlink to same Wet object does not allow export");
                fs::remove(root_/"alias.wav");pickBacking();break;
            case 14: if(!backing_) return;answer(backing_,bed_);break;
            case 15: if(!heading("48000 Hz")) return;
                check(heading("bed.wav") && heading("2 声道"),"metadata-only filename, rate and channels");
                offset("0.100000");
                check(!confirm().isEnabled() && fs::is_empty(exports_),"no overlap is an explicit error, never Wet-only fallback");
                offset("0.000000");check(confirm().isEnabled(),"new overlapping edit requires explicit save chooser");confirm().triggerClick();break;
            case 16: if(!save_) return;answer(save_,exports_/"early.wav");break;
            case 17: if(!note("已另存")) return;
                verify("early.wav",early);check(bytes(bed_)==bedBytes_,"backing untouched after export");
                press("raw.review.export");break;
            case 18: if(!setRange()) return;pickBacking();break;
            case 19: if(!backing_) return;answer(backing_,bed_);break;
            case 20: if(!heading("48000 Hz")) return;
                offset("0.000042");check(confirm().isEnabled(),"two-frame late backing overlaps one frame");
                confirm().triggerClick();break;
            case 21: if(!save_) return;answer(save_,exports_/"late.wav");break;
            case 22: if(!note("已另存")) return;verify("late.wav",late);press("raw.review.export");break;
            case 23: if(!setRange()) return;pickBacking();break;
            case 24: if(!backing_) return;answer(backing_,bed_);break;
            case 25: if(!heading("48000 Hz")) return;
                // The ordinary JUCE accessibility action calls triggerClick(),
                // which posts onClick. Observe the completed state on the next
                // owned message-loop iteration, not after synthetic action return.
                click(id<Button>(*editor(),"backing.remove"));break;
            case 26: if(!heading("不使用伴奏") || !confirm().isEnabled()) return;
                check(!save_ && !fs::exists(exports_/"wet.wav"),
                      "explicit remove restores Wet-only without implicitly saving");
                confirm().triggerClick();break;
            case 27: if(!save_) return;answer(save_,exports_/"wet.wav");break;
            case 28: if(!note("已另存")) return;verify("wet.wav",wet);press("raw.review.export");break;
            case 29: if(!setRange()) return;pickBacking();break;
            case 30: if(!backing_) return;answer(backing_,bed_);break;
            case 31: if(!heading("48000 Hz")) return;confirm().triggerClick();break;
            case 32: if(!save_) return;
                fs::rename(bed_,root_/"original-bed.wav");fs::copy_file(root_/"original-bed.wav",bed_);
                answer(save_,exports_/"stale.wav");break;
            case 33: if(!note("伴奏或目标文件夹已变化")) return;
                check(!fs::exists(exports_/"stale.wav") && bytes(root_/"original-bed.wav")==bedBytes_,
                      "new inode never silently supplants pinned backing between review and Save");
                press("raw.review.export");break;
            case 34: if(!setRange()) return;pickBacking();break;
            case 35: if(!backing_) return;
                ws_.requestAnalysis([this]{++back_;});answer(backing_,bed_);break;
            case 36: if(!back_) return;
                check(back_==1 && ws_.allowsAnalysis() && !save_ && !FakeDriver::opens,
                      "Back retires the pending backing picker; no late grant, open or unexpected write");
                check(std::distance(fs::directory_iterator(exports_),fs::directory_iterator{})==3,
                      "only three explicitly approved exports were written");
                std::puts("PASS mounted optional backing export: exact early/late stereo ranges, same original and hardlink blocked, stale source and Back blocked, explicit Wet-only removal.");
                stopTimer();JUCEApplicationBase::getInstance()->quit();return;
        }
        ++step_;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"Backing export mount step %u: %s\n",step_,e.what());
        stopTimer();JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);JUCEApplicationBase::getInstance()->quit();
    }
    fs::path root_,exports_,bed_;
    std::vector<unsigned char> bedBytes_,rawBytes_,wetBytes_;
    std::function<void(File)> save_,backing_;
    FakeCapture* src_{};
    app::Workspace ws_;
    unsigned ticks_{},step_{},back_{};
};
class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "VoxGleam synthetic backing export mount";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();check(args.size()==1,"pass an unused 0700 fixture directory");
        window_=std::make_unique<DocumentWindow>("Backing export synthetic fixture",Colours::black,0);
        window_->setContentOwned(new Fixture(fs::canonical(fs::path(args[0].toStdString()))),true);
        window_->centreWithSize(900,510);window_->setVisible(true);
    } catch(const std::exception& e) {
        std::fprintf(stderr,"backing export setup: %s\n",e.what());setApplicationReturnValue(1);quit();
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<DocumentWindow> window_;
};
}
START_JUCE_APPLICATION(App)
