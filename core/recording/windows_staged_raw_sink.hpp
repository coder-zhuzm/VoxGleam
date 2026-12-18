#pragma once
#if defined(_WIN32) && defined(VOXGLEAM_TEST_WINDOWS_STAGED_RAW_SINK) && VOXGLEAM_TEST_WINDOWS_STAGED_RAW_SINK

#include "core/recording/raw_input_take.hpp"
#include "core/recording/windows_raw_stage.hpp"
#include <functional>

namespace voxgleam::recording::windows_staged_raw_fixture {
namespace raw=raw_input;
namespace stage=windows_raw_stage;

// Fixture-spawned local directory only. This is NOT a replacement for the
// actual chooser/verified-directory capability and is not a production API.
// The owner serializes calls, holds the borrowed handle during admission,
// and keeps the one-take non-rearmable liveness signal through drain.
struct InjectedDestination {
    HANDLE fixtureDirectory{};
    std::shared_ptr<const std::atomic_bool> stillCurrent;
    std::function<void()> atAdmission; // deterministic test injection, after native Flush
};

namespace detail {
// Binding is kept before file on purpose: the file/abort outlives neither
// the exact scoped directory alias nor its owning lease.
struct BoundFile {
    std::function<bool()> scopeCurrent;
    std::unique_ptr<stage::StagedFile> file;
};
class Sink final : public RawTakeSink {
    Sink(BoundFile staged,unsigned rate,
         std::shared_ptr<const std::atomic_bool> current,std::function<void()> atAdmission) noexcept
        : staged_(std::move(staged)),rate_(rate),current_(std::move(current)),
          atAdmission_(std::move(atAdmission)) {}
public:
    ~Sink() override {abandon();}
    Sink(const Sink&)=delete;
    Sink& operator=(const Sink&)=delete;

    [[nodiscard]] static bool canArm(raw::Take& take,raw::Id id,const raw::Observation& verified,
                        const std::shared_ptr<const std::atomic_bool>& current) noexcept {
        const auto rate=verified.input.rate;
        return take.phase(id)==raw::Phase::ready && verified.available && verified.existingSystemPermission &&
               verified.nativePlanarFloat32 && (rate==44100 || rate==48000) && current &&
               current->load(std::memory_order_acquire);
    }
    // The only handoff is into the existing raw Take. Both fixtures still
    // share exactly one PCM/header/Stop+drain implementation.
    [[nodiscard]] static bool arm(raw::Take& take,raw::Id id,const std::filesystem::path& logicalTake,
                                  const raw::Observation& verified,BoundFile stage,
                                  std::shared_ptr<const std::atomic_bool> current,
                                  std::function<void()> atAdmission) noexcept try {
        if(!stage.file || !canArm(take,id,verified,current)) return false;
        const auto rate=verified.input.rate;
        auto candidate=std::shared_ptr<Sink>(new Sink(std::move(stage),rate,std::move(current),std::move(atAdmission)));
        const auto header=pcm24::header(rate,1,0);
        if(!candidate->write(header)) return false;
        return take.start(id,logicalTake,verified,std::move(candidate));
    } catch(...) {return false;}

private:
    static constexpr auto maxFrames=((std::numeric_limits<std::uint32_t>::max)()-37u)/3u;
    [[nodiscard]] bool live() const noexcept try {
        // Re-read capture revoke last, after any directory identity queries.
        return staged_.file && !closed_ && (!staged_.scopeCurrent || staged_.scopeCurrent()) &&
               current_ && current_->load(std::memory_order_acquire);
    } catch(...) {return false;}
    bool failWrite() noexcept { abandon();return false;}
    [[nodiscard]] bool write(std::span<const char> bytes) noexcept {
        if(!live() || !staged_.file->append(bytes) || !live()) return failWrite();
        return true;
    }
    bool appendPacked(std::span<const char> pcm) noexcept override {
        if(pcm.empty() || pcm.size()%3 || pcm.size()/3>maxFrames-written_ || !write(pcm))
            return failWrite();
        written_+=pcm.size()/3;
        return true;
    }
    TakeStatus publishRaw(std::uint64_t frames) noexcept override {
        // Existing raw_input::Take only reaches this override after a valid
        // packet boundary AND proven stream/callback/event release.
        if(!live() || !frames || frames!=written_) {abandon();return TakeStatus::publishFailed;}
        const auto pcm=static_cast<std::uint32_t>(frames*3u);
        const char pad=0;
        if((pcm&1u) && !write({&pad,1})) return TakeStatus::writeFailed;
        const auto header=pcm24::header(rate_,1,pcm);
        if(!live() || !staged_.file->rewritePrefix(header)) {
            abandon();return TakeStatus::writeFailed;
        }
        // Last admission is after Flush, immediately before the native
        // rename. A revoke after the true decision cannot cancel a syscall.
        const auto result=stage::detail::FixtureCommitAccess::publish(*staged_.file,[this]() noexcept {
            try { if(atAdmission_) atAdmission_(); }
            catch(...) {return false;}
            return live();
        });
        if(result==stage::Publish::saved) {
            closed_=true;
            return TakeStatus::published;
        }
        abandon();
        return result==stage::Publish::exists?TakeStatus::destinationExists:TakeStatus::publishFailed;
    }
    void abandon() noexcept override {
        closed_=true;
        if(staged_.file && staged_.file->abandon()) staged_.file.reset();
    }
    BoundFile staged_;
    const unsigned rate_;
    const std::shared_ptr<const std::atomic_bool> current_;
    const std::function<void()> atAdmission_;
    std::uint64_t written_{};
    bool closed_{};
};
}

[[nodiscard]] inline bool startInjected(raw::Take& take,raw::Id id,
                                        const std::filesystem::path& logicalTake,
                                        const raw::Observation& verified,const InjectedDestination& injected) noexcept try {
    if(!detail::Sink::canArm(take,id,verified,injected.stillCurrent)) return false;
    auto file=stage::detail::FixtureRawHandleAccess::open(injected.fixtureDirectory,stage::OptIn::isolatedFixedNtfs);
    return detail::Sink::arm(take,id,logicalTake,verified,{{},std::move(file)},injected.stillCurrent,injected.atAdmission);
} catch(...) {return false;}
}
#endif
