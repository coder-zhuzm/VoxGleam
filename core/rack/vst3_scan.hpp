#pragma once
#include "core/rack/vst3_scan_protocol.hpp"
#include <chrono>
#include <limits>
#include <memory>
#include <random>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__) || defined(__APPLE__)
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char** environ;
#endif
#endif

namespace voxgleam::rack::scan {
enum class Status {
    queued,busy,invalidPath,spawnFailed,exhausted,listed,empty,invalidReply,failed,timeout,cancelled,
    quarantined,staleRetry,quarantineFull
};
struct Quarantine {
    Ticket lastAttempt{}; // includes a cancelled retry: its original confirmation is spent
    Status reason{};      // last failure, preserved when a retry is cancelled
};
constexpr std::size_t maxQuarantined=64;
struct Start { Status status{}; Ticket ticket{}; };
struct Completed { Ticket ticket{}; Status status{}; std::vector<Class> classes; };

namespace detail {
#ifdef _WIN32
// Windows CRT quoting only, never cmd.exe. The executable is also passed
// separately to CreateProcessW.
inline std::wstring quote(const std::wstring& arg) {
    std::wstring out(1,L'"');
    std::size_t slashes=0;
    for (auto c:arg) {
        if (c==L'\\') { ++slashes; continue; }
        out.append(c==L'"'?2*slashes+1:slashes,L'\\');
        slashes=0; out.push_back(c);
    }
    out.append(2*slashes,L'\\');
    return out+L'"';
}
#endif

class Child final {
public:
    Child()=default;
    ~Child() { close(true); }
    Child(const Child&)=delete;
    Child& operator=(const Child&)=delete;
    bool start(const fs::path& worker,const fs::path& module,const fs::path& reply,Ticket ticket) {
#ifdef _WIN32
        auto args=quote(worker.native())+L" --scan "+std::to_wstring(ticket)+
                  L" "+quote(module.native())+L" "+quote(reply.native());
        job_=CreateJobObjectW(nullptr,nullptr);
        if (!job_) return false;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job_,JobObjectExtendedLimitInformation,&limits,sizeof(limits))) return false;
        STARTUPINFOW si{};
        si.cb=sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(worker.c_str(),args.data(),nullptr,nullptr,FALSE,
                            CREATE_SUSPENDED|CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)) return false;
        process_=pi.hProcess;
        const bool started=AssignProcessToJobObject(job_,process_) && ResumeThread(pi.hThread)!=DWORD(-1);
        CloseHandle(pi.hThread);
        if (!started) TerminateProcess(process_,2); // may not be in our job
        return started;
#elif defined(__linux__) || defined(__APPLE__)
        auto w=worker.native(),m=module.native(),r=reply.native(),t=std::to_string(ticket);
        char mode[]="--scan";
        std::array<char*,6> argv{w.data(),mode,t.data(),m.data(),r.data(),nullptr};
        posix_spawnattr_t attrs;
        posix_spawn_file_actions_t files;
        if (posix_spawnattr_init(&attrs)) return false;
        if (posix_spawn_file_actions_init(&files)) {posix_spawnattr_destroy(&attrs); return false;}
        short flags=POSIX_SPAWN_SETPGROUP;
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
        flags|=POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        bool ready=!posix_spawnattr_setflags(&attrs,flags) && !posix_spawnattr_setpgroup(&attrs,0);
        for (int fd=0;fd<3 && ready;++fd)
            ready=!posix_spawn_file_actions_addopen(&files,fd,"/dev/null",fd==0?O_RDONLY:O_WRONLY,0);
#if defined(__linux__) && defined(__GLIBC__)
#if __GLIBC_PREREQ(2,34)
        ready=ready && !posix_spawn_file_actions_addclosefrom_np(&files,3);
#else
        ready=false;
#endif
#elif !defined(POSIX_SPAWN_CLOEXEC_DEFAULT)
        ready=false;
#endif
#ifdef __APPLE__
        char** env=*_NSGetEnviron();
#else
        char** env=environ;
#endif
        pid_t child{};
        const bool started=ready && !posix_spawn(&child,w.c_str(),&files,&attrs,argv.data(),env);
        posix_spawn_file_actions_destroy(&files);
        posix_spawnattr_destroy(&attrs);
        if (started) pid_=child;
        return started;
#else
        (void)worker; (void)module; (void)reply; (void)ticket;
        return false;
#endif
    }
    void terminate() noexcept {
#ifdef _WIN32
        if (job_) TerminateJobObject(job_,2);
#elif defined(__linux__) || defined(__APPLE__)
        if (pid_>0) { ::kill(-pid_,SIGKILL); ::kill(pid_,SIGKILL); }
#endif
    }
    void shutdown() noexcept { close(true); }
    std::optional<bool> poll() noexcept {
#ifdef _WIN32
        if (!process_) return false;
        const auto wait=WaitForSingleObject(process_,0);
        if (wait==WAIT_TIMEOUT) return {};
        DWORD code=1;
        const bool ok=wait==WAIT_OBJECT_0 && GetExitCodeProcess(process_,&code) && code==0;
        close(false); return ok;
#elif defined(__linux__) || defined(__APPLE__)
        if (pid_<=0) return false;
        siginfo_t info{};
        if (::waitid(P_PID,static_cast<id_t>(pid_),&info,WEXITED|WNOHANG|WNOWAIT)<0) {
            if (errno==EINTR) return {};
            // App owns reaping. If already reaped externally, do not signal
            // a PID that could have been recycled.
            pid_=0;
            return false;
        }
        if (!info.si_pid) return {};
        const bool ok=info.si_code==CLD_EXITED && info.si_status==0;
        close(true); // Reap only after killing ordinary descendants.
        return ok;
#else
        return false;
#endif
    }
