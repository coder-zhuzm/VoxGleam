// Linux JUCE file-dialog fixture for a disposable graphical environment.
// The actual SceneWorkspace owns all validation and publication. Only the
// test input and button/directory selections are synthetic.
#include "apps/desktop/scene_workspace.hpp"
#include <cstdio>
#include <stdexcept>

namespace {
namespace fs=std::filesystem;
namespace rs=voxgleam::rack::scene;
using namespace juce;
String t(const char* s){return String::fromUTF8(s);}
void check(bool ok,const char* msg){if(!ok) throw std::runtime_error(msg);}
template<class C> C* find(Component& parent,const std::function<bool(const C&)>& matches) {
    if(auto* c=dynamic_cast<C*>(&parent); c && matches(*c)) return c;
    for(auto* child:parent.getChildren()) if(auto* c=find<C>(*child,matches)) return c;
    return nullptr;
}
rs::Snapshot sourceFixture() {
    rs::Snapshot value;
    for(const unsigned i:{0,2}) {
        rs::PluginKey key;
        key.uid[0]=static_cast<std::uint8_t>(i+1);
        key.sha256[0]=12;
        value.current.slots[i]=rs::Insert{key,i==0,{1,2,3}};
    }
    value.current.mic.gain=.75f;
    value.users.push_back({u8"测试原场景",value.current});
    value.users[0].scene.mic.gain=.41f;
    value.users[0].scene.effects.eq[0].db=2.5;
    value.users[0].scene.slots[2]->bypass=true;
    return value;
}
class Fixture final : public Component,private Timer {
public:
    explicit Fixture(fs::path root)
        :root_(std::move(root)),original_(sourceFixture()),initial_(rs::archive::encode(ws_.sceneBank().snapshot())) {
        source_=rs::archive::folder(root_,"input");
        target_=root_/"output";
        check(fs::is_empty(root_) && fs::create_directory(target_),"private synthetic directory");
        rs::archive::backup(root_,"input",original_);
        addAndMakeVisible(ws_);
        setSize(800,360);
        ws_.setFront(true);
        startTimerHz(30);
    }
    void resized() override {ws_.setBounds(getLocalBounds());}
private:
    void click(const char* id) {
        auto* button=dynamic_cast<Button*>(ws_.findChildWithID(id));
        check(button && button->isShowing() && button->isEnabled(),"workspace button unavailable");
        button->triggerClick();
    }
    bool choose(const fs::path& directory) {
        auto* modal=Component::getCurrentlyModalComponent();
        if(!modal) return false;
        auto* browser=find<FileBrowserComponent>(*modal,[](const auto&){return true;});
        if(!browser) return false;
        const auto native=desktop::asFile(directory);
        if(browser->getSelectedFile(0)!=native) {
            browser->setRoot(native.getParentDirectory());
            browser->setFileName(native.getFileName());
        }
        auto* button=find<TextButton>(*modal,[&](const auto& b){return b.getButtonText()==browser->getActionVerb();});
        if(!button || !button->isEnabled() || browser->getSelectedFile(0)!=native) return false;
        button->triggerClick();
        return true;
    }
    bool modal(const char* answer) {
        auto* dialog=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());
        if(!dialog || dialog->getComponentID()!="rackscene.recovery-confirm") return false;
        check(dialog->getDescription().contains(t("槽 1：尚无可验证的插件目录")) &&
              dialog->getDescription().contains(t("槽 3：尚无可验证的插件目录")) &&
              !dialog->getDescription().contains(t("卸载")),"unavailable slot review is misleading");
        check(dialog->getButton(t(answer))!=nullptr,"recovery confirmation unavailable");
        dialog->triggerButtonClick(t(answer));
        return true;
    }
    bool shown(const char* phrase) const {
        const auto* l=dynamic_cast<Label*>(ws_.findChildWithID("rackscene.backup-status"));
        return l && l->getText().contains(t(phrase));
    }
    template<class C> C& control(const char* id) {
        auto* c=find<C>(ws_,[&](const auto& item){return item.getComponentID()==id;});
        check(c!=nullptr,"missing control");
        return *c;
    }
    void press(const char* id) {
        auto& b=control<Button>(id);
        check(b.isShowing() && b.isEnabled(),"scene action unavailable");
        b.triggerClick();
    }
    void select(int id) {control<ComboBox>("rackscene.scene").setSelectedId(id,sendNotificationSync);}
    bool answerUser(const char* answer,const char* name=nullptr,bool mixed=false) {
        auto* dialog=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());
        if(!dialog || dialog->getComponentID()!="rackscene.user-recovery-confirm") return false;
        check(dialog->getDescription().contains(mixed?t("槽 1：当前目录未核验到精确版本"):
                                                     t("槽 1：尚无可验证的插件目录")) &&
              dialog->getDescription().contains(t("槽 3："))!=mixed,"wrong library review");
        auto* field=dialog->getTextEditor("copy-name");
        check(field && field->getText().isNotEmpty() && dialog->getButton(t(answer)),"missing name or action");
        if(name) field->setText(t(name),false);
        dialog->triggerButtonClick(t(answer));
        return true;
    }
    void catalog() {
        const auto key=original_.users[0].scene.slots[2]->key;
        const rs::ScannedModule row{7,"/synthetic/ok.vst3",key.sha256,key.sha256,
            {7,voxgleam::rack::scan::Status::listed,{{key.uid,"Synthetic FX"}}}};
        check(ws_.acceptCatalog(ws_.beginCatalogRefresh(),{&row,1},{&key,1}),"synthetic inventory refused");
    }
    bool chooseCatalog(const char* caption,int row=-1,const char* action="关闭",const char* state=nullptr) {
        auto* dialog=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());
        if(!dialog || dialog->getComponentID()!="rackscene.catalog-window") return false;
        auto* heading=find<Label>(*dialog,[](const auto& c){return c.getComponentID()=="rackscene.catalog-caption";});
        auto* list=find<ListBox>(*dialog,[](const auto& c){return c.getComponentID()=="rackscene.catalog-list";});
        auto* allow=dialog->getButton(t("允许配置…"));
        auto* withdraw=dialog->getButton(t("撤回许可…"));
        check(heading && heading->getText().contains(t(caption)) && allow && withdraw,"catalog title or actions wrong");
        check(!ws_.hasUncommittedEdits(),"browse-only catalog falsely blocked");
        if(row>=0) {
            check(list && row<list->getListBoxModel()->getNumRows(),"catalog row missing");
            list->selectRow(row);
            auto* id=find<TextEditor>(*dialog,[](const auto& c){return c.getComponentID()=="rackscene.catalog-identity";});
            check(id && id->getText().startsWith("UID: ") && id->getText().contains("SHA-256: ") &&
                  !id->getText().contains(".vst3") && list->getListBoxModel()->getNameForRow(row).contains(t(state)),
                  "wrong status, missing exact identity, or path exposed");
            check(allow->isEnabled()==(t(state)==t("未获配置许可")) &&
                  withdraw->isEnabled()==(t(state)==t("本会话许可")),"wrong action for row state");
        } else check(!list && !allow->isEnabled() && !withdraw->isEnabled(),"empty catalog actionable");
        auto* button=dialog->getButton(t(action));
        check(button && button->isEnabled(),"cannot take intended catalog action");
        button->triggerClick();
        return true;
    }
    bool acceptPermission(const char* action) {
        auto* dialog=dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent());
        if(!dialog || dialog->getComponentID()!="rackscene.catalog-confirm") return false;
        auto* button=dialog->getButton(t(action));
        check(ws_.hasUncommittedEdits() && button && button->isEnabled(),"permission action missing or not pending");
        button->triggerClick();
        return true;
    }
    void mixedCatalog(std::uint64_t generation) {
        const auto a=original_.users[0].scene.slots[0]->key;
        const auto b=original_.users[0].scene.slots[2]->key;
        auto c=b;
        c.uid[0]=23;
        const std::array<rs::ScannedModule,4> rows{{
            {11,"/synthetic/hold.vst3",a.sha256,a.sha256,{11,voxgleam::rack::scan::Status::listed,{{a.uid,"Temporary FX"}}}},
            {12,"/synthetic/local.vst3",b.sha256,b.sha256,{12,voxgleam::rack::scan::Status::listed,{{b.uid,"Local FX"}}}},
            {13,"/synthetic/dupe1.vst3",c.sha256,c.sha256,{13,voxgleam::rack::scan::Status::listed,{{c.uid,"Dupe FX"}}}},
            {14,"/synthetic/dupe2.vst3",c.sha256,c.sha256,{14,voxgleam::rack::scan::Status::listed,{{c.uid,"Dupe FX"}}}}
        }};
        check(ws_.acceptCatalog(generation,rows,{&b,1}),"mixed inert catalog refused");
    }
    bool ready() {
        return !Component::getCurrentlyModalComponent() && control<Button>("rackscene.recall").isEnabled();
    }
    void unchanged() {
        check(rs::archive::encode(ws_.sceneBank().snapshot())==rs::archive::encode(expected_),
              "working configuration or user library changed unexpectedly");
    }
    void timerCallback() override try {
        check(++ticks_<600,"desktop fixture timeout");
        switch(step_) {
            case 0:
                check(!ws_.hasUncommittedEdits() && !ws_.hasUnbackedSceneEdits(),"clean initial scene state");
                click("rackscene.open-backup"); break;
            case 1:
                if(!choose(source_)) return;
                check(ws_.hasUncommittedEdits(),"staged file selection indiscriminately cleared");
                break;
            case 2:
                if(!shown("槽 1、3 在当前会话不可用")) return;
                check(fs::is_empty(target_),"open preview wrote a backup");
                click("rackscene.restore"); break;
            case 3: if(!modal("取消")) return; break;
            case 4:
                if(Component::getCurrentlyModalComponent()) return;
                check(fs::is_empty(target_),"cancelled confirmation wrote a backup");
                click("rackscene.restore"); break;
            case 5: if(!modal("选择副本保存位置")) return; break;
            case 6: if(!choose(source_)) return; break; // rejected nested directory
            case 7:
                if(!shown("未另存 · 原备份与当前配置保留")) return;
                check(fs::is_empty(target_) && std::distance(fs::directory_iterator(source_),{})==1,
                      "failed save wrote to input directory");
                click("rackscene.restore"); break;
            case 8: if(!modal("选择副本保存位置")) return; break;
            case 9: if(!choose(target_)) return; break;
            case 10: {
                if(!shown("已另存修复副本 · 未恢复至当前配置")) return;
                const auto entry=fs::directory_iterator(target_);
                check(entry!=fs::directory_iterator{},"no actual output");
                saved_=entry->path();
                const auto key=rs::backupFolderKey(saved_);
                check(bool(key),"saved output is not reopenable");
                auto expect=original_;
                expect.current.slots[0].reset();
                expect.current.slots[2].reset();
                check(rs::archive::encode(rs::archive::readBackup(target_,*key))==rs::archive::encode(expect),
                      "wrong current slots or custom library");
                click("rackscene.open-backup"); break;
            }
            case 11: if(!choose(saved_)) return; break;
            case 12:
                if(!shown("将替换当前配置和场景库")) return;
                check(rs::archive::encode(rs::archive::readBackup(root_,"input"))==rs::archive::encode(original_) &&
                      rs::archive::encode(ws_.sceneBank().snapshot())==initial_,"source or editor changed");
                click("rackscene.backup-cancel"); break;
            case 13:
                if(!shown("已取消")) return;
                click("rackscene.open-backup"); break;
            case 14: if(!choose(source_)) return; break;
            case 15:
                if(!shown("槽 1、3 在当前会话不可用")) return;
                click("rackscene.restore"); break;
            case 16: if(!modal("选择副本保存位置")) return; break;
            case 17:
                if(!choose(target_)) return;
                // Post the real chooser's click, then revoke before its delay
                // can dispatch the approved old generation.
                ws_.requireTransportOwners();
                break;
            case 18:
                if(!shown("未确认停止")) return;
                ws_.acceptTransport(rs::TransportOwner::recording,{1,rs::TransportPhase::stoppedAndDrained});
                check(shown("未确认停止"),"one owner incorrectly unlocked recovery");
                ws_.acceptTransport(rs::TransportOwner::streaming,{1,rs::TransportPhase::stoppedAndDrained});
                settle_=ticks_+20;
                break;
            case 19:
                if(ticks_<settle_) return;
                check(std::distance(fs::directory_iterator(target_),{})==1 &&
                      rs::archive::encode(ws_.sceneBank().snapshot())==initial_,
                      "late chooser result wrote or changed the editor");
                std::puts("PASS scene workspace: JUCE selection, all slots, cancel, failed target, save, reopen, revoked chooser");
                click("rackscene.open-backup"); break;
            case 20: if(!choose(saved_)) return; break;
            case 21:
                if(!shown("将替换当前配置和场景库")) return;
                click("rackscene.restore"); break;
            case 22:
                if(!shown("场景库已恢复")) return;
                expected_=rs::archive::readBackup(target_,*rs::backupFolderKey(saved_));
                unchanged();
                check(!control<Button>("rackscene.repair-user").isVisible(),"repair offered on factory scene");
                select(5); press("rackscene.recall"); break;
            case 23:
                if(!control<Label>("rackscene.status").getText().contains(t("原配置不变"))) return;
                unchanged(); press("rackscene.repair-user"); break;
            case 24: if(!answerUser("取消")) return; break;
            case 25:
                if(!ready()) return;
                unchanged(); press("rackscene.repair-user"); break;
            case 26:
                if(!answerUser("另存新场景")) return;
                select(1); select(5); // stale even if the same row is selected again
                break;
            case 27:
                if(!ready()) return;
                unchanged(); press("rackscene.repair-user"); break;
            case 28:
                if(!answerUser("另存新场景")) return;
                ws_.acceptTransport(rs::TransportOwner::streaming,{2,rs::TransportPhase::active});
                ws_.acceptTransport(rs::TransportOwner::streaming,{3,rs::TransportPhase::stoppedAndDrained});
                break;
            case 29:
                if(!ready()) return;
                unchanged(); press("rackscene.repair-user"); break;
            case 30:
                if(!answerUser("另存新场景")) return;
                ws_.setFront(false); ws_.setFront(true);
                break;
            case 31:
                if(!ready()) return;
                unchanged(); press("rackscene.repair-user"); break;
            case 32:
                if(!answerUser("另存新场景")) return;
                catalog(); // slot 3 can now be retained; the previous plan is stale
                break;
            case 33:
                if(!ready()) return;
                unchanged(); press("rackscene.repair-user"); break;
            case 34: if(!answerUser("另存新场景","测试原场景",true)) return; break;
            case 35:
                if(!ready() || !control<Label>("rackscene.status").getText().contains(t("场景名已存在"))) return;
                unchanged(); press("rackscene.repair-user"); break;
            case 36: if(!answerUser("另存新场景","可用副本",true)) return; break;
            case 37: {
                if(!ready() || control<ComboBox>("rackscene.scene").getSelectedId()!=6) return;
                auto copy=original_.users[0].scene;
                copy.slots[0].reset();
                expected_.users.push_back({u8"可用副本",copy});
                unchanged();
                check(!control<Button>("rackscene.repair-user").isVisible(),"repair offered on a ready copy");
                ws_.revokeCatalog();
                press("rackscene.recall"); break;
            }
            case 38:
                if(!control<Label>("rackscene.status").getText().contains(t("原配置不变"))) return;
                unchanged(); catalog(); press("rackscene.recall"); break;
            case 39:
                if(!control<Label>("rackscene.status").getText().contains(t("已召回配置"))) return;
                expected_.current=expected_.users.back().scene;
                unchanged();
                check(rs::archive::encode(rs::archive::readBackup(root_,"input"))==rs::archive::encode(original_) &&
                      rs::archive::readBackup(target_,*rs::backupFolderKey(saved_)).users.size()==1 &&
                      std::distance(fs::directory_iterator(target_),{})==1,"session repair rewrote a backup");
                std::puts("PASS user scene: cancel, reselect, busy, leave, inventory change, name collision, explicit copy, recheck then recall");
                ws_.revokeCatalog();
                press("rackscene.catalog"); break;
            case 40: if(!chooseCatalog("没有可核验的目录")) return; break;
            case 41:
                if(!ready()) return;
                catalogGeneration_=ws_.beginCatalogRefresh();
                press("rackscene.catalog"); break;
            case 42: if(!chooseCatalog("等待目录核验")) return; break;
            case 43:
                if(!ready()) return;
                mixedCatalog(catalogGeneration_);
                press("rackscene.catalog"); break;
            case 44: if(!chooseCatalog("4 条",2,"关闭","身份重复")) return; break;
            case 45: if(!ready()) return; press("rackscene.catalog"); break;
            case 46: if(!chooseCatalog("4 条",1,"关闭","独立许可")) return; break;
            case 47: if(!ready()) return; press("rackscene.catalog"); break;
            case 48: if(!chooseCatalog("4 条",0,"允许配置…","未获配置许可")) return; break;
            case 49: if(!acceptPermission("允许配置")) return; break;
            case 50:
                if(!shown("已允许场景配置")) return;
                unchanged();
                select(5); press("rackscene.recall"); break;
            case 51:
                if(!control<Label>("rackscene.status").getText().contains(t("已召回配置"))) return;
                expected_.current=original_.users[0].scene;
                unchanged();
                press("rackscene.catalog"); break;
            case 52: if(!chooseCatalog("4 条",0,"撤回许可…","本会话许可")) return; break;
            case 53:
                if(!acceptPermission("撤回本会话许可")) return;
                ws_.acceptTransport(rs::TransportOwner::recording,{2,rs::TransportPhase::active});
                ws_.acceptTransport(rs::TransportOwner::recording,{3,rs::TransportPhase::stoppedAndDrained});
                break;
            case 54:
                if(!ready()) return;
                unchanged(); press("rackscene.catalog"); break;
            case 55: if(!chooseCatalog("4 条",0,"撤回许可…","本会话许可")) return; break;
            case 56: if(!acceptPermission("撤回本会话许可")) return; break;
            case 57:
                if(!shown("已撤回本会话许可")) return;
                unchanged();
                check(control<Label>("rackscene.1.name").getText()==t("未批准用于配置") &&
                      control<Label>("rackscene.3.name").getText()=="Local FX","wrong slot affected");
                ws_.revokeCatalog();
                press("rackscene.1.remove"); break;
            case 58:
                if(ws_.sceneBank().snapshot().current.slots[0]) return;
                expected_.current.slots[0].reset();
                unchanged();
                press("rackscene.3.remove"); break;
            case 59:
                if(ws_.sceneBank().snapshot().current.slots[2]) return;
                expected_.current.slots[2].reset();
                unchanged();
                check(!control<Button>("rackscene.editor").isEnabled(),"native editor incorrectly enabled");
                std::puts("PASS catalog: absent/pending/verified, exact row states, stale/explicit withdrawal, partial slot removal retains originals");
                check(ws_.hasUnbackedSceneEdits() && !ws_.hasUncommittedEdits(),"changed scene bank was not unbacked");
                check(fs::create_directory(root_/"explicit-backup"),"create isolated backup destination");
                press("rackscene.backup"); break;
            case 60:
                if(!choose(root_/"explicit-backup")) return;
                check(ws_.hasUncommittedEdits() && ws_.hasUnbackedSceneEdits(),"premature backup acknowledgement");
                break;
            case 61:
                if(!shown("已保存新备份")) return;
                check(!ws_.hasUncommittedEdits() && !ws_.hasUnbackedSceneEdits(),"successful exact backup was not acknowledged");
                select(2);
                check(!ws_.hasUncommittedEdits() && !ws_.hasUnbackedSceneEdits(),"scene selection dirtied a backed session");
                press("rackscene.recall"); break;
            case 62:
                if(!control<Label>("rackscene.status").getText().contains(t("已召回配置"))) return;
                check(ws_.hasUnbackedSceneEdits() && !ws_.hasUncommittedEdits(),"post-backup commit inherited previous backup status");
                std::puts("PASS scene guard: pending/preview distinctions, exact successful backup, later apply stays unbacked");
                stopTimer(); JUCEApplicationBase::getInstance()->quit(); break;
        }
        std::fprintf(stderr,"step %u complete at tick %u\n",step_,ticks_);
        ++step_;
    } catch(const std::exception& e) {
        stopTimer();
        std::fprintf(stderr,"scene workspace fixture step %u: %s\n",step_,e.what());
        JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);
        JUCEApplicationBase::getInstance()->quit();
    }
    fs::path root_,source_,target_,saved_;
    rs::Snapshot original_,expected_;
    desktop::SceneWorkspace ws_{rs::TransportBinding::noInAppTransportsInThisBuild};
    rs::Bytes initial_;
    std::uint64_t catalogGeneration_{};
    unsigned step_{},ticks_{},settle_{};
};
class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "Scene backup recovery fixture";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();
        check(args.size()==1,"pass one disposable empty directory");
        const auto root=fs::canonical(fs::path(args[0].toStdString()));
        window_=std::make_unique<DocumentWindow>("Scene backup recovery fixture",Colours::black,0);
        window_->setContentOwned(new Fixture(root),true);
        window_->centreWithSize(800,400);
        window_->setVisible(true);
    } catch(const std::exception& e) {
        std::fprintf(stderr,"scene workspace setup: %s\n",e.what());
        setApplicationReturnValue(1);
        quit();
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<DocumentWindow> window_;
};
}
START_JUCE_APPLICATION(App)
