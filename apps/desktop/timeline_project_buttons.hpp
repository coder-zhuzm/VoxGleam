// MIT. Optional linked-project toolbar; the default desktop does not mount it.
#pragma once
#include "apps/desktop/timeline_project_actions.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

#if (defined(__linux__) && defined(SYS_renameat2)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
namespace voxgleam::desktop::timeline_project_actions {
class Buttons final : public juce::Component {
public:
    using ViewNow=std::function<View()>;
    // Dispatch to a serialized worker and return promptly. On completion the
    // host posts to the UI thread, tests finish(ticket, result), then either displays
    // the exact storage status or adopts the editor with a new instance ID.
    using Submit=std::function<void(Ticket,Work)>;
    Buttons(ViewNow now,Submit submit):now_(std::move(now)),submit_(std::move(submit)) {
        save_.setButtonText(juce::String::fromUTF8("另存剪辑工程…"));
        open_.setButtonText(juce::String::fromUTF8("打开剪辑工程…"));
        save_.setComponentID("timeline.project.save-as");open_.setComponentID("timeline.project.open");
        addAndMakeVisible(open_);addAndMakeVisible(save_);addAndMakeVisible(status_);
        status_.setComponentID("timeline.project.status");
        open_.onClick=[this]{pick(s::Request::openChosen);};save_.onClick=[this]{pick(s::Request::saveNew);};
        refresh();
    }
    ~Buttons() override {actions_.cancel();}
    void visibilityChanged() override {if(!isShowing()) actions_.cancel();else refresh();}
    void parentHierarchyChanged() override {if(!isShowing()) actions_.cancel();else refresh();}
    void refresh() {
        const auto view=now_?now_():View{};
        const bool enabled=!actions_.busy() && submit_ && s::d::wire::nonzero(view.project) && view.instance && view.media;
        open_.setEnabled(enabled); save_.setEnabled(enabled && view.revision);
    }
    void resized() override {
        auto bounds=getLocalBounds();auto area=bounds.removeFromTop(30);status_.setBounds(bounds); open_.setBounds(area.removeFromLeft(area.getWidth()/2).reduced(2));
        save_.setBounds(area.reduced(2));
    }
    void retire() {actions_.cancel();picker_.reset();refresh();}
    [[nodiscard]] bool finish(const Ticket& t,const s::Result& result) {
        const auto ok=actions_.finish(t,now_?now_():View{});
        if(ok) status_.setText(juce::String::fromUTF8(feedback(result)),juce::dontSendNotification);
        refresh();return ok;
    }
    // Called for a rejected completed native selection (not for cancel).
    std::function<void()> selectionRejected;
private:
    void pick(s::Request request) {
        if(!isShowing() || !now_ || !submit_) return;
        auto ticket=actions_.begin(request,now_());if(!ticket) return;
        try {
            const bool save=request==s::Request::saveNew;
            pickerSerial_=ticket->serial;
            picker_=std::make_unique<juce::FileChooser>(save?save_.getButtonText():open_.getButtonText(),
                                                        juce::File{},"*.vgedits",true);
            refresh();
            picker_->launchAsync((save?juce::FileBrowserComponent::saveMode:juce::FileBrowserComponent::openMode) |
                                 juce::FileBrowserComponent::canSelectFiles,
                [safe=juce::Component::SafePointer<Buttons>(this),t=*ticket](const juce::FileChooser& chooser){
                    if(!safe || safe->picker_.get()!=&chooser || t.stop.stop_requested()) return;
                    if(!safe->isShowing()) {safe->actions_.dismiss(t);return;}
                    const auto target=chooser.getResult();
                    const bool explicitFile=target!=juce::File{};
                    const auto path=explicitFile ? std::filesystem::path(target.getFullPathName().toRawUTF8()) :
                                                  std::filesystem::path{};
                    const auto current=safe->now_();
                    auto job=safe->actions_.selected(t,current,path);
                    // Do not destroy the native picker inside its own callback.
                    juce::MessageManager::callAsync([safe,old=&chooser,t]{
                        if(safe && safe->picker_.get()==old && safe->pickerSerial_==t.serial) {
                            safe->picker_.reset();safe->refresh();
                        }
                    });
                    if(job) {
                        try {auto submit=safe->submit_;submit(t,std::move(*job));}
                        catch(...) {if(safe) {safe->actions_.dismiss(t);safe->refresh();}}
                    }
                    else if(explicitFile && current==t.view && safe->selectionRejected) safe->selectionRejected();
                });
        } catch(...) {actions_.dismiss(*ticket);picker_.reset();refresh();return;}
    }
    ViewNow now_;Submit submit_;
    Actions actions_;
    juce::TextButton open_,save_;
    juce::Label status_;
    Id pickerSerial_{};
    std::unique_ptr<juce::FileChooser> picker_;
};
}
#endif
