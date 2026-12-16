#include "core/use_case/offline.hpp"
#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
#include <thread>

int main(int argc,char** argv) {
    using namespace voxgleam::app;
    using namespace std::chrono_literals;
    if(argc!=5) return 100;
    if (detail::decimalTick(0)!="0" || detail::decimalTick(std::numeric_limits<int64_t>::min())!="-9223372036854775808") return 106;
#if defined(__SIZEOF_INT128__)
    __extension__ using Wide=__int128;
    const Wide wide=(static_cast<Wide>(1)<<100)+7;
    if (detail::decimalTick(wide)!="1267650600228229401496703205383" ||
        detail::decimalTick(-wide)!="-1267650600228229401496703205383") return 107;
#endif
    Request req;
    req.input=argv[1]; req.output=argv[4];
    req.mode=Mode::audition; req.seed=99; req.goal="natural";
    req.range=SampleRange{std::stoull(argv[2]),std::stoull(argv[3])};
    auto info=inspectWav(req.input);
    if(info.totalFrames!=180ULL*info.sampleRate) return 101;
    req.expectedRevision=info.revision;
    ++req.expectedRevision->fileBytes;
    if(execute(req).status!=Status::invalid||std::filesystem::exists(req.output)) return 102;
    req.expectedRevision=info.revision;
    // Cancelling before the job also guards its path from any side effects.
    std::stop_source cancelled; cancelled.request_stop();
    if(execute(req,cancelled.get_token()).status!=Status::cancelled||std::filesystem::exists(req.output))
        return 103;

    // Delay after entering the worker to cover cancellation during audio/analysis.
    auto cancelledOutput=req.output; cancelledOutput += "-cancel";
    auto stopReq=req; stopReq.output=cancelledOutput;
    std::atomic<bool> entered=false;
    Outcome interrupted;
    auto worker=std::jthread([&](std::stop_token token){
        entered=true; interrupted=execute(stopReq,token);
    });
    while(!entered.load()) std::this_thread::yield();
    std::this_thread::sleep_for(4ms);
    worker.request_stop(); worker.join();
    if(interrupted.status!=Status::cancelled||std::filesystem::exists(cancelledOutput))
        return 104;

    // Writers may both finish processing, but only one may publish atomically.
    std::barrier<> gate(2);
    std::array<Outcome,2> results;
    auto writer=[&](std::size_t i) {
        gate.arrive_and_wait();
        results[i]=execute(req);
    };
    std::jthread one(writer,0), two(writer,1);
    one.join(); two.join();
    int ok=0, blocked=0;
    for(auto& r:results) {
        ok+=r.status==Status::success;
        blocked+=r.status==Status::invalid;
    }
    if(ok!=1||blocked!=1||!std::filesystem::is_regular_file(req.output/"levels.json")) {
        std::cerr << results[0].message << "; " << results[1].message << '\n';
        return 105;
    }
    std::cout<<"API source revision, pre/mid-stop and atomic publication passed\n";
}
