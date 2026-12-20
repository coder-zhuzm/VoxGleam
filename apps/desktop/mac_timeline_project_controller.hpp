// SPDX-License-Identifier: MIT
#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT) && VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT && \
    (defined(__APPLE__) || (defined(__linux__) && defined(VOXGLEAM_BUILD_MAC_TIMELINE_PROJECT_FIXTURE)))
#include "apps/desktop/timeline_project_pilot_panel.hpp"
#include "apps/desktop/timeline_clip_edit_controls.hpp"
#include "apps/desktop/timeline_selected_pair_session.hpp"
#include "core/recording/native_paired_take_reader.hpp"
#if defined(__APPLE__)
#include <sys/attr.h>
#endif

namespace voxgleam::desktop::mac_timeline_project_controller {
namespace ses=timeline_selected_pair_session;
namespace edit=timeline_clip_edit;
namespace act=timeline_project_actions;
namespace reader=recording::native_paired_take_reader;
namespace reg=recording::native_paired_take_catalog;
namespace g=reader::g;
namespace r=reader::r;
using Id=timeline::Id;
namespace fs=std::filesystem;

// ATTR_VOL_INFO contributes no bytes; ATTR_VOL_UUID supplies a packed
// uuid_t following the length (Apple xnu getattrlist(2)).
#if defined(__APPLE__)
[[nodiscard]] inline std::optional<r::Key> volumeUuid(int authorized) noexcept {
    struct attrlist attrs{};
    attrs.bitmapcount=ATTR_BIT_MAP_COUNT;
    attrs.volattr=ATTR_VOL_INFO|ATTR_VOL_UUID;
    std::array<std::uint8_t,sizeof(std::uint32_t)+16> bytes{};
    if(::fgetattrlist(authorized,&attrs,bytes.data(),bytes.size(),0)!=0)return {};
    std::uint32_t length{};std::memcpy(&length,bytes.data(),sizeof(length));
    if(length!=bytes.size())return {};
    r::Key uuid{};std::copy_n(bytes.begin()+sizeof(length),uuid.size(),uuid.begin());
    return r::detail::nonzero(uuid)?std::optional{uuid}:std::nullopt;
}
#endif

class Workspace final : public juce::Component {
public:
    // Callable schedules on an app-owned non-UI, non-audio serial executor.
    // Never invoke inline, and don't destroy the executor with this view.
    using Queue=std::function<bool(std::function<void()>)>;
    struct Init {
        r::Key project{};
        Id freshOwner{};
        // Independently app-provisioned private catalog; not user-selected
        // and never taken from the project, the recording or the receipt.
        std::shared_ptr<const reg::Store> catalog;
        Queue enqueue;
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
        // Cross-thread exact packet fence. Retain the returned guard through
        // the real Owner mutation; this never invokes native audio on UI.
        std::function<std::shared_ptr<void>()> beforeAuditionChange;
#endif
#if defined(VOXGLEAM_BUILD_MAC_TIMELINE_PROJECT_FIXTURE)
        std::function<std::optional<r::Key>(int)> testVolume;
#endif
    };
    [[nodiscard]] static std::unique_ptr<Workspace> create(Init init) {
        if(!r::detail::nonzero(init.project) || !init.freshOwner || !init.catalog || !init.enqueue)return {};
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
        if(!init.beforeAuditionChange)return {};
#endif
        return std::unique_ptr<Workspace>(new Workspace(std::move(init)));
    }
    ~Workspace() override {retire();}
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    struct AuditionMedia {
        std::function<ses::audition::Project()> project;
        ses::audition::MediaPorts worker;
        ses::Owner::WriteWet exportWet;
    };
    [[nodiscard]] AuditionMedia audition() const {
        return {[owner=owner_]{return owner->auditionProject();},ses::Owner::auditionMedia(owner_),
                ses::Owner::wetExport(owner_)};
    }
#endif
    // Workbench calls before Back/Close/project replacement. Embed a new
    // instance, not another owner's reused serial number, when reopening.
    void retire() noexcept {cancelPair(); owner_->retire();edits_.retire();panel_.retire();}
    void visibilityChanged() override {if(!isShowing()) cancelPair();}
    void resized() override {
        auto a=getLocalBounds().reduced(8);auto header=a.removeFromTop(28);
        new_.setBounds(header.removeFromLeft(std::min(188,header.getWidth())).reduced(2));
        notice_.setBounds(header.reduced(2));
        if(a.getWidth()>=455) {
            auto project=a.removeFromLeft(a.getWidth()*46/100);
            a.removeFromLeft(6);
            panel_.setBounds(project);edits_.setBounds(a);
        } else {
            edits_.setBounds(a.removeFromBottom(edit::Controls::preferredHeight));panel_.setBounds(a);
        }
    }
private:
    struct Picked {reader::Choice exact;reader::fd::Fd group;};
    struct Pending {g::Scope scope;std::stop_source stop;};
    static juce::String text(const char* s) {return juce::String::fromUTF8(s);}
    explicit Workspace(Init init)
       :owner_(std::make_shared<ses::Owner>(init.project,init.freshOwner)),
        catalog_(std::move(init.catalog)),enqueue_(std::move(init.enqueue)),
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
        beforeAuditionChange_(std::move(init.beforeAuditionChange)),
#endif
#if defined(VOXGLEAM_BUILD_MAC_TIMELINE_PROJECT_FIXTURE)
        testVolume_(std::move(init.testVolume)),
#endif
        panel_(act::PilotPanel::Host{
            [this] {auto s=owner_->snapshot();return act::PilotPanel::Snapshot{s.view,s.confirmed,std::move(s.clips)};},
            [this](act::Ticket t,act::Work j) {store(std::move(t),std::move(j));},
            [this] {choose();},
            [this](const act::View& v,timeline::Editor e) {
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
                if(owner_->auditionProject().view!=v)return false;
                const auto fence=guardAudition();if(!fence)return false;
#endif
                return owner_->adopt(v,std::move(e));
            }
        }),
        edits_({[this] {
                 auto s=owner_->snapshot();
                 return edit::Snapshot{s.view,s.rate,!pending_ && owner_->live(),s.canUndo,std::move(s.clips),owner_->ownerGeneration()};
             },
             [this](edit::Intent intent,edit::Controls::Completion complete) {
                 return queueEdit(intent,std::move(complete));
             }}) {
        notice_.setComponentID("timeline.mac.selection-status");new_.setComponentID("timeline.mac.new");
        new_.setButtonText(text("用已确认素材新建剪辑"));
        new_.onClick=[this] {
            if(!isShowing() || pending_)return;
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
            const auto fence=guardAudition();if(!fence)return;
#endif
            say(owner_->newFromOnlySource()?"已新建剪辑，尚未写入文件。":"请先确认一组素材。");
            refresh();
        };
        addAndMakeVisible(new_);addAndMakeVisible(notice_);addAndMakeVisible(panel_);addAndMakeVisible(edits_);refresh();
    }
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    [[nodiscard]] std::shared_ptr<void> guardAudition() const noexcept try {
        return beforeAuditionChange_?beforeAuditionChange_():nullptr;
    } catch(...) {return {};}
#endif
    void say(const char* message){notice_.setText(text(message),juce::dontSendNotification);}
    void refresh() {
        auto s=owner_->snapshot();
        new_.setEnabled(!pending_ && !s.view.revision && s.confirmed==1);panel_.refresh();edits_.refresh();
    }
    void cancelPair() noexcept {
        if(pending_)pending_->stop.request_stop();
        pending_.reset();chooser_.reset();
    }
    void choose() {
        if(!isShowing() || !owner_->live() || pending_ || serial_==std::numeric_limits<Id>::max())return;
        const auto scope=owner_->scope(++serial_);if(!scope)return;
        pending_.emplace(Pending{*scope,{}});
        try {
            // New explicit native chooser. No remembered source pathname.
            chooser_=std::make_unique<juce::FileChooser>(text("选择已登记的干湿双轨录音目录"),
                                                         juce::File{},juce::String{},true);
            chooser_->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectDirectories,
               [safe=SafePointer<Workspace>(this),s=*scope](const juce::FileChooser& dialog) {
                   if(safe && safe->chooser_.get()==&dialog && safe->pending_ && safe->pending_->scope==s)
                       safe->picked(s,dialog.getResult());
               });
        } catch(...) {cancelPair();say("无法打开目录选择器。");}
        refresh();
    }
    [[nodiscard]] std::shared_ptr<Picked> pin(const g::Scope& scope,const juce::File& selected) const {
        if(selected==juce::File{})return {};
        const fs::path path(selected.getFullPathName().toRawUTF8());
        if(!path.is_absolute() || path!=path.lexically_normal() || path.native().find('\0')!=std::string::npos)return {};
#if defined(__APPLE__)
        const act::s::detail::local::NoMaterialize local;
        if(!local.ready || !act::s::detail::local::localMountTable(path.native()))return {};
#endif
        using Folder=::desktop::mac_capture_app::ReviewedCaptureFolder;
        const auto reviewed=Folder::pin(path,scope.chooser,true);
        const auto fd=reviewed?reviewed->borrow(path,scope.chooser):std::nullopt;
        reader::fd::Fd held(fd?::fcntl(*fd,F_DUPFD_CLOEXEC,3):-1);
        if(!held)return {};
        std::optional<r::Key> uuid;
#if defined(VOXGLEAM_BUILD_MAC_TIMELINE_PROJECT_FIXTURE)
        if(testVolume_)uuid=testVolume_(held.get());
#endif
#if defined(__APPLE__)
        if(!uuid)uuid=volumeUuid(held.get());
#endif
        if(!uuid)return {};
        return std::make_shared<Picked>(Picked{{scope,scope.chooser,held.get(),*uuid,true},std::move(held)});
    }
    void picked(g::Scope scope,const juce::File& selected) {
        std::shared_ptr<Picked> exact;
        try {if(isShowing() && owner_->scope(scope.chooser)==scope)exact=pin(scope,selected);}catch(...){}
        // Finish JUCE's native callback before destroying its chooser.
        juce::MessageManager::callAsync([safe=SafePointer<Workspace>(this),scope,exact,chosen=selected!=juce::File{}] {
            if(!safe || !safe->pending_ || safe->pending_->scope!=scope)return;
            safe->chooser_.reset();
            if(!safe->isShowing() || !exact) {
                safe->cancelPair();safe->say(chosen?"该目录无法安全确认。":"未选择素材。");safe->refresh();return;
            }
            safe->verify(scope,exact);
        });
    }
    void verify(g::Scope scope,std::shared_ptr<Picked> exact) {
        const auto stop=pending_->stop.get_token();
        auto owner=owner_;auto catalog=catalog_;auto lifetime=owner->lifetime();
        auto worker=[scope,exact=std::move(exact),stop,lifetime,owner,catalog,safe=SafePointer<Workspace>(this)
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
                     ,beforeChange=beforeAuditionChange_
#endif
                    ]() mutable {
            const auto current=[&](const g::Scope& s,Id h) {
                return !stop.stop_requested() && !lifetime.stop_requested() &&
                       s==scope && h==scope.chooser && owner->scope(scope.chooser)==scope;
            };
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
            auto outcome=ses::Owner::Install::invalid;
            try {
                auto prepared=reader::verifyChosen(exact->exact,*catalog,scope.catalog,current,stop);
                exact.reset();
                if(prepared && current(scope,scope.chooser) && beforeChange) {
                    const auto fence=beforeChange();
                    if(fence)outcome=owner->installNative(scope,std::move(*prepared),catalog,stop);
                }
            } catch(...) {}
            juce::MessageManager::callAsync([safe,scope,outcome] {
                if(safe)safe->finishNative(scope,outcome);
            });
#else
            std::optional<ses::Owner::Acceptance> result;
            try {
                auto prepared=reader::verifyChosen(exact->exact,*catalog,scope.catalog,current,stop);
                exact.reset();
                if(prepared) {
                    std::optional<r::Fields> approved;
                    const auto outcome=prepared->adopt(*catalog,scope,scope.chooser,scope.catalog,current,
                                                       [&](const r::Fields& seal){approved=seal;},stop);
                    if(outcome==g::Status::approved && approved) {
                        auto original=std::make_shared<reader::Prepared>(std::move(*prepared));
                        result.emplace(ses::Owner::Acceptance{original->selection(),*approved,
                          [original,scope,catalog,lifetime,seal=*approved](std::stop_token operation) {
                            // Retain prior user choices independently; retire
                            // all with the editor workspace, not each new pick.
                            const auto valid=[&](const g::Scope& s,Id h) {
                                return !lifetime.stop_requested() && s==scope && h==scope.chooser;
                            };
                            const auto seen=original->reobserve(*catalog,scope,scope.chooser,scope.catalog,valid,operation);
                            return seen && seen->registration && seen->registration->sealed==seal;
                          }});
                    }
                }
            } catch(...) {}
            juce::MessageManager::callAsync([safe,scope,result=std::move(result)]() mutable {
                if(safe)safe->install(scope,std::move(result));
            });
#endif
        };
        bool queued=false;try{queued=enqueue_(std::move(worker));}catch(...){}
        if(!queued) {cancelPair();say("未能启动核对。");refresh();return;}
        say("正在核对所选干湿轨…");
    }
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    void finishNative(const g::Scope& scope,ses::Owner::Install outcome) {
        if(!pending_ || pending_->scope!=scope || pending_->stop.stop_requested())return;
        cancelPair();
        if(!isShowing() || !owner_->live())return;
        using S=ses::Owner::Install;
        switch(outcome) {
            case S::accepted:case S::duplicate:say("已确认原始干湿轨。");break;
            case S::tooMany:say("已达到素材上限。");break;
            default:say("未能确认原始双轨。请选择当前工程已登记的完整录音。");break;
        }
        refresh();
    }
#else
    void install(const g::Scope& scope,std::optional<ses::Owner::Acceptance> approved) {
        if(!pending_ || pending_->scope!=scope || pending_->stop.stop_requested())return;
        cancelPair();
        if(!isShowing() || !owner_->live())return;
        using S=ses::Owner::Install;
        if(!approved)say("未能确认原始双轨。请选择当前工程已登记的完整录音。");
        else switch(owner_->install(scope,std::move(*approved))) {
            case S::accepted:case S::duplicate:say("已确认原始干湿轨。");break;
            case S::busy:say("工程正忙，请完成后重新选择。");break;
            case S::tooMany:say("已达到素材上限。");break;
            default:say("工程或素材已变化，未加入。");break;
        }
        refresh();
    }
#endif
    void store(act::Ticket ticket,act::Work work) {
        struct Job {act::Ticket ticket;act::Work work;};
        auto job=std::make_shared<Job>(Job{ticket,std::move(work)});
        if(!enqueue_([safe=SafePointer<Workspace>(this),owner=owner_,job] {
            auto r=std::make_shared<act::s::Result>(owner->storage(job->ticket,std::move(job->work)));
            juce::MessageManager::callAsync([safe,job,r] {
                if(safe && safe->isShowing()) {safe->panel_.finish(job->ticket,std::move(*r));safe->refresh();}
            });
        })) throw std::runtime_error("serial timeline worker refused job");
    }
    bool queueEdit(edit::Intent intent,edit::Controls::Completion complete) {
        if(!isShowing() || !owner_->live() || pending_ || !enqueue_)return false;
        return enqueue_([safe=SafePointer<Workspace>(this),owner=owner_,intent,done=std::move(complete)
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
                         ,beforeChange=beforeAuditionChange_
#endif
                        ]() mutable {
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
            auto status=timeline::Status::staleRevision;
            try {
                if(owner->auditionProject().view==intent.view && beforeChange) {
                    const auto fence=beforeChange();
                    if(fence)status=owner->editClips(intent);
                }
            } catch(...) {}
#else
            const auto status=owner->editClips(intent);
#endif
            juce::MessageManager::callAsync([safe,status,done=std::move(done)]() mutable {
                if(!safe || !safe->owner_->live())return;
                done(status);
                if(safe)safe->refresh();
            });
        });
    }
    std::shared_ptr<ses::Owner> owner_;
    std::shared_ptr<const reg::Store> catalog_;
    Queue enqueue_;
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    std::function<std::shared_ptr<void>()> beforeAuditionChange_;
#endif
#if defined(VOXGLEAM_BUILD_MAC_TIMELINE_PROJECT_FIXTURE)
    std::function<std::optional<r::Key>(int)> testVolume_;
#endif
    // Pending must be initialized before the Controls constructor asks for a snapshot.
    std::optional<Pending> pending_;
    act::PilotPanel panel_;
    edit::Controls edits_;
    juce::Label notice_;
    juce::TextButton new_;
    Id serial_{};
    std::unique_ptr<juce::FileChooser> chooser_;
};
}
#endif
