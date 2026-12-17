#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/rack/endpoint_inventory.hpp"
#include "backing_codec_preview.hpp"
#include "apps/desktop/four_band_eq_panel.hpp"
#include "apps/desktop/rack_gate_panel.hpp"
#include "apps/desktop/rack_sends_panel.hpp"
#include "session.hpp"
#if VOXGLEAM_DESKTOP_SMOKE
#include <iostream>
#endif
#include <thread>
#include <functional>
#include <chrono>
#include <future>
#include <limits>
#include <optional>
#include <utility>

namespace desktop {
class RackPanel final : public juce::Component, private juce::Timer {
    using PanelState = voxgleam::rack::PanelState;
    using Rect = juce::Rectangle<int>;
    enum class Processor { eq, gate, sends };
public:
    using Inventory=voxgleam::rack::Inventory;
    using Preview=voxgleam::rack::BackingPreview;
    struct Readers {
        std::function<Inventory(std::stop_token)> inventory;
        using BackingReader=std::function<Preview(const std::filesystem::path&,std::stop_token)>;
        BackingReader backing;
        // Only supplied by an explicit developer build with a supervised worker.
        // This callback must not decode in-process or open an audio device.
        BackingReader supervisedMp3{};
    };

    // Binds a drain to this instance and this exact leave generation. An
    // earlier leave cannot release a new inventory, preview, or chooser.
    class ReadDrainTicket {
    public:
        ReadDrainTicket()=default;
    private:
        ReadDrainTicket(const std::shared_ptr<const int>& owner,std::uint64_t inventory,std::uint64_t backing)
            : owner_(owner),inventory_(inventory),backing_(backing) {}
        std::weak_ptr<const int> owner_;
        std::uint64_t inventory_{},backing_{};
        friend class RackPanel;
    };

    [[nodiscard]] static Readers defaultReaders() {
        return Readers{
            [](std::stop_token stop) {return voxgleam::rack::readEndpointInventory(stop);},
            [](const std::filesystem::path& path,std::stop_token stop) {
                return voxgleam::desktop::readDesktopBackingPreview(path,stop);
            }
        };
    }
    RackPanel() : RackPanel(defaultReaders()) {}
    explicit RackPanel(Readers readers) : readers_(std::move(readers)) {
        using namespace juce;
        addAndMakeVisible(check_);
        addAndMakeVisible(notArmed_);
        addAndMakeVisible(state_);
        addAndMakeVisible(detail_);
        addAndMakeVisible(backingPick_);
        addAndMakeVisible(eq_);
        addChildComponent(gate_);
        addChildComponent(sendsDraft_);
        sendsDraft_.onDraftChanged=[this]{ repaint(); };
        for (auto* b:{&gateView_,&eqView_,&sendsView_}) {
            addAndMakeVisible(*b);
            b->setToggleable(true);
            b->setWantsKeyboardFocus(true);
            b->setColour(TextButton::buttonColourId,well);
            b->setColour(TextButton::buttonOnColourId,Colour::fromRGB(49,79,61));
        }
        gateView_.setComponentID("rackvoice.gate");
        eqView_.setComponentID("rackvoice.eq");
        gateView_.setButtonText(t("噪声门"));
        eqView_.setButtonText(t("四段均衡"));
        sendsView_.setComponentID("rackvoice.sends");
        sendsView_.setButtonText(t("混响 / 延迟"));
        sendsView_.setTooltip(t("编辑发送草稿，不开启监听"));
        gateView_.onClick=[this]{ show(Processor::gate); };
        eqView_.onClick=[this]{ show(Processor::eq); };
        sendsView_.onClick=[this]{ show(Processor::sends); };
        show(Processor::eq);
        backingPick_.setButtonText(t("导入伴奏"));
        backingPick_.setTitle(t("导入本地伴奏预览，不开启播放"));
        backingPick_.onClick=[this] {
            if (backingWorker_.active()) {
                backingWorker_.request_stop();
                backingNote_=t("正在取消…");
                refreshBacking();
            } else chooseBacking();
        };
        check_.setButtonText(t("刷新设备"));
        check_.setComponentID("rack.inventory");
        check_.setTitle(t("只读取系统音频端点，不打开设备"));
        check_.onClick = [this] { scan(); };
        notArmed_.setButtonText(t("开始监听"));
        notArmed_.setTitle(t("实时设备尚未接入"));
        notArmed_.setEnabled(false);
        state_.setFont(Font(FontOptions(15.0f, Font::bold)));
        detail_.setFont(Font(FontOptions(12.0f)));
        detail_.setMinimumHorizontalScale(.8f);
        update();
    }
    ~RackPanel() override {
        stopTimer();
        worker_.request_stop();
        backingWorker_.request_stop();
        backingChooser_.reset();
    }

