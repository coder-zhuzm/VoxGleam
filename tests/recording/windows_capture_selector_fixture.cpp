// Synthetic provider only. Never invoke readNativeAfterRefresh, WinRT,
// audio activation, microphone permission, or even real device discovery.
#include "core/recording/windows_capture_selector.hpp"
#include <iostream>
#include <stdexcept>
using namespace voxgleam::recording;
using namespace windows_capture_selector;
namespace {
void check(bool ok,const char* why) {if (!ok) throw std::runtime_error(why);}
}

int main() try {
    constexpr auto mic=L"interface-built-in-fake";
    constexpr auto ear=L"interface-headset-fake";
    constexpr auto usb=L"interface-usb-fake";
    int reads=0;
    const auto fakeRead=[&](const Refresh& ticket) {
        if (!ticket.claim()) return Read{Status::cancelled,{},0};
        ++reads;
        return Read{Status::listed,{
            {mic,L"Same Name",true,true},
            {ear,L"Same Name",true,true},
            {usb,L"Device \u202efile?",true,true},
            {L"but-name-looks-good",L"Not from media capture selector",true,false},
            {L"dont-enable",L"Disabled",false,true},
            {L"duplicate",L"Duplicate",true,true},
            {L"duplicate",L"Disabled duplicate",false,true},
            {L"native-label-contains-secret-id",L"driver native-label-contains-secret-id",true,true},
            {L"{2eef81be-33fa-4800-9670-1cd474972c3f}",L"Default",true,true},
            {L"VAD\\Process_Loopback",L"Virtual",true,true},
        },0};
    };
    Session session;
    check(!session.begin(false) && !session.choose(0,1) && !reads && session.status()==Status::idle,
          "startup or automatic refresh issued read");
    auto refresh=session.begin(true);
    check(refresh && !session.accept(*refresh,{Status::listed,{},0}),"unclaimed async read");
    const auto copied=*refresh;
    auto result=fakeRead(*refresh);
    check(result.status==Status::listed && reads==1 && fakeRead(copied).status==Status::cancelled,"read duplicated");
    check(session.accept(*refresh,std::move(result)) && session.items().size()==4 &&
          !session.accept(*refresh,{Status::listed,{},0}),"disabled, unknown, ambiguous and late rejected");
    const auto displayed=session.items();
    const auto first=displayed[0],second=displayed[1];
    check(first.display!=second.display && first.display.starts_with(L"Same Name") &&
          second.display.starts_with(L"Same Name") && !session.choose(second.refreshed,0),"same name or default selected");
    check(displayed[2].display.find(L'\u202e')==std::wstring::npos &&
          displayed[3].display.starts_with(L"Microphone") &&
          displayed[3].display.find(L"secret")==std::wstring::npos,"labels should sanitize bidi and ID aliases");
    const auto pick=session.choose(second.refreshed,second.slot);
    check(pick && pick->pathForActivation()==ear,"same-name explicit item did not issue its exact path");

    mic_activation::Gate activation(true);
    const auto op=activation.begin(*pick,true);
    const auto nativeTicket=activation.claim(op);
    check(nativeTicket && nativeTicket->pathForActivation()==ear,"selector and activation target must be same");
    auto later=session.begin(true);
    check(later && session.items().empty() && !pick->active() && !nativeTicket->active() &&
          !session.choose(second.refreshed,second.slot),"refresh did not revoke live copies");
    activation.complete(op,mic_activation::Completion::interfaceReturned);
    check(!activation.take(op) && !activation.occupied(),"stale OS success escaped after refresh");
    check(!session.accept(copied,{Status::listed,{},0}) && copied.revision()!=later->revision() &&
          !copied.active() && !copied.claim(),"late directory accepted");

    check(later->claim() && session.accept(*later,{Status::denied,{},0x80070005u}) &&
          session.status()==Status::denied && !session.choose(later->revision(),1),"denied reused stale list");
    refresh=session.begin(true);
    check(refresh->claim() && session.accept(*refresh,{Status::unsupported,{},0}) &&
          session.status()==Status::unsupported && session.items().empty(),"unpackaged or runtime failure");
    refresh=session.begin(true);
    check(refresh->claim() && session.accept(*refresh,{Status::timedOut,{},0}) &&
          session.status()==Status::timedOut && session.items().empty(),"timeout guessed devices");
    refresh=session.begin(true);
    check(refresh->claim() && session.accept(*refresh,{Status::listed,{{usb,L"Headset now unplugged"}},0}) &&
          session.status()==Status::listed && session.items().empty(),"inactive input remained visible");
    refresh=session.begin(true);
    check(session.accept(*refresh,fakeRead(*refresh)) && session.items().size()==4,"manual recovery");
    const auto finalRow=session.items()[0];
    const auto final=session.choose(finalRow.refreshed,finalRow.slot);
    check(final && final->pathForActivation()==mic && !session.choose(second.refreshed,second.slot),
          "same index reused across revisions");
    session.invalidate();
    check(!final->active() && session.items().empty() &&
          !session.choose(finalRow.refreshed,finalRow.slot),"page leave or disconnect retained capture capability");
    std::cout<<"PASS explicit WinRT capture selector snapshot, exact same-name choice, disabled/duplicate/default rejection, generation revocation, OS-request composition, deny/timeout/retry\n";
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;
}