private:
    void close(bool kill) noexcept {
#ifdef _WIN32
        if (kill) {
            terminate();
            if (process_) WaitForSingleObject(process_,INFINITE);
        }
        if (job_) CloseHandle(std::exchange(job_,nullptr));
        if (process_) CloseHandle(std::exchange(process_,nullptr));
#elif defined(__linux__) || defined(__APPLE__)
        if (pid_<=0) return;
        if (kill) terminate();
        int status{};
        while (::waitpid(pid_,&status,0)<0 && errno==EINTR) {}
        pid_=0;
#else
        (void)kill;
#endif
    }
#ifdef _WIN32
    HANDLE job_{}, process_{};
#elif defined(__linux__) || defined(__APPLE__)
    pid_t pid_{};
#endif
};

inline fs::path workspace(const fs::path& root) {
    if (!root.is_absolute()) return {};
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(root,ec)) || ec) return {};
    auto dir=fs::canonical(root,ec);
    if (ec) return {};
#if defined(__linux__) || defined(__APPLE__)
    auto pattern=(dir/"vgscan-XXXXXX").native();
    if (auto* made=::mkdtemp(pattern.data())) return fs::path(made);
#else
    std::random_device rnd;
    for (int i=0;i<8;++i) {
        auto p=dir/("vgscan-"+std::to_string(rnd())+"-"+std::to_string(rnd()));
        if (fs::create_directory(p,ec)) return p;
        if (ec && ec!=std::errc::file_exists) break;
    }
#endif
    return {};
}
}

