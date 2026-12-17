#pragma once
#include "core/rack/scene.hpp"
#include "core/rack/scene_archive.hpp"
#include "core/rack/vst3_scan.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace voxgleam::rack::scene {

enum class TransportBinding { requireOwners, noInAppTransportsInThisBuild };
enum class TransportOwner { recording, streaming };
enum class TransportPhase { unknown, opening, active, draining, fault, stoppedAndDrained };
struct TransportReceipt {
    std::uint64_t revision{}; // strictly increasing for this app-owned endpoint
    TransportPhase phase{TransportPhase::unknown};
};

using Digest=std::array<std::uint8_t,32>;
struct ScannedModule {
    scan::Ticket requestedTicket{};
    // Native scanner launcher supplies the actual absolute selected package.
    // Both hashes are a separately measured native binary fingerprint of
    // that SAME package surrounding its scan, not data from the worker.
    std::filesystem::path exactModule;
    Digest before{},after{};
    scan::Completed response;
};
struct CatalogRow {
    Candidate candidate;       // independently approved inventory (never elevated by this UI)
    std::string label;
    bool configurationApproved{};
    [[nodiscard]] Candidate forConfiguration() const noexcept {
        return {candidate.key,candidate.allowed || configurationApproved};
    }
};
enum class CatalogPhase { unavailable, pending, reviewed };
enum class ConfigurationStatus { unverified, collision, notApproved, temporary, independent };
struct ConfigurationReview {
    std::uint64_t ticket{};
    PluginKey key;
    bool withdraw{};
    bool operator==(const ConfigurationReview&) const noexcept=default;
};
struct RecoveryPlan {
    std::array<Error,slotCount> slots{};
    bool reviewedCatalog{};
    std::uint64_t epoch{};
    bool operator==(const RecoveryPlan&) const noexcept=default;
};

struct UserRecoveryReview {
    std::uint64_t ticket{},libraryRevision{};
    std::size_t index{};
    RecoveryPlan plan;
    bool operator==(const UserRecoveryReview&) const noexcept=default;
};

// Serialized Workbench owner only. This has no scanner launch, device,
// stream, plug-in instance, auto-repair or auto-open path. A future owner
// must publish opening BEFORE starting native work, and stoppedAndDrained
// only AFTER every writer/sink/close callback is drained. Both producers
// feed their receipts and the scene commits on this same serialized owner.
class Assembly final {
public:
    explicit Assembly(TransportBinding binding=TransportBinding::requireOwners)
        :offlineOnly_(binding==TransportBinding::noInAppTransportsInThisBuild) {
        observe();
    }

    // Enter live-capable mode before adding an owner. Do not "fall back"
    // from unknown/failed status to the offline policy later.
    void requireTransportOwners() noexcept {
        if (!offlineOnly_) return;
        offlineOnly_=false;
        transport_={};
        observe();
    }

    bool accept(TransportOwner owner,TransportReceipt receipt) noexcept {
        requireTransportOwners();
        const auto index=static_cast<std::size_t>(owner);
        if (index>=transport_.size() || !receipt.revision ||
            receipt.revision<=transport_[index].revision) return false;
        transport_[index]=receipt;
        observe();
        return true;
    }

    [[nodiscard]] bool locked() const noexcept { return editor_.locked(); }
    [[nodiscard]] const Editor& editor() const noexcept { return editor_; }

    // Only the Workbench's own SceneRackPanel may directly mutate Editor.
    // Other controls must use its owner, never fabricate activity flags.
    [[nodiscard]] Editor& forOwnedPanel() noexcept { return editor_; }

    // Clear the active lookup immediately on invalidation. Never accept
    // a previous result after a refresh/revocation, or a late second reply.
    [[nodiscard]] std::uint64_t beginCatalogRefresh() {
        revokeCatalog();
        if (sequence_==std::numeric_limits<std::uint64_t>::max()) {
            pending_=0;
            return 0;
        }
        pending_=++sequence_;
        return pending_;
    }

    void revokeCatalog() noexcept {
        catalog_.clear(); pending_=0; catalogReviewed_=false; cancelConfigurationReview();
        invalidateRecovery();
    }

