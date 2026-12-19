// SPDX-License-Identifier: MIT
#pragma once

#include "core/recording/windows_reviewed_pair_fixture_gate.hpp"
#include "core/recording/windows_pair_publication_receipt.hpp"
#include <utility>

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
#include "core/recording/windows_printed_vocal_destination.hpp"
#endif

namespace voxgleam::recording::windows_reviewed_pair_writer_fixture {
namespace reviewed=windows_reviewed_pair_fixture_gate;
namespace publication=windows_pair_publication;

// An independent, explicit create action from the owner of the held folder
// selection. A read-only ACL observation or the Record button is not this.
class Session;
class CreatePress final {
public:
    CreatePress(const reviewed::ChosenFolder& observed,bool explicitlyConfirmed)
      :observed_(observed),available_(explicitlyConfirmed){}
    CreatePress(const CreatePress&)=delete;
    CreatePress& operator=(const CreatePress&)=delete;
private:
    friend class Session;
    [[nodiscard]] bool consume(const reviewed::ChosenFolder& expected) noexcept {
        return std::exchange(available_,false) && observed_.view && observed_.chooser &&
            observed_.explicitCreate && observed_.epoch && observed_.view==expected.view &&
            observed_.chooser==expected.chooser && observed_.explicitCreate==expected.explicitCreate &&
            observed_.epoch==expected.epoch && observed_.volume==expected.volume &&
            observed_.folderId==expected.folderId && observed_.leaf==expected.leaf;
    }
    const reviewed::ChosenFolder observed_;
    bool available_;
};

namespace detail {
struct FolderId {
    std::uint64_t volume{};
    std::array<std::uint8_t,16> file{};
    friend bool operator==(const FolderId&,const FolderId&)=default;
};

[[nodiscard]] inline FolderId identity(const reviewed::ChosenFolder& folder) noexcept {
    return {folder.volume,folder.folderId};
}

// Injected test backends must be bound to one pinned object, never resolve
// an ambient selection or a stored path. Only revoke() may cross threads.
class Admission {
public:
    virtual ~Admission()=default;
    virtual FolderId pinnedIdentity() const noexcept=0;
    virtual std::shared_ptr<PrintedTakeSink> begin(const reviewed::ChosenFolder&,unsigned) noexcept=0;
    // Idempotent, synchronous publication veto of this exact writer scope.
    virtual void revoke() noexcept=0;
    virtual publication::Receipt writerReceipt() const noexcept {return {};}
};

class Destination final : public reviewed::Destination {
public:
    Destination(std::shared_ptr<const reviewed::ChosenFolder> folder,unsigned rate,
                std::shared_ptr<Admission> pinned) noexcept
      :folder_(std::move(folder)),rate_(rate),pinned_(std::move(pinned)){}

    bool current() const noexcept override {
        return !revoked_.load(std::memory_order_acquire);
    }
    std::shared_ptr<const reviewed::ChosenFolder> currentChoice() const noexcept override {
        return current()?folder_:nullptr;
    }
    std::shared_ptr<PrintedTakeSink> consume(unsigned rate) noexcept override {
        if(!current() || rate_!=rate || used_ || pinned_->pinnedIdentity()!=identity(*folder_)) return {};
        used_=true; // failed admission cannot be retried via the same selection
        auto sink=pinned_->begin(*folder_,rate);
        if(current()) return sink;
        if(sink) sink->abandon();
        return {};
    }
    void revokePublication() noexcept override {
        revoked_.store(true,std::memory_order_release);
        // Always call, even if another thread already set revoked_. Returning
        // cannot race ahead of the other caller flipping the writer's veto.
        pinned_->revoke();
    }
    [[nodiscard]] publication::Receipt writerReceipt() const noexcept {return pinned_->writerReceipt();}
private:
    const std::shared_ptr<const reviewed::ChosenFolder> folder_;
    const unsigned rate_;
    const std::shared_ptr<Admission> pinned_;
    std::atomic_bool revoked_{};
    bool used_{}; // serialized worker only
};

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
namespace id=windows_destination_identity;
namespace disk=windows_printed_vocal_destination;

class NativeAdmission final : public Admission {
public:
    [[nodiscard]] static std::shared_ptr<NativeAdmission> create(
        id::Directory&& authorized,const reviewed::ChosenFolder& expected) noexcept try {
        const auto actual=authorized.current();
        if(!actual || (FolderId{actual->volume,actual->file})!=identity(expected) ||
           !id::detail::safeComponent(expected.leaf) || expected.leaf.front()==L'.' ||
           expected.leaf.size()>64) return {};
        // The already-pinned same local object must have the existing strict
        // owner-only ACL. No widening, re-selection, or path reopen here.
        auto pin=id::WindowsPairDevelopmentOwner::bind(std::move(authorized),expected.epoch);
        if(!pin) return {};
        return std::shared_ptr<NativeAdmission>(new NativeAdmission(std::move(pin),expected));
    } catch(...) {return {};}

