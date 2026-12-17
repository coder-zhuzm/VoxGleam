// Portable fake mapper. It never calls the linked WinRT diagnostic function.
#include "core/recording/windows_mic_privacy_diagnostic.hpp"
#include <array>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace voxgleam::recording::windows_mic_privacy_diagnostic;
int main() try {
    constexpr std::array values{Status::denied,Status::notDeclared,Status::denied,Status::userPromptRequired,Status::allowed};
    for (int i=0;i<static_cast<int>(values.size());++i)
        if (normalize({Observation::returnedEnum,i})!=values[static_cast<unsigned>(i)])
            throw std::runtime_error("SDK enum mapping");
    if (normalize({Observation::returnedEnum,-1})!=Status::unknown ||
        normalize({Observation::returnedEnum,5})!=Status::unknown ||
        normalize({Observation::failed,4})!=Status::unknown ||
        normalize({Observation::unsupported,4})!=Status::unsupported ||
        name(Status::allowed)!="Allowed" || name(Status::userPromptRequired)!="UserPromptRequired")
        throw std::runtime_error("unknown / failed / unsupported must not report Allowed");
    std::atomic<unsigned> reads{};
    const auto fake=[&] {
        ++reads;
        return Raw{Observation::returnedEnum,4};
    };
    ExplicitCheck absent;
    ExplicitCheck selected(true);
    if (check(absent,true,fake)!=Status::unknown || check(selected,false,fake)!=Status::unknown || reads.load())
        throw std::runtime_error("default off and no user action");
    std::atomic<unsigned> positives{};
    constexpr unsigned calls=8;
    std::array<std::jthread,calls> contenders;
    for (auto& rival:contenders)
        rival=std::jthread([&]{if (check(selected,true,fake)==Status::allowed) ++positives;});
    for (auto& rival:contenders) rival.join();
    if (reads.load()!=1 || positives.load()!=1 || check(selected,true,fake)!=Status::unknown)
        throw std::runtime_error("replayed explicit check");
    ExplicitCheck fault(true);
    if (check(fault,true,[]() -> Raw {throw std::runtime_error("fake read");})!=Status::unknown)
        throw std::runtime_error("provider fault must not return a positive state");
    std::cout<<"PASS Microsoft CheckAccess enum mapping, stale/no-gesture rejection, single explicit read, unsupported and errors never Allowed\n";
} catch (const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;
}
