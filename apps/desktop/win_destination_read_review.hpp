#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/recording/windows_folder_acl_observation.hpp"
#include <functional>
#include <limits>
#include <utility>

namespace voxgleam::recording::windows_destination_identity {
// Private build: one display-only receipt. Does not expose a handle or
// change any permission. Never use this to infer write or capture readiness.
class ReadOnlyFolderReview final {
public:
    using Shape=windows_folder_acl_observation::Shape;

    [[nodiscard]] static std::optional<ReadOnlyFolderReview> inspect(std::wstring_view selected) noexcept try {
        auto opened=openExisting(selected,ReadScope::securityDescriptor);
        if(opened.status!=Status::ready || !opened.directory) return {};
        auto& folder=*opened.directory;
        const auto id=folder.current();
        if(!id || folder.chain_.empty()) return {};
        const auto shape=securityShape(folder.chain_.back().get(),*id);
        if(folder.current()!=id || shape==Shape::staleObject ||
           shape==Shape::notPlainFixedNtfs || shape==Shape::inheritableHandle) return {};
        return ReadOnlyFolderReview(std::move(folder),*id,shape);
    } catch(...) {return {};}

    ReadOnlyFolderReview(ReadOnlyFolderReview&&) noexcept=default;
    ReadOnlyFolderReview& operator=(ReadOnlyFolderReview&&) noexcept=default;
    ReadOnlyFolderReview(const ReadOnlyFolderReview&)=delete;
    Shape observed() const noexcept {return shape_;}
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW) && defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
    std::optional<FileIdentity> fixedFixtureObject() const noexcept {return pinned_.current();}
#endif
private:
    ReadOnlyFolderReview(Directory&& folder,FileIdentity exact,Shape shape) noexcept
        :pinned_(std::move(folder)),id_(exact),shape_(shape) {}
    static Shape securityShape(HANDLE directory,const FileIdentity& exact) noexcept {
        HANDLE processToken{};
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&processToken)) return Shape::unavailable;
        const detail::Handle token(processToken);
        alignas(TOKEN_USER) std::array<std::byte,sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE> data{};
        DWORD written{};
        if(!GetTokenInformation(token.get(),TokenUser,data.data(),static_cast<DWORD>(data.size()),&written) ||
           written<sizeof(TOKEN_USER)) return Shape::unavailable;
        const auto owner=reinterpret_cast<const TOKEN_USER*>(data.data())->User.Sid;
        return windows_folder_acl_observation::observe(directory,exact,owner).shape;
    }
    Directory pinned_;
    FileIdentity id_;
    Shape shape_;
};
}

