#pragma once

#include "core/rack/backing_playback.hpp"
#include "core/rack/wasapi_catalog.hpp"
#include <cstring>

namespace voxgleam::rack::wasapi::backing {

// A dedicated monitor-lab backing lane. The common WAV revision loader and
// BackingTransport are reused; no StreamSession/shared-clock ticket is forged.
// Controller worker selects PCM; native owner binds/renders/closes; the control
// thread may acknowledge Play or revoke it without mutating PCM. Each instance
// is one file revision and one route only. No audio, device or UI API here.
enum class State : Id { selected, warming, ready, playing, closing, released, quarantined };
enum class PlayConsent { absent, explicitPlay };
struct Review { Id asset{},fence{}; bool operator==(const Review&) const=default; };
struct Status { State state{}; std::size_t frame{}; bool pcmHeld{}; }; // last confirmed submitted frame
struct Witness {
    Id epoch{},block{}; // exact existing render generation and one candidate ticket
    std::wstring_view capture,playback;
    unsigned rate{},frames{};
};
struct Stamp {
    Id block{},fence{};
    bool mixed{}; // if true and finalCheck fails the entire native packet is dropped/zeroed
};

class Lane final {
public:
    // Canonical prepared PCM moves on success only. The selection's exact
    // SourceRevision must be rechecked by the controller before this commit.
    [[nodiscard]] static std::shared_ptr<Lane> select(PreparedRackBacking& file,
                                                      const app::SourceRevision& selected) {
        if(file.revision!=selected || file.audio.left.empty() ||
           file.audio.left.size()!=file.audio.right.size() ||
           file.audio.left.size()>backingLimitFrames ||
           (file.audio.rate!=44100 && file.audio.rate!=48000)) return {};
        const Id asset=issueAsset();
        if(!asset) return {};
        auto lane=std::shared_ptr<Lane>(new Lane(asset));
        lane->pcm_.emplace(std::move(file.audio));
        lane->resident_.store(true,std::memory_order_release);
        return lane;
    }
    Lane(const Lane&)=delete;
    Lane& operator=(const Lane&)=delete;

    [[nodiscard]] Status status() const noexcept {
        return {phase(gate_.load(std::memory_order_acquire)),cursor_.load(std::memory_order_acquire),
                resident_.load(std::memory_order_acquire)};
    }
    [[nodiscard]] std::optional<Review> reviewPlay() const noexcept {
        const auto state=gate_.load(std::memory_order_acquire);
        if(phase(state)!=State::ready) return {};
        return Review{asset_,state};
    }
    [[nodiscard]] bool play(Review ack,PlayConsent consent) noexcept {
        if(consent!=PlayConsent::explicitPlay || ack.asset!=asset_ || phase(ack.fence)!=State::ready)
            return false;
        return transition(ack.fence,State::playing);
    }
    // Prevent the same review being replayed even if Play was not accepted.
    // The callback resets its cursor at the next verified packet boundary.
    void stop() noexcept {
        Id word=gate_.load(std::memory_order_acquire);
        for(;;) {
            if(phase(word)!=State::ready && phase(word)!=State::playing) return;
            const auto next=nextGate(word,State::ready);
            if(gate_.compare_exchange_weak(word,next,std::memory_order_acq_rel)) return;
        }
    }

    // Call on the already authorized native owner after exact endpoints,
    // shared format and scope have been revalidated. This is not a play
    // approval and doesn't authorize the native stream.
    [[nodiscard]] bool bind(Id epoch,const MetadataBinding& endpoints,unsigned rate,unsigned frames) {
        if(!epoch || phase(gate_.load(std::memory_order_acquire))!=State::selected || !pcm_ ||
           pcm_->rate!=rate || endpoints.captureIdForNativeBinding().empty() ||
           endpoints.playbackIdForNativeBinding().empty() || (frames!=128 && frames!=256)) return false;
        bound_.emplace(endpoints); // can allocate; never called from a callback
        epoch_=epoch; rate_=rate; frames_=frames;
        if(!transport_.attach(*pcm_,rate)) { bound_.reset();epoch_=0;return false; }
        gate_.store(pack(1,State::warming),std::memory_order_release);
        return true;
    }

