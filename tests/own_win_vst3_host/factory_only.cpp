#include "tests/own_win_vst3_host/build_guard.hpp"
#include "core/rack/vst3_scan_protocol.hpp"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include <bit>
#include <memory>
#include <utility>

namespace {
namespace win=voxgleam::lab::win;
namespace sc=voxgleam::rack::scan;

// Windows TUID storage is a COM GUID. Compare the full canonical component
// identifier, not the raw little-endian GUID bytes or JUCE's 32-bit hash.
sc::Uid canonical(const Steinberg::TUID& guid) noexcept {
    constexpr std::array<unsigned,16> order{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    sc::Uid result{};
    for (std::size_t i=0;i<result.size();++i) result[i]=static_cast<std::uint8_t>(guid[order[i]]);
    return result;
}

template<std::size_t N>
std::optional<std::string_view> bounded(const char (&field)[N]) noexcept {
    const auto end=std::find(field,field+N,'\0');
    if (end==field+N || end==field) return {};
    return std::string_view(field,static_cast<std::size_t>(end-field));
}

bool exactUniqueEffect(Steinberg::IPluginFactory& factory) {
    const auto want=sc::wire::uid(win::uidText);
    const auto count=factory.countClasses();
    if (!want || count<=0 || static_cast<std::size_t>(count)>sc::maxClasses) return false;
    unsigned found=0;
    for (Steinberg::int32 index=0;index<count;++index) {
        Steinberg::PClassInfo row{};
        if (factory.getClassInfo(index,&row)!=Steinberg::kResultOk) return false;
        const auto category=bounded(row.category);
        if (!category) return false;
        if (*category!=kVstAudioEffectClass) continue;
        const auto name=bounded(row.name);
        if (++found!=1 || !name || *name!=win::effectName || canonical(row.cid)!=*want) return false;
    }
    return found==1;
}

class FixtureLibrary {
public:
    explicit FixtureLibrary(const win::fs::path& image)
        :handle_(::LoadLibraryExW(image.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)) {}
    ~FixtureLibrary() { (void)close(); }
    bool close() noexcept {
        if (!handle_) return false;
        bool ended=true;
        if (initialized_) {
            const auto end=entry<Lifecycle>("ExitDll");
            ended=end && end();
            initialized_=false;
        }
        return ::FreeLibrary(std::exchange(handle_,nullptr)) && ended;
    }
    FixtureLibrary(const FixtureLibrary&)=delete;
    FixtureLibrary& operator=(const FixtureLibrary&)=delete;

    bool verifyFactory() {
        if (!handle_) return false;
        const auto get=entry<GetFactoryProc>("GetPluginFactory");
        const auto init=entry<Lifecycle>("InitDll");
        if (!get || !init || !entry<Lifecycle>("ExitDll") || !init()) return false;
        initialized_=true;
        const auto release=[](Steinberg::IPluginFactory* f) { (void)f->release(); };
        std::unique_ptr<Steinberg::IPluginFactory,decltype(release)> factory(get(),release);
        return factory && exactUniqueEffect(*factory);
    }
private:
    using Lifecycle=bool (PLUGIN_API*)();
    template<class Fn>
    Fn entry(const char* name) const noexcept {
        // GetProcAddress publishes a typeless function pointer; inspect it only
        // as the named Win32 VST3 ABI export declared by the pinned SDK.
        const auto raw=::GetProcAddress(handle_,name);
        static_assert(sizeof(raw)==sizeof(Fn));
        return std::bit_cast<Fn>(raw);
    }
    HMODULE handle_{};
    bool initialized_{};
};

bool verify() {
    if (!win::restrictProcessLoader()) return false;
    const win::fs::path exact(vgWinLabBuild::bundle);
    const win::PackageLease package(exact);
    if (!package) return false;
    {
        FixtureLibrary library(package.binary());
        if (!library.verifyFactory() || !library.close()) return false;
    } // Release the factory and unload before success.
    return win::fixedBundle(exact);
}
}

// No path or ticket args. Exit zero certifies only the compiled exact fixture
// and expected class for this child, never a scan report that can be replayed.
int main(int argc,char**) try {
    if (argc!=1) return 2;
    return verify()?0:3;
} catch (...) { return 3; }
