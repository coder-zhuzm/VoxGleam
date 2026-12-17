#include "core/recording/windows_capture_format_probe.hpp"
#include <cstdio>
#include <functional>

namespace f=voxgleam::recording::windows_capture_format;
namespace m=voxgleam::recording::mic_activation;
using f::ho::Access;
constexpr f::Mix stereo{48000,2,8,32,3,f::Sample::float32};
struct Policy final : f::ho::PermissionSource {
    f::Id serial=9;
    Access decision=Access::allowed;
    f::ho::Evidence read(const f::ho::Offer& o) noexcept override {
        return {o.nonce,o.input.catalog,o.input.incarnation,serial,decision};
    }
};
struct Backend final : f::Port {
    f::Current state{L"microphone-exact-test",11,22,33,44,55,true,true};
    unsigned reads{};
    bool fail{};
    f::Mix mix=stereo;
    std::function<void()> during;
    f::Current current() const noexcept override {return state;}
    std::optional<f::Mix> readMixFormat() noexcept override {
        ++reads; if(during) during();
        return fail?std::nullopt:std::optional{mix};
    }
};
int main() {
    const m::InterfaceRow row{L"microphone-exact-test",m::Source::exactActiveCaptureInterface};
    m::InterfaceDirectory directory(std::span(&row,1));
    const auto t=directory.choose(1);
    if(!t) return 1;
    const auto relay=std::make_shared<std::atomic<Access>>(Access::allowed);
    f::ho::Lease grant{{11,*t,{1,33,22,0,0,0}},relay};
    Backend backend;
    Policy policy;
    f::Probe off(backend,grant,policy,9,44);
    if(off.review({1,55,true}).status!=f::Status::blocked || backend.reads) return 2;
    f::Probe p(backend,grant,policy,9,44,true);
    if(p.review({1,55,false}).status!=f::Status::missingGesture || backend.reads ||
       p.review({1,54,true}).status!=f::Status::stale || backend.reads) return 3;
    policy.decision=Access::unknown;
    if(p.review({2,55,true}).status!=f::Status::denied || backend.reads) return 4;
    policy.decision=Access::allowed;
    f::Read wrongThread;
    std::jthread foreign([&] {wrongThread=p.review({3,55,true});});
    foreign.join();
    if(wrongThread.status!=f::Status::blocked || backend.reads) return 5;
    const auto seen=p.review({3,55,true});
    if(seen.status!=f::Status::ready || !seen.proof || seen.proof->format!=stereo || backend.reads!=1) return 6;
    if(p.forRecord({3,55,true},seen.proof->review,1) || backend.reads!=1) return 7; // review press not Start
    if(p.forRecord({4,55,true},seen.proof->review,std::nullopt) || backend.reads!=1) return 8;
    if(p.forRecord({5,55,true},seen.proof->review,1) || backend.reads!=1) return 9; // consumed
    if(p.review({6,55,true}).status!=f::Status::ready ||
       p.forRecord({7,55,true},6,2) || backend.reads!=2) return 10; // no fallback to first channel
    if(p.review({8,55,true}).status!=f::Status::ready) return 11;
    backend.state.viewRevision=56;
    const auto approved=p.forRecord({9,56,true},8,1);
    if(!approved || approved->input.monoChannel!=1 || approved->input.rate!=48000 ||
       approved->input.channels!=2 || approved->clientGeneration!=44 || approved->authorization!=11 ||
       approved->input.catalog!=22 || approved->input.incarnation!=33 || approved->policyRevision!=9 ||
       p.forRecord({10,56,true},8,1)) return 12;
    if(p.review({11,56,true}).status!=f::Status::ready) return 13;
    backend.mix.rate=44100;
    if(p.forRecord({12,56,true},11,1)) return 14;
    if(p.review({13,56,true}).status!=f::Status::ready) return 15;
    ++backend.state.clientGeneration; // even same path/format and live permission do not prove same client
    if(p.forRecord({14,56,true},13,1) || p.review({15,56,true}).status!=f::Status::stale) return 16;
    --backend.state.clientGeneration;
    backend.mix.rate=24000;
    if(p.review({16,56,true}).status!=f::Status::formatRejected) return 17;
    backend.mix=stereo;
    backend.mix.channelMask=4;
    if(p.review({17,56,true}).status!=f::Status::formatRejected) return 18;
    backend.mix=stereo;
    backend.fail=true;
    if(p.review({18,56,true}).status!=f::Status::unavailable) return 19;
    backend.fail=false;
    backend.state.uninitialized=false;
    if(p.review({19,56,true}).status!=f::Status::stale) return 20;
    backend.state.uninitialized=true;
    std::stop_source stop;
    backend.during=[&]{stop.request_stop();};
    if(p.review({20,56,true},stop.get_token()).status!=f::Status::cancelled) return 21;
    backend.during=[&]{++policy.serial;};
    if(p.review({21,56,true}).status!=f::Status::denied) return 22; // changed policy during successful GetMixFormat
    --policy.serial;
    backend.during=[&]{relay->store(Access::denied);};
    if(p.review({22,56,true}).status!=f::Status::denied) return 23;
    relay->store(Access::allowed); backend.during={};
    p.withdraw();
    if(p.review({23,56,true}).status!=f::Status::stale) return 24;
    f::Probe removed(backend,grant,policy,9,44,true);
    if(removed.review({1,56,true}).status!=f::Status::ready) return 25;
    directory.revoke();
    if(removed.forRecord({2,56,true},1,1)) return 26;
    std::puts("PASS format proof: exact client, format/channel review, owner thread, cancelled/revoked/changed, "
              "distinct one-use action, no activation or hardware");
}
