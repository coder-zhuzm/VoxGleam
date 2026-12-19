// SPDX-License-Identifier: MIT
// Standalone optional JUCE output picker. No native calls or mount.
#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS
#include "apps/desktop/timeline_mac_output_graph.hpp"
#include "apps/desktop/timeline_project_executor.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace voxgleam::desktop::timeline_mac_output_graph {
class OutputChooser final:public juce::Component {
public:
    using Reviewed=std::function<void(Menu)>;
    using Chosen=std::function<void(bool)>;
    struct Host {
        // Enqueue only; callbacks can return on the worker. No automatic scan.
        std::function<bool(Review,std::stop_token,Reviewed)> review;
        std::function<bool(RowKey,std::stop_token,Chosen)> choose;
        std::function<void()> dismiss;
    };
    static constexpr int preferredHeight=90;
    explicit OutputChooser(Host host):host_(std::move(host)),visibility_(*this) {
        make(open_,"timeline.output.open","输出设备…",[this]{begin(Review::open);});
        make(refresh_,"timeline.output.refresh","刷新",[this]{begin(Review::refresh);});
        make(confirm_,"timeline.output.confirm","确认输出",[this]{confirm();});
        make(cancel_,"timeline.output.cancel","取消",[this]{close();});
        options_.setComponentID("timeline.output.rows");
        options_.setTitle(u("明确选择输出设备"));
        options_.setTextWhenNothingSelected(u("选择输出设备"));
        options_.onChange=[this]{update();};
        status_.setComponentID("timeline.output.status");
        addAndMakeVisible(options_);addAndMakeVisible(status_);
        update();
    }
    ~OutputChooser() override {retire();}
    void retire() noexcept {
        retired_=true;
        try {close(false);}catch(...) {}
    }
    void resized() override {
        auto area=getLocalBounds().reduced(3);
        auto row=area.removeFromTop(34);
        open_.setBounds(row.removeFromLeft(115).reduced(2));
        auto details=area.removeFromTop(32);
        cancel_.setBounds(details.removeFromRight(58).reduced(2));
        confirm_.setBounds(details.removeFromRight(85).reduced(2));
        refresh_.setBounds(details.removeFromRight(58).reduced(2));
        options_.setBounds(details.reduced(2));
        status_.setBounds(row.reduced(2));
    }
private:
    struct Gesture {Frame id;std::stop_source stop;};
    class Visibility final:public juce::ComponentMovementWatcher {
    public:
        explicit Visibility(OutputChooser& owner):juce::ComponentMovementWatcher(&owner),owner_(owner) {}
    private:
        void componentMovedOrResized(bool,bool) override {}
        void componentPeerChanged() override {changed();}
        void componentVisibilityChanged() override {changed();}
        void changed(){if(owner_.isShowing())owner_.update();else owner_.close(false);}
        OutputChooser& owner_;
    };
    static juce::String u(const char* s){return juce::String::fromUTF8(s);}
    template<class Fn>
    void make(juce::TextButton& button,const char* id,const char* label,Fn fn) {
        button.setComponentID(id);button.setButtonText(u(label));button.onClick=std::move(fn);addAndMakeVisible(button);
    }
    void show(const juce::String& text){status_.setText(text,juce::dontSendNotification);}
    void clearRows() {
        rows_.clear();options_.clear(juce::dontSendNotification);
        options_.setSelectedId(0,juce::dontSendNotification);
    }
    [[nodiscard]] bool eligible() const noexcept {
        return !retired_ && isShowing() && host_.review && host_.choose && host_.dismiss;
    }
    [[nodiscard]] int selection() const noexcept {
        const auto i=options_.getSelectedId();
        return i>0 && static_cast<std::size_t>(i)<=rows_.size()?i-1:-1;
    }
    void update() {
        const auto enabled=eligible();
        open_.setEnabled(enabled&&!showingMenu_&&!pending_);
        refresh_.setVisible(showingMenu_);confirm_.setVisible(showingMenu_);
        cancel_.setVisible(showingMenu_);options_.setVisible(showingMenu_);
        refresh_.setEnabled(enabled&&showingMenu_&&!pending_);
        options_.setEnabled(enabled&&showingMenu_&&!pending_&&!rows_.empty());
        confirm_.setEnabled(enabled&&showingMenu_&&!pending_&&selection()>=0);
        cancel_.setEnabled(enabled&&showingMenu_);
    }
    [[nodiscard]] bool prepare() {
        if(!eligible() || pending_ || sequence_==std::numeric_limits<Frame>::max())return false;
        pending_.emplace(Gesture{++sequence_,{}});return true;
    }
    void begin(Review what) {
        if((what==Review::open)==showingMenu_ || !prepare())return;
        showingMenu_=true;clearRows();
        show(u("正在读取输出设备…"));update();
        const auto number=pending_->id;const auto stop=pending_->stop.get_token();
        bool queued=false;
        try {
            queued=host_.review(what,stop,[safe=juce::Component::SafePointer<OutputChooser>(this),number,stop](Menu result) noexcept {
                if(stop.stop_requested())return;
                try{(void)juce::MessageManager::callAsync([safe,number,menu=std::move(result)]() mutable {
                    if(safe)safe->receive(number,std::move(menu));
                });}catch(...) {}
            });
        } catch(...) {}
        if(!queued) {pending_.reset();show(u("无法读取输出设备。"));update();}
    }
    void receive(Frame number,Menu menu) {
        if(!eligible() || !showingMenu_ || !pending_ || pending_->id!=number || pending_->stop.stop_requested())return;
        pending_.reset();clearRows();
        if(menu.status==MenuStatus::ready)
            for(auto& row:menu.choices) {
                if(row.key.list!=menu.generation || !row.key.item)continue;
                const auto name=juce::String::fromUTF8(row.name.c_str());
                options_.addItem(name+u(" · ")+juce::String(row.rate)+u(" Hz · ")+transport(row.transport),
                                 static_cast<int>(rows_.size()+1));
                rows_.push_back(row.key);
            }
        options_.setSelectedId(0,juce::dontSendNotification); // never a default, including one candidate
        show(menu.status==MenuStatus::ready && !rows_.empty()?juce::String{}:
             menu.status==MenuStatus::ready?u("未找到匹配当前采样率的双声道输出。"):u("输出设备列表不可用。"));
        update();
    }
    void confirm() {
        const auto index=selection();
        if(!showingMenu_ || index<0 || !prepare())return;
        show(u("正在确认输出…"));update();
        const auto row=rows_[static_cast<std::size_t>(index)];
        const auto number=pending_->id;const auto stop=pending_->stop.get_token();
        bool queued=false;
        try {
            queued=host_.choose(row,stop,[safe=juce::Component::SafePointer<OutputChooser>(this),number,stop](bool chosen) noexcept {
                if(stop.stop_requested())return;
                try {(void)juce::MessageManager::callAsync([safe,number,chosen]{
                    if(safe)safe->confirmed(number,chosen);
                });}catch(...) {}
            });
        }catch(...) {}
        if(!queued){pending_.reset();show(u("无法确认当前输出。"));update();}
    }
    void confirmed(Frame number,bool selected) {
        if(!eligible() || !showingMenu_ || !pending_ || pending_->id!=number || pending_->stop.stop_requested())return;
        pending_.reset();
        if(selected) {
            showingMenu_=false;clearRows();show(u("已选择输出。"));
        } else {clearRows();show(u("设备列表已变化，请刷新。"));}
        update();
    }
    void close(bool notice=true) {
        if(pending_)pending_->stop.request_stop();
        pending_.reset();
        const auto menu=std::exchange(showingMenu_,false);
        if(menu) {
            clearRows();
            try {if(host_.dismiss)host_.dismiss();}catch(...) {}
            if(notice)show({});
        }
        update();
    }
    static juce::String transport(ep::Transport t) {
        switch(t) {
            case ep::Transport::builtIn:return u("内建");
            case ep::Transport::usb:return "USB";
            case ep::Transport::bluetooth:return u("蓝牙");
            default:return {};
        }
    }
    Host host_;
    std::optional<Gesture> pending_;
    std::vector<RowKey> rows_;
    Frame sequence_{};
    bool showingMenu_{},retired_{};
    juce::TextButton open_,refresh_,confirm_,cancel_;
    juce::ComboBox options_;
    juce::Label status_;
    Visibility visibility_;
};

