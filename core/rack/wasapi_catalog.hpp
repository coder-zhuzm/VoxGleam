#pragma once
#include "endpoint_inventory.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <compare>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>
#include <utility>

namespace voxgleam::rack::wasapi {

enum class Flow : std::uint8_t { capture, playback };
enum class EndpointKind : std::uint8_t { unknown, microphone, speakers, headphones, headset, digital, line };
// A container hint is only UI metadata, never a shared-clock guarantee.
enum class ContainerRelation : std::uint8_t { unknown, same, different };
struct ContainerId {
    std::uint32_t first{};
    std::uint16_t second{},third{};
    std::array<std::uint8_t,8> tail{};
    [[nodiscard]] constexpr bool assigned() const noexcept {
        // Refuse the null GUID and the system container namespace.
        return first!=0 || second!=0 || third!=0;
    }
    friend auto operator<=>(const ContainerId&,const ContainerId&)=default;
};

// Native adapter input. No handles, defaults, audio format or occupancy are
// probed. currentId is GetId's installation-scoped binding, not a StableId.
struct RegistryEndpoint {
    Flow flow{};
    bool active{};
    std::wstring currentId,stableId,friendlyName;
    ContainerId container;
    bool malformedStableId{};
    EndpointKind kind{};
};

class EndpointCatalog;
class EndpointChoice;
class CaptureChoice;
class MetadataBinding;
class CatalogSession final {
    struct Epoch { std::atomic_bool valid{true}; };
public:
    class Lease {
    public:
        Lease()=default;
    private:
        friend class CatalogSession;
        friend class EndpointCatalog;
        explicit Lease(std::shared_ptr<const Epoch> epoch):epoch_(std::move(epoch)) {}
        std::shared_ptr<const Epoch> epoch_;
    };
    CatalogSession()=default;
    CatalogSession(const CatalogSession&)=delete;
    CatalogSession& operator=(const CatalogSession&)=delete;
    ~CatalogSession() { revoke(); }
    [[nodiscard]] Lease lease() const noexcept { return Lease(epoch_); }
    void revoke() noexcept { epoch_->valid.store(false); }
private:
    friend class EndpointCatalog;
    friend class EndpointChoice;
    friend class MetadataBinding;
    friend class CaptureChoice;
    std::shared_ptr<Epoch> epoch_=std::make_shared<Epoch>();
};

class EndpointChoice {
public:
    [[nodiscard]] Flow flow() const noexcept { return flow_; }
    [[nodiscard]] const std::wstring& label() const noexcept { return label_; }
    [[nodiscard]] bool sessionOnlyIdentity() const noexcept { return stableId_.empty(); }
private:
    friend class EndpointCatalog;
    EndpointChoice()=default;
    Flow flow_{};
    ContainerId container_{};
    std::wstring currentId_,stableId_,label_;
    std::shared_ptr<const CatalogSession::Epoch> epoch_;
};

// Metadata-only row for independent selectors. No IDs, handle, rebind or
// conversion to a lab choice. Same-container rows still confer no permission.
class EndpointPreviewRow {
public:
    [[nodiscard]] Flow flow() const noexcept { return flow_; }
    [[nodiscard]] EndpointKind kind() const noexcept { return kind_; }
    [[nodiscard]] const std::wstring& label() const noexcept { return label_; }
    [[nodiscard]] ContainerRelation relation(const EndpointPreviewRow& other) const noexcept {
        if (flow_==other.flow_ || !container_.assigned() || !other.container_.assigned())
            return ContainerRelation::unknown;
        return container_==other.container_?ContainerRelation::same:ContainerRelation::different;
    }
private:
    friend class EndpointCatalog;
    EndpointPreviewRow(const RegistryEndpoint& r,std::wstring label,bool captureEligible)
        :flow_(r.flow),kind_(r.kind),label_(std::move(label)),container_(r.container) {
        if (captureEligible) { nativeCapture_=r.currentId; stableCapture_=r.stableId; }
    }
    Flow flow_{};
    EndpointKind kind_{};
    std::wstring label_;
    ContainerId container_{};
    std::wstring nativeCapture_,stableCapture_; // never shown, logged or saved
};

// A one-session identity witness; never grants microphone permission or
// supplies audio. Revocation (including picker refresh and topology events)
// empties even held copies. Exact current AND available stable ID are checked.
class CaptureChoice {
public:
    [[nodiscard]] std::wstring_view captureIdForNativeCheck() const & noexcept {
        return epoch_ && epoch_->valid.load()?std::wstring_view(native_):std::wstring_view{};
    }
    std::wstring_view captureIdForNativeCheck() const &&=delete;
    [[nodiscard]] bool matchesNativeVerification(std::wstring_view id,
                                                 std::wstring_view stable) const noexcept {
        const auto expected=captureIdForNativeCheck();
        return !expected.empty() && id==expected && stable==stable_;
    }
private:
    friend class EndpointCatalog;
    CaptureChoice(std::wstring id,std::wstring stable,std::shared_ptr<const CatalogSession::Epoch> epoch)
        :native_(std::move(id)),stable_(std::move(stable)),epoch_(std::move(epoch)) {}
    std::wstring native_,stable_;
    std::shared_ptr<const CatalogSession::Epoch> epoch_;
};

class PairChoice {
public:
    [[nodiscard]] bool sessionOnlyIdentity() const noexcept {
        return capture_.sessionOnlyIdentity() || playback_.sessionOnlyIdentity();
    }
private:
    friend class EndpointCatalog;
    PairChoice(EndpointChoice capture,EndpointChoice playback)
      :capture_(std::move(capture)),playback_(std::move(playback)) {}
    EndpointChoice capture_,playback_;
};

class MetadataBinding {
public:
    // Only pass these to a future explicit IMMDevice binding. Never serialize
    // or log identifiers. This is not authorization or an audio-ready result.
    [[nodiscard]] std::wstring_view captureIdForNativeBinding() const & noexcept {
        return active()?std::wstring_view(capture_):std::wstring_view{};
    }
    [[nodiscard]] std::wstring_view playbackIdForNativeBinding() const & noexcept {
        return active()?std::wstring_view(playback_):std::wstring_view{};
    }
    std::wstring_view captureIdForNativeBinding() const &&=delete;
    std::wstring_view playbackIdForNativeBinding() const &&=delete;
private:
    friend class EndpointCatalog;
    MetadataBinding(std::wstring in,std::wstring out,std::shared_ptr<const CatalogSession::Epoch> epoch)
      :capture_(std::move(in)),playback_(std::move(out)),epoch_(std::move(epoch)) {}
    bool active() const noexcept { return !epoch_ || epoch_->valid.load(); }
    std::wstring capture_,playback_;
    std::shared_ptr<const CatalogSession::Epoch> epoch_;
};

class EndpointCatalog {
public:
    static constexpr std::size_t maxRecords=2048, maxIdentityLength=4096;
    struct Counts { std::size_t capture{}, playback{}, sameContainerPairs{}, selectablePairs{}; };