    FolderId pinnedIdentity() const noexcept override {return identity(selected_);}
    std::shared_ptr<PrintedTakeSink> begin(const reviewed::ChosenFolder& request,unsigned rate) noexcept override {
        if(request.view!=selected_.view || request.chooser!=selected_.chooser ||
           request.explicitCreate!=selected_.explicitCreate || request.epoch!=selected_.epoch ||
           request.leaf!=selected_.leaf || identity(request)!=identity(selected_)) return {};
        using Outer=id::WindowsPairDevelopmentOwner;
        auto grant=pin_->authorize(Outer::Action::explicitlyApprovedDevelopmentCreation,selected_.epoch);
        if(!grant) return {};
        auto once=pin_->take(std::move(*grant),selected_.epoch);
        return once?disk::Writer::begin(std::move(*once),selected_.leaf,rate,witness_):nullptr;
    }
    void revoke() noexcept override {pin_->revoke();} // directly flips the exact retained native lease
    publication::Receipt writerReceipt() const noexcept override {return witness_->read();}
private:
    NativeAdmission(std::unique_ptr<id::WindowsPairDevelopmentOwner> pin,const reviewed::ChosenFolder& selected)
        :pin_(std::move(pin)),selected_(selected){}
    const std::unique_ptr<id::WindowsPairDevelopmentOwner> pin_;
    const reviewed::ChosenFolder selected_;
    const std::shared_ptr<publication::Witness> witness_=std::make_shared<publication::Witness>();
};
#endif

using WorkerToken=std::shared_ptr<const bool>;
inline const WorkerToken& thisWorker() {
    static thread_local const auto token=std::make_shared<const bool>(true);
    return token;
}
}

// Just a device-free composition of the existing reviewed fixture gate and
// writer. The same serialized owner binds, runs and drains. Retire (revocation,
// chooser reselect/back, policy/view change) through revoke() before handing
// control to any newer choice. A stale callback must retain its old Session;
// no API rebinds to the current UI selection or opens any native transport.
class Session final {
public:
    using Scope=reviewed::ChosenFolder;
    Session(const Session&)=delete;
    Session& operator=(const Session&)=delete;
    ~Session() {revoke();}

    [[nodiscard]] static std::unique_ptr<Session> bindInjectedFixture(
        std::shared_ptr<reviewed::SourceAuthority> source,std::shared_ptr<const reviewed::ReviewedInput> input,
        const Scope& exactFolder,CreatePress& press,std::shared_ptr<detail::Admission> pin) noexcept try {
        if(!press.consume(exactFolder)) return {};
        return compose(std::move(source),std::move(input),std::make_shared<const Scope>(exactFolder),std::move(pin));
    } catch(...) {return {};}

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
    // The caller already owns the chosen Directory from its private selection
    // worker. The display-only review object and its path never enter here.
    [[nodiscard]] static std::unique_ptr<Session> bindNativeFixture(
        std::shared_ptr<reviewed::SourceAuthority> source,std::shared_ptr<const reviewed::ReviewedInput> input,
        const Scope& exactFolder,CreatePress& press,detail::id::Directory&& authorized) noexcept try {
        if(!press.consume(exactFolder)) return {};
        const auto frozen=std::make_shared<const Scope>(exactFolder);
        auto pin=detail::NativeAdmission::create(std::move(authorized),*frozen);
        return compose(std::move(source),std::move(input),frozen,std::move(pin));
    } catch(...) {return {};}
#endif

    [[nodiscard]] reviewed::pair::Result runFixture(const std::shared_ptr<reviewed::in::Port>& port,
        reviewed::pair::Printer& printer,bool explicitPress) noexcept {
        if(!onWorker() || !port || !port->pathOnlyFixture()) return {reviewed::in::Status::blocked};
        return owner_->runFixture(port,printer,explicitPress);
    }
    [[nodiscard]] bool retryDiscardAfterDrain() noexcept {
        return onWorker() && owner_->retryDiscardAfterDrain();
    }
    // This is only the writer's exact evidence, not a permission recheck or
    // proof of native Stop/drain. A foreign thread or unknown boundary does
    // not get inferred "no rename" from the legacy status.
    [[nodiscard]] publication::Receipt writerReceipt() const noexcept {
        return onWorker()?destination_->writerReceipt():publication::Receipt{};
    }
    void stop() noexcept {owner_->stop();}
    void revoke() noexcept {
        destination_->revokePublication();
        owner_->revoke();
    }
private:
    Session(std::shared_ptr<detail::Destination> dest,std::unique_ptr<reviewed::Owner> owner)
      :worker_(detail::thisWorker()),destination_(std::move(dest)),owner_(std::move(owner)){}
    [[nodiscard]] bool onWorker() const noexcept try {return worker_==detail::thisWorker();} catch(...) {return false;}
    [[nodiscard]] static std::unique_ptr<Session> compose(
        std::shared_ptr<reviewed::SourceAuthority> source,std::shared_ptr<const reviewed::ReviewedInput> input,
        std::shared_ptr<const Scope> frozen,std::shared_ptr<detail::Admission> pin) {
        if(!source || !input || !pin || pin->pinnedIdentity()!=detail::identity(*frozen)) return {};
        auto dest=std::make_shared<detail::Destination>(frozen,input->issued.sameOffer.input.rate,std::move(pin));
        auto owner=reviewed::Owner::bindFixture(std::move(source),std::move(input),dest,frozen);
        if(!owner) return {};
        return std::unique_ptr<Session>(new Session(std::move(dest),std::move(owner)));
    }
    const detail::WorkerToken worker_;
    const std::shared_ptr<detail::Destination> destination_;
    const std::unique_ptr<reviewed::Owner> owner_;
};
} // namespace voxgleam::recording::windows_reviewed_pair_writer_fixture