    // Called ONLY after the existing shadow owner approved a fresh qualified
    // native packet. Mono/stereo source is already normalized by common
    // staging. Writes into the existing bounded interleaved monitor packet.
    // Same serialized native worker owns both this step and release.
    [[nodiscard]] Stamp mix(const Witness& live,std::span<std::byte> interleaved) noexcept {
        if(live.epoch!=epoch_ || !epoch_) return {};
        if(!matches(live) || pendingBlock_ || !live.block || live.block<=lastBlock_ ||
           interleaved.size()!=static_cast<std::size_t>(frames_)*2*sizeof(float)) {
            revoke(live.epoch); return {};
        }
        lastBlock_=live.block;
        const auto word=gate_.load(std::memory_order_acquire);
        if(phase(word)==State::closing || phase(word)==State::quarantined || phase(word)==State::released)
            return {};
        pendingBlock_=live.block; finalized_=false;
        if(word!=applied_) {
            transport_.stop();
            cursor_.store(0,std::memory_order_release);
            applied_=word;
            if(phase(word)==State::playing && !transport_.play()) { revoke(live.epoch);return {}; }
        }
        if(phase(word)!=State::playing) return {live.block,word,false};
        auto l=std::span(left_).first(frames_),r=std::span(right_).first(frames_);
        const auto block=transport_.produce(l,r);
        if(!block.ok) { revoke(live.epoch);return {}; }
        // Validate both lanes and mic before modifying any native bytes.
        for(std::size_t i=0;i<frames_;++i) {
            float samples[2];
            std::memcpy(samples,interleaved.data()+i*sizeof samples,sizeof samples);
            if(!(std::abs(samples[0])<=peak && std::abs(samples[1])<=peak &&
                 std::isfinite(l[i]) && std::isfinite(r[i]))) {
                revoke(live.epoch);return {};
            }
        }
        if(!matches(live) || gate_.load(std::memory_order_acquire)!=word) return {live.block,word,false};
        for(std::size_t i=0;i<frames_;++i) {
            float samples[2];
            auto* p=interleaved.data()+i*sizeof samples;
            std::memcpy(samples,p,sizeof samples);
            samples[0]=std::clamp(samples[0]+gain*std::clamp(l[i],-1.f,1.f),-peak,peak);
            samples[1]=std::clamp(samples[1]+gain*std::clamp(r[i],-1.f,1.f),-peak,peak);
            std::memcpy(p,samples,sizeof samples);
        }
        return {live.block,word,block.produced!=0};
    }
    [[nodiscard]] bool finalCheck(const Witness& live,Stamp stamp) noexcept {
        if(!stamp.block || stamp.block!=pendingBlock_ || stamp.block!=live.block ||
           finalized_ || !matches(live)) return false;
        finalized_=true; // consumes this packet even on a late Stop
        return readyToRelease(live,stamp);
    }
    // After the outer WASAPI QPC/lease recheck, check the control fence again
    // immediately before the SDK call. The OS may still hold an older packet.
    [[nodiscard]] bool readyToRelease(const Witness& live,Stamp stamp) const noexcept {
        return stamp.block && stamp.block==pendingBlock_ && stamp.block==live.block &&
               finalized_ && matches(live) &&
               (!stamp.mixed || (phase(stamp.fence)==State::playing &&
                                 gate_.load(std::memory_order_acquire)==stamp.fence));
    }
    void finished(const Witness& live,Stamp stamp,bool accepted,bool submitted) noexcept {
        if(live.epoch!=epoch_ || !epoch_) return;
        if(!accepted || !matches(live)) { revoke(live.epoch);return; }
        if(!stamp.block || stamp.block!=live.block || stamp.block!=pendingBlock_ || !finalized_) {
            revoke(live.epoch);return;
        }
        pendingBlock_=0; finalized_=false;
        if(!submitted) return;
        if(stamp.mixed) cursor_.store(transport_.position(),std::memory_order_release);
        const auto word=gate_.load(std::memory_order_acquire);
        if(phase(word)==State::warming) (void)transition(word,State::ready);
        else if(phase(word)==State::playing && word==stamp.fence && !transport_.playing())
            (void)transition(word,State::ready); // explicit review to replay after EOF
    }

