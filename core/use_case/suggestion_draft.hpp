#pragma once
#include "core/use_case/offline.hpp"
#include "core/recommend/suggestion.hpp"
#include <limits>
#include <memory>
#include <optional>
#include <utility>

namespace voxgleam::app {
// An isolated, in-memory draft. It never changes executable presets, blind-test
// sessions, the chosen export, project files, device routing, or transport.
// Workbench owns the Draft/Review on one serialized thread; only Job/Prepared
// move across the worker boundary, and neither accesses the editor target.
class SuggestionDraft final {
public:
    using Consent = recommend::suggestion::Consent;
    using Transport = recommend::suggestion::Transport;
    using Target = recommend::suggestion::Target;
    struct Selection {
        std::filesystem::path input;
        SourceRevision sourceRevision;
        SampleRange range;
        std::optional<unsigned> channel;
    };
private:
    struct Grant {
        Selection selection;
        std::filesystem::path output;
        dsp::Params params;
        std::uint64_t revision;
    };
    using GrantPtr = std::shared_ptr<const Grant>;
public:
    class Job final {
        friend class SuggestionDraft;
        explicit Job(GrantPtr grant) noexcept : grant_(std::move(grant)) {}
        GrantPtr grant_;
    public:
        Job(Job&&) noexcept=default;
        Job& operator=(Job&&) noexcept=default;
    };
    class Prepared final {
        friend class SuggestionDraft;
        GrantPtr grant_;
        std::unique_ptr<detail::Batch> batch_;
        Outcome outcome_;
        Prepared()=default;
    public:
        Prepared(Prepared&&) noexcept=default;
        Prepared& operator=(Prepared&&) noexcept=default;
        // No staging path exposed; not playable until publish().
        [[nodiscard]] const Outcome& outcome() const noexcept { return outcome_; }
    };
    class Receipt final {
        friend class SuggestionDraft;
        explicit Receipt(GrantPtr grant) noexcept : grant_(std::move(grant)) {}
        GrantPtr grant_;
    public:
        [[nodiscard]] std::filesystem::path path() const { return grant_?grant_->output:std::filesystem::path{}; }
        [[nodiscard]] std::uint64_t revision() const noexcept { return grant_?grant_->revision:0; }
    };
    struct Result {
        Outcome outcome;
        std::optional<Receipt> receipt;
    };

    explicit SuggestionDraft(Selection selection, dsp::Params baseline={})
        : selection_(std::move(selection)), lockedGain_(baseline.outputDb) {
        if (!selection_.input.is_absolute() || !selection_.range.frameCount || !dsp::valid(baseline))
            throw detail::Invalid("a validated absolute WAV selection and DSP baseline are required");
        target_.params=baseline;
        target_.revision=1;
    }
    SuggestionDraft(const SuggestionDraft&)=delete;
    SuggestionDraft& operator=(const SuggestionDraft&)=delete;

    // UI infrastructure only, for suggestion::Review's existing Target binding.
    // Call updateTransport for owner transport changes; do not write those flags
    // through this reference. The selection is fixed; a new source/range/channel
    // creates a new Draft. Cancel the worker and stop playback on invalidation.
    [[nodiscard]] Target& editor() noexcept { return target_; }
    [[nodiscard]] const Target& editor() const noexcept { return target_; }

    void updateTransport(Transport recording,Transport streaming) noexcept {
        if (target_.recording==recording && target_.streaming==streaming) return;
        cancelAudition();
        if (target_.revision==(std::numeric_limits<std::uint64_t>::max)()) {
            target_.recording=target_.streaming=Transport::unknown;
            return;
        }
        ++target_.revision;
        target_.recording=recording;
        target_.streaming=streaming;
    }
    // The comparison is the full applied draft against dry, not the last
    // edited field against its old value. No audio or file inspection here.
    [[nodiscard]] bool hasProcessingAgainstDry() const noexcept {
        return dsp::valid(target_.params) && !dsp::sameEffectiveSettings(target_.params,dsp::Params{});
    }
    void cancelAudition() noexcept { pending_.reset(); published_.reset(); }

