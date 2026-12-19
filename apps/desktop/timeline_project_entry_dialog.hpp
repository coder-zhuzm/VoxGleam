// SPDX-License-Identifier: MIT
#pragma once
#include "apps/desktop/timeline_project_bootstrap.hpp"
#include "apps/desktop/timeline_project_executor.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace voxgleam::desktop::timeline_project_entry {
namespace boot=timeline_project_bootstrap;

class Window final : public juce::DialogWindow {
public:
    struct Page {
        std::unique_ptr<juce::Component> content;
        std::function<void()> retire;
    };
    struct Ports {
        // Lazily acquires the app-owned worker on the explicit action only.
        std::function<timeline_project_executor::Serial::Queue()> queue;
        std::function<boot::Result(boot::Action,std::stop_token)> bootstrap;
        std::function<Page(const boot::Project&)> mount;
    };
    explicit Window(Ports ports,juce::Colour colour)
        :DialogWindow(translate("剪辑工程"),colour,true,true) {
        setUsingNativeTitleBar(true);
        setContentOwned(new Contents(std::move(ports),[this] {closeButtonPressed();}),false);
        setResizable(true,false);setResizeLimits(530,340,1280,950);
    }
    ~Window() override { retire(); }
    void closeButtonPressed() override {
        retire();
        exitModalState(0);
        setVisible(false);
    }
    void retire() noexcept {
        if (auto* b=static_cast<Contents*>(getContentComponent()))b->retire();
    }
private:
    static juce::String translate(const char* chars) {return juce::String::fromUTF8(chars);}
    class Contents final : public juce::Component {
    public:
        Contents(Ports ports,std::function<void()> close):ports_(std::move(ports)) {
            create_.setComponentID("timeline.entry.create");open_.setComponentID("timeline.entry.open");
            back_.setComponentID("timeline.entry.back");status_.setComponentID("timeline.entry.status");
            create_.setButtonText(translate("创建剪辑工作区"));
            open_.setButtonText(translate("打开剪辑工作区"));
            back_.setButtonText(translate("返回分析"));
            create_.onClick=[this]{run(boot::Action::createNew);};
            open_.onClick=[this]{run(boot::Action::openExisting);};
            back_.onClick=std::move(close);
            addAndMakeVisible(create_);addAndMakeVisible(open_);addAndMakeVisible(back_);addAndMakeVisible(status_);
            say("仅使用本机已登记的干湿轨。离开前请另存剪辑。");
            setSize(660,440);
        }
        ~Contents() override {retire();}
        void resized() override {
            auto area=getLocalBounds().reduced(12);
            auto buttons=area.removeFromTop(32);
            back_.setBounds(buttons.removeFromRight(104).reduced(3,2));
            create_.setBounds(buttons.removeFromLeft(148).reduced(3,2));
            open_.setBounds(buttons.removeFromLeft(148).reduced(3,2));
            status_.setBounds(area.removeFromTop(33).reduced(3,2));
            if(page_.content)page_.content->setBounds(area);
        }
        void retire() noexcept {
            if(retired_)return;
            retired_=true;
            if(pending_)pending_->request_stop();
            pending_.reset();
            try {if(page_.retire)page_.retire();}catch(...){}
        }
    private:
        void say(const char* s){status_.setText(translate(s),juce::dontSendNotification);}
        void buttons() {
            const bool available=!retired_ && !pending_ && !page_.content;
            create_.setEnabled(available);open_.setEnabled(available);
        }
        void run(boot::Action action) {
            if(!isShowing() || retired_ || pending_ || page_.content || !ports_.bootstrap ||
               !ports_.queue || serial_==std::numeric_limits<std::uint64_t>::max())return;
            try {
                auto enqueue=ports_.queue();
                if(!enqueue){say("离线工作器不可用。");return;}
                pending_.emplace();
                const auto token=pending_->get_token();
                const auto id=++serial_;
                auto bootstrap=ports_.bootstrap;
                if(!enqueue([safe=SafePointer<Contents>(this),token,id,action,bootstrap=std::move(bootstrap)] {
                    if(token.stop_requested()) return;
                    boot::Result result;
                    try {result=bootstrap(action,token);}catch(...){}
                    juce::MessageManager::callAsync([safe,token,id,result=std::move(result)]() mutable {
                        if(safe && !token.stop_requested())safe->finished(id,std::move(result));
                    });
                })) {
                    pending_.reset();say("离线工作器正忙，未执行。");buttons();return;
                }
                say(action==boot::Action::createNew?"正在创建私有剪辑工作区…":"正在打开已登记的剪辑工作区…");
                buttons();
            } catch(...) {pending_.reset();say("未能启动剪辑工作区。");buttons();}
        }
        void finished(std::uint64_t id,boot::Result result) {
            if(!pending_ || retired_ || !isShowing() || id!=serial_)return;
            pending_.reset();
            using S=boot::Status;
            switch(result.status) {
                case S::ready:
                    if(result.project && ports_.mount) {
                        // Message thread. Host must still be the same modal
                        // owner and its separate device routes remain closed.
                        try {page_=ports_.mount(*result.project);}catch(...){}
                    }
                    if(page_.content) {
                        addAndMakeVisible(*page_.content);
                        create_.setVisible(false);open_.setVisible(false);
                        say("剪辑工作区已打开。");
                        resized();
                    } else say("未能进入剪辑工作区。");
                    break;
                case S::exists:say("剪辑工作区已经存在，请点击「打开」。");break;
                case S::missing:say("未找到剪辑工作区。可先显式创建。");break;
                case S::syncUnconfirmed:case S::createdDuringCancellation:
                    say("有可能已创建。请点击「打开」核对，不要重复创建。");break;
                case S::cancelled:say("已取消。");break;
                case S::unsupported:say("当前系统不支持此剪辑工作区。");break;
                case S::unsafe:say("无法验证本机私有剪辑工作区。");break;
                default:say("剪辑工作区操作未完成。");break;
            }
            buttons();
        }
        Ports ports_;
        Page page_;
        std::optional<std::stop_source> pending_;
        std::uint64_t serial_{};
        bool retired_{};
        juce::TextButton create_,open_,back_;
        juce::Label status_;
    };
};
} // namespace voxgleam::desktop::timeline_project_entry
