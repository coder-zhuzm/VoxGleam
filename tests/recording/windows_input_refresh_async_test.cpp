// SDK-neutral workbench-owner regression. The worker only returns synthetic
// input rows; no Windows discovery, prompts, audio clients, or capture.
#include "core/recording/windows_capture_bridge.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>
namespace cap=voxgleam::recording::windows_capture;
namespace sel=voxgleam::recording::windows_capture_selector;
namespace ho=voxgleam::recording::windows_input_handoff;
namespace act=voxgleam::recording::mic_activation;
namespace raw=voxgleam::recording::wasapi_raw;
using namespace std::chrono_literals;
namespace {
void need(bool v,const char* msg){if(!v)throw std::runtime_error(msg);}
struct Backend final : cap::Backend {
    unsigned reads{},shapes{},requests{},owners{};
    sel::Read read(const sel::Refresh&) override {++reads;return {};}
    raw::NativeFormat shape(const act::Target&) noexcept override {++shapes;return {};}
    bool request(const std::shared_ptr<ho::Broker>&,cap::Id) noexcept override {++requests;return false;}
    std::unique_ptr<Worker> ownerThread() noexcept override {++owners;return {};}
};
struct Cookies final : ho::CookieOwner {bool revoke(ho::Cookie) noexcept override {return false;}};
struct Privacy final : ho::PermissionSource {ho::Evidence read(const ho::Offer&) noexcept override{return {};}};
#ifndef _WIN32
class FixtureExecutor final : public cap::RefreshExecutor {
public:
    ~FixtureExecutor() override {for(auto& t:threads_)t.join();}
    bool submit(std::shared_ptr<cap::RefreshWork> task) noexcept override {
        if(!task || busy_.exchange(true)) return false;
        try {
            threads_.emplace_back([this,task=std::move(task)]{
                task->read();
                busy_.store(false);
                task->retired();
            });
            return true;
        } catch (...) {
            busy_.store(false);
            return false;
        }
    }
private:
    std::atomic_bool busy_{};
    std::vector<std::thread> threads_;
};
#endif
class Reader final : public cap::RefreshReader {
public:
    explicit Reader(std::thread::id ui):ui_(ui) {}
    sel::Read read(const sel::Refresh& ticket) override {
        std::unique_lock lock(mutex_);
        const auto n=started_++;
        if(n>=10) throw std::runtime_error("too many fixture requests");
        revision_[n]=ticket.revision();
        workersOnly_&=std::this_thread::get_id()!=ui_;
        if(n!=5 && !ticket.claim()) throw std::runtime_error("bad test ticket");
        changed_.notify_all();
        // Intentionally return a success even if owner canceled. This
        // checks the owner's commit gate, not only worker cooperation.
        if(!changed_.wait_for(lock,2s,[&]{return released_>n;}))
            throw std::runtime_error("owner blocked on worker");
        activeOnReturn_[n]=ticket.active();
        returned_=n+1;
        changed_.notify_all();
        return {sel::Status::listed,{{L"input-builtin",L"Microphone",true,true},
                                    {L"input-headset",L"Microphone",true,true}},0};
    }
    sel::Revision started(unsigned n) {
        std::unique_lock lock(mutex_);
        need(changed_.wait_for(lock,2s,[&]{return started_>=n;}),"worker did not start");
        need(workersOnly_,"enumerated on presentation owner");
        return revision_[n-1];
    }
    void release(unsigned n) {
        std::scoped_lock lock(mutex_);
        released_=n;
        changed_.notify_all();
    }
    bool activeOnReturn(unsigned n) {
        std::unique_lock lock(mutex_);
        need(changed_.wait_for(lock,2s,[&]{return returned_>=n;}),"worker did not return");
        return activeOnReturn_[n-1];
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::array<sel::Revision,10> revision_{};
    const std::thread::id ui_;
    unsigned started_{},released_{},returned_{};
    std::array<bool,10> activeOnReturn_{};
    bool workersOnly_{true};
};
void settle(cap::Bridge& b) {
    const auto limit=std::chrono::steady_clock::now()+2s;
    while(b.refreshState()!=cap::RefreshState::idle && std::chrono::steady_clock::now()<limit) {
        b.tick();
        std::this_thread::sleep_for(1ms);
    }
    need(b.refreshState()==cap::RefreshState::idle,"worker did not retire");
}
void run() {
    auto backend=std::make_shared<Backend>();
    auto reader=std::make_shared<Reader>(std::this_thread::get_id());
    auto cookies=std::make_shared<Cookies>();
    auto privacy=std::make_shared<Privacy>();
#ifdef _WIN32
    auto executor=cap::systemRefreshExecutor();
#else
    auto executor=std::make_shared<FixtureExecutor>();
#endif
    const cap::RefreshPorts ports{reader,executor};
    cap::Bridge off(backend,cookies,privacy,false,cap::Mode::retainedReviewCandidate,ports);
    off.appear();
    need(!off.requestRefresh(off.view().version,true),"disabled profile started refresh");
    cap::Bridge legacy(backend,cookies,privacy,true,cap::Mode::legacy,ports);
    legacy.appear();
    need(!legacy.requestRefresh(legacy.view().version,true) && legacy.refresh(true).empty(),
         "legacy UI format probe used opt-in refresh or synchronous fallback");
    cap::Bridge b(backend,cookies,privacy,true,cap::Mode::retainedReviewCandidate,ports);
    b.appear();
    const auto v=[&]{return b.view().version;};
    const auto request=[&]{return b.requestRefresh(v(),true);};
    need(!b.requestRefresh(v(),false) && b.refresh(true).empty() && !backend->reads,
         "passive or fallback synchronous discovery");
    const auto old=v();
    need(request(),"explicit async refresh failed");
    const auto first=reader->started(1);
    need(v()!=old && b.refreshState()==cap::RefreshState::reading && b.inputRows().empty() &&
         !b.view().mayStart && !request() && !b.cancelRefresh(old,true),"refresh racing or exposed rows");
    reader->release(1);
    need(b.inputRows().empty(),"worker committed rows without tick");
    settle(b);
    const auto listed=b.inputRows();
    need(listed.size()==2 && listed[0].catalog==first && listed[1].catalog==first &&
         listed[0].name!=listed[1].name && !b.selectedUnformattedRow(),"list did not keep exact identities");
    need(b.chooseExact(v(),listed[1].catalog,listed[1].object,true) &&
         b.selectedUnformattedRow()->object==listed[1].object,"explicit headset selection failed");

    need(request(),"cancel case start");
    const auto second=reader->started(2);
    need(second!=first && !b.cancelRefresh(v(),false) && b.cancelRefresh(v(),true) &&
         b.refreshState()==cap::RefreshState::retiring && !request(),"cancel did not hold worker exclusivity");
    reader->release(2);
    settle(b);
    need(b.inputRows().empty() && !b.selectedUnformattedRow(),"late successful canceled read was accepted");

    need(request(),"leave case start");
    const auto third=reader->started(3);
    b.leave(); b.appear();
    need(b.refreshState()==cap::RefreshState::retiring && !request(),"re-entry bypassed retirement");
    reader->release(3);
    settle(b);
    need(b.inputRows().empty(),"previous view's completion was accepted");

    need(request(),"topology case start");
    const auto fourth=reader->started(4);
    b.remove(third,0);
    need(b.refreshState()==cap::RefreshState::reading,"old catalog canceled new read");
    b.remove(fourth,1);
    need(b.refreshState()==cap::RefreshState::retiring && b.lastIssue()==cap::Issue::inputChanged,
         "new topology did not revoke in-flight read");
    reader->release(4);
    settle(b);
    need(b.inputRows().empty(),"never accept revoked rows");

    need(request(),"fresh explicit request failed after retirement");
    const auto last=reader->started(5);
    reader->release(5);
    settle(b);
    need(b.inputRows().size()==2 && b.inputRows()[0].catalog==last && !b.selectedUnformattedRow(),
         "retirement did not allow a fresh exact snapshot");

    need(request(),"unclaimed reply case start");
    (void)reader->started(6);
    reader->release(6);
    settle(b);
    need(b.inputRows().empty() && b.lastIssue()==cap::Issue::inputListUnavailable &&
         !(backend->reads || backend->shapes || backend->requests || backend->owners),
         "unclaimed read or unwanted native operation");

    auto closing=std::make_unique<cap::Bridge>(backend,cookies,privacy,true,
                                               cap::Mode::retainedReviewCandidate,ports);
    closing->appear();
    need(closing->requestRefresh(closing->view().version,true),"teardown case start");
    (void)reader->started(7);
    closing.reset(); // worker is still blocked; teardown must only revoke
    // The process worker is still busy even though the first owner is gone.
    need(!request() && b.refreshState()==cap::RefreshState::idle &&
         b.lastIssue()==cap::Issue::inputListUnavailable,"late worker replaced by another owner");
    reader->release(7);
    need(!reader->activeOnReturn(7),"destroyed bridge left native ticket live");
}
}
int main() try {
    run();
    std::puts("PASS async Windows owner refresh: worker-owned scheduling, exact ticket commit, cancellation, topology, leave and destruction; no devices");
} catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}
