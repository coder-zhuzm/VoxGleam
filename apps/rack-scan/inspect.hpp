#pragma once
#include "core/rack/vst3_scan.hpp"
#include <atomic>
#include <csignal>
#include <iostream>
#include <thread>

namespace voxgleam::rack::scan::cli {
inline int usage() {
    std::cout<<"Usage: voxgleam-vst3-scan-worker --inspect <absolute-local-path.vst3>\n"
                "Interactive single-package inspection. A separate process runs the plug-in's code\n"
                "with your permissions. Not a sandbox. Use only with a package you trust.\n"
                "Quarantine is local to this session. A listing is not approval to load.\n";
    return 0;
}

inline bool interactive() {
#ifdef _WIN32
    DWORD mode{};
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE),&mode) &&
           GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE),&mode);
#else
    return ::isatty(STDIN_FILENO) && ::isatty(STDOUT_FILENO);
#endif
}

// Never resolve argv[0], a PATH entry, or a module-provided executable.
inline fs::path image() {
#ifdef _WIN32
    std::wstring buffer(32768,L'\0');
    const auto n=GetModuleFileNameW(nullptr,buffer.data(),static_cast<DWORD>(buffer.size()));
    if (!n || n>=buffer.size()) return {};
    buffer.resize(n);
    return fs::canonical(buffer);
#elif defined(__linux__)
    return fs::canonical("/proc/self/exe");
#else
    return {};
#endif
}

// Escape untrusted bytes, including newlines, terminal controls and bidi marks.
inline std::string quoted(std::string_view bytes) {
    std::string out="\"";
    for (unsigned char c:bytes) {
        if (c>=32 && c<=126 && c!='\\' && c!='"') out+=static_cast<char>(c);
        else if (c=='\\' || c=='"') { out+='\\'; out+=static_cast<char>(c); }
        else { out+="\\x"; out+=wire::hex(c>>4); out+=wire::hex(c&15); }
    }
    return out+'"';
}
inline bool confirm(const std::string& expected) {
    std::cout<<"Type "<<expected<<" to proceed, or press Enter to stop: "<<std::flush;
    char line[40]{};
    if (!std::cout || !std::cin.getline(line,sizeof(line)) || std::cin.eof()) return false;
    return std::string_view(line,static_cast<std::size_t>(std::cin.gcount()-1))==expected;
}

// The Windows CRT may deliver Ctrl+C on a separate thread.
inline std::atomic_flag interrupted{};
inline void interrupt(int) { interrupted.test_and_set(std::memory_order_relaxed); }

// Handle Ctrl+C while a child is running, so the owner still reaps it.
inline Completed attempt(Coordinator& owner,const fs::path& module,std::optional<Quarantine> hold) {
    interrupted.clear(std::memory_order_relaxed);
    const auto previous=std::signal(SIGINT,interrupt);
    if (previous==SIG_ERR) return {0,Status::spawnFailed,{}};
    struct Restore {
        void (*handler)(int);
        ~Restore() { std::signal(SIGINT,handler); }
    } restore{previous};
    const auto start=hold?owner.retry(module,hold->lastAttempt):owner.start(module);
    if (start.status!=Status::queued) return {0,start.status,{}};
    for (;;) {
        if (interrupted.test(std::memory_order_relaxed)) owner.cancel(start.ticket);
        if (auto result=owner.poll(start.ticket)) return std::move(*result);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

inline bool localPath(const fs::path& path) {
    if (!path.is_absolute()) return false;
#ifdef _WIN32
    const auto drive=path.root_name().wstring();
    return drive.size()==2 && drive[1]==L':' &&
        ((drive[0]>=L'A' && drive[0]<=L'Z') || (drive[0]>=L'a' && drive[0]<=L'z'));
#else
    return !path.native().starts_with("//");
#endif
}

inline int inspect(const fs::path& module) try {
    if (!interactive()) {
        std::cerr<<"Inspection requires an interactive terminal.\n";
        return 2;
    }
    const auto path=module.u8string();
    if (!localPath(module) || !wire::explicitModule(module)) {
        std::cerr<<"Select one absolute local .vst3 path without aliases.\n";
        return 2;
    }
    const auto worker=image(),root=fs::temp_directory_path();
    if (!localPath(worker) || !localPath(root)) return 3;
    Coordinator owner(worker,fs::canonical(root));
    std::cout<<"Package (escaped UTF-8): "<<quoted(std::string_view(
        reinterpret_cast<const char*>(path.data()),path.size()))<<"\n"
        "This runs plug-in code in a child process with your permissions. NOT a sandbox.\n"
        "Only proceed if you trust this exact package. No effect instance is created.\n";
    if (!confirm("SCAN")) return 4;
    std::optional<Quarantine> hold;
    for (;;) {
        auto result=attempt(owner,module,hold);
        if (result.status==Status::cancelled) return 4;
        if (result.status==Status::listed || result.status==Status::empty) {
            std::cout<<"Effect classes: "<<result.classes.size()<<". Metadata only, not approved to load.\n";
            for (const auto& entry:result.classes) {
                for (auto byte:entry.uid) std::cout<<wire::hex(byte>>4)<<wire::hex(byte&15);
                std::cout<<"  "<<quoted(std::string_view(entry.name))<<'\n';
            }
            return 0;
        }
        hold=owner.quarantine(module);
        if (!result.ticket || !hold || hold->lastAttempt!=result.ticket) {
            std::cerr<<"Could not start a scan. Recheck the package and the local worker.\n";
            return 3;
        }
        const char* why=hold->reason==Status::timeout?"timeout":
                        hold->reason==Status::invalidReply?"invalid reply":"worker failed";
        std::cout<<"Quarantined for this session ("<<why<<"). No automatic retry.\n"
                    "Verify the package again before running it again.\n";
        if (!confirm("RETRY "+std::to_string(hold->lastAttempt))) return 3;
    }
} catch (...) {
    std::cerr<<"Cannot inspect the selected package.\n";
    return 3;
}
}
