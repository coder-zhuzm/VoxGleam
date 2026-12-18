// Snapshot fixture: produces a real writer checkpoint from synthetic PCM,
// then copies the closed-off test snapshot. Never kills a writer or opens audio.
#include "core/recording/stem_take.hpp"
#include <iostream>
#include <string_view>

namespace fs=std::filesystem;
namespace rec=voxgleam::recording;

int main(int argc,char** argv) {
    const bool alternate=argc==3 && std::string_view(argv[2])=="--alternate-pcm";
    if(argc!=2 && !alternate) return 2;
    const fs::path root=argv[1];
    const auto source=root/"source", snapshots=root/"snapshots";
    if(!fs::create_directory(source) || !fs::create_directory(snapshots)) return 3;
    // Known vectors independent of the recovery manifest.
    rec::recovery::Sha256 hash;
    if(hash.digest()!="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") return 4;
    hash.update(std::span<const char>("abc",3));
    if(hash.digest()!="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") return 5;

    constexpr unsigned rate=44100;
    constexpr std::uint64_t first=739, total=44101;
    constexpr std::size_t block=rec::StemTake::maxFrames;
    std::array<float,block> raw{},dry{},wetL{},wetR{},mixL{},mixR{};
    raw.fill(alternate ? -.25f : .25f); dry.fill(-.125f); wetL.fill(.5f); wetR.fill(-.5f);
    mixL.fill(.125f); mixR.fill(.375f);
    {
        rec::StemTake take(source/"never-finalized",{rate,first,{true,true,true,true},true});
        for(std::uint64_t offset=0;offset<total;) {
            const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(block,total-offset));
            const auto prefix=[&](const auto& row){return rec::Samples(row.data(),count);};
            if(!take.push({first+offset,count,prefix(raw),prefix(dry),
                           {prefix(wetL),prefix(wetR)},{prefix(mixL),prefix(mixR)}})
                || take.drain()!=rec::TakeStatus::capturing) return 6;
            offset+=count;
        }
        // The writer is quiescent; the copy is the deterministic simulated
        // crash state. RAII later removes only the writer's own live stage.
        unsigned found=0;
        for(const auto& entry:fs::directory_iterator(source)) {
            if(!entry.path().filename().string().starts_with(".voxgleam-take-")) return 7;
            const auto snapshot=snapshots/entry.path().filename();
            fs::copy(entry.path(),snapshot,fs::copy_options::recursive);
            std::cout<<snapshot.filename().string()<<'\n';
            ++found;
        }
        if(found!=1) return 8;
    }
    return fs::is_empty(source)?0:9;
}