    // Only a separate local "Render offline comparison" event may pass consent.
    // A paste or parameter review/apply must not implicitly call this. output
    // must be a NEW directory under the application's private audition root.
    [[nodiscard]] std::optional<Job> authorize(std::filesystem::path output,Consent consent) {
        if (consent!=Consent::confirmedLocally || !stopped() || !hasProcessingAgainstDry() ||
            target_.params.outputDb!=lockedGain_ || !output.is_absolute() ||
            output.filename().empty() || output.filename()=="." || output.filename()=="..")
            return {};
        auto grant=std::make_shared<const Grant>(Grant{selection_,std::move(output),target_.params,target_.revision});
        pending_=grant;
        published_.reset();
        return Job(std::move(grant));
    }

    // Worker-only. Do not call on the message thread, and don't pass a Draft or
    // Review to the worker. The only files written here are private staging;
    // cancellation or dropping Prepared deletes them by existing Batch rules.
    [[nodiscard]] static Prepared prepare(Job job,std::stop_token stop={}) {
        Prepared p;
        p.grant_=std::move(job.grant_);
        try {
            detail::checkpoint(stop);
            if (!p.grant_) throw detail::Invalid("no valid comparison approval");
            const auto& grant=*p.grant_;
            const auto& s=grant.selection;
            detail::WavSource source(s.input,stop);
            if (source.info.revision!=s.sourceRevision)
                throw detail::Invalid("source changed; reopen and reselect the WAV excerpt");
            auto dry=source.decode(s.range,stop,s.channel);
            auto edit=dry.samples;
            dsp::Chain chain;
            if (!chain.prepare(dry.rate,grant.params)) throw detail::Invalid("unsupported draft parameters");
            for (std::size_t i=0;i<edit.size();i+=8192) {
                detail::checkpoint(stop);
                chain.process(edit.data()+i,(std::min<std::size_t>)(8192,edit.size()-i));
            }
            detail::checkpoint(stop);
            if (dry.samples==edit || detail::acousticallySame(dry.samples,edit)) {
                p.outcome_={Status::unsuitable,"draft is not meaningfully different on this excerpt",{}};
                return p;
            }
            analysis::Meter meter;
            AudioLane lanes[2]={{"A",&dry.samples},{"B",&edit}};
            double match=(std::numeric_limits<double>::infinity)();
            for (auto& lane:lanes) {
                lane.levels=meter.measure(*lane.audio,dry.rate,stop);
                // Listen to the quieter track, attenuated further if needed
                // to fit true-peak headroom. Never boost either track or alter
                // reusable outputDb to compensate this excerpt.
                match=(std::min)(match,lane.levels.integratedLufs+
                           (std::min)(0.,-1.25-lane.levels.truePeakDbtp));
            }
            for (auto& lane:lanes) {
                lane.previewGainDb=(std::min)(0.,match-lane.levels.integratedLufs);
                const auto g=static_cast<float>(std::pow(10.,lane.previewGainDb/20));
                for (std::size_t i=0;i<lane.audio->size();++i) {
                    if ((i&8191)==0) detail::checkpoint(stop);
                    (*lane.audio)[i]*=g;
                }
                lane.levels=meter.measure(*lane.audio,dry.rate,stop);
                if (lane.levels.truePeakDbtp>-1.)
                    throw std::runtime_error("draft comparison true-peak check failed");
            }
            if (std::abs(lanes[0].levels.integratedLufs-lanes[1].levels.integratedLufs)>.5)
                throw std::runtime_error("draft comparison loudness spread exceeds 0.5 LU");
            auto out=std::make_unique<detail::Batch>(grant.output,false);
            for (const auto& lane:lanes)
                detail::write_wav(out->create(std::string(lane.label)+".wav"),dry.rate,*lane.audio,stop);
            // Reuse desktop::clips' local lane loader. This is labeled A/B,
            // NOT a blind session: no reveal.json or reusable export/preset.
            auto json=detail::stream();
            json<<"{\"schemaVersion\":1,\"kind\":\"draft-comparison\",\"draftRevision\":\""
                <<grant.revision<<"\",\"startFrame\":"<<s.range.startFrame
                <<",\"sampleRateHz\":"<<dry.rate<<",\"sampleCount\":"<<dry.samples.size()
                <<",\"targetLufs\":"<<match<<",\"meter\":\""<<meter.name<<"\",\"tracks\":[";
            for (int i=0;i<2;++i) {
                if (i) json<<',';
                const auto& lane=lanes[i];
                json<<"{\"label\":\""<<lane.label<<"\",\"file\":\""<<lane.label
                    <<".wav\",\"role\":\""<<(i?"draft":"original")<<"\",\"previewGainDb\":"<<lane.previewGainDb
                    <<",\"integratedLufs\":"<<lane.levels.integratedLufs
                    <<",\"truePeakDbtp\":"<<lane.levels.truePeakDbtp<<"}";
            }
            json<<"]}\n";
            detail::save(out->create("levels.json"),json.str());
            source.checkRevision();
            detail::checkpoint(stop);
            p.batch_=std::move(out);
            p.outcome_={Status::success,{},{}};
        } catch(const detail::Cancelled&) { p.outcome_={Status::cancelled,"cancelled",{}}; }
          catch(const detail::Invalid& e) { p.outcome_={Status::invalid,e.what(),{}}; }
          catch(const std::exception& e) { p.outcome_={Status::failed,e.what(),{}}; }
        return p;
    }

