#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "core/use_case/snapshot_diagnostic.hpp"
#include <functional>
#include <thread>

namespace desktop::transient_analysis {
namespace api=voxgleam::app;
using Snapshot=api::Pcm24Snapshot;

// The host owns these non-recycled generations. No filename or permission.
struct Ticket {
    std::uint64_t capture{},analysisContext{};
    bool operator==(const Ticket&) const=default;
    [[nodiscard]] bool valid() const noexcept { return capture && analysisContext; }
};

class Provider {
public:
    using Completion=std::function<void(Ticket,Snapshot::Owner)>;
    virtual ~Provider()=default;
    // Message-thread-only and non-blocking. Remains current after fulfillment;
    // changes/retirement must additionally notify the open panel via refresh().
    [[nodiscard]] virtual std::optional<Ticket> current() const noexcept=0;
    // Request is called only on the explicit button; any work belongs elsewhere.
    // Completion, even after cancellation, must be dispatched on the message thread.
    virtual void request(Ticket,std::stop_token,Completion)=0;
};

class DrawWave final : public juce::Component {
public:
    void paint(juce::Graphics& g) override {
        const auto r=getLocalBounds().toFloat().reduced(3.f);
        g.setColour(juce::Colour{0xff151d27u}); g.fillRect(r);
        if(!peaks || !frames) return;
        g.setColour(juce::Colour{0x4474b8ebu});
        g.fillRect(r.withX(r.getX()+r.getWidth()*static_cast<float>(start)/static_cast<float>(frames))
            .withWidth(r.getWidth()*static_cast<float>(end-start)/static_cast<float>(frames)));
        g.setColour(juce::Colour{0xff8fd9d1u});
        for(std::size_t i=0;i<peaks->size();++i) {
            const auto x=r.getX()+r.getWidth()*static_cast<float>(i)/static_cast<float>(peaks->size());
            const auto y=(*peaks)[i]*(r.getHeight()/2.f);
            g.drawVerticalLine(static_cast<int>(x),r.getCentreY()-y,r.getCentreY()+y);
        }
    }
    std::optional<Snapshot::Peaks> peaks;
    std::uint64_t frames{},start{},end{};
};

class Panel final : public juce::Component {
public:
    // Only mount in the opt-in side panel, and only when injected by the host.
    // No linkage to Workbench dry/project/output state or recording APIs.
    explicit Panel(std::shared_ptr<Provider> provider) : provider_(std::move(provider)) {
        configure(open_,"snapshot.open","使用本次录音");
        configure(run_,"snapshot.analyze","诊断选段");
        configure(cancel_,"snapshot.cancel","取消 / 清空");
        status_.setComponentID("snapshot.status");
        range_.setComponentID("snapshot.range");
        wave_.setComponentID("snapshot.wave");
        addAndMakeVisible(status_); addAndMakeVisible(range_); addAndMakeVisible(wave_);
        slider(first_,"snapshot.first","选段起始帧");
        slider(last_,"snapshot.last","选段结束帧（不含）");
        open_.onClick=[this]{request();};
        run_.onClick=[this]{diagnose();};
        configure(shorten_,"snapshot.limit-range","从起点取 30 秒");
        shorten_.setTooltip(label("保留当前选段起点，只调整结束位置；不开始诊断。"));
        shorten_.onClick=[this] {
            if(!loaded_ || !current(*loaded_) || !owner_ || workerBusy_ || pending_ || fits()) return;
            const auto limit=std::uint64_t(owner_->revision().sampleRate)*api::maxSnapshotDiagnosticSeconds;
            // Over-limit selection proves this end is within the current source.
            last_.setValue(static_cast<double>(wave_.start+limit),juce::sendNotificationSync);
        };
        cancel_.onClick=[this]{clear();};
        first_.onValueChange=[this]{changed(true);};
        last_.onValueChange=[this]{changed(false);};
        setSize(500,300);
        refresh();
    }
    ~Panel() override {
        stop_.request_stop();
        if(worker_.joinable()) worker_.request_stop();
    }

    // Owners call this immediately when capture/view generation changes.
    void refresh() {
        auto next=closed_ || !provider_ ? std::optional<Ticket>{} : provider_->current();
        if(next && !next->valid()) next.reset();
        if(next!=available_) {
            available_=next;
            clear();
        }
        update();
    }
    // Explicit lifetime fence: discard on side-panel close or page/owner leave.
    void close() {
        closed_=true;
        available_.reset();
        clear();
    }

