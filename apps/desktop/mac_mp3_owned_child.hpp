#pragma once
#if defined(__APPLE__)
#include "core/rack/mp3_preview_supervision.hpp"
#include <cerrno>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

namespace voxgleam::desktop::mac_mp3_child {
namespace policy=rack::mp3_worker::supervisor;
inline bool defaultWaitPolicy() noexcept {
    struct sigaction a{};
    return ::sigaction(SIGCHLD,nullptr,&a)==0 && a.sa_handler==SIG_DFL && !(a.sa_flags&SA_NOCLDWAIT);
}

// Only the launch owner may construct/use this receipt immediately after
// successful posix_spawn. Until terminal observation, require unchanged
// default SIGCHLD and exclusive wait authority across the whole process,
// including no wait(-1) consumers. The receipt is not a PID authenticator.
class OwnedChild final {
public:
    explicit OwnedChild(pid_t exactSpawnReceipt) noexcept : pid_(exactSpawnReceipt>0?exactSpawnReceipt:-1) {}
    OwnedChild(const OwnedChild&)=delete;
    OwnedChild& operator=(const OwnedChild&)=delete;

    [[nodiscard]] policy::Child observe() noexcept {
        if(pid_<0) return policy::Child::noOwnership;
        if(!defaultWaitPolicy()) return policy::Child::unknown;
        int status{};
        const auto result=::waitpid(pid_,&status,WNOHANG);
        if(result==0) return policy::Child::running;
        if(result==pid_) {
            if(!WIFEXITED(status) && !WIFSIGNALED(status)) return policy::Child::unknown;
            pid_=-1;
            return WIFEXITED(status) && WEXITSTATUS(status)==0 ? policy::Child::successReaped :
                                                               policy::Child::failureReaped;
        }
        if(errno==ECHILD) { pid_=-1; return policy::Child::noOwnership; }
        return policy::Child::unknown;
    }

    // A running unreaped child keeps the same PID even if it exits before kill.
    // This relies on the exclusive-wait invariant above, not on a path lookup.
    // A successful kill is not a reap. Retain this object (or transfer its
    // owning pointer to one dedicated reaper) until terminal observation.
    [[nodiscard]] policy::Child requestStop() noexcept {
        auto state=observe();
        if(state!=policy::Child::running) return state;
        if(!defaultWaitPolicy()) return policy::Child::unknown;
        if(::kill(pid_,SIGKILL)!=0 && errno!=ESRCH) return policy::Child::unknown;
        return observe();
    }

private:
    pid_t pid_;
};
}
#endif
