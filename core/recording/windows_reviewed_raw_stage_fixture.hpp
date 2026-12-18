#pragma once
#if defined(_WIN32) && defined(VOXGLEAM_TEST_WINDOWS_STAGED_RAW_SINK) && VOXGLEAM_TEST_WINDOWS_STAGED_RAW_SINK

#include "core/recording/windows_destination_identity.hpp"
#include "core/recording/windows_staged_raw_sink.hpp"

namespace voxgleam::recording::windows_raw_stage::detail {
namespace wi=windows_destination_identity;
namespace wf=windows_staged_raw_fixture;
namespace raw=raw_input;

// Engineering fixture only. Own the opaque scope and lease on the writer
// owner, never expose or duplicate their Windows directory handle. The
// only file creation is the existing single-name stage within a *previously
// reviewed, pre-existing* dedicated directory. No new take directory/UI.
class IntegratedDirectoryStage final {
public:
    enum class WithdrawAtAdmission { none, dedicatedSelection, writableLease };

    [[nodiscard]] static bool start(raw::Take& take,raw::Id id,const std::filesystem::path& logicalTake,
            const raw::Observation& exactSyntheticInput,wi::Directory reviewed,
            wi::StagingLease writable,wi::EmptyFolderReceipt emptyReceipt,std::uint64_t epoch,
            const std::shared_ptr<const std::atomic_bool>& stillRecording,
            WithdrawAtAdmission withdraw=WithdrawAtAdmission::none) noexcept try {
        if(!wf::detail::Sink::canArm(take,id,exactSyntheticInput,stillRecording)) return false;
        const auto selected=reviewed.stagingIdentity(writable);
        if(!selected || !reviewed.sameReviewedSelection(emptyReceipt,epoch)) return false;
        auto owner=std::shared_ptr<IntegratedDirectoryStage>(new IntegratedDirectoryStage(
            std::move(reviewed),std::move(writable),std::move(emptyReceipt),epoch,*selected));
        if(!owner->current()) return false;
        // There is no DuplicateHandle here. BoundFile's scope outlives its
        // file; construction keeps owner live until the bundle takes over.
        auto staged=StagedFile::openAdmitted(owner->lease_.handle_.get());
        if(!staged || !owner->current()) return false;
        wf::detail::BoundFile bound{[owner]{return owner->current();},std::move(staged)};
        std::function<void()> atAdmission;
        if(withdraw!=WithdrawAtAdmission::none)
            atAdmission=[weak=std::weak_ptr<IntegratedDirectoryStage>(owner),withdraw]{
                if(const auto held=weak.lock()) {
                    if(withdraw==WithdrawAtAdmission::dedicatedSelection) held->directory_.invalidateDedicatedReview();
                    if(withdraw==WithdrawAtAdmission::writableLease) held->directory_.revokeStaging();
                }
            };
        // logicalTake is only the existing Take's validation argument; it
        // cannot redirect staging, cleanup, or the final native rename.
        return wf::detail::Sink::arm(take,id,logicalTake,exactSyntheticInput,
                                     std::move(bound),stillRecording,std::move(atAdmission));
    } catch(...) {return false;}

private:
    IntegratedDirectoryStage(wi::Directory&& directory,wi::StagingLease&& lease,
                             wi::EmptyFolderReceipt&& receipt,std::uint64_t epoch,
                             wi::FileIdentity id) noexcept
        : directory_(std::move(directory)),lease_(std::move(lease)),receipt_(std::move(receipt)),
          epoch_(epoch),identity_(id) {}
    [[nodiscard]] bool current() const noexcept {
        // Do not require continuing emptiness: our own known stage now
        // occupies the directory. The final name is still no-replace.
        return directory_.sameReviewedSelection(receipt_,epoch_) &&
               directory_.stagingIdentity(lease_)==identity_;
    }
    wi::Directory directory_;
    wi::StagingLease lease_;
    wi::EmptyFolderReceipt receipt_;
    const std::uint64_t epoch_;
    const wi::FileIdentity identity_;
};
} // namespace voxgleam::recording::windows_raw_stage::detail
#endif
