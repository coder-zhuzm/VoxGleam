#pragma once

#include "core/recording/native_raw_identity.hpp"
#include "core/recording/native_vocal_pair_evidence.hpp"

#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
#include "core/recording/native_paired_take_reader.hpp"
#endif

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace voxgleam::recording::native_printed_vocal_destination {
namespace fd=native_capture_destination::detail;
namespace fs=std::filesystem;

#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
namespace linked_catalog=paired_take_catalog;
namespace linked_fs=native_paired_take_catalog;
namespace linked_reader=native_paired_take_reader;
static_assert(linked_reader::supported,"Linked pair publication needs the exact native private catalog and reader");
#endif

// Serialized consumer only. Both WAVs remain in one descriptor-pinned,
// private staging directory until both files and the group's name check out.
// No raw-only receipt, no rename-by-file and no overwrite or fallback.
class Writer final : public PrintedTakeSink {
    friend class LongWetArchive; // read-only, writer-bound full-take export
    struct Lane {
        fd::Fd output,read;
        struct stat created{};
        recovery::Sha256 pcm;
        std::uint64_t frames{};
    };
public:
    Writer(const Writer&)=delete;
    Writer& operator=(const Writer&)=delete;
    ~Writer() override { abandon(); }

    [[nodiscard]] static std::shared_ptr<Writer> begin(native_raw_identity::FolderGrant review,
            const fs::path& destination,unsigned rate) noexcept try {
        if (!review.explicitlyChosen || review.directory<0 || (rate!=44100 && rate!=48000) ||
            !destination.is_absolute() || destination!=destination.lexically_normal() ||
            !destination.has_filename()) return {};
        const auto name=destination.filename().native();
        if (name.empty() || name.size()>128 || name.front()=='.' ||
            name.find('/')!=name.npos || name.find('\0')!=name.npos) return {};
        auto p=std::shared_ptr<Writer>(new Writer(review.directory,destination.parent_path(),name,rate));
        if (!p->parent_ || !fd::privateDirectory(p->parent_.get(),p->parentIdentity_) ||
            !p->stillParent() || !p->unusedFinal() || !p->stage()) return {};
        for (unsigned i=0;i<p->lanes_.size();++i) if(!p->openLane(i)) return {};
        if (!p->stillDirectory(p->staging_)) return {};
        return p;
    } catch(...) { return {}; }

#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    struct LinkPlan {
        paired_take_receipt::Key project{},take{},independentlyObservedVolume{};
        std::uint64_t incarnation{};
        raw::Id exactReservedLease{};
        std::shared_ptr<const linked_fs::Store> independent;
    };
    // Explicit opt-in from the trusted recorder owner. Call only after reserve
    // and before startPrinted. Keys/volume/captured lease are supplied by that
    // owner, never inferred from a group name, path, sidecar or runtime token.
    [[nodiscard]] bool armLinkedCatalog(LinkPlan plan) noexcept {
        using paired_take_receipt::detail::nonzero;
        if(linkPlan_ || closed_ || failed_ || !plan.independent || !plan.exactReservedLease ||
           !plan.incarnation || !nonzero(plan.project) || !nonzero(plan.take) ||
           !nonzero(plan.independentlyObservedVolume) || !stillDirectory(staging_) ||
           lanes_[0].frames || lanes_[1].frames) return false;
        linkPlan_.emplace(std::move(plan));return true;
    }
    // Owner-only; call with the actual positive raw::Take::close result.
    // Linked publication proof is independent of optional bounded readback.
    // Not a recovery or retry path. A failure never removes saved WAVs.
    [[nodiscard]] linked_catalog::Write registerLinked(const raw::Finished& done,raw::Drain drain) noexcept {
        return registerLinked(done,drain,[]() noexcept {return true;});
    }
    template<class Current>
    [[nodiscard]] linked_catalog::Write registerLinked(const raw::Finished& done,raw::Drain drain,Current&& current) noexcept try {
        using W=linked_catalog::Write;
        if(!linkPlan_ || std::exchange(linkRegisteredAttempt_,true)) return W::invalid;
        if(!linkFields_ || !linkFullyPublished_ || !current() || done.lease!=linkPlan_->exactReservedLease ||
           drain!=raw::Drain::closedAndDrained || done.completion!=raw::Phase::sealed ||
           done.kind!=raw::RecordingKind::rawAndPrintedVocal || done.writer.status!=TakeStatus::published ||
           done.writer.frames!=linkFields_->frames || done.firstFrame!=linkFields_->firstFrame ||
           done.endFrame!=done.firstFrame+linkFields_->frames) return W::invalid;
#if defined(__APPLE__)
        const voxgleam::app::suggestion_file::detail::NoMaterialize noHydration;
        if(!noHydration.ready) return W::unsupported;
#endif
        if(!stillDirectory(final_) || !sameNamedLane(0,sealed_[0]) || !sameNamedLane(1,sealed_[1]) ||
           !linkedReceiptCurrent() || !sync(parent_.get())) return W::failed;
        struct stat group{};
        if(!fd::privateDirectory(directory_.get(),group) || !fd::same(dirIdentity_,group)) return W::failed;
        const auto& volume=linkPlan_->independentlyObservedVolume;
        const auto g=linked_reader::detail::identify(directory_.get(),group,volume);
        const auto a=linked_reader::detail::identify(lanes_[0].read.get(),sealed_[0],volume);
        const auto b=linked_reader::detail::identify(lanes_[1].read.get(),sealed_[1],volume);
        if(!g || !a || !b || !stillDirectory(final_) ||
           !sameNamedLane(0,sealed_[0]) || !sameNamedLane(1,sealed_[1]) || !linkedReceiptCurrent())
            return W::failed;
        return linked_catalog::registerNew({*linkFields_,{*g,*a,*b}},[&](const auto& address,const auto& bytes){
            return current()?linkPlan_->independent->insertNew(address,bytes):W::invalid;
        });
    } catch(...) {return linked_catalog::Write::failed;}
#endif

    // Serialized owner, after this exact Take has positively closed. A
    // failed/unavailable handoff does not change the already committed WAVs.
    [[nodiscard]] std::optional<Evidence> takeEvidence(const raw::Finished& done) noexcept try {
        const auto frames=std::exchange(publishedFrames_,0);
        if (!frames || frames!=done.writer.frames || !Evidence::receiptMatches(done,rate_) ||
            !stillDirectory(final_) || !sameNamedLane(0,sealed_[0]) || !sameNamedLane(1,sealed_[1])) return {};
        Evidence out(parent_.get(),directory_.get(),lanes_[0].read.get(),lanes_[1].read.get(),dirIdentity_,
                     parentIdentity_,final_,sealed_,rate_,done,{lanes_[0].pcm.digest(),lanes_[1].pcm.digest()});
        if (!out.stillNamed()) return {};
        return out;
    } catch (...) { return {}; }

private:
    static constexpr std::array<const char*,2> names_{"raw.wav","wet.wav"};
    static constexpr unsigned channels(unsigned i) noexcept { return i+1; }
    static constexpr std::uint64_t maxFrames=(std::numeric_limits<std::uint32_t>::max()-37u)/6u;

    Writer(int parent,fs::path path,std::string name,unsigned rate) noexcept
        :parent_(::fcntl(parent,F_DUPFD_CLOEXEC,3)),parentPath_(std::move(path)),
         final_(std::move(name)),rate_(rate) {}

    bool appendPackedPairTrack(bool wet,std::span<const char> pcm) noexcept override {
        if (closed_ || failed_) return false;
        auto& lane=lanes_[wet?1:0];
        const unsigned stride=wet?6:3;
        if (pcm.empty() || pcm.size()%stride || pcm.size()/stride>maxFrames-lane.frames ||
            !write(lane.output.get(),pcm)) { failed_=true; return false; }
        lane.pcm.update(pcm); // bytes accepted by this exact output, before WAV header and pad
        lane.frames+=pcm.size()/stride;
        return true;
    }

#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    TakeStatus publishPairAt(std::uint64_t first,std::uint64_t frames) noexcept override {
        if(linkPlan_ && !closed_ && !failed_) linkFirst_=first;
        return publishPair(frames);
    }