    [[nodiscard]] bool acceptCatalog(std::uint64_t generation,
                                    std::span<const ScannedModule> inspected,
                                    std::span<const PluginKey> locallyApproved) {
        if (!generation || pending_!=generation) return false;
        pending_=0;
        if (inspected.size()>64 || locallyApproved.size()>256) return false;

        std::vector<CatalogRow> out;
        std::vector<scan::Ticket> seen;
        for (const auto& module:inspected) {
            auto ext=module.exactModule.extension().u8string();
            for (auto& c:ext) if (c>=u8'A' && c<=u8'Z') c+=u8'a'-u8'A';
            if (!module.requestedTicket || module.response.ticket!=module.requestedTicket ||
                !module.exactModule.is_absolute() ||
                module.exactModule!=module.exactModule.lexically_normal() || ext!=u8".vst3" ||
                module.before!=module.after ||
                std::none_of(module.before.begin(),module.before.end(),[](auto byte){return byte!=0;}) ||
                std::find(seen.begin(),seen.end(),module.requestedTicket)!=seen.end() ||
                module.response.classes.size()>scan::maxClasses)
                return false;
            seen.push_back(module.requestedTicket);
            if (module.response.status==scan::Status::empty && module.response.classes.empty()) continue;
            if (module.response.status!=scan::Status::listed || module.response.classes.empty()) return false;
            for (auto entry=module.response.classes.begin();entry!=module.response.classes.end();++entry) {
                if (out.size()==256 || !scan::wire::nonzero(entry->uid) || !scan::wire::validName(entry->name) ||
                    std::any_of(module.response.classes.begin(),entry,[&](const auto& prior) {
                        return prior.uid==entry->uid;
                    })) return false;
                const PluginKey key{entry->uid,module.before};
                // Approvals come from independent, trusted local policy.
                // Metadata alone never authorizes even a correctly hashed ID.
                const bool allowed=std::count(locallyApproved.begin(),locallyApproved.end(),key)==1;
                // Retain duplicate exact IDs. Editor and panel then reject
                // ambiguous resolution rather than silently pick a location.
                out.push_back({{key,allowed},entry->name});
            }
        }
        catalog_=std::move(out);
        catalogReviewed_=true;
        invalidateRecovery();
        return true;
    }
    [[nodiscard]] std::span<const CatalogRow> catalog() const noexcept { return catalog_; }
    [[nodiscard]] CatalogPhase catalogPhase() const noexcept {
        return pending_?CatalogPhase::pending:catalogReviewed_?CatalogPhase::reviewed:CatalogPhase::unavailable;
    }
    [[nodiscard]] ConfigurationStatus configurationStatus(const PluginKey& key) const noexcept {
        const CatalogRow* row=nullptr;
        for (const auto& item:catalog_) {
            if (item.candidate.key!=key) continue;
            if (row) return ConfigurationStatus::collision;
            row=&item;
        }
        if (!row) return ConfigurationStatus::unverified;
        if (row->candidate.allowed) return ConfigurationStatus::independent;
        return row->configurationApproved?ConfigurationStatus::temporary:ConfigurationStatus::notApproved;
    }
    [[nodiscard]] bool reviewableForConfiguration(const PluginKey& key) const noexcept {
        return !locked() && !pending_ && configurationStatus(key)==ConfigurationStatus::notApproved;
    }

    // A single-use action on one exact identity and unchanged idle view.
    // Can change only the session bit, never independent approval, policy
    // for native loading or any insert/scene bytes.
    [[nodiscard]] std::optional<ConfigurationReview> beginConfigurationReview(
            const PluginKey& key,bool withdraw=false) noexcept {
        cancelConfigurationReview();
        if (!maySetConfiguration(key,withdraw) || reviewSequence_==std::numeric_limits<std::uint64_t>::max())
            return {};
        return review_=ConfigurationReview{++reviewSequence_,key,withdraw};
    }
    bool finishConfigurationReview(ConfigurationReview review,bool confirmed) noexcept {
        if (!review_ || *review_!=review) return false;
        cancelConfigurationReview();
        if (!confirmed || !maySetConfiguration(review.key,review.withdraw)) return false;
        if (const auto match=uniqueRow(review.key)) {
            catalog_[*match].configurationApproved=!review.withdraw;
            invalidateRecovery();
            return true;
        }
        return false;
    }
    void cancelConfigurationReview() noexcept { review_.reset(); }
    [[nodiscard]] bool hasPendingConfigurationReview() const noexcept { return review_.has_value(); }

    [[nodiscard]] Result previewRestore(const Snapshot& candidate) const {
        if (locked()) return {Error::locked};
        if (auto r=validate(candidate); !r) return r;
        return resolve(candidate.current,configurationInventory());
    }

    // Inspect only the current configuration to be restored. The archived
    // library is offline data and stays byte-equivalent in the repaired copy.
    // "missing" is relative to this session's verified inventory, not a
    // search of the user's computer or permission to resolve by name.
    [[nodiscard]] std::optional<RecoveryPlan> previewRecovery(const Snapshot& candidate) const {
        if (!canReviewRecovery() || !validate(candidate)) return {};
        return unresolved(candidate.current);
    }

