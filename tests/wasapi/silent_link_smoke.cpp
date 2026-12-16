#include "core/rack/wasapi_silent_probe.hpp"

namespace {
auto* volatile linkOnly = &voxgleam::rack::wasapi::runAuthorizedSilentProbe;
}
// Forces a linker reference. Even if manually started, this cannot open a device.
int main() { return linkOnly == nullptr; }
