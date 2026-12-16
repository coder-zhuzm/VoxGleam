#include "core/recording/stem_take.hpp"
#include <cstdio>
#include <cstdlib>
#include <new>
#include <random>
#include <stdexcept>
#include <string_view>
#include <thread>
#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#endif

using namespace voxgleam::recording;
namespace fs = std::filesystem;
namespace {
thread_local bool watching{};
thread_local unsigned allocations{};
void* allocate(std::size_t n) {
    if (watching) ++allocations;
    if (auto* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void check(bool condition, const char* why) {
    if (!condition) throw std::runtime_error(why);
}
struct Scratch {
    fs::path path = fs::temp_directory_path() /
        ("vg-stem-test-" + std::to_string(std::random_device{}()));
    Scratch() { check(fs::create_directory(path), "reserve test directory"); }
    ~Scratch() { std::error_code e; fs::remove_all(path, e); }
};
constexpr Tracks all{true, true, true, true};
constexpr std::uint64_t base = (1ull << 33) + 29;
constexpr TakeConfig config{48000, base, all};
constexpr std::size_t frames = 8193;
constexpr std::array names{"raw.wav","dry.wav","wet.wav","mix.wav"};

// The unshifted mono tap is intentionally not the aligned dry. All other
// signals have the same impulse index but different signs/levels and tails.
float source(unsigned channel, std::size_t frame) {
    if (frame == (channel == 0 ? 251u : 257u)) {
        constexpr float pulse[]{-1.f,.875f,-.75f,.625f,.5f,-.375f};
        return pulse[channel];
    }
    return float(int((frame * 113u + channel * 1301u) % 8192u) - 4096) / 8388608.f;
}
struct Fixture {
    std::array<std::array<float,StemTake::maxFrames>,6> audio{};
    Taps block(std::size_t start, std::size_t n) {
        for (unsigned c = 0; c < audio.size(); ++c)
            for (std::size_t i = 0; i < n; ++i) audio[c][i] = source(c,start+i);
        auto tap = [&](unsigned c) { return Samples(audio[c]).first(n); };
        return {base+start,n,tap(0),tap(1),{tap(2),tap(3)},{tap(4),tap(5)}};
    }
};

void verify(const fs::path& dir, unsigned rate, std::size_t n) {
    unsigned channel = 0;
    for (unsigned i = 0; i < names.size(); ++i) {
        voxgleam::app::detail::WavSource wav(dir / names[i]);
        const auto width = i < 2 ? 1u : 2u;
        const auto bytes = 3 * width * n;
        check(wav.info.sampleRate == rate && wav.info.format == 1 &&
              wav.info.bits == 24 && wav.info.channels == width &&
              wav.info.totalFrames == n && wav.info.revision.fileBytes == 44 + bytes + (bytes & 1u),
              "PCM24 format, size or odd RIFF padding");
        for (unsigned c = 0; c < width; ++c) {
            const auto decoded = wav.decode({0,n},{},c);
            for (std::size_t j = 0; j < n; ++j)
                check(decoded.samples[j] == source(channel,j), "shift, lost samples or crosstalk");
            ++channel;
        }
    }
}

void record(const fs::path& dir, unsigned rate) {
    StemTake take(dir,{rate,base,all});
    check(take.status() == TakeStatus::capturing, "could not open test take");
    Fixture f;
    std::size_t cursor = 0;
    constexpr std::array<std::size_t,6> sizes{128,256,1,2048,257,128};
    for (unsigned i = 0; cursor < frames; ++i) {
        const auto n = std::min(sizes[i % sizes.size()], frames - cursor);
        auto taps = f.block(cursor,n);
        watching = true;
        const bool accepted = take.push(taps);
        watching = false;
        check(accepted && allocations == 0, "producer rejected or allocated");
        for (auto& ch : f.audio) ch.fill(.1f); // callback buffer is immediately reusable
        cursor += n;
        if (i % 4 == 3) check(take.drain() == TakeStatus::capturing, "worker write");
        check(!fs::exists(dir), "published a partial take");
    }
    const auto r = take.finish(base + frames);
    check(r.status == TakeStatus::published && r.frames == frames &&
          r.clippedSamples == std::array<std::uint64_t,4>{}, "finalize");
    check(!take.push(f.block(0,1)) && take.cancel().status == TakeStatus::published,
          "published file is immutable");
    verify(dir,rate,frames);
}

void subset(const fs::path& dir) {
    StemTake take(dir,{44100,0,{false,false,true,false}});
    const std::array<float,3> left{1.f, -2.f, 0.f}, right{-1.f,2.f,.5f};
    check(take.push({0,3,{},{},{left,right},{}}), "selected taps only");
    auto report = take.finish(3);
    check(report.status == TakeStatus::published && report.clippedSamples[2] == 2,
          "clipping was not reported");
    check(!fs::exists(dir / "raw.wav") && !fs::exists(dir / "dry.wav") &&
          !fs::exists(dir / "mix.wav"), "unselected tap written");
    voxgleam::app::detail::WavSource wet(dir / "wet.wav");
    const auto l = wet.decode({0,3},{},0).samples, r = wet.decode({0,3},{},1).samples;
    constexpr auto max = 8388607.f / 8388608.f;
    check(l[0] == max && l[1] == -1.f && r[0] == -1.f && r[1] == max && r[2] == .5f,
          "PCM24 saturation or stereo order");
}

void faultTests(const fs::path& root) {
    Fixture f;
    const auto dest = root / "failed";
    auto rejected = [&](TakeReport r, TakeStatus why) {
        check(r.status == why && r.frames == 0, "wrong terminal error");
        check(!fs::exists(dest), "failed take was published");
    };
    {
        StemTake take(dest,{32000,base,all});
        rejected(take.finish(base), TakeStatus::badConfig);
        StemTake none(dest,{44100,base,{}});
        rejected(none.finish(base), TakeStatus::badConfig);
        StemTake missing(root/"absent"/"take",config);
        rejected(missing.finish(base), TakeStatus::openFailed);
    }
    {
        StemTake take(dest,config);
        rejected(take.finish(base), TakeStatus::noFrames);
    }
    {
        StemTake take(dest,config);
        check(take.push(f.block(0,128)), "first block");
        auto taps = f.block(128,128); taps.mix.right = {};
        check(!take.push(taps), "missing channel");
        rejected(take.finish(base+128),TakeStatus::invalidBlock);
    }
    {
        StemTake take(dest,config);
        check(!take.push(f.block(1,128)), "dropped first frame");
        rejected(take.finish(base),TakeStatus::frameGap);
    }
    {
        StemTake take(dest,config);
        check(take.push(f.block(0,128)), "initial data");
        rejected(take.finish(base+129),TakeStatus::frameGap);
    }
    {
        StemTake take(dest,config);
        auto b = f.block(0,128);
        f.audio[5][127] = std::numeric_limits<float>::quiet_NaN();
        check(take.push(b) && take.drain() == TakeStatus::nonFinite, "bad fourth file not observed");
        check(!take.push(f.block(128,128)), "producer ignored worker failure");
        rejected(take.finish(base+128),TakeStatus::nonFinite);
    }
    {
        StemTake take(dest,config);
        for (unsigned i = 0; i < StemTake::queueBlocks; ++i)
            check(take.push(f.block(i * 128,128)), "queue capacity");
        check(!take.push(f.block(StemTake::queueBlocks * 128,128)) &&
              take.status() == TakeStatus::queueFull, "bounded backpressure");
        rejected(take.finish(base+StemTake::queueBlocks * 128),TakeStatus::queueFull);
    }
    {
        StemTake take(dest,config);
        check(take.push(f.block(0,128)), "cancel setup");
        take.drain();
        rejected(take.cancel(),TakeStatus::cancelled);
    }
    {
        StemTake take(dest,config);
        check(take.push(f.block(0,128)), "abandon setup");
        take.drain(); // no finish()
    }
    check(fs::is_empty(root), "incomplete batch left published files or staging");
}

void collision(const fs::path& dir) {
    Fixture f;
    StemTake early(dir,config), other(dir,config);
    check(early.push(f.block(0,9)) && other.push(f.block(0,10)), "race setup");
    check(other.finish(base+10).status == TakeStatus::published, "winner");
    check(early.finish(base+9).status == TakeStatus::destinationExists,
          "late publisher replaced existing take");
    StemTake last(dir,config);
    check(last.status() == TakeStatus::destinationExists, "overwrote existing output at open");
    verify(dir,48000,10);
}

void threaded(const fs::path& dir) {
    constexpr unsigned blocks = 4096, size = 16;
    StemTake take(dir,config);
    // Deterministic fixture backpressure outside the tested callback: at most
    // eight outstanding slots even on heavily oversubscribed test machines.
    std::atomic<unsigned> submitted{}, drained{};
    std::atomic<bool> done{};
    std::jthread writer([&] {
        while (!done.load() && take.status() == TakeStatus::capturing) {
            const auto n = submitted.load();
            take.drain();
            drained.store(n);
            std::this_thread::yield();
        }
    });
    Fixture f;
    bool ok = true;
    for (unsigned i = 0; i < blocks; ++i) {
        while (i - drained.load() >= 8 && take.status() == TakeStatus::capturing)
            std::this_thread::yield();
        const auto b = f.block(i * size,size);
        watching = true;
        ok = take.push(b);
        watching = false;
        if (!ok) break;
        submitted.store(i + 1);
    }
    done.store(true);
    writer.join();
    check(ok && allocations == 0 && take.finish(base + blocks * size).status == TakeStatus::published,
          "cross-thread producer/consumer");
    verify(dir,48000,blocks * size);
}

#ifndef _WIN32
void shortWrite(const fs::path& dir) {
    // Only this test process is restricted, not the host/disk. A mono stem
    // fits, a stereo stem does not. On iostream buffering either write() or
    // close() may be the first operation to report the error.
    rlimit limit{};
    check(getrlimit(RLIMIT_FSIZE,&limit) == 0, "getrlimit");
    limit.rlim_cur = 8192;
    check(std::signal(SIGXFSZ,SIG_IGN) != SIG_ERR && setrlimit(RLIMIT_FSIZE,&limit) == 0,
          "set process file limit");
    StemTake take(dir,config);
    Fixture f;
    check(take.push(f.block(0,2048)), "short-write setup");
    const auto r = take.finish(base+2048);
    check(r.status == TakeStatus::writeFailed && r.frames == 0 && !fs::exists(dir) &&
          fs::is_empty(dir.parent_path()), "partial recording survived write failure");
    std::puts("PASS real short-write fault: 8192-byte process limit, no published take");
}
#endif
} // namespace

// Checks ordinary C++ allocations on the producer, not OS/host allocations.
void* operator new(std::size_t n) { return allocate(n); }
void* operator new[](std::size_t n) { return allocate(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

int main(int argc, char** argv) try {
    Scratch root;
#ifndef _WIN32
    if (argc == 2 && std::string_view(argv[1]) == "--short-write") {
        shortWrite(root.path / "fault");
        return 0;
    }
#endif
    if (argc == 3 && std::string_view(argv[1]) == "--fixture") {
        record(argv[2],48000);
        return 0;
    }
    check(argc == 1,"unexpected arguments");
    faultTests(root.path);
    record(root.path / "44100",44100);
    record(root.path / "48000",48000);
    subset(root.path / "only-wet");
    collision(root.path / "race");
    threaded(root.path / "threaded");
    std::puts("PASS PCM24 44.1/48 kHz; raw/dry/wet/mix, selected stems, 4096 SPSC blocks, "
              "zero observed producer new calls, overflow/gap/write guards, atomic no-replace");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"FAIL: %s\n",e.what());
    return 1;
}
