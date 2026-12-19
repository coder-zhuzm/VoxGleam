// MIT. Command adapter for an explicit save-as/open button in the linked-edit
// view. No automatic media search, no cached chooser path, no audio device.
#pragma once
#include "core/timeline/project_storage.hpp"
#include "apps/desktop/reviewed_capture_folder.hpp"
#include <limits>
#include <memory>
#include <stop_token>

namespace voxgleam::desktop::timeline_project_actions {
namespace s=timeline::project_storage;
using Id=timeline::Id;
struct View {
    s::d::Key project{};
    Id instance{},revision{},media{};
    friend bool operator==(const View&,const View&)=default;
};
struct Observation {
    View view;
    std::vector<s::d::Binding> selectedSources;
    const timeline::Editor* activeEditor{}; // fresh owner observation; needed for save only
};
// No UI outcome requests a retry. In particular a directory-sync error
// after the exclusive rename is not an ordinary write failure.
[[nodiscard]] inline const char* feedback(const s::Result& r) noexcept {
    using S=s::Status; using E=s::d::Error;
    switch(r.status) {
        case S::saved: return "剪辑工程已另存。";
        case S::publishedSyncUnconfirmed: return "文件已生成，未确认落盘。请只读打开核对，不要重复保存。";
        case S::opened: return "剪辑工程已打开。";
        case S::exists: return "文件已存在，未覆盖。";
        case S::cancelled: return "已取消。";
        case S::stale: return "工程或素材已变化，操作已失效。";
        case S::unsupported: return "当前系统不支持此操作。";
        case S::unsafe: return "所选文件或目录无法安全使用。";
        case S::invalidDocument:
            if(r.document==E::missingSource) return "缺少已确认的干湿轨素材，请手动选择。";
            if(r.document==E::changedSource) return "素材与保存时不一致，原工程未更改。";
            return "无法读取或保存这组剪辑。";
        case S::io: return "文件操作未完成。";
    }
    return "未知的工程状态。";
}
struct Ticket {
    View view;
    s::Request request;
    Id serial{};
    std::stop_token stop;
    friend bool operator==(const Ticket&,const Ticket&)=default;
    [[nodiscard]] s::Scope scope() const noexcept {
        return {view.project,view.instance,view.revision,view.media,serial};
    }
};

#if (defined(__linux__) && defined(SYS_renameat2)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
class Actions;
class Work final {
public:
    Work(Work&&)=default;
    Work(const Work&)=delete;
    // Serialized non-audio executor. Host supplies a live observation from
    // its project owner (never a snapshot from the picker), serializes the
    // final native commit against view mutations, and keeps editor alive.
    template<class Observe>
    [[nodiscard]] s::Result run(Observe&& observe) && noexcept try {
        if(ticket_.stop.stop_requested()) return {s::Status::cancelled,{},{}};
        const timeline::Editor* editor=nullptr;
        if(ticket_.request==s::Request::saveNew) {
            const auto now=std::invoke(observe);
            if(now.view!=ticket_.view || !now.activeEditor || ticket_.stop.stop_requested())
                return {s::Status::stale,{},{}};
            editor=now.activeEditor;
        }
        auto current=[&]() -> s::Observed {
            auto now=std::invoke(observe);
            if(editor && now.activeEditor!=editor) return {};
            const auto& v=now.view;
            return {{v.project,v.instance,v.revision,v.media,ticket_.serial},std::move(now.selectedSources)};
        };
        if(ticket_.request==s::Request::openChosen)
            return std::move(choice_).openChosen(current,ticket_.stop);
        if(!editor) return {s::Status::stale,{},{}};
        return std::move(choice_).saveNew(*editor,current,ticket_.stop);
    } catch(...) {return {s::Status::io,{},{}};}
private:
    friend class Actions;
    Work(Ticket t,s::Choice c):ticket_(std::move(t)),choice_(std::move(c)){}
    Ticket ticket_;
    s::Choice choice_;
};
#endif

// begin, cancel, selected and finish run on the view owner. A partially
// completed job can outlive that view. Destroying the owner cancels it;
// chooser results and delayed replacements cannot be applied to a new view.
class Actions final {
public:
    Actions()=default;
    Actions(const Actions&)=delete;
    Actions& operator=(const Actions&)=delete;
    ~Actions(){cancel();}
    [[nodiscard]] bool busy() const noexcept {return ticket_.has_value();}
    [[nodiscard]] std::optional<Ticket> begin(s::Request type,const View& v) {
        if(!s::supported || ticket_ || !s::d::wire::nonzero(v.project) || !v.instance || !v.media ||
           (type!=s::Request::openChosen && type!=s::Request::saveNew) ||
           (type==s::Request::saveNew && !v.revision) || serial_==std::numeric_limits<Id>::max()) return {};
        stop_.emplace(); working_=false;
        ticket_.emplace(Ticket{v,type,++serial_,stop_->get_token()});return ticket_;
    }
    void cancel() noexcept {
        auto retired=std::move(stop_);
        ticket_.reset();stop_.reset();working_=false;
        if(retired) retired->request_stop();
    }
    // An old cancellation must not dismiss a newly opened chooser.
    void dismiss(const Ticket& t) noexcept {if(ticket_ && *ticket_==t) cancel();}
#if (defined(__linux__) && defined(SYS_renameat2)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
    // Call synchronously on the *explicit* native file chooser return. The
    // path is only for the selected .vgedits document, never RAW or Wet.
    // All subsequent I/O uses the duplicated, exact descriptors.
    [[nodiscard]] std::optional<Work> selected(const Ticket& t,const View& now,
                                               const std::filesystem::path& chosen) noexcept try {
        if(!ticket_ || *ticket_!=t || working_) return {};
        if(now!=t.view || chosen.empty() || !chosen.is_absolute() || chosen!=chosen.lexically_normal() ||
           chosen.native().find('\0')!=std::string::npos) {dismiss(t);return {};}
        const auto dir=chosen.parent_path(); const auto leaf=chosen.filename().native();
        if(!s::detail::validName(leaf)) {dismiss(t);return {};}
#if defined(__APPLE__)
        s::detail::local::NoMaterialize local;
        if(!local.ready || !s::detail::local::localMountTable(chosen.native())) {dismiss(t);return {};}
#endif
        using Folder=::desktop::mac_capture_app::ReviewedCaptureFolder;
        auto folder=Folder::pin(dir,t.serial,true);
        auto parent=folder?folder->borrow(dir,t.serial):std::nullopt;
        if(!parent) {dismiss(t);return {};}
        s::detail::fd::Fd file;
        if(t.request==s::Request::openChosen) {
            struct stat named{},opened{};
            if(::fstatat(*parent,leaf.c_str(),&named,AT_SYMLINK_NOFOLLOW)!=0 ||
               !s::detail::local::eligibleEntry(named) || named.st_uid!=::geteuid() ||
               (named.st_mode&07777)!=0600 || std::uintmax_t(named.st_size)>s::d::wire::maxBytes) {
                dismiss(t);return {};
            }
            file.reset(::openat(*parent,leaf.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK|O_NOCTTY));
            if(!file || !s::detail::privateFile(file.get(),opened) ||
               !s::detail::fd::sameWrittenFile(named,opened)) {dismiss(t);return {};}
        }
        auto choice=s::Choice::accept({t.request,t.scope(),*parent,file.get(),leaf,true});
        if(!choice) {dismiss(t);return {};}
        working_=true;return Work(t,std::move(*choice));
    } catch(...) {dismiss(t);return {};}
#endif
    // Exactly once, on the view owner immediately before displaying the
    // result or moving its editor. Never adopt an editor from a stale job.
    // A late save may already have committed: suppress its stale UI response;
    // do not imply it never wrote, attempt rollback, or automatically retry.
    [[nodiscard]] bool finish(const Ticket& t,const View& now) noexcept {
        if(!ticket_ || *ticket_!=t || !working_) return false;
        const bool relevant=t.view==now; cancel();return relevant;
    }
private:
    std::optional<std::stop_source> stop_;
    std::optional<Ticket> ticket_;
    Id serial_{};
    bool working_{};
};
}
