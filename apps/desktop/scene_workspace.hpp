#pragma once
#include "apps/desktop/rack_panel.hpp"
#include "apps/desktop/rack_take_controller.hpp"
#include "apps/desktop/scene_rack_panel.hpp"
#include "apps/desktop/scene_catalog_view.hpp"
#include "core/rack/scene_recovery.hpp"
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <thread>

namespace desktop {

// Message-thread owner of one session bank. SceneRackPanel never does disk
// I/O or receives writable transport state. No plug-in scan/load or audio
// path is wired here. The catalog entry requires a separate trusted scanner
// owner. This panel stages and approves scene configuration only.
class SceneWorkspace final : public juce::Component {
public:
    explicit SceneWorkspace(rackScene::TransportBinding binding)
        :assembly_(binding),panel_(assembly_.forOwnedPanel()) {
        addAndMakeVisible(panel_);
        panel_.onRepairUser=[this](std::size_t index){ confirmUserCopy(index); };
        for (auto* c:{&backup_,&open_,&restore_,&cancel_,&reviewPlugin_}) {
            addAndMakeVisible(*c);
            c->setColour(juce::TextButton::buttonColourId,well_);
            c->setColour(juce::TextButton::textColourOffId,paper_);
        }
        addAndMakeVisible(note_);
        note_.setColour(juce::Label::textColourId,muted_);
        note_.setFont(juce::Font(juce::FontOptions(12.f)));
        note_.setMinimumHorizontalScale(.8f);
        backup_.setComponentID("rackscene.backup");
        backup_.setTooltip(t("仅写入所选位置；新建备份目录，不覆盖已有数据"));
        open_.setTooltip(t("选择 VoxGleam 备份目录；不会立即恢复"));
        restore_.setTooltip(t("替换工作配置和本会话场景库，不启动声音"));
        cancel_.setTooltip(t("取消本次操作"));
        reviewPlugin_.setComponentID("rackscene.catalog");
        reviewPlugin_.setTooltip(t("查看已核验身份和场景配置许可；不扫描或加载插件"));
        reviewPlugin_.onClick=[this]{ reviewPlugin(); };
        backup_.onClick=[this]{ choose(Operation::backup); };
        open_.onClick=[this]{ choose(Operation::read); };
        open_.setComponentID("rackscene.open-backup");
        restore_.setComponentID("rackscene.restore");
        cancel_.setComponentID("rackscene.backup-cancel");
        note_.setComponentID("rackscene.backup-status");
        restore_.onClick=[this]{ if(repair_) confirmRecovery(); else commit(); };
        cancel_.onClick=[this] {
            const auto writing=inFlight_ && *inFlight_==generation_ && operation_==Operation::backup;
            abandon(writing?t("已请求取消 · 已完成的备份保留"):t("已取消"));
            refresh();
        };
        setTitle(t("场景配置与本地备份"));
        refresh();
    }
    ~SceneWorkspace() override {
        front_=false;
        ++generation_;
        chooser_.reset();
        closePluginReview();
        closeRecoveryReview();
        worker_.request_stop();
        // The file worker is not a device callback and never waits for UI.
        // Final teardown joins it so no JUCE delivery survives app shutdown.
        if (worker_.joinable()) worker_.join();
    }

    void setFront(bool open) {
        if (front_==open) return;
        front_=open;
        if (!front_) abandon({});
        refresh();
    }
    [[nodiscard]] bool isFront() const noexcept { return front_; }
    [[nodiscard]] bool hasUncommittedEdits() const {
        // A chooser, disk operation or concrete confirmation can own
        // unsaved work. Merely browsing the catalog / selecting a row can't.
        return panel_.hasUncommittedEdits() || chooser_ || inFlight_ || staged_ ||
               reviewingRecovery_ || assembly_.hasPendingConfigurationReview();
    }
    [[nodiscard]] bool hasUnbackedSceneEdits() const noexcept {
        return !rackScene::sameSnapshot(assembly_.editor().snapshot(),backed_);
    }

    void requireTransportOwners() {
        const bool wasLocked=assembly_.locked();
        assembly_.requireTransportOwners();
        if (wasLocked!=assembly_.locked()) reactTransport();
    }
    void acceptTransport(rackScene::TransportOwner which,rackScene::TransportReceipt receipt) {
        const bool wasLocked=assembly_.locked();
        assembly_.accept(which,receipt);
        // Same-phase receipts do not steal a user's open slot picker.
        if (wasLocked!=assembly_.locked()) reactTransport();
    }

