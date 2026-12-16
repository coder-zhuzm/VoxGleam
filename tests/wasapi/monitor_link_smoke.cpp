#include "core/rack/wasapi_monitor_lab.hpp"

namespace {
auto volatile linkOnly = &voxgleam::rack::wasapi::MonitorLab::run;
}
// ODR-use creates a link reference. This executable cannot call the method.
int main() { return linkOnly == nullptr; }
