#pragma once
#include "core/recording/mac_raw_input.hpp"
#include "core/recording/raw_capture_workflow.hpp"
#include "core/rack/mac_endpoint_registry.hpp"
#include <algorithm>
#include <functional>
#include <utility>
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
#include "core/recording/native_vocal_pair_evidence.hpp"
#endif

namespace voxgleam::recording::mac_capture {
namespace ui=capture_workflow;
namespace endpoints=rack::mac_endpoints;
namespace fs=std::filesystem;
using ui::Id;

struct Prompt final {
    std::atomic_bool completed{};
    // The OS completion flag is not evidence of access. Owner re-reads TCC.
    void finish() noexcept { completed.store(true,std::memory_order_release); }
};

enum class InputStatus {
    selectable, identity, transport, channelCount, unknownRate, unsupportedRate,
    streamLayout, format, capturePeriod, unreadable, noInput, scanFailed
};

// Read-only HAL facts. Property reads and transport remain separately
// fenced on the native path; these facts are not authority to open a unit.
struct StreamFacts {
    std::uint32_t period{};
    double nominal{},actual{};
    unsigned channels{},framesPerPacket{},bytesPerFrame{},bitsPerChannel{};
    bool linearPcm{};
};
[[nodiscard]] inline InputStatus assessStream(const StreamFacts& f,unsigned rate,unsigned channels) noexcept {
    if (!f.period || f.period>StemTake::maxFrames || f.nominal!=rate || f.actual!=rate ||
        f.channels!=channels || !f.linearPcm || f.framesPerPacket!=1 || !f.bytesPerFrame ||
        !f.bitsPerChannel) return InputStatus::format;
    return InputStatus::selectable;
}

// Control thread only (except Prompt). No output API or System Settings launch.
struct Backend {
    virtual ~Backend()=default;
    virtual ui::Access access() noexcept=0;
    virtual bool request(std::weak_ptr<Prompt>) noexcept=0;
    virtual endpoints::Snapshot readInputs() noexcept=0;
    virtual bool supported(const mac_raw::Selected&) noexcept=0;
    [[nodiscard]] virtual raw_input::RecordingKind recordingKind() const noexcept {
        return raw_input::RecordingKind::rawOnly;
    }
    virtual InputStatus inspectInput(const mac_raw::Selected& input) noexcept {
        return supported(input)?InputStatus::selectable:InputStatus::format;
    }
    enum class Open { entered, notOpened, mayOwn };
    struct Result {
        Id intent;
        raw_input::Finished take;
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
        std::shared_ptr<const native_raw_identity::Evidence> identity{};
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        std::shared_ptr<const native_printed_vocal_destination::Evidence> vocalPair{};
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        std::shared_ptr<const ScopedLongWetArchive> wetArchive{};
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        std::optional<mac_linked_catalog::Closed> linkedCatalog{};
#endif
#endif
    };
    virtual Open open(Id,const mac_raw::Selected&,const fs::path&) noexcept=0;
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
    virtual Open openWithLongWetOrigin(Id intent,const mac_raw::Selected& input,const fs::path& path,Opening) noexcept {
        return open(intent,input,path); // legacy or synthetic backend: no archive
    }
#endif
    virtual bool stop() noexcept=0;
    virtual void abort() noexcept=0;
    virtual void service() noexcept=0;
    virtual bool drained() const noexcept=0;
    virtual std::optional<Result> result() noexcept=0;
};

struct InputRow {
    Id catalog{};
    std::uint32_t object{}; // ephemerally scoped here, never saved in a project
    std::string name;
    unsigned channels{},rate{};
    InputStatus status{InputStatus::selectable};
    [[nodiscard]] bool selectable() const noexcept {
        return catalog && object && status==InputStatus::selectable;
    }
};

// One bridge per mounted owner; host calls tick on its serialized control
// thread at <=100 ms and before navigating/app exit. A host transport lease
// must exclude all other VoxGleam render/capture ownership until released.
// Never share adapter/lease instances with Analysis, Lab or a second page.
class Bridge final {
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    using PairEvidence=native_printed_vocal_destination::Evidence;
    struct BackingClaimTag final {};
#endif
public:
    struct TransportLease {
        virtual ~TransportLease()=default;
        // Current positive lease from the Workbench's exclusive transport
        // authority. Holding the shared object blocks another route until
        // its native registration is released; current() can be revoked.
        virtual bool current() const noexcept=0;
    };
    using Lease=std::shared_ptr<const TransportLease>;
    explicit Bridge(std::unique_ptr<Backend> backend)
        : backend_(std::move(backend)),workflow_(ui::Platform::mac,backend_!=nullptr,
              backend_?backend_->recordingKind():raw_input::RecordingKind::rawOnly) {}
    Bridge(const Bridge&)=delete;
    Bridge& operator=(const Bridge&)=delete;
    ~Bridge() {
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        retireLongWet();
#endif
        if (backend_ && active_) {
            backend_->abort();
            if (!backend_->drained()) {
                // Keep the transport authority quarantined until process exit.
                // Storage is allocated before open; no allocation needed here.
                (void)transport_.release();
            }
        }
    }
    ui::View view() const { return workflow_.view(); }
    bool mayLeave() const noexcept { return !active_; }
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
    // Serialized control owner only. Querying never consumes a receipt or
    // opens a pathname. The scope survives a one-shot claim so the owner can
    // still reject a late worker reply for a new take, pane or permission.
    [[nodiscard]] bool savedIdentityCurrent(Id seen) const noexcept {
        return savedKind_==raw_input::RecordingKind::rawOnly && savedCurrent(seen);
    }
    [[nodiscard]] bool savedIdentityAvailable(Id seen) const noexcept {
        return savedIdentity_ && savedIdentity_->intent==savedIntent_ &&
               savedIdentity_->take.lease==savedLease_ && savedIdentityCurrent(seen);
    }
    // No fallback to a saved pathname or bypass of the Workbench's own
    // unsaved-project protection. Filesystem identity is verified separately
    // by the promoted sealed snapshot policy before reading.
    [[nodiscard]] std::optional<Backend::Result> takeSavedIdentity(Id seen,bool pressed) noexcept {
        if (!pressed || !savedIdentityAvailable(seen)) return {};
        return std::exchange(savedIdentity_,std::nullopt);
    }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    // Metadata only, retained for a successful pair even when readback is
    // unavailable (e.g. too many frames). Not permission to read anything.
    struct VocalPairSummary {
        Id savedVersion{},intent{},lease{};
        unsigned rate{};
        std::uint64_t frames{};
        friend bool operator==(const VocalPairSummary&,const VocalPairSummary&)=default;
    };
    [[nodiscard]] std::optional<VocalPairSummary> savedVocalPairSummary(Id seen) const noexcept {
        return savedVocalPairCurrent(seen)?std::optional<VocalPairSummary>{{seen,savedIntent_,savedLease_,
            savedPairRate_,savedPairFrames_}}:std::nullopt;
    }
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    [[nodiscard]] std::optional<paired_take_catalog::Write> savedLinkedWrite(Id seen) const noexcept {
        return savedVocalPairCurrent(seen)?savedLinkedWrite_:std::nullopt;
    }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
    // Explicit export gesture only. Independent from the one-shot short review.
    [[nodiscard]] std::shared_ptr<const ScopedLongWetArchive> claimLongWetArchive(
            const VocalPairSummary& shown,bool pressed) const noexcept {
        if(!pressed || !savedArchive_ || savedVocalPairSummary(shown.savedVersion)!=shown) return {};
        savedArchive_->activate();
        return savedArchive_;
    }
    [[nodiscard]] bool longWetArchiveAvailable(const VocalPairSummary& shown) const noexcept {
        return savedArchive_ && savedVocalPairSummary(shown.savedVersion)==shown;
    }
#endif
    struct VocalPairClaim {
        Id savedVersion{},intent{};
        raw_input::Finished take;
        std::shared_ptr<const native_printed_vocal_destination::Evidence> evidence;
    };
    // One explicit claim per saved take. A late completion must recheck
    // savedVocalPairCurrent() and its own mount lifetime before display.
    [[nodiscard]] bool savedVocalPairCurrent(Id seen) const noexcept {
        return savedKind_==raw_input::RecordingKind::rawAndPrintedVocal && savedCurrent(seen);
    }
    [[nodiscard]] bool savedVocalPairAvailable(Id seen) const noexcept {
        return savedIdentity_ && savedIdentity_->vocalPair && savedIdentity_->intent==savedIntent_ &&
               savedIdentity_->take.lease==savedLease_ && savedVocalPairCurrent(seen);
    }
    [[nodiscard]] std::optional<VocalPairClaim> takeSavedVocalPair(Id seen,bool pressed) noexcept {
        if (!pressed || !savedVocalPairAvailable(seen)) return {};
        auto claimed=std::exchange(savedIdentity_,std::nullopt);
        return VocalPairClaim{seen,claimed->intent,claimed->take,std::move(claimed->vocalPair)};
    }