    ReadDrainTicket leave() {
        const bool exactInventory=advance(generation_);
        const bool exactBacking=advance(backingEpoch_);
        const auto ticket=exactInventory && exactBacking?
            ReadDrainTicket{readerIdentity_,generation_,backingEpoch_}:ReadDrainTicket{};
        worker_.request_stop();
        if(backingWorker_.active()) {
            backingWorker_.request_stop();
            backingNote_=t("已取消导入");
        }
        backingChooser_.reset();
        refreshBacking();
        guard_.reset(); // visual only; no reader has been confirmed by this reset
        update();
        return ticket;
    }
    // Message thread. True only after the owner consumed thread-exit
    // receipts and joined both exact readers. This is not proof of closing
    // any native capture/playback handle or a file chooser's OS window.
    [[nodiscard]] bool readersDrained(const ReadDrainTicket& ticket) const noexcept {
        return ticket.owner_.lock()==readerIdentity_ && ticket.inventory_==generation_ &&
               ticket.backing_==backingEpoch_ && generation_!=std::numeric_limits<std::uint64_t>::max() &&
               backingEpoch_!=std::numeric_limits<std::uint64_t>::max() &&
               !worker_.active() && !backingWorker_.active();
    }
    // A trusted, already-explicitly opened native route adapter will own this
    // transition in a later slice. Endpoint inventory never calls it.
    void showOccupied() { guard_.occupiedByOwner(); update(); }
    [[nodiscard]] voxgleam::rack::PanelState state() const { return guard_.state(); }
    [[nodiscard]] bool armEnabled() const { return notArmed_.isEnabled(); }
    // Read-only handoff of the exact accepted import, never a playback command.
    [[nodiscard]] auto selectedBackingPreview() const noexcept { return backing_; }
    [[nodiscard]] bool selectingBackingPreview() const noexcept { return backingWorker_.active() || bool(backingChooser_); }

    [[nodiscard]] bool hasUncommittedEdits() const {
        return gate_.hasUncommittedEdits() || sendsDraft_.hasUncommittedEdits() || eq_.hasUncommittedEdits();
    }
    [[nodiscard]] RackGatePanel& gateDraft() noexcept { return gate_; }
    [[nodiscard]] RackSendsPanel& sendsDraft() noexcept { return sendsDraft_; }
    [[nodiscard]] FourBandEqPanel& eqDraft() noexcept { return eq_; }

