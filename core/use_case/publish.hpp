#pragma once
#include "types.hpp"
#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <random>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <stdio.h>
#endif
namespace voxgleam::app::detail {
namespace fs=std::filesystem;

// Neither attempt to replace an existing target nor fall back to a
// non-atomic directory copy on an unsupported volume.
inline void renameNoReplace(const fs::path& src,const fs::path& dst) {
#if defined(_WIN32)
    if(MoveFileExW(src.c_str(),dst.c_str(),0)) return;
    const auto e=GetLastError();
    if(e==ERROR_ALREADY_EXISTS||e==ERROR_FILE_EXISTS||fs::exists(dst))
        throw Invalid("output already exists");
    throw fs::filesystem_error("publish session",src,dst,std::error_code(e,std::system_category()));
#elif defined(__linux__) && defined(SYS_renameat2)
    if(::syscall(SYS_renameat2,AT_FDCWD,src.c_str(),AT_FDCWD,dst.c_str(),1u)==0) return;
    const auto e=errno;
    if(e==EEXIST||e==ENOTEMPTY) throw Invalid("output already exists");
    throw fs::filesystem_error("publish session",src,dst,std::error_code(e,std::generic_category()));
#elif defined(__APPLE__)
    if(::renamex_np(src.c_str(),dst.c_str(),RENAME_EXCL)==0) return;
    const auto e=errno;
    if(e==EEXIST||e==ENOTEMPTY) throw Invalid("output already exists");
    throw fs::filesystem_error("publish session",src,dst,std::error_code(e,std::generic_category()));
#else
    throw std::runtime_error("atomic no-replace publication unsupported on this platform");
#endif
}

inline bool existsEntry(const fs::path& p) {
    return fs::symlink_status(p).type()!=fs::file_type::not_found;
}
struct Batch {
    fs::path out,stage;
    bool reuse;
    std::vector<std::string> produced;
    explicit Batch(fs::path dir,bool append):out(std::move(dir)),reuse(append) {
        if(out.empty()||out.filename().empty()||out.filename()=="."||out.filename()=="..")
            throw Invalid("invalid output directory");
        if(reuse) {
            stage=out/".voxgleam-pending";
            if(!fs::create_directory(stage)) throw Invalid("output session busy or interrupted");
        } else {
            if(existsEntry(out)) throw Invalid("output already exists");
            auto root=out.parent_path();
            std::random_device rnd;
            for(int i=0;i<8;++i) {
                stage=root/(".voxgleam-pending-"+std::to_string(rnd())+"-"+std::to_string(rnd()));
                if(fs::create_directory(stage)) return;
            }
            throw std::runtime_error("cannot reserve staging directory");
        }
    }
    Batch(const Batch&)=delete;
    ~Batch() {
        if(stage.empty()) return;
        std::error_code ec;
        for(const auto& filename:produced) fs::remove(stage/filename,ec);
        fs::remove(stage,ec);
    }
    fs::path create(const std::string& filename) {
        produced.push_back(filename); return stage/filename;
    }
    void publish(std::stop_token stop) {
        checkpoint(stop);
        if(!reuse) {
            renameNoReplace(stage,out); stage.clear(); return;
        }
        // Analyze -> render compatibility: the prior analysis directory
        // already exists. Publish each complete file without replacement,
        // with levels.json last as the commit marker for listeners.
        for(const auto& n:produced)
            if(existsEntry(out/n)) throw Invalid("existing output; refusing overwrite");
        std::size_t written=0;
        try {
            for(const auto& n:produced) { renameNoReplace(stage/n,out/n); ++written; }
        } catch(...) {
            std::error_code ec;
            for(std::size_t i=0;i<written;++i) fs::remove(out/produced[i],ec);
            throw;
        }
    }
};
}
