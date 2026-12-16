#include "tests/own_mac_vst3_host/build_guard.hpp"
#include "core/rack/vst3_scan_protocol.hpp"
#include "public.sdk/source/vst/hosting/module.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#if !defined(__APPLE__) || (!defined(__aarch64__) && !defined(__arm64__))
#error "This helper is private to the native Apple Silicon stopped VST3 lab."
#endif

// A fixed-bundle child, not a scanner for arbitrary VST3 packages. Arguments
// consisting of the inherited local ticket/protocol and exactly the compiled
// package are accepted solely to reuse Coordinator's bounded job lifetime.
namespace {
namespace sc=voxgleam::rack::scan;
namespace mac=voxgleam::lab::mac;
namespace fs=sc::fs;
constexpr auto expectedUid="ABCDEF019182FAEB56674C6D56673031";

class Fd {
public:
    explicit Fd(int value):value_(value) {}
    ~Fd() { if (value_>=0) ::close(value_); }
    Fd(const Fd&)=delete;
    Fd& operator=(const Fd&)=delete;
    [[nodiscard]] int value() const {return value_;}
private:
    int value_;
};

bool ownReplyDirectory(const fs::path& reply) {
    if (!reply.is_absolute() || reply.filename()!=sc::resultName) return false;
    const auto folder=reply.parent_path();
    const auto name=folder.filename().string();
    return name.size()==13 && name.starts_with("vgscan-") &&
        std::all_of(name.begin()+7,name.end(),[](char c) {
            return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9');
        }) &&
        folder.parent_path()==fs::canonical(fs::temp_directory_path()) &&
        fs::is_directory(fs::symlink_status(folder)) && fs::canonical(folder)==folder;
}

bool writeReply(int directory,sc::Ticket id,std::span<const sc::Class> rows) {
    const auto encoded=sc::wire::encode(id,rows);
    if (!encoded) return false;
    Fd file(::openat(directory,sc::resultName,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
    if (file.value()<0) return false;
    std::string_view rest(*encoded);
    while (!rest.empty()) {
        const auto n=::write(file.value(),rest.data(),rest.size());
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return false;
        rest.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
}

int list(int argc,char** argv) {
    if (argc!=5 || std::string_view(argv[1])!="--scan") return 2;
    const auto id=sc::wire::ticket(std::string_view(argv[2]));
    const fs::path module(argv[3]),reply(argv[4]);
    // Refuse all other executable/package/reply paths before running
    // CFBundle factory code. The worker doesn't enumerate system/user dirs.
    if (!id || !ownReplyDirectory(reply) || !mac::fixedBundle(module)) return 2;
    Fd directory(::open(reply.parent_path().c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
    struct stat metadata{};
    if (directory.value()<0 || ::fstat(directory.value(),&metadata) || !S_ISDIR(metadata.st_mode) ||
        metadata.st_uid!=::geteuid() || (metadata.st_mode&0777)!=0700) return 2;

    const auto expected=sc::wire::uid(expectedUid);
    if (!expected) return 3;
    const auto path=module.generic_u8string();
    std::vector<sc::Class> found;
    {
        std::string ignoredDetail; // no local paths or bundle internals in replies
        const auto native=VST3::Hosting::Module::create({path.begin(),path.end()},ignoredDetail);
        if (!native || native->getFactory().classCount()>sc::maxClasses) return 3;
        const auto classes=native->getFactory().classInfos();
        if (classes.size()>sc::maxClasses) return 3;
        for (const auto& row:classes) {
            if (row.category()!=kVstAudioEffectClass) continue;
            const auto uid=sc::wire::uid(row.ID().toString());
            if (!uid || *uid!=*expected || row.name()!="VoxGleam" || !found.empty()) return 3;
            found.push_back({*uid,row.name()});
        }
        // Metadata only. Release the SDK factory before returning a receipt;
        // there is no AudioProcessor instance, editor, output or AU registrar.
    }
    if (found.size()!=1 || !mac::fixedBundle(module)) return 3;
    return writeReply(directory.value(),*id,found)?0:3;
}
}

int main(int argc,char** argv) {
    @autoreleasepool {
        try { return list(argc,argv); }
        catch (...) { return 3; }
    }
}
