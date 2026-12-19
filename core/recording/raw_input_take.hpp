#pragma once

#include "core/recording/stem_take.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <span>

namespace voxgleam::recording::raw_input {

using Id=std::uint64_t;

// One enumerated input (not a name, system default, group, or output).
// The platform owner maps its native identifier/incarnation to this token.
// A topology/format/default-change observer must not rebind an active lease.
struct Choice {
    Id input{}, incarnation{}, catalog{};
    unsigned rate{}, channels{}, monoChannel{};
    friend bool operator==(const Choice&,const Choice&)=default;
};
struct Observation {
    Choice input;
    bool available{}, existingSystemPermission{}, nativePlanarFloat32{};
};
struct Packet {
    Id input{}, incarnation{};
    std::uint64_t firstFrame{};
    std::span<const Samples> capture; // read-only, prevalidated native input spans
    bool timeKnown{}, discontinuity{};
};
enum class Phase : unsigned {
    idle, opening, ready, capturing, stopping, sealed, empty, revoked, wrongInput,
    invalidBlock, frameGap, writeFailed, processorFailed
};
enum class Feed { ignored, queued, stopBoundary, rejected };
enum class Drain { unknown, closedAndDrained };
enum class RecordingKind { rawOnly, rawAndPrintedVocal };

// Recorder-only tap: process the selected physical mono lane from THIS
// callback. Write the complete post-chain vocal, including any enabled FX
// returns, into both lanes. Never include backing, monitor, or streaming
// mixes. The pointer/context belong to the native lease and must remain
// alive through its verified drain; the callback is RT bounded, with no
// allocation, file/device operations or waits, and must not retain spans.
// Sample rate and latency are positive evidence from the configured rack
// itself, not a label or assumed device latency. V1 only supports proven
// zero-frame rack latency; there is no implicit compensation or tail flush.
struct PrintedVocalProcessor {
    unsigned sampleRate{};
    std::optional<unsigned> latencyFrames;
    void* context{};
    bool (*process)(void*, Samples, std::span<float>, std::span<float>) noexcept{};
};
struct Finished {
    Id lease{};
    Phase completion{Phase::idle}; // Preserve the exact gate outcome after releasing the lease.
    TakeReport writer{};
    std::uint64_t firstFrame{},endFrame{}; // exact half-open source interval; success only
    RecordingKind kind{RecordingKind::rawOnly};
};

// Platform adapter owns authorization, actual handle, event subscriptions and
// stopping/draining them. By default only RAW is written. Optionally print
// vocal within the same known input callback. No output handle, second
// timebase, implicit open/reopen, resampling, index fallback, system
// default changes or permission requests.
// - One serialized owner: reserve, prepared, start, stop, service, close.
// - One real-time producer: feed. Events and feed can revoke by exact lease.
// - Retain this context until no input callback or notification can return.
//   Without a trustworthy close receipt, stay quarantined, never fabricate
//   one from a timer, an inactive meter, or a failed device acquisition.
class Take final {
public:
    [[nodiscard]] Id reserve(const Choice& selected,const Observation& verified,bool userApproved) noexcept {
        if(owner_ || serial_==maxId || !userApproved || !exact(selected,verified)) return 0;
        selected_=selected;
        haveFrames_=false;
        first_=end_=0;
        owner_=++serial_;
        gate_.store(word(owner_,Phase::opening),std::memory_order_release);
        return owner_;
    }

    // Exact *post-open* observations from the input adapter, not inventory
    // claims. A failed comparison keeps the lease until capture has drained.
    [[nodiscard]] bool prepared(Id id,const Observation& opened) noexcept {
        if(!id || id!=owner_ || phase(id)!=Phase::opening) return false;
        if(!exact(selected_,opened)) {
            retire(id,opened.existingSystemPermission?Phase::wrongInput:Phase::revoked);
            return false;
        }
        auto before=word(id,Phase::opening);
        return gate_.compare_exchange_strong(before,word(id,Phase::ready),std::memory_order_acq_rel);
    }

    // Destination is the exact new take directory under a deliberately
    // selected parent. Existing directories are never replaced. A recording
    // attempt on an unverified path does not arm capture or guess a fallback.
    [[nodiscard]] bool start(Id id,const std::filesystem::path& destination,
                             const Observation& fresh,std::shared_ptr<RawTakeSink> rawOnlySink={}) noexcept {
        return startConfigured(id,destination,fresh,std::move(rawOnlySink),{},{});
    }