    // Native owner only. Silence future packets without releasing anything.
    void revoke(Id epoch) noexcept {
        if(!epoch || epoch!=epoch_) return;
        const auto word=gate_.load(std::memory_order_acquire);
        // The owner has sole access to transport and terminal state. A
        // concurrent control CAS to Play/Stop cannot restore this gate.
        if(phase(word)!=State::closing && phase(word)!=State::quarantined && phase(word)!=State::released)
            gate_.store(nextGate(word,State::closing),std::memory_order_release);
        transport_.stop(); pendingBlock_=0; finalized_=false;
        cursor_.store(0,std::memory_order_release);
        std::fill(left_.begin(),left_.end(),0.f); std::fill(right_.begin(),right_.end(),0.f);
    }
    // Only the existing WASAPI owner can attest Stop + Reset + all services
    // released. Unknown retains PCM unchanged, failure quarantines the lane.
    [[nodiscard]] bool closed(Id epoch,CloseReceipt receipt) noexcept {
        if(!epoch || epoch!=epoch_ || phase(gate_.load(std::memory_order_acquire))!=State::closing)
            return false;
        const auto word=gate_.load(std::memory_order_relaxed);
        if(receipt==CloseReceipt::failed) gate_.store(nextGate(word,State::quarantined),std::memory_order_release);
        if(receipt!=CloseReceipt::closedAndDrained) return false;
        transport_.detach(); bound_.reset(); pcm_.reset();
        resident_.store(false,std::memory_order_release);
        gate_.store(nextGate(word,State::released),std::memory_order_release);
        return true;
    }

private:
    explicit Lane(Id asset) noexcept :asset_(asset) {}
    static_assert(std::atomic<Id>::is_always_lock_free);
    static_assert(std::atomic<std::size_t>::is_always_lock_free);
    static constexpr Id shift=4, mask=(Id{1}<<shift)-1, limit=std::numeric_limits<Id>::max()>>shift;
    static constexpr float peak=.125f,gain=.0625f; // combined sample peak; preserve ear-lab limit
    static constexpr State phase(Id word) noexcept { return static_cast<State>(word&mask); }
    static constexpr Id pack(Id revision,State state) noexcept { return (revision<<shift)|static_cast<Id>(state); }
    static constexpr Id nextGate(Id word,State state) noexcept {
        const auto revision=word>>shift;
        if(revision==limit)
            return pack(limit,state==State::released||state==State::quarantined ? state : State::closing);
        return pack(revision+1,state);
    }
    bool transition(Id word,State wanted) noexcept {
        const auto next=nextGate(word,wanted);
        return gate_.compare_exchange_strong(word,next,std::memory_order_acq_rel) && phase(next)==wanted;
    }
    static Id issueAsset() noexcept {
        static std::atomic<Id> last{};
        auto before=last.load(std::memory_order_relaxed);
        while(before!=std::numeric_limits<Id>::max()) {
            if(last.compare_exchange_weak(before,before+1,std::memory_order_relaxed)) return before+1;
        }
        return {};
    }
    [[nodiscard]] bool matches(const Witness& w) const noexcept {
        return bound_ && w.epoch==epoch_ && w.frames==frames_ && w.rate==rate_ &&
               !w.capture.empty() && !w.playback.empty() &&
               w.capture==bound_->captureIdForNativeBinding() && w.playback==bound_->playbackIdForNativeBinding();
    }

    const Id asset_;
    std::optional<BackingAudio> pcm_;
    std::optional<MetadataBinding> bound_;
    BackingTransport transport_;
    std::array<float,256> left_{},right_{};
    Id epoch_{},lastBlock_{},applied_{},pendingBlock_{};
    bool finalized_{};
    unsigned rate_{},frames_{};
    std::atomic<Id> gate_{pack(0,State::selected)};
    std::atomic<std::size_t> cursor_{};
    std::atomic<bool> resident_{};
};
} // namespace voxgleam::rack::wasapi::backing
