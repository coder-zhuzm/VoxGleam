#pragma once
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
#include "core/recording/windows_folder_acl_observation.hpp"
#include "core/recording/windows_raw_stage.hpp"
#include <atomic>
#include <chrono>

namespace voxgleam::recording::windows_printed_vocal_destination {class Writer;}
namespace voxgleam::recording::windows_destination_identity {
namespace ws=windows_raw_stage;
namespace obs=windows_folder_acl_observation;

// OFF in the product. This candidate has no chooser or capture caller.
// Conventional account-private NTFS scope: other code using the same
// Windows account, administrators and privileged actors are not excluded.
class WindowsPairDevelopmentOwner final {
    using Clock=std::chrono::steady_clock;
    using Tick=Clock::time_point;
    struct Sid {
        alignas(DWORD) std::array<BYTE,SECURITY_MAX_SID_SIZE> data{};
        PSID view() const noexcept {return const_cast<BYTE*>(data.data());}
        static std::optional<Sid> user() noexcept {
            HANDLE raw{};
            if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&raw)) return {};
            detail::Handle token(raw);
            alignas(TOKEN_USER) std::array<std::byte,sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE> got{};
            DWORD size{};
            if(!GetTokenInformation(token.get(),TokenUser,got.data(),static_cast<DWORD>(got.size()),&size) ||
               size<sizeof(TOKEN_USER)) return {};
            const auto sid=reinterpret_cast<const TOKEN_USER*>(got.data())->User.Sid;
            Sid result;
            return sid && IsValidSid(sid) && CopySid(static_cast<DWORD>(result.data.size()),result.view(),sid)
                ?std::optional<Sid>(result):std::nullopt;
        }
    };
    struct Scope final {
        Scope(Directory&& pinned,FileIdentity fid,Sid sid,std::uint64_t generation)
            :root(std::move(pinned)),id(fid),user(sid),owner(detail::currentOwner()),epoch(generation) {}
        bool onOwner() const noexcept try {return owner==detail::currentOwner();} catch(...) {return false;}
        bool activeNow() const noexcept {
            return !revoked.load(std::memory_order_acquire) && onOwner() && root.current()==id;
        }
        Directory root; // owns the retained, read-only ancestor chain throughout
        const FileIdentity id;
        const Sid user;
        const detail::Owner owner;
        const std::uint64_t epoch;
        std::atomic_bool revoked{};
        bool intentMade{}; // serialized owner only
    };
public:
    enum class Action { none, explicitlyApprovedDevelopmentCreation };
    class Intent final {
    public:
        Intent(Intent&&) noexcept=default;
        Intent& operator=(Intent&&) noexcept=default;
        Intent(const Intent&)=delete;Intent& operator=(const Intent&)=delete;
    private:
        friend class WindowsPairDevelopmentOwner;
        Intent(std::shared_ptr<Scope> owner,Tick end) noexcept:owner_(std::move(owner)),expiry_(end){}
        std::shared_ptr<Scope> owner_;
        Tick expiry_;
    };
    // A distinct selection fixture supplies an existing pinned directory.
    // Does not consume, merge with or accept a ReadOnlyFolderReview result.
    static std::unique_ptr<WindowsPairDevelopmentOwner> bind(Directory&& root,
                                                           std::uint64_t epoch) noexcept try {
        const auto id=root.current();
        const auto user=Sid::user();
        if(!epoch || !id || !user || root.chain_.size()<2 ||
           obs::observe(root.chain_.back().get(),*id,user->view()).shape!=obs::Shape::ownerOnlyTestShape) return {};
        return std::unique_ptr<WindowsPairDevelopmentOwner>(new WindowsPairDevelopmentOwner(
            std::make_shared<Scope>(std::move(root),*id,*user,epoch)));
    } catch(...) {return {};}
    ~WindowsPairDevelopmentOwner(){revoke();}
    WindowsPairDevelopmentOwner(const WindowsPairDevelopmentOwner&)=delete;
    WindowsPairDevelopmentOwner& operator=(const WindowsPairDevelopmentOwner&)=delete;
    void revoke() noexcept {scope_->revoked.store(true,std::memory_order_release);}
    [[nodiscard]] std::optional<Intent> authorize(Action action,std::uint64_t epoch) noexcept {
        if(action!=Action::explicitlyApprovedDevelopmentCreation || epoch!=scope_->epoch ||
           !scope_->activeNow() || scope_->intentMade) return {};
        scope_->intentMade=true;
        return Intent(scope_,Clock::now()+std::chrono::seconds(5));
    }

    // Pin a write-capable parent for one state transition only. No general
    // write handle leaves this owner; only the controlled writer consumes it.
    class Lease final {
    public:
        Lease(Lease&&) noexcept=default;
        Lease& operator=(Lease&&) noexcept=default;
        Lease(const Lease&)=delete;Lease& operator=(const Lease&)=delete;
    private:
        friend class WindowsPairDevelopmentOwner;
        friend class voxgleam::recording::windows_printed_vocal_destination::Writer;
        Lease(std::shared_ptr<Scope> s,detail::Handle h,Tick until) noexcept
            :scope_(std::move(s)),parent_(std::move(h)),expiry_(until) {}
        bool live() const noexcept {
            return scope_ && parent_ && scope_->activeNow() &&
                obs::observe(parent_.get(),scope_->id,scope_->user.view()).shape==
                    obs::Shape::ownerOnlyTestShape && scope_->activeNow();
        }
        std::shared_ptr<Scope> scope_;
        detail::Handle parent_;
        Tick expiry_;
    };
    [[nodiscard]] std::optional<Lease> take(Intent&& intent,std::uint64_t epoch) noexcept {
        auto chosen=std::exchange(intent.owner_,{});
        if(!chosen || chosen!=scope_ || chosen->epoch!=epoch || Clock::now()>intent.expiry_ ||
           !chosen->activeNow()) return {};
        auto& root=chosen->root;
        const auto n=root.chain_.size();
        // Relative to the still-held object's own parent and leaf; compare
        // identity against the read pin. Never open a stored absolute path.
        auto granted=detail::openChild(root.open_,root.chain_[n-2].get(),root.leaf_,
            detail::readDirectory|READ_CONTROL|FILE_ADD_SUBDIRECTORY);
        Lease result(std::move(chosen),std::move(granted),intent.expiry_);
        if(!result.live() || Clock::now()>result.expiry_) return {};
        return result;
    }
private:
    explicit WindowsPairDevelopmentOwner(std::shared_ptr<Scope> state) noexcept:scope_(std::move(state)) {}
    std::shared_ptr<Scope> scope_;
};
}
#endif