    [[nodiscard]] static EndpointCatalog fromRegistry(std::span<const RegistryEndpoint> rows,
                                                       CatalogSession::Lease session={}) {
        EndpointCatalog result;
        result.epoch_=std::move(session.epoch_);
        if(rows.size()>maxRecords) return result;
        std::unordered_map<std::wstring_view,std::size_t> currentCounts,stableCounts;
        for(const auto& r:rows) {
            if(!r.active || !validFlow(r.flow)) continue;
            if(r.flow==Flow::capture) ++result.counts_.capture;
            else ++result.counts_.playback;
            if(validId(r.currentId)) ++currentCounts[r.currentId];
            if(validId(r.stableId)) ++stableCounts[r.stableId];
        }
        struct Group { std::array<std::size_t,2> metadata{},selectable{}; };
        std::map<ContainerId,Group> groups;
        std::vector<const RegistryEndpoint*> selectableRows,previewRows;
        for(const auto& r:rows) {
            if(!r.active || !validFlow(r.flow) || !validId(r.currentId) || currentCounts.at(r.currentId)!=1) continue;
            if(result.activeScope()) previewRows.push_back(&r);
            if(!r.container.assigned()) continue;
            auto& group=groups[r.container];
            const auto role=r.flow==Flow::capture?0u:1u;
            ++group.metadata[role];
            if(!result.activeScope() || r.malformedStableId) continue;
            if(r.stableId.empty()) {
                if(!result.epoch_) continue; // old OS: explicit session scope required, never persisted
            } else if(!validId(r.stableId) || stableCounts.at(r.stableId)!=1) continue;
            ++group.selectable[role];
            selectableRows.push_back(&r);
        }
        // Keep distinct rows even when driver names are identical. No label,
        // index or group is reused across refreshes by the UI owner.
        std::sort(previewRows.begin(),previewRows.end(),[](const auto* a,const auto* b) {
            return std::tie(a->flow,a->friendlyName,a->currentId)<std::tie(b->flow,b->friendlyName,b->currentId);
        });
        for(const auto* r:previewRows) {
            auto label=labelFor(*r);
            label+=L"  ["+std::to_wstring(result.preview_.size()+1)+L"]";
            const bool captureEligible=result.epoch_ && r->flow==Flow::capture && !r->malformedStableId &&
                (r->stableId.empty() || (validId(r->stableId) && stableCounts.at(r->stableId)==1));
            result.preview_.push_back(EndpointPreviewRow(*r,std::move(label),captureEligible));
        }
        for(const auto& [group,counts]:groups) {
            (void)group;
            result.counts_.sameContainerPairs+=counts.metadata[0]*counts.metadata[1];
            result.counts_.selectablePairs+=counts.selectable[0]*counts.selectable[1];
        }
        for(const auto* r:selectableRows) {
            const auto& pair=groups.at(r->container).selectable;
            if(!pair[0] || !pair[1]) continue;
            EndpointChoice choice;
            choice.flow_=r->flow;
            choice.container_=r->container;
            choice.currentId_=r->currentId;
            choice.stableId_=r->stableId;
            choice.epoch_=result.epoch_;
            choice.label_=labelFor(*r);
            result.choices_.push_back(std::move(choice));
        }
        std::sort(result.choices_.begin(),result.choices_.end(),[](const auto& a,const auto& b) {
            return std::tie(a.flow_,a.label_,a.stableId_)<std::tie(b.flow_,b.label_,b.stableId_);
        });
        // Ordinals distinguish even byte-identical friendly names. They are
        // presentation only; a saved ordinal is never a device reference.
        for(std::size_t i=0;i<result.choices_.size();++i)
            result.choices_[i].label_+=L"  ["+std::to_wstring(i+1)+L"]";
        return result;
    }