    void paint(juce::Graphics& g) override {
        using namespace juce;
        g.fillAll(dark);
        auto r = getLocalBounds().reduced(9,7);
        const auto toolbar=r.removeFromTop(41);
        shell(g,toolbar);
        auto subtitle=r.removeFromTop(24);
        label(g,t("实时处理与路由   /   DSP 与控件仅预览"),subtitle.reduced(8,0), subdued,11.5f);
        auto tail = r.removeFromBottom(28);
        label(g,t("监听：关闭    推流：未连接    不会切换到系统默认设备。"),tail.reduced(8,0),subdued,12.f);
        auto eq = r.removeFromBottom(eqHeight());
        r.removeFromBottom(6);
        auto mic = r.removeFromLeft(juce::jlimit(140,205,getWidth()/5));
        r.removeFromLeft(6);
        auto output = r.removeFromRight(juce::jlimit(162,248,getWidth()/4));
        r.removeFromRight(6);
        auto sends = r.removeFromRight(juce::jlimit(107,143,getWidth()/8+12));
        r.removeFromRight(6);

        shell(g,mic); shell(g,r); shell(g,sends); shell(g,output); shell(g,eq);
        auto a=body(g,mic,t("麦克风"),t("未开启"));
        a.removeFromTop(52); // Real noise gate / equaliser selectors.
        row(g,a.removeFromTop(26),t("压缩"),t("未启用"));
        row(g,a.removeFromTop(26),t("去齿"),t("未启用"));
        row(g,a.removeFromTop(26),"VST3",t("未加载"));
        a.removeFromTop(6);
        meter(g,a.reduced(a.getWidth()/5,0));

        auto b=body(g,r,t("伴奏"),{});
        auto status=b.removeFromBottom(22);
        auto fileAndTime=b.removeFromBottom(20);
        mesh(g,b,12,8);
        if (backing_) {
            if(backing_->info.channels==2) {
                auto mid=b;
                drawPeaks(g,mid.removeFromTop(mid.getHeight()/2),backing_->left,"L");
                drawPeaks(g,mid,backing_->right,"R");
            } else drawPeaks(g,b,backing_->left,{});
            const auto duration=timeAt(static_cast<double>(backing_->info.totalFrames)/backing_->info.sampleRate);
            const auto meta=duration+"  /  "+juce::String(backing_->info.sampleRate/1000.0,1)+" kHz  /  "+
                            (backing_->info.channels==1?t("单声道"):t("立体声"));
            label(g,asFile(backing_->source).getFileName(),fileAndTime.removeFromLeft(fileAndTime.getWidth()*5/11).reduced(4,0),
                  paper,11.5f);
            label(g,meta,fileAndTime.reduced(4,0),subdued,11.5f,Justification::centredRight);
        } else {
            label(g,t("未加载伴奏"),b,subdued,14.f,Justification::centred);
            label(g,t("单声道或立体声 · 44.1 / 48 kHz · 最长 5 分钟"),fileAndTime.reduced(4,0),subdued,11.f);
        }
        auto stateText=backingNote_.isEmpty()?t("仅预览，播放未开启"):backingNote_;
        label(g,stateText,status.reduced(4,0),subdued,11.f);

        auto c=body(g,sends,t("发送"),t("草稿"));
        c.removeFromTop(29);
        row(g,c.removeFromTop(25),t("混响"),sendsDraft_.summary(false));
        row(g,c.removeFromTop(25),t("延迟"),sendsDraft_.summary(true));

        auto d=body(g,output,t("输出"),{});
        auto pair = d.removeFromLeft(d.getWidth()/2);
        strip(g,pair,t("监听"),t("已停止"));
        strip(g,d,t("推流"),t("未连接"));

    }

