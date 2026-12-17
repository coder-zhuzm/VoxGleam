#pragma once
#include "wav.hpp"
#include "publish.hpp"
#include "../analysis/analyze.hpp"
#include "../analysis/meter.hpp"
#include "../recommend/candidates.hpp"
#include <charconv>
#include <iomanip>
#include <iterator>
#include <random>
#include <sstream>

namespace voxgleam::app::detail {
using analysis::Result;
using analysis::Levels;
using recommend::Candidate;
inline std::ostringstream stream() {
    std::ostringstream s; s.imbue(std::locale::classic()); s<<std::setprecision(17);return s;
}
inline void strings(std::ostream& s,const std::vector<std::string>& items) {
    s<<"["; bool first=true;
    for(auto& v:items) { if(!first) s<<","; s<<std::quoted(v);first=false; }
    s<<"]";
}
inline void save(const fs::path& p,const std::string& text) {
    std::ofstream f(p,std::ios::binary); f.exceptions(std::ios::badbit|std::ios::failbit);
    f<<text; f.close();
}
inline std::string load(const fs::path& p) {
    if(!fs::is_regular_file(p)||fs::file_size(p)>128*1024) throw Invalid("report missing/too large");
    std::ifstream f(p,std::ios::binary);
    if(!f) throw Invalid("report unreadable");
    return {std::istreambuf_iterator<char>(f),{}};
}
inline void serialize(std::ostream& s,const dsp::Params& p) {
    s<<"{\"hpfHz\":";
    if(p.hpfHz) s<<p.hpfHz; else s<<"null";
    s<<",\"eq\":[";
    for(size_t i=0;i<p.eq.size();++i) {
        if(i) s<<",";
        auto e=p.eq[i]; s<<"{\"hz\":"<<e.hz<<",\"q\":"<<e.q<<",\"db\":"<<e.db<<"}";
    }
    s<<"],\"comp\":{\"thresholdDbfs\":"<<p.comp.thresholdDbfs<<",\"ratio\":"<<p.comp.ratio
     <<",\"attackMs\":"<<p.comp.attackMs<<",\"releaseMs\":"<<p.comp.releaseMs
     <<"},\"deEss\":{\"hz\":"<<p.deEss.hz<<",\"maxReductionDb\":"<<p.deEss.maxReductionDb
     <<"},\"outputDb\":"<<p.outputDb<<"}";
}
inline std::string report(const Wav& w,const std::string& id,const Result& a,bool supplied,
                          const std::optional<SampleRange>& range,const SourceInfo& source,
                          std::optional<unsigned> channel) {
    auto s=stream();
    s<<"{\"schemaVersion\":1,\"analysisVersion\":\"a1\",\"sessionId\":\""<<id
     <<"\",\"inputFingerprint\":\"fnv1a64:"<<id<<"\",\"sampleRateHz\":"<<w.rate<<",\"sampleCount\":"<<w.samples.size()
     <<",\"inputBits\":"<<w.bits<<",\"roomSupplied\":"<<(supplied?"true":"false")<<",\"noiseFloorDbfs\":";
    if(a.roomKnown) s<<a.roomDb; else s<<"null";
    s<<",\"samplePeakLinear\":"<<a.samplePeak<<",\"activeSec\":"<<a.activeSec
     <<",\"voicedSec\":"<<a.voicedSec<<",\"medianVoicedDbfs\":";
    if(a.voicedSec>0) s<<a.levelMedian; else s<<"null";
    s<<",\"voicedRangeDb\":"<<a.levelSpread<<",\"medianF0Hz\":";
    if(a.medianF0>0) s<<a.medianF0; else s<<"null";
    s<<",\"sibilantEvents\":"<<a.sibilants<<",\"rumbleFrames\":"<<a.rumbleFrames
     <<",\"lowPresenceFrames\":"<<a.lowPresenceFrames<<",\"quality\":\""
     <<(a.usable?"usable":"needs_retake")<<"\",\"confidence\":\""<<(a.usable?"heuristic":"insufficient")
     <<"\",\"warnings\":";
    strings(s,a.warnings);
    if(range||channel) {
        const auto r=range.value_or(SampleRange{0,source.totalFrames});
        s<<",\"selection\":{\"startFrame\":"<<r.startFrame
         <<",\"frameCount\":"<<r.frameCount<<",\"sourceFrames\":"<<source.totalFrames
         <<",\"sourceChannels\":"<<source.channels<<",\"channel\":"<<channel.value_or(0)
         <<",\"sourceFileBytes\":"<<source.revision.fileBytes
         <<",\"sourceTimeTick\":\""<<fileTimeTick(source.revision.lastWrite)<<"\"}";
    }
    s<<",\"events\":[";
    for(size_t i=0;i<a.events.size();++i) {
        const auto& e=a.events[i]; if(i) s<<",";
        s<<"{\"tag\":\""<<e.tag<<"\",\"startSec\":"<<e.startSec<<",\"endSec\":"<<e.endSec<<"}";
    }
    s<<"]}\n"; return s.str();
}
// For render, recompute all measurements from the input. Only reuse the
// explicitly supplied room-level scalar. Reject noncanonical or edited reports.
inline double restoredRoom(const std::string& doc,bool& supplied) {
    supplied=doc.find("\"roomSupplied\":true")!=std::string::npos;
    constexpr std::string_view key="\"noiseFloorDbfs\":";
    auto a=doc.find(key); if(a==std::string::npos) throw Invalid("invalid report");
    a+=key.size(); auto b=doc.find(',',a);
    if(b==std::string::npos||b-a>40) throw Invalid("invalid room field");
    if(doc.substr(a,b-a)=="null") return -160;
    double v{};
    auto [p,e]=std::from_chars(doc.data()+a,doc.data()+b,v);
    if(e!=std::errc{}||p!=doc.data()+b||!std::isfinite(v)||v<=-120||v>-30)
        throw Invalid("invalid room measurement");
    return v;
}
// A repeat of the same input, analysis, goal, rules, and seed is the same
// blind trial. A changed seed or goal must never accept its old reveal.json.
// For accidental mix-ups only; not an authenticity or secrecy mechanism.
inline std::string renderId(const std::string& doc,const std::string& goal,uint32_t seed) {
    const auto canonical=doc+"|r1|dsp1|match1|shuffle1|"+goal+"|"+std::to_string(seed);
    uint64_t h=14695981039346656037ULL;
    for(unsigned char c:canonical) { h^=c; h*=1099511628211ULL; }
    auto s=stream(); s<<std::hex<<std::setw(16)<<std::setfill('0')<<h;
    return s.str();
}
struct Track {
    Candidate preset;
    std::vector<float> audio;
    Levels before{},after{};
    double gainDb{};
};
inline bool acousticallySame(const std::vector<float>& x, const std::vector<float>& y) {
    // Amplitude-normalized residual, not a perceptual equivalence claim.
    double xy=0,xx=0,yy=0;
    for(size_t i=0;i<x.size();++i) {
        xy+=double(x[i])*y[i]; xx+=double(x[i])*x[i]; yy+=double(y[i])*y[i];
    }
    return xy>0&&xx>0&&yy>0&&(1-xy*xy/(xx*yy))<1e-6;
}
inline std::vector<Track> makeTracks(const Wav& w,const Result& a,const std::string& goal,std::stop_token stop) {
    std::vector<Track> tracks;
    tracks.push_back({{"dry",{},{}},w.samples});
    for(auto& c:recommend::propose(a,goal)) {
        dsp::Chain chain;
        if(!chain.prepare(w.rate,c.params)) throw std::runtime_error("candidate outside DSP limits");
        auto y=w.samples;
        for(std::size_t i=0;i<y.size();i+=8192) {
            checkpoint(stop);
            chain.process(y.data()+i,std::min<std::size_t>(8192,y.size()-i));
        }
        bool same=std::any_of(tracks.begin(),tracks.end(),[&](auto& t){return acousticallySame(t.audio,y);});
        if(!same) tracks.push_back({c,std::move(y)});

    }
    return tracks;
}
inline double match(std::vector<Track>& tracks,const analysis::Meter& m,unsigned rate,std::stop_token stop) {
    double target=std::numeric_limits<double>::infinity();
    for(auto& t:tracks) {
        t.before=m.measure(t.audio,rate,stop);
        target=std::min(target,t.before.integratedLufs+std::min(0.,-1.25-t.before.truePeakDbtp));
    }
    // Output trim is part of the reusable preset. Match the original, not the
    // quietest candidate. Reserve headroom on this exact excerpt only. The
    // blind WAV already includes the TOTAL gainDb below; never add both.
    const double dry=tracks.front().before.integratedLufs;
    double lo=1.e6,hi=-1.e6;
    for(auto& t:tracks) {
        if(t.preset.id!="dry") {
            const double desired=dry-t.before.integratedLufs;
            const double trim=std::min({desired,-1.25-t.before.truePeakDbtp,6.});
            if(trim < -6.) throw std::runtime_error("insufficient preset peak headroom; lower input gain");
            t.preset.params.outputDb=trim;
            if(!dsp::valid(t.preset.params)) throw std::runtime_error("invalid preset calibration");
            if(trim<desired) t.preset.evidence.emplace_back("limited_output_trim");
        }
        t.gainDb=target-t.before.integratedLufs;
        float g=static_cast<float>(std::pow(10.,t.gainDb/20));
        for(float& v:t.audio) v*=g;
        t.after=m.measure(t.audio,rate,stop);
        if(t.after.truePeakDbtp>-1.) throw std::runtime_error("true peak check failed");
        lo=std::min(lo,t.after.integratedLufs); hi=std::max(hi,t.after.integratedLufs);
    }
    if(hi-lo>.5) throw std::runtime_error("post-render loudness spread exceeds 0.5 LU");
    return target;
}
inline Outcome render(Batch& b,WavSource& source,const Wav& w,const std::string& id,const Result& a,
                      const std::string& goal,uint32_t seed,std::stop_token stop) {
    auto tracks=makeTracks(w,a,goal,stop);
    if(tracks.size()<2) {
        save(b.create("presets.json"),"{\"schemaVersion\":1,\"sessionId\":\""+id+
             "\",\"goal\":\""+goal+"\",\"candidates\":[],\"reason\":\"NO_DISTINCT_CANDIDATES\"}\n");
        source.checkRevision(); b.publish(stop);
        return {Status::unsuitable,"no distinct safe candidates; no blind session",b.out};
    }
    analysis::Meter meter;
    double target=match(tracks,meter,w.rate,stop);
    auto presets=stream();
    presets<<"{\"schemaVersion\":1,\"sessionId\":\""<<id<<"\",\"goal\":\""<<goal<<"\",\"candidates\":[";
    for(size_t i=1;i<tracks.size();++i) {
        const auto& c=tracks[i].preset;
        auto individual=stream();
        individual<<"{\"schemaVersion\":1,\"id\":\""<<c.id<<"\",\"params\":";
        serialize(individual,c.params); individual<<"}\n";
        save(b.create("preset-"+c.id+".json"),individual.str());
        if(i>1) presets<<",";
        presets<<"{\"id\":\""<<c.id<<"\",\"ruleVersion\":\"r1\",\"evidence\":";
        strings(presets,c.evidence); presets<<",\"params\":"; serialize(presets,c.params); presets<<"}";
    }
    presets<<"]}\n"; save(b.create("presets.json"),presets.str());
    // Fixed generator and explicit Fisher-Yates with rejection sampling.
    std::mt19937 rng(seed);
    for(size_t n=tracks.size();n>1;--n) {
        auto limit=(uint64_t(1)<<32)/n*n;
        auto draw=rng(); while(draw>=limit) draw=rng();
        std::swap(tracks[n-1],tracks[draw%n]);
    }
    auto levels=stream(),reveal=stream();
    levels<<"{\"schemaVersion\":1,\"sessionId\":\""<<id<<"\",\"sampleRateHz\":"<<w.rate
          <<",\"sampleCount\":"<<w.samples.size()<<",\"meter\":\""<<meter.name<<"\",\"targetLufs\":"<<target<<",\"tracks\":[";
    reveal<<"{\"schemaVersion\":1,\"sessionId\":\""<<id<<"\",\"seed\":"<<seed<<",\"tracks\":[";
    for(size_t i=0;i<tracks.size();++i) {
        const auto& t=tracks[i]; std::string label(1,static_cast<char>('A'+i)), filename=label+".wav";
        write_wav(b.create(filename),w.rate,t.audio,stop);
        if(i) { levels<<","; reveal<<","; }
        levels<<"{\"label\":\""<<label<<"\",\"file\":\""<<filename<<"\",\"integratedLufs\":"<<t.after.integratedLufs
              <<",\"truePeakDbtp\":"<<t.after.truePeakDbtp<<"}";
        reveal<<"{\"label\":\""<<label<<"\",\"id\":\""<<t.preset.id<<"\",\"gainDb\":"<<t.gainDb<<"}";
    }
    reveal<<"]}\n"; levels<<"]}\n";
    save(b.create("reveal.json"),reveal.str()); save(b.create("levels.json"),levels.str());
    source.checkRevision(); b.publish(stop);
    return {Status::success,std::to_string(tracks.size())+
            " matched tracks; open levels.json, keep reveal.json hidden until voting",b.out};
}
inline Outcome run(const Request& req,std::stop_token stop) {
    checkpoint(stop);
    if(req.mode!=Mode::analyze&&req.mode!=Mode::render&&req.mode!=Mode::audition)
        throw Invalid("invalid mode");
    if(req.goal!="clarity"&&req.goal!="natural"&&req.goal!="warmth")
        throw Invalid("goal must be clarity, natural or warmth");
    if(req.mode==Mode::render ? (req.report.empty()||!req.room.empty()) : !req.report.empty())
        throw Invalid("render needs report, while analyze/audition may accept room");
    if(req.input.empty()||req.output.empty()) throw Invalid("input and output are required");
    WavSource source(req.input,stop);
    if(req.expectedRevision&&source.info.revision!=*req.expectedRevision)
        throw Invalid("source revision changed; reopen the WAV and select the excerpt again");
    const auto range=source.selected(req.range);
    auto w=source.decode(range,stop,req.channel);
    bool supplied=!req.room.empty();
    double room=-160.; std::string previous;
    if(req.mode==Mode::render) {
        previous=load(req.report); room=restoredRoom(previous,supplied);
    } else if(supplied) {
        WavSource roomInput(req.room,stop);
        if(roomInput.info.sampleRate!=w.rate) throw Invalid("different room and input sample rates");
        if(roomInput.info.totalFrames>std::uint64_t(w.rate)*maxRoomSeconds)
            throw Invalid("room sample exceeds "+std::to_string(maxRoomSeconds)+" seconds");
        auto rw=roomInput.decode(roomInput.selected(std::nullopt),stop);
        room=analysis::roomLevel(rw.samples,w.rate);
    }
    checkpoint(stop);
    const auto id=analysis::fingerprint(w.samples,w.rate,w.bits,w.format);
    auto a=analysis::analyze(w.samples,w.rate,room,supplied,stop);
    const auto doc=report(w,id,a,supplied,req.range,source.info,req.channel);
    if(req.mode==Mode::render&&previous!=doc) throw Invalid("report or input mismatch; repeat analyze");
    bool reuse=req.mode==Mode::render&&fs::is_directory(req.output)&&fs::exists(req.output/"analysis.json")&&
               fs::equivalent(req.report,req.output/"analysis.json");
    checkpoint(stop);
    Batch b(req.output,reuse);
    if(!reuse) save(b.create("analysis.json"),doc);
    if(req.mode==Mode::analyze||!a.usable) {
        source.checkRevision(); b.publish(stop);
        if(!a.usable) return {Status::unsuitable,"not suitable for automatic presets; see analysis.json",b.out};
        return {Status::success,{},b.out};
    }
    const uint32_t seed=req.seed?*req.seed:std::random_device{}();
    return render(b,source,w,renderId(doc,req.goal,seed),a,req.goal,seed,stop);
}
} // namespace voxgleam::app::detail

namespace voxgleam::app {
// Parses header/chunks only; never reads or allocates the whole song PCM.
// Path / frame selection belong to the controller. Only execute on a worker.
inline SourceInfo inspectWav(const std::filesystem::path& p) {
    return detail::WavSource(p).info;
}
inline Outcome execute(const Request& req,std::stop_token stop={}) {
    try { return detail::run(req,stop); }
    catch(const detail::Cancelled&) { return {Status::cancelled,"cancelled",{}}; }
    catch(const detail::Invalid& e) { return {Status::invalid,e.what(),{}}; }
    catch(const std::exception& e) { return {Status::failed,e.what(),{}}; }
}
} // namespace voxgleam::app
