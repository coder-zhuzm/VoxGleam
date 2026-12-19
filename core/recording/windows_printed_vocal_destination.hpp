#pragma once
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
#include "core/recording/windows_pair_destination.hpp"
#include "core/recording/stem_take.hpp"
#include "core/recording/windows_pair_publication_receipt.hpp"

namespace voxgleam::recording::windows_printed_vocal_destination {
namespace id=windows_destination_identity;
namespace nt=windows_raw_stage::detail;
namespace acl=windows_folder_acl_observation;
namespace publication=windows_pair_publication;
namespace native_pair {
inline constexpr wchar_t rawName[]=L"raw.wav",wetName[]=L"wet.wav";

// Lifetime-bound stack security descriptor. Only the actual account is
// allowed access. The DACL is protected and not inherited from the parent.
struct Security final {
    SECURITY_DESCRIPTOR descriptor{};
    alignas(ACL) std::array<BYTE,sizeof(ACL)+sizeof(ACCESS_ALLOWED_ACE)+SECURITY_MAX_SID_SIZE> bytes{};
    bool prepare(PSID owner) noexcept {
        auto* acl=reinterpret_cast<ACL*>(bytes.data());
        return owner && IsValidSid(owner) &&
            InitializeAcl(acl,static_cast<DWORD>(bytes.size()),ACL_REVISION) &&
            AddAccessAllowedAce(acl,ACL_REVISION,FILE_ALL_ACCESS,owner) &&
            InitializeSecurityDescriptor(&descriptor,SECURITY_DESCRIPTOR_REVISION) &&
            SetSecurityDescriptorOwner(&descriptor,owner,FALSE) &&
            SetSecurityDescriptorDacl(&descriptor,TRUE,acl,FALSE) &&
            SetSecurityDescriptorControl(&descriptor,SE_DACL_PROTECTED,SE_DACL_PROTECTED);
    }
};
inline id::detail::Handle relative(HANDLE parent,std::wstring_view leaf,PSID account,
                                   bool directory,bool create,ACCESS_MASK access,ULONG readbackShare=0) noexcept {
    if(!parent || !id::detail::safeComponent(leaf)) return {};
    Security security;
    if(create && !security.prepare(account)) return {};
    const auto fn=nt::ntFunction<nt::NtCreate>("NtCreateFile");
    if(!fn) return {};
    const auto bytes=static_cast<USHORT>(leaf.size()*sizeof(wchar_t));
    UNICODE_STRING name{bytes,bytes,const_cast<wchar_t*>(leaf.data())};
    constexpr ULONG caseInsensitive=0x40u,noReparse=0x1000u;
    OBJECT_ATTRIBUTES attr{sizeof(OBJECT_ATTRIBUTES),parent,&name,caseInsensitive|noReparse,
        create?&security.descriptor:nullptr,nullptr};
    constexpr ULONG sync=0x20u,dirOnly=0x1u,nonDirectory=0x40u,openReparsePoint=0x00200000u;
    // For files/the directory after creation, open the final leaf itself
    // without following a reparse. Directory create uses documented flags.
    const auto options=sync|(create && directory?dirOnly:
                                  (directory?openReparsePoint:nonDirectory|openReparsePoint));
    HANDLE h{};
    IO_STATUS_BLOCK io{};
    const auto status=fn(&h,access,&attr,&io,nullptr,FILE_ATTRIBUTE_NORMAL,
                         directory?(FILE_SHARE_READ|FILE_SHARE_WRITE|readbackShare):0,
                         create?2u:1u,options,nullptr,0);
    id::detail::Handle opened(h==INVALID_HANDLE_VALUE?nullptr:h);
    if(status!=0 || !opened || (create && io.Information!=2u)) return {};
    return opened;
}
inline bool plainFile(HANDLE h) noexcept {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    FILE_STANDARD_INFO info{};
    DWORD flags{};
    return GetHandleInformation(h,&flags) && !(flags&HANDLE_FLAG_INHERIT) &&
        GetFileType(h)==FILE_TYPE_DISK && GetFileInformationByHandleEx(h,FileAttributeTagInfo,&tag,sizeof(tag)) &&
        !(tag.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) && !tag.ReparseTag &&
        GetFileInformationByHandleEx(h,FileStandardInfo,&info,sizeof(info)) && !info.Directory &&
        !info.DeletePending && info.NumberOfLinks==1;
}
inline bool ownerOnlyFile(HANDLE file,PSID owner) noexcept {
    if(!plainFile(file)) return false;
    PSECURITY_DESCRIPTOR snapshot{};
    const auto status=GetSecurityInfo(file,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                                      nullptr,nullptr,nullptr,nullptr,&snapshot);
    const std::unique_ptr<void,acl::FreeLocal> release(snapshot);
    return status==ERROR_SUCCESS && acl::classify(snapshot,owner).shape==acl::Shape::ownerOnlyTestShape;
}
inline std::optional<std::wstring> stageName() {
    std::array<unsigned char,16> nonce{};
    if(BCryptGenRandom(nullptr,nonce.data(),static_cast<ULONG>(nonce.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)
        return {};
    std::wstring out=L".voxgleam-private-pair-";
    constexpr std::wstring_view hex=L"0123456789abcdef";
    for(auto value:nonce) {out.push_back(hex[value>>4]);out.push_back(hex[value&15u]);}
    return out;
}
inline bool close(id::detail::Handle& file) noexcept {
    if(!file || !CloseHandle(file.get())) return false;
    (void)file.release();
    return true;
}
inline bool exactWrite(HANDLE h,std::span<const char> data,bool shorten=false) noexcept {
    if(data.empty() || data.size()>64u*1024u) return false;
    const auto requested=static_cast<DWORD>(data.size());
    DWORD actual{};
    return WriteFile(h,data.data(),shorten?requested-1:requested,&actual,nullptr) && actual==requested;
}
inline bool onlyExpectedNames(HANDLE directory) {
    bool raw=false,wet=false;
    constexpr auto nameAt=offsetof(FILE_ID_BOTH_DIR_INFO,FileName);
    for(unsigned page=0;page<3;++page) {
        alignas(8) std::array<std::byte,4096> bytes{};
        const auto kind=page?FileIdBothDirectoryInfo:FileIdBothDirectoryRestartInfo;
        if(!GetFileInformationByHandleEx(directory,kind,bytes.data(),static_cast<DWORD>(bytes.size())))
            return GetLastError()==ERROR_NO_MORE_FILES && raw && wet;
        for(std::size_t i=0;i<bytes.size();) {
            const auto remain=bytes.size()-i;
            if(remain<nameAt) return false;
            DWORD next{},length{},attr{};
            std::memcpy(&next,bytes.data()+i+offsetof(FILE_ID_BOTH_DIR_INFO,NextEntryOffset),sizeof(next));
            std::memcpy(&length,bytes.data()+i+offsetof(FILE_ID_BOTH_DIR_INFO,FileNameLength),sizeof(length));
            std::memcpy(&attr,bytes.data()+i+offsetof(FILE_ID_BOTH_DIR_INFO,FileAttributes),sizeof(attr));
            const auto extent=next?static_cast<std::size_t>(next):remain;
            if(extent>remain || extent<nameAt || (next && next%8) ||
               !length || length%sizeof(wchar_t) || length>extent-nameAt ||
               length>sizeof(rawName)-sizeof(wchar_t)) return false;
            wchar_t name[std::size(rawName)]{};
            std::memcpy(name,bytes.data()+i+nameAt,length);
            const std::wstring_view leaf(name,length/sizeof(wchar_t));
            if(leaf!=L"." && leaf!=L"..") {
                if(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) return false;
                if(leaf==rawName && !raw) raw=true;
                else if(leaf==wetName && !wet) wet=true;
                else return false;
            }
            if(!next) break;
            i+=next;
            if(i==bytes.size()) return false;
        }
    }
    return false;
}


// The filename is fixed by the reviewed caller, not a path. The root field
// is NULL: use the opened directory's own parent and one simple leaf.
struct RenameRequest {
    alignas(nt::NativeRename) std::array<std::byte,sizeof(nt::NativeRename)+66*sizeof(wchar_t)> bytes{};
    ULONG size{};
    explicit RenameRequest(std::wstring_view leaf) noexcept {
        auto* info=::new(static_cast<void*>(bytes.data())) nt::NativeRename{};
        constexpr auto offset=offsetof(nt::NativeRename,name);
        info->replaceIfExists=FALSE;
        info->root=nullptr;
        info->nameLength=static_cast<ULONG>(leaf.size()*sizeof(wchar_t));
        std::memcpy(bytes.data()+offset,leaf.data(),info->nameLength);
        size=static_cast<ULONG>(sizeof(nt::NativeRename)+info->nameLength);
    }
};
}

class Writer final : public PrintedTakeSink {
    using Owner=id::WindowsPairDevelopmentOwner;
    using Lease=Owner::Lease;
    using Clock=std::chrono::steady_clock;
    struct Lane {
        id::detail::Handle file;
        std::optional<id::FileIdentity> identity;
        std::uint64_t frames{};
        std::uint64_t bytes{};
        bool sealed{};
    };
    static constexpr std::array<std::wstring_view,2> names{native_pair::rawName,native_pair::wetName};
    static constexpr auto maxFrames=((std::numeric_limits<std::uint32_t>::max)()-37u)/6u;
public:
    ~Writer() override {abandon();}
    Writer(const Writer&)=delete;Writer& operator=(const Writer&)=delete;
    [[nodiscard]] static std::shared_ptr<Writer> begin(Lease&& permission,std::wstring_view finalLeaf,
        unsigned rate,std::shared_ptr<publication::Witness> evidence={}) noexcept {
        Lease once(std::move(permission)); // consume even on any early veto
        if(evidence && std::exchange(evidence->claimed_,true)) return {}; // one exact witness per attempt
        const auto rejected=[&]() noexcept -> std::shared_ptr<Writer> {
            if(evidence) evidence->result_={publication::Outcome::confirmedNoRename,0};
            return {};
        };
        try {
            if(!once.live() || Clock::now()>once.expiry_ || !id::detail::safeComponent(finalLeaf) ||
               finalLeaf.size()>64 || finalLeaf.front()==L'.' || (rate!=44100 && rate!=48000)) return rejected();
            auto result=std::shared_ptr<Writer>(new Writer(std::move(once),std::wstring(finalLeaf),rate,evidence));
            const auto name=native_pair::stageName();
            if(!name || !result->lease_.live() || Clock::now()>result->lease_.expiry_) return rejected();
            result->stageName_=*name;
            result->stage_=native_pair::relative(result->lease_.parent_.get(),*name,result->user(),true,true,
                FILE_ADD_FILE|FILE_LIST_DIRECTORY|FILE_TRAVERSE|FILE_READ_ATTRIBUTES|READ_CONTROL|DELETE|SYNCHRONIZE);
            if(!result->stage_) return rejected();
            result->stageId_=id::detail::identity(result->stage_.get());
            if(!result->live() || !result->initLane(0) || !result->initLane(1)) return rejected();
            return result;
        } catch(...) {return rejected();}
    }

#if defined(VOXGLEAM_TEST_WINDOWS_PRIVATE_PAIR_CANDIDATE)
    // Deterministically requests one byte less on the next actual wet
    // WriteFile inside the disposable native fixture; never a product port.
    void shortenNextWetWriteForTest() noexcept {shortWet_=true;}
    // A successful real rename whose final readback is unavailable. No
    // rollback and no synthetic kernel success; the actual output survives.
    void failPostRenameReadbackForTest() noexcept {noReadback_=true;}
#endif

    bool appendPackedPairTrack(bool wet,std::span<const char> bytes) noexcept override {
        if(failed_ || finished_ || !fastLive()) return fail();
        auto& lane=lanes_[wet?1:0];
        const auto stride=wet?6u:3u;
        bool shortWrite=false;
#if defined(VOXGLEAM_TEST_WINDOWS_PRIVATE_PAIR_CANDIDATE)
        if(wet) shortWrite=std::exchange(shortWet_,false);
#endif
        if(bytes.empty() || bytes.size()%stride || bytes.size()/stride>maxFrames-lane.frames ||
           !native_pair::exactWrite(lane.file.get(),bytes,shortWrite)) return fail();
        lane.frames+=bytes.size()/stride;
        lane.bytes+=bytes.size();
        return fastLive() || fail();
    }
    TakeStatus publishPair(std::uint64_t frames) noexcept override {
        if(finished_) return TakeStatus::publishFailed;
        finished_=true; // the same writer never gets a second publication attempt
        const auto before=[&](TakeStatus status) noexcept {rejectBeforeAdmission();return status;};
        if(failed_ || !frames || frames>maxFrames || !live() ||
           lanes_[0].frames!=frames || lanes_[1].frames!=frames) return before(TakeStatus::publishFailed);
        if(!seal(0) || !seal(1)) return before(TakeStatus::writeFailed);
        if(!live() || !native_pair::onlyExpectedNames(stage_.get()) ||
           !sameSealed(0) || !sameSealed(1)) return before(TakeStatus::publishFailed);
        native_pair::RenameRequest request(final_);
        const auto rename=nt::ntFunction<nt::NtSet>("NtSetInformationFile");
        if(!rename || !live()) return before(TakeStatus::publishFailed);
        // Final admission after all descendant handles closed; a revoke
        // after admission cannot recall the one synchronous kernel operation.
        // Except for a definite no-replace collision, leave anything this
        // attempt may have committed untouched, even on unexpected status.
        retainAfterAdmission_=true;
        setReceipt(publication::Outcome::admittedUnverified);
        IO_STATUS_BLOCK io{};
        constexpr ULONG fileRenameInformation=10u,objectNameCollision=0xc0000035u;
        const auto code=static_cast<ULONG>(rename(stage_.get(),&io,request.bytes.data(),request.size,
                                                   fileRenameInformation));
        if(code==objectNameCollision) {
            retainAfterAdmission_=false;
            setReceipt(publication::Outcome::confirmedNoRename);
            return TakeStatus::destinationExists;
        }
        if(code!=0) return TakeStatus::publishFailed;
#if defined(VOXGLEAM_TEST_WINDOWS_PRIVATE_PAIR_CANDIDATE)
        if(noReadback_) return TakeStatus::publishFailed;
#endif
        if(!sameStageName(final_) || !native_pair::onlyExpectedNames(stage_.get()) || !sameSealed(0) ||
           !sameSealed(1) || !sameStageName(final_)) return TakeStatus::publishFailed;
        setReceipt(publication::Outcome::verifiedPair,frames);
        return TakeStatus::published;
    }

    void abandon() noexcept override {
        finished_=true;rejectBeforeAdmission();
        if(!stage_ || retainAfterAdmission_ || !lease_.scope_ || !lease_.scope_->onOwner()) return;
        // Abort only known objects at the original stage name. A replaced,
        // unverified or unknown stage/file is left untouched for review.
        if(!sameStageName(stageName_)) return;
        bool removed=true;
        for(unsigned i=0;i<lanes_.size();++i) {
            auto& lane=lanes_[i];
            if(lane.file) {
                const bool ours=lane.identity && id::detail::identity(lane.file.get())==lane.identity;
                const bool marked=ours && nt::deleteOnClose(lane.file.get());
                const bool closed=native_pair::close(lane.file);
                removed=removed && marked && closed;
            } else if(lane.identity) {
                auto check=native_pair::relative(stage_.get(),names[i],nullptr,false,false,
                                                  DELETE|FILE_READ_ATTRIBUTES|SYNCHRONIZE);
                removed=(check && native_pair::plainFile(check.get()) &&
                    id::detail::identity(check.get())==lane.identity && nt::deleteOnClose(check.get())) && removed;
            }
        }
        if(removed) (void)nt::deleteOnClose(stage_.get()); // fails closed if unexpected children remain
        stage_.reset();
    }
private:
    explicit Writer(Lease&& l,std::wstring leaf,unsigned rate,std::shared_ptr<publication::Witness> witness) noexcept
        :lease_(std::move(l)),final_(std::move(leaf)),rate_(rate),witness_(std::move(witness)) {}
    void setReceipt(publication::Outcome verdict,std::uint64_t frames=0) noexcept {
        if(witness_) witness_->result_={verdict,frames};
    }
    void rejectBeforeAdmission() noexcept {
        if(witness_ && witness_->result_.outcome==publication::Outcome::unobserved)
            setReceipt(publication::Outcome::confirmedNoRename);
    }
    PSID user() const noexcept {return lease_.scope_->user.view();}
    [[nodiscard]] bool fastLive() const noexcept {
        return lease_.scope_ && lease_.scope_->onOwner() &&
               !lease_.scope_->revoked.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool live() const noexcept {
        return lease_.live() && stageId_ && stageId_->volume==lease_.scope_->id.volume &&
            acl::observe(stage_.get(),*stageId_,user()).shape==acl::Shape::ownerOnlyTestShape && fastLive();
    }
    bool sameStageName(std::wstring_view leaf) const noexcept {
        if(!stageId_ || id::detail::identity(stage_.get())!=stageId_) return false;
        // This readback must permit sharing the already-held DELETE access;
        // the original stage handle never enables delete sharing. Use only
        // the held parent's relative leaf, never a textual absolute reopen.
        const auto check=native_pair::relative(lease_.parent_.get(),leaf,nullptr,true,false,
                    FILE_READ_ATTRIBUTES|READ_CONTROL|SYNCHRONIZE,FILE_SHARE_DELETE);
        return check && id::detail::identity(check.get())==stageId_ &&
            acl::observe(check.get(),*stageId_,user()).shape==acl::Shape::ownerOnlyTestShape;
    }
    bool fail() noexcept {failed_=true;return false;}
    bool initLane(unsigned i) noexcept {
        if(!live()) return false;
        auto& lane=lanes_[i];
        lane.file=native_pair::relative(stage_.get(),names[i],user(),false,true,
            GENERIC_WRITE|FILE_READ_ATTRIBUTES|READ_CONTROL|DELETE|SYNCHRONIZE);
        if(!lane.file) return false;
        lane.identity=id::detail::identity(lane.file.get());
        return lane.identity && lane.identity->volume==stageId_->volume &&
            native_pair::ownerOnlyFile(lane.file.get(),user()) &&
            native_pair::exactWrite(lane.file.get(),pcm24::header(rate_,i+1,0));
    }
    [[nodiscard]] bool seal(unsigned i) noexcept {
        if(!live()) return false;
        auto& lane=lanes_[i];
        if(!lane.file || !lane.identity || id::detail::identity(lane.file.get())!=lane.identity ||
           !native_pair::ownerOnlyFile(lane.file.get(),user())) return false;
        constexpr char pad=0;
        LARGE_INTEGER zero{};
        const auto header=pcm24::header(rate_,i+1,static_cast<std::uint32_t>(lane.bytes));
        if(((lane.bytes&1u) && !native_pair::exactWrite(lane.file.get(),{&pad,1})) ||
           !SetFilePointerEx(lane.file.get(),zero,nullptr,FILE_BEGIN) ||
           !native_pair::exactWrite(lane.file.get(),header) || !FlushFileBuffers(lane.file.get()) ||
           !native_pair::close(lane.file)) return false;
        lane.sealed=true;
        return true;
    }
    [[nodiscard]] bool sameSealed(unsigned i) noexcept {
        const auto& lane=lanes_[i];
        if(!lane.sealed || !lane.identity) return false;
        const auto check=native_pair::relative(stage_.get(),names[i],nullptr,false,false,
            FILE_READ_DATA|FILE_READ_ATTRIBUTES|READ_CONTROL|SYNCHRONIZE);
        LARGE_INTEGER length{};
        std::array<char,44> header{};
        DWORD count{};
        return check && native_pair::ownerOnlyFile(check.get(),user()) &&
            id::detail::identity(check.get())==lane.identity && GetFileSizeEx(check.get(),&length) &&
            length.QuadPart==static_cast<LONGLONG>(44ull+lane.bytes+(lane.bytes&1u)) &&
            ReadFile(check.get(),header.data(),static_cast<DWORD>(header.size()),&count,nullptr) &&
            count==header.size() && header==pcm24::header(rate_,i+1,static_cast<std::uint32_t>(lane.bytes));
    }
    Lease lease_;
    const std::wstring final_;
    const unsigned rate_;
    const std::shared_ptr<publication::Witness> witness_;
    std::wstring stageName_;
    id::detail::Handle stage_;
    std::optional<id::FileIdentity> stageId_;
    std::array<Lane,2> lanes_{};
    bool finished_{},failed_{},retainAfterAdmission_{};
#if defined(VOXGLEAM_TEST_WINDOWS_PRIVATE_PAIR_CANDIDATE)
    bool shortWet_{},noReadback_{};
#endif
};
}
#endif