    class BackingReviewClaim;
    // Consumer gets this opaque value only after the backing-specific
    // worker read. It is not an input open/record/play/render/save grant.
    class BackingReviewOrigin final {
    public:
        BackingReviewOrigin(const BackingReviewOrigin&)=default;
        BackingReviewOrigin(BackingReviewOrigin&&) noexcept=default;
    private:
        friend class Bridge;
        friend class BackingReviewClaim;
        BackingReviewOrigin(VocalPairSummary saved,std::weak_ptr<const BackingClaimTag> issuer,
                            PairEvidence::ObjectExclusion objects) noexcept
            :saved_(saved),issuer_(std::move(issuer)),objects_(objects) {}
        VocalPairSummary saved_;
        std::weak_ptr<const BackingClaimTag> issuer_;
        PairEvidence::ObjectExclusion objects_;
    };
    class BackingReviewClaim final {
    public:
        BackingReviewClaim(BackingReviewClaim&&) noexcept=default;
        BackingReviewClaim(const BackingReviewClaim&)=delete;
        struct Prepared {
            // Future mount consumes the two regular prepared snapshots, then
            // retains only their readback model and opaque no-FD origin.
            raw_input::Finished take;
            PairEvidence::Candidate audio;
            std::string rawPcmSha,wetPcmSha;
            BackingReviewOrigin origin;
        };
        [[nodiscard]] std::optional<Prepared> load(
                const VocalPairSummary& current,std::stop_token stop={}) && noexcept try {
            if(current!=saved_ || issuer_.expired() || stop.stop_requested()) return {};
            auto evidence=std::move(claim_.evidence);
            if(!evidence) return {};
            auto read=evidence->readForBackingReview(claim_.take,current.rate,stop);
            if(!read || issuer_.expired() || stop.stop_requested()) return {};
            return Prepared{claim_.take,std::move(read->audio),evidence->rawPcmSha(),evidence->wetPcmSha(),
                            BackingReviewOrigin{current,issuer_,read->objects}};
        } catch(...) {return {};}
    private:
        friend class Bridge;
        BackingReviewClaim(VocalPairSummary saved,std::weak_ptr<const BackingClaimTag> issuer,VocalPairClaim claim) noexcept
            :saved_(saved),issuer_(std::move(issuer)),claim_(std::move(claim)) {}
        VocalPairSummary saved_;
        std::weak_ptr<const BackingClaimTag> issuer_;
        VocalPairClaim claim_;
    };

