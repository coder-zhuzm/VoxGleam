// Executes only injected inventory and permission callbacks. No native
// watcher, AppCapability request, OS activation, or audio is invoked.
#include "core/recording/windows_capture_bound_local_review.hpp"
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <thread>
#include <type_traits>

namespace review=voxgleam::recording::windows_capture_bound_local_review;
namespace c=review::consent;
namespace w=review::inventory;
namespace voxgleam::recording::windows_mic_consent {
struct LocalReviewFixture {
    static LocalReviewResult explicitlyModeled(Ledger& l,const LocalReviewGesture& g,Context scope) noexcept {
        return l.consumeLocalReview(g,scope,[](const Port&,Context) noexcept {return true;});
    }
};
}
namespace {
using Model=review::detail::BoundLocalReview<w::SelectionKey>;
constexpr c::Context testView{7,8,9,10,11,12,13};
c::Time fakeTime{};
c::Time now() noexcept {return fakeTime;}
void need(bool ok,const char* why) {if(!ok) throw std::runtime_error(why);}
struct Catalog {
    w::WatchEpoch watch;
    std::vector<w::Row> rows;
    Catalog() {
        if(watch.acceptingInitialAddition()) watch.added({L"same-path-A",L"Same label",true,true});
        if(watch.acceptingInitialAddition()) watch.added({L"same-path-B",L"Same label",true,true});
        watch.enumerationCompleted();
        rows=watch.rows();
        need(rows.size()==2,"two initial fixture rows");
    }
    Model::Visit visit(c::Id generation,std::size_t index=0) {
        return {testView,generation,watch.pin(rows.at(index)).value()};
    }
};
struct Calls {
    unsigned request{},check{};
    std::function<void()> duringCheck;
};
class FakeConsent final : public c::Port {
public:
    explicit FakeConsent(Calls& calls):calls_(calls) {}
    c::Launch start(const c::StartWindow& click) noexcept override {
        if(!click.claim()) return c::Launch::notStarted;
        ++calls_.request;
        return c::Launch::pending;
    }
    std::optional<c::Terminal> poll() noexcept override {return c::Terminal{c::Access::allowed};}
    bool monitorCurrent() const noexcept override {return true;}
    c::Access check() noexcept override {
        ++calls_.check;
        if(calls_.duringCheck) calls_.duringCheck();
        return c::Access::allowed;
    }
private:
    Calls& calls_;
};
void approve(Model& model,Calls& calls) {
    const auto request=model.beginRequest(true);
    need(request && model.submitRequest(*request,std::make_unique<FakeConsent>(calls)),"initial click not submitted");
    need(!model.beginReview(true),"pending result armed second review");
    model.tick();
}
c::LocalReviewResult finish(Model& model,const c::LocalReviewGesture& click) noexcept {
    return model.finishReview(click,c::LocalReviewFixture::explicitlyModeled);
}
}
int main() try {
    static_assert(!std::is_constructible_v<w::NativeSelection,w::SelectionKey>);
    static_assert(!std::is_constructible_v<review::NativeBoundLocalReview::Visit,Model::Visit>);
    {
        // Even the real typed wrapper has no observed device or consent.
        review::NativeBoundLocalReview native;
        native.present(std::nullopt);
        need(!native.beginRequest(true) && !native.beginReview(true),"native wrapper admitted empty/fake scope");
    }
    {
        Catalog watched;
        Calls calls;
        Model view(&now);
        view.present(watched.visit(1));
        need(!view.beginRequest(false) && !view.beginReview(true),"ambient or premature click");
        const auto request=view.beginRequest(true);
        view.present(watched.visit(1)); // fresh comparison of the same row and same visit
        need(request && view.submitRequest(*request,std::make_unique<FakeConsent>(calls)),"same native-key shape lost gesture");
        view.tick();
        bool foreign{};
        std::jthread other([&]{foreign=view.beginReview(true).has_value();});
        other.join();
        need(!foreign,"foreign owner visited original stored scope");
        const auto later=view.beginReview(true);
        need(later && finish(view,*later)==c::LocalReviewResult::appAllowedNow &&
             finish(view,*later)==c::LocalReviewResult::stale &&
             calls.request==1 && calls.check==1,"same watcher/row/visit/port did not get exactly one *modeled* recheck");
    }
    {
        Catalog watched;
        Calls calls;
        Model view(&now);
        view.present(watched.visit(1));
        const auto armed=view.beginRequest(true);
        view.present(watched.visit(2,1));
        need(armed && !view.submitRequest(*armed,std::make_unique<FakeConsent>(calls)) &&
             !calls.request,"replacement between first down/up still requested permission");
    }
    {
        Catalog watched;
        Calls calls;
        Model view(&now);
        view.present(watched.visit(1));
        approve(view,calls);
        const auto later=view.beginReview(true);
        view.present(watched.visit(2,1));
        view.present(watched.visit(3,0));
        need(later && finish(view,*later)==c::LocalReviewResult::stale &&
             !view.beginReview(true) && calls.check==0 && calls.request==1,
             "same path/label returned in a new visit and inherited old approval");
        view.present(watched.visit(1)); // old visit itself cannot be reinstalled
        need(!view.beginRequest(true),"replayed owner visit still issued a first click");
    }
    {
        Catalog watched,relisted; // same exact paths and same slot numbers, distinct watcher epochs
        Calls calls;
        Model view(&now);
        view.present(watched.visit(1));
        approve(view,calls);
        const auto later=view.beginReview(true);
        view.present(relisted.visit(1));
        need(later && finish(view,*later)==c::LocalReviewResult::stale && !view.beginReview(true) &&
             !calls.check,"same-ID replacement watcher inherited consent despite matching numbers");
    }
    {
        Catalog watched;
        Calls calls;
        Model view(&now);
        view.present(watched.visit(1));
        approve(view,calls);
        const auto later=view.beginReview(true);
        calls.duringCheck=[&]{ watched.watch.revoke(); };
        need(later && finish(view,*later)==c::LocalReviewResult::stale && !view.beginReview(true) &&
             calls.check==1 && calls.request==1,"watch expired during the modeled read but result escaped");
    }
    {
        Catalog watched;
        Calls calls;
        Model view(&now);
        view.present(watched.visit(1));
        approve(view,calls);
        const auto later=view.beginReview(true);
        auto replacement=watched.visit(2,0);
        calls.duringCheck=[&]{ view.present(std::move(replacement)); };
        need(later && finish(view,*later)==c::LocalReviewResult::stale && !view.beginReview(true) &&
             calls.check==1 && calls.request==1,"reentrant same-row new visit published old consent");
    }
    std::puts("PASS integrated modeled watcher/visit binding before consent and second local review; no native permission, activation or paths");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