    void resized() override {
        auto eqArea=getLocalBounds().reduced(9,7);
        eqArea.removeFromBottom(28);
        eq_.setBounds(eqArea.removeFromBottom(eqHeight()).reduced(1));
        gate_.setBounds(eq_.getBounds());
        sendsDraft_.setBounds(eq_.getBounds());
        auto mic=eqArea.withTrimmedTop(65).removeFromLeft(juce::jlimit(140,205,getWidth()/5));
        mic.removeFromTop(29);
        mic=mic.reduced(8,7);
        gateView_.setBounds(mic.removeFromTop(26).reduced(0,1));
        eqView_.setBounds(mic.removeFromTop(26).reduced(0,1));
        auto r=getLocalBounds().reduced(19,12).removeFromTop(31);
        notArmed_.setBounds(r.removeFromRight(112));
        r.removeFromRight(6);
        check_.setBounds(r.removeFromRight(96));
        state_.setBounds(r.removeFromLeft(140));
        detail_.setBounds(r.reduced(4,0));
        auto b=getLocalBounds().reduced(9,7);
        b.removeFromTop(65);
        b.removeFromLeft(juce::jlimit(140,205,getWidth()/5)+6);
        b.removeFromRight(juce::jlimit(162,248,getWidth()/4)+6);
        b.removeFromRight(6);
        auto sends=b.removeFromRight(juce::jlimit(107,143,getWidth()/8+12));
        b.removeFromRight(6);
        sends.removeFromTop(29);
        sendsView_.setBounds(sends.reduced(8,7).removeFromTop(29).reduced(0,1));
        backingPick_.setBounds(b.removeFromTop(29).removeFromRight(96).reduced(4,3));
    }
private:
    void show(Processor p) {
        gateView_.setToggleState(p==Processor::gate,juce::dontSendNotification);
        eqView_.setToggleState(p==Processor::eq,juce::dontSendNotification);
        sendsView_.setToggleState(p==Processor::sends,juce::dontSendNotification);
        gate_.setVisible(p==Processor::gate);
        eq_.setVisible(p==Processor::eq);
        sendsDraft_.setVisible(p==Processor::sends);
    }
    int eqHeight() const noexcept { return juce::jlimit(145,212,getHeight()/3); }
    static void drawPeaks(juce::Graphics& g,Rect area,const std::array<voxgleam::rack::Envelope,
                          voxgleam::rack::backingPreviewBins>& points,const juce::String& channel) {
        auto r=area.reduced(5,4);
        if(r.getWidth()<=0||r.getHeight()<=0) return;
        const auto middle=static_cast<float>(r.getCentreY());
        const auto scale=r.getHeight()*.46f;
        g.setColour(rail.withAlpha(.75f));
        g.drawHorizontalLine(r.getCentreY(),static_cast<float>(r.getX()),static_cast<float>(r.getRight()));
        g.setColour(juce::Colour::fromRGB(177,246,161).withAlpha(.91f));
        for(int x=0;x<r.getWidth();++x) {
            const auto width=static_cast<std::size_t>(r.getWidth());
            const auto from=static_cast<std::size_t>(x)*points.size()/width;
            const auto to=std::max(from+1,static_cast<std::size_t>(x+1)*points.size()/width);
            auto group=points[from];
            for(auto i=from+1;i<to;++i) {
                group.low=std::min(group.low,points[i].low);
                group.high=std::max(group.high,points[i].high);
            }
            const auto low=juce::jlimit(-1.f,1.f,group.low);
            const auto high=juce::jlimit(-1.f,1.f,group.high);
            if(high>low)
                g.drawVerticalLine(r.getX()+x,middle-high*scale,middle-low*scale+.5f);
        }
        label(g,channel,r.removeFromTop(15).reduced(2,0),paper,10.f);
    }
    void refreshBacking() {
        const auto reading=backingWorker_.active();
        backingPick_.setButtonText(reading?t("取消导入"):t("导入伴奏"));
        backingPick_.setEnabled(!backingChooser_ && (!reading || !backingWorker_.stopping()));
        repaint();
    }
    [[nodiscard]] bool supervisedMp3Available() const noexcept {
#if defined(__APPLE__) && defined(__arm64__)
        return static_cast<bool>(readers_.supervisedMp3);
#else
        return false;
#endif
    }
    void chooseBacking() {
        if(backingChooser_ || backingWorker_.active() || !advance(backingEpoch_)) return;
        const auto initial=backing_?asFile(backing_->source).getParentDirectory():juce::File{};
        const auto epoch=backingEpoch_;
        auto pattern=voxgleam::desktop::backingPickerPattern();
        if(supervisedMp3Available()) pattern+=";*.mp3";
        backingChooser_=std::make_unique<juce::FileChooser>(t("选择伴奏文件"),initial,pattern);
        backingChooser_->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,
           [safe=juce::Component::SafePointer<RackPanel>(this),epoch](const juce::FileChooser& chooser) {
               if(!safe) return;
               const auto f=chooser.getResult();
               juce::MessageManager::callAsync([safe,f,epoch] {
                   if(!safe||safe->backingEpoch_!=epoch) return;
                   safe->backingChooser_.reset();
                   if(f==juce::File()) {
                       safe->backingNote_=t("已取消选择");
                       safe->refreshBacking();
#if VOXGLEAM_DESKTOP_SMOKE
                       safe->backingReceipt("CHOOSER_CANCELLED");
#endif
                       return;
                   }
                   safe->beginBacking(f);
               });
           });
        refreshBacking();
    }
    struct BackingResult {
        std::shared_ptr<const Preview> preview;
        juce::String note;
        bool cancelled{};
    };