    [[nodiscard]] Counts counts() const noexcept {
        auto now=counts_;
        if(!activeScope()) now.selectablePairs=0;
        return now;
    }
    [[nodiscard]] std::span<const EndpointChoice> choices() const & noexcept {
        return activeScope()?std::span<const EndpointChoice>(choices_):std::span<const EndpointChoice>{};
    }
    std::span<const EndpointChoice> choices() const &&=delete;
    [[nodiscard]] std::span<const EndpointPreviewRow> previewRows() const & noexcept {
        return activeScope()?std::span<const EndpointPreviewRow>(preview_):std::span<const EndpointPreviewRow>{};
    }
    std::span<const EndpointPreviewRow> previewRows() const &&=delete;

    // Resolve the explicit input row from this session snapshot only. A
    // caller passes the picker-selected ordinal with the exact snapshot;
    // a number or name from an older snapshot is not a CaptureChoice.
    [[nodiscard]] std::optional<CaptureChoice> chooseCapture(std::size_t oneBased) const {
        if (!epoch_ || !activeScope() || !oneBased || oneBased>preview_.size()) return {};
        const auto& row=preview_[oneBased-1];
        if (row.nativeCapture_.empty() || row.flow_!=Flow::capture) return {};
        return CaptureChoice(row.nativeCapture_,row.stableCapture_,epoch_);
    }
    [[nodiscard]] bool containsCapture(const CaptureChoice& choice) const noexcept {
        if (!epoch_ || !activeScope() || choice.epoch_!=epoch_ || choice.captureIdForNativeCheck().empty()) return false;
        return std::any_of(preview_.begin(),preview_.end(),[&](const auto& row) {
            return row.flow_==Flow::capture && row.nativeCapture_==choice.native_ && row.stableCapture_==choice.stable_;
        });
    }

