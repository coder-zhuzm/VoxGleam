#include "apps/desktop/mac_capture_snapshot_provider.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace m=voxgleam::recording::mac_capture;
namespace r=voxgleam::recording::raw_input;
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
namespace provenance=voxgleam::recording::native_raw_identity;
#endif
using m::ui::Access;
void check(bool value,const char* scenario) { if (!value) throw std::runtime_error(scenario); }


namespace {
struct Mock final : m::Backend {
    using mChoice=voxgleam::recording::mac_raw::Selected;
    m::endpoints::Snapshot catalog{true,{{"synthetic",10,"Synthetic input",{2},{},m::endpoints::Transport::builtIn,48000}}};
    bool streamsChanged{},usbFormatLost{};
    unsigned checks{};
    Access permission{Access::granted};
    std::weak_ptr<m::Prompt> reply;
    unsigned prompts{},opens{},aborts{},reads{};
    bool hold{},corruptReceipt{},failOpen{};
    m::Id intent{};
    mChoice choice;
    r::Id epoch{};
    std::optional<Result> receipt;
    r::Take take;
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
    bool offerIdentity{true};
    std::shared_ptr<provenance::Writer> writer;
#endif
    std::array<float,4> left{.5f,-.5f,0.f,.5f},right{-.5f,0.f,.5f,-.5f};
    Access access() noexcept override { return permission; }
    bool request(std::weak_ptr<m::Prompt> finish) noexcept override {
        if (permission!=Access::notDetermined) return false;
        ++prompts; reply=std::move(finish); return true;
    }
    m::endpoints::Snapshot readInputs() noexcept override { ++reads; return catalog; }
    bool supported(const mChoice& input) noexcept override {
        return inspectInput(input)==m::InputStatus::selectable;
    }
    m::InputStatus inspectInput(const mChoice& input) noexcept override {
        ++checks;
        using Status=m::InputStatus;
        switch (input.input.input) {
            case 31: return usbFormatLost?Status::format:Status::selectable;
            case 36: return streamsChanged?Status::selectable:Status::streamLayout;
            case 37: return Status::format;
            case 38: return Status::unreadable;
            default: return input.input.channels>0?Status::selectable:Status::format;
        }
    }
    Open open(m::Id id,const mChoice& selected,const m::fs::path& path) noexcept override try {
        ++opens;
        intent=id; choice=selected;
        const r::Observation observed{selected.input,true,true,true};
        epoch=take.reserve(selected.input,observed,true);
        if (!epoch || !take.prepared(epoch,observed)) return Open::mayOwn;
        std::shared_ptr<voxgleam::recording::RawTakeSink> sink;
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
        if(offerIdentity) {
            provenance::fd::Fd dir(::open(path.parent_path().c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_DIRECTORY));
            writer=provenance::Writer::begin({dir.get(),true},path,selected.input.rate);
            if(!writer) return Open::mayOwn;
            sink=writer;
        }
#endif
        if(!take.start(epoch,path,observed,std::move(sink))) return Open::mayOwn;
        if (failOpen) return Open::mayOwn;
        return Open::entered;
    } catch(...) { return Open::mayOwn; }
    r::Feed sample(std::uint64_t at) noexcept {
        const std::array<voxgleam::recording::Samples,2> lanes{left,right};
        return take.feed(epoch,{choice.input.input,choice.input.incarnation,at,
                       std::span(lanes).first(choice.input.channels),true,false});
    }
    bool stop() noexcept override { return take.stop(epoch); }
    void abort() noexcept override { ++aborts; take.revoke(epoch); service(); }
    void service() noexcept override {
        if (!epoch || hold) return;
        const auto phase=take.phase(epoch);
        if (phase==r::Phase::capturing || phase==r::Phase::stopping) return;
        if (const auto done=take.close(epoch,r::Drain::closedAndDrained)) {
            receipt=Result{intent-static_cast<m::Id>(corruptReceipt),*done};
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
            if(writer) {
                try {
                    if(auto identity=writer->takeEvidence())
                        receipt->identity=std::make_shared<const provenance::Evidence>(std::move(*identity));
                } catch(...) {}
                writer.reset();
            }
#endif
            epoch=0;
        }
    }
    bool drained() const noexcept override { return !epoch; }
    std::optional<Result> result() noexcept override { return std::exchange(receipt,std::nullopt); }
};

namespace lab=desktop::transient_analysis;
using Provider=desktop::mac_capture_app::CaptureSnapshotProvider;
struct Lease final : m::Bridge::TransportLease {
    bool current() const noexcept override { return true; }
};
class Fixture final : public juce::JUCEApplication, private juce::Timer {
public:
    const juce::String getApplicationName() override { return "VoxGleam Saved Capture Provider Fixture"; }
    const juce::String getApplicationVersion() override { return "1"; }
    void initialise(const juce::String&) override try {
        auto name=(m::fs::canonical(m::fs::temp_directory_path())/"vg-provider-XXXXXX").string();
        check(::mkdtemp(name.data())!=nullptr,"private temp");
        root_=name;
        auto owned=std::make_unique<Mock>();
        backend_=owned.get();
        bridge_=std::make_shared<m::Bridge>(std::move(owned));
        bridge_->appear();
        const auto rows=bridge_->refresh(true);
        check(rows.size()==1 && bridge_->choose(version(),rows[0].catalog,10,1),"synthetic input");
        const auto selection=bridge_->chooseFolder(version(),true);
        check(selection && bridge_->finishFolder(selection,root_,true),"synthetic folder selection");
        provider_=std::make_shared<Provider>(bridge_,[this]{return eligible_;});
        startTimer(20);
    } catch(const std::exception& e) { fail(e); }
    void shutdown() override {
        stopTimer();
        if(provider_) provider_->retire();
        provider_.reset(); // worker joins before scratch removal
        bridge_.reset();
        if(!root_.empty()) { std::error_code err; m::fs::remove_all(root_,err); }
    }
private:
    m::Id version() const {return bridge_->view().version;}
    lab::Ticket save(std::string_view name,std::uint64_t context) {
        const auto path=root_/name;
        check(bridge_->start(version(),true,path,std::make_shared<Lease>()),"explicit start");
        check(backend_->sample(0)==r::Feed::queued,"synthetic four sample block");
        check(bridge_->stop(version(),true) && backend_->sample(4)==r::Feed::stopBoundary,"positive stop boundary");
        bridge_->tick();
        check(bridge_->savedIdentityAvailable(version()),"completed saved identity");
        return {version(),context};
    }
    void submit(lab::Ticket ticket, bool expectSnapshot) {
        replied_=false;
        check(provider_->enter(ticket),"provider enter");
        check(bridge_->savedIdentityAvailable(ticket.capture),"enter consumed identity before use");
        provider_->request(ticket,{},[this,ticket,expectSnapshot](lab::Ticket answer, lab::Snapshot::Owner owner) {
            try {
                check(juce::MessageManager::getInstance()->isThisTheMessageThread(),"completion was not on message thread");
                check(answer==ticket && static_cast<bool>(owner)==expectSnapshot,"completion had wrong ticket or snapshot");
                if(owner) {
                    check(provider_->current()==ticket,"valid delivered ticket not current");
                    check(owner->revision().sampleRate==48000 && owner->revision().totalFrames==4,"incorrect PCM shape");
                }
                replied_=true;
            } catch(const std::exception& e) { fail(e); }
        });
    }
    void timerCallback() override try {
        check(++ticks_<450,"asynchronous provider timeout");
        switch(step_) {
            case 0:
                submit(save("positive",1),true); ++step_;
                break;
            case 1: {
                if(!replied_) return;
                provider_->retire();
                const auto replacement=save("replacement",2);
                const auto path=root_/"replacement"/"raw.wav";
                const auto held=path.parent_path()/"former.wav";
                m::fs::rename(path,held);
                m::fs::copy_file(held,path);
                submit(replacement,false); ++step_;
                break;
            }
            case 2:
                if(!replied_) return;
                provider_->retire();
                submit(save("revoked",3),false);
                // Real worker may already be done, but message dispatch cannot happen
                // before this timer callback yields. Recheck in the real handoff.
                eligible_=false;
                ++step_;
                break;
            case 3:
                if(!replied_) return;
                check(!provider_->current(),"stale scope remained current");
                std::puts("PASS saved capture provider: real sink, positive scope, identical replacement rejected, revoked reply rejected");
                stopTimer(); setApplicationReturnValue(0); quit();
                break;
        }
    } catch(const std::exception& e) { fail(e); }
    void fail(const std::exception& e) {
        std::fprintf(stderr,"%s\n",e.what()); stopTimer(); setApplicationReturnValue(1); quit();
    }
    std::shared_ptr<m::Bridge> bridge_;
    std::shared_ptr<Provider> provider_;
    Mock* backend_{};
    m::fs::path root_;
    std::uint32_t ticks_{},step_{};
    bool eligible_{true},replied_{false};
};
}
START_JUCE_APPLICATION(Fixture)
