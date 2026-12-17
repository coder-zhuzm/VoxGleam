// Optional private acceptance executable, never registered with CTest.
// This checks only the current executable/app identity; it opens no device.
#include "core/recording/windows_mic_privacy_diagnostic.hpp"
#include <iostream>
int main(int argc,char** argv) {
    namespace proof=voxgleam::recording::windows_mic_privacy_diagnostic;
    if (argc!=2 || std::string_view(argv[1])!="--check-microphone-privacy") {
        std::cerr<<"Use --check-microphone-privacy for one read-only capability check. No devices or permission prompts.\n";
        return 2;
    }
    proof::ExplicitCheck action(true);
    std::cout<<proof::name(proof::checkNative(action))<<'\n';
}