#endif

    TakeStatus publishPair(std::uint64_t frames) noexcept override {
        if (closed_ || failed_ || !frames || frames>maxFrames || !stillDirectory(staging_))
            return TakeStatus::publishFailed;
        closed_=true;
        std::array<struct stat,2> sealed{};
        for (unsigned i=0;i<lanes_.size();++i) {
            auto& lane=lanes_[i];
            if (lane.frames!=frames) return TakeStatus::publishFailed;
            const auto bytes=static_cast<std::uint32_t>(frames*channels(i)*3u);
            const char zero=0;
            const auto h=pcm24::header(rate_,channels(i),bytes);
            if (((bytes&1u) && !write(lane.output.get(),{&zero,1})) ||
                ::lseek(lane.output.get(),0,SEEK_SET)!=0 || !write(lane.output.get(),h) ||
                !sync(lane.output.get())) return TakeStatus::writeFailed;
            if (::fstat(lane.output.get(),&sealed[i])!=0 || !sameNamedLane(i,sealed[i]) ||
                !fd::same(lane.created,sealed[i]) ||
                static_cast<std::uint64_t>(sealed[i].st_size)!=44ull+bytes+(bytes&1u) ||
                !lane.output.close() || !sameNamedLane(i,sealed[i]) ||
                !sameHeader(lane.read.get(),h)) return TakeStatus::publishFailed;
        }
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        if(linkPlan_ && (!stageLinkedReceipt(frames) || !linkedReceiptCurrent())) return TakeStatus::writeFailed;
#endif
        if (!stillDirectory(staging_) || !sameNamedLane(0,sealed[0]) || !sameNamedLane(1,sealed[1]))
            return TakeStatus::publishFailed;
#if defined(__APPLE__)
        const auto moved=::renameatx_np(parent_.get(),staging_.c_str(),parent_.get(),final_.c_str(),RENAME_EXCL);
#else
        const auto moved=::syscall(SYS_renameat2,parent_.get(),staging_.c_str(),
                                   parent_.get(),final_.c_str(),RENAME_NOREPLACE);
#endif
        if (moved!=0)
            return (errno==EEXIST || errno==ENOTEMPTY)?TakeStatus::destinationExists:TakeStatus::publishFailed;
        ownsStage_=false; // never remove a committed destination on an uncertain recheck
        if (!stillDirectory(final_) || !sameNamedLane(0,sealed[0]) || !sameNamedLane(1,sealed[1]))
            return TakeStatus::publishFailed;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        if(linkPlan_ && !linkedReceiptCurrent()) return TakeStatus::publishFailed;
        linkFullyPublished_=bool(linkPlan_);
#endif
        sealed_=sealed;
        publishedFrames_=frames;
        return TakeStatus::published;
    }