    [[nodiscard]] std::uint64_t beginCatalogRefresh() {
        const auto generation=assembly_.beginCatalogRefresh();
        invalidateStaged(t("插件目录已变动，请重新选择备份"));
        updateCatalog();
        return generation;
    }
    void revokeCatalog() {
        assembly_.revokeCatalog();
        invalidateStaged(t("插件目录已撤销"));
        updateCatalog();
    }
    [[nodiscard]] bool acceptCatalog(std::uint64_t generation,
                                    std::span<const rackScene::ScannedModule> observed,
                                    std::span<const rackScene::PluginKey> approved) {
        const auto before=assembly_.catalogPhase();
        const auto accepted=assembly_.acceptCatalog(generation,observed,approved);
        if (accepted || before!=assembly_.catalogPhase()) {
            invalidateStaged(accepted?t("插件目录已更新，请重新选择备份"):t("没有可核验的插件目录"));
            updateCatalog();
        }
        return accepted;
    }

    [[nodiscard]] const rackScene::Editor& sceneBank() const noexcept { return assembly_.editor(); }
    [[nodiscard]] rackEq::Bands peakEq() const noexcept {
        const auto& current=assembly_.editor().snapshot().current;
        return rackEq::join(current.effects.eq,current.extraEq);
    }
    [[nodiscard]] bool mayEditRackEq() const noexcept {
        return !front_ && !assembly_.locked() && !chooser_ && !inFlight_ && !staged_;
    }
    [[nodiscard]] bool saveRackEq(const rackEq::Bands& shown,const rackEq::Bands& value) {
        return saveRackDraft(shown,value,&rackScene::Editor::replacePeakEq);
    }

    [[nodiscard]] bool saveRackGate(const RackGatePanel::Settings& shown,
                                    const RackGatePanel::Settings& value) {
        return saveRackDraft(shown,value,&rackScene::Editor::replaceGate);
    }

    [[nodiscard]] bool saveRackSends(const RackSendsPanel::Draft& shown,
                                     const RackSendsPanel::Draft& value) {
        return saveRackDraft(shown,value,&rackScene::Editor::replaceSends);
    }

    void paint(juce::Graphics& g) override { g.fillAll(dark_); }
    void resized() override {
        auto r=getLocalBounds().reduced(8,0);
        auto bar=r.removeFromTop(32).reduced(7,2);
        backup_.setBounds(bar.removeFromLeft(87));
        bar.removeFromLeft(4);
        open_.setBounds(bar.removeFromLeft(87));
        bar.removeFromLeft(4);
        if (restore_.isVisible()) {
            restore_.setBounds(bar.removeFromRight(repair_?122:83));
            bar.removeFromRight(4);
        }
        if (reviewPlugin_.isVisible()) {
            reviewPlugin_.setBounds(bar.removeFromRight(96));
            bar.removeFromRight(4);
        }
        if (cancel_.isVisible()) {
            cancel_.setBounds(bar.removeFromRight(48));
            bar.removeFromRight(4);
        }
        note_.setBounds(bar);
        panel_.setBounds(r);
    }

private:
    enum class Operation { backup,read,repair };
    enum class Detail { written,read,repairStaged,cancelled,badPath,error };
    struct Reply {
        Detail detail{Detail::error};
        std::optional<rackScene::Snapshot> snapshot;
        std::filesystem::path path;
        std::unique_ptr<rackScene::StagedSceneRecovery> repair;
    };
    using Error=rackScene::Error;

    static juce::String t(const char* src) { return juce::String::fromUTF8(src); }

    // The rack and scenes views share the bank but not their display state.
    // A rejected/stale save or a no-op must preserve the recalled name.
    template<class Draft,class Replace>
    bool saveRackDraft(const Draft& shown,const Draft& value,Replace replace) {
        if (!mayEditRackEq()) return false;
        const bool changed=shown!=value;
        if (!(assembly_.forOwnedPanel().*replace)(shown,value)) return false;
        if (changed) panel_.workingConfigurationChanged();
        return true;
    }