    [[nodiscard]] std::optional<PairChoice> choose(const EndpointChoice& capture,
                                                    const EndpointChoice& playback) const {
        if(capture.flow_!=Flow::capture || playback.flow_!=Flow::playback ||
           capture.container_!=playback.container_ || capture.currentId_==playback.currentId_ ||
           !contains(capture) || !contains(playback)) return {};
        return PairChoice(capture,playback);
    }

    // Apply to a freshly enumerated catalog immediately before any future
    // route confirmation. Installation ID, StableId, flow and group must
    // still be exact. Even a matched group says nothing about clock coherence.
    [[nodiscard]] std::optional<MetadataBinding> validateMetadataOnly(const PairChoice& choice) const {
        if(!contains(choice.capture_) || !contains(choice.playback_)) return {};
        return MetadataBinding(choice.capture_.currentId_,choice.playback_.currentId_,epoch_);
    }
private:
    static bool validFlow(Flow f) noexcept { return f==Flow::capture || f==Flow::playback; }
    static bool validId(std::wstring_view s) noexcept {
        return !s.empty() && s.size()<=maxIdentityLength && s.find(L'\0')==s.npos;
    }
    static std::wstring labelFor(const RegistryEndpoint& r) {
        const bool suspicious=r.friendlyName==r.currentId || r.friendlyName==r.stableId;
        return displayName(suspicious?std::wstring_view{}:std::wstring_view(r.friendlyName),r.flow);
    }
    static std::wstring displayName(std::wstring_view text,Flow f) {
        std::wstring name;
        for(auto c:text.substr(0,1024)) {
            const auto u=static_cast<std::uint32_t>(c);
            if(u<32 || (u>=127&&u<=159) || (u>=0x200b&&u<=0x200f) ||
               (u>=0x2028&&u<=0x202e) || (u>=0x2066&&u<=0x2069)) continue;
            if(name.size()==95) break;
            name.push_back(c);
        }
        // Avoid splitting a UTF-16 surrogate pair at the display cap.
        if(!name.empty() && name.back()>=0xd800 && name.back()<=0xdbff) name.pop_back();
        if(name.find_first_not_of(L' ')==name.npos)
            name=f==Flow::capture?L"Capture endpoint":L"Playback endpoint";
        return name;
    }
    bool activeScope() const noexcept { return !epoch_ || epoch_->valid.load(); }
    bool contains(const EndpointChoice& selected) const noexcept {
        if(!activeScope() || selected.epoch_!=epoch_) return false;
        return std::any_of(choices_.begin(),choices_.end(),[&](const auto& row) {
            return row.flow_==selected.flow_ && row.container_==selected.container_ &&
                   row.stableId_==selected.stableId_ && row.currentId_==selected.currentId_;
        });
    }
    Counts counts_{};
    std::vector<EndpointChoice> choices_;
    std::vector<EndpointPreviewRow> preview_;
    std::shared_ptr<const CatalogSession::Epoch> epoch_;
};

struct CatalogRead {
    Inventory inventory;
    EndpointCatalog catalog;
};
#ifdef _WIN32
[[nodiscard]] CatalogRead readEndpointCatalog(CatalogSession::Lease session={},
                                              std::stop_token stop={}) noexcept;
[[nodiscard]] std::optional<MetadataBinding> revalidateSelection(const PairChoice& choice,
                                                               CatalogSession::Lease session={},
                                                               std::stop_token stop={}) noexcept;
#endif
}
