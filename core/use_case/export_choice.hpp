#pragma once
#include "offline.hpp"

namespace voxgleam::app {
struct ChoiceExport {
    std::filesystem::path input, output;
    SampleRange range;
    std::optional<unsigned> channel;
    std::optional<SourceRevision> expectedRevision;
    std::string choiceId="dry";
    dsp::Params preset;
};

// Export from original input, not the comparison WAV. The reusable preset's
// outputDb stays in the preset; any additional safety gain affects this file only.
inline Outcome exportChoice(const ChoiceExport& e,std::stop_token stop={}) {
    try {
        namespace dd = detail;
        dd::checkpoint(stop);
        if (e.choiceId!="dry" && e.choiceId!="natural" && e.choiceId!="clear" && e.choiceId!="warm")
            throw dd::Invalid("no valid preference selected");
        if (!e.expectedRevision) throw dd::Invalid("source must be bound to the original audition revision");
        dd::WavSource source(e.input,stop);
        if(source.info.revision!=*e.expectedRevision)
            throw dd::Invalid("source changed since audition; analyze the selection again");
        auto w=source.decode(e.range,stop,e.channel);
        if(e.choiceId!="dry") {
            if(!dsp::valid(e.preset)) throw dd::Invalid("invalid selected preset");
            dsp::Chain chain;
            if(!chain.prepare(w.rate,e.preset)) throw dd::Invalid("selected preset is unsupported at this rate");
            for(std::size_t i=0;i<w.samples.size();i+=8192) {
                dd::checkpoint(stop);
                chain.process(w.samples.data()+i,std::min<std::size_t>(8192,w.samples.size()-i));
            }
        }
        analysis::Meter meter;
        auto levels=meter.measure(w.samples,w.rate,stop);
        const auto safetyDb = std::min(0.0,-1.25-levels.truePeakDbtp);
        if (safetyDb != 0) {
            const auto scalar=static_cast<float>(std::pow(10.0,safetyDb/20));
            for(std::size_t i=0;i<w.samples.size();++i) {
                if((i&8191)==0) dd::checkpoint(stop);
                w.samples[i]*=scalar;
            }
            levels=meter.measure(w.samples,w.rate,stop);
        }
        if(levels.truePeakDbtp>-1.0) throw std::runtime_error("chosen export failed true-peak verification");
        dd::Batch out(e.output,false);
        dd::write_wav(out.create("selected.wav"),w.rate,w.samples,stop);
        if(e.choiceId!="dry") {
            auto preset=dd::stream();
            preset<<"{\"schemaVersion\":1,\"id\":\""<<e.choiceId<<"\",\"params\":";
            dd::serialize(preset,e.preset);
            preset<<"}\n";
            dd::save(out.create("preset-"+e.choiceId+".json"),preset.str());
        }
        auto meta=dd::stream();
        meta<<"{\"schemaVersion\":1,\"choice\":\""<<e.choiceId<<"\",\"sampleRateHz\":"<<w.rate
            <<",\"startFrame\":"<<e.range.startFrame<<",\"sampleCount\":"<<w.samples.size()
            <<",\"exportSafetyDb\":"<<safetyDb<<",\"integratedLufs\":"<<levels.integratedLufs
            <<",\"truePeakDbtp\":"<<levels.truePeakDbtp<<"}\n";
        dd::save(out.create("export.json"),meta.str());
        source.checkRevision();
        out.publish(stop);
        return {Status::success,{},e.output};
    } catch(const detail::Cancelled&) { return {Status::cancelled,"cancelled",{}}; }
      catch(const detail::Invalid& error) { return {Status::invalid,error.what(),{}}; }
      catch(const std::exception& error) { return {Status::failed,error.what(),{}}; }
}
} // namespace voxgleam::app