    // The platform owner must supply a fresh staging directory name below
    // its verified, private, still-owned staging parent. A product route
    // supplies a native sink that pins both WAVs and owns the final rename.
    // Without it, completion certifies only the group in private staging
    // (used by fixtures). Never use a pinned single-RAW sink for a pair.
    [[nodiscard]] bool startPrinted(Id id,const std::filesystem::path& destination,
                                    const Observation& fresh,PrintedVocalProcessor processor,
                                    std::shared_ptr<PrintedTakeSink> printedSink={}) noexcept {
        return startConfigured(id,destination,fresh,{},processor,std::move(printedSink));
    }

    // First valid callback after this request acknowledges the stop at its
    // start stamp. We don't guess the stop frame from wall time or the FIFO.
    [[nodiscard]] bool stop(Id id) noexcept {
        if(!id || id!=owner_) return false;
        auto before=word(id,Phase::capturing);
        return gate_.compare_exchange_strong(before,word(id,Phase::stopping),std::memory_order_acq_rel);
    }

    [[nodiscard]] Feed feed(Id id,const Packet& p) noexcept {
        const auto state=phase(id);
        if(state!=Phase::capturing && state!=Phase::stopping) return Feed::ignored;
        const auto fail=[&](Phase reason) noexcept {
            retire(id,reason);
            return Feed::rejected;
        };
        if(p.input!=selected_.input || p.incarnation!=selected_.incarnation) return fail(Phase::wrongInput);
        if(!p.timeKnown || p.discontinuity || (haveFrames_ && end_!=p.firstFrame))
            return fail(Phase::frameGap);
        if(p.capture.size()!=selected_.channels) return fail(Phase::invalidBlock);
        const auto raw=p.capture[selected_.monoChannel];
        const auto n=raw.size();
        if(!n || n>StemTake::maxFrames) return fail(Phase::invalidBlock);
        for(const auto lane:p.capture) if(lane.size()!=n) return fail(Phase::invalidBlock);
        if(p.firstFrame>std::numeric_limits<std::uint64_t>::max()-n) return fail(Phase::frameGap);
        if(state==Phase::stopping) {
            auto before=word(id,Phase::stopping);
            return gate_.compare_exchange_strong(before,word(id,haveFrames_?Phase::sealed:Phase::empty),
                                                  std::memory_order_acq_rel)
                ?Feed::stopBoundary:Feed::ignored;
        }
        Stereo wet{};
        if(printed_) {
            auto left=std::span(printed_->left).first(n);
            auto right=std::span(printed_->right).first(n);
            // A processor must initialize both complete lanes every block.
            // Incomplete output must not become old audio, zeroes or RAW.
            std::ranges::fill(left,std::numeric_limits<float>::quiet_NaN());
            std::ranges::fill(right,std::numeric_limits<float>::quiet_NaN());
            const auto& processor=printed_->processor;
            const auto finite=[](float s) noexcept {return std::isfinite(s);};
            if(!processor.process(processor.context,raw,left,right) ||
               !std::ranges::all_of(left,finite) || !std::ranges::all_of(right,finite))
                return fail(Phase::processorFailed);
            const auto after=phase(id);
            if(after!=Phase::capturing && after!=Phase::stopping) return Feed::ignored;
            wet={left,right};
        }
        if(!writer_->push({p.firstFrame,n,raw,{},wet,{}})) return fail(Phase::writeFailed);
        if(!haveFrames_) {first_=p.firstFrame; haveFrames_=true;}
        end_=p.firstFrame+n;
        return Feed::queued; // committed only after exact close and writer success
    }

    void service(Id id) noexcept {
        if(!id || id!=owner_) return;
        const auto p=phase(id);
        if(writer_ && (p==Phase::capturing || p==Phase::stopping || p==Phase::sealed) &&
           writer_->drain()!=TakeStatus::capturing) retire(id,Phase::writeFailed);
    }

    // Source/timestamp/permission change or explicit abort. A queued stop
    // receipt is no longer publishable if the owning stream faulted before
    // its confirmed shutdown. A normal adapter stop must not report revoke.
    void revoke(Id id) noexcept { retire(id,Phase::revoked); }

    [[nodiscard]] Phase phase(Id id) const noexcept {
        const auto now=gate_.load(std::memory_order_acquire);
        return id && (now>>shift)==id?Phase(now&mask):Phase::idle;
    }

