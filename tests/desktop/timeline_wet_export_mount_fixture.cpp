// SPDX-License-Identifier: MIT
// Actual preview Workbench with injected save-panel responses and synthetic endpoint.
#include "apps/timeline-audition-preview/workbench.hpp"
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace {
using namespace juce;
namespace vg=voxgleam;
namespace v=voxgleam::desktop::timeline_audition_preview;
namespace w=v::wet_export::w;
namespace a=v::audition::a;
namespace z=v::wet_export;
namespace fs=std::filesystem;
void expect(bool yes,const char* message){if(!yes)throw std::runtime_error(message);}
struct Backend {
    v::mac::Acquire acquire;
    v::mac::Cookie exact;
    std::shared_ptr<const v::mac::ProcessPermit> permit;
    unsigned starts{};
    bool begin(const v::mac::Selected& selected,const v::mac::Cookie& cookie) {
        permit=acquire(selected,cookie);
        if(!permit || !permit->current(selected,cookie))return false;
        exact=cookie;++starts;return true;
    }
    bool drain(const v::mac::Selected&,const v::mac::Cookie& cookie) {
        if(exact && exact!=cookie)return false;
        exact.reset();permit.reset();return true;
    }
    bool occupied()const noexcept {return bool(exact);}
};
struct EditorPane final:Component {void retire() noexcept {}};
using Visit=v::Visit<Backend>;
using Page=v::Workbench<EditorPane,Visit>;
class Test final:public Component,private Timer {
public:
    explicit Test(fs::path root,bool headless=false)
        :root_(std::move(root)),headless_(headless),backend_(std::make_shared<Backend>()),
         editor_(vg::timeline::Editor::create(48000,std::array{vg::timeline::Clip{5,source_,{3,15},100}},
                                                    std::array{source_})) {
        expect(editor_.has_value(),"synthetic Editor initialized");
        mount(1);
        setSize(1010,690);
        startTimer(25);
    }
    ~Test() override {stopTimer();page_.reset();worker_.stop();}
    void resized() override {if(page_)page_->setBounds(getLocalBounds());}
private:
    ComponentPeer* createNewPeer(int flags,void*) override;
    static constexpr auto start="timeline.preview.absolute-start",end="timeline.preview.absolute-end",
        save="timeline.preview.save-wet", cancel="timeline.preview.cancel-wet", status="timeline.preview.save-status";
    [[nodiscard]] w::Observation observe(w::Window window) const {
        return {window,&*editor_,{{{source_,313},[](auto,std::span<float> l,std::span<float> r,auto stop) {
            if(stop.stop_requested())return std::size_t{0};
            std::ranges::fill(l,.25f);std::ranges::fill(r,-.25f);return l.size();
        }}}};
    }
    void mount(w::Id visitId) {
        const v::audition::MediaPorts media{
            [this](const auto& wanted,const auto& live,std::stop_token stop) {
                return w::preview(wanted,[&]{return live()==wanted?observe(wanted):w::Observation{};},stop);
            },
            [this](const auto& authority,const auto& live,std::stop_token stop)->std::optional<v::controls::SourceWitness> {
                if(stop.stop_requested() || live()!=authority.window || !authority.current(observe(authority.window)))return {};
                return v::controls::SourceWitness{{{source_,313},lease_.get_token()}};
            }
        };
        visit_=Visit::make(visitId,[this]{return project_;},media,[this](auto) {
            ++scans_;
            return v::graph::ep::Snapshot{true,{{"synthetic.stereo.output",71,"Synthetic Stereo",{},{2,1},
                                                  v::graph::ep::Transport::builtIn,48000}}};
        },[this](auto acquire){backend_->acquire=std::move(acquire);return backend_;});
        expect(visit_ && visit_->enter(),"mount exact visit");
        page_=std::make_unique<Page>(std::make_unique<EditorPane>(),visit_,worker_.queue(),
            [this](const auto& window,const z::Picked& picked,const auto& live,z::Gate gate,std::stop_token stop) {
                ++writes_;
                const w::ExportChoice choice{window,picked.metadata()};
                z::Transaction destination(picked,std::move(gate));
                const auto render=w::detail::saveSelectionThrough({choice,true},[&] {
                    return live()?w::ExportObservation{choice,observe(window)}:w::ExportObservation{};
                },destination,stop);
                if(render.result.status==z::S::saved && picked.metadata().path.filename()=="moving.wav") {
                    // Simulate an external move after successful commit but
                    // before UI confirmation; no file in the original path.
                    fs::rename(root_/"moving",root_/"moved after commit");
                }
                return render;
            },
            [this](auto receive){++pickers_;picked_=std::move(receive);});
        addAndMakeVisible(*page_);resized();
    }
    template<class T> T& find(const char* id) {
        for(auto* child:page_->getChildren())
            if(child->getComponentID()==id)if(auto* typed=dynamic_cast<T*>(child))return *typed;
        throw std::runtime_error(id);
    }
    void press(const char* id) {
        auto& b=find<Button>(id);
        expect(b.isShowing() && b.isEnabled(),id);
        if(headless_) {b.triggerClick();return;}
        auto* handler=b.getAccessibilityHandler();
        expect(handler && handler->getActions().invoke(AccessibilityActionType::press),id);
    }
    void usable(const char* id) {
        auto& b=find<Button>(id);
        const auto bounds=b.getBoundsInParent();
        expect(b.isShowing() && b.getWidth()>=90 && b.getHeight()>=26 &&
               page_->getLocalBounds().contains(bounds) &&
               &b==page_->getComponentAt(bounds.getCentre()),id);
    }
    bool says(const char* message) {
        const auto text=find<Label>(status).getText();
        expect(!text.contains("protected-name") && !text.contains("moving.wav") &&
               !text.contains(String(root_.native())),"status keeps private path out of view");
        return text.contains(String::fromUTF8(message));
    }
    [[nodiscard]] File file(const char* path) const {return File(String((root_/path).native()));}
    void respond(const char* path=nullptr) {
        auto complete=std::exchange(picked_,{});expect(bool(complete),"real button called synthetic chooser");
        complete(path?file(path):File{});
    }
    void fakePlay() {
        auto& ui=playState_;
        const auto p=visit_->project();
        const auto menu=visit_->review(v::graph::Review::open);
        expect(menu.choices.size()==1 && visit_->chooseOutput(menu.choices.front().key) &&
               visit_->chooseRange({p,{101,111},1}),"only explicit fixture triggers fake playback");
        auto owner=visit_->owner();
        (void)ui.refresh(owner->projection());
        const auto ticket=ui.begin();expect(ticket.has_value(),"fixture transport prepares");
        auto preview=owner->render(*ticket);
        expect(ui.complete(*ticket,preview).stage,"fixture transport stages");
        owner->stage(*ticket,std::move(preview));(void)ui.refresh(owner->projection());
        const auto seek=ui.issue(a::Operation::seekBegin);
        expect(seek && owner->command(*seek),"fixture explicit seek");
        (void)ui.refresh(owner->projection());
        const auto play=ui.issue(a::Operation::play);
        expect(play && owner->command(*play),"fixture fake playback");
    }
    void timerCallback() override try {
        expect(++ticks_<=400,"mounted Save Wet fixture timed out");
        if(page_)page_->refresh();
        switch(step_) {
        case 0:
            if(!page_->isShowing())return;
            usable(save);usable(cancel);
            page_->setSize(750,572);usable(save);usable(cancel);
            expect(!pickers_ && !writes_ && !scans_ && !backend_->starts &&
                   find<Button>(save).isEnabled() && !find<Button>(cancel).isEnabled(),"idle layout and mount");
            find<TextEditor>(start).setText("101");
            find<TextEditor>(end).setText("111");
            press(save);break;
        case 1: {
            if(!picked_)return;
            expect(pickers_==1 && !writes_ && !find<Button>(save).isEnabled() &&
                   find<Button>(cancel).isEnabled() && says("权限 700"),"explicit Save calls chooser once");
            auto duplicate=picked_;
            respond("protected-name-success.wav");
            duplicate(file("late-duplicate.wav"));break;
        }
        case 2: {
            if(!says("选区湿声已另存。"))return;
            const auto out=root_/"protected-name-success.wav";
            const std::array<unsigned char,6> expected{0,0,0x20,0,0,0xe0};
            std::ifstream input(out,std::ios::binary);
            input.seekg(44);
            std::array<unsigned char,6> sample{};
            input.read(reinterpret_cast<char*>(sample.data()),6);
            expect(input && sample==expected && fs::file_size(out)==104 && writes_==1 &&
                   !fs::exists(root_/"late-duplicate.wav") && !scans_ && !backend_->starts,"success is exact and no output dependency");
            press(save);break;
        }
        case 3:
            if(!picked_)return;
            respond("protected-name-success.wav");break;
        case 4:
            if(!says("文件已存在，没有覆盖。"))return;
            expect(writes_==2 && fs::file_size(root_/"protected-name-success.wav")==104,"collision is not represented as success");
            press(save);break;
        case 5:
            if(!picked_)return;
            respond();break;
        case 6:
            if(!says("已取消"))return;
            expect(writes_==2,"chooser cancellation never queues a write");
            press(save);break;
        case 7:
            if(!picked_)return;
            late_=std::exchange(picked_,{});
            press(cancel);break;
        case 8:
            if(!says("已取消"))return;
            late_(file("late-cancel.wav"));
            expect(!fs::exists(root_/"late-cancel.wav") && writes_==2,"no output after cancel");
            expect(::mkdir((root_/"moving").c_str(),0700)==0,"fixture exact local folder");
            press(save);break;
        case 9:
            if(!picked_)return;
            respond("moving/moving.wav");break;
        case 10:
            if(!says("当前路径未确认"))return;
            expect(writes_==3 && fs::exists(root_/"moved after commit/moving.wav") &&
                   !fs::exists(root_/"moving/moving.wav"),"committed file is not retried after displayed folder moved");
            fakePlay();page_->refresh();
            expect(!find<Button>(save).isEnabled() && backend_->starts==1,"Save disabled while live fake playback is playing");
            find<Button>(save).triggerClick();break;
        case 11: {
            expect(pickers_==5 && writes_==3,"disabled Save cannot invoke chooser");
            const auto owner=visit_->owner();
            (void)playState_.refresh(owner->projection());
            const auto pause=playState_.issue(a::Operation::pause);
            expect(pause && owner->command(*pause),"return fake playback to paused state");
            page_->refresh();press(save);break;
        }
        case 12:
            if(!picked_)return;
            page_->setVisible(false);expect(visit_->retired(),"hide retires exact preview");
            respond("late-hide.wav");page_->setVisible(true);break;
        case 13:
            expect(!find<Button>(save).isEnabled() && visit_->retired(),"a shown retired page cannot authorize a save");
            expect(writes_==3 && !fs::exists(root_/"late-hide.wav"),"hide drops late native completion");
            page_.reset();visit_->service();expect(visit_->settled(),"previous fixture output drained");
            mount(2);break;
        case 14:
            if(!page_->isShowing())return;
            press(save);break;
        case 15:
            if(!picked_)return;
            page_->retire();page_.reset();respond("late-back.wav");break;
        case 16:
            expect(writes_==3 && !fs::exists(root_/"late-back.wav") && pickers_==7,
                   "Back drops late chooser, no stale save or extra picker");
            std::puts("PASS mounted Timeline Wet Save: compact/default bounds, chooser once, exact WAV, collision/cancel, moved destination, playing, hide and Back");
            stopTimer();JUCEApplicationBase::getInstance()->quit();return;
        }
        ++step_;
    } catch(const std::exception& ex) {
        std::fprintf(stderr,"timeline Wet mount step %u: %s\n",step_,ex.what());
        stopTimer();JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);
        JUCEApplicationBase::getInstance()->quit();
    }

    const fs::path root_;
    const bool headless_;
    const std::shared_ptr<Backend> backend_;
    const vg::timeline::SourceStamp source_{7,19,48000,500,16};
    const std::optional<vg::timeline::Editor> editor_;
    const v::audition::Project project_{{{5},15,1,8},20,48000,{100,112}};
    std::stop_source lease_;
    std::shared_ptr<Visit> visit_;
    std::unique_ptr<Page> page_;
    a::State playState_;
    std::function<void(File)> picked_,late_;
    std::atomic_uint writes_{};
    unsigned scans_{},pickers_{},step_{},ticks_{};
    // Join the synthetic executor before destroying counters/editor on exit.
    vg::desktop::timeline_project_executor::Serial worker_;
};
// For restricted CI with no X11/AppKit display. The regular JUCE window
// remains the default. Headless still mounts the same actual Components,
// tests their layout/accessibility actions and uses the real message queue.
class HeadlessPeer final:public ComponentPeer {
public:
    HeadlessPeer(Component& top,int flags):ComponentPeer(top,flags),bounds(top.getBounds()){}
    void* getNativeHandle() const override{return nullptr;}
    void setVisible(bool visible) override {shown=visible;}
    void setTitle(const String&) override {}
    void setBounds(const Rectangle<int>& next,bool full) override{bounds=next;fullScreen=full;}
    Rectangle<int> getBounds() const override{return bounds;}
    Point<float> localToGlobal(Point<float> p) override{return p+bounds.getPosition().toFloat();}
    Point<float> globalToLocal(Point<float> p) override{return p-bounds.getPosition().toFloat();}
    void setMinimised(bool hidden) override{minimised=hidden;}
    bool isMinimised() const override{return minimised;}
    bool isShowing() const override{return shown && !minimised;}
    void setFullScreen(bool full) override{fullScreen=full;}
    bool isFullScreen() const override{return fullScreen;}
    void setIcon(const Image&) override {}
    bool contains(Point<int> p,bool) const override{return bounds.withZeroOrigin().contains(p);}
    OptionalBorderSize getFrameSizeIfPresent() const override{return OptionalBorderSize(BorderSize<int>{});}
    BorderSize<int> getFrameSize() const override{return {};}
    bool setAlwaysOnTop(bool) override{return false;}
    void toFront(bool) override {}
    void toBehind(ComponentPeer*) override {}
    bool isFocused() const override{return false;}
    void grabFocus() override {}
    void repaint(const Rectangle<int>&) override {}
    void performAnyPendingRepaintsNow() override {}
    void setAlpha(float) override {}
    StringArray getAvailableRenderingEngines() override{return {"Software"};}
    void textInputRequired(Point<int>,TextInputTarget&) override {}
private:
    Rectangle<int> bounds;
    bool shown{true},minimised{},fullScreen{};
};
ComponentPeer* Test::createNewPeer(int flags,void*) {return new HeadlessPeer(*this,flags);}

class App final:public JUCEApplication {
    const String getApplicationName() override{return "Timeline Wet Save Mount Fixture";}
    const String getApplicationVersion() override{return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();
        const auto headless=args.size()==2 && args[0]=="--headless";
        expect(args.size()==1 || headless,"provide explicit private fixture directory (optional --headless)");
        const auto root=fs::canonical(args[headless?1:0].toStdString());
        expect(fs::is_empty(root),"fixture directory must be empty");
        if(headless) {
            detached=std::make_unique<Test>(root,true);
            detached->addToDesktop(0);detached->setVisible(true);
        } else {
            window=std::make_unique<DocumentWindow>("Synthetic Timeline Wet export",Colours::black,0);
            window->setContentOwned(new Test(root),true);window->centreWithSize(1010,690);window->setVisible(true);
        }
    } catch(const std::exception& ex) {
        std::fprintf(stderr,"timeline Wet mount startup: %s\n",ex.what());setApplicationReturnValue(1);quit();
    }
    void shutdown() override {window.reset();detached.reset();}
    std::unique_ptr<DocumentWindow> window;
    std::unique_ptr<Test> detached;
};
}
START_JUCE_APPLICATION(App)
