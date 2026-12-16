#include <voxgleam/chain.hpp>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace {
thread_local bool watching = false;
thread_local unsigned allocations = 0;
void* allocate(std::size_t n) {
    if (watching) ++allocations;
    if (void* p = std::malloc(n == 0 ? 1 : n)) return p;
    throw std::bad_alloc();
}
}
// This test traps ordinary C++ new/new[] inside DSP calls, not OS allocations,
// aligned allocations, or direct C malloc calls in the hosting application.
void* operator new(std::size_t n) { return allocate(n); }
void* operator new[](std::size_t n) { return allocate(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

int main() {
    using namespace voxgleam::dsp;
    std::array<float, 128> chunk{};
    Chain chain;
    if (!chain.prepare(48000)) return 1;
    Params p{80, {Eq{340,1.2,-1}, Eq{2300,2,2.5}}, {-18,2,10,200}, {6400,3}, -1};
    double accumulated = 0;
    watching = true;
    for (int k = 0; k < 3000; ++k) {
        if (k % 15 == 0 && !chain.setParams(k % 30 == 0 ? p : Params{})) return 1;
        chunk.fill(k % 2 == 0 ? .4f : -.4f);
        chain.process(chunk.data(), chunk.size());
        accumulated += std::abs(chunk[0]);
    }
    watching = false;
    if (!(std::isfinite(accumulated) && accumulated > 0)) return 1;
    std::printf("DSP: %u ordinary C++ allocations in 3000 blocks/200 switches\n", allocations);
    return allocations == 0 ? 0 : 1;
}
