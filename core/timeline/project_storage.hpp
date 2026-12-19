// MIT. Explicit local storage for linked-edit metadata; never opens media.
#pragma once
#include "core/timeline/project_document.hpp"
#include "core/recording/native_capture_destination.hpp"
#include "core/use_case/suggestion_file.hpp"
#include <functional>

namespace voxgleam::timeline::project_storage {
namespace d=document;
namespace native=recording::native_capture_destination;
enum class Request { saveNew, openChosen };
enum class Status { saved, opened, cancelled, stale, unsupported, unsafe, exists, io, invalidDocument,
    // Exclusive publication already happened. Never remove the final file or
    // automatically retry this save; offer to reopen the chosen document.
    publishedSyncUnconfirmed };
struct Result {
    Status status{Status::io};
    d::Error document{d::Error::none};
    std::optional<Editor> editor;
};

// Non-reused generations issued/updated by the owner of the project view.
// editorInstance binds the exact Editor lifetime, not revision 1 shared by
// newly opened editors. For open, editorRevision can be 0 when there is none.
struct Scope {
    d::Key project{};
    Id editorInstance{},editorRevision{},mediaGeneration{},chooserGeneration{};
    friend bool operator==(const Scope&,const Scope&)=default;
};
struct Observed {
    Scope scope;
    // Owned, freshly verified and project-scoped metadata only. The host
    // keeps the immutable authorized RAW/Wet evidence alive; project bytes
    // do not generate any Binding or grant access to a recording.
    std::vector<d::Binding> sources;
};

#if (defined(__linux__) && defined(SYS_renameat2)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
inline constexpr bool supported=true;
namespace detail {
namespace fd=recording::native_capture_destination::detail;
namespace local=app::suggestion_file::detail;

[[nodiscard]] inline bool validName(std::string_view leaf) noexcept {
    if(leaf.size()<=8 || leaf.size()>128 || !leaf.ends_with(".vgedits") || leaf[0]=='.' || leaf[0]==' ') return false;
    for(const auto b:leaf)
        if(static_cast<unsigned char>(b)<32 || b==127 || b=='/' || b=='\\' || b==':') return false;
    return true;
}
[[nodiscard]] inline bool sameSources(std::span<const d::Binding> a,std::span<const d::Binding> b) noexcept {
    return std::ranges::equal(a,b,[](const auto& x,const auto& y){
        return x.key==y.key && x.publishedVersion==y.publishedVersion &&
               x.rawPcm==y.rawPcm && x.wetPcm==y.wetPcm && x.current==y.current;
    });
}
[[nodiscard]] inline bool privateFile(int handle,struct stat& info) noexcept {
    return ::fstat(handle,&info)==0 && local::eligibleEntry(info) && info.st_uid==::geteuid() &&
           (info.st_mode&07777)==0600 && fd::noExternalAcl(handle);
}
[[nodiscard]] inline bool namedFile(int dir,const char* leaf,const struct stat& expected) noexcept {
    struct stat named{};
    return ::fstatat(dir,leaf,&named,AT_SYMLINK_NOFOLLOW)==0 && fd::sameWrittenFile(expected,named);
}
[[nodiscard]] inline Status publish(int stage,const char* name,int parent,const char* leaf) noexcept {
#if defined(__APPLE__)
    const auto rc=::renameatx_np(stage,name,parent,leaf,RENAME_EXCL);
#else
    const auto rc=::syscall(SYS_renameat2,stage,name,parent,leaf,RENAME_NOREPLACE);
#endif
    if(rc==0) return Status::saved;
    if(errno==EEXIST||errno==ENOTEMPTY) return Status::exists;
    if(errno==ENOTSUP||errno==ENOSYS||errno==EINVAL) return Status::unsupported;
    return Status::io;
}
[[nodiscard]] inline bool seeklessRead(int handle,std::span<std::uint8_t> bytes,std::stop_token stop) noexcept {
    for(std::size_t at=0;at<bytes.size();) {
        if(stop.stop_requested()) return false;
        const auto n=::pread(handle,bytes.data()+at,std::min<std::size_t>(16384,bytes.size()-at),static_cast<off_t>(at));
        if(n<0 && errno==EINTR) continue;
        if(n<=0) return false;
        at+=static_cast<std::size_t>(n);
    }
    return true;
}

// Physical validity, private mode, held FD and nofollow name from the same
// existing WAV transaction; leaf content is our edit manifest, not audio.
class Stage final {
public:
    static constexpr char leaf[]="linked.vgedits";
    explicit Stage(int parent) noexcept:parent_(parent){}
    Stage(const Stage&)=delete;
    ~Stage() {
        struct stat d{}, f{};
        if(!stageKnown_ || ::fstatat(parent_,name_.c_str(),&d,AT_SYMLINK_NOFOLLOW)!=0 ||
           !fd::same(directoryIdentity_,d)) return;
        if(!moved_ && fileKnown_ && directory_ && ::fstatat(directory_.get(),leaf,&f,AT_SYMLINK_NOFOLLOW)==0 &&
           fd::same(fileIdentity_,f)) (void)::unlinkat(directory_.get(),leaf,0);
        (void)::unlinkat(parent_,name_.c_str(),AT_REMOVEDIR);
    }
    [[nodiscard]] bool make() {
        constexpr char hex[]="0123456789abcdef";
        std::random_device rng;
        for(unsigned tries=0;tries<8;++tries) {
            name_=".vg-linked-pending-";
            for(unsigned n=0;n<32;++n) name_+=hex[rng()&15u];
            if(::mkdirat(parent_,name_.c_str(),0700)!=0) {
                if(errno==EEXIST) continue;
                return false;
            }
            if(::fstatat(parent_,name_.c_str(),&directoryIdentity_,AT_SYMLINK_NOFOLLOW)!=0 ||
               !S_ISDIR(directoryIdentity_.st_mode) || directoryIdentity_.st_uid!=::geteuid()) return false;
            stageKnown_=true;
            directory_.reset(::openat(parent_,name_.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
            return intact();
        }
        return false;
    }
    [[nodiscard]] bool intact() const noexcept {
        struct stat held{},named{};
        return directory_ && fd::privateDirectory(directory_.get(),held) && fd::same(held,directoryIdentity_) &&
               ::fstatat(parent_,name_.c_str(),&named,AT_SYMLINK_NOFOLLOW)==0 && fd::same(held,named);
    }
    [[nodiscard]] fd::Fd openFile() noexcept {
        fd::Fd out(::openat(directory_.get(),leaf,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
        if(out) fileKnown_=::fstat(out.get(),&fileIdentity_)==0;
        return out;
    }
    [[nodiscard]] int dir() const noexcept {return directory_.get();}
    [[nodiscard]] bool owns(const struct stat& proof) const noexcept {return fileKnown_&&fd::same(fileIdentity_,proof);}
    void committed() noexcept {moved_=true;}
private:
    int parent_;
    fd::Fd directory_;
    std::string name_;
    struct stat directoryIdentity_{},fileIdentity_{};
    bool stageKnown_{},fileKnown_{},moved_{};
};
}

struct ChooserEvidence {
    Request request{};
    Scope scope;
    int exactParent{-1},exactInput{-1};
    std::string leaf;
    bool explicitCompletion{};
};

// The owner must serialize observe and the commit/adoption decision with
// chooser/editor/source mutation. In particular native fsync is off the
// audio callback. Nothing here trusts a cache of the original intent, creates
// a media authorization, checks a hardware device, or chooses another file.
// Same-UID arbitrary directory mutation or power-loss recovery are out of
// scope. A directory FD keeps the explicitly chosen directory object even
// if its display path changes. The exact open file must still be named there.
class Choice final {
public:
    Choice(Choice&& other) noexcept
        : parent_(std::move(other.parent_)),input_(std::move(other.input_)),scope_(other.scope_),
          parentId_(other.parentId_),inputId_(other.inputId_),leaf_(std::move(other.leaf_)),
          request_(other.request_),unused_(std::exchange(other.unused_,false)) {}
    Choice(const Choice&)=delete;
    Choice& operator=(const Choice&)=delete;

    [[nodiscard]] static std::optional<Choice> accept(ChooserEvidence picked) noexcept try {
        if(!picked.explicitCompletion || !d::wire::nonzero(picked.scope.project) || !picked.scope.editorInstance ||
           !picked.scope.mediaGeneration || !picked.scope.chooserGeneration || !detail::validName(picked.leaf)) return {};
        if(picked.request!=Request::saveNew && picked.request!=Request::openChosen) return {};
        if(picked.request==Request::saveNew && (!picked.scope.editorRevision || picked.exactInput!=-1)) return {};
        detail::fd::Fd parent(::fcntl(picked.exactParent,F_DUPFD_CLOEXEC,3)),input;
        struct stat parentId{},inputId{};
        if(!parent || !detail::fd::privateDirectory(parent.get(),parentId)) return {};
        if(picked.request==Request::openChosen) {
            input.reset(::fcntl(picked.exactInput,F_DUPFD_CLOEXEC,3));
            const auto access=input?::fcntl(input.get(),F_GETFL):-1;
            if(access<0 || (access&O_ACCMODE)!=O_RDONLY ||
#ifdef O_PATH
               (access&O_PATH) ||
#endif
               !detail::privateFile(input.get(),inputId) || inputId.st_dev!=parentId.st_dev ||
               !detail::namedFile(parent.get(),picked.leaf.c_str(),inputId)) return {};
        }
        return Choice(std::move(parent),std::move(input),picked.scope,parentId,inputId,std::move(picked.leaf),picked.request);
    } catch(...) { return {}; }

    template<class Observe>
    [[nodiscard]] Result saveNew(const Editor& editor,Observe&& observed,std::stop_token stop={}) && noexcept try {
        if(!std::exchange(unused_,false) || request_!=Request::saveNew || editor.revision()!=scope_.editorRevision)
            return fail(Status::stale);
        // Operation owns its copy even if the original one-use choice is moved
        // away by reentrant observer code. Observer may change authorization.
        Choice hold(std::move(*this));
        if(stop.stop_requested()) return fail(Status::cancelled);
        // Freeze the control-thread snapshot before invoking any callbacks.
        // An authoritative observer may revoke/retire the original Editor;
        // the remainder of the transaction never accesses that object.
        const auto rate=editor.rate();
        const auto borrowed=editor.clips();
        std::vector<Clip> frozen;
        if(!borrowed.empty()) frozen.assign(borrowed.begin(),borrowed.end());
        const auto before=std::invoke(observed);
        if(before.scope!=hold.scope_) return fail(Status::stale);
        if(stop.stop_requested()) return fail(Status::cancelled);
        if(!hold.parentIntact()) return fail(Status::unsafe);
        struct stat named{};
        if(::fstatat(hold.parent_.get(),hold.leaf_.c_str(),&named,AT_SYMLINK_NOFOLLOW)==0) return fail(Status::exists);
        if(errno!=ENOENT) return fail(Status::unsafe);
        const auto indexed=d::wire::index(before.sources);
        if(!indexed) return fail(Status::invalidDocument,d::Error::invalidCatalog);
        const auto valid=validate(rate,frozen,indexed->stamps);
        if(valid!=timeline::Status::ok)
            return fail(Status::invalidDocument,valid==timeline::Status::sourceUnavailable?
                        d::Error::changedSource:d::Error::invalidLayout);
        const auto snapshot=Editor::create(rate,frozen,indexed->stamps);
        if(!snapshot) return fail(Status::io);
        const auto encoded=d::save(hold.scope_.project,*snapshot,snapshot->revision(),before.sources);
        if(encoded.error!=d::Error::none) return fail(Status::invalidDocument,encoded.error);
        if(stop.stop_requested()) return fail(Status::cancelled);
        detail::Stage stage(hold.parent_.get());
        if(!stage.make()) return fail(Status::unsafe);
        auto file=stage.openFile();
        struct stat empty{},written{};
        if(!file || !detail::privateFile(file.get(),empty) || empty.st_size!=0 || !stage.owns(empty))
            return fail(Status::unsafe);
        detail::fd::Buffer buffer(file.get());
        std::ostream output(&buffer);
        if(!d::writeToUnpublishedStage(encoded,output)) return fail(Status::io);
        int synced;
        do {synced=::fsync(file.get());} while(synced<0 && errno==EINTR && !stop.stop_requested());
        if(stop.stop_requested()) return fail(Status::cancelled);
        if(synced!=0) return fail(Status::io);
        if(!detail::privateFile(file.get(),written) || !stage.owns(written) ||
           static_cast<std::uint64_t>(written.st_size)!=encoded.bytes.size()) return fail(Status::unsafe);
        detail::fd::Fd proof(::openat(stage.dir(),detail::Stage::leaf,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK|O_NOCTTY));
        struct stat same{};
        if(!proof || !detail::privateFile(proof.get(),same) || !detail::fd::sameWrittenFile(written,same))
            return fail(Status::unsafe);
        if(!file.close()) return fail(Status::io);
        const auto after=std::invoke(observed);
        if(after.scope!=hold.scope_ ||
           !detail::sameSources(before.sources,after.sources)) return fail(Status::stale);
        if(stop.stop_requested()) return fail(Status::cancelled);
        if(!hold.parentIntact() || !stage.intact() || !detail::privateFile(proof.get(),same) ||
           !detail::fd::sameWrittenFile(written,same) || !detail::namedFile(stage.dir(),detail::Stage::leaf,same))
            return fail(Status::unsafe);
        const auto result=detail::publish(stage.dir(),detail::Stage::leaf,hold.parent_.get(),hold.leaf_.c_str());
        if(result!=Status::saved) return fail(result);
        stage.committed(); // from this point no cancellation or rollback
        // The bytes were fsynced above; the cross-directory rename separately
        // changes two directory entries. Always attempt the selected parent's
        // sync, even when syncing the stage failed. A later cleanup of the
        // now-empty stage is best effort, not part of final-file publication.
        // This reports OS sync receipts, not a hardware power-loss guarantee.
        const auto syncDir=[](int dir) noexcept {
            int rc;
            do {rc=::fsync(dir);} while(rc<0 && errno==EINTR);
            return rc==0;
        };
        const bool stageSynced=syncDir(stage.dir());
        const bool parentSynced=syncDir(hold.parent_.get());
        return fail(stageSynced && parentSynced ? Status::saved : Status::publishedSyncUnconfirmed);
    } catch(...) {return fail(Status::io);}

    template<class Observe>
    [[nodiscard]] Result openChosen(Observe&& observed,std::stop_token stop={}) && noexcept try {
        if(!std::exchange(unused_,false) || request_!=Request::openChosen) return fail(Status::stale);
        Choice hold(std::move(*this));
        if(stop.stop_requested()) return fail(Status::cancelled);
        const auto before=std::invoke(observed);
        if(before.scope!=hold.scope_) return fail(Status::stale);
        if(stop.stop_requested()) return fail(Status::cancelled);
#if defined(__APPLE__)
        const detail::local::NoMaterialize noHydration;
        if(!noHydration.ready) return fail(Status::unsafe);
#endif
        if(!hold.parentIntact() || !hold.inputIntact()) return fail(Status::unsafe);
        const auto length=static_cast<std::uint64_t>(hold.inputId_.st_size);
        if(length>d::wire::maxBytes) return fail(Status::invalidDocument,d::Error::limit);
        d::Bytes bytes(static_cast<std::size_t>(length));
        if(!detail::seeklessRead(hold.input_.get(),bytes,stop))
            return fail(stop.stop_requested()?Status::cancelled:Status::io);
        if(!hold.inputIntact()) return fail(Status::unsafe);
        auto loaded=d::load(hold.scope_.project,bytes,before.sources);
        if(loaded.error!=d::Error::none) return fail(Status::invalidDocument,loaded.error);
        const auto after=std::invoke(observed);
        if(after.scope!=hold.scope_ || !detail::sameSources(before.sources,after.sources)) return fail(Status::stale);
        if(stop.stop_requested()) return fail(Status::cancelled);
        if(!hold.parentIntact() || !hold.inputIntact()) return fail(Status::unsafe);
        return {Status::opened,d::Error::none,std::move(loaded.editor)};
    } catch(...) {return fail(Status::io);}
private:
    Choice(detail::fd::Fd parent,detail::fd::Fd input,Scope scope,const struct stat& dir,const struct stat& file,
           std::string leaf,Request request) noexcept
        : parent_(std::move(parent)),input_(std::move(input)),scope_(scope),parentId_(dir),
          inputId_(file),leaf_(std::move(leaf)),request_(request){}
    [[nodiscard]] bool parentIntact() const noexcept {
        struct stat s{};return parent_&&detail::fd::privateDirectory(parent_.get(),s)&&detail::fd::same(s,parentId_);
    }
    [[nodiscard]] bool inputIntact() const noexcept {
        struct stat s{};return input_&&detail::privateFile(input_.get(),s)&&detail::fd::sameWrittenFile(s,inputId_)&&
            detail::namedFile(parent_.get(),leaf_.c_str(),s);
    }
    [[nodiscard]] static Result fail(Status code,d::Error doc=d::Error::none) noexcept {return {code,doc,{}};}
    detail::fd::Fd parent_,input_;
    Scope scope_;
    struct stat parentId_{},inputId_{};
    std::string leaf_;
    Request request_;
    bool unused_=true;
};
#else
inline constexpr bool supported=false;
#endif
} // namespace voxgleam::timeline::project_storage
