#include "apps/rack-scan/inspect.hpp"
#include "public.sdk/source/vst/hosting/module.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"

// Linked against the pinned VST3 SDK only in the separately launched helper.
// Enumerate factory metadata, without creating an instance or audio route.
namespace sc=voxgleam::rack::scan;
int enumerate(sc::Ticket id,const sc::fs::path& path,const sc::fs::path& reply) {
    if (!id || !sc::wire::explicitModule(path) || !reply.is_absolute() ||
        reply.filename()!=sc::resultName) return 2;
    const auto u8=path.generic_u8string();
    std::vector<sc::Class> found;
    {
        std::string detail;
        auto module=VST3::Hosting::Module::create({u8.begin(),u8.end()},detail);
        if (!module || module->getFactory().classCount()>sc::maxClasses) return 3;
        const auto list=module->getFactory().classInfos();
        if (list.size()>sc::maxClasses) return 3;
        for (const auto& entry:list) {
            if (entry.category()!=kVstAudioEffectClass) continue;
            auto id=sc::wire::uid(entry.ID().toString());
            if (!id) return 3;
            found.push_back({*id,entry.name()});
        }
        // Finish SDK teardown before reporting success.
    }
    return sc::wire::write(reply,id,found)?0:3;
}

#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
    if (argc==2 && std::wstring_view(argv[1])==L"--help") return sc::cli::usage();
    if (argc==3 && std::wstring_view(argv[1])==L"--inspect") return sc::cli::inspect(argv[2]);
    if (argc!=5 || std::wstring_view(argv[1])!=L"--scan") return 2;
    const auto id=sc::wire::ticket(std::wstring_view(argv[2]));
    return id?enumerate(*id,argv[3],argv[4]):2;
} catch (...) { return 3; }
#else
int main(int argc,char** argv) try {
    if (argc==2 && std::string_view(argv[1])=="--help") return sc::cli::usage();
    if (argc==3 && std::string_view(argv[1])=="--inspect") return sc::cli::inspect(argv[2]);
    if (argc!=5 || std::string_view(argv[1])!="--scan") return 2;
    const auto id=sc::wire::ticket(std::string_view(argv[2]));
    return id?enumerate(*id,argv[3],argv[4]):2;
} catch (...) { return 3; }
#endif
