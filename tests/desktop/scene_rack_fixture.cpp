#include "apps/desktop/scene_rack_panel.hpp"
#include "core/rack/scene_archive.hpp"
#include <iostream>

namespace {
using namespace juce;
using desktop::SceneRackPanel;
namespace rs=desktop::rackScene;

rs::PluginKey identity(unsigned value,unsigned version) {
    rs::PluginKey key;
    key.uid[0]=static_cast<std::uint8_t>(value);
    key.sha256[0]=static_cast<std::uint8_t>(version);
    return key;
}

class Fixture final : public Component, private Timer {
public:
    Fixture() {
        addAndMakeVisible(panel_);
        for (auto* c:{&archive_,&restore_,&catalog_,&record_,&stream_,&compact_}) addAndMakeVisible(*c);
        addAndMakeVisible(badge_);
        badge_.setText("SYNTHETIC / OFFLINE",dontSendNotification);
        badge_.setColour(Label::textColourId,Colour::fromRGB(177,246,161));
        editor_.recording(rs::Activity::idle);
        editor_.streaming(rs::Activity::idle);
        refreshCatalog();
        rs::Scene initial;
        initial.slots[0]=rs::Insert{identity(1,1),false,{1,0,255}};
        initial.slots[1]=rs::Insert{identity(2,1),false,{2,0,42}};
        if (!editor_.replace(initial,approved_)) throw std::runtime_error("invalid synthetic model");
        panel_.syncSnapshot();
        archive_.onClick=[this]{ saved_=rs::archive::encode(editor_.snapshot()); };
        restore_.onClick=[this] {
            if (!saved_.empty())
                restoreStatus_=static_cast<int>(panel_.restoreSnapshot(rs::archive::decode(saved_)).error);
        };
        catalog_.onClick=[this] { wrong_=!wrong_; refreshCatalog(); };
        record_.onClick=[this] {
            recording_=!recording_;
            editor_.recording(recording_?rs::Activity::busy:rs::Activity::idle);
            panel_.syncActivity();
        };
        stream_.onClick=[this] {
            streaming_=!streaming_;
            editor_.streaming(streaming_?rs::Activity::busy:rs::Activity::idle);
            panel_.syncActivity();
        };
        compact_.onClick=[this] {
            if (auto* window=findParentComponentOfClass<DocumentWindow>())
                window->setSize(window->getWidth()>620?560:790,366);
        };
        setSize(790,342);
        startTimerHz(30);
    }
    void paint(Graphics& g) override {g.fillAll(Colour::fromRGB(15,25,28));}
    void resized() override {
        auto r=getLocalBounds();
        auto a=r.removeFromTop(33).reduced(8,3);
        badge_.setText(getWidth()<620?"TEST":"SYNTHETIC / OFFLINE",dontSendNotification);
        badge_.setBounds(a.removeFromLeft(getWidth()<620?55:173));
        const auto w=a.getWidth()/6;
        for (auto* c:{&archive_,&restore_,&catalog_,&record_,&stream_,&compact_})
            c->setBounds(a.removeFromLeft(w).reduced(1,0));
        panel_.setBounds(r);
    }
private:
    void refreshCatalog() {
        const auto root=SceneRackPanel::Known{{identity(1,1),true},"Synthetic A"};
        const auto side=SceneRackPanel::Known{{identity(2,wrong_?9:1),true},"Synthetic B"};
        approved_={root.candidate,side.candidate};
        panel_.setInventory({root,side});
    }
    void timerCallback() override {
        const auto* focus=Component::getCurrentlyFocusedComponent();
        const auto enabled=[&](const char* id) {
            const auto* c=panel_.findChildWithID(id);
            return c && c->isEnabled()?1:0;
        };
        const auto* j=dynamic_cast<Label*>(panel_.findChildWithID("rackscene.status"));
        String state="slots=";
        for (const auto& slot:editor_.snapshot().current.slots) {
            if (!slot) state+="-";
            else state+=String(static_cast<int>(slot->key.uid[0]))+(slot->bypass?"b":"a");
            state+=",";
        }
        state+=" users="+String(static_cast<int>(editor_.snapshot().users.size()))+
            " lock="+String(editor_.locked()?1:0)+" wrong="+String(wrong_?1:0)+
            " save="+String(enabled("rackscene.save"))+" recall="+String(enabled("rackscene.recall"))+
            " editor="+String(enabled("rackscene.editor"))+
            " backup="+String(saved_.empty()?0:1)+" restore="+String(restoreStatus_)+
            " width="+String(getWidth())+" focus="+(focus?focus->getComponentID():String{})+
            " text="+(j?j->getText():String{});
        if (last_!=state) { last_=state; std::cout<<state<<std::endl; }
    }
    rs::Editor editor_;
    std::array<rs::Candidate,2> approved_{};
    rs::Bytes saved_;
    SceneRackPanel panel_{editor_};
    Label badge_;
    TextButton archive_{"Snapshot"},restore_{"Restore"},catalog_{"Wrong build"},
        record_{"Record lock"},stream_{"Stream lock"},compact_{"Compact"};
    String last_;
    int restoreStatus_=-1;
    bool wrong_{},recording_{},streaming_{};
};

class Window final : public DocumentWindow {
public:
    Window():DocumentWindow("VoxGleam scene rack fixture",Colours::black,DocumentWindow::closeButton) {
        setUsingNativeTitleBar(false);
        setResizable(true,false);
        setResizeLimits(520,320,1350,700);
        setContentOwned(new Fixture(),true);
        centreWithSize(790,366);
        setVisible(true);
    }
    void closeButtonPressed() override {JUCEApplication::getInstance()->systemRequestedQuit();}
};

class FixtureApp final : public JUCEApplication {
public:
    const String getApplicationName() override {return "VoxGleam Scene Rack Fixture";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override {window_=std::make_unique<Window>();}
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<Window> window_;
};
}
START_JUCE_APPLICATION(FixtureApp)
