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
            case 0: click("rackscene.open-backup"); break;
            case 1: if(!choose(source_)) return; break;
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
                stopTimer();
                std::puts("PASS user scene: cancel, reselect, busy, leave, inventory change, name collision, explicit copy, recheck then recall");
                JUCEApplicationBase::getInstance()->quit();
                break;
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
