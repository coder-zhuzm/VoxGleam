// MIT. Optional linked-edit project pilot. The host owns the project,
// verified source selections, and serialized storage executor.
#pragma once
#include "apps/desktop/timeline_project_buttons.hpp"

#if (defined(__linux__) && defined(SYS_renameat2)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
namespace voxgleam::desktop::timeline_project_actions {
class PilotPanel final : public juce::Component {
public:
    struct Snapshot {
        View view;
        std::size_t verifiedSources{};
        std::vector<timeline::Clip> clips;
    };
    struct Host {
        // Owner-thread projection, not an I/O operation or media inspection.
        std::function<Snapshot()> current;
        // Serialized non-audio storage; use a fresh authorized Observation
        // for each recheck. Post a completion to the UI using a SafePointer.
        Buttons::Submit dispatch;
        // Only explicit UI action launches source selection. Host alone
        // verifies the linked RAW+Wet originals and retires stale grants.
        std::function<void()> chooseSources;
        // On the view owner, synchronously compare expected scope and replace
        // the editor ONLY when still ready. On success issue a fresh
        // editor instance; return false without changing anything on failure.
        std::function<bool(const View&,timeline::Editor)> adopt;
    };

    explicit PilotPanel(Host host)
        : host_(std::move(host)),
          buttons_([this] {return view();},
              [this](Ticket t,Work work) {host_.dispatch(std::move(t),std::move(work));}) {
        sourcePicker_.setComponentID("timeline.pilot.choose-media");
        sourcePicker_.setButtonText(utf("选择干湿轨素材…"));
        sourcePicker_.onClick=[this] {if(isShowing() && host_.chooseSources) host_.chooseSources();};
        sources_.setComponentID("timeline.pilot.media-count");
        clips_.setComponentID("timeline.pilot.clips");
        clips_.setMultiLine(true,false);
        clips_.setReadOnly(true);
        clips_.setCaretVisible(false);
        clips_.setScrollbarsShown(true);
        clips_.setTitle(utf("剪辑片段与帧范围"));
        adoptionStatus_.setComponentID("timeline.pilot.adoption-status");
        buttons_.selectionRejected=[this] {
            notice("请选择本机私有目录中的 .vgedits 文件。");
        };
        addAndMakeVisible(sourcePicker_);addAndMakeVisible(sources_);
        addAndMakeVisible(buttons_);addAndMakeVisible(clips_);addAndMakeVisible(adoptionStatus_);
        refresh();
    }

    void resized() override {
        auto area=getLocalBounds().reduced(8);
        auto media=area.removeFromTop(28);
        sourcePicker_.setBounds(media.removeFromLeft(std::min(174,media.getWidth())).reduced(2));
        sources_.setBounds(media.reduced(2));
        buttons_.setBounds(area.removeFromTop(58));
        adoptionStatus_.setBounds(area.removeFromBottom(26));
        clips_.setBounds(area.reduced(2));
    }

    // Also call on source renewal, editor changes and project replacement.
    // Refresh never reads a file, dispatches a job or restores an editor.
    void refresh() {
        const auto state=snapshot();
        sourcePicker_.setEnabled(bool(host_.chooseSources) && s::d::wire::nonzero(state.view.project));
        sources_.setText(utf("已确认素材：")+juce::String(static_cast<juce::int64>(state.verifiedSources)),juce::dontSendNotification);
        juce::String lines;
        for(const auto& c:state.clips) {
            if(!c.sourceRange.valid() || c.timelineBegin>timeline::maxFrame-(c.sourceRange.end-c.sourceRange.begin)) continue;
            lines << "#" << number(c.id) << utf("  时间轴 ") << number(c.timelineBegin) << "–"
                  << number(c.timelineBegin+(c.sourceRange.end-c.sourceRange.begin)) << utf("  源帧 ")
                  << number(c.sourceRange.begin) << "–" << number(c.sourceRange.end) << "\n";
        }
        if(lines.isEmpty()) lines=utf("暂无片段");
        // Keep scroll/selection stable on identical observations.
        if(clips_.getText()!=lines) clips_.setText(lines,false);
        buttons_.refresh();
    }

    // Called by the workstation before closing or switching away. Work from
    // previous panel lifetimes must not be delivered into another panel.
    void retire() {
        buttons_.retire();
        notice("");
    }

    void finish(const Ticket& ticket,s::Result result) {
        if(!isShowing()) return;
        // A core open may be valid but no longer match the owner by the time
        // the worker posts back. Never install it without finishing its ticket.
        if(!buttons_.finish(ticket,result)) {refresh();return;}
        notice("");
        if(result.status==s::Status::opened) {
            if(!result.editor || !host_.adopt || !host_.adopt(ticket.view,std::move(*result.editor)))
                notice("工程未替换。请重新确认当前工程与素材。");
        }
        refresh();
    }

private:
    static juce::String utf(const char* value) {return juce::String::fromUTF8(value);}
    static juce::String number(Id n) {return juce::String(static_cast<juce::uint64>(n));}
    void notice(const char* value) {adoptionStatus_.setText(utf(value),juce::dontSendNotification);}
    [[nodiscard]] Snapshot snapshot() const {
        return host_.current?host_.current():Snapshot{};
    }
    [[nodiscard]] View view() const {
        // Snapshot may copy clip metadata; never decode, enumerate or inspect
        // media just because buttons refreshed or a chooser came back.
        return host_.dispatch && host_.adopt?snapshot().view:View{};
    }

    Host host_;
    Buttons buttons_;
    juce::TextButton sourcePicker_;
    juce::Label sources_,adoptionStatus_;
    juce::TextEditor clips_;
};
}
#endif
