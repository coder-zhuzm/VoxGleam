// Standalone Linux/glibc engineering proof, not an application entry point.
// g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -pthread this.cpp -o proof
// Run with no arguments. There are no media files, codec, devices, path
// inputs, third-party executable, or runtime registration in this proof.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#if !defined(__linux__)
#error "This POSIX lifecycle proof uses Linux /proc/self/exe and closefrom spawn actions"
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <exception>
#include <fcntl.h>
#include <future>
#include <limits>
#include <optional>
#include <poll.h>
#include <spawn.h>
#include <span>
#include <stdexcept>
#include <string_view>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace {
using namespace std::chrono_literals;
using Clock=std::chrono::steady_clock;
constexpr char childFlag[]="--synthetic-worker-proof-v1";
constexpr int childIn=3,childOut=4,leakSentinel=40;
constexpr std::uint64_t requestMagic=0x31514756u,replyMagic=0x31524756u;
constexpr std::uint64_t version=1;
constexpr std::size_t requestBytes=32,replyBytes=24;
constexpr std::array<std::uint8_t,7> testData{3,5,17,23,32,61,99};
// There is no arbitrary caller-controlled work or media. Modes are fixed
// test behaviours reachable only through the inherited synthetic protocol.
enum class Mode : std::uint8_t { ok,slow,hung,shortReply,largeReply,crash,nonZero,stale,wrongVersion };
enum class Outcome { ok,timeout,cancelled,oversize,shortReply,childSignal,childFailed,badTicket,badReply,ioError };
using Request=std::array<std::uint8_t,requestBytes>;
using Reply=std::array<std::uint8_t,replyBytes>;

void require(bool ok,const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}
void put(std::span<std::uint8_t> out,std::size_t at,std::uint64_t value,unsigned n) {
    for (unsigned i=0;i<n;++i) out[at+i]=static_cast<std::uint8_t>(value>>(i*8));
}
std::uint64_t get(std::span<const std::uint8_t> in,std::size_t at,unsigned n) {
    std::uint64_t n64=0;
    for (unsigned i=0;i<n;++i) n64|=static_cast<std::uint64_t>(in[at+i])<<(i*8);
    return n64;
}
std::uint64_t checksum(std::span<const std::uint8_t> data) {
    std::uint64_t sum=14695981039346656037ULL;
    for (const auto b:data) { sum^=b; sum*=1099511628211ULL; }
    return sum;
}
Request makeRequest(std::uint64_t ticket,Mode mode) {
    Request raw{};
    put(raw,0,requestMagic,4); put(raw,4,version,2); put(raw,6,raw.size(),2);
    put(raw,8,ticket,8); put(raw,16,static_cast<std::uint8_t>(mode),1);
    for (std::size_t i=0;i<testData.size();++i) raw[17+i]=testData[i];
    return raw;
}
Reply makeReply(std::uint64_t ticket,std::span<const std::uint8_t> input,bool versionGood) {
    Reply raw{};
    put(raw,0,replyMagic,4); put(raw,4,versionGood?version:version+1,2); put(raw,6,raw.size(),2);
    put(raw,8,ticket,8); put(raw,16,checksum(input),8);
    return raw;
}
bool pipeFd(int fd) {
    struct stat info{};
    return ::fstat(fd,&info)==0 && S_ISFIFO(info.st_mode);
}
bool readExactRequest(Request& raw) {
    for (std::size_t got=0;got<raw.size();) {
        const auto n=::read(childIn,raw.data()+got,raw.size()-got);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return false;
        got+=static_cast<std::size_t>(n);
    }
    std::uint8_t surplus{};
    for (;;) {
        const auto n=::read(childIn,&surplus,1);
        if (n<0 && errno==EINTR) continue;
        return n==0;
    }
}
bool writeReply(std::span<const std::uint8_t> data) {
    while (!data.empty()) {
        const auto n=::write(childOut,data.data(),data.size());
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return false;
        data=data.subspan(static_cast<std::size_t>(n));
    }
    return true;
}
[[noreturn]] void worker() {
    const struct rlimit noCore{0,0};
    if (::setrlimit(RLIMIT_CORE,&noCore)!=0 || !pipeFd(childIn) || !pipeFd(childOut)) ::_exit(31);
    // Proof that the deliberate non-CLOEXEC synthetic sentinel did not leak.
    if (::fcntl(leakSentinel,F_GETFD)!=-1 || errno!=EBADF) ::_exit(39);
    Request raw{};
    if (!readExactRequest(raw)) ::_exit(32);
    const auto payload=std::span(raw).subspan(17,testData.size());
    const auto unused=std::span(raw).subspan(24);
    const auto ticket=get(raw,8,8);
    if (get(raw,0,4)!=requestMagic || get(raw,4,2)!=version || get(raw,6,2)!=raw.size() ||
        !ticket || raw[16]>static_cast<std::uint8_t>(Mode::wrongVersion) ||
        std::memcmp(payload.data(),testData.data(),testData.size())!=0 ||
        get(unused,0,8)!=0) ::_exit(33);
    const auto mode=static_cast<Mode>(raw[16]);
    const auto reply=makeReply(mode==Mode::stale?ticket-1:ticket,payload,mode!=Mode::wrongVersion);
    if (mode==Mode::slow) std::this_thread::sleep_for(350ms);
    if (mode==Mode::hung) {
        if (!writeReply(std::span(reply).first(5))) ::_exit(34);
        for (;;) ::pause();
    }
    if (mode==Mode::crash) {
        ::raise(SIGSEGV); // Synthetic process failure; no core dump.
        ::_exit(35);
    }
    if (mode==Mode::shortReply) ::_exit(writeReply(std::span(reply).first(reply.size()-1))?0:36);
    if (mode==Mode::largeReply) {
        std::array<std::uint8_t,replyBytes+1> oversized{};
        std::memcpy(oversized.data(),reply.data(),reply.size());
        ::_exit(writeReply(oversized)?0:37);
    }
    if (!writeReply(reply)) ::_exit(38);
    ::_exit(mode==Mode::nonZero?7:0);
}

