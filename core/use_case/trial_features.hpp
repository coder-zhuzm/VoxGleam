#pragma once
#include "core/use_case/wav.hpp"
#include "core/analysis/analyze.hpp"
#include "core/analysis/meter.hpp"
#include "core/recommend/suggestion.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <complex>
#include <locale>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace voxgleam::app::trial {

inline constexpr unsigned seconds=5;
// The plan specifies seven bands without cutoffs. V1 uses these half-open
// ranges in Hz. dB values are relative to total energy within these ranges.
inline constexpr std::array<unsigned,8> edges{20,80,250,500,2000,4000,8000,16000};
enum class Aim { natural, clarity, warmth };
using Consent=voxgleam::recommend::suggestion::Consent;
enum class Reason { none, binding, shortSelection, silence, clipping, unusableSpectrum, cancelled, meter, failed };
struct Selection {
    std::filesystem::path source; // Private; never serialized.
    SourceRevision revision;
    SampleRange selected;
    std::optional<unsigned> channel;
    std::uint64_t ownerEpoch{}; // New on source/range/channel/owner change, including away/back.
    bool operator==(const Selection&) const=default;
};
struct Numbers {
    unsigned sampleRateHz{};
    int samplePeakDbfs{}, rmsDbfs{}, activePct{};
    std::array<int,7> relativeBandDb{};
    std::optional<int> integratedLufs, truePeakDbtp; // Absent when no supported meter.
    bool operator==(const Numbers&) const=default;
};

namespace detail {
constexpr std::size_t nfft=4096;
using Complex=std::complex<double>;
inline void fft(std::vector<Complex>& bins) {
    for (std::size_t i=1,j=0;i<nfft;++i) {
        std::size_t bit=nfft/2;
        for (;j&bit;bit/=2) j^=bit;
        j^=bit;
        if(i<j) std::swap(bins[i],bins[j]);
    }
    for(std::size_t span=2;span<=nfft;span*=2) {
        const auto w=std::polar(1.,-2*std::numbers::pi/span);
        for(std::size_t base=0;base<nfft;base+=span) {
            Complex at{1.,0.};
            for(std::size_t j=0;j<span/2;++j) {
                const auto lo=bins[base+j], hi=bins[base+j+span/2]*at;
                bins[base+j]=lo+hi;
                bins[base+j+span/2]=lo-hi;
                at*=w;
            }
        }
    }
}
inline bool sevenBands(const std::vector<float>& samples,unsigned rate,
                       std::array<int,7>& out,std::stop_token stop) {
    using app::detail::checkpoint;
    if (samples.size()<nfft) return false;
    std::vector<Complex> bins(nfft);
    std::array<double,nfft> window;
    for(std::size_t i=0;i<nfft;++i)
        window[i]=.5-.5*std::cos(2*std::numbers::pi*i/(nfft-1));
    std::array<double,7> sums{};
    double all=0.;
    const auto tail=samples.size()-nfft;
    for(std::size_t start=0;;start=(std::min)(start+nfft/2,tail)) {
        checkpoint(stop);
        double mean=0.;
        for(std::size_t i=0;i<nfft;++i) mean+=samples[start+i];
        mean/=nfft;
        for(std::size_t i=0;i<nfft;++i) bins[i]=(samples[start+i]-mean)*window[i];
        fft(bins);
        for(std::size_t k=1;k<=nfft/2;++k) {
            const auto power=std::norm(bins[k])*(k==nfft/2?1.:2.);
            all+=power;
            const auto hz=k*static_cast<double>(rate)/nfft;
            for(std::size_t band=0;band<sums.size();++band)
                if (hz>=edges[band] && hz<edges[band+1]) { sums[band]+=power; break; }
        }
        if(start==tail) break;
    }
    const auto covered=std::accumulate(sums.begin(),sums.end(),0.);
    if (!(covered>1.e-9) || covered<.5*all) return false;
    for(std::size_t i=0;i<sums.size();++i)
        out[i]=static_cast<int>(std::lround((std::max)(-60.,analysis::powerDb(sums[i]/covered))));
    return true;
}
inline bool numbers(const std::vector<float>& pcm,unsigned rate,Numbers& n,Reason& why,
                    std::stop_token stop) {
    using app::detail::checkpoint;
    const std::size_t hop=rate/100; // 10 ms, exactly 500 frames of analysis.
    constexpr double gateEnergy=1.58489319246111e-6; // -58 dBFS squared.
    std::size_t active=0,nearFull=0;
    double energy=0.,peak=0.;
    for (std::size_t i=0;i<pcm.size();i+=hop) {
        checkpoint(stop);
        double sum=0.;
        for(std::size_t j=i;j<i+hop;++j) {
            const double x=pcm[j];
            sum+=x*x;
            peak=(std::max)(peak,std::abs(x));
            if (std::abs(x)>=.999) ++nearFull;
        }
        energy+=sum;
        if (sum>=hop*gateEnergy) ++active;
    }
    const auto rms=analysis::powerDb(energy/pcm.size());
    if (rms < -65 || active<40) { why=Reason::silence; return false; }
    if (peak>1.0001 || nearFull>pcm.size()/200) { why=Reason::clipping; return false; }
    n.sampleRateHz=rate;
    n.samplePeakDbfs=static_cast<int>(std::lround(analysis::db(peak)));
    n.rmsDbfs=static_cast<int>(std::lround(rms));
    n.activePct=static_cast<int>(std::lround(100.*active/(pcm.size()/hop)));
    if (!sevenBands(pcm,rate,n.relativeBandDb,stop)) { why=Reason::unusableSpectrum; return false; }

    // Existing true-peak/integrated meter; portable numeric proxies remain
    // available without its runtime. No fake substitution for missing LUFS.
    const analysis::Meter meter;
    if (!meter.name.empty()) {
        try {
            const auto levels=meter.measure(pcm,rate,stop);
            n.integratedLufs=static_cast<int>(std::lround(levels.integratedLufs));
            n.truePeakDbtp=static_cast<int>(std::lround(levels.truePeakDbtp));
        } catch(const app::detail::Cancelled&) { throw; }
          catch(const std::exception&) { why=Reason::meter; return false; }
    }
    return true;
}
} // namespace detail

