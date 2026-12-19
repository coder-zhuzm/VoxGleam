#pragma once
#include "core/use_case/publish.hpp"
#include "core/use_case/vocal_mix.hpp"
#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <utility>

#if defined(__APPLE__) || defined(__linux__)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace voxgleam::app::vocal_mix::save {
namespace fs=std::filesystem;
using Id=std::uint64_t;

// Non-reused identities owned by the preflight host, never inferred from
// names, WAV dimensions, a retained picker path, or a captured audio value.
// The program revision includes range, placement, gains and source changes.
struct Source { Id id{}, revision{}; friend bool operator==(const Source&,const Source&)=default; };
struct Program {
    Id id{}, revision{}, clip{};
    Source printedVocal;
    std::optional<Source> backing;
    friend bool operator==(const Program&,const Program&)=default;
    [[nodiscard]] bool valid() const noexcept {
        return id && revision && clip && printedVocal.id && printedVocal.revision &&
            (!backing || (backing->id && backing->revision));
    }
};
struct Approval {
    Program program;
    Id chooserRevision{};
    fs::path destination;
    bool verifiedLocal{}; // Positive host observation of this chosen folder, not a path heuristic.
    friend bool operator==(const Approval&,const Approval&)=default;
};
struct Intent { Approval approval; bool explicitSave{}; };

struct VerifiedProgram {
    Program program;
    // Preflight supplies the exact immutable printed-vocal view and optional
    // backing for that program; this API does not open or authenticate inputs.
    PrintedVocal vocal;
    std::optional<Backing> backing;
    Gains attenuation;
};
enum class SaveStatus { saved, cancelled, stale, invalidDestination, alreadyExists, renderRejected, failed };
struct FileReceipt {
    fs::path path;
    Program program;
    unsigned sampleRate{};
    std::uint64_t startFrame{}, frames{};
};
struct Result {
    SaveStatus status{SaveStatus::failed};
    std::optional<FileReceipt> file;
    std::optional<Status> renderStatus;
    double samplePeak{};
};

namespace detail {
template<class C> [[nodiscard]] inline C lower(C c) noexcept {
    return c>='A' && c<='Z'?static_cast<C>(c-'A'+'a'):c;
}
[[nodiscard]] inline bool nameAllowed(const fs::path& path) {
    if(!path.is_absolute() || path!=path.lexically_normal() || path.filename().empty() ||
       path.stem().empty()) return false;
    const auto name=path.filename().native();
    for(const auto ch:name)
        if(ch>=0 && (ch<32 || ch==':' || ch=='\\' || ch=='/' || ch=='<' || ch=='>' ||
           ch=='"' || ch=='|' || ch=='?' || ch=='*')) return false;
    const auto& raw=path.native();
    // Exclude UNC and device aliases. The host still needs actual local-parent
    // evidence (e.g. a mapped drive could otherwise look like a local path).
    if(raw.size()>1 && (raw[0]=='/' || raw[0]=='\\') && (raw[1]=='/' || raw[1]=='\\')) return false;
    const auto ext=path.extension().native();
    return ext.size()==4 && ext[0]=='.' && lower(ext[1])=='w' && lower(ext[2])=='a' && lower(ext[3])=='v';
}
[[nodiscard]] inline bool plainParent(const fs::path& parent) {
    std::error_code ec;
    const auto resolved=fs::canonical(parent,ec);
    return !ec && resolved==parent && fs::is_directory(resolved,ec) && !ec;
}

// Never truncate an existing staging leaf. Only register a successfully
// created file with the existing Batch cleanup. No generic final-path writer.
class NewFile final {
public:
    explicit NewFile(const fs::path& path) noexcept {
#ifdef _WIN32
        handle_=::CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                             FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
#elif defined(__APPLE__) || defined(__linux__)
        handle_=::open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
#else
        (void)path;
#endif
    }
    NewFile(const NewFile&)=delete;
    NewFile& operator=(const NewFile&)=delete;
    ~NewFile() { (void)close(); }
    explicit operator bool() const noexcept {
#ifdef _WIN32
        return handle_!=INVALID_HANDLE_VALUE;
#else
        return handle_>=0;
#endif
    }
    // Call only with a bounded block from the worker.
    [[nodiscard]] bool append(std::span<const char> data) noexcept {
#ifdef _WIN32
        DWORD count{};
        return ::WriteFile(handle_,data.data(),static_cast<DWORD>(data.size()),&count,nullptr) &&
               count==data.size();
#elif defined(__APPLE__) || defined(__linux__)
        while(!data.empty()) {
            const auto n=::write(handle_,data.data(),data.size());
            if(n<0 && errno==EINTR) continue;
            if(n<=0) return false;
            data=data.subspan(static_cast<std::size_t>(n));
        }
        return true;
#else
        (void)data;
        return false;
#endif
    }
    [[nodiscard]] bool finish() noexcept {
#ifdef _WIN32
        const bool synced=::FlushFileBuffers(handle_)!=0;
#elif defined(__APPLE__) || defined(__linux__)
        int rc;
        do { rc=::fsync(handle_); } while(rc<0 && errno==EINTR);
        const bool synced=rc==0;
#else
        const bool synced=false;
#endif
        const bool closed=close();
        return synced && closed;
    }
private:
    bool close() noexcept {
        if(!*this) return false;
#ifdef _WIN32
        return ::CloseHandle(std::exchange(handle_,INVALID_HANDLE_VALUE))!=0;
#elif defined(__APPLE__) || defined(__linux__)
        return ::close(std::exchange(handle_,-1))==0;
#else
        return false;
#endif
    }
#ifdef _WIN32
    HANDLE handle_{INVALID_HANDLE_VALUE};
#else
    int handle_{-1};
#endif
};
}

