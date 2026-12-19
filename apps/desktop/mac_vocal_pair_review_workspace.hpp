#pragma once
#include "apps/desktop/completed_vocal_pair_review.hpp"
#include "apps/desktop/completed_vocal_pair_snapshot.hpp"
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
#include "apps/desktop/mac_vocal_pair_export_dialog.hpp"
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
#include "apps/desktop/mac_whole_wet_export_dialog.hpp"
#endif
#include "core/playback/mac_paired_output.hpp"
#include "core/recording/mac_capture_bridge.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>
#include <functional>
#include <thread>

namespace desktop::mac_vocal_pair_review {
namespace readback=voxgleam::desktop::completed_vocal;
namespace review=readback::review;
namespace native=voxgleam::playback::mac_pair_output;
using Bridge=voxgleam::recording::mac_capture::Bridge;
inline juce::String t(const char* value) {return juce::String::fromUTF8(value);}

// The native owner (or real fixture owner with a synthetic backend) owns
// registration, samples and the shared Workbench grant through drain.
class OutputPort {
public:
    virtual ~OutputPort()=default;
    virtual std::vector<native::Row> refresh(bool)=0;
    virtual bool choose(native::Selection,bool) noexcept=0;
    virtual native::PlayResult play(native::Selection,const readback::Ticket&,std::shared_ptr<const readback::Pair>,
        readback::Lane,std::uint64_t,std::shared_ptr<const native::ExclusiveLease>,bool) noexcept=0;
    virtual bool chooseLane(const readback::Ticket&,readback::Lane,bool) noexcept=0;
    virtual bool stop() noexcept=0;
    virtual bool service(const readback::Ticket&) noexcept=0;
    virtual bool open() const noexcept=0;
    virtual bool playing() const noexcept=0;
    virtual std::uint64_t position() const noexcept=0;
};
template<class Owner> class Output final : public OutputPort {
public:
    std::vector<native::Row> refresh(bool pressed) override {return owner_.refresh(pressed);}
    bool choose(native::Selection pick,bool pressed) noexcept override {return owner_.choose(pick,pressed);}
    native::PlayResult play(native::Selection pick,const readback::Ticket& take,std::shared_ptr<const readback::Pair> pair,
        readback::Lane lane,std::uint64_t frame,std::shared_ptr<const native::ExclusiveLease> grant,bool pressed) noexcept override {
        return owner_.play(pick,take,std::move(pair),lane,frame,std::move(grant),pressed);
    }
    bool chooseLane(const readback::Ticket& take,readback::Lane lane,bool explicitPress) noexcept override {
        return owner_.chooseLane(take,lane,explicitPress);
    }
    bool stop() noexcept override {return owner_.stop();}
    bool service(const readback::Ticket& take) noexcept override {return owner_.service(take);}
    bool open() const noexcept override {return owner_.open();}
    bool playing() const noexcept override {return owner_.playing();}
    std::uint64_t position() const noexcept override {return owner_.position();}
private: Owner owner_;
};

// Snapshot a versioned command at press; dispatch the same command at
// release. No native action through a JUCE deferred, unversioned trigger.
template<class Gesture> class ScopedButton final : public juce::TextButton {
public:
    std::function<std::optional<Gesture>()> prepare;
    std::function<void(const Gesture&)> invoke;
    void mouseDown(const juce::MouseEvent& e) override {mouse_=pin();juce::TextButton::mouseDown(e);}
    void mouseUp(const juce::MouseEvent& e) override {
        auto self=juce::Component::SafePointer<ScopedButton>(this);
        juce::TextButton::mouseUp(e);
        if(self) self->mouse_.reset();
    }
    bool keyPressed(const juce::KeyPress& key) override {
        if(!key.isKeyCode(juce::KeyPress::returnKey) && !key.isKeyCode(juce::KeyPress::spaceKey)) return false;
        if(!key_) {code_=key.getKeyCode();key_=pin();}
        return true;
    }
    bool keyStateChanged(bool down) override {
        if(down || !key_ || juce::KeyPress::isKeyCurrentlyDown(code_)) return false;
        submit(std::exchange(key_,std::nullopt));return true;
    }
    void focusLost(FocusChangeType cause) override {key_.reset();juce::TextButton::focusLost(cause);}
    void visibilityChanged() override {if(!isShowing()) {key_.reset();mouse_.reset();}}
private:
    [[nodiscard]] std::optional<Gesture> pin() const {return isShowing() && isEnabled() && prepare?prepare():std::nullopt;}
    void clicked() override {submit(std::exchange(mouse_,std::nullopt));}
    void submit(std::optional<Gesture> gesture) {
        if(isShowing() && isEnabled() && gesture && invoke) {auto call=invoke;call(*gesture);}
    }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override {
        const auto self=juce::Component::SafePointer<ScopedButton>(this);
        juce::AccessibilityActions a;
        a.addAction(juce::AccessibilityActionType::press,[self]{if(self) self->submit(self->pin());});
        return std::make_unique<juce::AccessibilityHandler>(*this,juce::AccessibilityRole::button,std::move(a));
    }
    std::optional<Gesture> mouse_,key_;
    int code_{};
};

using Button=ScopedButton<review::Controller::Gesture>;

class Workspace final : public juce::Component {
public:
#if defined(VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE) && VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE
    // Synthetic fixture only; production always shows the exact popup rows.
    inline static std::function<void(std::size_t,std::function<void(int)>)> fixturePicker;
#endif
    using Eligible=std::function<bool()>;
    using Acquire=std::function<std::shared_ptr<const native::ExclusiveLease>(const readback::Ticket&,native::Selection)>;
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
    using AcquireWhole=mac_whole_wet_export::Dialog::Acquire;
#endif
    Workspace(std::shared_ptr<Bridge> bridge,std::unique_ptr<OutputPort> output,Eligible eligible,Acquire acquire
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
              ,mac_vocal_pair_export::Dialog::Acquire acquireExport={}
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
              ,AcquireWhole acquireWhole={}
#endif
              )
        : owner_(nextOwner()), logic_(owner_), bridge_(std::move(bridge)), output_(std::move(output)),
          eligible_(std::move(eligible)),acquire_(std::move(acquire)) {
        setComponentID("raw.pair-review");
        setTitle(t("录后干湿轨回听"));
        auto add=[this](Button& button,const char* id,const char* text,review::Action action) {
            addAndMakeVisible(button);button.setComponentID(id);button.setButtonText(t(text));
            button.prepare=[this,action]{return logic_.press(action,facts());};
            button.invoke=[this](const auto& gesture){if(auto command=logic_.release(gesture,facts(),true)) act(*command);};
        };
        using enum review::Action;
        add(load_,"raw.review.load","载入回听",load);
        add(raw_,"raw.review.raw","干声",raw); add(wet_,"raw.review.wet","湿声",wet);
        add(devices_,"raw.review.output","选择输出",chooseOutput);
        add(play_,"raw.review.play","播放",play); add(stop_,"raw.review.stop","停止",stop);
        for(auto* label:{&source_,&route_,&cursor_}) {addAndMakeVisible(*label);label->setMinimumHorizontalScale(.75f);}
        source_.setComponentID("raw.review.source-status"); route_.setComponentID("raw.review.output-status");
        addAndMakeVisible(position_);position_.setComponentID("raw.review.position");
        position_.setSliderStyle(juce::Slider::LinearHorizontal);position_.setTextBoxStyle(juce::Slider::NoTextBox,false,0,0);
        position_.setTitle(t("干声和湿声共用的播放位置"));
        position_.onDragStart=[this]{seek_=logic_.press(seek,facts());};
        position_.onDragEnd=[this]{
            if(auto gesture=std::exchange(seek_,std::nullopt))
                if(auto command=logic_.release(*gesture,facts(),true,std::uint64_t(position_.getValue()))) act(*command);
            refresh();
        };
        position_.onValueChange=[this]{
            if (position_.isMouseButtonDown() || seek_ || exportEngaged() || !position_.hasKeyboardFocus(false)) return;
            const auto frame=std::uint64_t(position_.getValue());
            const auto f=facts();
            if(auto g=logic_.press(seek,f,frame)) if(auto c=logic_.release(*g,f,true)) act(*c);
        };
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
        if(acquireExport) {
            export_=std::make_unique<mac_vocal_pair_export::Dialog>(*this,[this]() -> std::optional<mac_vocal_pair_export::Source> {
                if(!loaded_ || !claims(loadedTicket_) || hasOutput() || choosing_) return {};
                return mac_vocal_pair_export::Source{loadedTicket_,loaded_};
            },std::move(acquireExport)
#if defined(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW
            ,[this](const auto& take,auto physical) {
                return backingOrigin_ && backingScope_ && loaded_ && loadedTicket_==take && claims(take) &&
                    !hasOutput() && bridge_->backingObjectIsDistinct(*backingOrigin_,*backingScope_,
                                                                     physical.volume,physical.inode);
            }
#endif
            );
            export_->changed=[this]{refresh();};
            addAndMakeVisible(exportButton_);exportButton_.setComponentID("raw.review.export");
#if defined(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW
            exportButton_.setButtonText(t("另存人声／混音…"));
#else
            exportButton_.setButtonText(t("另存湿声片段…"));
#endif
            exportButton_.prepare=[this]() -> std::optional<readback::Ticket> {
                if(!readyToExport()) return {};
                return loadedTicket_;
            };
            exportButton_.invoke=[this](const auto& pressed){
                if(!readyToExport()) return;
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
                if(whole_) whole_->clear();
#endif
                export_->begin(pressed);
            };
        }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(acquireWhole && bridge_) {
            whole_=std::make_unique<mac_whole_wet_export::Dialog>(*bridge_,owner_,
                [this]{return wholeSource();},std::move(acquireWhole));
            whole_->changed=[this]{refresh();};
            addAndMakeVisible(wholeButton_);wholeButton_.setComponentID("raw.review.export-whole");
            wholeButton_.setButtonText(t("另存整轨湿声…"));
            wholeButton_.setTooltip(t("直接另存本次录音的完整湿声为新 WAV。不加伴奏、不改原轨，不必载入回听。"));
            wholeButton_.prepare=[this]{return exportEngaged()?std::nullopt:wholeSource();};
            wholeButton_.invoke=[this](const auto& pressed){
                if(exportEngaged()) return;
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
                if(export_) export_->clear();
#endif
                whole_->begin(pressed);
            };
        }
#endif
    }
    void revokeWhole() noexcept {
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(whole_) whole_->dismiss();
#endif
    }
    void visibilityChanged() override {
        if(isShowing()) return;
        revokeWhole();
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(whole_) whole_->clear();
#endif
    }
    ~Workspace() override {
        revokeWhole();
        worker_.request_stop(); // the worker knows only the immutable claim and its stop token
        // Output::~Output consumes close or quarantines the entire exact
        // route including the shared Authority token. No UI callback after us.
    }
    [[nodiscard]] bool exportBusy() const noexcept {
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(whole_ && whole_->busy()) return true;
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
        return export_ && export_->busy();
#else
        return false;
#endif
    }
    [[nodiscard]] bool exportEngaged() const noexcept {
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(whole_ && whole_->engaged()) return true;
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
        return export_ && export_->engaged();
#else
        return false;
#endif
    }
    [[nodiscard]] bool hasOutput() const noexcept {return output_ && output_->open();}
    [[nodiscard]] bool waitingForRetry() const noexcept {return quarantined_ && hasOutput();}
    [[nodiscard]] bool shouldShow() const {
        if(hasOutput() || exportBusy()) return true;
        if(!accept_) return false;
        const auto v=bridge_->view();
        return !v.publishedVocalPair.empty() && v.stage==BridgeStage::saved;
    }
    void enter() {accept_=true;refresh();}
    void depart() {
        if(!accept_ || exportBusy()) return; // wait for the approved write before leaving
        revokeWhole();
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(whole_) whole_->clear();
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
        if(export_) export_->dismiss();
#endif
        accept_=false; seek_.reset(); ++chooserSerial_;
        if(choosing_) {choosing_=false;juce::PopupMenu::dismissAllActiveMenus();}
        pick_.reset();pickFailed_=false;
        worker_.request_stop(); loaded_.reset(); pending_={}; loadedTicket_={};
        if(hasOutput() && !quarantined_) close(true);
        refresh();
    }
    void tick() {
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(whole_) whole_->tick();
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
        if(export_) export_->tick();
#endif
        const auto s=summary();
        const auto current=s?ticket(*s):readback::Ticket{};
        if(pending_.valid() && pending_!=current) {worker_.request_stop();pending_={};}
        if(loaded_ && loadedTicket_!=current && !exportBusy()) {
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
            if(export_) {export_->dismiss();export_->clear();}
#endif
            loaded_.reset();loadedTicket_={};
#if defined(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW
            backingOrigin_.reset();backingScope_.reset();
#endif
        }
        if(hasOutput() && !quarantined_) {
            const auto same=current==bound_.take && canRemainMounted();
            if(!output_->service(same?current:readback::Ticket{})) {quarantined_=true;resetPick();}
            else if(!hasOutput()) {
                frame_=same?output_->position():0;
                resetPick(); // EOF vs stale route is not distinguished by native service
                bound_={};
            }
        }
        refresh();
    }
    void resized() override {
        auto r=getLocalBounds().reduced(8,2);
        auto top=r.removeFromTop(26);
        load_.setBounds(top.removeFromRight(105).reduced(1));
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
        if(export_) exportButton_.setBounds(top.removeFromRight(135).reduced(1));
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(whole_) wholeButton_.setBounds(top.removeFromRight(126).reduced(1));
#endif
        source_.setBounds(top);
        auto row=r.removeFromTop(31);
        raw_.setBounds(row.removeFromLeft(52).reduced(1));wet_.setBounds(row.removeFromLeft(52).reduced(1));
        stop_.setBounds(row.removeFromRight(105).reduced(1));play_.setBounds(row.removeFromRight(61).reduced(1));
        devices_.setBounds(row.removeFromRight(140).reduced(1));
        cursor_.setBounds(row.removeFromRight(104));position_.setBounds(row.reduced(4,1));
        route_.setBounds(r.removeFromTop(27));
    }
private:
    using BridgeStage=voxgleam::recording::capture_workflow::Stage;
    static std::uint64_t nextOwner() noexcept {
        static std::atomic<std::uint64_t> serial{};
        auto last=serial.load();
        while(last!=std::numeric_limits<std::uint64_t>::max()) if(serial.compare_exchange_weak(last,last+1)) return last+1;
        return 0;
    }
    [[nodiscard]] bool canRemainMounted() const noexcept try {return accept_ && isShowing() && eligible_ && eligible_();}
    catch(...) {return false;}
    [[nodiscard]] std::optional<Bridge::VocalPairSummary> summary() const {
        return canRemainMounted()?bridge_->savedVocalPairSummary(bridge_->view().version):std::nullopt;
    }
    [[nodiscard]] readback::Ticket ticket(const Bridge::VocalPairSummary& s) const noexcept {
        return {owner_,s.intent,s.lease,s.savedVersion};
    }
    [[nodiscard]] review::Facts facts() const {
        review::Facts f;
        f.visible=isShowing() && (accept_ || hasOutput());
        if(!f.visible) return f;
        const auto v=bridge_->view();
        if(const auto s=summary()) {
            f.take=ticket(*s);f.rate=s->rate;f.frames=s->frames;
            f.evidence=loaded_ && loadedTicket_==f.take?review::Source::verified:
                       pending_==f.take?review::Source::loading:
                       bridge_->savedVocalPairAvailable(v.version)?review::Source::offered:review::Source::unavailable;
        } else if(v.stage==BridgeStage::saved || hasOutput()) f.evidence=review::Source::stale;
        else if(v.stage==BridgeStage::stopping) f.evidence=review::Source::pending;
        f.route=!output_?review::Route::notAttached:pick_?review::Route::offered:
                pickFailed_?review::Route::stale:review::Route::unselected;
        if(pick_) f.explicitOutput=endpoint(*pick_);
        f.mayAcquireOutput=canRemainMounted() && !hasOutput() && !choosing_ && !exportEngaged();
        f.playback=bound_;
        if(hasOutput()) f.playback.state=quarantined_?review::Motion::quarantined:
                          output_->playing()?review::Motion::playing:review::Motion::opening;
        f.frame=hasOutput()?output_->position():frame_;
        f.lane=lane_;
        return f;
    }
    static review::Endpoint endpoint(const native::Row& r) noexcept {return {r.id.catalog,r.id.object,r.rate,2};}
    static native::Selection outputId(review::Endpoint r) noexcept {return {r.catalog,std::uint32_t(r.object)};}
    void resetPick() {pick_.reset();pickFailed_=true;}
    void close(bool invalidate) noexcept {
        if(!hasOutput()) return;
        const bool stopped=output_->stop();
        quarantined_=!stopped || hasOutput();
        if(invalidate || quarantined_) resetPick();
        if(!quarantined_) {frame_=invalidate?0:output_->position();bound_={};}
    }
    [[nodiscard]] bool claims(const readback::Ticket& t) const {
        const auto s=summary();return s && ticket(*s)==t;
    }
    void act(const review::Intent& c) {
        if(exportEngaged()) return;
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(whole_) whole_->clear();
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
        if(export_) export_->clear();
#endif
        using enum review::Action;
        if(c.action==stop) {
            if(hasOutput() && bound_.lease==c.playbackLease && bound_.take==c.take && bound_.output==c.output)
                close(!claims(c.take));
        } else if(claims(c.take)) {
            switch(c.action) {
                case load: queueLoad(c.take); break;
                case chooseOutput: outputMenu(c.take); break;
                case play: playPair(c); break;
                case raw: case wet:
                    if(!hasOutput() || (c.playbackLease==bound_.lease && output_->chooseLane(c.take,c.lane,true))) lane_=c.lane;
                    break;
                case seek: if(!hasOutput() && c.frame) frame_=*c.frame;break;
                default: break; // no native Pause or live seek in this preview
            }
        }
        refresh();
    }
    void queueLoad(const readback::Ticket& requested) {
        if(hasOutput() || pending_.valid() || !claims(requested)) return;
#if defined(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW
        const auto scope=summary();
        if(!scope || ticket(*scope)!=requested) return;
        auto claim=bridge_->takeSavedVocalPairForBackingReview(*scope,true);
        if(!claim) return;
#else
        auto claim=bridge_->takeSavedVocalPair(requested.savedVersion,true);
        if(!claim || claim->intent!=requested.intent || claim->take.lease!=requested.lease ||
           claim->savedVersion!=requested.savedVersion || !claim->evidence) return;
#endif
        if(worker_.joinable()) worker_.join();
        pending_=requested;lane_=readback::Lane::rawInput;frame_=0;
        pick_.reset();pickFailed_=false;
        try {
            worker_=std::jthread([safe=SafePointer<Workspace>(this),claim=std::move(*claim),requested
#if defined(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW
                                  ,approved=*scope
#endif
                                  ](std::stop_token stop) mutable {
#if defined(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW
                auto native=std::move(claim).load(approved,stop);
                std::optional<readback::Pair> prepared;
                std::shared_ptr<const Bridge::BackingReviewOrigin> origin;
                if(native && !stop.stop_requested()) {
                    prepared=readback::Pair::prepare(requested,{requested,readback::raw::Drain::closedAndDrained,
                        native->take,approved.rate,native->rawPcmSha,native->wetPcmSha},
                        std::move(native->audio.rawWav),std::move(native->audio.wetWav),stop);
                    if(prepared) try {origin=std::make_shared<const Bridge::BackingReviewOrigin>(std::move(native->origin));}
                    catch(...) {prepared.reset();}
                }
#else
                auto prepared=readback::preparePinnedPair(requested,requested,claim.take,*claim.evidence,stop);
#endif
                std::shared_ptr<const readback::Pair> result;
                if(prepared && !stop.stop_requested()) {
                    try {result=std::make_shared<const readback::Pair>(std::move(*prepared));} catch(...) {}
                }
                juce::MessageManager::callAsync([safe,requested,stop,result=std::move(result)
#if defined(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW
                                                ,approved,origin=std::move(origin)
#endif
                                                ]() mutable {
                    if(!safe || safe->pending_!=requested) return;
                    safe->pending_={};
                    if(!stop.stop_requested() && result && safe->claims(requested) && result->timeline(requested)) {
#if defined(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW
                        if(!origin || safe->summary()!=approved) {safe->refresh();return;}
                        safe->backingOrigin_=std::move(origin);safe->backingScope_=approved;
#endif
                        safe->loaded_=std::move(result);safe->loadedTicket_=requested;
                    }
                    safe->refresh();
                });
            });
        } catch(...) {pending_={};}
    }
    void outputMenu(const readback::Ticket& requested) {
        if(!output_ || hasOutput() || choosing_ || !claims(requested)) return;
        auto rows=output_->refresh(true);
        pick_.reset();pickFailed_=rows.empty();
        if(rows.empty()) return;
        choosing_=true;const auto serial=++chooserSerial_;
        juce::PopupMenu menu;
        for (std::size_t i=0;i<rows.size() && i<std::size_t(std::numeric_limits<int>::max());++i) {
            auto name=juce::String::fromUTF8(rows[i].name.c_str());
            menu.addItem(int(i+1),name+" / "+juce::String(rows[i].rate)+" Hz");
        }
        const auto rowCount=rows.size();
        auto complete=[safe=SafePointer<Workspace>(this),serial,requested,rows=std::move(rows)](int selected) {
                if(!safe || safe->chooserSerial_!=serial) return;
                safe->choosing_=false;
                if(selected>0 && std::size_t(selected)<=rows.size() && safe->claims(requested) && !safe->hasOutput()) {
                    auto& exact=rows[std::size_t(selected-1)];
                    if(safe->output_->choose(exact.id,true)) safe->pick_=std::move(exact);
                    else safe->pickFailed_=true;
                }
                safe->refresh();
            };
#if defined(VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE) && VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE
        if(fixturePicker) {fixturePicker(rowCount,std::move(complete));return;}
#else
        (void)rowCount;
#endif
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&devices_),std::move(complete));
    }
    void playPair(const review::Intent& c) {
        if(!output_ || !loaded_ || loadedTicket_!=c.take || !pick_ || endpoint(*pick_)!=c.output ||
           hasOutput() || !c.frame || !acquire_ || playbackSerial_==std::numeric_limits<std::uint64_t>::max()) return;
        auto grant=acquire_(c.take,pick_->id);
        if(!grant) return;
        const auto result=output_->play(pick_->id,c.take,loaded_,c.lane,*c.frame,std::move(grant),true);
        if(hasOutput()) {
            bound_={review::Motion::opening,c.take,c.output,++playbackSerial_,false,false};
            quarantined_=result!=native::PlayResult::playing;
            if(quarantined_) resetPick();
        } else if(result!=native::PlayResult::playing) resetPick();
    }
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
    [[nodiscard]] bool readyToExport() const {
        return export_ && !exportEngaged() && loaded_ && claims(loadedTicket_) && !hasOutput() && !choosing_;
    }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
    [[nodiscard]] std::optional<Bridge::VocalPairSummary> wholeSource() const {
        if(hasOutput() || choosing_ || pending_.valid()) return {};
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
        if(export_ && export_->engaged()) return {};
#endif
        const auto s=summary();
        if(!s || !bridge_->longWetArchiveAvailable(*s)) return {};
        return s;
    }
