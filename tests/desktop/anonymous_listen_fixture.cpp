#include "apps/desktop/anonymous_listen.hpp"
#include <cmath>
#include <iostream>
#include <iterator>
#include <set>
namespace a=voxgleam::desktop::anonymous_listen;
namespace d=voxgleam::app::detail;
namespace fs=std::filesystem;
constexpr a::Shape shape{3,48000,24007};
constexpr std::string_view seed="0123abcd";
void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
std::string read(const fs::path& p) {
    std::ifstream f(p,std::ios::binary);
    check(bool(f),"read fixture"); return {std::istreambuf_iterator<char>(f),{}};
}
void write(const fs::path& p,std::string_view s) {
    std::ofstream f(p,std::ios::binary); f.exceptions(std::ios::failbit|std::ios::badbit);
    f.write(s.data(),static_cast<std::streamsize>(s.size())); f.close();
}
std::string label(unsigned i) { return std::string(1,static_cast<char>('A'+i))+".wav"; }
fs::path session(const fs::path& r,const char* name,unsigned count=shape.tracks) {
    auto p=r/name; check(fs::create_directory(p),"new session");
    std::vector<float> v(shape.frames);
    for (unsigned i=0;i<count;++i) {
        for (std::size_t n=0;n<v.size();++n) v[n]=.4f*std::sin(float(n)*(.027f+i*.015f));
        d::write_wav(p/label(i),shape.rate,v);
    }
    write(p/"reveal.json",R"({"A":"warm","B":"dry","C":"clear"})");
    write(p/"analysis.json","diagnostics"); write(p/"preset-warm.json","params");
    write(p/"levels.json","anonymous metadata");
    return p;
}
bool noStage(const fs::path& p) {
    for (const auto& v:fs::directory_iterator(p))
        if (v.path().filename().string().starts_with(".voxgleam-pending-")) return false;
    return true;
}
template<class F> void refused(F fn,const fs::path& s) {
    try { fn(); } catch(const d::Invalid&) {
        check(!fs::exists(s/"Listen-0123abcd")&&noStage(s),"failure publishes nothing, no pending residue"); return;
    }
    throw std::runtime_error("accepted bad input");
}
int main(int argc,char** argv) {
    try {
        if (argc!=2) return 2;
        auto r=fs::absolute(argv[1]).lexically_normal();
        check(fs::is_directory(r)&&fs::is_empty(r),"fresh scratch");
        const auto s=session(r,"valid");
        write(s/"D.wav","out-of-range");
        auto out=a::publish(s,seed,shape);
        check(out==s/"Listen-0123abcd"&&noStage(s),"expected destination");
        std::set<std::string> found;
        for (const auto& e:fs::directory_iterator(out)) {
            auto name=e.path().filename().string(); found.insert(name);
            check(e.symlink_status().type()==fs::file_type::regular &&
                  !fs::equivalent(e.path(),s/name) && fs::hard_link_count(e.path())==1 &&
                  read(e.path())==read(s/name),"regular physical byte-identical copy");
        }
        check(found==std::set<std::string>{"A.wav","B.wav","C.wav"} &&
              read(s/"reveal.json")==R"({"A":"warm","B":"dry","C":"clear"})","no metadata leak, source preserved");
        std::cout<<"PASS successful anonymous byte-identical bounded copies\n";
        try { a::publish(s,seed,shape); throw std::runtime_error("collision overwritten"); }
        catch(const d::Invalid&) { check(read(out/"B.wav")==read(s/"B.wav")&&noStage(s),"existing output unchanged"); }
        std::cout<<"PASS no replacement\n";
        const auto missing=session(r,"missing",1);
        refused([&]{ a::publish(missing,seed,shape); },missing);
        const auto shortc=session(r,"truncated");
        fs::resize_file(shortc/"C.wav",fs::file_size(shortc/"C.wav")-1);
        refused([&]{ a::publish(shortc,seed,shape); },shortc);
        const auto noncanonical=session(r,"tagged");
        auto bytes=read(noncanonical/"B.wav"); bytes.replace(36,4,"LIST"); write(noncanonical/"B.wav",bytes);
        refused([&]{ a::publish(noncanonical,seed,shape); },noncanonical);
        std::cout<<"PASS missing/truncated late lanes and metadata chunk roll back\n";
        const auto bounds=session(r,"bounds");
        refused([&]{ a::publish(bounds,"../escaped",shape); },bounds);
        refused([&]{ a::publish(bounds,seed,{5,48000,10}); },bounds);
        refused([&]{ a::publish(bounds,seed,{2,48000,48000ULL*180+1}); },bounds);
        refused([&]{ a::publish(bounds,seed,{2,44100,shape.frames}); },bounds);
        std::cout<<"PASS path and dimensions validated\n";
        const auto dir=session(r,"nonregular",1); fs::create_directory(dir/"B.wav");
        refused([&]{ a::publish(dir,seed,shape); },dir);
        const auto hard=session(r,"hardlink",1); fs::create_hard_link(s/"B.wav",hard/"B.wav");
        refused([&]{ a::publish(hard,seed,shape); },hard);
#ifndef _WIN32
        const auto sym=session(r,"symlink",1); fs::create_symlink(s/"C.wav",sym/"B.wav");
        refused([&]{ a::publish(sym,seed,shape); },sym);
        const auto alias=r/"alias"; fs::create_directory_symlink(bounds,alias);
        refused([&]{ a::publish(alias,seed,shape); },bounds);
#endif
        std::cout<<"PASS nonregular and linked sources refused\n";
        std::stop_source stop; stop.request_stop();
        try { a::publish(bounds,seed,shape,stop.get_token()); throw std::runtime_error("ignored cancellation"); }
        catch(const d::Cancelled&) { check(!fs::exists(bounds/"Listen-0123abcd")&&noStage(bounds),"pre-cancel no files"); }
        std::cout<<"PASS pre-cancel\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<"FAIL "<<e.what()<<'\n'; return 1; }
}
