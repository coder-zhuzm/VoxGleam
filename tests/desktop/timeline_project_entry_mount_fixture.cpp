// SPDX-License-Identifier: MIT
// Mounted JUCE entry with an isolated 0700 bootstrap root. No devices.
#include "apps/desktop/timeline_project_entry_dialog.hpp"
#include <cstdlib>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
namespace e=voxgleam::desktop::timeline_project_entry;
namespace b=e::boot;
namespace fs=std::filesystem;
void check(bool yes,const char* why) {if(!yes)throw std::runtime_error(why);}
template<class Widget>
Widget& child(Component& root,const char* id) {
    const std::function<Widget*(Component&)> find=[&](Component& c)->Widget* {
        if(c.getComponentID()==id)return dynamic_cast<Widget*>(&c);
        for(auto* n:c.getChildren())if(auto* got=find(*n))return got;
        return nullptr;
    };
    auto* got=find(root);check(got!=nullptr,id);return *got;
}
class Fixture final : public JUCEApplication,private Timer {
public:
    const String getApplicationName() override {return "VoxGleam synthetic timeline entry";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();check(args.size()==1,"pass empty 0700 scratch");
        root_=fs::canonical(args[0].toRawUTF8());
        check(fs::is_empty(root_),"scratch empty");
        fd_.reset(::open(root_.c_str(),b::detail::dirFlags));
        check(bool(fd_),"explicit fixture descriptor");
        host_=std::make_unique<DocumentWindow>("Isolated host",Colours::black,0);
        host_->centreWithSize(660,440);host_->setVisible(true);
        show();startTimer(25);
    } catch(const std::exception& err) {stop(err);}
    void shutdown() override {window_.reset();host_.reset();}
private:
    void show() {
        window_=std::make_unique<e::Window>(e::Window::Ports{
            [this] {return [this](std::function<void()> work) {
                check(!queued_,"one queued command");++dispatch_;queued_=std::move(work);return true;
            };},
            [this](b::Action action,std::stop_token token) {
                ++io_;
                return b::runAct(fd_.get(),action,token);
            },
            [this](const b::Project& p) {
                check(bool(p.catalog) && b::r::detail::nonzero(p.key),"only successful bootstrap yields authority");
                ++mounted_;
                auto panel=std::make_unique<Label>("picked","synthetic workspace, no audio");
                panel->setComponentID("timeline.entry.proof-panel");
                return e::Window::Page{std::move(panel),[this]{++retired_;}};
            }},Colours::black);
        window_->centreAroundComponent(host_.get(),660,440);window_->enterModalState(true);
    }
    bool can(const char* id) {
        auto& btn=child<Button>(*window_,id);return btn.isShowing() && btn.isEnabled();
    }
    bool press(const char* id) {
        if(!can(id))return false;
        auto& btn=child<Button>(*window_,id);
        auto* accessible=btn.getAccessibilityHandler();
        check(accessible && accessible->getActions().invoke(AccessibilityActionType::press),"press real JUCE button");
        return true;
    }
    bool note(const char* label){
        return child<Label>(*window_,"timeline.entry.status").getText().contains(String::fromUTF8(label));
    }
    void drain() {
        check(bool(queued_),"command deliberately queued");
        auto job=std::exchange(queued_,{});
        // Deterministic queue boundary for this synthetic fixture only.
        // Real candidate uses an isolated serial background executor.
        job();
    }
    void timerCallback() override try {
        check(++ticks_<340,"timed out waiting for JUCE buttons");
        const char* create="timeline.entry.create",*open="timeline.entry.open",*back="timeline.entry.back";
        switch(step_) {
        case 0:
            if(!window_->isShowing())return;
            check(!dispatch_ && !io_ && fs::is_empty(root_),"display no bootstrap I/O");
            if(!press(back))return;
            break;
        case 1:
            if(window_->isShowing())return;
            check(!dispatch_ && !io_ && !mounted_ && fs::is_empty(root_),"Back without action is inert");
            window_.reset();show();break;
        case 2: if(!press(create))return;
            break;
        case 3:
            if(!queued_)return;
            check(dispatch_==1 && !io_ && !can(create) && !can(open),"one explicit action pending; no I/O yet");
            if(!press(back))return;
            break;
        case 4:
            if(window_->isShowing())return;
            drain();
            check(!io_ && !mounted_ && fs::is_empty(root_),"Back retires queued Create before native I/O");
            window_.reset();show();break;
        case 5: if(!press(open))return;
            break;
        case 6: if(!queued_)return;drain();break;
        case 7:
            if(!note("未找到剪辑工作区"))return;
            check(io_==1 && !mounted_ && fs::is_empty(root_),"Open nonexistent does not provision");
            if(!press(create))return;
            break;
        case 8: if(!queued_)return;drain();break;
        case 9:
            if(!note("剪辑工作区已打开"))return;
            check(mounted_==1 && io_==2 && !can(create) && !can(open) &&
                  child<Label>(*window_,"timeline.entry.proof-panel").isShowing(),"mount only after exact ready");
            if(!press(back))return;
            break;
        case 10:
            if(window_->isShowing())return;
            check(retired_==1 && io_==2 && fs::exists(root_/b::detail::groupLeaf),"Back retires page without extra I/O");
            std::puts("PASS mounted timeline entry: inert entry/Back, cancelled pending Create, open-existing only, single ready mount and retirement.");
            stopTimer();quit();return;
        }
        ++step_;
    } catch(const std::exception& err) {stop(err);}
    void stop(const std::exception& err) {
        std::fprintf(stderr,"timeline entry fixture step %u: %s\n",step_,err.what());
        stopTimer();setApplicationReturnValue(1);quit();
    }
    fs::path root_;
    b::fd::Fd fd_;
    std::unique_ptr<DocumentWindow> host_;
    std::unique_ptr<e::Window> window_;
    std::function<void()> queued_;
    unsigned step_{},ticks_{},dispatch_{},io_{},mounted_{},retired_{};
};
}
START_JUCE_APPLICATION(Fixture)
