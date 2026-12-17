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

rs::PluginKey labelIdentity(std::uint32_t variant) {
    auto key=identity(1,1);
    for (unsigned i=0;i<4;++i) key.sha256[28+i]=static_cast<std::uint8_t>(variant>>(i*8));
    return key;
}
constexpr std::uint32_t labelA=2091787511u,labelB=3981100292u;

void checkLabelPolicy() {
    using desktop::plugin_labels::disambiguate;
    using desktop::plugin_labels::Row;
    const std::vector<Row> input{{labelIdentity(labelA),"Synthetic EQ"}, {labelIdentity(labelB),"Synthetic EQ"},
                                 {identity(4,9),"Clean Synth"}};
    const auto sizedLabel=input[0].name.length()+3+8;
    const auto labels=disambiguate(input),reverse=disambiguate({input[2],input[1],input[0]});
    if (labels[0]==labels[1] || labels[0]==input[0].name || labels[1]==input[1].name ||
        labels[0]!=reverse[2] || labels[1]!=reverse[1] || labels[2]!=reverse[0] ||
        labels[2]!="Clean Synth" || !labels[0].contains("7565de") || !labels[1].contains("7565de") ||
        labels[0].length()!=sizedLabel || labels[1].length()!=sizedLabel)
        throw std::runtime_error("non-distinct or unstable labels");
}

class MenuProbe final : public LookAndFeel_V4 {
public:
    void drawPopupMenuItem(Graphics& g,const Rectangle<int>& area,bool sep,bool active,bool highlighted,
                           bool ticked,bool submenu,const String& text,const String& shortcut,
                           const Drawable* icon,const Colour* colour) override {
        if (!sep && active && text.isNotEmpty() && !seen_.contains(text)) {
            seen_.add(text);
            std::cout<<"menu="<<text<<std::endl;
        }
        LookAndFeel_V4::drawPopupMenuItem(g,area,sep,active,highlighted,ticked,submenu,text,shortcut,icon,colour);
    }
private:
    StringArray seen_;
};

class Fixture final : public Component, private Timer {
public:
    explicit Fixture(bool labels):labels_(labels) {
        addAndMakeVisible(panel_);
        for (auto* c:{&archive_,&restore_,&catalog_,&record_,&stream_,&compact_}) addAndMakeVisible(*c);
        addAndMakeVisible(badge_);
        badge_.setText("SYNTHETIC / OFFLINE",dontSendNotification);
        badge_.setColour(Label::textColourId,Colour::fromRGB(177,246,161));
        editor_.recording(rs::Activity::idle);
        editor_.streaming(rs::Activity::idle);
        if (labels_) {
            panel_.setInventory({});
            const auto* add=panel_.findChildWithID("rackscene.1.add");
            const auto* editor=panel_.findChildWithID("rackscene.editor");
            if (!add || add->isEnabled() || !editor || editor->isEnabled())
                throw std::runtime_error("default empty inventory enables add or editor");
            checkLabelPolicy();
            std::cout<<"default=add-disabled/editor-disabled"<<std::endl;
        }
        refreshCatalog();
        rs::Scene initial;
        if (!labels_) {
            initial.slots[0]=rs::Insert{identity(1,1),false,{1,0,255}};
            initial.slots[1]=rs::Insert{identity(2,1),false,{2,0,42}};
        }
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
        if (labels_) {
            const SceneRackPanel::Known a{{labelIdentity(labelA),true},"Synthetic EQ"};
            const SceneRackPanel::Known b{{labelIdentity(labelB),true}," Synthetic EQ "};
            const SceneRackPanel::Known c{{identity(4,9),true},"Clean Synth"};
            const SceneRackPanel::Known blocked{{identity(8,1),false},"Clean Synth"};
            const SceneRackPanel::Known ambiguous{{identity(10,1),true},"Clean Synth"};
            panel_.setInventory(wrong_?std::vector{c,b,a,blocked,ambiguous,ambiguous}
                                      :std::vector{a,b,c,blocked,ambiguous,ambiguous});
            return;
        }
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
        if (labels_) {
            auto* slot=dynamic_cast<Label*>(panel_.findChildWithID("rackscene.1.name"));
            const auto& model=editor_.snapshot().current.slots[0];
            if (slot && model)
                state+=" chosen="+String(model->key==labelIdentity(labelA)?"a":model->key==labelIdentity(labelB)?"b":"other")+
                    " label="+slot->getText()+" tooltip="+slot->getTooltip();
        }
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
    const bool labels_;
};

class Window final : public DocumentWindow {
public:
    explicit Window(bool labels):DocumentWindow("VoxGleam scene rack fixture",Colours::black,DocumentWindow::closeButton) {
        setUsingNativeTitleBar(false);
        setResizable(true,false);
        setResizeLimits(520,320,1350,700);
        setContentOwned(new Fixture(labels),true);
        centreWithSize(790,366);
        setVisible(true);
    }
    void closeButtonPressed() override {JUCEApplication::getInstance()->systemRequestedQuit();}
};

class FixtureApp final : public JUCEApplication {
public:
    const String getApplicationName() override {return "VoxGleam Scene Rack Fixture";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String& args) override {
        const bool labels=args=="--labels";
        if (labels) LookAndFeel::setDefaultLookAndFeel(&menuProbe_);
        window_=std::make_unique<Window>(labels);
    }
    void shutdown() override {window_.reset(); LookAndFeel::setDefaultLookAndFeel(nullptr);}
private:
    MenuProbe menuProbe_;
    std::unique_ptr<Window> window_;
};
}
START_JUCE_APPLICATION(FixtureApp)