    // A session copy is a separate, single-use action on one selected
    // library entry. It never changes the current scene or writes a file.
    [[nodiscard]] std::optional<UserRecoveryReview> beginUserRecovery(std::size_t index) {
        cancelUserRecovery();
        const auto& users=editor_.snapshot().users;
        if (!canReviewRecovery() || index>=users.size() ||
            editor_.libraryRevision()==std::numeric_limits<std::uint64_t>::max() ||
            reviewSequence_==std::numeric_limits<std::uint64_t>::max()) return {};
        if (const auto plan=unresolved(users[index].scene))
            userReview_=UserRecoveryReview{++reviewSequence_,editor_.libraryRevision(),index,*plan};
        return userReview_;
    }
    void cancelUserRecovery() noexcept { userReview_.reset(); }
    [[nodiscard]] Result finishUserRecovery(const UserRecoveryReview& review,std::u8string_view name) {
        if (!userReview_ || *userReview_!=review) return {Error::invalid};
        cancelUserRecovery();
        if (locked()) return {Error::locked};
        if (!canReviewRecovery() || review.plan.epoch!=recoveryEpoch_) return {Error::invalid};
        return editor_.saveRecoveredUser(review.index,review.libraryRevision,review.plan.slots,
                                         configurationInventory(),name);
    }

private:
    bool maySetConfiguration(const PluginKey& key,bool withdraw) const noexcept {
        const auto needed=withdraw?ConfigurationStatus::temporary:ConfigurationStatus::notApproved;
        return !locked() && !pending_ && configurationStatus(key)==needed;
    }
    [[nodiscard]] bool canReviewRecovery() const noexcept {
        return !locked() && !pending_ && recoveryEpoch_!=std::numeric_limits<std::uint64_t>::max();
    }
    [[nodiscard]] std::optional<RecoveryPlan> unresolved(const Scene& scene) const {
        RecoveryPlan result{{},catalogReviewed_,recoveryEpoch_};
        const auto inventory=configurationInventory();
        bool found=false;
        for(std::size_t i=0;i<slotCount;++i) {
            if(const auto& slot=scene.slots[i]) {
                result.slots[i]=resolveKey(slot->key,inventory);
                found|=result.slots[i]!=Error::ok;
            }
        }
        if(!found) return {};
        return result;
    }

    void invalidateRecovery() noexcept {
        cancelUserRecovery();
        if(recoveryEpoch_!=std::numeric_limits<std::uint64_t>::max()) ++recoveryEpoch_;
    }
    std::vector<Candidate> configurationInventory() const {
        std::vector<Candidate> lookup;
        lookup.reserve(catalog_.size());
        for(const auto& row:catalog_) lookup.push_back(row.forConfiguration());
        return lookup;
    }
    [[nodiscard]] std::optional<std::size_t> uniqueRow(const PluginKey& key) const noexcept {
        std::optional<std::size_t> found;
        for (std::size_t i=0;i<catalog_.size();++i) {
            if (catalog_[i].candidate.key!=key) continue;
            if (found) return {};
            found=i;
        }
        return found;
    }
    static Activity from(TransportPhase s) noexcept {
        switch (s) {
            case TransportPhase::stoppedAndDrained: return Activity::idle;
            case TransportPhase::unknown: return Activity::unknown;
            default: return Activity::busy;
        }
    }
    void observe() noexcept {
        const bool wasLocked=locked();
        editor_.recording(offlineOnly_?Activity::idle:from(transport_[0].phase));
        editor_.streaming(offlineOnly_?Activity::idle:from(transport_[1].phase));
        if(wasLocked!=locked()) invalidateRecovery();
        if (locked()) cancelConfigurationReview();
    }

    Editor editor_;
    bool offlineOnly_{},catalogReviewed_{};
    std::array<TransportReceipt,2> transport_{};
    std::vector<CatalogRow> catalog_;
    std::optional<ConfigurationReview> review_;
    std::optional<UserRecoveryReview> userReview_;
    std::uint64_t sequence_{},pending_{},reviewSequence_{},recoveryEpoch_{};
};

// Run on the explicit file worker. Accept only our local backup folder, not a
// project-relative fallback, auto-detected blob, library or arbitrary path.
inline std::optional<std::string> backupFolderKey(const std::filesystem::path& folder) {
    namespace fs=std::filesystem;
    std::error_code ec;
    if (!folder.is_absolute() || folder.generic_u8string().starts_with(u8"//") ||
        !fs::is_directory(fs::symlink_status(folder,ec)) || ec ||
        fs::canonical(folder,ec)!=folder || ec) return {};
    constexpr std::u8string_view prefix=u8"vg-scenes-";
    const auto name=folder.filename().u8string();
    if (!name.starts_with(prefix)) return {};
    const auto suffix=std::u8string_view(name).substr(prefix.size());
    if (suffix.empty() || suffix.size()>64) return {};
    std::string key;
    for (auto c:suffix) {
        if (!((c>=u8'a' && c<=u8'z') || (c>=u8'A' && c<=u8'Z') ||
              (c>=u8'0' && c<=u8'9') || c==u8'_' || c==u8'-')) return {};
        key.push_back(static_cast<char>(c));
    }
    return key;
}
}
