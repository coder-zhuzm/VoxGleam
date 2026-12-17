#pragma once
#include "core/rack/scene_assembly.hpp"
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace voxgleam::rack::scene {

// One explicit private source directory and one entirely new output. The
// worker may stage bytes, but only the serialized scene owner can publish.
// A staged folder is never a selectable scene backup. No path or authority
// is read from the opaque scene data.
class StagedSceneRecovery final {
    using Path=std::filesystem::path;
    struct Node {
        std::uint64_t volume{},id{};
        bool operator==(const Node&) const=default;
    };
    struct Version {
        Node node;
        std::int64_t modified{},modifiedNs{},changed{},changedNs{};
        std::uint64_t bytes{};
        bool operator==(const Version&) const=default;
    };
public:
    class Destination final {
        friend class StagedSceneRecovery;
        Destination(Path p,Node id):root_(std::move(p)),id_(id) {}
        Path root_;
        Node id_;
    };
    [[nodiscard]] static Destination selectDestination(const Path& root) {
        if(!localRoot(root)) throw archive::Invalid("invalid recovery destination");
        return Destination(root,version(root,true).node);
    }
    [[nodiscard]] static std::unique_ptr<StagedSceneRecovery> prepare(
            Path source,const Destination& destination,std::string_view targetKey,Snapshot original,
            const RecoveryPlan& approval,std::stop_token stop={}) {
        app::detail::checkpoint(stop);
        const auto key=backupFolderKey(source);
        if(!key || !valid(destination)) throw archive::Invalid("invalid recovery directory");
        for(auto p=destination.root_;;p=p.parent_path()) {
            if(p==source) throw archive::Invalid("recovery output must not modify its source directory");
            if(p==p.parent_path()) break;
        }
        const auto before=sourceVersion(source);
        const auto disk=archive::readBackup(source.parent_path(),*key);
        if(archive::encode(disk)!=archive::encode(original) || before!=sourceVersion(source))
            throw archive::Invalid("source no longer matches reviewed scene backup");
        app::detail::checkpoint(stop);
        auto copy=original;
        bool changed=false;
        for(std::size_t i=0;i<slotCount;++i) {
            const auto issue=approval.slots[i];
            if(issue==Error::ok) continue;
            if(!copy.current.slots[i] || (issue!=Error::ambiguous && issue!=Error::blocked && issue!=Error::missing))
                throw archive::Invalid("invalid scene recovery plan");
            copy.current.slots[i].reset();
            changed=true;
        }
        if(!changed) throw archive::Invalid("no unavailable slots");
        auto pending=std::unique_ptr<StagedSceneRecovery>(new StagedSceneRecovery(
            std::move(source),before,std::move(original),approval,destination));
        if(!valid(destination)) throw archive::Invalid("destination changed");
        const auto out=archive::folder(destination.root_,targetKey);
        if(out.parent_path()!=destination.root_) throw archive::Invalid("destination changed");
        pending->batch_=std::make_unique<app::detail::Batch>(out,false);
        pending->staging_=version(pending->batch_->stage,true).node;
        if(!pending->ownsStage()) throw archive::Invalid("destination changed");
        archive::writeBackup(*pending->batch_,copy,stop);
        pending->written_=version(pending->batch_->stage/"bank.vgsc",false);
        return pending;
    }

    ~StagedSceneRecovery() {
        // Do not let Batch clean a coincidentally named folder in a parent
        // or stage that the user moved/replaced while the job was active.
        if(!batch_ || batch_->stage.empty()) return;
        try {if(ownsStage()) return;} catch(...) {}
        batch_->stage.clear();
    }
    // Metadata only here. Call from the same serialized owner that receives
    // transport and catalog changes, after checking the live UI consent.
    // This protects ordinary changes in the selected private directories,
    // not hostile concurrent local filesystem access.
    [[nodiscard]] Path publish(const Assembly& current,const RecoveryPlan& consent) {
        const auto exact=current.previewRecovery(original_);
        if(!batch_ || consent!=approval_ || !exact || *exact!=consent || !ownsStage() ||
           sourceVersion(source_)!=version_ || !exactStagedFile())
            throw archive::Invalid("scene recovery authorization or source changed");
        auto saved=batch_->out;
        batch_->publish({});
        batch_.reset();
        return saved;
    }
private:
    StagedSceneRecovery(Path s,Version v,Snapshot old,RecoveryPlan reviewed,Destination destination)
        :source_(std::move(s)),version_(v),original_(std::move(old)),approval_(reviewed),
         destination_(std::move(destination)) {}
    [[nodiscard]] bool ownsStage() const {
        return batch_ && !batch_->stage.empty() && valid(destination_) &&
            version(batch_->stage,true).node==staging_;
    }
    [[nodiscard]] bool exactStagedFile() const {
        namespace fs=std::filesystem;
        auto member=fs::directory_iterator(batch_->stage);
        if(member==fs::directory_iterator{} || member->path().filename()!="bank.vgsc" ||
           written_!=version(member->path(),false)) return false;
        return ++member==fs::directory_iterator{};
    }
    [[nodiscard]] static bool valid(const Destination& destination) {
        return localRoot(destination.root_) && version(destination.root_,true).node==destination.id_;
    }
    [[nodiscard]] static bool localRoot(const Path& dir) {
        namespace fs=std::filesystem;
        std::error_code ec;
        return dir.is_absolute() && !dir.generic_u8string().starts_with(u8"//") &&
            fs::is_directory(fs::symlink_status(dir,ec)) && !ec && fs::canonical(dir,ec)==dir && !ec;
    }
    [[nodiscard]] static Version sourceVersion(const Path& dir) {
        if(!localRoot(dir)) throw archive::Invalid("recovery source changed");
        return version(dir/"bank.vgsc",false);
    }
    [[nodiscard]] static Version version(const Path& path,bool directory) {
#ifdef _WIN32
        const auto h=::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(h==INVALID_HANDLE_VALUE) throw archive::Invalid("unreadable recovery path");
        BY_HANDLE_FILE_INFORMATION info{};
        FILE_BASIC_INFO times{};
        const bool ok=::GetFileType(h)==FILE_TYPE_DISK && ::GetFileInformationByHandle(h,&info) &&
                      ::GetFileInformationByHandleEx(h,FileBasicInfo,&times,sizeof(times));
        ::CloseHandle(h);
        const auto id=(std::uint64_t(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
        if(!ok || !id || (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) ||
           bool(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=directory || (!directory && info.nNumberOfLinks!=1))
            throw archive::Invalid("unexpected recovery path type");
        return {{info.dwVolumeSerialNumber,id},times.LastWriteTime.QuadPart,0,times.ChangeTime.QuadPart,0,
                (std::uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow};
#else
        struct stat info{};
        if(::lstat(path.c_str(),&info)!=0 || !info.st_ino ||
           (directory?!S_ISDIR(info.st_mode):(!S_ISREG(info.st_mode) || info.st_nlink!=1)))
            throw archive::Invalid("unexpected recovery path type");
#ifdef __APPLE__
        const auto m=info.st_mtimespec,c=info.st_ctimespec;
#else
        const auto m=info.st_mtim,c=info.st_ctim;
#endif
        return {{std::uint64_t(info.st_dev),std::uint64_t(info.st_ino)},m.tv_sec,m.tv_nsec,c.tv_sec,c.tv_nsec,
                static_cast<std::uint64_t>(info.st_size)};
#endif
    }
    Path source_;
    Version version_,written_{};
    Snapshot original_;
    RecoveryPlan approval_;
    Destination destination_;
    Node staging_{};
    std::unique_ptr<app::detail::Batch> batch_;
};

} // namespace voxgleam::rack::scene