// Off-RT worker, explicit new WAV only. The caller is responsible for the
// verified immutable inputs and a trusted, stable local chooser directory.
// observe() must obtain current authorization, not echo the saved Intent;
// the host synchronizes that check and the commit with chooser/program
// changes. Scope is ordinary local no-replacement, not a hostile concurrent
// directory writer or a power-loss recovery guarantee. No source paths or
// destructive fallbacks are accepted; the current 180 s render cap remains.
template<class Observe>
[[nodiscard]] Result saveNew(const Intent& intent,const VerifiedProgram& inputs,Observe&& observe,
                             std::stop_token stop={}) noexcept {
    const auto rejected=[](SaveStatus s) noexcept {return Result{s,{},{},0.};};
    if(!intent.explicitSave || stop.stop_requested()) return rejected(SaveStatus::cancelled);
    const auto& chosen=intent.approval;
    if(!chosen.program.valid() || chosen.program!=inputs.program || !chosen.chooserRevision ||
       chosen.program.backing.has_value()!=inputs.backing.has_value()) return rejected(SaveStatus::stale);
    if(!chosen.verifiedLocal) return rejected(SaveStatus::invalidDestination);
    try {
        if(!detail::nameAllowed(chosen.destination)) return rejected(SaveStatus::invalidDestination);
        const auto fresh=[&]{return observe()==chosen;};
        if(!fresh()) return rejected(SaveStatus::stale);
        if(!detail::plainParent(chosen.destination.parent_path())) return rejected(SaveStatus::invalidDestination);
        if(voxgleam::app::detail::existsEntry(chosen.destination)) return rejected(SaveStatus::alreadyExists);
        const auto rendered=render(inputs.vocal,inputs.backing,inputs.attenuation,stop);
        if(rendered.status==Status::cancelled || stop.stop_requested()) return rejected(SaveStatus::cancelled);
        if(rendered.status!=Status::ready)
            return {SaveStatus::renderRejected,{},rendered.status,rendered.samplePeak};
        if(!fresh()) return rejected(SaveStatus::stale);
        if(stop.stop_requested()) return rejected(SaveStatus::cancelled);

        // Construct the receipt before commit, so allocation/formatting
        // errors cannot turn a successful rename into a reported failure.
        Result saved{SaveStatus::saved,FileReceipt{chosen.destination,chosen.program,
            inputs.vocal.audio.sampleRate,rendered.startFrame,rendered.frames},Status::ready,rendered.samplePeak};
        voxgleam::app::detail::Batch stage(chosen.destination,false);
        std::string leaf="mix.wav";
        const auto temporary=stage.stage/leaf;
        stage.produced.reserve(1);
        {
            detail::NewFile file(temporary);
            if(!file) return rejected(SaveStatus::failed);
            stage.produced.push_back(std::move(leaf)); // reserved; the file is now ours
            std::span<const char> pending(rendered.wav);
            while(!pending.empty()) {
                if(stop.stop_requested()) return rejected(SaveStatus::cancelled);
                const auto block=pending.first(std::min<std::size_t>(65536,pending.size()));
                if(!file.append(block)) return rejected(SaveStatus::failed);
                pending=pending.subspan(block.size());
            }
            if(!file.finish()) return rejected(SaveStatus::failed);
        }
        if(!fresh()) return rejected(SaveStatus::stale);
        if(!detail::plainParent(chosen.destination.parent_path())) return rejected(SaveStatus::invalidDestination);
        if(stop.stop_requested()) return rejected(SaveStatus::cancelled);
        voxgleam::app::detail::renameNoReplace(temporary,chosen.destination);
        return saved;
    } catch(...) {
        try { if(voxgleam::app::detail::existsEntry(chosen.destination)) return rejected(SaveStatus::alreadyExists); }
        catch(...) {}
        return rejected(SaveStatus::failed);
    }
}
}
