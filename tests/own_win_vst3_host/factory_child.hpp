#pragma once
#include "tests/own_win_vst3_host/build_guard.hpp"
#include "own-win-vst3-worker.hpp"

namespace voxgleam::lab::win {
inline bool fixedWorker(const fs::path& path,std::string_view sha) {
    return path==fs::path(vgWinLabBuild::scanner) &&
        path.filename()==L"vg_win_own_vst3_factory.exe" &&
        bool(lockFile(path,vgWinLabBuild::scannerBytes,sha));
}

inline bool verifyOwnFactoryInChild() {
    const fs::path path(vgWinLabBuild::scanner);
    if (path.filename()!=L"vg_win_own_vst3_factory.exe") return false;
    const auto config=lockDirectory(path.parent_path());
    const auto image=lockFile(path,vgWinLabBuild::scannerBytes,vgWinLabBuild::scannerSha256);
    if (!config || !image) return false;

    Handle job(::CreateJobObjectW(nullptr,nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !::SetInformationJobObject(job.get(),JobObjectExtendedLimitInformation,
                                            &limits,static_cast<DWORD>(sizeof limits))) return false;
    // Pass both the exact image and CRT argv[0]. Never launch a shell and
    // never pass a plug-in path: the worker independently verifies its receipt.
    auto command=L"\""+path.native()+L"\"";
    STARTUPINFOW initial{};
    initial.cb=static_cast<DWORD>(sizeof initial);
    PROCESS_INFORMATION pi{};
    if (!::CreateProcessW(path.c_str(),command.data(),nullptr,nullptr,FALSE,
                           CREATE_SUSPENDED|CREATE_NO_WINDOW,nullptr,path.parent_path().c_str(),
                           &initial,&pi)) return false;
    const Handle process(pi.hProcess),thread(pi.hThread);
    if (!::AssignProcessToJobObject(job.get(),process.get()) || ::ResumeThread(thread.get())==DWORD(-1)) {
        // A suspended child may not have been assigned yet.
        (void)::TerminateProcess(process.get(),3);
        return false;
    }
    if (::WaitForSingleObject(process.get(),7000)!=WAIT_OBJECT_0) {
        (void)::TerminateJobObject(job.get(),3);
        return false;
    }
    DWORD status{};
    // This status is from the newly created process handle, not a reusable
    // response filename, cache, shell code, or third-party plug-in inventory.
    return ::GetExitCodeProcess(process.get(),&status) && status==0 &&
        fixedWorker(path,vgWinLabBuild::scannerSha256);
}
} // namespace voxgleam::lab::win
