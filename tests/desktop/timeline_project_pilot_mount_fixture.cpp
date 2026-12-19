// Build as a separate JUCE gui app with juce::juce_gui_basics only. Compile
// JUCE_DISABLE_NATIVE_FILECHOOSERS=1 into the target (incl. modules) so the
// fixture confirms the real JUCE modal rather than controlling the OS picker.
// Run with a fresh private 0700 directory. No audio, device or user paths.
#include "apps/desktop/timeline_project_pilot_panel.hpp"
#include <cstdio>
#include <stdexcept>

#if (defined(__linux__) && defined(SYS_renameat2)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
namespace {
using namespace juce;
namespace a=voxgleam::desktop::timeline_project_actions;
namespace s=a::s;
namespace t=voxgleam::timeline;
namespace fs=std::filesystem;
using Request=s::Request;
using Status=s::Status;

void check(bool cond,const char* name) {if(!cond) throw std::runtime_error(name);}
template<class C,class Predicate>
C* find(Component& owner,const Predicate& matches) {
    if(auto* elem=dynamic_cast<C*>(&owner);elem && matches(*elem)) return elem;
    for(auto* child:owner.getChildren()) if(auto* found=find<C>(*child,matches)) return found;
    return nullptr;
}
template<class C> C& byId(Component& owner,const char* id) {
    auto* r=find<C>(owner,[&](const C& c){return c.getComponentID()==id;});check(r!=nullptr,id);return *r;
}
String utf(const char* text) {return String::fromUTF8(text);}

class Fixture final : public Component,private Timer {
public:
    explicit Fixture(const fs::path& root):target_(root/"two-cuts.vgedits") {
        check(fs::is_empty(root),"empty private scratch only");
        // These digests and source versions are synthetic host data. Deliberately
        // create no WAVs; inadvertently searching/loading media cannot pass.
        view_.project.front()=7;view_.instance=40;view_.revision=1;view_.media=300;
        source_.key[0]=55;source_.publishedVersion=4;source_.rawPcm[0]=21;source_.wetPcm[0]=32;
        source_.current={77,19,48000,200,307};
        const std::array cat{source_.current};
        const std::array clips{t::Clip{8,source_.current,{12,33},15},t::Clip{9,source_.current,{45,61},70}};
        editor_=t::Editor::create(48000,clips,cat);check(bool(editor_),"initial editor");
        panel_=std::make_unique<a::PilotPanel>(a::PilotPanel::Host{
            [this] {
                const auto clips=editor_?editor_->clips():std::span<const t::Clip>{};
                return a::PilotPanel::Snapshot{view_,verified_?1u:0u,{clips.begin(),clips.end()}};
            },
            [this](a::Ticket t,a::Work w) {
                check(!pending_,"only one pinned work item");
                ++submissions_;pending_.emplace(Pending{std::move(t),std::move(w)});
            },
            [this] {
                ++picks_;++view_.media;verified_=true;
                // The fixture injects an explicitly supplied binding, as a
                // real host must do after its source chooser and verification.
                source_.current.take=850+picks_;source_.current.revision=31+picks_;
                panel_->refresh();
            },
            [this](const a::View& seen,t::Editor next) {
                if(seen!=view_) return false;
                ++adoptions_;++view_.instance;
                editor_.emplace(std::move(next));view_.revision=editor_->revision();
                return true;
            }});
        addAndMakeVisible(*panel_);setSize(560,330);startTimer(25);
    }
    void resized() override {panel_->setBounds(getLocalBounds());}
private:
    struct Pending {a::Ticket ticket;a::Work job;};
    a::Observation current() const {
        return {view_,verified_?std::vector{source_}:std::vector<s::d::Binding>{},editor_?&*editor_:nullptr};
    }
    std::pair<a::Ticket,s::Result> execute(Request request) {
        check(pending_ && pending_->ticket.request==request,"file chooser dispatches exact command");
        auto keep=std::move(*pending_);pending_.reset();
        // No audio exists and all editor mutations serialize in the fixture.
        // Product hosts supply an actual non-UI storage executor.
        return {keep.ticket,std::move(keep.job).run([this]{return current();})};
    }
    Button& button(const char* id) {return byId<Button>(*panel_,id);}
    bool tryPress(const char* id) {
        auto& b=button(id);
        if(!b.isShowing() || !b.isEnabled() || Component::getCurrentlyModalComponent()) return false;
        auto* a=b.getAccessibilityHandler();
        check(a && a->getActions().invoke(AccessibilityActionType::press),"button accessibility press");return true;
    }
    bool confirm(bool save) {
        auto* d=Component::getCurrentlyModalComponent();if(!d) return false;
        auto* f=find<FileBrowserComponent>(*d,[](const auto&){return true;});
        if(!f) return false;
        check(f->isSaveMode()==save,"chooser mode must match clicked action");
        const File chosen(String::fromUTF8(target_.c_str()));
        if(f->getRoot()!=chosen.getParentDirectory()) f->setRoot(chosen.getParentDirectory());
        if(f->getSelectedFile(0)!=chosen) f->setFileName(chosen.getFileName());
        auto* ok=find<TextButton>(*d,[&](const auto& b){return b.getButtonText()==f->getActionVerb();});
        if(!ok || !ok->isEnabled() || f->getSelectedFile(0)!=chosen) return false;
        ok->triggerClick();return true;
    }
    bool dismiss() {
        auto* d=Component::getCurrentlyModalComponent();if(!d) return false;
        auto* cancel=find<TextButton>(*d,[](const auto& b){return b.getButtonText()=="Cancel";});
        if(!cancel || !cancel->isEnabled())return false;
        cancel->triggerClick();return true;
    }
    String read(const char* id) {return byId<Label>(*panel_,id).getText();}
    bool status(const char* text) {return read("timeline.project.status").contains(utf(text));}
    void timerCallback() override try {
        check(++ticks_<450,"waiting for modal, async dispatch or acknowledgement");
        const auto open="timeline.project.open",save="timeline.project.save-as",media="timeline.pilot.choose-media";
        switch(step_) {
        case 0:
            if(!isShowing()) return;
            check(!picks_ && !adoptions_ && !submissions_ && !fs::exists(target_),"mount is inert");
            check(read("timeline.pilot.media-count").endsWith("1"),"selected media counter");
            break;
        case 1: if(!tryPress(save)) return;break;
        case 2:
            if(!confirm(true))return;
            check(!fs::exists(target_),"choice hasn't saved yet");break;
        case 3:{
            if(!pending_)return;
            check(!fs::exists(target_)&&!button(save).isEnabled(),"worker controls save and button is busy");
            auto [ticket,r]=execute(Request::saveNew);check(r.status==Status::saved,"publish metadata, exact selected file");
            panel_->finish(ticket,std::move(r));
            check(fs::exists(target_) && status("已另存"),"save status visible");
            const std::array stamps{source_.current};
            check(editor_->trim(editor_->revision(),8,{13,30},stamps)==t::Status::ok,"different unsaved edit");
            view_.revision=editor_->revision();
            verified_=false;++view_.media;panel_->refresh();
            break;}
        case 4: if(!tryPress(open))return;break;
        case 5: if(!confirm(false))return;break;
        case 6:{
            if(!pending_)return;
            auto [ticket,r]=execute(Request::openChosen);
            check(r.document==s::d::Error::missingSource && !r.editor && !picks_,"no automatic source discovery");
            panel_->finish(ticket,std::move(r));
            check(status("请手动选择") && !adoptions_ && editor_->clips()[0].sourceRange.begin==13,"missing source unchanged");
            break;}
        case 7: if(!tryPress(media))return;break;
        case 8:
            if(picks_!=1)return;
            check(read("timeline.pilot.media-count").endsWith("1") && submissions_==2 && !adoptions_,"source button grants only new media");
            if(!tryPress(open))return;
            break;
        case 9: if(!confirm(false))return;break;
        case 10:
            if(!pending_)return;
            ready_.emplace(execute(Request::openChosen));check(ready_->second.editor.has_value(),"prepared authentic open");
            if(!tryPress(media))throw std::runtime_error("manual media replacement while completion is queued");
            break;
        case 11:
            if(picks_!=2)return;
            panel_->finish(ready_->first,std::move(ready_->second));ready_.reset();
            check(!adoptions_ && editor_->clips()[0].sourceRange.begin==13,"stale worker result not adopted");
            break;
        case 12: if(!tryPress(open))return;break;
        case 13: if(!confirm(false))return;break;
        case 14:{
            if(!pending_)return;
            auto [ticket,r]=execute(Request::openChosen);
            check(r.status==Status::opened && r.editor,"exact reopen");
            panel_->finish(ticket,std::move(r));
            const auto clips=editor_->clips();
            check(adoptions_==1 && view_.instance==41 && clips.size()==2 && clips[0].sourceRange==t::Range{12,33} &&
                  clips[1].sourceRange==t::Range{45,61} && clips[1].timelineBegin==70 && clips[0].source==source_.current,
                  "saved ranges restored to fresh editor + explicitly renewed source");
            check(status("已打开") && byId<TextEditor>(*panel_,"timeline.pilot.clips").getText().contains("70"),"loaded clips visible");
            break;}
        case 15: if(!tryPress(open))return;break;
        case 16: if(!dismiss())return;break;
        case 17:
            if(!button(open).isEnabled() || Component::getCurrentlyModalComponent())return;
            check(submissions_==4&&!pending_&&adoptions_==1&&picks_==2&&
                  std::distance(fs::directory_iterator(target_.parent_path()),fs::directory_iterator{})==1,
                  "cancel leaves one manifest, no background load or rendering");
            std::puts("PASS mounted timeline: explicit JUCE save/open, missing and explicitly renewed source, stale completion, exact clips and cancel.");
            stopTimer();JUCEApplicationBase::getInstance()->quit();return;
        }
        ++step_;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"Timeline mount step %u: %s\n",step_,e.what());
        stopTimer();auto* app=JUCEApplicationBase::getInstance();app->setApplicationReturnValue(1);app->quit();
    }
    fs::path target_;
    a::View view_;
    s::d::Binding source_;
    std::optional<t::Editor> editor_;
    std::unique_ptr<a::PilotPanel> panel_;
    std::optional<Pending> pending_;
    std::optional<std::pair<a::Ticket,s::Result>> ready_;
    unsigned step_{},ticks_{},picks_{},adoptions_{},submissions_{};
    bool verified_{true};
};

class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "VoxGleam synthetic timeline project";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override try {
        auto args=getCommandLineParameterArray();
        check(args.size()==1,"pass an unused 0700 fixture directory");
        check(!FileChooser::isPlatformDialogAvailable(),"build with JUCE_DISABLE_NATIVE_FILECHOOSERS=1");
        window_=std::make_unique<DocumentWindow>("Timeline project fixture",Colours::black,0);
        window_->setContentOwned(new Fixture(fs::canonical(args[0].toRawUTF8())),true);
        window_->centreWithSize(560,330);window_->setVisible(true);
    } catch(const std::exception& e) {
        std::fprintf(stderr,"Timeline fixture setup: %s\n",e.what());setApplicationReturnValue(1);quit();
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<DocumentWindow> window_;
};
}
START_JUCE_APPLICATION(App)
#else
int main(){return 77;}
#endif