    // Unused by ordinary paired review. Opening this separate branch still
    // consumes precisely the same one-shot publisher claim after a gesture.
    [[nodiscard]] std::optional<BackingReviewClaim> takeSavedVocalPairForBackingReview(
            const VocalPairSummary& selected,bool pressed) noexcept try {
        if(!pressed || savedVocalPairSummary(selected.savedVersion)!=selected ||
           !savedVocalPairAvailable(selected.savedVersion)) return {};
        auto issuer=std::make_shared<const BackingClaimTag>();
        auto claim=takeSavedVocalPair(selected.savedVersion,true);
        if(!claim) return {};
        backingClaim_=issuer;
        return BackingReviewClaim{selected,issuer,std::move(*claim)};
    } catch(...) {return {};}

    // Called by the same serialized control owner, alongside a check of its
    // exact active desktop Ticket and positively pinned backing identity.
    // No guesses from paths, timestamps, or missing provenance.
    [[nodiscard]] bool backingObjectIsDistinct(const BackingReviewOrigin& origin,const VocalPairSummary& selected,
            std::uint64_t volume,std::uint64_t inode) const noexcept {
        return selected==origin.saved_ && savedVocalPairSummary(selected.savedVersion)==selected &&
               backingClaim_ && origin.issuer_.lock()==backingClaim_ && origin.objects_.distinct(volume,inode);
    }
#endif
    void appear() {
        if (active_ || !backend_) return;
        visible_=true;
        workflow_.appear();
        observePermission();
    }
    void leave() {
#if (defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT) || \
    (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE)
        clearSavedIdentity();
#endif
        visible_=false;
        prompt_.reset(); promptId_=0;
        selected_={}; selectedRow_={}; catalog_={}; offered_.clear(); revision_=0;
        revoke(workflow_.disappear());
        if (active_) settle();
    }

