// SPDX-License-Identifier: MIT
// Unmounted output-only native lifecycle with injectable HAL operations.
#pragma once
#include "apps/desktop/timeline_stereo_audition_route.hpp"

namespace voxgleam::desktop::timeline_mac_output_boundary {
namespace route=timeline_stereo_audition_route;
using route::SubmitBlock;
using Cookie=route::Route::Cookie;
using Token=std::uintptr_t;
using Selected=route::Reviewed;

// Only the app's existing process-slot/audio graph owner can supply this.
// Retain until actual native stop, observer removal, disposal, and callback
// drain. No substitute static mutex, fake slot, mono ClipSet or sealed Pair.
class ProcessPermit {
public:
    virtual ~ProcessPermit()=default;
    [[nodiscard]] virtual bool current(const Selected&,const Cookie&) const noexcept=0;
    [[nodiscard]] virtual std::stop_token lifetime() const noexcept=0;
};
using Acquire=std::function<std::shared_ptr<const ProcessPermit>(const Selected&,const Cookie&)>;

// Process-local callback cookie registry, NOT transport/device ownership.
// Callbacks carry a never-reused numeric token, not a captured object pointer
// or a reference-count operation. Stale numeric callbacks cannot access a
// replacement route even if HAL reports them after positive close.
class CallbackRegistry final {
public:
    struct Context {
        const Token token;
        const unsigned rate;
        const Cookie route;
        const std::stop_token slot;
    };
    [[nodiscard]] static Token next() noexcept {
        auto previous=sequence_.load(std::memory_order_relaxed);
        while(previous!=std::numeric_limits<Token>::max())
            if(sequence_.compare_exchange_weak(previous,previous+1,std::memory_order_relaxed))return previous+1;
        return 0;
    }
    [[nodiscard]] static bool install(const Context& owner) noexcept {
        if(!owner.token || !owner.route || !owner.rate || !owner.slot.stop_possible() || owner.slot.stop_requested())return false;
        const Context* none=nullptr;
        if(!bound_.compare_exchange_strong(none,&owner))return false;
        live_.store(owner.token);
        admitted_.store(owner.token);
        return true;
    }
    [[nodiscard]] static bool current(Token token) noexcept {return token && live_.load()==token;}
    static void revoke(Token token) noexcept {
        Pin pin(token);
        if(pin.context) {
            pin.context->route->revoke(); // old exact cell is sealed before native close
            live_.compare_exchange_strong(token,0);
        }
    }
    // Calling SDK stop must be positively acknowledged (or start was never
    // attempted) before the owner closes admission. Keep already-entered
    // thunks pinned across the ENTIRE native buffer and action-flag ABI.
    [[nodiscard]] static bool sealAndIdle(const Context& owner) noexcept {
        if(bound_.load()!=&owner || current(owner.token))return false;
        auto token=owner.token;
        admitted_.compare_exchange_strong(token,0);
        return !admitted_.load() && readers_.load()==0;
    }
    // Called after positive native unregistration/disposal, not a substitute
    // for sealing and waiting for an idle callback before teardown starts.
    [[nodiscard]] static bool retire(const Context& owner) noexcept {
        if(current(owner.token) || admitted_.load() || readers_.load()!=0)return false;
        const auto* expected=&owner;
        return bound_.compare_exchange_strong(expected,nullptr);
    }

