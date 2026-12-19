// SPDX-License-Identifier: MIT
// Unmounted owner-side projection for a distinct output-only Workbench.
#pragma once
#include "apps/desktop/timeline_stereo_audition_route.hpp"

namespace voxgleam::desktop::timeline_workbench_audition_session {
namespace r=timeline_stereo_audition_route;
namespace o=r::owner;
namespace a=o::a;
namespace w=o::wet;
using w::Id;
using w::Frame;

struct WorkspaceIdentity {timeline_project_actions::s::d::Key project;Id owner{};};
struct Project {
    timeline_project_actions::View view;
    Id owner{}; // actual selected-pair workspace lifetime, not a new UI serial
    unsigned rate{};
    w::Range extent; // available absolute project bounds, including interior gaps
    friend bool operator==(const Project&,const Project&)=default;
};
struct Choose {
    Project displayed;
    w::Range range;
    Id gesture{}; // minted once by the actual selecting command, never by paint
};
using WindowNow=std::function<std::optional<w::Window>()>;
struct MediaPorts {
    // Synchronous serialized worker operations. Use current() at each
    // native read/authority checkpoint, not captured data from the UI.
    std::function<w::Preview(const w::Window&,const WindowNow&,std::stop_token)> render;
    std::function<std::optional<o::SourceWitness>(const w::Authority&,const WindowNow&,std::stop_token)> prove;
};
struct TransportPorts {
    // Already-reviewed owner projection only. Never probe CoreAudio here.
    std::function<std::optional<o::Output>()> current;
    std::function<bool(const o::Playback&)> begin,close;
    // Exact, synchronous, idempotent, nonblocking revocation of this
    // visit's retained cookie, not a native Stop/close or an output lookup.
    // Thread-safe: Back/Close may call it before the worker can run.
    std::function<void()> seal;
    // Serialized owner: true until positive drain of the actual route.
    std::function<bool()> occupied;
    [[nodiscard]] explicit operator bool() const noexcept {
        return current && begin && close && seal && occupied;
    }
};

class Session final : public std::enable_shared_from_this<Session> {
public:
    struct Init {
        WorkspaceIdentity identity;
        Frame initialPlayhead{};
        // The SAME serialized owner's pure project projection. Do not acquire
        // another private lock or read the filesystem inside any projection.
        std::function<Project()> currentProject;
        MediaPorts media;
        // Future output-only profile supplies its existing exact route and
        // real process-slot integration. Constructing this port is inert.
        std::function<TransportPorts(r::SharedTimelineCursor&)> attachTransport;
    };
    Session(const Session&)=delete;
    Session& operator=(const Session&)=delete;
    ~Session(){retireNow();} // caller retains through settle()/positive close
    [[nodiscard]] static std::shared_ptr<Session> make(Init init) noexcept try {
        if(!init.identity.owner || !timeline_project_actions::s::d::wire::nonzero(init.identity.project) ||
           !init.currentProject || !init.media.render || !init.media.prove || !init.attachTransport)return {};
        auto session=std::shared_ptr<Session>(new Session(std::move(init)));
        return session->transport_?std::move(session):std::shared_ptr<Session>{};
    } catch(...) {return {};}

    // All methods below except retireNow() and auditionOwner() run on the
    // same serialized worker that owns the project and the borrowed editor.
    [[nodiscard]] bool enter(bool explicitVisit) noexcept {
        if(!explicitVisit || entered_ || retired_.load(std::memory_order_acquire) || !projectMatches(project()))
            return false;
        entered_=true;audition_.service();return true;
    }
    [[nodiscard]] bool choose(const Choose& request) noexcept {
        service();
        const auto now=project();
        if(!available() || request.displayed!=now || !projectMatches(now) ||
           !request.gesture || request.gesture<=selectionThrough_)return false;
        selectionThrough_=request.gesture; // even an invalid range never gains authority on replay
        const auto bounds=request.range;
        if(!now.view.instance || !now.view.revision || !now.view.media ||
           (now.rate!=44100 && now.rate!=48000) || !bounds.valid() || !now.extent.valid() ||
           bounds.begin<now.extent.begin || bounds.end>now.extent.end ||
           bounds.end-bounds.begin>Frame(now.rate)*app::maxSelectionSeconds)return false;
        // Seal before replacing the managed window, without moving the shared
        // playhead or accidentally starting a fresh output.
        seal();selected_=w::Window{now.view,now.owner,request.gesture,bounds};
        audition_.service();
        return available();
    }
    // Required hook before replacing the Owner's editor/project/media or when
    // the real reviewed transport reports external invalidation. Repainting a
    // snapshot alone is not the synchronous audio fence.
    void beforeProjectChange() noexcept {
        seal();selected_.reset();audition_.service();
    }
    void service() noexcept {
        if(!available() || (selected_ && !activeWindow(project()))) {
            if(selected_)seal();
            selected_.reset();
        }
        audition_.service();
    }