    void beginBacking(const juce::File& picked) {
        if(backingWorker_.active() || !advance(backingEpoch_)) return;
        const auto& read = supervisedMp3Available() && picked.hasFileExtension("mp3")
            ? readers_.supervisedMp3 : readers_.backing;
        const bool started=backingWorker_.start(backingEpoch_,[read,picked](std::stop_token stop) {
            BackingResult result;
            try {
                auto value=read(nativePath(picked),stop);
                result.preview=std::make_shared<Preview>(std::move(value));
            } catch(const voxgleam::app::detail::Cancelled&) {
                result.cancelled=true;
            } catch(...) {
                result.note=t("未导入。请检查文件格式、声道和采样率（最长 5 分钟）。");
            }
            result.cancelled=result.cancelled || stop.stop_requested();
            return result;
        });
        backingNote_=started?t("正在读取伴奏…"):t("无法开始读取伴奏");
        if(started) startTimerHz(30);
        refreshBacking();
    }
#if VOXGLEAM_DESKTOP_SMOKE
    void backingReceipt(const char* state) const {
        if(juce::SystemStats::getEnvironmentVariable("VOX_BACKING_SMOKE","")!="1") return;
        std::cerr<<"BACKING "<<state<<" armed="<<armEnabled();
        if(backing_)
            std::cerr<<" channels="<<backing_->info.channels<<" rate="<<backing_->info.sampleRate
                     <<" frames="<<backing_->info.totalFrames;
        std::cerr<<std::endl;
    }
#endif
    static juce::String t(const char* text) { return juce::String::fromUTF8(text); }
    inline static const auto dark = juce::Colour::fromRGB(15,25,28);
    inline static const auto face = juce::Colour::fromRGB(20,32,35);
    inline static const auto well = juce::Colour::fromRGB(11,22,25);
    inline static const auto rail = juce::Colour::fromRGB(53,72,75);
    inline static const auto paper = juce::Colour::fromRGB(225,236,231);
    inline static const auto subdued = juce::Colour::fromRGB(156,175,174);
    inline static const auto caution = juce::Colour::fromRGB(247,199,116);
    static void label(juce::Graphics& g,const juce::String& s,Rect r,juce::Colour colour,float size,
                      juce::Justification j=juce::Justification::centredLeft) {
        g.setColour(colour);
        g.setFont(size);
        g.drawFittedText(s,r,j,1,.78f);
    }
    static void shell(juce::Graphics& g,Rect r) {
        g.setColour(face); g.fillRect(r);
        g.setColour(rail); g.drawRect(r,1);
    }
    static Rect body(juce::Graphics& g,Rect r,const juce::String& title,const juce::String& subtitle) {
        auto header=r.removeFromTop(29);
        label(g,title,header.reduced(9,0),paper,13.f);
        label(g,subtitle,header.reduced(9,0),subdued,11.f,juce::Justification::centredRight);
        g.setColour(rail);
        g.drawHorizontalLine(header.getBottom(),static_cast<float>(header.getX()),static_cast<float>(header.getRight()));
        return r.reduced(8,7);
    }
    static void row(juce::Graphics& g,Rect r,const juce::String& a,const juce::String& b) {
        if (r.isEmpty()) return;
        r=r.reduced(0,1);
        g.setColour(well); g.fillRoundedRectangle(r.toFloat(),3.f);
        label(g,a,r.reduced(8,0),subdued,11.5f);
        label(g,b,r.reduced(8,0),subdued,10.5f,juce::Justification::centredRight);
    }
    static void mesh(juce::Graphics& g,Rect r,int across,int down) {
        g.setColour(well); g.fillRect(r);
        g.setColour(rail.withAlpha(.40f));
        for(int i=0;i<=across;++i)
            g.drawVerticalLine(r.getX()+r.getWidth()*i/across,static_cast<float>(r.getY()),static_cast<float>(r.getBottom()));
        for(int i=0;i<=down;++i)
            g.drawHorizontalLine(r.getY()+r.getHeight()*i/down,static_cast<float>(r.getX()),static_cast<float>(r.getRight()));
    }
    static void meter(juce::Graphics& g,Rect r) {
        if (r.getWidth()<22 || r.getHeight()<32) return;
        const auto shaft=r.removeFromRight(18).reduced(1,2);
        const auto slider=r.removeFromRight(10).reduced(3,3);
        g.setColour(well); g.fillRect(shaft); g.fillRect(slider);
        g.setColour(rail.withAlpha(.52f));
        const int step=juce::jmax(2,shaft.getHeight()/24);
        for(int y=shaft.getY()+2;y<shaft.getBottom()-2;y+=step)
            g.drawHorizontalLine(y,static_cast<float>(shaft.getX()+2),static_cast<float>(shaft.getRight()-2));
        constexpr const char* marks[]{"0", "-6", "-12", "-24", "-48"};
        for(int i=0;i<5;++i)
            label(g,marks[i],r.withY(r.getY()+r.getHeight()*i/5).withHeight(13),subdued,10.f,juce::Justification::centredRight);
        label(g,"--",r.removeFromBottom(13),subdued,10.f,juce::Justification::centredRight);
    }
    static void strip(juce::Graphics& g,Rect r,const juce::String& title,const juce::String& status) {
        label(g,title,r.removeFromTop(23),paper,12.f,juce::Justification::centred);
        label(g,status,r.removeFromTop(19),subdued,11.f,juce::Justification::centred);
        meter(g,r.reduced(juce::jmax(1,r.getWidth()/7),1));
    }
    static bool advance(std::uint64_t& revision) noexcept {
        if(revision==std::numeric_limits<std::uint64_t>::max()) return false;
        ++revision;
        return true;
    }