    struct Outcome {
        SubmitBlock disposition{SubmitBlock::drop};
        bool malformed{};
    };
    struct NativePlanes {void* left{};void* right{};std::size_t leftBytes{},rightBytes{};unsigned frames{};};
private:
    struct Pin {
        explicit Pin(Token key) noexcept {
            if(!key || admitted_.load()!=key)return;
            readers_.fetch_add(1);
            if(admitted_.load()==key)context=bound_.load();
            if(!context)readers_.fetch_sub(1);
        }
        ~Pin(){if(context)readers_.fetch_sub(1);}
        Pin(const Pin&)=delete;
        Pin& operator=(const Pin&)=delete;
        const Context* context{};
    };
public:
    // This witness is available only on the stack of insideNativeThunk.
    // Do not escape it or pass native pointers to asynchronous work. Pointers,
    // action flags, and even buffer list shape are untouched before admission.
    class Entered final {
    public:
        Entered(const Entered&)=delete;
        Entered& operator=(const Entered&)=delete;
        void fault() const noexcept {CallbackRegistry::revoke(context_.token);}
        [[nodiscard]] Outcome deliver(NativePlanes view) const noexcept {
            return deliverAtGate(view,[]() noexcept {});
        }
        template<class BeforeSubmit>
            requires std::is_nothrow_invocable_v<BeforeSubmit>
        [[nodiscard]] Outcome deliverAtGate(NativePlanes view,BeforeSubmit interpose) const noexcept {
            if(!planes(view)) {fault();return {SubmitBlock::drop,true};}
            auto l=std::span(static_cast<float*>(view.left),view.frames);
            auto r=std::span(static_cast<float*>(view.right),view.frames);
            const auto fill=!current(context_.token) || context_.slot.stop_requested()?route::Rendered{}:
                context_.route->render(l,r,context_.rate);
            std::invoke(std::move(interpose));
            if(fill.disposition==SubmitBlock::audio && current(context_.token) && !context_.slot.stop_requested() &&
               context_.route->maySubmit())return {SubmitBlock::audio,false};
            // Early/EOF/revoked-but-still-admitted callbacks keep real
            // zero-filled silence; a sealed/stale thunk touches nothing.
            std::ranges::fill(l,0.f);std::ranges::fill(r,0.f);
            return {SubmitBlock::silence,false};
        }
    private:
        friend class CallbackRegistry;
        explicit Entered(const Context& c):context_(c) {}
        const Context& context_;
    };
    template<class Result,class ABI>
        requires std::is_nothrow_invocable_r_v<Result,ABI,const Entered&>
    [[nodiscard]] static Result insideNativeThunk(Token key,Result rejected,ABI nativeAbi) noexcept {
        const Pin pin(key);
        if(!pin.context)return rejected;
        return std::invoke(std::move(nativeAbi),Entered(*pin.context));
    }
    [[nodiscard]] static Outcome deliver(Token key,NativePlanes view) noexcept {
        return insideNativeThunk(key,Outcome{},[&](const Entered& c) noexcept {return c.deliver(view);});
    }
private:
    [[nodiscard]] static bool planes(NativePlanes p) noexcept {
        if(!p.left || !p.right || !p.frames || p.frames>route::packet::Selection::maxCallbackFrames ||
           p.leftBytes!=p.frames*sizeof(float) || p.rightBytes!=p.leftBytes ||
           reinterpret_cast<Token>(p.left)%alignof(float) || reinterpret_cast<Token>(p.right)%alignof(float))return false;
        const auto left=reinterpret_cast<Token>(p.left),right=reinterpret_cast<Token>(p.right);
        return left>right?left-right>=p.leftBytes:right-left>=p.leftBytes;
    }
    static_assert(std::atomic<Token>::is_always_lock_free && std::atomic<const Context*>::is_always_lock_free);
    inline static std::atomic<Token> live_{},admitted_{},readers_{},sequence_{};
    inline static std::atomic<const Context*> bound_{};
};

template<class SDK>
class Unit final {
    using Context=CallbackRegistry::Context;
    struct SlotSignal {
        Token token;
        void operator()() const noexcept {CallbackRegistry::revoke(token);}
    };
    using SlotListener=std::stop_callback<SlotSignal>;
    struct Active {
        Selected exact;
        Context callback;
        std::shared_ptr<const ProcessPermit> slot;
        std::unique_ptr<SDK> sdk;
        bool createAttempt{},hookAttempt{},initAttempt{},watchAttempt{},startAttempt{};
        std::unique_ptr<SlotListener> invalidation;
    };
public:
    using Factory=std::function<std::unique_ptr<SDK>()>;
    Unit(Factory make,Acquire acquire):make_(std::move(make)),acquire_(std::move(acquire)) {}
    Unit(const Unit&)=delete;
    Unit& operator=(const Unit&)=delete;
    ~Unit() {
        // No optimistic native disposal or release from a destructor. The
        // graph owner must positively drain first; if it didn't, keep the
        // exact unit, slot, PCM and cookie quarantined for process lifetime.
        if(active_) {
            CallbackRegistry::revoke(active_->callback.token);
            (void)active_.release();
        }
    }

