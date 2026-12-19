#pragma once
#include "apps/desktop/completed_vocal_pair.hpp"
#include "apps/desktop/reviewed_capture_folder.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace desktop::long_wet_export {
using Ticket=voxgleam::desktop::completed_vocal::Ticket;
using Folder=mac_capture_app::ReviewedCaptureFolder;
using Path=std::filesystem::path;

// One immutable permission for one explicitly selected new file, not a general
// exporter. The UI owner obtains the sealed archive via the recorder's native
// publisher and holds the actual Workbench transport lease until join. Never
// pass a GUI component or query capture/lease objects from the worker thread.
// Production host must call revoke() synchronously BEFORE invalidating its
// page, ticket or chooser (not on the next timer tick). The host must not
// fabricate an archive from a displayed pathname or from a short review Pair.
template<class Archive,class Status,class Destination,class Lease>
class Job final {
public:
    struct Source {
        Ticket take;
        std::shared_ptr<const Archive> archive;
        bool operator==(const Source&) const=default;
    };
    Job(const Job&)=delete;
    Job& operator=(const Job&)=delete;
    ~Job() {revoke();if(worker_.joinable()) worker_.join();}

    // UI thread only. 'shown' was frozen on the initiating gesture, 'now'
    // is independently read on exact chooser completion. The already-pinned
    // folder cannot be substituted by using a later path or chooser result.
    [[nodiscard]] static std::unique_ptr<Job> begin(const Source& shown,const Source& now,
             std::uint64_t openedChooser,std::uint64_t returnedChooser,Folder folder,Path newFile,
             bool explicitlyConfirmed,std::shared_ptr<const Lease> transport) noexcept try {
        if(!explicitlyConfirmed || !shown.take.valid() || !shown.archive || shown!=now ||
           !openedChooser || openedChooser!=returnedChooser || !transport || !transport->current() ||
           !newFile.is_absolute() || !newFile.has_filename() || newFile!=newFile.lexically_normal() ||
           !folder.borrow(newFile.parent_path(),returnedChooser)) return {};
        auto job=std::unique_ptr<Job>(new Job(shown,std::move(folder),std::move(newFile),
                                              returnedChooser,std::move(transport)));
        job->worker_=std::jthread([p=job.get()](std::stop_token stop) {p->run(stop);});
        return job;
    } catch(...) {return {};}

    void revoke() noexcept {
        {std::lock_guard guard(publication_);allowed_.store(false,std::memory_order_release);}
        worker_.request_stop();
    }
    // UI thread. A new take with the same pathname or the same displayed
    // metadata but another publisher object still invalidates this job.
    void observe(const Source& current,std::uint64_t chooser,bool samePage) noexcept {
        if(!samePage || source_!=current || chooser!=revision_ || !lease_->current()) revoke();
    }
    [[nodiscard]] bool done() const noexcept {return done_.load(std::memory_order_acquire);}
    [[nodiscard]] std::optional<Status> result() const noexcept {
        if(!done()) return {};
        return status_;
    }
private:
    Job(Source src,Folder folder,Path path,std::uint64_t revision,std::shared_ptr<const Lease> held)
        :source_(std::move(src)),folder_(std::move(folder)),path_(std::move(path)),
         revision_(revision),lease_(std::move(held)) {}
    void run(std::stop_token stop) noexcept {
        try {
            const auto current=[this,stop]() noexcept {
                return !stop.stop_requested() && allowed_.load(std::memory_order_acquire);
            };
            const auto dir=path_.parent_path();
            const auto fd=folder_.borrow(dir,revision_);
            if(!fd) status_=Status::invalidDestination;
            else status_=source_.archive->saveGuarded(Destination{revision_,*fd,path_,true},current,
                [&](auto&& commit)->Status {
                    std::lock_guard guard(publication_);
                    if(!current() || committed_) return Status::stale;
                    if(!folder_.borrow(dir,revision_)) return Status::invalidDestination;
                    committed_=true;
                    // Only the final guarded no-replace commit may run here.
                    // Source verification, staging, hashing and sample copies
                    // stay outside this section. Never wait for the UI.
                    return commit();
                },stop);
        } catch(...) {status_=Status::failed;}
        done_.store(true,std::memory_order_release);
    }
    Source source_;
    Folder folder_;
    Path path_;
    const std::uint64_t revision_;
    std::shared_ptr<const Lease> lease_; // destruction on UI, after worker joined
    std::mutex publication_;
    bool committed_{};
    std::atomic_bool allowed_{true},done_{false};
    Status status_{Status::failed};
    std::jthread worker_;
};
} // namespace desktop::long_wet_export
#endif
