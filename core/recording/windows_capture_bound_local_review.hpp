#pragma once
#if defined(VOXGLEAM_COMPILE_WINDOWS_CAPTURE_BOUND_REVIEW_FIXTURE)
#include "core/recording/windows_capture_live_inventory.hpp"
#include "core/recording/windows_mic_consent_candidate.hpp"

namespace voxgleam::recording::windows_capture_bound_local_review {
namespace consent=windows_mic_consent;
namespace inventory=windows_capture_live_inventory;

namespace detail {
using Owner=std::shared_ptr<const bool>;
inline const Owner& caller() {
    static thread_local const auto token=std::make_shared<const bool>(true);
    return token;
}

// One serialized developer/fixture owner. A view must call present on each
// departure, row/peer change and re-entry; visits are monotonic, not names
// or repeated menu indices. This class does not actuate, manufacture system
// permission or tie a snapshot to an OS-issued device permission.
template<class Selection>
class BoundLocalReview final {
public:
    struct Visit { consent::Context scope; consent::Id ownerVisit{}; Selection row; };
    explicit BoundLocalReview(consent::ReadClock clock=&std::chrono::steady_clock::now)
        :owner_(caller()),ledger_(clock) {}

    void present(std::optional<Visit> next) noexcept try {
        if(!owner()) return;
        if(current_ && next && current_->scope==next->scope &&
           current_->ownerVisit==next->ownerVisit && current_->row.sameLiveSelection(next->row)) return;
        current_.reset();
        bound_.reset(); // publish replacement before a possibly reentrant COM teardown
        if(next && next->scope.complete() && next->ownerVisit>latest_ && next->row.live()) {
            latest_=next->ownerVisit;
            current_=std::make_shared<const Visit>(std::move(*next));
        }
        ledger_.leave();
    } catch(...) {
        retire();
    }

    [[nodiscard]] std::optional<consent::Gesture> beginRequest(bool explicitPress) {
        if(!owner() || !explicitPress || !current_ || !current_->row.live()) return {};
        const auto exact=current_;
        bound_=exact; // before first permission gesture is minted, not after approval
        ledger_.enter(exact->scope);
        if(!still(exact)) return {};
        auto result=ledger_.explicitPress(exact->scope,true);
        return still(exact)?result:std::nullopt;
    }
    [[nodiscard]] bool submitRequest(const consent::Gesture& click,std::unique_ptr<consent::Port> source) noexcept {
        if(!owner()) return false;
        const auto exact=bound_;
        if(!exact) return false; // a premature action cannot clear a selected row
        if(!still(exact)) {retire();return false;}
        const auto requested=ledger_.submit(click,exact->scope,std::move(source));
        if(!still(exact)) {retireExpired(exact);return false;}
        return requested;
    }
    void tick() noexcept {
        if(!owner()) return;
        if(bound_ && !still(bound_)) retire();
        ledger_.tick(); // still retire a native pending request when observation is no longer current
        if(bound_ && !still(bound_)) retire();
    }
    [[nodiscard]] std::optional<consent::LocalReviewGesture> beginReview(bool explicitPress) {
        if(!owner() || !explicitPress) return {};
        const auto exact=bound_;
        if(!exact) return {};
        if(!still(exact)) {retire();return {};}
        auto result=ledger_.explicitLocalReviewPress(exact->scope,true);
        return still(exact)?result:std::nullopt;
    }
    template<class Reader>
    [[nodiscard]] consent::LocalReviewResult finishReview(const consent::LocalReviewGesture& click,Reader&& read) noexcept {
        if(!owner()) return consent::LocalReviewResult::stale;
        const auto exact=bound_;
        if(!exact) return consent::LocalReviewResult::stale;
        if(!still(exact)) {retire();return consent::LocalReviewResult::stale;}
        static_assert(noexcept(read(ledger_,click,exact->scope)));
        const auto observed=read(ledger_,click,exact->scope);
        if(!still(exact)) {retireExpired(exact);return consent::LocalReviewResult::stale;}
        return observed;
    }
    void cancelReview() noexcept {if(owner()) ledger_.cancelLocalReview();}
#if defined(VOXGLEAM_COMPILE_WINDOWS_CAPTURE_EXACT_DIAGNOSTIC)
    // Under the separate diagnostic profile only. Does not return a port or
    // a permit: the second read must still use the current retained Ledger.
    using RetainedVisit=std::shared_ptr<const Visit>;
    [[nodiscard]] consent::Phase consentPhase() const noexcept {return ledger_.phase();}
    [[nodiscard]] RetainedVisit currentBound() const noexcept {
        return owner() && still(bound_) ? bound_ : nullptr;
    }
    template<class Reader>
    [[nodiscard]] bool recheck(const RetainedVisit& exact,Reader&& read) noexcept {
        static_assert(noexcept(read(ledger_,exact->scope)));
        return owner() && still(exact) && read(ledger_,exact->scope) && still(exact);
    }
#endif
private:
    [[nodiscard]] bool owner() const noexcept try {return caller()==owner_;} catch(...) {return false;}
    [[nodiscard]] bool still(const std::shared_ptr<const Visit>& exact) const noexcept {
        return exact && current_==exact && bound_==exact && exact->row.live();
    }
    void retireExpired(const std::shared_ptr<const Visit>& exact) noexcept {
        // A reentrant replacement already invalidated the old ledger scope.
        // Never tear down an independently installed newer visit here.
        if(bound_==exact) retire();
    }
    void retire() noexcept {
        current_.reset();
        bound_.reset();
        ledger_.leave();
    }
    const Owner owner_;
    consent::Id latest_{};
    std::shared_ptr<const Visit> current_,bound_;
    consent::Ledger ledger_;
};
}

#ifdef _WIN32
// The facade can only take a typed selection from the actual NativeWatch.
// Generic injected ports cannot pass completeNativeLocalReview's native
// source check. This has no mount, no activation, and no path access.
class NativeBoundLocalReview final {
    using Model=detail::BoundLocalReview<inventory::NativeSelection>;
public:
    using Visit=Model::Visit;
    void present(std::optional<Visit> next) noexcept {model_.present(std::move(next));}
    [[nodiscard]] std::optional<consent::Gesture> beginRequest(bool explicitPress) {
        return model_.beginRequest(explicitPress);
    }
    [[nodiscard]] bool submitRequest(const consent::Gesture& click,std::unique_ptr<consent::Port> source) noexcept {
        return model_.submitRequest(click,std::move(source));
    }
    void tick() noexcept {model_.tick();}
    [[nodiscard]] std::optional<consent::LocalReviewGesture> beginReview(bool explicitPress) {
        return model_.beginReview(explicitPress);
    }
    [[nodiscard]] consent::LocalReviewResult finishReview(const consent::LocalReviewGesture& click) noexcept {
        return model_.finishReview(click,consent::completeNativeLocalReview);
    }
    void cancelReview() noexcept {model_.cancelReview();}
private:
    Model model_;
};
#endif
}
#endif