// The caller schedules the existing Workbench owner projection/drain in
// changedOnWorker, never starts audio or inventories from that callback.
// Queue is the same serialized owner as the graph, source and output unit.
[[nodiscard]] inline OutputChooser::Host chooserPorts(std::shared_ptr<Coordinator> graph,
        timeline_project_executor::Serial::Queue enqueue,std::function<void()> changedOnWorker) {
    if(!graph || !enqueue || !changedOnWorker)return {};
    return {
        [graph,enqueue,changedOnWorker](Review what,std::stop_token stop,OutputChooser::Reviewed done) {
            return enqueue([graph,what,stop,done=std::move(done),changedOnWorker]() mutable {
                if(stop.stop_requested())return;
                if(what==Review::open)graph->dismiss(); // old canceled UI rows cannot linger or authorize
                auto menu=graph->review(what,true,stop);
                if(!stop.stop_requested()) {changedOnWorker();if(done)done(std::move(menu));}
            });
        },
        [graph,enqueue,changedOnWorker](RowKey row,std::stop_token stop,OutputChooser::Chosen done) {
            return enqueue([graph,row,stop,done=std::move(done),changedOnWorker] {
                if(stop.stop_requested())return;
                const auto accepted=graph->choose(row,true);
                if(accepted)changedOnWorker();
                if(!stop.stop_requested() && done)done(accepted);
            });
        },
        [graph,enqueue]{(void)enqueue([graph]{graph->dismiss();});}
    };
}
}
#endif
