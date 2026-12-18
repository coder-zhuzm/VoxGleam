// Synthetic rows only. No OS enumeration, permission requests, clients or audio devices.
#include "core/recording/windows_capture_bridge.hpp"
#include <cstdio>
#include <stdexcept>
namespace cap=voxgleam::recording::windows_capture;
namespace sel=voxgleam::recording::windows_capture_selector;
namespace ho=voxgleam::recording::windows_input_handoff;
namespace act=voxgleam::recording::mic_activation;
namespace raw=voxgleam::recording::wasapi_raw;
namespace {
void need(bool v,const char* msg){if(!v)throw std::runtime_error(msg);}
struct Inputs final : cap::Backend {
    unsigned reads{},shapes{},requests{},owners{};
    sel::Read read(const sel::Refresh& r) override {
        if(!r.claim()) return {};
        ++reads;
        return {sel::Status::listed,{{L"input-builtin",L"Microphone",true,true},
                                    {L"input-headset",L"Microphone",true,true}},0};
    }
    raw::NativeFormat shape(const act::Target&) noexcept override {++shapes;return {48000,1,4,true};}
    bool request(const std::shared_ptr<ho::Broker>&,cap::Id) noexcept override {++requests;return false;}
    std::unique_ptr<Worker> ownerThread() noexcept override {++owners;return {};}
};
struct Cookies final : ho::CookieOwner {bool revoke(ho::Cookie) noexcept override {return false;}};
struct Privacy final : ho::PermissionSource {ho::Evidence read(const ho::Offer&) noexcept override{return {};}};
void run(cap::Mode mode) {
    auto sdk=std::make_shared<Inputs>();
    cap::Bridge b(sdk,std::make_shared<Cookies>(),std::make_shared<Privacy>(),true,mode);
    const bool review=mode==cap::Mode::retainedReviewCandidate;
    const auto pick=[&](cap::Id view,const cap::InputRow& r) {
        return review ? b.chooseExact(view,r.catalog,r.object,true) : b.choose(view,r.catalog,r.object,0);
    };
    b.appear();
    need(b.inputRows().empty() && !sdk->reads,"appear auto-refreshed");
    const auto first=b.refresh(true);
    need(first.size()==2 && first[0].name!=first[1].name,"two distinct entries for same friendly name");
    auto before=b.view().version;
    b.remove(first[1].catalog,first[1].object);
    need(b.view().version!=before && b.inputRows().size()==1,"unselected unplug kept stale UI row");
    auto shapes=sdk->shapes;
    need(!pick(b.view().version,first[1]) && sdk->shapes==shapes,"gone row reached picker or SDK");
    need(!pick(before,first[0]) && pick(b.view().version,first[0]),"revision or surviving row incorrect");
    const auto both=b.refresh(true);
    need(both.size()==2 && both[0].catalog!=first[0].catalog,"manual refresh failed");
    need(pick(b.view().version,both[0]),"could not choose exact built-in");
    before=b.view().version;
    b.remove(first[0].catalog,first[0].object);
    need(b.view().version==before && b.inputRows().size()==2,"stale event removed fresh generation");
    b.remove(both[1].catalog,both[1].object);
    need(b.inputRows().size()==1 && !pick(b.view().version,both[1]),"unrelated unplug left ghost row");
    if(review) {
        const auto kept=b.selectedUnformattedRow();
        need(kept && kept->catalog==both[0].catalog && kept->object==both[0].object,
             "unrelated unplug lost selected microphone");
    } else need(b.view().input.input==both[0].object,"unrelated unplug lost selection");
    before=b.view().version;
    b.remove(both[1].catalog,both[1].object);
    need(b.view().version==before,"repeated old event changed view");
    b.remove(both[0].catalog,both[0].object);
    need(b.inputRows().empty() && !pick(b.view().version,both[0]) && !b.view().mayStart,
         "selected microphone did not revoke");
    auto last=b.refresh(true);
    need(last.size()==2,"explicit recovery");
    b.remove(0,0);
    need(b.inputRows().empty() && !pick(b.view().version,last[0]),"whole-session loss before selection");
    last=b.refresh(true);
    b.leave(); b.appear();
    need(b.inputRows().empty() && !pick(b.view().version,last[0]),"re-entry revived old inventory");
    need(sdk->reads==4 && sdk->requests==0 && sdk->owners==0,"unexpected refresh, authorization or capture");
    if(review) need(sdk->shapes==0,"exact-only choose queried format");
}
}
int main() try {
    run(cap::Mode::legacy);run(cap::Mode::retainedReviewCandidate);
    std::puts("PASS same-name Windows inputs: unplug before pick, surviving selected row, old epoch, whole-session loss, leave/re-entry; no authorization or audio");
} catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}
