#include "sealed_raw_snapshot.hpp"
#include <cstdlib>
#include <iostream>

namespace rec = voxgleam::recording;
namespace raw = rec::raw_input;
namespace handoff = rec::completed_raw_handoff;
namespace fs = std::filesystem;
using Fd = rec::native_capture_destination::detail::Fd;
void check(bool condition, unsigned line) {
    if (!condition) { std::cerr << "failure at line " << line << '\n'; std::exit(1); }
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), __LINE__)

struct Fixture {
    raw::Take take;
    Fd dir, file;
    fs::path directory;
    raw::Finished done;
    handoff::Scope scope;
    std::string sha;
    explicit Fixture(const fs::path& root, unsigned rate = 48000) : directory(root/"take") {
        CHECK(fs::create_directory(root));
        CHECK(::chmod(root.c_str(), 0700) == 0);
        // Existing writer emits its own exact PCM. Precompute the expected
        // nine bytes from the known synthetic samples without reading the WAV.
        const std::array<char,9> pcm{0,0,32,0,0,static_cast<char>(224),0,0,64};
        rec::recovery::Sha256 hash;
        hash.update(pcm);
        sha = hash.digest();
        raw::Choice chosen{11,12,13,rate,1,0};
        raw::Observation verified{chosen,true,true,true};
        const auto lease = take.reserve(chosen,verified,true);
        scope = {2,3,lease,4};
        CHECK(lease && take.prepared(lease,verified) && take.start(lease,directory,verified));
        const std::array<float,3> samples{.25f,-.25f,.5f};
        const std::array<rec::Samples,1> input{samples};
        CHECK(take.feed(lease,{11,12,20,input,true,false}) == raw::Feed::queued);
        take.service(lease);
        // Fixture knows the uniquely created staging tree under its empty,
        // private root; the production writer would retain these descriptors
        // itself. Neither is opened by final pathname after completion.
        fs::path staging;
        for (const auto& entry : fs::directory_iterator(root)) {
            CHECK(staging.empty() && entry.is_directory());
            staging = entry.path();
        }
        CHECK(!staging.empty() && ::chmod(staging.c_str(), 0700) == 0);
        dir.reset(::open(staging.c_str(), O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
        CHECK(dir);
        file.reset(::openat(dir.get(), "raw.wav", O_RDONLY|O_CLOEXEC|O_NOFOLLOW));
        CHECK(file);
        CHECK(!handoff::Seal::pin(scope,raw::Drain::unknown,{},rate,sha,dir.get(),file.get()));
        CHECK(take.stop(lease));
        CHECK(take.feed(lease,{11,12,23,input,true,false}) == raw::Feed::stopBoundary);
        const auto finished = take.close(lease,raw::Drain::closedAndDrained);
        CHECK(finished && finished->writer.status == rec::TakeStatus::published);
        done = *finished;
    }
    [[nodiscard]] auto pin(unsigned rate = 48000) const {
        return handoff::Seal::pin(scope,raw::Drain::closedAndDrained,done,rate,sha,dir.get(),file.get());
    }
    [[nodiscard]] handoff::Current current() const { return {scope,true,true}; }
    [[nodiscard]] fs::path rawPath() const { return directory/"raw.wav"; }
    void overwriteAt(off_t at, char byte) const {
        Fd w(::openat(dir.get(),"raw.wav",O_WRONLY|O_CLOEXEC|O_NOFOLLOW));
        CHECK(w && ::pwrite(w.get(), &byte, 1, at) == 1);
    }
};

int main(int argc,char** argv) {
    CHECK(argc == 2);
    const fs::path root = fs::canonical(argv[1]);
    {
        Fixture a(root/"positive");
        auto seal = a.pin();
        CHECK(seal && !seal->snapshot(false,[&]{ return a.current(); }));
        // Verify the seal owns its duplicate handles after original release.
        CHECK(a.file.close() && a.dir.close());
        auto snap = seal->snapshot(true,[&]{ return a.current(); });
        CHECK(snap && snap->frames() == 3 && snap->rate() == 48000 && snap->wavBytes().size() == 54);
        CHECK(!seal->snapshot(true,[&]{ return a.current(); }));
        fs::remove(a.rawPath());
        CHECK(snap->wavBytes()[46] == 32); // immutable view: no late path read
    }
    {
        Fixture a(root/"44100",44100);
        auto seal = a.pin(44100);
        CHECK(seal);
        const auto snap = seal->snapshot(true,[&]{ return a.current(); });
        CHECK(snap && snap->rate() == 44100);
    }
    {
        Fixture a(root/"receipt");
        auto wrong = a.done;
        ++wrong.lease;
        CHECK(!handoff::Seal::pin(a.scope,raw::Drain::closedAndDrained,wrong,48000,a.sha,a.dir.get(),a.file.get()));
        wrong = a.done;
        wrong.writer.status = rec::TakeStatus::writeFailed;
        CHECK(!handoff::Seal::pin(a.scope,raw::Drain::closedAndDrained,wrong,48000,a.sha,a.dir.get(),a.file.get()));
        wrong = a.done;
        wrong.kind = raw::RecordingKind::rawAndPrintedVocal;
        CHECK(!handoff::Seal::pin(a.scope,raw::Drain::closedAndDrained,wrong,48000,a.sha,a.dir.get(),a.file.get()));
        CHECK(!handoff::Seal::pin(a.scope,raw::Drain::closedAndDrained,a.done,48000,"",a.dir.get(),a.file.get()));
        Fd writable(::openat(a.dir.get(),"raw.wav",O_WRONLY|O_CLOEXEC|O_NOFOLLOW));
        CHECK(writable && !handoff::Seal::pin(a.scope,raw::Drain::closedAndDrained,a.done,48000,a.sha,a.dir.get(),writable.get()));
    }
    {
        Fixture a(root/"stale");
        for (const auto m : {&handoff::Scope::owner,&handoff::Scope::intent,&handoff::Scope::lease,&handoff::Scope::analysisContext}) {
            auto seal = a.pin();
            auto state = a.current();
            ++(state.scope.*m);
            CHECK(seal && !seal->snapshot(true,[&]{ return state; }));
        }
        auto seal = a.pin();
        auto state = a.current(); state.inputAndWriterDrained = false;
        CHECK(seal && !seal->snapshot(true,[&]{ return state; }));
        seal.reset();
        auto cancelled = a.pin();
        std::stop_source stop; stop.request_stop();
        CHECK(cancelled && !cancelled->snapshot(true,[&]{ return a.current(); },stop.get_token()));
    }
    {
        Fixture a(root/"replacement");
        auto seal = a.pin();
        fs::rename(a.rawPath(),a.directory/"old.wav");
        fs::copy_file(a.directory/"old.wav",a.rawPath());
        CHECK(!a.pin() && seal && !seal->snapshot(true,[&]{ return a.current(); }));
    }
    {
        Fixture a(root/"symlink");
        auto seal = a.pin();
        fs::rename(a.rawPath(),a.directory/"target.wav");
        fs::create_symlink("target.wav",a.rawPath());
        CHECK(!a.pin() && seal && !seal->snapshot(true,[&]{ return a.current(); }));
    }
    {
        Fixture a(root/"edit");
        auto seal = a.pin();
        const auto mtime = fs::last_write_time(a.rawPath());
        a.overwriteAt(44,42);
        fs::last_write_time(a.rawPath(),mtime);
        CHECK(seal && !seal->snapshot(true,[&]{ return a.current(); }));
        auto fresh = a.pin(); // retained original inode, new stamp, still wrong PCM
        CHECK(fresh && !fresh->snapshot(true,[&]{ return a.current(); }));
    }
    {
        Fixture a(root/"header");
        a.overwriteAt(22,2); // stereo mismatch despite same size and matching PCM
        auto seal = a.pin();
        CHECK(seal && !seal->snapshot(true,[&]{ return a.current(); }));
    }
    {
        Fixture a(root/"readrace");
        auto seal = a.pin();
        int calls = 0;
        CHECK(seal && !seal->snapshot(true,[&]{
            if (++calls == 2) a.overwriteAt(45,55);
            return a.current();
        }));
        CHECK(calls == 2);
    }
    {
        Fixture a(root/"context-race");
        auto seal = a.pin();
        int calls = 0;
        CHECK(seal && !seal->snapshot(true,[&]{
            auto current = a.current();
            if (++calls == 2) current.analysisCanAccept = false;
            return current;
        }));
        CHECK(calls == 2);
    }
    std::cout << "10 sealed raw handoff scenarios passed\n";
}