// Process fault isolation, NOT a security sandbox. Scanned plug-ins run with
// this local user's permissions. Explicitly approved modules only; never load
// one from a scene, search the machine, or turn the result into an allow-list.
// Use one serialized non-GUI/non-audio owner and an app-owned worker path and
// private response root. Poll periodically; late results are discarded.
class Coordinator final {
    using Clock=std::chrono::steady_clock;
    struct Hold { fs::path module; Quarantine record; };
    struct Job {
        fs::path module;
        std::size_t slot{};
        Ticket ticket{};
        Clock::time_point deadline;
        std::optional<Status> ended;
        fs::path dir;
        detail::Child child;
        ~Job() {
            child.shutdown(); // also used at app shutdown, outside GUI/audio
            if (dir.empty()) return;
            std::error_code ignored;
            if (fs::is_directory(fs::symlink_status(dir,ignored))) fs::remove(dir/resultName,ignored);
            fs::remove(dir,ignored); // deliberately not recursive
        }
    };
public:
    Coordinator(fs::path worker,fs::path root):worker_(std::move(worker)),root_(std::move(root)) {}
    // Keep one Coordinator for the scan session. Quarantine is scoped to
    // precisely this selected path, not a vendor, class, or binary identity.
    // It is neither persistent nor a substitute for independent approval.
    [[nodiscard]] std::optional<Quarantine> quarantine(const fs::path& module) const noexcept {
        const auto i=slotFor(module);
        if (i==holds_.size() || module.empty()) return {};
        return holds_[i].record;
    }
    [[nodiscard]] Start start(const fs::path& module,std::chrono::milliseconds timeout=std::chrono::seconds(10)) {
        return queue(module,timeout,{});
    }
    // Only after explicit confirmation against a current quarantine record
    // from this owner. A successful scan does not grant permission to load.
    [[nodiscard]] Start retry(const fs::path& module,Ticket lastAttempt,
                              std::chrono::milliseconds timeout=std::chrono::seconds(10)) {
        return queue(module,timeout,lastAttempt);
    }
    bool cancel(Ticket id) noexcept {
        if (!job_ || id!=job_->ticket || job_->ended) return false;
        stop(Status::cancelled); return true;
    }
    std::optional<Completed> poll(Ticket id) {
        if (!job_ || id!=job_->ticket) return {};
        if (!job_->ended && Clock::now()>=job_->deadline) stop(Status::timeout);
        auto exited=job_->child.poll();
        if (!exited) return {};
        auto finished=std::move(job_);
        auto& hold=holds_[finished->slot];
        if (finished->ended==Status::cancelled) {
            if (!hold.module.empty()) hold.record.lastAttempt=id;
            return Completed{id,Status::cancelled,{}};
        }
        if (!finished->ended && *exited) {
            if (auto classes=wire::read(finished->dir/resultName,id)) {
                hold={};
                return Completed{id,classes->empty()?Status::empty:Status::listed,std::move(*classes)};
            }
        }
        const auto failure=finished->ended.value_or(*exited?Status::invalidReply:Status::failed);
        hold={std::move(finished->module),{id,failure}};
        return Completed{id,failure,{}};
    }
private:
    std::size_t slotFor(const fs::path& module) const noexcept {
        for (std::size_t i=0;i<holds_.size();++i) if (holds_[i].module==module) return i;
        return holds_.size();
    }
    Start queue(const fs::path& module,std::chrono::milliseconds timeout,std::optional<Ticket> retryOf) {
        if (job_) return {Status::busy};
        std::error_code ec;
        if (!wire::explicitModule(module) || !worker_.is_absolute() ||
            !fs::is_regular_file(fs::symlink_status(worker_,ec)) || ec ||
            timeout<std::chrono::milliseconds(10) || timeout>std::chrono::minutes(1))
            return {Status::invalidPath};
        auto slot=slotFor(module);
        if (retryOf) {
            if (slot==holds_.size() || *retryOf!=holds_[slot].record.lastAttempt) return {Status::staleRetry};
        } else {
            if (slot!=holds_.size()) return {Status::quarantined};
            // Never discard an older failure to make space for a new module.
            slot=slotFor({});
            if (slot==holds_.size()) return {Status::quarantineFull};
        }
        if (!next_) return {Status::exhausted};
        auto job=std::make_unique<Job>();
        job->module=module;
        job->slot=slot;
        job->ticket=next_;
        next_=next_==std::numeric_limits<Ticket>::max()?0:next_+1;
        job->dir=detail::workspace(root_);
        if (job->dir.empty() || !job->child.start(worker_,module,job->dir/resultName,job->ticket))
            return {Status::spawnFailed};
        job->deadline=Clock::now()+timeout;
        auto id=job->ticket;
        job_=std::move(job);
        return {Status::queued,id};
    }
    void stop(Status end) noexcept {
        job_->ended=end; job_->child.terminate();
    }
    std::array<Hold,maxQuarantined> holds_{};
    fs::path worker_,root_;
    Ticket next_{1};
    std::unique_ptr<Job> job_;
};
}
