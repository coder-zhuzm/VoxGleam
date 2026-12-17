// Fake system completion only. The linked Windows opt-in SDK translation
// unit is never called; no COM apartment, prompt, stream or device I/O.
#include "core/recording/wasapi_mic_activation.hpp"
#include <array>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace voxgleam::recording::mic_activation;
namespace {
void need(bool condition,const char* why) {if (!condition) throw std::runtime_error(why);}
}
int main() try {
    const std::array inputs{
        InterfaceRow{L"fd-exact-headset",Source::exactActiveCaptureInterface},
        InterfaceRow{L"fd-exact-microphone-array",Source::exactActiveCaptureInterface},
        InterfaceRow{L"invented-friendly-name",Source::unknown},
        InterfaceRow{L"{2eef81be-33fa-4800-9670-1cd474972c3f}",Source::exactActiveCaptureInterface},
        InterfaceRow{L"duplicate",Source::exactActiveCaptureInterface},
        InterfaceRow{L"duplicate",Source::exactActiveCaptureInterface},
        InterfaceRow{L"vad\\Process_Loopback",Source::exactActiveCaptureInterface},
        InterfaceRow{std::wstring(L"fake\0suffix",11),Source::exactActiveCaptureInterface}
    };
    InterfaceDirectory directory(inputs);
    const auto headset=directory.choose(1);
    const auto mic=directory.choose(2);
    need(headset && mic && !directory.choose(0) && !directory.choose(3),"untrusted, diffuse, default and duplicate excluded");
    Gate defaultOff;
    need(!defaultOff.begin(*mic,true) && !defaultOff.occupied() && !defaultOff.claim(1),"default build opens");
    Gate proof(true);
    need(!proof.begin(*mic,false) && !proof.occupied(),"device pick or startup is not user gesture");
    auto serial=proof.begin(*mic,true);
    need(serial && !proof.begin(*headset,true) && !proof.take(serial) && !proof.claim(serial+1),"only exact serial");
    auto launched=proof.claim(serial);
    need(launched && launched->pathForActivation()==L"fd-exact-microphone-array" &&
         !proof.claim(serial),"one exact activation token");
    std::jthread deny([&] {proof.complete(serial,Completion::denied,0x80070005u);});
    deny.join();
    auto receipt=proof.take(serial);
    need(receipt && receipt->result==Completion::denied && receipt->code==0x80070005u &&
         !proof.take(serial) && !proof.occupied(),"denial is one-shot");

    const auto abandoned=proof.begin(*headset,true);
    proof.cancel(abandoned);
    need(!proof.occupied() && !proof.claim(abandoned),"cancel before invoking OS");
    const auto waiting=proof.begin(*headset,true);
    need(proof.claim(waiting).has_value(),"new launch not admitted");
    proof.cancel(waiting);
    need(proof.occupied() && !proof.begin(*mic,true) && !proof.take(waiting),"cannot assume OS prompt closed");
    std::jthread late([&] {proof.complete(waiting,Completion::interfaceReturned);});
    late.join();
    need(!proof.occupied() && !proof.take(waiting),"late success after cancel discarded");
    serial=proof.begin(*mic,true);
    need(serial>waiting && proof.claim(serial).has_value(),"new explicit launch after close");
    proof.complete(waiting,Completion::interfaceReturned);
    need(!proof.take(serial),"late old serial completed new prompt");
    proof.complete(serial,Completion::wrongThread,0x8001010eu);
    receipt=proof.take(serial);
    need(receipt && receipt->result==Completion::wrongThread,"wrong apartment failed closed");

    InterfaceDirectory another(inputs);
    const auto newChoice=another.choose(1);
    const auto unplugged=proof.begin(*newChoice,true);
    need(proof.claim(unplugged).has_value(),"valid replacement scope");
    another.revoke();
    proof.complete(unplugged,Completion::interfaceReturned);
    need(!proof.occupied() && !proof.take(unplugged) && !proof.begin(*newChoice,true),"unplugged completed prompt");
    serial=proof.begin(*mic,true);
    need(proof.claim(serial).has_value(),"exact current unlocked attempt");
    proof.complete(serial,Completion::interfaceReturned);
    proof.complete(serial,Completion::denied);
    receipt=proof.take(serial);
    need(receipt && receipt->result==Completion::interfaceReturned && !proof.take(serial) &&
         !proof.occupied(),"successful system receipt consumable once, not Start");
    serial=proof.begin(*mic,true);
    need(proof.claim(serial).has_value(),"valid final attempt");
    proof.complete(serial,Completion::interfaceReturned);
    directory.revoke();
    receipt=proof.take(serial);
    need(receipt && receipt->result==Completion::revoked && !mic->active() && !proof.occupied(),
         "even completed interface expires before use");
    std::cout<<"PASS default OFF, explicit scoped capture target, duplicate/default reject, one outstanding prompt, denial/cancel/stale/offline and callback-only success\n";
} catch (const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;
}