struct Fd {
    int id=-1;
    Fd()=default;
    explicit Fd(int fd) noexcept :id(fd) {}
    Fd(const Fd&)=delete;
    Fd& operator=(const Fd&)=delete;
    Fd(Fd&& other) noexcept :id(std::exchange(other.id,-1)) {}
    ~Fd() { reset(); }
    void reset() noexcept { if (id>=0) (void)::close(std::exchange(id,-1)); }
};
std::array<Fd,2> pipePair() {
    int raw[2]{};
    require(::pipe2(raw,O_CLOEXEC)==0,"could not create proof pipe");
    return {Fd(raw[0]),Fd(raw[1])};
}
void nonblocking(const Fd& fd) {
    const auto current=::fcntl(fd.id,F_GETFL);
    require(current>=0 && ::fcntl(fd.id,F_SETFL,current|O_NONBLOCK)==0,"nonblocking owner pipe unavailable");
}
struct SystemChildOps {
    int observe(pid_t pid,siginfo_t& info) const noexcept {
        return ::waitid(P_PID,static_cast<id_t>(pid),&info,WEXITED|WNOHANG|WNOWAIT);
    }
    int signal(pid_t pid) const noexcept { return ::kill(pid,SIGKILL); }
    pid_t reap(pid_t pid,int& status) const noexcept { return ::waitpid(pid,&status,0); }
};

