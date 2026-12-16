#pragma once
#include "../../core/use_case/offline.hpp"
#include <iostream>
#include <map>
#include <set>

namespace offline {
using namespace voxgleam::app;
using detail::Invalid;
using Options=std::map<std::string,std::string>;
inline bool command(std::string_view mode) {
    return mode=="analyze"||mode=="render"||mode=="audition";
}
inline Options parse(int argc,char** argv) {
    std::string mode=argv[1];
    std::set<std::string> allowed{"--input","--out","--start-frame","--frame-count","--channel"};
    if(mode!="analyze") { allowed.insert("--goal"); allowed.insert("--seed"); }
    if(mode=="render") allowed.insert("--report");
    else allowed.insert("--room");
    Options o;
    for(int i=2;i<argc;i+=2) {
        if(!allowed.count(argv[i])||i+1>=argc||std::string_view(argv[i+1]).empty()
           ||std::string_view(argv[i+1]).starts_with("--")||!o.emplace(argv[i],argv[i+1]).second)
            throw Invalid("unknown, duplicate or incomplete argument");
    }
    if(!o.count("--input")||!o.count("--out")||(mode=="render"&&!o.count("--report")))
        throw Invalid("required: --input and --out; render also requires --report");
    if(!o.count("--goal")) o["--goal"]="natural";
    const auto& goal=o.at("--goal");
    if(goal!="clarity"&&goal!="natural"&&goal!="warmth")
        throw Invalid("goal must be clarity, natural or warmth");
    return o;
}

template<typename T> inline T number(const std::string& s,const char* error) {
    T n{}; const auto [p,e]=std::from_chars(s.data(),s.data()+s.size(),n);
    if(e!=std::errc{}||p!=s.data()+s.size()) throw Invalid(error);
    return n;
}
inline int run(int argc,char** argv) {
    const std::string mode=argv[1];
    const auto o=parse(argc,argv);
    Request req;
    req.mode=mode=="analyze"?Mode::analyze:mode=="render"?Mode::render:Mode::audition;
    req.input=o.at("--input"); req.output=o.at("--out"); req.goal=o.at("--goal");
    if(o.count("--room")) req.room=o.at("--room");
    if(o.count("--report")) req.report=o.at("--report");
    if(o.count("--seed")) req.seed=number<std::uint32_t>(o.at("--seed"),"seed must be an unsigned 32-bit integer");
    const bool start=o.count("--start-frame")!=0, count=o.count("--frame-count")!=0;
    if(start!=count) throw Invalid("provide --start-frame and --frame-count together");
    if(start) req.range=SampleRange{number<std::uint64_t>(o.at("--start-frame"),"invalid start frame"),
                                  number<std::uint64_t>(o.at("--frame-count"),"invalid frame count")};
    if(o.count("--channel")) req.channel=number<unsigned>(o.at("--channel"),"invalid channel (0=left/mono, 1=right)");
    auto result=execute(req);
    if(!result.message.empty())
        (result.status==Status::success?std::cout:std::cerr)<<result.message<<'\n';
    return static_cast<int>(result.status);
}
} // namespace offline