    // Owner-only, after worker completion. Check current draft, valid explicit
    // transport state, and source metadata before no-replace publication.
    [[nodiscard]] Result publish(Prepared p,std::stop_token stop={}) {
        if (!p.grant_ || pending_!=p.grant_)
            return {{Status::invalid,"draft comparison request is no longer current",{}},{}};
        pending_.reset(); // One completion attempt, including a stale or failed job.
        try {
            detail::checkpoint(stop);
            if (!matches(p.grant_) || !sourceMatches(p.grant_->selection))
                return {{Status::invalid,"draft or source changed; render again",{}},{}};
            if (p.outcome_.status!=Status::success || !p.batch_)
                return {std::move(p.outcome_),{}};
            Result result{{Status::success,{},p.grant_->output},Receipt(p.grant_)};
            p.batch_->publish(stop);
            published_=std::move(p.grant_);
            return result;
        } catch(const detail::Cancelled&) { return {{Status::cancelled,"cancelled",{}},{}}; }
          catch(const detail::Invalid& e) { return {{Status::invalid,e.what(),{}},{}}; }
          catch(const std::exception& e) { return {{Status::failed,e.what(),{}},{}}; }
    }

    // Recheck on the owner before installing asynchronously loaded lanes or
    // explicitly starting playback. The receipt is not a permission to export.
    [[nodiscard]] bool isCurrent(const Receipt& r) const {
        if (!r.grant_ || published_!=r.grant_ || !matches(r.grant_)) return false;
        try { return sourceMatches(r.grant_->selection); }
        catch(...) { return false; }
    }

private:
    struct AudioLane { const char* label; std::vector<float>* audio; analysis::Levels levels{}; double previewGainDb{}; };
    bool stopped() const noexcept {
        return target_.recording==Transport::stopped && target_.streaming==Transport::stopped;
    }
    bool matches(const GrantPtr& g) const noexcept {
        return stopped() && g->revision==target_.revision && g->params==target_.params;
    }
    static bool sourceMatches(const Selection& s) {
        // Same file-size/last-write revision contract as WavSource::checkRevision.
        // This is accidental-change detection, not adversarial file authentication.
        const auto meta=detail::metadata(s.input);
        return meta.fileBytes==s.sourceRevision.fileBytes && meta.lastWrite==s.sourceRevision.lastWrite;
    }

    const Selection selection_;
    const double lockedGain_;
    Target target_{};
    GrantPtr pending_,published_;
};
} // namespace voxgleam::app