template<class Ops=SystemChildOps>
class Child {
    enum class Observation { running,exited,unowned,unknown,interrupted };
public:
    explicit Child(pid_t pid,Ops ops={}) :pid_(pid),ops_(std::move(ops)) {}
    Child(const Child&)=delete;
    Child& operator=(const Child&)=delete;
    ~Child() { if (owned_) (void)finish(true); }
    [[nodiscard]] bool exited() {
        const auto current=observe();
        if (current==Observation::unowned) throw std::runtime_error("proof child lost wait ownership");
        if (current==Observation::unknown) throw std::runtime_error("could not establish proof child wait ownership");
        return current==Observation::exited;
    }
    [[nodiscard]] bool finish(bool terminate) noexcept {
        const auto current=observe();
        if (current==Observation::running) {
            // In this stand-alone process the worker is the sole reaper and
            // SIGCHLD is normalized with no auto-reap before starting it.
            // Only a fresh WNOWAIT observation of a still-waitable child
            // permits targeting a numeric PID. No group or descendant claim.
            if (!terminate) return false;
            if (ops_.signal(pid_)<0) {
                if (errno!=ESRCH || observe()!=Observation::exited) return false;
            }
        } else if (current!=Observation::exited) {
            return false; // Not verified: do not signal and do not block in reap.
        }
        pid_t result;
        do { result=ops_.reap(pid_,status_); } while (result<0 && errno==EINTR);
        if (result==pid_ || (result<0 && errno==ECHILD)) owned_=false;
        return result==pid_;
    }
    [[nodiscard]] pid_t id() const noexcept { return pid_; }
    [[nodiscard]] int status() const noexcept { return status_; }

private:
    Observation observe() noexcept {
        if (!owned_) return Observation::unowned;
        for (unsigned attempt=0;attempt<4;++attempt) {
            siginfo_t info{};
            if (ops_.observe(pid_,info)==0) {
                if (info.si_pid==0) return Observation::running;
                if (info.si_pid==pid_) return Observation::exited;
                return Observation::unknown;
            }
            if (errno==ECHILD) {
                // The numeric PID can already have been recycled. Neither the
                // error path nor this object's destructor may signal it.
                owned_=false;
                return Observation::unowned;
            }
            if (errno!=EINTR) return Observation::unknown;
        }
        return Observation::interrupted;
    }
    const pid_t pid_;
    [[no_unique_address]] Ops ops_;
    bool owned_=true;
    int status_{};
};

struct FakeCounts { unsigned observations{},signals{},reaps{}; };
struct NotOwnedOps {
    FakeCounts& counts;
    int error;
    int observe(pid_t pid,siginfo_t& info) const noexcept {
        ++counts.observations;
        if (!error) { info.si_pid=pid+1; return 0; } // unrelated observation, not ownership
        errno=error;
        return -1;
    }
    int signal(pid_t) const noexcept { ++counts.signals; return 0; } // Never a system call.
    pid_t reap(pid_t pid,int&) const noexcept { ++counts.reaps; return pid; }
};

void proveNoUnownedSignal() {
    // No real PIDs or system signals in these injected ownership regressions.
    FakeCounts lostOnExit, lostOnFinish, ambiguous, unrelated;
    {
        Child lost(42,NotOwnedOps{lostOnExit,ECHILD});
        bool failed=false;
        try { (void)lost.exited(); } catch (const std::runtime_error&) { failed=true; }
        require(failed,"ECHILD observation must fail");
    }
    {
        Child lost(42,NotOwnedOps{lostOnFinish,ECHILD});
        require(!lost.finish(true),"ECHILD finish must fail");
    }
    {
        Child unknown(42,NotOwnedOps{ambiguous,EINVAL});
        require(!unknown.finish(true),"unknown wait ownership must fail");
    }
    {
        Child unknown(42,NotOwnedOps{unrelated,0});
        require(!unknown.finish(true),"other PID observation must fail");
    }
    require(lostOnExit.observations==1 && lostOnFinish.observations==1,"ECHILD did not disarm destructor");
    for (const auto& f:{lostOnExit,lostOnFinish,ambiguous,unrelated})
        require(f.observations && !f.signals && !f.reaps,"unproven wait ownership attempted a signal/reap");
    std::puts("PASS synthetic ECHILD/unknown ownership: no signal and no reap");
}