    void refresh() {
        const auto allow=front_ && !assembly_.locked() && !chooser_ && !inFlight_ &&
                         !reviewingPlugin_ && !reviewingRecovery_;
        const auto canReview=front_ && !staged_;
        panel_.setEnabled(allow && !staged_);
        reviewPlugin_.setEnabled(allow && !staged_);
        backup_.setEnabled(allow && !staged_);
        open_.setEnabled(allow && !staged_);
        const auto canShowRestore=front_ && staged_.has_value();
        const auto canShowCancel=front_ && (staged_ || chooser_ || (inFlight_ && *inFlight_==generation_));
        restore_.setEnabled(canShowRestore && allow);
        restore_.setButtonText(repair_?t("另存修复副本…"):t("确认恢复"));
        restore_.setTooltip(repair_?t("仅从新副本移除下列不可用槽位，保留原备份和当前配置"):
                                   t("替换工作配置和本会话场景库，不启动声音"));
        if (restore_.isVisible()!=canShowRestore || cancel_.isVisible()!=canShowCancel ||
            reviewPlugin_.isVisible()!=canReview) {
            restore_.setVisible(canShowRestore);
            cancel_.setVisible(canShowCancel);
            reviewPlugin_.setVisible(canReview);
            resized();
        }
        note_.setText(assembly_.locked()?t("录音／推流未确认停止，已锁定"):status_,juce::dontSendNotification);
        note_.setTooltip(fullNote_.isEmpty()?note_.getText():fullNote_);
    }
    void abandon(juce::String reason) {
        ++generation_;
        panel_.invalidateInteraction();
        chooser_.reset();
        clearStage();
        closePluginReview();
        closeRecoveryReview();
        worker_.request_stop();
        fullNote_.clear();
        status_=std::move(reason);
    }
    void invalidateStaged(const juce::String& reason) {
        if (reviewingPlugin_ || reviewingRecovery_ || chooser_ || staged_ || (inFlight_ && *inFlight_==generation_)) abandon(reason);
    }
    void clearStage() {
        staged_.reset();
        repair_.reset();
        stagedSource_.clear();
    }
    void closeRecoveryReview() {
        assembly_.cancelUserRecovery();
        reviewingRecovery_=false;
        if(auto* dialog=recoveryDialog_.getComponent()) {
            recoveryDialog_=nullptr;
            dialog->exitModalState(0);
        }
    }
    static juce::String recoveryDetails(const rackScene::RecoveryPlan& plan) {
        auto result=t("以下槽位在当前会话不可用：");
        for(std::size_t i=0;i<plan.slots.size();++i) {
            const auto reason=plan.slots[i];
            if(reason==Error::ok) continue;
            result+="\n"+t("槽 ")+juce::String(static_cast<int>(i+1))+t("：");
            if(reason==Error::blocked) result+=t("未批准用于场景配置");
            else if(reason==Error::ambiguous) result+=t("有多个完全相同的身份，无法唯一对应");
            else result+=plan.reviewedCatalog?t("当前目录未核验到精确版本"):t("尚无可验证的插件目录");
        }
        return result;
    }
    void confirmUserCopy(std::size_t index) {
        if (!front_ || !isShowing() || assembly_.locked() || staged_ || inFlight_ || chooser_ ||
            reviewingPlugin_ || reviewingRecovery_ || panel_.selectedUser()!=index) return;
        const auto review=assembly_.beginUserRecovery(index);
        if (!review) {
            fullNote_.clear();
            status_=t("请等待目录核验完成后重选场景");
            refresh();
            return;
        }
        const auto& users=assembly_.editor().snapshot().users;
        juce::String suggested;
        int n=0;
        do {
            suggested=t("修复副本 ")+juce::String(++n);
        } while (std::any_of(users.begin(),users.end(),[&](const auto& u) {
            return suggested==t(reinterpret_cast<const char*>(u.name.c_str()));
        }));
        const auto view=++generation_;
        const auto selection=panel_.selectionEpoch();
        reviewingRecovery_=true;
        panel_.invalidateInteraction();
        const auto text=recoveryDetails(review->plan)+t("\n\n仅从新场景移除这些槽，其余槽不移位。"
            "\n原场景、工作配置和备份不变，不批准或加载插件。"
            "\n副本只保存在本会话，请另行召回或备份。");
        auto dialog=std::make_unique<juce::AlertWindow>(t("另存所选场景的修复副本？"),text,
            juce::MessageBoxIconType::QuestionIcon,this);
        dialog->setComponentID("rackscene.user-recovery-confirm");
        dialog->setDescription(text);
        dialog->addTextEditor("copy-name",suggested,t("新场景名称"));
        dialog->getTextEditor("copy-name")->setInputRestrictions(static_cast<int>(rackScene::maxNameBytes));
        dialog->addButton(t("取消"),0,juce::KeyPress(juce::KeyPress::escapeKey),
                          juce::KeyPress(juce::KeyPress::returnKey));
        dialog->addButton(t("另存新场景"),1);
        recoveryDialog_=dialog.get();
        refresh();
        dialog.release()->enterModalState(true,juce::ModalCallbackFunction::create(
            [weak=SafePointer<SceneWorkspace>(this),view,selection,review=*review](int answer) {
                if (!weak || !weak->reviewingRecovery_ || weak->generation_!=view) return;
                auto* window=weak->recoveryDialog_.getComponent();
                const bool valid=answer==1 && window && weak->front_ && weak->isShowing() &&
                    weak->panel_.selectionEpoch()==selection && weak->panel_.selectedUser()==review.index;
                const auto name=valid?window->getTextEditorContents("copy-name").trim():juce::String{};
                weak->recoveryDialog_=nullptr;
                weak->reviewingRecovery_=false;
                if (valid) {
                    const auto saved=weak->assembly_.finishUserRecovery(review,
                        reinterpret_cast<const char8_t*>(name.toRawUTF8()));
                    weak->refresh();
                    weak->panel_.finishUserCopy(saved);
                } else {
                    weak->assembly_.cancelUserRecovery();
                    weak->refresh();
                }
            }),true);
    }
    void confirmRecovery() {
        if(!front_ || assembly_.locked() || !staged_ || !repair_ || inFlight_ || chooser_ ||
           reviewingPlugin_ || reviewingRecovery_ || assembly_.previewRecovery(*staged_)!=repair_) return;
        const auto view=++generation_;
        reviewingRecovery_=true;
        const auto text=recoveryDetails(*repair_)+t("\n\n只从新副本的当前配置移除这些槽，不移位。"
             "\n原备份、正在编辑的配置和自定义场景库不变。"
             "\n不会批准、替换或加载任何插件。");
        auto dialog=std::make_unique<juce::AlertWindow>(t("确认另存修复副本？"),text,
            juce::MessageBoxIconType::QuestionIcon,this);
        dialog->setComponentID("rackscene.recovery-confirm");
        dialog->setDescription(text);
        dialog->addButton(t("取消"),0,juce::KeyPress(juce::KeyPress::escapeKey),
                          juce::KeyPress(juce::KeyPress::returnKey));
        dialog->addButton(t("选择副本保存位置"),1);
        recoveryDialog_=dialog.get();
        refresh();
        dialog.release()->enterModalState(true,juce::ModalCallbackFunction::create(
            [weak=SafePointer<SceneWorkspace>(this),view](int answer) {
                if(!weak || !weak->reviewingRecovery_ || weak->generation_!=view) return;
                weak->recoveryDialog_=nullptr;
                weak->reviewingRecovery_=false;
                if(answer==1) weak->choose(Operation::repair);
                weak->refresh();
            }),true);
    }
    void reactTransport() {
        if (assembly_.locked()) invalidateStaged(t("运输状态变动 · 已完成的备份保留"));
        panel_.syncActivity();
        refresh();
    }
    void updateCatalog() {
        std::vector<SceneRackPanel::Known> rows;
        for (const auto& row:assembly_.catalog())
            rows.push_back({row.forConfiguration(),t(row.label.c_str())});
        panel_.setInventory(std::move(rows));
        refresh();
    }