    // The only positive completion comes from the exact reader's thread
    // exit, including native cleanup/TLS destructors. Don't join on a timer
    // tick, a GUI callback being queued, or a stop token being set.
    template<class T>
    class ReadJob {
    public:
        struct Receipt {std::uint64_t generation; T value; bool stopped;};

        template<class Read>
        bool start(std::uint64_t generation,Read read) noexcept try {
            if(active()) return false;
            std::promise<Receipt> complete;
            finished_=complete.get_future();
            worker_=std::jthread([done=std::move(complete),read=std::move(read),generation](std::stop_token stop) mutable {
                try {
                    auto value=read(stop);
                    done.set_value_at_thread_exit({generation,std::move(value),stop.stop_requested()});
                } catch(...) {
                    // A broken promise is not positive retirement. The host
                    // stays fail-closed if a successful exit receipt is missing.
                }
            });
            return true;
        } catch(...) {finished_={};return false;}

        [[nodiscard]] bool active() const noexcept {return worker_.joinable();}
        [[nodiscard]] bool stopping() const noexcept {return worker_.get_stop_token().stop_requested();}
        [[nodiscard]] bool polling() const noexcept {return finished_.valid();}
        void request_stop() noexcept {(void)worker_.request_stop();}
        [[nodiscard]] std::optional<Receipt> retire() noexcept try {
            if(!finished_.valid() || finished_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)
                return {};
            auto done=finished_.get();
            done.stopped=done.stopped || stopping();
            worker_.join();
            return done;
        } catch(...) {return {};}