pid_t spawnProofChild(const Fd& input,const Fd& output) {
    // Reserve copies outside slots 3/4 before mapping inherited pipe ends.
    // closefrom prevents the spawned process seeing any other parent FDs.
    Fd in(::fcntl(input.id,F_DUPFD_CLOEXEC,10)),out(::fcntl(output.id,F_DUPFD_CLOEXEC,10));
    require(in.id>=10 && out.id>=10,"could not reserve protocol FDs");
    Fd sentinel(::fcntl(input.id,F_DUPFD,leakSentinel));
    require(sentinel.id==leakSentinel,"could not reserve exact synthetic FD leak sentinel");
    posix_spawn_file_actions_t actions;
    require(::posix_spawn_file_actions_init(&actions)==0,"spawn file actions unavailable");
    const bool fds=::posix_spawn_file_actions_adddup2(&actions,in.id,childIn)==0
        && ::posix_spawn_file_actions_adddup2(&actions,out.id,childOut)==0
        && ::posix_spawn_file_actions_addclosefrom_np(&actions,childOut+1)==0
        && ::posix_spawn_file_actions_addclose(&actions,0)==0
        && ::posix_spawn_file_actions_addclose(&actions,1)==0
        && ::posix_spawn_file_actions_addclose(&actions,2)==0;
    posix_spawnattr_t attr;
    const bool attrReady=::posix_spawnattr_init(&attr)==0;
    sigset_t mask,defaults;
    ::sigemptyset(&mask);
    ::sigemptyset(&defaults);
    ::sigaddset(&defaults,SIGSEGV);
    const bool signals=attrReady && ::posix_spawnattr_setsigmask(&attr,&mask)==0
        && ::posix_spawnattr_setsigdefault(&attr,&defaults)==0
        && ::posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETSIGMASK|POSIX_SPAWN_SETSIGDEF)==0;
    // Linux kernel anchor for this exact current image, not argv[0], a
    // pathname from a user or media, PATH lookup, or an external binary.
    char self[]="/proc/self/exe",name[]="vg-mp3-worker-lifecycle-proof",lang[]="LANG=C";
    char flag[sizeof(childFlag)]{};
    std::memcpy(flag,childFlag,sizeof(flag));
    char* argv[]{name,flag,nullptr};
    char* env[]{lang,nullptr};
    pid_t pid=-1;
    const bool launched=fds && signals && ::posix_spawn(&pid,self,&actions,&attr,argv,env)==0;
    if (attrReady) (void)::posix_spawnattr_destroy(&attr);
    (void)::posix_spawn_file_actions_destroy(&actions);
    require(launched && pid>0,"could not exec the self-only proof child");
    return pid;
}

struct Receipt {
    Outcome outcome{};
    std::uint64_t ticket{};
    std::optional<std::uint64_t> value;
    pid_t pid=-1;
    bool reaped{};
    int status{};
    std::thread::id supervisor;
};
class Owner {
public:
    [[nodiscard]] std::uint64_t next() {
        require(std::this_thread::get_id()==owner_,"only owner can supersede requests");
        const auto previous=ticket_.load(std::memory_order_relaxed);
        require(previous<std::numeric_limits<std::uint64_t>::max(),"generation exhausted");
        ticket_.store(previous+1,std::memory_order_release);
        return previous+1;
    }
    [[nodiscard]] bool current(std::uint64_t ticket) const noexcept {
        return ticket_.load(std::memory_order_acquire)==ticket;
    }
    bool publish(const Receipt& receipt) {
        require(std::this_thread::get_id()==owner_,"workers never publish directly");
        if (!current(receipt.ticket) || receipt.outcome!=Outcome::ok || !receipt.reaped || !receipt.value) return false;
        value_=receipt.value;
        return true;
    }
    [[nodiscard]] std::optional<std::uint64_t> value() const noexcept { return value_; }
private:
    std::atomic<std::uint64_t> ticket_{0};
    const std::thread::id owner_=std::this_thread::get_id();
    std::optional<std::uint64_t> value_;
};