class Trial final {
public:
    class Preview final {
        friend class Trial;
        Preview(Selection selection,Numbers numbers) : source_(std::move(selection)), numbers_(numbers) {}
        const Selection source_;
        const Numbers numbers_;
    public:
        [[nodiscard]] const Numbers& numbers() const noexcept { return numbers_; }
    };
    using Ticket=std::shared_ptr<const Preview>;
    struct Extraction { Reason error; Ticket preview; };

    // Worker-only. Samples never retained by Preview. Exactly five seconds
    // beginning at the selected left edge; never pad or borrow from outside.
    [[nodiscard]] static Extraction extract(Selection selected,std::stop_token stop={}) {
        try {
            app::detail::checkpoint(stop);
            if (!selected.ownerEpoch || !selected.source.is_absolute()) return {Reason::binding,{}};
            app::detail::WavSource source(selected.source,stop);
            if (source.info.revision!=selected.revision) return {Reason::binding,{}};
            const auto range=source.selected(selected.selected);
            const auto need=source.info.sampleRate*seconds;
            if (range.frameCount<need) return {Reason::shortSelection,{}};
            auto wav=source.decode({range.startFrame,need},stop,selected.channel);
            Numbers n;
            Reason error=Reason::none;
            if (!detail::numbers(wav.samples,wav.rate,n,error,stop)) return {error,{}};
            source.checkRevision();
            app::detail::checkpoint(stop);
            return {Reason::none,Ticket(new Preview(std::move(selected),n))};
        } catch(const app::detail::Cancelled&) { return {Reason::cancelled,{}}; }
          catch(const app::detail::Invalid&) { return {Reason::binding,{}}; }
          catch(const std::exception&) { return {Reason::failed,{}}; }
    }

    // Serialized owner thread and named, trusted Copy action only.
    // It returns TEXT. It neither touches a clipboard nor sends a request.
    // Pass the EXACT ticket shown to the user and an up-to-date selection,
    // not a copy of the worker's request or previously cached UI context.
    [[nodiscard]] static std::optional<std::string> forCopy(const Ticket& shown,const Selection& current,
                                                            Aim aim,Consent choice) {
        if (choice!=Consent::confirmedLocally || !shown || !(current==shown->source_)) return {};
        const char* goal=nullptr;
        switch(aim) {
            case Aim::natural: goal="natural"; break;
            case Aim::clarity: goal="clarity"; break;
            case Aim::warmth: goal="warmth"; break;
        }
        if (!goal) return {};
        try {
            const auto meta=app::detail::metadata(current.source);
            if (meta.fileBytes!=current.revision.fileBytes || meta.lastWrite!=current.revision.lastWrite)
                return {};
        } catch(const std::exception&) { return {}; }

        // Only fixed strings/enums and bounded, coarsely rounded numbers are
        // serializable here; no file/range/channel/revision identifiers, free
        // text, audio arrays, login information or externally read source data.
        const auto& f=shown->numbers_;
        std::ostringstream json;
        json.imbue(std::locale::classic());
        json<<"{\"schemaVersion\":1,\"task\":\"suggestVocalTone\",\"goal\":\""<<goal
            <<"\",\"features\":{\"durationSec\":5,\"sampleRateHz\":"<<f.sampleRateHz
            <<",\"rmsDbfs\":"<<f.rmsDbfs<<",\"samplePeakDbfs\":"<<f.samplePeakDbfs
            <<",\"activityWindowMs\":10,\"activeThresholdDbfs\":-58,\"activePct\":"<<f.activePct<<",\"integratedLufs\":";
        if (f.integratedLufs) json<<*f.integratedLufs; else json<<"null";
        json<<",\"truePeakDbtp\":";
        if (f.truePeakDbtp) json<<*f.truePeakDbtp; else json<<"null";
        json<<",\"bandRelativeDb\":[";
        for(std::size_t i=0;i<f.relativeBandDb.size();++i) {
            if (i) json<<',';
            json<<'['<<edges[i]<<','<<edges[i+1]<<','<<f.relativeBandDb[i]<<']';
        }
        json <<R"(]},"reply":{"schemaVersion":1,"shape":"JSON object with schemaVersion and params only","numeric":"Plain decimal numbers with at most 6 fractional digits; use null for HPF off","fields":{"hpfHz":[45,110],"eq[0].hz":[40,16000],"eq[0].q":[0.5,3],"eq[0].db":[-3,3],"eq[1].hz":[40,16000],"eq[1].q":[0.5,3],"eq[1].db":[-3,3],"comp.thresholdDbfs":[-60,0],"comp.ratio":[1,3],"comp.attackMs":[0.1,200],"comp.releaseMs":[5,2000],"deEss.hz":[3500,11000],"deEss.maxReductionDb":[0,4]},"guidance":"Only propose necessary changes from coarse measurements. Band dB is relative to the 20-16000 Hz total and floored to -60 dB. Not a pitch, noise, intelligibility or voice identity measurement. Omit unsupported changes and abstain if no change is warranted. No master or output gain, device, file, action or extra fields."}})";
        return json.str();
    }
};
} // namespace voxgleam::app::trial