#endif
    void refresh() {
        const auto s=logic_.present(facts());
        source_.setText(t(review::label(s.source)),juce::dontSendNotification);
        auto note=t(review::label(s.output));juce::String tooltip;
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
        if(export_) {
            exportButton_.setEnabled(readyToExport());
            if(export_->status().isNotEmpty()) {note=export_->status();tooltip=export_->detail();}
        }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(whole_) {
            wholeButton_.setEnabled(!exportEngaged() && bool(wholeSource()));
            const auto wholeNote=whole_->status();
            if(wholeNote.isNotEmpty()) {note=wholeNote;tooltip=wholeNote;}
        }
#endif
        route_.setText(note,juce::dontSendNotification);route_.setTooltip(tooltip);
        for(auto [button,enabled]:std::array<std::pair<Button*,bool>,6>{{{&load_,s.load},{&raw_,s.raw},{&wet_,s.wet},
             {&devices_,s.chooseOutput},{&play_,s.play},{&stop_,s.stop}}}) button->setEnabled(enabled && !exportEngaged());
        stop_.setButtonText(t(waitingForRetry()?"重试关闭输出":"停止"));
        devices_.setButtonText(pick_?juce::String::fromUTF8(pick_->name.c_str()):t("选择输出"));
        raw_.setToggleState(s.lane==readback::Lane::rawInput,juce::dontSendNotification);
        wet_.setToggleState(s.lane==readback::Lane::printedVocal,juce::dontSendNotification);
        position_.setEnabled(s.seek && !exportEngaged());
        if(!seek_) {position_.setRange(0.,double(s.frames?s.frames:1),1.);position_.setValue(double(s.frame),juce::dontSendNotification);}
        cursor_.setText(s.rate?juce::String(double(s.frame)/s.rate,2)+" / "+juce::String(double(s.frames)/s.rate,1)+" s":"",
                        juce::dontSendNotification);
    }
    const std::uint64_t owner_;
    review::Controller logic_;
    std::shared_ptr<Bridge> bridge_;
    std::unique_ptr<OutputPort> output_;
    Eligible eligible_;
    Acquire acquire_;
    std::jthread worker_;
    readback::Ticket pending_{},loadedTicket_{};
    std::shared_ptr<const readback::Pair> loaded_;
    std::optional<native::Row> pick_;
    std::optional<review::Controller::Gesture> seek_;
    review::Playback bound_;
    std::uint64_t chooserSerial_{},playbackSerial_{},frame_{};
    readback::Lane lane_{readback::Lane::rawInput};
    bool accept_{},quarantined_{},choosing_{},pickFailed_{};
    Button load_,raw_,wet_,devices_,play_,stop_;
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
    std::unique_ptr<mac_vocal_pair_export::Dialog> export_;
    ScopedButton<readback::Ticket> exportButton_;
#if defined(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW
    std::shared_ptr<const Bridge::BackingReviewOrigin> backingOrigin_;
    std::optional<Bridge::VocalPairSummary> backingScope_;
#endif
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
    std::unique_ptr<mac_whole_wet_export::Dialog> whole_;
    ScopedButton<Bridge::VocalPairSummary> wholeButton_;
#endif
    juce::Label source_,route_,cursor_;
    juce::Slider position_;
};
}