    bool askPermission(Id seen,bool explicitlyPressed) {
        if (!visible_ || !backend_) return false;
        observePermission();
        auto completion=std::make_shared<Prompt>();
        const auto id=workflow_.askPermission(seen,explicitlyPressed);
        if (!id) return false;
        if (!backend_->request(completion)) { (void)workflow_.dismissPermission(id); return false; }
        prompt_=std::move(completion); promptId_=id;
        return true;
    }
    std::vector<InputRow> refresh(bool explicitlyPressed) {
        if (!explicitlyPressed || !visible_ || active_ || next_==std::numeric_limits<Id>::max())
            return {};
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        if(selected_.input.input) retireLongWet();
#endif
        auto fresh=backend_->readInputs();
        if (selected_.input.input) {
            revoke(workflow_.forgetInput(selected_.input));
            selected_={}; selectedRow_={};
        }
        catalog_=std::move(fresh);
        revision_=++next_;
        offered_.clear();
        std::vector<InputRow> result;
        // A zero-id informational row allows the Mac view to explain empty
        // or failed enumeration without reporting it as an offered endpoint.
        if (!catalog_.ok) return {{0,0,{},0,0,InputStatus::scanFailed}};
        for (const auto& r:catalog_.rows) {
            if (!r.input.channels) continue; // output-only endpoints are not microphones
            auto status=policy(r);
            if (catalog_.lookup(endpoints::Side::input,r.object)!=&r) status=InputStatus::identity;
            if (status==InputStatus::selectable) {
                // No selected channel, granted permission, or capture lease
                // is implied by inspecting the static stream properties.
                const mac_raw::Selected preview{{r.object,0,revision_,r.rate,r.input.channels,0},r.uid};
                status=backend_->inspectInput(preview);
            }
            if (status==InputStatus::selectable) offered_.push_back(r.object);
            result.push_back({revision_,r.object,r.uid.empty() || r.name.find(r.uid)!=r.name.npos?
                                  std::string{}:r.name,r.input.channels,r.rate,status});
        }
        if (result.empty()) return {{0,0,{},0,0,InputStatus::noInput}};
        return result;
    }
    bool choose(Id seen,Id catalogRevision,std::uint32_t object,unsigned explicitChannel) {
        if (!visible_ || active_ || !catalogRevision || catalogRevision!=revision_ ||
            next_==std::numeric_limits<Id>::max() || seen!=view().version ||
            std::find(offered_.begin(),offered_.end(),object)==offered_.end()) return false;
        const auto* row=catalog_.lookup(endpoints::Side::input,object);
        if (!row || !valid(*row) || explicitChannel>=row->input.channels) return false;
        mac_raw::Selected next{{row->object,++next_,revision_,row->rate,row->input.channels,explicitChannel},row->uid};
        const auto fresh=backend_->readInputs();
        const auto* now=fresh.lookup(endpoints::Side::input,object);
        if (!now || !sameInput(*row,*now) || !backend_->supported(next)) return false;
        auto copy=*row;
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        retireLongWet();
#endif
        if (!workflow_.chooseInput(seen,{next.input,true,access_==ui::Access::granted,true})) return false;
        selectedRow_=std::move(copy);
        selected_=std::move(next);
        return true;
    }
    Id chooseFolder(Id seen,bool pressed) noexcept {
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        if(pressed && savedVersion_ && seen==savedVersion_) retireLongWet();
#endif
        return workflow_.chooseFolder(seen,pressed);
    }
    bool finishFolder(Id request,const fs::path& exactParent,bool explicitlyChosen) {
        return workflow_.finishFolder(request,exactParent,explicitlyChosen,explicitlyChosen && exactDir(exactParent));
    }