    [[nodiscard]] bool begin(const Selected& exact,const Cookie& cookie) noexcept try {
        if(active_ || !cookie || !valid(exact) || !make_ || !acquire_)return false;
        auto sdk=make_();
        if(!sdk || !sdk->observeExactOutput(exact.endpoint))return false;
        auto slot=acquire_(exact,cookie);
        if(!slot || !slot->current(exact,cookie))return false;
        const auto signal=slot->lifetime();
        const auto token=CallbackRegistry::next();
        if(!token || !signal.stop_possible() || signal.stop_requested())return false;
        auto staged=std::unique_ptr<Active>(new Active{exact,{token,exact.output.rate,cookie,signal},
                                                       std::move(slot),std::move(sdk),false,false,false,false,false,{}});

        if(!CallbackRegistry::install(staged->callback))return false;
        active_=std::move(staged); // partial acquisition retained before any native create attempt
        auto& a=*active_;
        a.invalidation=std::make_unique<SlotListener>(signal,SlotSignal{token});
        if(!valid(exact) || !a.slot->current(exact,cookie) || !CallbackRegistry::current(token))return fail();
        a.createAttempt=true;
        if(!a.sdk->createOutputHAL() || !a.sdk->disableInputBusOne() || !a.sdk->enableOutputBusZero() ||
           !a.sdk->bindOutputObject(exact.endpoint.object) || !a.sdk->planarStereo(exact.output.rate))return fail();
        a.hookAttempt=true;
        if(!a.sdk->installRender(token))return fail();
        a.initAttempt=true;
        if(!a.sdk->initialize())return fail();
        a.watchAttempt=true;
        if(!a.sdk->watchExactOutput(exact.endpoint,token) || !verified(a))return fail();
        a.startAttempt=true;
        if(!a.sdk->startOutput() || !a.sdk->running() || !verified(a))return fail();
        return true; // upper exact Route alone arms PCM after its independent graph recheck
    } catch(...) {return fail();}

    [[nodiscard]] bool drain(const Selected& exact,const Cookie& cookie) noexcept try {
        if(!active_)return true; // no unit or callback acquired
        auto& a=*active_;
        if(a.exact!=exact || !cookie || a.callback.route.get()!=cookie.get() ||
           a.callback.route.owner_before(cookie) || cookie.owner_before(a.callback.route))return false;
        CallbackRegistry::revoke(a.callback.token);
        // Undo attempted phases in safe order, never advance past negative
        // acknowledgments. SDK teardown methods are exact and idempotent.
        if(a.startAttempt) {if(!a.sdk->stopOutput())return false;a.startAttempt=false;}
        // Destructive SDK teardown cannot run while a native ABI thunk
        // still owns an AudioBufferList or its action-flags pointer.
        if(!CallbackRegistry::sealAndIdle(a.callback))return false;
        if(a.watchAttempt) {if(!a.sdk->unwatch())return false;a.watchAttempt=false;}
        if(a.initAttempt) {if(!a.sdk->uninitialize())return false;a.initAttempt=false;}
        if(a.hookAttempt) {if(!a.sdk->removeRender())return false;a.hookAttempt=false;}
        if(a.createAttempt) {if(!a.sdk->dispose())return false;a.createAttempt=false;}
        if(!CallbackRegistry::retire(a.callback))return false;
        active_.reset(); // releases the injected real slot only after exact positive drain
        return true;
    } catch(...) {return false;}

    [[nodiscard]] bool occupied() const noexcept {return bool(active_);}
    [[nodiscard]] bool invalidated() const noexcept {
        return active_ && !CallbackRegistry::current(active_->callback.token);
    }
private:
    static bool valid(const Selected& exact) noexcept {
        using route::endpoints::Transport;
        const auto& e=exact.endpoint;
        return exact.authority.alive() && exact.output.approved(e.rate) &&
               (e.rate==44100 || e.rate==48000) && e.object && e.object==exact.output.endpoint &&
               e.output.channels==2 && !e.uid.empty() && e.uid.find('\0')==std::string::npos &&
               (e.transport==Transport::builtIn || e.transport==Transport::usb || e.transport==Transport::bluetooth);
    }
    [[nodiscard]] static bool verified(Active& a) {
        return valid(a.exact) && a.slot->current(a.exact,a.callback.route) && CallbackRegistry::current(a.callback.token) &&
               a.sdk->observeExactOutput(a.exact.endpoint) &&
               a.sdk->verifyOutputUnit(a.exact.endpoint.object,a.exact.output.rate) &&
               valid(a.exact) && a.slot->current(a.exact,a.callback.route) && a.slot->lifetime()==a.callback.slot &&
               !a.callback.slot.stop_requested() && CallbackRegistry::current(a.callback.token);
    }
    [[nodiscard]] bool fail() noexcept {
        if(active_)CallbackRegistry::revoke(active_->callback.token);
        return false; // Route/Workbench pair supplies the exact drain, never retry start here
    }
    const Factory make_;
    const Acquire acquire_;
    std::unique_ptr<Active> active_;
};
}
