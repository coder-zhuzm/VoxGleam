// SPDX-License-Identifier: MIT
// Standalone JUCE synthetic GUI; no opened files, devices or audio modules.
// Build with VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS=1.
#include "apps/desktop/timeline_audition_controls.hpp"
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
using namespace juce;
namespace a=voxgleam::desktop::timeline_audition;
namespace w=a::wet;
namespace t=voxgleam::timeline;
using Op=a::Operation;
using Tr=a::TransportState;
constexpr t::Frame origin=(1ull<<54)+77;
void expect(bool yes,const char* why){if(!yes)throw std::runtime_error(why);}
class Test final:public Component,private Timer {
public:
    Test():editor_(t::Editor::create(48000,std::array{t::Clip{5,stamp_,{2,10},origin+2}},std::array{stamp_})) {
        expect(bool(editor_),"valid editor");
        ui_=std::make_unique<a::Controls>(a::Controls::Host{
            [this]{return projection_;},
            [this](a::Ticket ticket,a::Controls::Completion done){
                ++renders_;waiting_=Request{std::move(ticket),std::move(done)};return true;
            },
            [this](a::Ticket ticket,w::Preview result){
                expect(!ticket.stop.stop_requested() && result.authority.current(observation()),"current worker authority");
                expect(result.rendered.startFrame==origin&&result.rendered.frames==12,"absolute source origin");
                expect(result.rendered.wav.size()==44+12*6&&result.rendered.wav[46]==0&&
                       static_cast<unsigned char>(result.rendered.wav[44+6*2+2])==0x20u,"gap and Wet PCM retained");
                ++stages_;staged_=std::move(ticket);return true;
            },
            [this](a::Command cmd){
                expect(projection_.transport && projection_.transport->ticket==cmd.ticket &&
                       cmd.gesture>gesture_ && cmd.ticket.request &&
                       !cmd.ticket.stop.stop_requested() && cmd.ticket.window==projection_.window &&
                       cmd.observedPlayhead==projection_.playhead,"gesture is current and reads shared frame");
                gesture_=cmd.gesture;
                switch(cmd.operation) {
                    case Op::seekBegin:
                        expect(projection_.transport->state==Tr::ready,"seek without playing");
                        ++seeks_;projection_.playhead=cmd.ticket.window.extent.begin;break;
                    case Op::play:
                        expect(projection_.transport->state==Tr::ready && projection_.playhead>=cmd.ticket.window.extent.begin &&
                               projection_.playhead<cmd.ticket.window.extent.end,"play authorized by exact current frame");
                        ++plays_;projection_.transport->state=Tr::playing;break;
                    case Op::pause:
                        expect(projection_.transport->state==Tr::playing,"pause active transport");
                        ++pauses_;projection_.transport->state=Tr::ready;break;
                }
                return true;
            },
            [this](a::Ticket ticket){
                if(!ticket.stop.stop_requested())discardedLive_=true;
                ++discards_;
                if(projection_.transport && projection_.transport->ticket==ticket)projection_.transport.reset();
                if(staged_==ticket)staged_.reset();
            }
        });
        addAndMakeVisible(*ui_);setSize(480,a::Controls::preferredHeight);startTimer(20);
    }
    ~Test() override {ui_.reset();}
    void resized() override {if(ui_)ui_->setBounds(getLocalBounds());}
private:
    struct Request {a::Ticket ticket;a::Controls::Completion done;};
    [[nodiscard]] w::Observation observation() const {
        return {projection_.window,&*editor_,{{{stamp_,88},[](auto,auto l,auto r,auto) {
            std::ranges::fill(l,.25f);std::ranges::fill(r,-.25f);return l.size();
        }}}};
    }
    void publishWorker(bool alreadyRendering=false) {
        expect(bool(waiting_),"launch came from explicit action");
        auto work=std::exchange(waiting_,{});
        // This fixture joins only a tiny synthetic worker. The actual
        // control never waits for a worker on a message callback.
        auto obs=observation();
        std::jthread producer([job=std::move(*work),obs=std::move(obs),alreadyRendering]() mutable {
            auto preview=w::preview(job.ticket.window,[&]{return obs;},alreadyRendering?std::stop_token{}:job.ticket.stop);
            job.done(std::move(preview));
        });
        producer.join();
    }
    template<class T> T& find(const char* id) {
        for(auto* child:ui_->getChildren())
            if(child->getComponentID()==id) if(auto* typed=dynamic_cast<T*>(child))return *typed;
        throw std::runtime_error(id);
    }
    bool enabled(const char* id){return find<Button>(id).isEnabled();}
    void press(const char* id) {
        auto& b=find<Button>(id);
        auto* h=b.getAccessibilityHandler();
        expect(b.isShowing()&&b.isEnabled()&&h&&h->getActions().invoke(AccessibilityActionType::press),id);
    }
    void timerCallback() override try {
        expect(++ticks_<=300,"synthetic loop timeout");
        static constexpr auto prepare="timeline.audition.prepare",begin="timeline.audition.begin",
                              play="timeline.audition.play",pause="timeline.audition.pause",cancel="timeline.audition.cancel";
        switch(step_) {
            case 0:
                if(!ui_->isShowing())return;
                expect(!renders_&&!stages_&&!plays_&&!seeks_&&!pauses_&&enabled(prepare)&&!enabled(play),"mount is inert");
                press(prepare);break;
            case 1:
                if(!waiting_)return;
                expect(renders_==1&&enabled(cancel)&&!enabled(prepare)&&!enabled(play),"render waits for worker");
                publishWorker();break;
            case 2:
                if(stages_==0)return;
                expect(stages_==1&&!plays_&&!seeks_&&projection_.playhead==origin-1&&!enabled(begin),"staging is silent; disabled without receipt");
                projection_.transport=a::Transport{*staged_,Tr::ready};ui_->refresh();
                expect(!enabled(play)&&enabled(begin),"outside selection disable Play; enable explicit positioning");
                press(begin);break;
            case 3:
                if(!seeks_)return;
                expect(seeks_==1&&!plays_&&projection_.playhead==origin&&enabled(play),"seek exactly on shared timeline, still silent");
                // A move not yet painted cannot hijack the already-visible Play intent.
                projection_.playhead=origin+3;press(play);break;
            case 4:
                if(!find<Label>("timeline.audition.frames").getText().contains(String(juce::uint64(origin+3))))return;
                expect(!plays_&&enabled(play),"stale Play gesture cannot bind an unpainted frame");
                press(play);break;
            case 5:
                if(!plays_)return;
                expect(plays_==1&&projection_.playhead==origin+3&&enabled(pause)&&!enabled(play),"playing from the same painted frame");
                projection_.playhead=origin+7;ui_->refresh();press(pause);break;
            case 6:
                if(!pauses_)return;
                expect(pauses_==1&&projection_.playhead==origin+7&&enabled(play),"pause does not rewind");
                ++projection_.window.editor.media;ui_->refresh();
                expect(discards_==1&&!projection_.transport&&!enabled(play)&&enabled(prepare),"fresh media invalidates projected transport");
                press(prepare);break;
            case 7:
                if(!waiting_)return;
                press(cancel);break;
            case 8:
                if(discards_<2)return;
                expect(waiting_&&waiting_->ticket.stop.stop_requested(),"Cancel signals the worker");
                publishWorker(true);
                expect(!enabled(play)&&enabled(prepare),"stale response not staged");
                press(prepare);break;
            case 9: {
                if(!waiting_)return;
                const auto t=waiting_->ticket;
                setVisible(false); // hide the ancestor, not the actual panel
                expect(t.stop.stop_requested()&&discards_==3,"hidden view retires active work");
                publishWorker(true);setVisible(true);break;
            }
            case 10:
                expect(renders_==3&&stages_==1&&plays_==1&&enabled(prepare),"show does not rerender/resume");
                press(prepare);break;
            case 11:
                if(!waiting_)return;
                publishWorker(); // valid result already queued to GUI
                ui_.reset();    // dispose BEFORE queued result is delivered
                break;
            case 12:
                expect(discards_==4&&!discardedLive_&&stages_==1&&plays_==1&&renders_==4,
                       "late posted completion after destruction cannot stage or play");
                std::puts("PASS mounted selected-window audition: shared playhead, silent staging, explicit transport, cancel/hide/dispose");
                stopTimer();JUCEApplicationBase::getInstance()->quit();return;
        }
        ++step_;
    } catch(const std::exception& ex) {
        std::fprintf(stderr,"selected-window mount step %u: %s\n",step_,ex.what());
        stopTimer();JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);JUCEApplicationBase::getInstance()->quit();
    }
    const t::SourceStamp stamp_{7,19,48000,51,33};
    std::optional<t::Editor> editor_;
    a::Snapshot projection_{{{{5},15,1,8},20,12,{origin,origin+12}},48000,origin-1,{}};
    std::optional<Request> waiting_;
    std::optional<a::Ticket> staged_;
    std::unique_ptr<a::Controls> ui_;
    unsigned ticks_{},step_{},renders_{},stages_{},seeks_{},plays_{},pauses_{},discards_{};
    w::Id gesture_{};
    bool discardedLive_{};
};
class App final:public JUCEApplication {
    const String getApplicationName()override{return "VoxGleam Synthetic Window Audition";}
    const String getApplicationVersion()override{return "1";}
    void initialise(const String&)override {
        w_=std::make_unique<DocumentWindow>("Synthetic, no devices",Colours::black,0);
        w_->setContentOwned(new Test,true);w_->centreWithSize(480,a::Controls::preferredHeight+24);w_->setVisible(true);
    }
    void shutdown()override {w_.reset();}
    std::unique_ptr<DocumentWindow> w_;
};
}
START_JUCE_APPLICATION(App)
