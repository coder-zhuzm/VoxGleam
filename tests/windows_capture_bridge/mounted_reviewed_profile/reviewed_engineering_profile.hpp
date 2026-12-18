#pragma once

#include "apps/desktop/windows_reviewed_capture_host.hpp"
#include "core/recording/windows_destination_identity.hpp"
#include "tests/windows_capture_bridge/reviewed_capture_fake.hpp"

namespace vg_mounted_reviewed_fixture {
namespace ju=juce;
namespace pane=desktop::windows_reviewed_capture;
namespace di=voxgleam::recording::windows_destination_identity;

// This app can exercise review but cannot return an input port even if
// Start were enabled accidentally. It never links a real WinRT provider.
class ReviewOnly final : public w::Backend {
    struct ReviewWorker final : Worker {
        ReviewWorker(std::unique_ptr<Worker> underlying,std::atomic_uint& denied)
            :worker(std::move(underlying)),denials(denied) {}
        std::optional<Delivered> take(const std::shared_ptr<h::Broker>&,Id) noexcept override {
            ++denials;return {};
        }
        std::optional<Delivered> takeReviewed(const std::shared_ptr<h::Broker>&,Id,h::ReviewAction,
                                              Id,unsigned) noexcept override {
            ++denials;return {};
        }
        std::optional<h::FormatReview> review(const std::shared_ptr<h::Broker>& broker,
                                               Id nonce,h::ReviewAction action) noexcept override {
            return worker?worker->review(broker,nonce,action):std::nullopt;
        }
        std::unique_ptr<Worker> worker;
        std::atomic_uint& denials;
    };
public:
    w::sel::Read read(const w::sel::Refresh& refresh) override {return fake.read(refresh);}
    t::wf::NativeFormat shape(const t::act::Target&) noexcept override {return {};}
    bool request(const std::shared_ptr<h::Broker>& broker,Id nonce) noexcept override {
        return fake.request(broker,nonce);
    }
    std::unique_ptr<Worker> ownerThread() noexcept override try {
        return std::make_unique<ReviewWorker>(fake.ownerThread(),deliveryAttempts);
    } catch(...) {return {};}
    SDK fake;
    std::atomic_uint deliveryAttempts{};
};
class Reader final : public w::RefreshReader {
public:
    explicit Reader(std::shared_ptr<ReviewOnly> review):review_(std::move(review)) {}
    w::sel::Read read(const w::sel::Refresh& ticket) override {return review_->read(ticket);}
private:
    std::shared_ptr<ReviewOnly> review_;
};
class Executor final : public w::RefreshExecutor {
public:
    bool submit(std::shared_ptr<w::RefreshWork> work) noexcept override try {
        std::thread([job=std::move(work)]{job->read();job->retired();}).detach();
        return true;
    } catch(...) {return false;}
};

class Profile final : public ju::Component, private ju::Timer {
public:
    // The only possible choices are these already created disposable
    // fixture folders; there is no path textbox, Explorer, or user data.
    Profile(w::fs::path approvedFixture,w::fs::path occupiedFixture)
        : backend_(std::make_shared<ReviewOnly>()),permission_(std::make_shared<Grant>()),
          bridge_(std::make_shared<w::Bridge>(backend_,std::make_shared<Cookies>(),permission_,
                   true,w::Mode::retainedReviewCandidate,
                   w::RefreshPorts{std::make_shared<Reader>(backend_),std::make_shared<Executor>()})),
          host_(bridge_,{[this](auto complete){present(std::move(complete));},{}},true),
          folders_{std::move(approvedFixture),std::move(occupiedFixture)} {
        backend_->fake.guard=permission_;
        banner_.setText(txt("Windows 工程验证 · 合成设备和权限 · 不开启麦克风、不写 WAV"),ju::dontSendNotification);
        banner_.setColour(ju::Label::textColourId,ju::Colours::orange);
        note_.setText(txt("选择只读工程验证入口。"),ju::dontSendNotification);
        addAndMakeVisible(banner_);
        addAndMakeVisible(existing_);
        addAndMakeVisible(back_);
        addAndMakeVisible(note_);
        addChildComponent(host_);
        addChildComponent(choices_);
        addChildComponent(confirm_);
        host_.setComponentID("engineering.reviewed.host");
        existing_.setComponentID("engineering.reviewed.open");
        back_.setComponentID("engineering.reviewed.back");
        confirm_.setComponentID("engineering.reviewed.folder.confirm");
        choices_.setComponentID("engineering.reviewed.folder.choices");
        note_.setComponentID("engineering.reviewed.folder.note");
        banner_.setComponentID("engineering.reviewed.banner");
        existing_.setButtonText(txt("打开 Windows 录音流程验证"));
        back_.setButtonText(txt("返回工程首页"));
        confirm_.setButtonText(txt("确认此测试目录"));
        choices_.setTextWhenNothingSelected(txt("选择一个预置测试目录"));
        choices_.addItem(txt("空测试目录"),1);
        choices_.addItem(txt("非空测试目录"),2);
        existing_.onClick=[this]{enter();};
        back_.onClick=[this]{leave();};
        confirm_.onClick=[this]{confirmFolder();};
        choices_.onChange=[this]{updateControls();};
        updateControls();
        startTimerHz(20);
    }
    ~Profile() override {
        stopTimer();
        leave();
    }
    [[nodiscard]] bool canClose() const noexcept {return !visible_ && !pending_.complete && host_.mayRelease();}
    [[nodiscard]] bool anyCaptureCalls() const noexcept {
        return backend_->deliveryAttempts || backend_->fake.state.started || backend_->fake.state.prepared ||
               backend_->fake.state.ports || backend_->fake.state.readmitted || backend_->fake.legacyTakes;
    }
    [[nodiscard]] const w::Bridge& bridge() const noexcept {return *bridge_;}
    [[nodiscard]] bool hasReviewedFixtureFolder() const noexcept {
        return reviewed_ && reviewed_->directory.sameReviewedSelection(reviewed_->receipt,reviewed_->epoch);
    }
    void leave() noexcept {
        visible_=false;
        pending_={};
        reviewed_.reset();
        host_.unmount(); // revokes exact synthetic worker/old chooser before remount
        host_.setVisible(false);
        note_.setText(txt("选择只读工程验证入口。"),ju::dontSendNotification);
        updateControls();
    }
    void resized() override {
        auto r=getLocalBounds().reduced(12,10);
        banner_.setBounds(r.removeFromTop(32));
        auto nav=r.removeFromTop(34);
        existing_.setBounds(nav.removeFromLeft(240).reduced(2));
        back_.setBounds(nav.removeFromRight(130).reduced(2));
        note_.setBounds(r.removeFromBottom(26));
        auto chooser=r.removeFromBottom(34);
        confirm_.setBounds(chooser.removeFromRight(138).reduced(2));
        choices_.setBounds(chooser.reduced(2));
        host_.setBounds(r);
    }
private:
    static ju::String txt(const char* s) {return ju::String::fromUTF8(s);}
    struct Reviewed {
        di::Directory directory;
        di::EmptyFolderReceipt receipt;
        Id epoch;
    };
    struct Pending {
        Id epoch{};
        pane::Host::Services::Complete complete;
        bool queued{};
    };
    void visibilityChanged() override {updateControls();}
    void timerCallback() override {updateControls();}
    void updateControls() {
        existing_.setEnabled(!visible_ && host_.mayRelease() && isShowing());
        back_.setEnabled(visible_);
        const auto choose=visible_ && bool(pending_.complete);
        choices_.setVisible(choose);
        choices_.setEnabled(choose && !pending_.queued);
        confirm_.setVisible(choose);
        confirm_.setEnabled(choose && !pending_.queued && choices_.getSelectedId()>0);
    }
    void enter() {
        if(visible_ || !isShowing() || !host_.mayRelease()) return;
        host_.setVisible(true);
        if(!host_.mount()) {host_.setVisible(false);return;}
        visible_=true;
        note_.setText(txt("请选择合成输入；测试目录只做实盘只读核验。"),ju::dontSendNotification);
        updateControls();
    }
    void present(pane::Host::Services::Complete complete) {
        if(!visible_ || pending_.complete || folderEpoch_==std::numeric_limits<Id>::max()) {
            complete({});
            return;
        }
        reviewed_.reset();
        pending_={++folderEpoch_,std::move(complete),false};
        choices_.setSelectedId(0,ju::dontSendNotification);
        note_.setText(txt("明确选择并确认已有的测试目录。"),ju::dontSendNotification);
        updateControls();
    }
    void confirmFolder() {
        const auto chosen=choices_.getSelectedId();
        if(!visible_ || !pending_.complete || pending_.queued || chosen<=0 ||
           static_cast<unsigned>(chosen)>folders_.size()) return;
        pending_.queued=true;
        const auto visit=pending_.epoch;
        updateControls();
        // Asynchronous like the real app chooser. A Back/re-entry between
        // explicit selection and its completion must not bind old proof.
        ju::MessageManager::callAsync([safe=SafePointer<Profile>(this),visit,chosen] {
            if(safe) safe->finishFolder(visit,static_cast<unsigned>(chosen-1));
        });
    }
    void finishFolder(Id visit,unsigned index) {
        if(!visible_ || !isShowing() || !visit || visit!=pending_.epoch ||
           !pending_.complete || index>=folders_.size()) return;
        auto complete=std::move(pending_.complete);
        pending_={};
        const auto& path=folders_[index];
        auto opened=di::openExisting(path.native());
        if(opened.status==di::Status::ready && opened.directory) {
            auto result=opened.directory->reviewDedicatedFolder(di::DedicatedChoice::ownerConfirmed,visit);
            if(result.status==di::DedicatedStatus::emptyNow && result.receipt &&
               opened.directory->sameReviewedSelection(*result.receipt,visit))
                reviewed_.emplace(Reviewed{std::move(*opened.directory),std::move(*result.receipt),visit});
        }
        const auto verified=hasReviewedFixtureFolder();
        note_.setText(txt(verified?"已只读核对：测试专用目录在核对时为空；不会录音。":
                                     "目录未通过空目录核验。"),ju::dontSendNotification);
        complete({verified?path:w::fs::path{},true,verified});
        updateControls();
    }
    std::shared_ptr<ReviewOnly> backend_;
    std::shared_ptr<Grant> permission_;
    std::shared_ptr<w::Bridge> bridge_;
    pane::Host host_;
    const std::array<w::fs::path,2> folders_;
    ju::Label banner_,note_;
    ju::TextButton existing_,back_,confirm_;
    ju::ComboBox choices_;
    std::optional<Reviewed> reviewed_;
    Pending pending_;
    Id folderEpoch_{};
    bool visible_{};
};
}