    void closePluginReview() {
        reviewingPlugin_=false;
        assembly_.cancelConfigurationReview();
        if (auto* dialog=reviewDialog_.getComponent()) {
            reviewDialog_=nullptr;
            dialog->exitModalState(0);
        }
    }
    void reviewPlugin() {
        if (!front_ || !isShowing() || assembly_.locked() || chooser_ || inFlight_ || staged_ ||
            reviewingPlugin_ || reviewingRecovery_) return;
        std::vector<SceneCatalogView::Row> rows;
        for (const auto& row:assembly_.catalog())
            rows.push_back({row.candidate.key,t(row.label.c_str()),assembly_.configurationStatus(row.candidate.key)});
        auto catalog=std::make_shared<SceneCatalogView>(assembly_.catalogPhase(),std::move(rows));
        auto dialog=std::make_unique<juce::AlertWindow>(t("插件目录"),t("仅查看当前会话中的记录和配置许可。不会扫描电脑、启动声音或加载插件。"),
            juce::MessageBoxIconType::NoIcon,this);
        dialog->setComponentID("rackscene.catalog-window");
        dialog->addCustomComponent(catalog.get());
        dialog->addButton(t("关闭"),0,juce::KeyPress(juce::KeyPress::escapeKey));
        dialog->addButton(t("允许配置…"),1);
        dialog->addButton(t("撤回许可…"),2);
        auto* allow=dialog->getButton(t("允许配置…"));
        auto* withdraw=dialog->getButton(t("撤回许可…"));
        allow->setEnabled(false);
        withdraw->setEnabled(false);
        catalog->onSelection=[view=catalog.get(),allow,withdraw] {
            using Status=rackScene::ConfigurationStatus;
            const auto row=view->selected();
            allow->setEnabled(row && row->status==Status::notApproved);
            withdraw->setEnabled(row && row->status==Status::temporary);
        };
        const auto view=++generation_;
        reviewingPlugin_=true;
        panel_.invalidateInteraction();
        reviewDialog_=dialog.get();
        refresh();
        dialog.release()->enterModalState(true,juce::ModalCallbackFunction::create(
            [weak=SafePointer<SceneWorkspace>(this),view,catalog](int choice) {
                if (!weak || !weak->reviewingPlugin_ || weak->generation_!=view) return;
                weak->reviewDialog_=nullptr;
                const auto row=catalog->selected();
                if (!row || (choice!=1 && choice!=2)) {
                    weak->closePluginReview();
                    weak->refresh();
                    return;
                }
                weak->confirmPlugin(view,row->key,choice==2);
            }),true);
    }
    void confirmPlugin(std::uint64_t view,const rackScene::PluginKey& key,bool withdraw) {
        const auto reviewed=front_ && isShowing()?assembly_.beginConfigurationReview(key,withdraw):std::nullopt;
        if (!reviewed) {
            closePluginReview();
            refresh();
            return;
        }
        const auto details=(withdraw?t("仅撤回此精确版本的本会话配置许可。已保存场景和当前槽位原样保留，独立许可不变。"):
            t("仅本会话允许把此精确版本放入场景。不启动声音或授予加载权限。"))+
            "\n\n"+SceneCatalogView::identity(key);
        auto dialog=std::make_unique<juce::AlertWindow>(withdraw?t("撤回此版本的场景配置许可？"):t("允许此版本用于场景配置？"),
            details,juce::MessageBoxIconType::QuestionIcon,this);
        dialog->setComponentID("rackscene.catalog-confirm");
        dialog->setDescription(details);
        dialog->addButton(t("取消"),0,juce::KeyPress(juce::KeyPress::escapeKey),
                          juce::KeyPress(juce::KeyPress::returnKey));
        dialog->addButton(withdraw?t("撤回本会话许可"):t("允许配置"),1);
        reviewDialog_=dialog.get();
        dialog.release()->enterModalState(true,juce::ModalCallbackFunction::create(
            [weak=SafePointer<SceneWorkspace>(this),view,review=*reviewed](int answer) {
                if (!weak || !weak->reviewingPlugin_ || weak->generation_!=view) return;
                weak->reviewDialog_=nullptr;
                weak->reviewingPlugin_=false;
                const bool applied=weak->assembly_.finishConfigurationReview(review,answer==1 && weak->front_ && weak->isShowing());
                weak->fullNote_.clear();
                weak->status_=applied?(review.withdraw?t("已撤回本会话许可 · 槽位保留"):t("已允许场景配置 · 未加载插件")):
                                     (review.withdraw?t("未撤回许可"):t("未批准配置"));
                weak->updateCatalog();
            }),true);
    }
    void choose(Operation operation) {
        const bool isRepair=operation==Operation::repair;
        if (!front_ || assembly_.locked() || chooser_ || inFlight_ || reviewingPlugin_ || reviewingRecovery_ ||
            (isRepair?(!staged_ || !repair_ || assembly_.previewRecovery(*staged_)!=repair_):bool(staged_))) return;
        const auto ticket=++generation_;
        panel_.invalidateInteraction();
        if(!isRepair) fullNote_.clear();
        chooser_=std::make_unique<juce::FileChooser>(
            isRepair?t("选本地目录，另存新修复副本"):
            operation==Operation::backup?t("选本地目录，保存新场景备份"):t("选 VoxGleam 场景备份目录"),
            juce::File{},juce::String{});
        refresh();
        chooser_->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectDirectories,
            [weak=SafePointer<SceneWorkspace>(this),ticket,operation](const juce::FileChooser& dialog) {
                if (!weak) return;
                const auto picked=dialog.getResult();
                juce::MessageManager::callAsync([weak,ticket,operation,picked] {
                    if (!weak || weak->generation_!=ticket) return;
                    weak->chooser_.reset();
                    if (picked==juce::File{} || !weak->front_ || weak->assembly_.locked()) {
                        weak->status_=operation==Operation::repair?t("未另存 · 原备份与当前配置保留"):t("已取消");
                        weak->refresh();
                        return;
                    }
                    weak->startWorker(picked,operation,ticket);
                });
            });
    }
    void startWorker(const juce::File& picked,Operation operation,std::uint64_t ticket) {
        if (inFlight_) return;
        const auto isRepair=operation==Operation::repair;
        if(isRepair && (!staged_ || !repair_ || assembly_.previewRecovery(*staged_)!=repair_)) {
            refresh();
            return;
        }
        if (worker_.joinable()) worker_.join(); // previous file work already reported completion
        const auto path=desktop::nativePath(picked);
        std::optional<rackScene::StagedSceneRecovery::Destination> saveTo;
        if(isRepair) {
            try {saveTo=rackScene::StagedSceneRecovery::selectDestination(path);}
            catch(...) {
                status_=t("请选择实际的本地保存目录 · 原备份与当前配置保留");
                refresh();
                return;
            }
        }
        std::optional<rackScene::Snapshot> snap;
        if (operation==Operation::backup) snap=assembly_.editor().snapshot();
        if(isRepair) snap=*staged_;
        const auto key=(isRepair?std::string("repair-"):std::string{})+
                       std::string(juce::Uuid().toString().toRawUTF8());
        inFlight_=ticket;
        operation_=operation;
        status_=isRepair?t("正在准备修复副本…"):
                operation==Operation::backup?t("正在备份…"):t("正在读取备份…");
        refresh();
        try {
        worker_=std::jthread([weak=SafePointer<SceneWorkspace>(this),path,key,ticket,operation,
                              source=std::move(snap),review=repair_,origin=stagedSource_,saveTo](std::stop_token stop) mutable {
            auto reply=std::make_shared<Reply>();
            try {
                voxgleam::app::detail::checkpoint(stop);
                if (operation==Operation::backup) {
                    // No network services; do not accept a network-share path
                    // expressed as UNC. OS-mapped mounts are outside this policy.
                    std::error_code pathError;
                    if (!path.is_absolute() || path.generic_u8string().starts_with(u8"//") ||
                        std::filesystem::canonical(path,pathError)!=path || pathError) {
                        reply->detail=Detail::badPath;
                    } else {
                        auto destination=rackScene::archive::folder(path,key);
                        rackScene::archive::backup(path,key,*source,stop);
                        reply->path=std::move(destination);
                        reply->snapshot=std::move(source);
                        reply->detail=Detail::written;
                    }
                } else if (operation==Operation::repair && review && source && saveTo) {
                    reply->repair=rackScene::StagedSceneRecovery::prepare(
                        origin,*saveTo,key,std::move(*source),*review,stop);
                    reply->detail=Detail::repairStaged;
                } else if (operation==Operation::read) {
                    if(auto name=rackScene::backupFolderKey(path)) {
                        auto snapshot=rackScene::archive::readBackup(path.parent_path(),*name);
                        voxgleam::app::detail::checkpoint(stop);
                        reply->snapshot.emplace(std::move(snapshot));
                        reply->path=path;
                        reply->detail=Detail::read;
                    } else reply->detail=Detail::badPath;
                } else reply->detail=Detail::badPath;
            } catch (const voxgleam::app::detail::Cancelled&) {
                reply->detail=Detail::cancelled;
            } catch (...) {
                reply->detail=Detail::error;
            }
            juce::MessageManager::callAsync([weak,ticket,reply] {
                if (weak) weak->complete(ticket,*reply);
            });
        });
        } catch(...) {
            inFlight_.reset();
            status_=t("无法启动文件操作 · 原备份与当前配置保留");
            refresh();
        }
    }
    void complete(std::uint64_t ticket,Reply& reply) {
        if (!inFlight_ || *inFlight_!=ticket) return;
        inFlight_.reset();
        if (!front_ || generation_!=ticket || assembly_.locked()) {
            refresh();
            return;
        }
        if (operation_==Operation::repair) {
            status_=t("未另存 · 原备份与当前配置保留");
            if(reply.detail==Detail::repairStaged && reply.repair && repair_) {
                try {
                    const auto saved=reply.repair->publish(assembly_,*repair_);
                    clearStage();
                    status_=t("已另存修复副本 · 未恢复至当前配置");
                    fullNote_=desktop::asFile(saved).getFullPathName();
                } catch(...) { /* The reviewed source remains available for retry. */ }
            }
        } else if (reply.detail==Detail::written && reply.snapshot) {
            // This is the actual snapshot written, not what the UI happens
            // to show when the worker completes. A superseded or failed backup
            // must not erase the unbacked status of any newer configuration.
            backed_=std::move(*reply.snapshot);
            status_=t("已保存新备份");
            fullNote_=desktop::asFile(reply.path).getFullPathName();
        } else if (reply.detail==Detail::read && reply.snapshot) {
            const auto r=assembly_.previewRestore(*reply.snapshot);
            if (r) {
                staged_=std::move(reply.snapshot);
                status_=t("将替换当前配置和场景库 · ")+juce::String(static_cast<int>(staged_->users.size()))+t(" 个自定义场景");
                fullNote_=status_;
            } else if(auto plan=assembly_.previewRecovery(*reply.snapshot)) {
                repair_=*plan;
                staged_=std::move(reply.snapshot);
                stagedSource_=std::move(reply.path);
                juce::String slots;
                for(std::size_t i=0;i<plan->slots.size();++i) if(plan->slots[i]!=Error::ok)
                    slots+=(slots.isEmpty()?juce::String{}:t("、"))+juce::String(static_cast<int>(i+1));
                status_=t("槽 ")+slots+t(" 在当前会话不可用");
                fullNote_=recoveryDetails(*plan);
                resized();
            } else status_=failure(r);
        } else if (reply.detail==Detail::badPath) status_=t("请选择有效的本地备份目录");
        else if (reply.detail==Detail::cancelled) status_=t("已取消");
        else status_=t("无法读写备份 · 原配置保留");
        refresh();
        if (restore_.isVisible() && restore_.isEnabled()) restore_.grabKeyboardFocus();
    }
    void commit() {
        if (!front_ || assembly_.locked() || !staged_ || repair_ || inFlight_ || chooser_) return;
        auto candidate=std::move(*staged_);
        staged_.reset();
        // Same serialized transport owner; preview does NOT permit the commit.
        // Resolve the exact catalog again immediately before asking Editor.
        const auto r=assembly_.previewRestore(candidate);
        if (!r) status_=failure(r);
        else {
            const auto applied=panel_.restoreSnapshot(candidate);
            status_=applied?t("场景库已恢复 · 不开启声音"):failure(applied);
        }
        fullNote_.clear();
        refresh();
    }
    static juce::String failure(rackScene::Result result) {
        using juce::String;
        String text;
        switch (result.error) {
            case Error::locked: text=t("运输仍锁定"); break;
            case Error::missing: text=t("插件缺失或版本不匹配"); break;
            case Error::ambiguous: text=t("存在重复插件身份"); break;
            case Error::blocked: text=t("插件未获配置批准"); break;
            default: text=t("不兼容的场景备份"); break;
        }
        if (result.slot<rackScene::slotCount)
            text=t("槽 ")+String(static_cast<int>(result.slot+1))+": "+text;
        return text+t(" · 原配置保留");
    }

