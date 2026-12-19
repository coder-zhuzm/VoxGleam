// SPDX-License-Identifier: MIT
// Mounted linked recorder project UI with synthetic local state and no audio.
#include "apps/desktop/mac_capture_project_row.hpp"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
namespace p=voxgleam::desktop::mac_capture_project_selection;
namespace b=p::boot;
namespace fs=std::filesystem;
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
template<class T> T* find(Component& root,const char* id){
    if(root.getComponentID()==id)return dynamic_cast<T*>(&root);
    for(auto* c:root.getChildren())if(auto* x=find<T>(*c,id))return x;
    return nullptr;
}
b::r::Key tag(unsigned n){b::r::Key k{};k[0]=static_cast<std::uint8_t>(n);return k;}
class App final : public JUCEApplication,private Timer {
public:
    const String getApplicationName() override{return "Synthetic recording project confirmation";}
    const String getApplicationVersion() override{return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();check(args.size()==1,"fresh 0700 scratch path");
        const auto root=fs::canonical(args[0].toRawUTF8());
        check(fs::is_empty(root),"empty scratch only");
        root_.reset(::open(root.c_str(),b::detail::dirFlags));
        check(b::runAct(root_.get(),b::Action::createNew).status==b::Status::ready,"separate simulated editor creates workspace");
        window_=std::make_unique<DocumentWindow>("Synthetic linked recorder",Colours::black,0);
        row_=new p::Row;
        row_->mayChange=[this]{return mayChange_;};
        row_->openExisting=[this](std::stop_token stop){
            ++opens_;return b::runAct(root_.get(),b::Action::openExisting,stop);
        };
        window_->setContentOwned(row_,false);
        window_->centreWithSize(700,160);window_->setVisible(true);
        check(row_->enter(),"new linked capture visit");startTimer(25);
    } catch(const std::exception& error){fail(error);}
    void shutdown() override {window_.reset();}
private:
    bool press(const char* id){
        auto* button=find<Button>(*row_,id);
        if(!button || !button->isShowing() || !button->isEnabled() || Component::getCurrentlyModalComponent())return false;
        auto* a=button->getAccessibilityHandler();
        check(a && a->getActions().invoke(AccessibilityActionType::press),"invoke real accessible project button");
        return true;
    }
    bool confirm(bool yes){
        auto* dialog=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());
        if(!dialog || dialog->getComponentID()!="raw.project.confirm")return false;
        auto* button=dialog->getButton(String::fromUTF8(yes?"确认关联":"不关联"));
        check(button && button->isEnabled() && !row_->authorized(),"approval not implied by read/visible prompt");
        button->triggerClick();return true;
    }
    std::optional<p::link::Context> fakeRecord(unsigned intent){
        return row_->fixtureRecord(intent,tag(50),[&]{return std::optional{tag(intent+60)};});
    }
    void timerCallback() override try {
        check(++ticks_<400,"waiting for JUCE asynchronous project confirmation");
        switch(step_) {
        case 0:
            check(!opens_ && !row_->authorized() && !fakeRecord(1),"mount starts neither open nor Record");
            if(!press("raw.project.select"))return;
            break;
        case 1:
            if(!confirm(false))return;
            check(!fakeRecord(1),"before explicit confirmation no proof");
            break;
        case 2:
            if(!press("raw.project.select"))return;
            check(!row_->authorized(),"cancelled association still not selected");
            break;
        case 3:if(!confirm(true))return;break;
        case 4:
            if(!row_->authorized())return;
            check(opens_==2,"each separate approval read the same workspace only once");
            first_=fakeRecord(1);
            check(first_ && first_->current() && !fakeRecord(1),"one provider result per actual estimated Record intent");
            mayChange_=false;row_->refresh();
            check(!press("raw.project.clear") && first_->current(),"cannot switch project during exact capture ownership");
            mayChange_=true;row_->refresh();
            break;
        case 5:
            if(!press("raw.project.clear"))return;
            break;
        case 6:
            if(row_->authorized())return;
            check(first_ && !first_->current() && !fakeRecord(2),"clearing retires context retained by backend");
            row_->leave();
            check(opens_==2,"Back performs no additional open or enrollment");
            std::puts("PASS mounted linked recorder confirmation: inert until selected, read-only open, cancel/review/approve, one-shot context and revocation.");
            stopTimer();quit();return;
        }
        ++step_;
    }catch(const std::exception& error){fail(error);}
    void fail(const std::exception& e){
        std::fprintf(stderr,"linked recorder project fixture step %u: %s\n",step_,e.what());stopTimer();setApplicationReturnValue(1);quit();
    }
    b::fd::Fd root_;
    std::unique_ptr<DocumentWindow> window_;
    p::Row* row_{};
    std::optional<p::link::Context> first_;
    std::atomic<unsigned> opens_{};
    unsigned step_{},ticks_{};
    bool mayChange_=true;
};
}
START_JUCE_APPLICATION(App)
