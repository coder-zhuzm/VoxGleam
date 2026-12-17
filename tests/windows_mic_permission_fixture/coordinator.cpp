#include "coordinator.hpp"
#include <cstdlib>
#include <iostream>
#include <string_view>

using namespace vg_mic_permission_fixture;
void require(bool condition, unsigned line) {
    if (!condition) { std::cerr << "failure at line " << line << '\n'; std::exit(EXIT_FAILURE); }
}
#define CHECK(...) require(static_cast<bool>((__VA_ARGS__)), __LINE__)
template<class T> T value(std::optional<T> v) {
    CHECK(v);
    return *v;
}
constexpr Scope a{1,2,3,4,5,6,7,8};
void immediate() {
    Coordinator p;
    CHECK(!p.explicitRequest());
    p.arm(a);
    CHECK(!p.beginRead()); // arm/idle is not an explicit gesture
    const auto t = value(p.explicitRequest());
    CHECK(!p.beginRead());
    CHECK(!p.explicitRequest());
    p.completed(t,Access::allowed);
    CHECK(p.checked(value(p.beginRead()),Access::allowed));
}
void status() {
    for (const auto state : {Access::unknown,Access::denied,Access::promptRequired,Access::notDeclared}) {
        Coordinator p;
        p.arm(a);
        const auto t = value(p.explicitRequest());
        p.completed(t,state);
        p.completed(t,Access::allowed); // stale duplicate cannot change denial
        CHECK(!p.beginRead());
        const auto next = value(p.explicitRequest());
        p.completed(next,Access::allowed);
        CHECK(!p.checked(value(p.beginRead()),state));
        CHECK(!p.beginRead());
        CHECK(!p.explicitRequest()); // requires owner re-arm after uncertainty
    }
}
void tokens() {
    Coordinator p;
    p.arm(a);
    const auto t = value(p.explicitRequest());
    auto wrong = t;
    ++wrong.generation;
    p.completed(wrong,Access::allowed);
    wrong = t;
    ++wrong.scope.capabilityObject;
    p.completed(wrong,Access::allowed);
    CHECK(!p.beginRead());
    CHECK(!p.explicitRequest());
    p.completed(t,Access::allowed);
    const auto r = value(p.beginRead());
    auto wrongRead = r;
    ++wrongRead.attempt.scope.user;
    CHECK(!p.checked(wrongRead,Access::allowed));
    CHECK(!p.beginRead());
    CHECK(p.checked(r,Access::allowed));
    CHECK(!p.checked(r,Access::allowed));
}
void cancellation() {
    Coordinator p;
    p.arm(a);
    const auto t = value(p.explicitRequest());
    p.invalidate(); // cancel or timeout cannot attest native prompt retirement
    p.arm(a);
    CHECK(!p.explicitRequest());
    p.completed(t,Access::allowed);
    CHECK(!p.beginRead());
    const auto newAttempt = value(p.explicitRequest());
    CHECK(newAttempt != t);
    p.completed(t,Access::allowed);
    CHECK(!p.beginRead());
    p.completed(newAttempt,Access::allowed);
    CHECK(p.checked(value(p.beginRead()),Access::allowed));
}
void notification() {
    Coordinator p;
    p.arm(a);
    auto t = value(p.explicitRequest());
    p.accessChanged(a.capabilityObject,a.subscription+1); // stale watch
    p.completed(t,Access::allowed);
    auto r = value(p.beginRead());
    p.accessChanged(a.capabilityObject,a.subscription);
    CHECK(!p.checked(r,Access::allowed));
    CHECK(!p.explicitRequest());
    p.arm(a);
    t = value(p.explicitRequest());
    p.accessChanged(a.capabilityObject,a.subscription);
    p.completed(t,Access::allowed);
    CHECK(!p.beginRead());
}
void scope() {
    for (auto member : {&Scope::application,&Scope::user,&Scope::capabilityObject,&Scope::subscription,
                        &Scope::view,&Scope::catalog,&Scope::incarnation,&Scope::policy}) {
        Coordinator p;
        auto b = a;
        b.*member = 0;
        p.arm(b);
        CHECK(!p.explicitRequest());
        p.arm(a);
        const auto t = value(p.explicitRequest());
        p.completed(t,Access::allowed);
        const auto r = value(p.beginRead());
        b.*member = a.*member + 1;
        p.arm(b);
        CHECK(!p.checked(r,Access::allowed));
        CHECK(!p.beginRead());
        const auto next = value(p.explicitRequest());
        p.completed(t,Access::allowed);
        CHECK(!p.beginRead());
        p.completed(next,Access::allowed);
        CHECK(p.checked(value(p.beginRead()),Access::allowed));
    }
}
void shutdown() {
    Coordinator p;
    p.arm(a);
    const auto t = value(p.explicitRequest());
    p.shutdown();
    p.completed(t,Access::allowed);
    p.arm(a);
    CHECK(!p.explicitRequest());
    CHECK(!p.beginRead());
}
void observation() {
    Coordinator p;
    p.arm(a);
    p.completed(value(p.explicitRequest()),Access::allowed);
    const auto first = value(p.beginRead());
    CHECK(p.checked(first,Access::allowed));
    const auto later = value(p.beginRead());
    // No event arrived, so an earlier result cannot replace this new read.
    CHECK(!p.checked(first,Access::allowed));
    CHECK(!p.checked(later,Access::denied));
    CHECK(!p.beginRead());
    CHECK(!p.checked(later,Access::allowed)); // no auto-recovery
}
int main(int argc,char** argv) {
    if (argc != 2) return EXIT_FAILURE;
    const std::string_view key{argv[1]};
    if (key=="immediate") immediate();
    else if (key=="status") status();
    else if (key=="tokens") tokens();
    else if (key=="cancellation") cancellation();
    else if (key=="notification") notification();
    else if (key=="scope") scope();
    else if (key=="shutdown") shutdown();
    else if (key=="observation") observation();
    else return EXIT_FAILURE;
}