    rackScene::Assembly assembly_;
    SceneRackPanel panel_;
    juce::TextButton backup_{t("备份到…")},open_{t("打开备份…")},restore_{t("确认恢复")},cancel_{t("取消")},
        reviewPlugin_{t("插件目录…")};
    juce::Label note_;
    juce::String status_,fullNote_;
    std::unique_ptr<juce::FileChooser> chooser_;
    rackScene::Snapshot backed_{}; // initial working state or last accepted explicit backup
    std::optional<rackScene::Snapshot> staged_;
    std::optional<rackScene::RecoveryPlan> repair_;
    std::filesystem::path stagedSource_;
    std::optional<std::uint64_t> inFlight_;
    Operation operation_{Operation::read};
    std::uint64_t generation_{};
    bool front_{},reviewingPlugin_{},reviewingRecovery_{};
    SafePointer<juce::AlertWindow> reviewDialog_,recoveryDialog_;
    std::jthread worker_;
    inline static const auto dark_=juce::Colour::fromRGB(15,25,28),well_=juce::Colour::fromRGB(11,22,25),
        paper_=juce::Colour::fromRGB(225,236,231),muted_=juce::Colour::fromRGB(156,175,174);
};

// Drop-in RackPanel surface for Workbench. The original rack and backing
// preview stay alive behind the scene tab. Analysis↔Rack still owns native
// output teardown, source/selection state and RackPanel::leave().
class RackWithScenes final : public juce::Component, private juce::Timer {
    enum class View { rack, scenes, take };
public:
    using State=voxgleam::rack::PanelState;
    using ReaderDrain=RackPanel::ReadDrainTicket;
    explicit RackWithScenes(rackScene::TransportBinding binding=rackScene::TransportBinding::requireOwners,
                            std::optional<RackPanel::Readers> readers={})
        :rack_(readers?std::move(*readers):RackPanel::defaultReaders()),scene_(binding) {
        addAndMakeVisible(rack_);
        addChildComponent(scene_);
        addChildComponent(takePanel_);
        addAndMakeVisible(rackView_);
        addAndMakeVisible(sceneView_);
        addAndMakeVisible(takeView_);
        for (auto* b:{&rackView_,&sceneView_,&takeView_}) {
            b->setToggleable(true);
            b->setColour(juce::TextButton::buttonColourId,juce::Colour::fromRGB(11,22,25));
            b->setColour(juce::TextButton::buttonOnColourId,juce::Colour::fromRGB(49,79,61));
        }
        rackView_.setTitle(tr("显示设备、伴奏和机架"));
        sceneView_.setTitle(tr("显示配置场景，不接管设备"));
        takeView_.setTitle(tr("查看分轨与输出，尚未接入可用声卡"));
        rackView_.onClick=[this]{ show(View::rack); };
        sceneView_.onClick=[this]{ show(View::scenes); };
        takeView_.onClick=[this]{ show(View::take); };
        rack_.onStateChanged=[this](State state) { if (onStateChanged) onStateChanged(state); };
        rack_.gateDraft().onSaveDraft=[this](const auto& shown,const auto& proposed) {
            return front_==View::rack && isShowing() && !rack_.armEnabled() && scene_.saveRackGate(shown,proposed);
        };
        rack_.sendsDraft().onSaveDraft=[this](const auto& shown,const auto& proposed) {
            return front_==View::rack && isShowing() && !rack_.armEnabled() && scene_.saveRackSends(shown,proposed);
        };
        rack_.eqDraft().onSaveDraft=[this](const rackEq::Bands& shown,const rackEq::Bands& proposed) {
            return front_==View::rack && isShowing() && !rack_.armEnabled() && scene_.saveRackEq(shown,proposed);
        };
        show(View::rack);
    }
    ~RackWithScenes() override { stopTimer(); }
    void leave() {
        show(View::rack);
        rack_.leave();
    }
    // For a host that first prevents new reader actions. Do not switch the
    // active rack/scene/recording tab or discard a draft while only waiting.
    [[nodiscard]] ReaderDrain requestReaderDrain() {return rack_.leave();}
    [[nodiscard]] bool readersDrained(const ReaderDrain& ticket) const noexcept {
        return rack_.readersDrained(ticket);
    }
    [[nodiscard]] bool finishLeaveAfterReaderDrain(const ReaderDrain& ticket) {
        if(!readersDrained(ticket)) return false;
        show(View::rack); // same final UI reset as the legacy leave()
        return true;
    }
    void showOccupied() { rack_.showOccupied(); }
    [[nodiscard]] State state() const { return rack_.state(); }
    [[nodiscard]] bool armEnabled() const { return rack_.armEnabled(); }
    [[nodiscard]] SceneWorkspace& sceneControls() noexcept { return scene_; }
    [[nodiscard]] auto selectedBackingPreview() const noexcept { return rack_.selectedBackingPreview(); }
    [[nodiscard]] bool selectingBackingPreview() const noexcept { return rack_.selectingBackingPreview(); }
    [[nodiscard]] bool hasUncommittedEdits() const {
        return rack_.hasUncommittedEdits() || scene_.hasUncommittedEdits();
    }
    [[nodiscard]] bool hasUnbackedSceneEdits() const noexcept {return scene_.hasUnbackedSceneEdits();}
    // Run BEFORE hiding Classic, stopping/destroying any view owner, or
    // passing a reader drain to another workspace. This does not save,
    // discard, transfer devices or authorize any action by itself.
    [[nodiscard]] bool mayLeaveDrafts(bool quitting=false) const {
        return !hasUncommittedEdits() && (!quitting || !hasUnbackedSceneEdits());
    }