    // Back/Hide/Close permanently retire this visit. May be called from GUI:
    // seal this exact callback immediately, then enqueue service() before
    // releasing the executor. This API never makes a native call on the GUI.
    void retireNow() noexcept {
        retired_.store(true,std::memory_order_release);
        seal(); // always perform exact synchronous fence before returning
        audition_.deny();
    }
    // Finish on serialized worker; failed close retains the original route.
    // Retry only on an explicit operation, never from paint/seek/new visit.
    [[nodiscard]] bool settle(bool explicitlyRetry=false) noexcept {
        service();
        if(explicitlyRetry && !audition_.retryClose())return false;
        try {return !transport_.occupied || !transport_.occupied();} catch(...) {return false;}
    }
    // Alias retains the whole Session (including shared cursor and ports) for
    // queued Controls operations. Never expose a separately owning Owner.
    [[nodiscard]] std::shared_ptr<o::Owner> auditionOwner() noexcept {
        auto session=weak_from_this().lock();
        return session?std::shared_ptr<o::Owner>(std::move(session),&audition_):nullptr;
    }
private:
    explicit Session(Init init)
        :projectKey_(init.identity.project),ownerId_(init.identity.owner),
         projectNow_(std::move(init.currentProject)),media_(std::move(init.media)),cursor_(init.initialPlayhead),
         transport_(init.attachTransport(cursor_)),
         audition_({
            [this]{return live();},
            [this](const w::Window& requested,std::stop_token stop) {
                if(!sameWindow(requested))return w::Preview{w::Status::staleEdit};
                return media_.render(requested,[this]{return activeWindow(project());},stop);
            },
            [this](const w::Authority& authority,std::stop_token stop)->std::optional<o::SourceWitness> {
                if(!sameWindow(authority.window))return {};
                return media_.prove(authority,[this]{return activeWindow(project());},stop);
            },
            [this](const a::Ticket& t,Frame prior,Frame next) {
                return !t.stop.stop_requested() && sameWindow(t.window) &&
                       next==t.window.extent.begin && cursor_.seek(prior,next);
            },
            [this](const o::Playback& p) {
                return p.permitted() && sameWindow(p.ticket.window) && transport_.begin(p);
            },
            [this](const o::Playback& p){return transport_.close(p);}
         }) {}
    [[nodiscard]] bool available() const noexcept {
        return entered_ && !retired_.load(std::memory_order_acquire);
    }
    [[nodiscard]] Project project() const noexcept try {return projectNow_();} catch(...) {return {};}
    [[nodiscard]] bool projectMatches(const Project& p) const noexcept {
        return p.owner==ownerId_ && p.view.project==projectKey_;
    }
    [[nodiscard]] std::optional<w::Window> activeWindow(const Project& p) const noexcept {
        if(!available() || !selected_ || !projectMatches(p) ||
           selected_->editor!=p.view || selected_->extent.begin<p.extent.begin ||
           selected_->extent.end>p.extent.end || (p.rate!=44100 && p.rate!=48000))return {};
        return selected_;
    }
    [[nodiscard]] bool sameWindow(const w::Window& wanted) const noexcept {
        return activeWindow(project())==wanted;
    }
    [[nodiscard]] o::Live live() const {
        const auto now=project();
        if(!available() || !projectMatches(now))return {};
        const auto exact=activeWindow(now);
        return {{exact.value_or(w::Window{}),now.rate,cursor_.current(),{}},
                exact?transport_.current():std::nullopt,true};
    }
    void seal() noexcept {
        // A teardown fence is logically noexcept/nonblocking. If an injected
        // adapter violates that contract, deny the whole visit permanently.
        try {if(transport_.seal)transport_.seal();}
        catch(...) {retired_.store(true,std::memory_order_release);audition_.deny();}
    }
    const timeline_project_actions::s::d::Key projectKey_;
    const Id ownerId_;
    const std::function<Project()> projectNow_;
    const MediaPorts media_;
    r::SharedTimelineCursor cursor_;
    const TransportPorts transport_;
    o::Owner audition_;
    std::optional<w::Window> selected_;
    Id selectionThrough_{};
    bool entered_{};
    std::atomic_bool retired_{};
};
}