Receipt supervise(const Owner& owner,std::uint64_t ticket,Mode mode,std::chrono::milliseconds budget,
                  std::atomic<std::size_t>& bytesObserved,std::stop_token stop) {
    const auto deadline=Clock::now()+budget;
    const auto early=[&](Outcome reason) {
        return Receipt{reason,ticket,{},-1,false,0,std::this_thread::get_id()};
    };
    if (stop.stop_requested() || !owner.current(ticket)) return early(Outcome::cancelled);
    const auto request=makeRequest(ticket,mode); // immutable, parent-created data
    auto control=pipePair(),reply=pipePair();
    nonblocking(control[1]); nonblocking(reply[0]);
    if (stop.stop_requested() || !owner.current(ticket)) return early(Outcome::cancelled);
    if (Clock::now()>=deadline) return early(Outcome::timeout);
    Child<> child(spawnProofChild(control[0],reply[1]));
    control[0].reset(); reply[1].reset();
    std::array<std::uint8_t,replyBytes+1> payload{};
    std::size_t written=0,received=0;
    bool end=false;
    Outcome status=Outcome::ioError;
    bool terminate=true;
    std::optional<std::uint64_t> value;
    for (;;) {
        if (stop.stop_requested() || !owner.current(ticket)) { status=Outcome::cancelled; break; }
        const auto now=Clock::now();
        if (now>=deadline) { status=Outcome::timeout; break; }
        if (end && child.exited()) { terminate=false; break; }
        const auto remaining=std::chrono::ceil<std::chrono::milliseconds>(deadline-now);
        std::array<struct pollfd,2> p{{{control[1].id,POLLOUT,0},{end?-1:reply[0].id,POLLIN,0}}};
        const auto available=::poll(p.data(),p.size(),static_cast<int>(std::min(remaining,10ms).count()));
        if (available<0) { if (errno==EINTR) continue; break; }
        if ((p[0].revents|p[1].revents)&POLLNVAL) break;
        if (p[0].revents&(POLLOUT|POLLHUP|POLLERR)) {
            const auto n=::write(control[1].id,request.data()+written,request.size()-written);
            if (n>0) written+=static_cast<std::size_t>(n);
            else if (n==0 || (errno!=EINTR && errno!=EAGAIN && errno!=EWOULDBLOCK)) break;
            if (written==request.size()) control[1].reset();
        }
        if (p[1].revents&(POLLIN|POLLHUP|POLLERR)) {
            const auto n=::read(reply[0].id,payload.data()+received,payload.size()-received);
            if (n>0) {
                received+=static_cast<std::size_t>(n);
                bytesObserved.store(received,std::memory_order_release);
                if (received>replyBytes) { status=Outcome::oversize; break; }
            } else if (n==0) end=true;
            else if (errno!=EINTR && errno!=EAGAIN && errno!=EWOULDBLOCK) break;
        }
    }
    // Signal/reap is on this worker thread. The test's children are normally
    // interruptible; no claim for a stuck native call or uninterruptible I/O.
    const auto id=child.id();
    const auto reaped=child.finish(terminate);
    const auto exitStatus=child.status();
    if (!reaped) status=Outcome::ioError;
    else if (!terminate) {
        if (stop.stop_requested() || !owner.current(ticket)) status=Outcome::cancelled;
        else if (Clock::now()>=deadline) status=Outcome::timeout;
        else if (WIFSIGNALED(exitStatus)) status=Outcome::childSignal;
        else if (!WIFEXITED(exitStatus) || WEXITSTATUS(exitStatus)!=0) status=Outcome::childFailed;
        else if (received!=replyBytes) status=Outcome::shortReply;
        else if (get(payload,0,4)!=replyMagic || get(payload,4,2)!=version || get(payload,6,2)!=replyBytes ||
                 get(payload,16,8)!=checksum(testData)) status=Outcome::badReply;
        else if (get(payload,8,8)!=ticket) status=Outcome::badTicket;
        else { status=Outcome::ok; value=get(payload,16,8); }
    }
    return {status,ticket,value,id,reaped,exitStatus,std::this_thread::get_id()};
}

struct Job {
    std::atomic<std::size_t> bytesObserved{0};
    std::promise<Receipt> promise;
    std::future<Receipt> done=promise.get_future();
    std::jthread workerThread;
    Job(const Owner& owner,std::uint64_t ticket,Mode mode,std::chrono::milliseconds budget)
        :workerThread([&,ticket,mode,budget](std::stop_token stop) {
            try { promise.set_value(supervise(owner,ticket,mode,budget,bytesObserved,stop)); }
            catch (...) { promise.set_exception(std::current_exception()); }
        }) {}
};

Receipt finish(Job& job) {
    const auto receipt=job.done.get(); // Standalone test waits; a UI would consume a receipt later.
    require(receipt.supervisor!=std::this_thread::get_id(),"child work ran on owner thread");
    require(receipt.pid>0 && receipt.reaped,"child was not reaped");
    int unused{};
    require(::waitpid(receipt.pid,&unused,WNOHANG)==-1 && errno==ECHILD,"still a waitable proof child");
    return receipt;
}
void expect(Mode mode,std::chrono::milliseconds ms,Outcome why,const char* label) {
    Owner owner;
    const auto ticket=owner.next();
    Job task(owner,ticket,mode,ms);
    const auto receipt=finish(task);
    require(receipt.outcome==why,label);
    require(owner.publish(receipt)==(why==Outcome::ok),label);
    if (why==Outcome::ok) require(owner.value()==checksum(testData),label);
    else require(!owner.value() && !receipt.value,label);
    if (why==Outcome::timeout)
        require(WIFSIGNALED(receipt.status) && WTERMSIG(receipt.status)==SIGKILL,"timeout did not kill running proof child");
    if (why==Outcome::childFailed) require(WIFEXITED(receipt.status) && WEXITSTATUS(receipt.status)==7,label);
    if (why==Outcome::childSignal) require(WIFSIGNALED(receipt.status) && WTERMSIG(receipt.status)==SIGSEGV,label);
    std::printf("PASS %s: child reaped\n",label);
}
} // namespace