    void visibilityChanged() override { refreshFront(); }
    void resized() override {
        auto r=getLocalBounds();
        auto h=r.removeFromTop(33).reduced(10,3);
        rackView_.setBounds(h.removeFromLeft(96));
        h.removeFromLeft(5);
        sceneView_.setBounds(h.removeFromLeft(96));
        h.removeFromLeft(5);
        takeView_.setBounds(h.removeFromLeft(104));
        rack_.setBounds(r);
        scene_.setBounds(r);
        takePanel_.setBounds(r);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour::fromRGB(15,25,28)); }
    std::function<void(State)> onStateChanged;

private:
    void show(View next) {
        front_=next;
        rackView_.setToggleState(next==View::rack,juce::dontSendNotification);
        sceneView_.setToggleState(next==View::scenes,juce::dontSendNotification);
        takeView_.setToggleState(next==View::take,juce::dontSendNotification);
        rack_.setVisible(next==View::rack);
        scene_.setVisible(next==View::scenes);
        takePanel_.setVisible(next==View::take);
        refreshFront();
    }
    void refreshFront() {
        scene_.setFront(front_==View::scenes && isShowing());
        refreshRackEq();
        if (isShowing() && (front_==View::take || front_==View::rack)) {
            if (front_==View::take) takePanel_.refresh();
            startTimerHz(6);
        } else stopTimer();
    }
    void refreshRackEq() {
        const bool allowed=front_==View::rack && isShowing() && !rack_.armEnabled() && scene_.mayEditRackEq();
        rack_.eqDraft().follow(scene_.peakEq(),allowed);
        const auto& scene=scene_.sceneBank().snapshot().current;
        rack_.gateDraft().follow(scene.gate,allowed);
        rack_.sendsDraft().follow({scene.sendSettings,scene.sends},allowed);
    }
    void timerCallback() override {
        if (front_==View::take) takePanel_.refresh();
        else if (front_==View::rack) refreshRackEq();
    }
    RackPanel rack_;
    SceneWorkspace scene_;
    // This workbench never injects a native lease. Display and explicit
    // save-folder selection are possible, but record, monitor and stream stay off.
    RackTakeBridge takeBridge_;
    RackTakeController takePort_{takeBridge_};
    TakeOutputPanel takePanel_{takePort_};
    juce::TextButton rackView_{tr("设备机架")},sceneView_{tr("场景配置")},takeView_{tr("录音与输出")};
    View front_{View::rack};
};
}
