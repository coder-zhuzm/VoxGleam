#include "apps/desktop/selected_backing_interval.hpp"
#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace lane=voxgleam::desktop::selected_backing_interval;
namespace pair=voxgleam::desktop::completed_vocal;
namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace {
unsigned checks{};
void check(bool ok,const char* why) {
    if(!ok) {std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}
    ++checks;
}
constexpr auto deviceStart=(std::uint64_t{1}<<41)+19;
constexpr std::uint64_t takeFrames=20;
constexpr pair::Ticket exact{61,7,9,115};
constexpr unsigned rate=48000;

struct Wav {std::vector<char> bytes;std::string sha;};
Wav sealedSound(unsigned channels,unsigned hz,char code) {
    const auto header=rec::pcm24::header(hz,channels,3*channels*takeFrames);
    std::vector<char> pcm(3*channels*takeFrames);
    for(std::size_t i=0;i<pcm.size();i+=3) pcm[i+2]=code;
    rec::recovery::Sha256 sha;sha.update(pcm);
    std::vector<char> bytes(header.begin(),header.end());bytes.insert(bytes.end(),pcm.begin(),pcm.end());
    return {std::move(bytes),sha.digest()};
}
std::optional<pair::Pair> immutablePair(pair::Ticket ticket,unsigned hz=rate) {
    raw::Finished finished{};
    finished.lease=ticket.lease;finished.firstFrame=deviceStart;finished.endFrame=deviceStart+takeFrames;
    finished.kind=raw::RecordingKind::rawAndPrintedVocal;finished.completion=raw::Phase::sealed;
    finished.writer.status=rec::TakeStatus::published;finished.writer.frames=takeFrames;
    auto dry=sealedSound(1,hz,32),wet=sealedSound(2,hz,16);
    return pair::Pair::prepare(ticket,{ticket,raw::Drain::closedAndDrained,finished,hz,dry.sha,wet.sha},
                               std::move(dry.bytes),std::move(wet.bytes));
}
}
int main() {
    const auto verified=immutablePair(exact);
    check(verified && verified->timeline(exact)->firstFrame==deviceStart,"real immutable paired view, nonzero hardware origin");
    const lane::Choice chosen{exact,27};
    const lane::Backing backing{chosen,rate,2,16};
    const lane::Request request{chosen,{4,14},7};
    const auto plan=lane::resolve(*verified,request,backing);
    check(plan.status==lane::Status::ready && plan.plan && plan.plan->output==lane::Range{4,14} &&
          plan.plan->overlap==lane::Range{7,14} && plan.plan->backingRead==lane::Range{0,7},
          "late stereo backing begins at exact offset; no leading PCM shift or extra output tail");
    check(lane::confirms(*plan.plan,*verified,request,backing,true) &&
          !lane::confirms(*plan.plan,*verified,request,backing,false),"explicit approval with exact shown geometry");
    auto source=backing;
    auto changed=request;
    changed.backingOffset=1;
    auto cropped=lane::resolve(*verified,changed,source);
    check(cropped.plan && cropped.plan->output==lane::Range{4,14} &&
          cropped.plan->overlap==lane::Range{4,14} && cropped.plan->backingRead==lane::Range{3,13},
          "earlier backing skips exact source lead without shrinking Wet or truncating source file");
    check(!lane::confirms(*plan.plan,*verified,changed,source,true),"offset change requires a new confirmation");

    changed=request;changed.wet={4,17};source.frames=2;source.channels=1;
    auto shortMono=lane::resolve(*verified,changed,source);
    check(shortMono.plan && shortMono.plan->backing.channels==1 && shortMono.plan->backingRead==lane::Range{0,2} &&
          shortMono.plan->overlap==lane::Range{7,9} && shortMono.plan->output==lane::Range{4,17},
          "mono metadata remains mono and backing end never truncates selected Wet");
    check(!lane::confirms(*plan.plan,*verified,changed,source,true),"different source dimensions are not old approval");
    source=backing;changed=request;changed.wet={5,14};
    const auto shifted=lane::resolve(*verified,changed,source);
    check(!lane::confirms(*plan.plan,*verified,changed,source,true) &&
          shifted.plan && shifted.plan->overlap==plan.plan->overlap,
          "range change still requires review when the backing overlap is identical");
    changed=request;changed.backingOffset=13;
    const auto edge=lane::resolve(*verified,changed,source);
    check(edge.plan && edge.plan->overlap==lane::Range{13,14} && edge.plan->backingRead==lane::Range{0,1},
          "one exact frame of overlap remains valid at the half-open boundary");
    changed=request;++changed.current.chooserRevision;source.pickedBy=changed.current;
    check(lane::resolve(*verified,changed,source).plan &&
          !lane::confirms(*plan.plan,*verified,changed,source,true),
          "replacement chooser with identical geometry cannot use an older confirmation");
    source=backing;

    const auto reject=[&](lane::Status status) {
        const auto r=lane::resolve(*verified,changed,source);
        check(r.status==status && !r.plan,"fail closed with exact reason; no partial plan");
        check(!lane::confirms(*plan.plan,*verified,changed,source,true),"rejection cannot confirm an old plan");
    };
    changed=request;changed.backingOffset=14;reject(lane::Status::noOverlap);
    changed=request;changed.wet={0,7};reject(lane::Status::noOverlap);
    changed=request;source.frames=3;changed.backingOffset=1;reject(lane::Status::noOverlap);
    changed=request;source=backing;changed.current.chooserRevision=0;reject(lane::Status::stale);
    changed=request;++changed.current.chooserRevision;reject(lane::Status::stale);
    changed=request;++changed.current.take.savedVersion;++source.pickedBy.take.savedVersion;reject(lane::Status::stale);
    source=backing;changed=request;changed.wet={4,4};reject(lane::Status::invalidWetRange);
    changed.wet={4,21};reject(lane::Status::invalidWetRange);
    changed.wet={deviceStart,deviceStart+10};reject(lane::Status::invalidWetRange);
    changed=request;changed.backingOffset=~std::uint64_t{};reject(lane::Status::offsetOutOfBounds);
    changed=request;source.rate=44100;reject(lane::Status::rateMismatch);
    source.rate=96000;reject(lane::Status::invalidBacking);
    source=backing;source.channels=3;reject(lane::Status::invalidBacking);
    source=backing;source.frames=0;reject(lane::Status::invalidBacking);
    source.frames=rate*180ull+1;reject(lane::Status::invalidBacking);

    const auto low=immutablePair(exact,44100);
    check(low && lane::resolve(*low,request,{chosen,44100,1,16}).plan &&
          lane::resolve(*low,request,backing).status==lane::Status::rateMismatch,
          "44.1kHz keeps the same native-frame arithmetic; no fallback rate");
    const auto dry=verified->at(exact,pair::Lane::rawInput,4);
    const auto wet=verified->at(exact,pair::Lane::printedVocal,4);
    check(dry && wet && dry->left==.25f && wet->left==.125f,"original RAW/Wet samples remain immutable");
    std::cout<<checks<<" selected backing interval checks passed\n";
}
