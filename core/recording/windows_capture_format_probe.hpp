#pragma once
#include "core/recording/windows_input_handoff.hpp"
#include <bit>
#include <stop_token>
#include <thread>

namespace voxgleam::recording::windows_capture_format {
namespace ho=windows_input_handoff;
using Id=ho::Id;

enum class Sample { unknown, float32 };
struct Mix {
    unsigned rate{},channels{},bytesPerFrame{},bits{};
    std::uint32_t channelMask{};
    Sample sample{};
    friend bool operator==(const Mix&,const Mix&)=default;
    [[nodiscard]] bool supported() const noexcept {
        return (rate==44100 || rate==48000) && sample==Sample::float32 && bits==32 &&
            channels && channels<=32 && bytesPerFrame==channels*sizeof(float) &&
            channelMask && !(channelMask&~0x3ffffu) &&
            static_cast<unsigned>(std::popcount(channelMask))==channels;
    }
};

// Borrowed selection and liveness from the native authority. The generation
// changes on any release/replacement even when path and format are unchanged.
// "uninitialized" is a fact from that authority, not inferred from HRESULT.
struct Current {
    std::wstring_view exactInterface;
    Id authorization{},catalog{},incarnation{},clientGeneration{},viewRevision{};
    bool retainedExactCapture{},uninitialized{};
};
class Port {
public:
    virtual ~Port()=default;
private:
    friend class Probe;
    [[nodiscard]] virtual Current current() const noexcept=0;
    [[nodiscard]] virtual std::optional<Mix> readMixFormat() noexcept=0;
};

struct Press { Id gesture{},viewRevision{}; bool explicitAction{}; };
enum class Status { blocked, missingGesture, stale, denied, cancelled, unavailable, formatRejected, ready };
struct Info {
    Id review{}; // UI can show and hold only this ticket and format
    Mix format;
};
struct Read {
    Status status{Status::blocked};
    std::optional<Info> proof;
};
struct RecordFormat {
    raw_input::Choice input; // exact chosen channel, never chosen from default
    Mix mix;
    Id authorization{},policyRevision{},clientGeneration{};
};

// No constructor can obtain a client or prompt. Producer supplies an
// already-retained and separately authorized exact input on this owner
// thread. Port and policy outlive Probe. All operations are serialized on
// that same thread; receipts must NOT be treated as COM transfer authority.
class Probe final {
public:
    Probe(Port& port,ho::Lease grant,ho::PermissionSource& privacy,Id policyRevision,
          Id clientGeneration,bool enableCandidate=false)
        : port_(port),grant_(std::move(grant)),privacy_(privacy),policyRevision_(policyRevision),
          generation_(clientGeneration),enabled_(enableCandidate) {}
    Probe(const Probe&)=delete;
    Probe& operator=(const Probe&)=delete;

    [[nodiscard]] Read review(Press press,std::stop_token cancel={}) noexcept {
        if(!owner() || !enabled_) return {};
        if(!action(press)) return {Status::missingGesture,{}};
        saved_.reset(); // new explicit review retires all previous proof
        if(const auto status=admit(press.viewRevision,cancel);status!=Status::ready) return {status,{}};
        const auto format=port_.readMixFormat();
        if(const auto status=admit(press.viewRevision,cancel);status!=Status::ready) return {status,{}};
        if(!format) return {Status::unavailable,{}};
        const auto& selected=grant_.sameOffer.input;
        if(!format->supported() || (selected.rate && selected.rate!=format->rate) ||
           (selected.channels && selected.channels!=format->channels)) return {Status::formatRejected,{}};
        saved_=Info{press.gesture,*format};
        return {Status::ready,saved_};
    }

    // Invoke on a *distinct* explicit Record action, with an explicitly
    // selected zero-based channel. This consumes only the typed proof. It
    // does not transfer, initialize or start a client. Caller still needs a
    // real transported client with ownership proof on its native apartment.
    [[nodiscard]] std::optional<RecordFormat> forRecord(Press press,Id reviewTicket,
                std::optional<unsigned> reviewedChannel,std::stop_token cancel={}) noexcept {
        if(!owner() || !enabled_ || !action(press)) return {};
        const auto same=std::exchange(saved_,std::nullopt); // one use even on failed revalidation
        if(!same || reviewTicket!=same->review || !reviewedChannel || *reviewedChannel>=same->format.channels ||
           admit(press.viewRevision,cancel)!=Status::ready) return {};
        const auto current=port_.readMixFormat();
        if(!current || *current!=same->format || admit(press.viewRevision,cancel)!=Status::ready) return {};
        auto input=grant_.sameOffer.input;
        input.rate=current->rate;
        input.channels=current->channels;
        input.monoChannel=*reviewedChannel;
        return RecordFormat{input,*current,grant_.sameOffer.nonce,policyRevision_,generation_};
    }

    void withdraw() noexcept { if(owner()) {saved_.reset(); withdrawn_=true;} }

private:
    [[nodiscard]] bool owner() const noexcept {return owner_==std::this_thread::get_id();}
    [[nodiscard]] bool action(Press press) noexcept {
        if(!press.explicitAction || !press.viewRevision || !press.gesture || press.gesture<=lastGesture_) return false;
        lastGesture_=press.gesture;
        return true;
    }
    [[nodiscard]] Status admit(Id view,std::stop_token cancel) const noexcept {
        if(cancel.stop_requested()) return Status::cancelled;
        if(withdrawn_) return Status::stale;
        const auto& offer=grant_.sameOffer;
        const auto path=offer.target.pathForActivation();
        if(path.empty() || !generation_ || !offer.input.input || !offer.input.catalog ||
           !offer.input.incarnation || !offer.nonce) return Status::stale;
        const auto state=port_.current();
        if(!state.retainedExactCapture || !state.uninitialized || state.exactInterface!=path ||
           state.authorization!=offer.nonce || state.catalog!=offer.input.catalog ||
           state.incarnation!=offer.input.incarnation || state.clientGeneration!=generation_ ||
           state.viewRevision!=view) return Status::stale;
        if(!policyRevision_ || !grant_.currentAccess || grant_.currentAccess->load()!=ho::Access::allowed)
            return Status::denied;
        const auto evidence=privacy_.read(offer);
        if(evidence.policyRevision!=policyRevision_ || !ho::verifies(offer,evidence)) return Status::denied;
        return Status::ready;
    }
    Port& port_;
    const ho::Lease grant_;
    ho::PermissionSource& privacy_;
    const std::thread::id owner_=std::this_thread::get_id();
    const Id policyRevision_,generation_;
    const bool enabled_;
    std::optional<Info> saved_;
    Id lastGesture_{};
    bool withdrawn_{};
};

}