    // The caller has actually quiesced all callbacks/events for THIS lease.
    // Unknown drain keeps ownership and single-recorder exclusion unchanged.
    [[nodiscard]] std::optional<Finished> close(Id id,Drain drained) noexcept {
        if(!id || id!=owner_ || drained!=Drain::closedAndDrained) return {};
        const auto p=phase(id);
        TakeReport outcome{TakeStatus::cancelled,0,{}};
        if(writer_) {
            if(p==Phase::sealed) outcome=writer_->finish(end_);
            else {
                outcome=writer_->cancel();
                if(outcome.status==TakeStatus::cancelled) {
                    if(p==Phase::empty) outcome.status=TakeStatus::noFrames;
                    if(p==Phase::frameGap) outcome.status=TakeStatus::frameGap;
                    if(p==Phase::invalidBlock) outcome.status=TakeStatus::invalidBlock;
                }
            }
        }
        const bool saved=outcome.status==TakeStatus::published;
        if(!saved) {outcome.frames=0; outcome.clippedSamples={};}
        const auto kind=printed_?RecordingKind::rawAndPrintedVocal:RecordingKind::rawOnly;
        const auto receipt=Finished{id,p,outcome,saved?first_:0,saved?end_:0,kind};
        gate_.store(0,std::memory_order_release);
        writer_.reset();
        printed_.reset();
        owner_=0;
        return receipt;
    }

private:
    static constexpr unsigned shift=4;
    static constexpr auto mask=(Id{1}<<shift)-1;
    static constexpr auto maxId=std::numeric_limits<Id>::max()>>shift;
    static_assert(static_cast<unsigned>(Phase::processorFailed)<=mask);
    static_assert(std::atomic<Id>::is_always_lock_free);
    static constexpr Id word(Id id,Phase p) noexcept {return (id<<shift)|static_cast<Id>(p);}
    static bool exact(const Choice& s,const Observation& o) noexcept {
        return s.input && s.incarnation && s.catalog && (s.rate==44100 || s.rate==48000) &&
               s.channels && s.channels<=32 && s.monoChannel<s.channels &&
               o.input==s && o.available && o.existingSystemPermission && o.nativePlanarFloat32;
    }
    void retire(Id id,Phase fault) noexcept {
        if(!id || id>maxId) return;
        auto before=gate_.load(std::memory_order_acquire);
        while((before>>shift)==id && (before&mask)<static_cast<Id>(Phase::revoked)) {
            if(gate_.compare_exchange_weak(before,word(id,fault),std::memory_order_acq_rel)) return;
        }
    }
    struct PrintState {
        explicit PrintState(PrintedVocalProcessor p) noexcept : processor(p) {}
        const PrintedVocalProcessor processor;
        std::array<float,StemTake::maxFrames> left{},right{};
    };
    [[nodiscard]] bool startConfigured(Id id,const std::filesystem::path& destination,
                                      const Observation& fresh,std::shared_ptr<RawTakeSink> rawOnlySink,
                                      std::optional<PrintedVocalProcessor> processor,
                                      std::shared_ptr<PrintedTakeSink> printedSink) noexcept {
        if(!id || id!=owner_ || phase(id)!=Phase::ready) return false;
        if(!exact(selected_,fresh)) {
            retire(id,fresh.existingSystemPermission?Phase::wrongInput:Phase::revoked);
            return false;
        }
        if(processor && (rawOnlySink || !processor->process || processor->sampleRate!=selected_.rate ||
                         processor->latencyFrames!=0u)) return false;
        try {
            namespace fs=std::filesystem;
            if(!destination.is_absolute() || destination.filename().empty() ||
               destination.filename()=="." || destination.filename()=="..") return false;
            const auto root=destination.parent_path();
            std::error_code error;
            const auto resolved=fs::canonical(root,error);
            if(error || resolved!=root || !fs::is_directory(resolved,error) || error) return false;
            auto printed=processor?std::make_unique<PrintState>(*processor):nullptr;
            writer_=std::make_unique<StemTake>(destination,
                TakeConfig{selected_.rate,std::nullopt,{true,false,processor.has_value(),false},false},
                std::move(rawOnlySink),std::move(printedSink));
            printed_=std::move(printed);
            auto before=word(id,Phase::ready);
            if(writer_->status()==TakeStatus::capturing &&
               gate_.compare_exchange_strong(before,word(id,Phase::capturing),std::memory_order_acq_rel)) return true;
            writer_.reset(); // no callback can have acquired this rejected writer
            printed_.reset();
        } catch(...) {}
        return false;
    }

    Id serial_{},owner_{};
    Choice selected_{};
    std::unique_ptr<StemTake> writer_;
    std::unique_ptr<PrintState> printed_;
    // Producer-owned from start until the owner has confirmed quiescence.
    bool haveFrames_{};
    std::uint64_t first_{},end_{};
    std::atomic<Id> gate_{};
};
} // namespace voxgleam::recording::raw_input