namespace desktop {
class WinDestinationReadReview final : public juce::Component {
    using Review=voxgleam::recording::windows_destination_identity::ReadOnlyFolderReview;
    using Shape=Review::Shape;
    static juce::String tr(const char* s) {return juce::String::fromUTF8(s);}
public:
    struct Row {
        std::uint64_t catalog{},slot{},visit{};
        friend bool operator==(const Row&,const Row&)=default;
        explicit operator bool() const noexcept {return catalog && slot && visit;}
    };
    // Test chooser is passed only by the existing fake-consent host fixture;
    // the product has a single JUCE open-mode chooser with no save/mkdir route.
    using Complete=std::function<void(juce::File)>;
    using Present=std::function<void(Complete)>;
    explicit WinDestinationReadReview(std::function<Row()> source,Present test={})
        :source_(std::move(source)),test_(std::move(test)) {
        addAndMakeVisible(choose_);addAndMakeVisible(confirm_);addAndMakeVisible(note_);
        choose_.setComponentID("winFolderRead.choose");
        confirm_.setComponentID("winFolderRead.confirm");
        note_.setComponentID("winFolderRead.status");
        choose_.setButtonText(tr("选择目录"));
        confirm_.setButtonText(tr("只读核对"));
        choose_.onClick=[this]{choose();};
        confirm_.onClick=[this]{confirm();};
        render();
    }
    ~WinDestinationReadReview() override {retire();}
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
    struct DisplayReview {
        std::uint64_t observedVisit{};
        bool failed{};
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
        std::optional<voxgleam::recording::windows_destination_identity::FileIdentity> file;
#endif
    };
    [[nodiscard]] bool pendingPicker() const noexcept {return pending_;}
    [[nodiscard]] DisplayReview displayReview(Row exact) const {
        if(exact!=row_ || !current()) return {};
        DisplayReview observation{checked_?visit_:0,failed_
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
            ,checked_?checked_->fixedFixtureObject():std::nullopt
#endif
        };
        return observation; // viewing information, never creation approval
    }
    std::function<void()> onDisplayChange;
#endif
    void follow(Row row) {
        if(row_==row) return;
        row_=row;
        retire();
        render();
    }
    void resized() override {
        auto area=getLocalBounds();
        auto actions=area.removeFromTop(26);
        choose_.setBounds(actions.removeFromLeft(110));
        actions.removeFromLeft(6);
        confirm_.setBounds(actions.removeFromLeft(110));
        note_.setBounds(area);
    }
private:
    [[nodiscard]] bool current() const {
        return row_ && !exhausted_ && isShowing() && source_ && source_()==row_;
    }
    void retire() noexcept {
        pending_=false;
        if(visit_==(std::numeric_limits<std::uint64_t>::max)()) exhausted_=true;
        else ++visit_;
        candidate_=juce::File{};
        checked_.reset();
        failed_=false;
        auto old=std::move(chooser_);
    }
    void choose() {
        if(!current() || pending_) return;
        retire();
        if(!current()) {render();return;}
        pending_=true;
        const auto ticket=visit_;
        const auto original=row_;
        const juce::Component::SafePointer<WinDestinationReadReview> safe(this);
        render();
        const auto complete=[safe,ticket,original](juce::File chosen) {
            if(safe) safe->complete(ticket,original,std::move(chosen));
        };
        try {
            if(test_) {test_(complete);return;}
            // JUCE non-native, open directories only: no shell MRU and the
            // save-mode New Folder button is absent. No initial saved path.
            chooser_=std::make_shared<juce::FileChooser>(tr("选择已有本机目录（只读）"),
                    juce::File{},juce::String{},false,false,this);
            const auto liveDialog=chooser_;
            liveDialog->launchAsync(juce::FileBrowserComponent::openMode |
                                  juce::FileBrowserComponent::canSelectDirectories,
                [complete](const juce::FileChooser& dialog){complete(dialog.getResult());});
        } catch(...) {if(safe) safe->complete(ticket,original,{});}
    }
    void complete(std::uint64_t ticket,Row original,juce::File candidate) {
        if(!pending_ || ticket!=visit_ || original!=row_ || !current()) return;
        // Keep the chooser through the callback; retire before another
        // explicit visit or on leaving the parent. No file is opened here.
        pending_=false;
        candidate_=std::move(candidate);
        render();
    }
    void confirm() {
        if(!current() || pending_ || candidate_==juce::File{} || checked_ || failed_) return;
        const auto path=candidate_.getFullPathName();
        const auto visit=visit_;
        const auto selected=row_;
        const juce::Component::SafePointer<WinDestinationReadReview> safe(this);
        auto observation=Review::inspect(path.toWideCharPointer());
        if(!safe || safe->visit_!=visit || safe->row_!=selected || !safe->current()) return;
        safe->checked_=std::move(observation);
        safe->failed_=!safe->checked_;
        safe->render();
    }
    void render() {
        const bool live=static_cast<bool>(row_) && !exhausted_;
        choose_.setEnabled(live && !pending_);
        confirm_.setEnabled(live && !pending_ && candidate_!=juce::File{} && !checked_ && !failed_);
        juce::String text=tr("先选择录音输入行。目录核对与麦克风许可无关。");
        if(live) {
            text=tr("选择已有目录，只读观察；不检查写入许可，不会开始录音。");
            if(pending_) text=tr("等待选择目录；可以取消。");
            else if(failed_) text=tr("无法固定此本机目录或读取安全描述符；未获写入许可。");
            else if(checked_) {
                const auto shape=checked_->observed();
                text=shape==Shape::ownerOnlyTestShape?tr("已固定目录；本次 ACL 观察仅含当前所有者。"):
                    shape==Shape::broad || shape==Shape::inheritedOrUnprotected?
                    tr("已固定目录；本次 ACL 观察包含其他主体或继承规则。"):
                    tr("已固定目录；本次 ACL 观察未确认。");
                text+=tr(" 不代表可写入或录音。");
            } else if(candidate_!=juce::File{})
                text=tr("已选择：")+candidate_.getFileName()+tr("。点击「只读核对」确认。");
        }
        note_.setText(text,juce::dontSendNotification);
        note_.setTooltip(text);
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
        if(onDisplayChange) onDisplayChange();
#endif
    }
    std::function<Row()> source_;
    Present test_;
    Row row_{};
    std::uint64_t visit_{};
    bool pending_{},failed_{},exhausted_{};
    juce::File candidate_;
    std::optional<Review> checked_;
    std::shared_ptr<juce::FileChooser> chooser_;
    juce::TextButton choose_,confirm_;
    juce::Label note_;
};
}
