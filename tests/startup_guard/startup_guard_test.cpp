#include "apps/desktop/startup_guard_entry.hpp"
#include <array>
#include <cstdio>
#include <initializer_list>
#include <new>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace sg=voxgleam::desktop::singleton;
namespace {
static_assert(std::is_default_constructible_v<sg::LaunchGuard>);
static_assert(!std::is_copy_constructible_v<sg::LaunchGuard>);
static_assert(!std::is_move_constructible_v<sg::LaunchGuard>);
static_assert(noexcept(std::declval<sg::LaunchGuard&>().claim(sg::Scope::production)));
#if defined(VG_EXPECT_AUDIO_LAB)
static_assert(sg::desktopScope==sg::Scope::audioLab);
static_assert(std::string_view(sg::desktopTitle)=="VoxGleam Audio Lab");
#else
static_assert(sg::desktopScope==sg::Scope::production);
static_assert(std::string_view(sg::desktopTitle)=="VoxGleam");
#endif

enum class Event { construct, claim, inspectArgs, openWindow, shutdown, windowDestroyed, release };
struct State {
    sg::Claim planned{};
    sg::Scope actualScope{sg::Scope::production};
    bool allocationFails{},held{};
    unsigned count{};
    std::array<Event,12> events{};
    void event(Event now) noexcept {events[count++]=now;}
};
State trace;
void check(bool yes,const char* why) {if(!yes) throw std::runtime_error(why);}
void expected(std::initializer_list<Event> exact) {
    check(trace.count==exact.size(),"unexpected number of pre-framework or lifetime events");
    unsigned at=0;
    for(auto one:exact)
        check(trace.events[at++]==one,"framework/lifetime events out of order");
    check(!trace.held,"test guard was not released");
}
struct FakeGuard {
    FakeGuard() {
        trace.event(Event::construct);
        if(trace.allocationFails) throw std::bad_alloc{};
    }
    ~FakeGuard() {
        trace.event(Event::release);
        trace.held=false;
    }
    FakeGuard(const FakeGuard&)=delete;
    FakeGuard& operator=(const FakeGuard&)=delete;
    sg::Claim claim(sg::Scope which) noexcept {
        trace.event(Event::claim);
        trace.actualScope=which;
        trace.held=trace.planned==sg::Claim::primary;
        return trace.planned;
    }
};
struct FakeWindow {
    FakeWindow() {check(trace.held,"Window created without the primary guard");trace.event(Event::openWindow);}
    ~FakeWindow() {
        if(!trace.held) std::terminate();
        trace.event(Event::windowDestroyed);
    }
};
void primary(sg::Scope scope) {
    trace={sg::Claim::primary};
    const auto code=sg::guardedMain<FakeGuard>(scope,[&]{
        check(trace.held,"argument inspection before primary claim");
        trace.event(Event::inspectArgs);
        FakeWindow w;
        trace.event(Event::shutdown);
        return 17; // forward the actual primary app result
    });
    check(code==17 && trace.actualScope==scope,"primary lost trusted scope or return code");
    expected({Event::construct,Event::claim,Event::inspectArgs,Event::openWindow,
              Event::shutdown,Event::windowDestroyed,Event::release});
}
void deny(sg::Claim result,int code) {
    trace={result};
    const auto got=sg::guardedMain<FakeGuard>(sg::desktopScope,[]{
        trace.event(Event::inspectArgs);
        FakeWindow w;
        return 12;
    });
    check(got==code && trace.actualScope==sg::desktopScope,"deny outcome or scope incorrectly mapped");
    expected({Event::construct,Event::claim,Event::release});
}
void allocateFailure() {
    trace={sg::Claim::primary};
    trace.allocationFails=true;
    check(sg::guardedMain<FakeGuard>(sg::desktopScope,[]{
        trace.event(Event::inspectArgs);
        return 0;
    })==sg::startupUnavailableExit,"guard allocation failure wasn't fail-closed");
    expected({Event::construct});
}
void unwind() {
    trace={sg::Claim::primary};
    struct PrimaryFailure {};
    bool propagated=false;
    try {
        sg::guardedMain<FakeGuard>(sg::desktopScope,[]{
            FakeWindow w;
            throw PrimaryFailure{};
            return 0;
        });
    } catch(const PrimaryFailure&) {propagated=true;}
    check(propagated,"primary failure was hidden as a startup guard error");
    expected({Event::construct,Event::claim,Event::openWindow,Event::windowDestroyed,Event::release});
}
}
int main() try {
    primary(sg::desktopScope);
    deny(sg::Claim::existingNotified,0);
    deny(sg::Claim::existingUnreachable,sg::existingUnreachableExit);
    deny(sg::Claim::unavailable,sg::startupUnavailableExit);
    deny(static_cast<sg::Claim>(99),sg::startupUnavailableExit);
    allocateFailure();
    unwind();
    std::printf("PASS pre-framework launch routing, fail-closed and guard lifetime (%s)\n",sg::desktopTitle);
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL: %s\n",e.what());
    return 1;
}