#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    [[nodiscard]] bool stageLinkedReceipt(std::uint64_t frames) noexcept try {
        namespace r=paired_take_receipt;
        if(!linkPlan_ || !linkFirst_ || !stillDirectory(staging_)) return false;
        const auto a=r::decodeWriterDigest(lanes_[0].pcm.digest());
        const auto b=r::decodeWriterDigest(lanes_[1].pcm.digest());
        if(!a || !b) return false;
        const r::Fields facts{linkPlan_->project,linkPlan_->take,linkPlan_->incarnation,
                              rate_,*linkFirst_,frames,*a,*b};
        const auto bytes=r::encode(facts);
        if(!bytes) return false;
#if defined(__APPLE__)
        const voxgleam::app::suggestion_file::detail::NoMaterialize noHydration;
        if(!noHydration.ready) return false;
#endif
        fd::Fd output(::openat(directory_.get(),linkLeaf_,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
        if(!output || ::fstat(output.get(),&linkCreated_)!=0 || !S_ISREG(linkCreated_.st_mode) ||
           linkCreated_.st_dev!=dirIdentity_.st_dev || linkCreated_.st_uid!=::geteuid()) return false;
        linkOwnLeaf_=true;
        if(!linked_fs::detail::rawEntry(linkCreated_,dirIdentity_.st_dev,0) || !fd::noExternalAcl(output.get()) ||
           !linked_fs::detail::exactName(directory_.get(),linkLeaf_,linkCreated_) ||
           !linked_fs::detail::writeAll(output.get(),*bytes) || !sync(output.get()) ||
           !linked_fs::detail::observed(output.get(),linkSealed_,dirIdentity_.st_dev,r::encodedBytes) ||
           !fd::same(linkCreated_,linkSealed_)) return false;
        linkRead_.reset(::openat(directory_.get(),linkLeaf_,linked_fs::detail::openFlags));
        if(!linkRead_ || !output.close() || !sync(directory_.get())) return false;
        linkFields_=facts;linkEncoded_=*bytes;
        return linkedReceiptCurrent();
    } catch(...) {return false;}
    [[nodiscard]] bool linkedReceiptCurrent() const noexcept {
        namespace r=paired_take_receipt;
        struct stat s{};
        r::Encoded bytes{};
        return linkFields_ && linkRead_ &&
               linked_fs::detail::observed(linkRead_.get(),s,dirIdentity_.st_dev,r::encodedBytes) &&
               fd::sameWrittenFile(s,linkSealed_) && linked_fs::detail::exactName(directory_.get(),linkLeaf_,s) &&
               linked_fs::detail::readExact(linkRead_.get(),bytes) && bytes==linkEncoded_ &&
               linked_fs::detail::exactName(directory_.get(),linkLeaf_,s);
    }
#endif

    void abandon() noexcept override {
        closed_=true;
        publishedFrames_=0;
        for (auto& lane:lanes_) { (void)lane.output.close(); (void)lane.read.close(); }
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        linkFullyPublished_=false;
        (void)linkRead_.close();
#endif
        if (!std::exchange(ownsStage_,false)) return;
        struct stat exact{},named{};
        // Only remove our own stage and each of our own inode entries. A
        // replaced parent/stage/file never grants permission to delete it.
        if (!directory_ || ::fstat(directory_.get(),&exact)!=0 || !fd::same(exact,dirIdentity_) ||
            ::fstatat(parent_.get(),staging_.c_str(),&named,AT_SYMLINK_NOFOLLOW)!=0 ||
            !fd::same(exact,named)) return;
        for (unsigned i=0;i<lanes_.size();++i) {
            const auto& made=lanes_[i].created;
            if (made.st_ino && ::fstatat(directory_.get(),names_[i],&named,AT_SYMLINK_NOFOLLOW)==0 &&
                fd::same(made,named)) (void)::unlinkat(directory_.get(),names_[i],0);
        }
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        if(linkOwnLeaf_ && ::fstatat(directory_.get(),linkLeaf_,&named,AT_SYMLINK_NOFOLLOW)==0 &&
           fd::same(linkCreated_,named)) (void)::unlinkat(directory_.get(),linkLeaf_,0);
#endif
        (void)::unlinkat(parent_.get(),staging_.c_str(),AT_REMOVEDIR);
    }

    static fd::Fd openAbsolute(const fs::path& path) {
        constexpr auto flags=O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC;
        if (!path.is_absolute() || path==path.root_path()) return fd::Fd{};
        fd::Fd result(::open("/",flags));
        for (const auto& step:path.relative_path()) {
            if (!result || step.empty() || step=="." || step=="..") return fd::Fd{};
            result.reset(::openat(result.get(),step.c_str(),flags));
        }
        return result;
    }
    [[nodiscard]] bool stillParent() const noexcept try {
        struct stat held{},named{};
        const auto exact=openAbsolute(parentPath_);
        return exact && fd::privateDirectory(parent_.get(),held) && fd::same(held,parentIdentity_) &&
               fd::privateDirectory(exact.get(),named) && fd::same(named,held);
    } catch(...) { return false; }
    [[nodiscard]] bool unusedFinal() const noexcept {
        struct stat named{};
        return ::fstatat(parent_.get(),final_.c_str(),&named,AT_SYMLINK_NOFOLLOW)!=0 && errno==ENOENT;
    }
    [[nodiscard]] bool stillDirectory(const std::string& name) const noexcept {
        struct stat held{},named{};
        return stillParent() && fd::privateDirectory(directory_.get(),held) && fd::same(held,dirIdentity_) &&
               ::fstatat(parent_.get(),name.c_str(),&named,AT_SYMLINK_NOFOLLOW)==0 && fd::same(held,named);
    }
    bool stage() {
        std::random_device random;
        constexpr char hex[]="0123456789abcdef";
        for (unsigned i=0;i<8;++i) {
            staging_=".voxgleam-paired-pending-";
            for (unsigned j=0;j<32;++j) staging_+=hex[random()&15u];
            if (::mkdirat(parent_.get(),staging_.c_str(),0700)!=0) {
                if (errno==EEXIST) continue;
                return false;
            }
            struct stat created{};
            if (::fstatat(parent_.get(),staging_.c_str(),&created,AT_SYMLINK_NOFOLLOW)!=0 ||
                !S_ISDIR(created.st_mode) || created.st_uid!=::geteuid()) return false;
            directory_.reset(::openat(parent_.get(),staging_.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
            if (!directory_ || ::fstat(directory_.get(),&dirIdentity_)!=0 || !fd::same(created,dirIdentity_))
                return false;
            ownsStage_=true;
            return stillDirectory(staging_);
        }
        return false;
    }
    [[nodiscard]] static bool privateLane(int file,const struct stat& info) noexcept {
        return S_ISREG(info.st_mode) && info.st_nlink==1 && info.st_size>=0 &&
            info.st_uid==::geteuid() && (info.st_mode&07777)==0600 && fd::noExternalAcl(file);
    }
    [[nodiscard]] bool sameNamedLane(unsigned i,const struct stat& expected) const noexcept {
        struct stat held{},named{};
        return ::fstat(lanes_[i].read.get(),&held)==0 && privateLane(lanes_[i].read.get(),held) &&
               fd::sameWrittenFile(held,expected) &&
               ::fstatat(directory_.get(),names_[i],&named,AT_SYMLINK_NOFOLLOW)==0 &&
               fd::sameWrittenFile(held,named);
    }
    bool openLane(unsigned i) noexcept {
        auto& lane=lanes_[i];
        lane.output.reset(::openat(directory_.get(),names_[i],O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
        if (!lane.output || ::fstat(lane.output.get(),&lane.created)!=0 ||
            !privateLane(lane.output.get(),lane.created) || lane.created.st_size!=0) return false;
        lane.read.reset(::openat(directory_.get(),names_[i],O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC|O_NOCTTY));
        return lane.read && sameNamedLane(i,lane.created) &&
            write(lane.output.get(),pcm24::header(rate_,channels(i),0));
    }
    [[nodiscard]] static bool sameHeader(int file,const std::array<char,44>& expected) noexcept {
        std::array<char,44> got{};
        std::size_t filled=0;
        while (filled<got.size()) {
            const auto n=::pread(file,got.data()+filled,got.size()-filled,static_cast<off_t>(filled));
            if (n<0 && errno==EINTR) continue;
            if (n<=0) return false;
            filled+=static_cast<std::size_t>(n);
        }
        return got==expected;
    }
    static bool write(int file,std::span<const char> bytes) noexcept {
        while (!bytes.empty()) {
            const auto n=::write(file,bytes.data(),bytes.size());
            if (n<0 && errno==EINTR) continue;
            if (n<=0) return false;
            bytes=bytes.subspan(static_cast<std::size_t>(n));
        }
        return true;
    }
    static bool sync(int file) noexcept {
        int result{};
        do { result=::fsync(file); } while (result<0 && errno==EINTR);
        return result==0;
    }
    fd::Fd parent_,directory_;
    struct stat parentIdentity_{},dirIdentity_{};
    fs::path parentPath_;
    std::string final_,staging_;
    unsigned rate_{};
    std::array<Lane,2> lanes_;
    std::array<struct stat,2> sealed_{};
    std::uint64_t publishedFrames_{};
    bool closed_{},failed_{},ownsStage_{};
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    static constexpr const char* linkLeaf_=linked_reader::detail::names[0];
    std::optional<LinkPlan> linkPlan_;
    std::optional<std::uint64_t> linkFirst_;
    std::optional<paired_take_receipt::Fields> linkFields_;
    paired_take_receipt::Encoded linkEncoded_{};
    fd::Fd linkRead_;
    struct stat linkCreated_{},linkSealed_{};
    bool linkOwnLeaf_{},linkRegisteredAttempt_{},linkFullyPublished_{};
#endif

};

} // namespace voxgleam::recording::native_printed_vocal_destination
#endif
