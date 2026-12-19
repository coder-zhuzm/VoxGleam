// SPDX-License-Identifier: MIT
// Separate opt-in JUCE GUI app, juce::juce_gui_basics only. No I/O or audio.
// Compile with VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_CLIP_CONTROLS=1.
#include "apps/desktop/timeline_clip_edit_controls.hpp"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
namespace e=voxgleam::desktop::timeline_clip_edit;
namespace t=voxgleam::timeline;
void expect(bool ok,const char* name){if(!ok)throw std::runtime_error(name);}
class Test final: public Component,private Timer {
public:
    Test():editor_(t::Editor::create(48000,std::array{t::Clip{9,stamps_[0],{10,20},30}},stamps_)),
           ui_({[this]{
               const auto clips=editor_->clips();
               return e::Snapshot{view_,48000,true,bool(editor_->undoDepth()),{clips.begin(),clips.end()},97};
           },[this](e::Intent intent,e::Controls::Completion done) {
               return MessageManager::callAsync([safe=SafePointer<Test>(this),intent,done=std::move(done)] {
                   if(!safe)return;
                   ++safe->calls_;
                   const auto result=e::applyChecked(intent,safe->view_,97,*safe->editor_,safe->stamps_);
                   if(result==t::Status::ok)safe->view_.revision=safe->editor_->revision();
                   done(result);
               });
           }}) {
        expect(bool(editor_),"test editor");
        addAndMakeVisible(ui_);setSize(510,e::Controls::preferredHeight);startTimer(25);
    }
    void resized() override {ui_.setBounds(getLocalBounds());}
private:
    template<class Child> Child& find(const char* name) {
        for(auto* c:ui_.getChildren())
            if(c->getComponentID()==name)if(auto* q=dynamic_cast<Child*>(c))return *q;
        throw std::runtime_error(name);
    }
    void press(const char* id) {
        auto& b=find<Button>(id);auto* a=b.getAccessibilityHandler();
        expect(b.isShowing() && b.isEnabled() && a && a->getActions().invoke(AccessibilityActionType::press),id);
    }
    void draft(const char* id,const char* value) {
        auto& field=find<TextEditor>(id);field.setText(value,false);
        // Exercise the exact binding without wall-clock dependency in the fixture.
        if(field.onTextChange)field.onTextChange();
    }
    void timerCallback() override try {
        expect(++ticks_<=200,"timeout");
        auto& picker=find<ComboBox>("timeline.edit.clip");
        auto& split=find<Button>("timeline.edit.split");
        auto& trim=find<Button>("timeline.edit.trim");
        auto& undo=find<Button>("timeline.edit.undo");
        switch(step_) {
            case 0:
                if(!ui_.isShowing())return;
                expect(!calls_ && !split.isEnabled() && !trim.isEnabled() && !undo.isEnabled(),"mount inert");
                expect(find<Label>("timeline.edit.units").getText().contains("48000"),"rate displayed");
                picker.setSelectedId(1,sendNotificationSync);
                draft("timeline.edit.split-frame","31.5");
                expect(!split.isEnabled(),"fractional frames refused by button");break;
            case 1:
                draft("timeline.edit.split-frame","35");
                expect(split.isEnabled(),"valid draft");
                ++view_.media; // projection not repainted yet; host must reject old intent
                press("timeline.edit.split");break;
            case 2:
                if(calls_==0)return;
                expect(calls_==1 && editor_->revision()==1 && !split.isEnabled() && picker.getSelectedId()==0,
                       "stale media refused and stale draft cleared");
                picker.setSelectedId(1,sendNotificationSync);
                draft("timeline.edit.split-frame","35");
                press("timeline.edit.split");break;
            case 3:
                if(calls_==1)return;
                expect(calls_==2 && editor_->clips().size()==2 && undo.isEnabled(),"split visible");
                picker.setSelectedId(2,sendNotificationSync);
                draft("timeline.edit.trim-begin","37");
                expect(trim.isEnabled(),"trim bound to selected right clip");
                press("timeline.edit.trim");break;
            case 4:
                if(calls_==2)return;
                expect(calls_==3 && editor_->clips()[1].timelineBegin==37,"retained timeline bounds");
                press("timeline.edit.undo");break;
            case 5:
                if(calls_==3)return;
                expect(calls_==4 && editor_->clips()[1].timelineBegin==35,"undo exact edit");
                ui_.retire();
                expect(!split.isEnabled() && !trim.isEnabled() && !undo.isEnabled() && !picker.isEnabled(),
                       "retired panel inert");
                std::puts("PASS mounted timeline clip controls: strict frames, stale scope, split, trim, undo and retire");
                stopTimer();JUCEApplicationBase::getInstance()->quit();return;
        }
        ++step_;
    } catch(const std::exception& error) {
        std::fprintf(stderr,"clip controls mount step %u: %s\n",step_,error.what());
        stopTimer();JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);JUCEApplicationBase::getInstance()->quit();
    }
    std::array<t::SourceStamp,1> stamps_{{{8,14,48000,0,30}}};
    e::View view_{{1},70,1,3};
    std::optional<t::Editor> editor_;
    e::Controls ui_;
    unsigned calls_{},ticks_{},step_{};
};
class App final:public JUCEApplication {
public:
    const String getApplicationName()override{return "VoxGleam synthetic clip controls";}
    const String getApplicationVersion()override{return "1";}
    void initialise(const String&)override{
        window_=std::make_unique<DocumentWindow>("Synthetic clip controls",Colours::black,0);
        window_->setContentOwned(new Test,true);window_->centreWithSize(510,180);window_->setVisible(true);
    }
    void shutdown()override{window_.reset();}
private:
    std::unique_ptr<DocumentWindow> window_;
};
}
START_JUCE_APPLICATION(App)