int main(int argc,char** argv) try {
    if (argc==2 && std::string_view(argv[1])==childFlag) worker();
    require(argc==1,"standalone proof accepts no path, binary or user data");
    // Inherited SIG_IGN can survive exec and auto-reap a child. Set a
    // default, waitable disposition with no SA_NOCLDWAIT in this standalone
    // process before it starts any workers. Never change a host app's policy.
    struct sigaction childPolicy{},previous{},active{};
    childPolicy.sa_handler=SIG_DFL;
    ::sigemptyset(&childPolicy.sa_mask);
    require(::sigaction(SIGCHLD,&childPolicy,&previous)==0 &&
            ::sigaction(SIGCHLD,nullptr,&active)==0 && active.sa_handler==SIG_DFL &&
            !(active.sa_flags&SA_NOCLDWAIT),"could not establish waitable SIGCHLD policy");
    if (previous.sa_handler==SIG_IGN || (previous.sa_flags&SA_NOCLDWAIT))
        std::puts("PASS inherited SIGCHLD auto-reap disabled before spawn");
    proveNoUnownedSignal();
    // Test process only: make unexpected early pipe closure an EPIPE.
    struct sigaction ignore{};
    ignore.sa_handler=SIG_IGN;
    ::sigemptyset(&ignore.sa_mask);
    require(::sigaction(SIGPIPE,&ignore,nullptr)==0,"could not set proof pipe signal policy");
    expect(Mode::ok,2s,Outcome::ok,"bounded fixed-child reply");
    expect(Mode::slow,2s,Outcome::ok,"slow but within deadline");
    expect(Mode::slow,100ms,Outcome::timeout,"slow exceeds monotonic deadline");
    expect(Mode::hung,140ms,Outcome::timeout,"hung after partial reply");
    expect(Mode::shortReply,2s,Outcome::shortReply,"short reply");
    expect(Mode::largeReply,2s,Outcome::oversize,"oversize reply");
    expect(Mode::crash,2s,Outcome::childSignal,"signalled child");
    expect(Mode::nonZero,2s,Outcome::childFailed,"nonzero despite complete reply");
    expect(Mode::wrongVersion,2s,Outcome::badReply,"unrecognized reply version");
    expect(Mode::stale,2s,Outcome::badTicket,"wrong child generation");
    Owner owner;
    {
        const auto stale=owner.next();
        (void)owner.next();
        Job job(owner,stale,Mode::ok,2s);
        const auto rejected=job.done.get();
        require(rejected.outcome==Outcome::cancelled && rejected.pid==-1 && !rejected.value &&
                !owner.publish(rejected),"a stale queued request must not launch a child");
        std::puts("PASS stale queued generation skipped process launch");
    }
    {
        const auto t=owner.next();
        Job job(owner,t,Mode::ok,2s);
        const auto finished=finish(job);
        require(finished.outcome==Outcome::ok,"valid older reply ready");
        (void)owner.next(); // Completion may have queued just before superseding it.
        require(!owner.publish(finished) && !owner.value(),"superseded ready reply must not publish");
        std::puts("PASS already completed reply superseded before owner publish");
    }
    {
        const auto t=owner.next();
        Job job(owner,t,Mode::hung,2s);
        const auto until=Clock::now()+1s;
        while (!job.bytesObserved.load(std::memory_order_acquire) && Clock::now()<until)
            std::this_thread::sleep_for(2ms);
        require(job.bytesObserved.load(std::memory_order_acquire)==5,"child pending at cancel");
        (void)owner.next();
        job.workerThread.request_stop();
        const auto finished=finish(job);
        require(finished.outcome==Outcome::cancelled && WIFSIGNALED(finished.status) &&
                WTERMSIG(finished.status)==SIGKILL && !owner.publish(finished) && !owner.value(),
                "cancel kills and reaps, invalidates generation and publishes nothing");
        std::puts("PASS pending cancel killed/reaped child, invalidated generation, no publication");
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"FAIL: %s\n",error.what());
    return 1;
}
