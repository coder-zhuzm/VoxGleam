// Compile-only contract between the injected Windows bridge and desktop Host.
// No Windows SDK, JUCE peer, OS permission query or audio calls.
#include "core/recording/windows_capture_bridge.hpp"
#include "apps/desktop/raw_capture_host.hpp"
template class desktop::raw_capture_host::Host<voxgleam::recording::windows_capture::Bridge>;
