#include "core/rack/wasapi_monitor_lab.hpp"

namespace {
namespace wa = voxgleam::rack::wasapi;
using Plain = wa::LabReport (wa::MonitorLab::*)(const wa::PairChoice&, wa::LabRequest) noexcept;
using WithBacking = wa::LabReport (wa::MonitorLab::*)(const wa::PairChoice&, wa::LabRequest,
                                                     std::shared_ptr<wa::backing::Lane>) noexcept;
Plain volatile plainLink = static_cast<Plain>(&wa::MonitorLab::run);
WithBacking volatile backingLink = static_cast<WithBacking>(&wa::MonitorLab::run);
}
// Create link references to both overloads without calling either.
int main() { return plainLink == nullptr || backingLink == nullptr; }