    void resized() override {
        auto r=getLocalBounds().reduced(12);
        auto buttons=r.removeFromTop(32);
        open_.setBounds(buttons.removeFromLeft(135).reduced(2));
        run_.setBounds(buttons.removeFromLeft(110).reduced(2));
        cancel_.setBounds(buttons.removeFromLeft(110).reduced(2));
        status_.setBounds(r.removeFromBottom(24));
        auto rangeRow=r.removeFromBottom(27);
        if(shorten_.isVisible()) shorten_.setBounds(rangeRow.removeFromRight(130).reduced(1));
        range_.setBounds(rangeRow);
        last_.setBounds(r.removeFromBottom(29));
        first_.setBounds(r.removeFromBottom(29));
        wave_.setBounds(r);
    }

private:
    static juce::String label(const char* utf8) { return juce::String::fromUTF8(utf8); }
    static bool matches(const std::optional<Ticket>& expected,Ticket actual) {
        return expected && *expected==actual;
    }
    void configure(juce::TextButton& button,const char* id,const char* text) {
        button.setComponentID(id); button.setButtonText(label(text)); addAndMakeVisible(button);
    }
    void slider(juce::Slider& s,const char* id,const char* title) {
        s.setComponentID(id); s.setTitle(label(title));
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight,false,86,21);
        addAndMakeVisible(s);
    }
    [[nodiscard]] bool current(Ticket ticket) const {
        return !closed_ && provider_ && matches(available_,ticket) && matches(provider_->current(),ticket);
    }
    void clear() {
        stop_.request_stop();
        pending_.reset();
        loaded_.reset();
        owner_.reset();
        wave_.peaks.reset(); wave_.frames=wave_.start=wave_.end=0;
        notice_.clear();
        update();
    }
    [[nodiscard]] api::SampleRange selection() const {
        return {wave_.start,wave_.end-wave_.start};
    }
    [[nodiscard]] bool fits() const {
        return owner_ && selection().frameCount &&
            selection().frameCount<=std::uint64_t(owner_->revision().sampleRate)*api::maxSnapshotDiagnosticSeconds;
    }
    void update() {
        const auto hasWave=bool(owner_) && wave_.peaks.has_value();
        const auto idle=!workerBusy_ && !pending_;
        open_.setVisible(bool(provider_) && !closed_);
        open_.setEnabled(idle && available_.has_value() && !loaded_);
        const bool over=hasWave && !fits();
        if(shorten_.isVisible()!=over) { shorten_.setVisible(over); resized(); }
        shorten_.setEnabled(idle && over);
        run_.setEnabled(idle && hasWave && fits());
        cancel_.setEnabled(pending_.has_value() || workerBusy_ || hasWave);
        first_.setEnabled(idle && hasWave);
        last_.setEnabled(idle && hasWave);
        if(hasWave) {
            const auto rate=static_cast<double>(owner_->revision().sampleRate);
            range_.setText(label("选段 ")+juce::String(static_cast<double>(wave_.start)/rate,3)
                +label("–")+juce::String(static_cast<double>(wave_.end)/rate,3)+" s  ·  "
                +juce::String(static_cast<juce::int64>(selection().frameCount))+label(" 帧"),juce::dontSendNotification);
        } else range_.setText({},juce::dontSendNotification);
        auto status=notice_;
        if(status.isEmpty()) {
            if(workerBusy_) status=label("正在处理…");
            else if(pending_) status=label("等待本次录音快照…");
            else if(hasWave && !fits()) status=label("诊断最多 30 秒。更长选段：在「分析 → 打开干声」选择已保存的 WAV。");
            else if(hasWave) status=label("快照已就绪。选段后点击诊断。");
            else if(available_) status=label("点击使用本次录音。不会替换当前工程。");
            else status=label("暂无可用录音。");
        }
        status_.setText(status,juce::dontSendNotification);
        status_.setTooltip(status);
        wave_.repaint();
    }
    void changed(bool firstMoved) {
        if(!owner_ || !loaded_ || !current(*loaded_) || workerBusy_ || pending_) {
            refresh(); return;
        }
        auto first=std::min(static_cast<std::uint64_t>(first_.getValue()),wave_.frames-1);
        auto last=std::max(std::uint64_t{1},static_cast<std::uint64_t>(last_.getValue()));
        if(first>=last) {
            if(firstMoved) first=last-1;
            else last=first+1;
        }
        wave_.start=first; wave_.end=last;
        first_.setValue(static_cast<double>(first),juce::dontSendNotification);
        last_.setValue(static_cast<double>(last),juce::dontSendNotification);
        notice_.clear(); update();
    }
    void request() {
        refresh();
        if(!available_ || !current(*available_) || pending_ || workerBusy_ || loaded_ ||
           serial_==std::numeric_limits<std::uint64_t>::max()) return;
        const auto ticket=*available_;
        const auto id=++serial_;
        stop_=std::stop_source{};
        const auto token=stop_.get_token();
        pending_=id;
        notice_.clear(); update();
        auto safe=juce::Component::SafePointer<Panel>(this);
        try {
            provider_->request(ticket,token,[safe,ticket,id,token](Ticket actual,Snapshot::Owner owner) {
                if(!safe || safe->pending_!=id || token.stop_requested()) return;
                safe->pending_.reset();
                if(actual!=ticket || !safe->current(ticket) || !owner) {
                    safe->refresh();
                    return;
                }
                safe->buildWave(ticket,id,std::move(owner),token);
            });
        } catch(...) {
            if(pending_==id) { pending_.reset(); notice_=label("未取得录音快照。"); }
            update();
        }
    }
    void buildWave(Ticket ticket,std::uint64_t id,Snapshot::Owner owner,std::stop_token stop) {
        if(worker_.joinable()) worker_.join();
        workerBusy_=true;
        update();
        auto safe=juce::Component::SafePointer<Panel>(this);
        try {
            worker_=std::jthread([safe,ticket,id,owner=std::move(owner),stop] {
                std::optional<Snapshot::Peaks> peaks;
                try { peaks=owner->peaks(stop); } catch(...) {}
                juce::MessageManager::callAsync([safe,ticket,id,owner,stop,peaks] {
                    if(!safe) return;
                    safe->workerBusy_=false;
                    if(!stop.stop_requested() && safe->serial_==id && safe->current(ticket) && peaks) {
                        safe->owner_=owner; safe->loaded_=ticket;
                        const auto frames=owner->revision().totalFrames;
                        safe->wave_.frames=frames; safe->wave_.start=0; safe->wave_.end=frames;
                        safe->wave_.peaks=peaks;
                        safe->first_.setRange(0.0,static_cast<double>(frames),1.0);
                        safe->last_.setRange(0.0,static_cast<double>(frames),1.0);
                        safe->first_.setValue(0.0,juce::dontSendNotification);
                        safe->last_.setValue(static_cast<double>(frames),juce::dontSendNotification);
                    } else if(!stop.stop_requested() && safe->current(ticket)) {
                        safe->notice_=label("波形未生成。");
                    }
                    safe->refresh();
                });
            });
        } catch(...) {
            workerBusy_=false; notice_=label("波形未生成。"); update();
        }
    }
    void diagnose() {
        refresh();
        if(!loaded_ || !current(*loaded_) || !owner_ || !fits() || workerBusy_ || pending_ ||
           serial_==std::numeric_limits<std::uint64_t>::max()) return;
        if(worker_.joinable()) worker_.join();
        const auto ticket=*loaded_;
        const auto id=++serial_;
        const auto range=selection();
        const auto owner=owner_;
        const auto revision=owner->revision();
        stop_=std::stop_source{};
        const auto stop=stop_.get_token();
        workerBusy_=true; notice_.clear(); update();
        auto safe=juce::Component::SafePointer<Panel>(this);
        try {
            worker_=std::jthread([safe,ticket,id,range,owner,revision,stop] {
                // A shared response avoids deep copies of diagnostic vectors across dispatch.
                std::shared_ptr<const api::SnapshotDiagnostic> result;
                try {
                    result=std::make_shared<const api::SnapshotDiagnostic>(
                        api::diagnoseSnapshot(owner,revision,range,stop));
                } catch(...) {}
                juce::MessageManager::callAsync([safe,ticket,id,range,owner,revision,stop,result] {
                    if(!safe) return;
                    safe->workerBusy_=false;
                    if(!stop.stop_requested() && safe->serial_==id && safe->current(ticket) &&
                       safe->owner_==owner && safe->selection()==range) {
                        if(result && result->revision==revision && result->selection==range)
                            safe->notice_=label("诊断完成 · 峰值 ")+juce::String(result->diagnostics.samplePeak,3)
                                +label(" · 发声 ")+juce::String(result->diagnostics.voicedSec,2)+" s";
                        else safe->notice_=label("诊断未完成。");
                    }
                    safe->refresh();
                });
            });
        } catch(...) {
            workerBusy_=false; notice_=label("诊断未完成。"); update();
        }
    }

    const std::shared_ptr<Provider> provider_;
    Snapshot::Owner owner_;
    std::optional<Ticket> available_,loaded_;
    std::optional<std::uint64_t> pending_;
    std::uint64_t serial_{};
    bool closed_{},workerBusy_{};
    juce::String notice_;
    DrawWave wave_;
    juce::TextButton open_,run_,cancel_,shorten_;
    juce::Slider first_,last_;
    juce::Label status_,range_;
    std::stop_source stop_;
    std::jthread worker_; // joined before any state/controls are destroyed
};

} // namespace desktop::transient_analysis
