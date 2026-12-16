#pragma once
#include "../use_case/types.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(VOXGLEAM_LINK_BUNDLED_EBUR128)
#include <ebur128.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace voxgleam::analysis {
struct Levels { double integratedLufs{},truePeakDbtp{}; };
// Offline libebur128 v1.2.6 C ABI; no work on a plugin audio callback.
// The opt-in macOS desktop uses the linker-bound bundle dependency instead
// of looking up a bare library name at runtime.
struct Meter {
#if defined(VOXGLEAM_LINK_BUNDLED_EBUR128)
    using State = ::ebur128_state;
#elif defined(_WIN32)
    struct State;
    HMODULE handle{};
#else
    struct State;
    void* handle{};
#endif
    State* (*init)(unsigned,unsigned long,int){};
    void (*destroy)(State**){};
    int (*add)(State*,const float*,size_t){};
    int (*loudness)(State*,double*){};
    int (*truepeak)(State*,unsigned,double*){};
    void (*version)(int*,int*,int*){};
    std::string name;
#if !defined(VOXGLEAM_LINK_BUNDLED_EBUR128)
    template<typename T> T get(const char* symbol) const {
#ifdef _WIN32
        const auto proc=GetProcAddress(handle,symbol);
        // Windows reports generic FARPROC; the pinned C ABI supplies the exact signature.
        return proc?std::bit_cast<T>(proc):nullptr;
#else
        return reinterpret_cast<T>(dlsym(handle,symbol));
#endif
    }
#endif
    Meter() {
#if defined(VOXGLEAM_LINK_BUNDLED_EBUR128)
        init=&::ebur128_init; destroy=&::ebur128_destroy; add=&::ebur128_add_frames_float;
        loudness=&::ebur128_loudness_global; truepeak=&::ebur128_true_peak; version=&::ebur128_get_version;
#else
#ifdef _WIN32
        constexpr auto flags=LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32;
        for(auto path: {L"ebur128.dll",L"libebur128.dll",L"libebur128-1.dll"})
            if((handle=LoadLibraryExW(path,nullptr,flags))) break;
#elif defined(__APPLE__)
        handle=dlopen("libebur128.1.dylib",RTLD_NOW|RTLD_LOCAL);
#else
        handle=dlopen("libebur128.so.1",RTLD_NOW|RTLD_LOCAL);
#endif
        if(!handle) return;
        init=get<decltype(init)>("ebur128_init"); destroy=get<decltype(destroy)>("ebur128_destroy");
        add=get<decltype(add)>("ebur128_add_frames_float");
        loudness=get<decltype(loudness)>("ebur128_loudness_global");
        truepeak=get<decltype(truepeak)>("ebur128_true_peak"); version=get<decltype(version)>("ebur128_get_version");
#endif
        if(!(init&&destroy&&add&&loudness&&truepeak&&version)) return;
        int a=0,b=0,c=0; version(&a,&b,&c);
        if(a==1&&(b>2||(b==2&&c>=6))) name="libebur128 "+std::to_string(a)+"."+std::to_string(b)+"."+std::to_string(c);
    }
    Meter(const Meter&)=delete;
    Meter& operator=(const Meter&)=delete;
    ~Meter() {
#if defined(VOXGLEAM_LINK_BUNDLED_EBUR128)
        // The app's mandatory dylib is owned by the linker/loader.
#elif defined(_WIN32)
        if(handle) FreeLibrary(handle);
#else
        if(handle) dlclose(handle);
#endif
    }
    Levels measure(const std::vector<float>& x,unsigned rate,std::stop_token stop={}) const {
        app::detail::checkpoint(stop);
        if(name.empty()) throw std::runtime_error("render requires libebur128 >= 1.2.6 (ABI 1)");
        constexpr int integrated=(1<<2)|1, peak=(1<<5)|(1<<4)|1;
        State* state=init(1,rate,integrated|peak);
        if(!state) throw std::runtime_error("meter initialization failed");
        double l=0,p=0;
        bool failed=false;
        try {
            for(std::size_t i=0;!failed&&i<x.size();i+=8192) {
                app::detail::checkpoint(stop);
                failed=add(state,x.data()+i,std::min<std::size_t>(8192,x.size()-i))!=0;
            }
            failed=failed||loudness(state,&l);
            // Flush the interpolator tail after computing integrated loudness.
            constexpr float silence[128]={};
            failed=failed||add(state,silence,128)||truepeak(state,0,&p);
        } catch(...) {
            destroy(&state); throw;
        }
        destroy(&state);
        if(failed||p<=0||!std::isfinite(p)||!std::isfinite(l))
            throw std::runtime_error("meter returned no comparable signal");
        return {l,20*std::log10(p)};
    }
};
}
