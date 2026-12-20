// SPDX-License-Identifier: MIT
// Dedicated preview: exact one-shot destination from a reviewed chooser.
#pragma once
#include "apps/desktop/reviewed_capture_folder.hpp"
#include "apps/desktop/timeline_native_wet_host.hpp"

namespace voxgleam::desktop::timeline_audition_preview::wet_export {
namespace host=timeline_native_wet_host;
namespace w=host::w;
namespace fs=std::filesystem;
namespace fd=recording::native_capture_destination::detail;
using S=w::io::SaveStatus;
using Folder=::desktop::mac_capture_app::ReviewedCaptureFolder;
using Commit=std::function<S()>;
using Gate=std::function<S(const Commit&)>; // synchronous on the same worker, no storing

[[nodiscard]] inline w::Saved rejected(S status) noexcept {return {{},{status,{},{},0.}};}

class Picked final {
public:
    [[nodiscard]] static std::shared_ptr<const Picked> pin(w::Id revision,const fs::path& path,
                                                           bool completed,std::stop_token ticket) noexcept try {
        if(!completed || !ticket.stop_possible() || ticket.stop_requested() || !w::io::detail::nameAllowed(path) ||
           path.native().find('\0')!=std::string::npos || path.filename().native().front()=='.' ||
           path.filename().native().size()>255)return {};
#if defined(__APPLE__)
        namespace local=app::suggestion_file::detail;
        const local::NoMaterialize noHydration;
        if(!noHydration.ready || !local::localMountTable(path.native()))return {};
#endif
        auto folder=Folder::pin(path.parent_path(),revision,true);
        const auto pinned=folder?folder->borrow(path.parent_path(),revision):std::nullopt;
        // Opaque per-ticket identity refers to the exclusively held directory,
        // never a numeric inode or another user-choosable object.
        return pinned?std::shared_ptr<const Picked>(new Picked({revision,revision,path,true},std::move(*folder),ticket)):nullptr;
    } catch(...) {return {};}

    [[nodiscard]] const w::whole::Destination& metadata() const noexcept {return choice_;}
    [[nodiscard]] bool stopped() const noexcept {return stop_.stop_requested();}
    [[nodiscard]] bool forTicket(std::stop_token ticket) const noexcept {return stop_==ticket && !stopped();}
    [[nodiscard]] std::optional<int> current() const noexcept try {
        if(stop_.stop_requested())return {};
#if defined(__APPLE__)
        namespace local=app::suggestion_file::detail;
        const local::NoMaterialize noHydration;
        if(!noHydration.ready || !local::localMountTable(choice_.path.native()))return {};
#endif
        return folder_.borrow(choice_.path.parent_path(),choice_.chooserRevision);
    } catch(...) {return {};}
private:
    Picked(w::whole::Destination choice,Folder folder,std::stop_token stop)
        :choice_(std::move(choice)),folder_(std::move(folder)),stop_(std::move(stop)) {}
    const w::whole::Destination choice_;
    Folder folder_;
    const std::stop_token stop_;
};

class Transaction final {
public:
    Transaction(const Picked& picked,Gate gate):picked_(picked),gate_(std::move(gate)),
        leaf_(picked.metadata().path.filename().native()){}
    [[nodiscard]] S begin() {
        const auto directory=picked_.current();
        if(!directory || !gate_)return picked_.stopped()?S::cancelled:S::invalidDestination;
        directory_=*directory;
        struct stat target{};
        if(::fstatat(directory_,leaf_.c_str(),&target,AT_SYMLINK_NOFOLLOW)==0)return S::alreadyExists;
        if(errno!=ENOENT)return S::invalidDestination;
        stage_.emplace(directory_);
        if(!stage_->make())return S::failed;
        out_.emplace(stage_->openFile());
        return *out_?S::saved:S::failed;
    }
    [[nodiscard]] bool append(std::span<const char> block) noexcept {
        fd::Buffer sink(out_->get());
        return out_ && sink.sputn(block.data(),static_cast<std::streamsize>(block.size()))==
                       static_cast<std::streamsize>(block.size());
    }
    [[nodiscard]] bool finish() const noexcept {
        return out_ && host::n::nc::detail::sync(out_->get()) && checked();
    }
    [[nodiscard]] S publish(std::stop_token stop) {
        if(stop.stop_requested())return S::cancelled;
        if(picked_.current()!=directory_)return stop.stop_requested()?S::cancelled:S::invalidDestination;
        if(!checked())return S::failed;
        bool invoked=false;
        S actual=S::stale;
        S reported=S::failed;
        try {reported=gate_([&] {
            if(invoked)return actual;
            invoked=true;
            if(stop.stop_requested())return actual=S::cancelled;
            // Revalidate again under the host's commit gate. An ordinary
            // rename/replacement of the shown folder must not report success.
            if(picked_.current()!=directory_)return actual=stop.stop_requested()?S::cancelled:S::invalidDestination;
            if(!checked())return actual=S::failed;
#if defined(__APPLE__)
            const auto rc=::renameatx_np(stage_->fd(),fd::Pending::wav,directory_,leaf_.c_str(),RENAME_EXCL);
#else
            const auto rc=::syscall(SYS_renameat2,stage_->fd(),fd::Pending::wav,directory_,leaf_.c_str(),RENAME_NOREPLACE);
#endif
            if(rc!=0)return actual=(errno==EEXIST || errno==ENOTEMPTY)?S::alreadyExists:S::failed;
            stage_->moved();return actual=S::saved;
        });} catch(...) {}
        return invoked?actual:reported==S::saved?S::stale:reported;
    }
private:
    [[nodiscard]] bool checked() const noexcept {
        struct stat held{},named{};
        return stage_ && stage_->intact() && ::fstat(out_->get(),&held)==0 &&
            S_ISREG(held.st_mode) && held.st_uid==::geteuid() && held.st_nlink==1 &&
            (held.st_mode&07777)==0600 && fd::noExternalAcl(out_->get()) &&
            ::fstatat(stage_->fd(),fd::Pending::wav,&named,AT_SYMLINK_NOFOLLOW)==0 && fd::sameWrittenFile(held,named);
    }
    const Picked& picked_;
    const Gate gate_;
    const std::string leaf_;
    int directory_{-1};
    std::optional<fd::Pending> stage_;
    std::optional<fd::Fd> out_;
};
}