    private:
        std::future<Receipt> finished_;
        std::jthread worker_; // joins before the receipt storage is destroyed
    };

    void scan() {
        if(worker_.active() || !advance(generation_)) return;
        guard_.checking();
        if(worker_.start(generation_,[read=readers_.inventory](std::stop_token stop) {
            try {return read(stop);}
            catch(...) {return Inventory{voxgleam::rack::InventoryStatus::failed};}
        })) startTimerHz(30);
        else guard_.observed({voxgleam::rack::InventoryStatus::failed});
        update();
    }
    void timerCallback() override {
        if(auto backing=backingWorker_.retire()) {
            if(backing->generation==backingEpoch_) {
                const bool cancelled=backing->stopped || backing->value.cancelled;
                const bool accepted=!cancelled && bool(backing->value.preview);
                if(accepted) {
                    backing_=std::move(backing->value.preview);
                    backingNote_=t("伴奏已导入 · 仅预览");
                } else backingNote_=cancelled?t("已取消导入"):backing->value.note;
#if VOXGLEAM_DESKTOP_SMOKE
                backingReceipt(cancelled?"CANCELLED":accepted?"IMPORTED":"REJECTED");
#endif
            }
            refreshBacking();
        }
        const auto inventory=worker_.retire();
        if(!worker_.polling() && !backingWorker_.polling()) stopTimer();
        if(inventory) {
            if(inventory->generation==generation_) guard_.observed(inventory->value);
            update(); // onStateChanged can synchronously remove this panel
        }
    }
    void update() {
        const auto state=guard_.state();
        const auto observation=guard_.inventory();
        auto title=t("设备未连接"), detail=t("仅预览。机架未申请麦克风或输出。");
        switch(state) {
            case PanelState::disconnected: break;
            case PanelState::checking: title=t("正在枚举"); detail=t("只读取端点清单，不打开设备。"); break;
            case PanelState::candidates:
                title=t("检测到候选端点");
                detail=juce::String(static_cast<juce::int64>(observation.candidatePairs))+t(" 对同组候选；未验证可用性，未打开。");
                break;
            case PanelState::noPair:
                title=t("未找到同组端点");
                detail=t("保留关闭；未选择默认设备或重新路由。");
                break;
            case PanelState::occupied:
                title=t("设备被占用");
                detail=t("监听保持关闭。不会接管其他应用或选择默认输出。");
                break;
            case PanelState::fault:
                title=t("设备读取失败");
                detail=t("保持关闭。请确认声卡连接后手动刷新。");
                break;
            case PanelState::unsupported:
                title=t("未启用设备读取");
                detail=t("此构建只显示机架，不打开音频设备。");
                break;
        }
        state_.setColour(juce::Label::textColourId,state==PanelState::occupied||state==PanelState::fault?caution:paper);
        state_.setText(title,juce::dontSendNotification);
        detail_.setColour(juce::Label::textColourId,subdued);
        detail_.setText(detail,juce::dontSendNotification);
        check_.setEnabled(!worker_.active() && state!=PanelState::occupied);
        notArmed_.setEnabled(guard_.mayActivate());
        if (onStateChanged) onStateChanged(state);
    }
    voxgleam::rack::PanelGuard guard_;
    juce::TextButton check_,notArmed_,backingPick_;
    FourBandEqPanel eq_;
    RackGatePanel gate_;
    RackSendsPanel sendsDraft_;
    juce::TextButton gateView_,eqView_,sendsView_;
    juce::Label state_,detail_;
    Readers readers_;
    const std::shared_ptr<const int> readerIdentity_=std::make_shared<const int>(0);
    std::uint64_t generation_{};
    ReadJob<Inventory> worker_;
    std::shared_ptr<const voxgleam::rack::BackingPreview> backing_;
    std::unique_ptr<juce::FileChooser> backingChooser_;
    juce::String backingNote_;
    std::uint64_t backingEpoch_{};
    ReadJob<BackingResult> backingWorker_;
public:
    std::function<void(PanelState)> onStateChanged;
};
}
