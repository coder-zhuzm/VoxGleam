// Fixed artifact: voxgleam-private-preview-probe. A standalone build from
// this tree intentionally cannot receive a grant or launch anything, because
// the Windows/macOS independent startup-context adapters are not proven.
#include "apps/suggestion-loopback/first_party_probe_child.hpp"

int main(int argc,char**) {
    constexpr int unsupportedBootstrap=78;
    constexpr int unexpectedArguments=64;
    return argc==1 ? unsupportedBootstrap : unexpectedArguments;
}