    bool start(Id seen,bool pressed,const fs::path& newDirectory,Lease exclusiveTransport) {
        if (!visible_ || active_ || !pressed || !exclusiveTransport || !exclusiveTransport->current() ||
            seen!=view().version ||
            !directUnusedChild(view().folder,newDirectory)) return false;
        observePermission();
        if (access_!=ui::Access::granted || !exactSelection()) return false;
        auto pendingDestination=newDirectory;
        auto retained=std::make_unique<Lease>(std::move(exclusiveTransport));
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        auto opening=backend_->recordingKind()==raw_input::RecordingKind::rawAndPrintedVocal?
            std::make_shared<const LongWetOpening>():Opening{};
        retireLongWet();
#endif
        const auto request=workflow_.record(seen,true,{selected_.input,true,true,true},{permissionRevision_,access_});
        if (!request) return false;
#if (defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT) || \
    (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE)
        clearSavedIdentity();
#endif
        active_=request->intent; destination_=std::move(pendingDestination); transport_=std::move(retained);
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        activeOpening_=std::move(opening);
        const auto opened=backend_->openWithLongWetOrigin(active_,selected_,destination_,activeOpening_);
#else
        const auto opened=backend_->open(active_,selected_,destination_);
#endif
        if (opened==Backend::Open::entered && (*transport_)->current() &&
            backend_->access()==ui::Access::granted && exactSelection() && workflow_.started(active_)) return true;
        requestAbort();
        settle();
        return false;
    }
    bool stop(Id seen,bool pressed) {
        if (!active_ || !workflow_.stop(seen,pressed)) return false;
        if (backend_->stop()) return true;
        requestAbort();
        settle();
        return false;
    }
    bool cancel(Id seen,bool pressed) {
        const auto pending=workflow_.cancel(seen,pressed);
        if (!pending) return false;
        revoke(pending);
        settle();
        return true;
    }
    void tick() {
        if (!backend_ || (!active_ && !visible_)) return;
        observePermission();
#if (defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT) || \
    (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE)
        if(savedVersion_ && !savedCurrent(savedVersion_)) clearSavedIdentity();
#endif
        if (!active_) return;
        if (!cancelling_ && !(*transport_)->current()) {
            revoke(workflow_.cancel(view().version,true));
        }
        if (!cancelling_ && !exactSelection()) {
            revoke(workflow_.forgetInput(selected_.input));
            selected_={}; selectedRow_={};
        }
        if (cancelling_) backend_->abort();
        else backend_->service();
        settle();
    }
private:
    static InputStatus policy(const endpoints::Endpoint& r) noexcept {
        using T=endpoints::Transport;
        if (!r.object || r.uid.empty() || r.uid.size()>1024 || r.uid.find('\0')!=r.uid.npos)
            return InputStatus::identity;
        if (r.transport!=T::builtIn && r.transport!=T::usb && r.transport!=T::bluetooth)
            return InputStatus::transport;
        if (!r.input.channels || r.input.channels>32) return InputStatus::channelCount;
        if (!r.rate) return InputStatus::unknownRate;
        return r.rate==44100 || r.rate==48000?InputStatus::selectable:InputStatus::unsupportedRate;
    }
    static bool valid(const endpoints::Endpoint& r) noexcept {return policy(r)==InputStatus::selectable;}
    static bool sameInput(const endpoints::Endpoint& a,const endpoints::Endpoint& b) noexcept {
        return valid(a) && valid(b) && a.object==b.object && a.uid==b.uid && a.transport==b.transport &&
               a.rate==b.rate && a.input==b.input;
    }
    bool exactSelection() const noexcept {
        const auto& c=selected_.input;
        if (!c.input || !c.catalog || c.catalog!=revision_) return false;
        const auto now=backend_->readInputs();
        const auto* row=now.lookup(endpoints::Side::input,selectedRow_.object);
        return row && sameInput(selectedRow_,*row) && backend_->supported(selected_);
    }
    static bool exactDir(const fs::path& p) noexcept try {
        std::error_code ec;
        return p.is_absolute() && p==p.lexically_normal() && p==fs::canonical(p,ec) &&
               !ec && fs::is_directory(p,ec) && !ec;
    } catch (...) { return false; }
    static bool directUnusedChild(const fs::path& parent,const fs::path& path) noexcept try {
        std::error_code ec;
        return path.is_absolute() && path==path.lexically_normal() && path.has_filename() &&
               path.parent_path()==parent && exactDir(parent) &&
               fs::symlink_status(path,ec).type()==fs::file_type::not_found &&
               (!ec || ec==std::errc::no_such_file_or_directory);
    } catch (...) { return false; }
    void observePermission() {
        if (permissionRevision_==std::numeric_limits<Id>::max()) {
            access_=ui::Access::unknown;
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
            retireLongWet();
#endif
            if (active_) requestAbort();
            return;
        }
        access_=backend_->access();
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        if(access_!=ui::Access::granted) retireLongWet();
#endif
        const ui::Permission fresh{++permissionRevision_,access_};
        if (prompt_ && (prompt_->completed.load(std::memory_order_acquire) ||
                        access_!=ui::Access::notDetermined)) {
            prompt_.reset();
            (void)workflow_.finishPermission(std::exchange(promptId_,0),fresh);
        } else if (!prompt_) revoke(workflow_.observePermission(fresh));
        if (active_ && access_!=ui::Access::granted && !cancelling_) requestAbort();
    }
    void requestAbort() noexcept { cancelling_=true; backend_->abort(); }
    void revoke(std::optional<ui::Cancel> request) noexcept {
        if (request && request->intent==active_) requestAbort();
    }
    void settle() {
        if (!active_ || !backend_->drained()) return;
        auto result=backend_->result();
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        auto opening=std::exchange(activeOpening_,{});
#endif
        const auto intent=active_;
        const auto finished=!cancelling_ && result && result->intent==intent &&
            (*transport_)->current() && backend_->access()==ui::Access::granted &&
            exactSelection()?result->take:raw_input::Finished{};
        if (!workflow_.closed(active_,raw_input::Drain::closedAndDrained,finished,destination_)) return;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        const auto savedView=workflow_.view().version;
        std::optional<paired_take_catalog::Write> enrollment;
        if(result && result->linkedCatalog && finished.lease && workflow_.currentSavedVersion(savedView)) {
            // Native drain alone is not sufficient. Keep this transport and
            // exact input until the current saved/permission/owner guard is
            // checked again, including after the writer's parent sync.
            enrollment=std::move(*result->linkedCatalog).enroll(intent,finished,[&]{
                return visible_ && active_==intent && !cancelling_ && transport_ && (*transport_)->current() &&
                    backend_->access()==ui::Access::granted && exactSelection() &&
                    workflow_.currentSavedVersion(savedView);
            });
        }
        if(result) result->linkedCatalog.reset(); // never retain/expose pending registration
#endif
        active_=0; cancelling_=false; destination_.clear(); transport_.reset();
#if (defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT) || \
    (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE)
        clearSavedIdentity();
        const auto after=view();
        if(!after.version || !workflow_.currentSavedVersion(after.version) || !result || result->intent!=intent ||
           !finished.lease || !finished.writer.frames) return;
        bool retain=false;
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
        if(finished.kind==raw_input::RecordingKind::rawOnly && result->identity &&
           result->identity->frames==finished.writer.frames &&
           result->identity->rate==selected_.input.rate &&
           (result->identity->rate==44100 || result->identity->rate==48000) &&
           result->identity->frames<=std::uint64_t(result->identity->rate)*app::maxSelectionSeconds &&
           result->identity->directory && result->identity->readonly && result->identity->pcmSha.size()==64 &&
           result->identity->pcmSha.find_first_not_of("0123456789abcdef")==std::string::npos) retain=true;
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        if(finished.kind==raw_input::RecordingKind::rawAndPrintedVocal) {
            savedKind_=finished.kind;
            savedVersion_=after.version;
            savedIntent_=intent;
            savedLease_=finished.lease;
            savedPairRate_=selected_.input.rate;
            savedPairFrames_=finished.writer.frames;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
            savedLinkedWrite_=enrollment;
#endif
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
            if(result->wetArchive && result->wetArchive->admit(opening,intent,finished,savedPairRate_))
                savedArchive_=std::move(result->wetArchive);
#endif
            if(result->vocalPair && result->vocalPair->matches(finished,savedPairRate_)) retain=true;
        }
#endif
        if(retain) {
            savedKind_=finished.kind;
            savedVersion_=after.version;
            savedIntent_=intent;
            savedLease_=finished.lease;
            savedIdentity_=std::move(result);
        }
#endif
    }
    std::unique_ptr<Backend> backend_;
#if (defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT) || \
    (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE)
    [[nodiscard]] bool savedCurrent(Id seen) const noexcept {
        if (!visible_ || active_ || !backend_ || savedRevoked_ || !savedVersion_ ||
            !savedIntent_ || !savedLease_ || seen!=savedVersion_ || !workflow_.currentSavedVersion(seen)) return false;
        if(backend_->access()!=ui::Access::granted) {
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
            retireLongWet();
#endif
            savedRevoked_=true; // no resurrection after an observed revocation
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
            backingClaim_.reset();
#endif
            return false;
        }
        return true;
    }
    void clearSavedIdentity() noexcept {
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        retireLongWet();
#endif
        savedIdentity_.reset();
        savedVersion_=savedIntent_=savedLease_=0;
        savedRevoked_=false;
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        savedPairRate_=0;
        savedPairFrames_=0;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        savedLinkedWrite_.reset();
#endif
        backingClaim_.reset();
#endif
    }
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
    void retireLongWet() const noexcept {
        if(savedArchive_) savedArchive_->retire();
        savedArchive_.reset();
    }
    mutable std::shared_ptr<const ScopedLongWetArchive> savedArchive_;
    Opening activeOpening_;
#endif
    unsigned savedPairRate_{};
    std::uint64_t savedPairFrames_{};
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    std::optional<paired_take_catalog::Write> savedLinkedWrite_;
#endif
    mutable std::shared_ptr<const BackingClaimTag> backingClaim_;
#endif
    std::optional<Backend::Result> savedIdentity_;
    Id savedVersion_{},savedIntent_{},savedLease_{};
    mutable bool savedRevoked_{};
    raw_input::RecordingKind savedKind_{raw_input::RecordingKind::rawOnly};
#endif
    ui::Workflow workflow_;
    endpoints::Snapshot catalog_;
    std::vector<std::uint32_t> offered_;
    endpoints::Endpoint selectedRow_;
    mac_raw::Selected selected_;
    std::shared_ptr<Prompt> prompt_;
    std::unique_ptr<Lease> transport_;
    fs::path destination_;
    ui::Access access_{};
    Id active_{},promptId_{},permissionRevision_{},revision_{},next_{};
    bool visible_{},cancelling_{};
};

#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
// Leave unset for the ordinary/default recording path. An opt-in provider
// must only return an exact held directory from the current explicit chooser.
using ReviewedPrivateFolderProvider=std::function<std::optional<native_raw_identity::FolderGrant>(const fs::path&)>;
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
using PrintedVocalProvider=std::function<std::optional<mac_printed_vocal::Settings>()>;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
// Called only for explicit Record after exact folder and printed-chain review.
// A supplied provider may reject any intent; no legacy/default fallback.
using LinkedCatalogProvider=std::function<std::optional<mac_linked_catalog::Context>(
    Id,const fs::path&,const native_raw_identity::FolderGrant&)>;
#endif
[[nodiscard]] std::unique_ptr<Backend> makeNativeBackend(ReviewedPrivateFolderProvider={},
                                                         PrintedVocalProvider={}
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
                                                         ,LinkedCatalogProvider={}
#endif
                                                         );
#else
[[nodiscard]] std::unique_ptr<Backend> makeNativeBackend(ReviewedPrivateFolderProvider={});
#endif
#endif
}
