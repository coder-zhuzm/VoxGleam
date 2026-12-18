#pragma once
#include "apps/desktop/scene_plugin_labels.hpp"
#include "core/rack/scene.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace desktop {
namespace rackScene=voxgleam::rack::scene;

// Owner and inventory are application-controlled, on the JUCE message thread.
// This panel edits draft data; no process, audio device, plug-in or archive
// is opened here. A scanned metadata entry is NOT an approved Candidate.
class SceneRackPanel final : public juce::Component {
public:
    struct Known { rackScene::Candidate candidate; juce::String displayName; };
    explicit SceneRackPanel(rackScene::Editor& owner) : editor_(owner) {
        using namespace juce;
        setOpaque(true);
        setTitle(t("插件机架与场景配置"));
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        listen(title_,t("插件机架"),paper_,16,true);
        listen(scope_,t("仅配置 · 不加载第三方"),muted_,12);
        scope_.setJustificationType(Justification::centredRight);
        listen(current_,t("工作配置"),muted_,12);
        listen(status_,{},muted_,12);
        status_.setComponentID("rackscene.status");

        for (std::size_t i=0;i<rows_.size();++i) {
            auto& r=rows_[i];
            listen(r.index,String(static_cast<int>(i+1)).paddedLeft('0',2),muted_,12);
            listen(r.name,{},paper_,14);
            listen(r.tag,{},muted_,11);
            r.tag.setJustificationType(Justification::centredRight);
            const auto id="rackscene."+String(static_cast<int>(i+1));
            r.name.setComponentID(id+".name");
            const auto slot=t("槽 ")+String(static_cast<int>(i+1))+": ";
            button(r.add,t("添加"),slot+t("从已批准的精确身份添加配置"),id+".add",[this,i]{ pick(i); });
            button(r.bypass,t("旁通"),slot+t("切换旁通配置"),id+".bypass",[this,i]{ bypass(i); });
            r.bypass.setToggleable(true);
            button(r.up,t("↑"),slot+t("上移"),id+".up",[this,i]{ move(i,-1); });
            button(r.down,t("↓"),slot+t("下移"),id+".down",[this,i]{ move(i,1); });
            button(r.remove,t("移除"),slot+t("从机架配置移除此槽"),id+".remove",[this,i]{ remove(i); });
            button(r.inspect,t("详情"),slot+t("查看此槽保存的精确插件身份和核验状态"),
                   id+".identity",[this,i]{ inspectSlot(i); });
        }
        addAndMakeVisible(scene_);
        scene_.setComponentID("rackscene.scene");
        scene_.setTitle(t("选择场景，不会自动应用"));
        scene_.setTextWhenNothingSelected(t("选择场景"));
        scene_.setColour(ComboBox::backgroundColourId,well_);
        scene_.setColour(ComboBox::textColourId,paper_);
        scene_.setColour(ComboBox::outlineColourId,rail_);
        scene_.setColour(ComboBox::arrowColourId,accent_);
        scene_.setExplicitFocusOrder(++focus_);
        scene_.onChange=[this]{ ++selectionEpoch_; refresh(); };
        button(recall_,t("召回"),t("将所选场景召回到工作配置"),"rackscene.recall",[this]{ recall(); });
        button(erase_,t("删除"),t("删除所选自定义场景"),"rackscene.erase",[this]{ eraseScene(); });

        addAndMakeVisible(name_);
        name_.setComponentID("rackscene.name");
        name_.setTitle(t("本会话保存的场景名称"));
        name_.setTextToShowWhenEmpty(t("场景名称"),muted_);
        // JUCE's input cap is in characters but the archive limit is UTF-8 bytes.
        // Leave the draft intact, including paste, and validate before saving.
        name_.setTooltip(t("场景名最多 ")+juce::String(static_cast<int>(rackScene::maxNameBytes))+t(" 个 UTF-8 字节"));
        name_.setSelectAllWhenFocused(true);
        name_.setExplicitFocusOrder(++focus_);
        name_.setColour(TextEditor::backgroundColourId,well_);
        name_.setColour(TextEditor::textColourId,paper_);
        name_.setColour(TextEditor::outlineColourId,rail_);
        name_.setColour(TextEditor::focusedOutlineColourId,accent_);
        name_.onTextChange=[this]{ refresh(); };
        name_.onReturnKey=[this]{ if (save_.isEnabled()) save(); };
        button(save_,t("保存副本"),t("另存工作配置，仅本会话"),"rackscene.save",[this]{ save(); });

        button(recover_,t("修复副本…"),t("仅另存所选场景，保留原场景和工作配置"),
               "rackscene.repair-user",[this] {
                   if (const auto index=selectedUser(); index && onRepairUser && mutableNow())
                       onRepairUser(*index);
               });
        button(nativeEditor_,t("插件编辑器"),t("宿主尚未接入，不能打开第三方编辑器"),
               "rackscene.editor",[]{});
        nativeEditor_.setEnabled(false);

        rebuildScenes(1);
        refresh();
    }

    ~SceneRackPanel() override { dismissSlotInfo(); }
    void visibilityChanged() override { if (!isShowing()) dismissSlotInfo(); }

    [[nodiscard]] bool hasUncommittedEdits() const {return name_.getText().isNotEmpty();}
    std::function<void(std::size_t)> onRepairUser;
    [[nodiscard]] std::uint64_t selectionEpoch() const noexcept { return selectionEpoch_; }
    [[nodiscard]] std::optional<std::size_t> selectedUser() const noexcept {
        const auto id=scene_.getSelectedId();
        if (id<=4) return {};
        const auto index=static_cast<std::size_t>(id-5);
        if (index>=editor_.snapshot().users.size()) return {};
        return index;
    }
    void finishUserCopy(rackScene::Result result) {
        if (!result) return describe(result);
        rebuildScenes(4+static_cast<int>(editor_.snapshot().users.size()));
        note(t("已另存到本会话 · 尚未召回"),false);
        if (recall_.isShowing() && recall_.isEnabled()) recall_.grabKeyboardFocus();
    }
    void setInventory(std::vector<Known> approved) {
        // Invalidate any menu shown against a prior snapshot before its
        // callback can bind a now-unrelated index/identity.
        invalidateInteraction();
        known_=std::move(approved);
        inventory_.clear();
        for (const auto& item:known_) inventory_.push_back(item.candidate);
        std::vector<plugin_labels::Row> approvedNames;
        std::vector<std::size_t> positions;
        for (std::size_t i=0;i<known_.size();++i) {
            auto& item=known_[i];
            item.displayName=item.displayName.trim();
            const auto [code,name]=lookup(item.candidate.key);
            if (code!=Error::ok) continue;
            positions.push_back(i);
            approvedNames.push_back({item.candidate.key,name});
        }
        auto labels=plugin_labels::disambiguate(approvedNames);
        for (std::size_t i=0;i<labels.size();++i)
            known_[positions[i]].displayName=std::move(labels[i]);
        refresh();
    }
    void invalidateInteraction() {
        dismissSlotInfo();
        ++inventoryEpoch_;
    }
    void syncActivity() {
        invalidateInteraction();
        if (lastLocked_ && !editor_.locked()) {
            note_=t("配置已解锁");
            fault_=false;
        }
        refresh();
    }
    // External, already committed edit: keep the user's scene selection and named library.
    void workingConfigurationChanged() { changed(); }
    void syncSnapshot() {
        invalidateInteraction();
        clearRecall();
        rebuildScenes(1);
        refresh();
    }
    // A future file worker may read/validate a backup, then return through
    // this message-thread method. It still checks current exact identities
    // and current independent transport locks, not those from file contents.
    [[nodiscard]] rackScene::Result restoreSnapshot(const rackScene::Snapshot& snapshot) {
        auto result=editor_.restore(snapshot,inventory_);
        if (result) {
            syncSnapshot();
            note(t("已恢复快照"),false);
        } else describe(result);
        return result;
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(dark_);
        const auto frame=getLocalBounds().reduced(8);
        g.setColour(face_);
        g.fillRect(frame);
        g.setColour(rail_);
        g.drawRect(frame,1);
        for (const auto& rect:rails_) {
            g.setColour(well_);
            g.fillRect(rect);
            g.setColour(rail_);
            g.drawRect(rect,1);
        }
    }
    void resized() override {
        auto r=getLocalBounds().reduced(18,12);
        auto header=r.removeFromTop(28);
        title_.setBounds(header.removeFromLeft(header.getWidth()/3));
        scope_.setBounds(header);
        current_.setBounds(r.removeFromTop(19));
        for (std::size_t i=0;i<rows_.size();++i) {
            auto& row=rows_[i];
            rails_[i]=r.removeFromTop(32);
            r.removeFromTop(3);
            auto b=rails_[i].reduced(5,3);
            row.index.setBounds(b.removeFromLeft(32));
            const auto tool=[&](juce::Component& c,int w) {
                c.setBounds(b.removeFromRight(w)); b.removeFromRight(3);
            };
            tool(row.remove,43);
            tool(row.down,30);
            tool(row.up,30);
            tool(row.inspect,44);
            auto shared=b.removeFromRight(50);
            row.add.setBounds(shared);
            row.bypass.setBounds(shared);
            b.removeFromRight(4);
            row.tag.setBounds(b.removeFromRight((std::min)(124,b.getWidth()/2)));
            row.name.setBounds(b);
        }
        r.removeFromTop(7);
        auto operations=r.removeFromTop(28);
        auto left=operations.removeFromLeft(operations.getWidth()/2);
        erase_.setBounds(left.removeFromRight(44));
        left.removeFromRight(4);
        recall_.setBounds(left.removeFromRight(49));
        left.removeFromRight(4);
        scene_.setBounds(left);
        operations.removeFromLeft(10);
        save_.setBounds(operations.removeFromRight(72));
        operations.removeFromRight(4);
        name_.setBounds(operations);
        r.removeFromTop(6);
        auto footer=r.removeFromTop(25);
        nativeEditor_.setBounds(footer.removeFromRight(86));
        footer.removeFromRight(4);
        if (recover_.isVisible()) {
            recover_.setBounds(footer.removeFromRight(88));
            footer.removeFromRight(4);
        }
        status_.setBounds(footer);
    }

private:
    using Error=rackScene::Error;
    using Result=rackScene::Result;
    struct KeyButton final : juce::TextButton {
        bool keyPressed(const juce::KeyPress& key) override {
            if (isEnabled() && key.isKeyCode(juce::KeyPress::spaceKey) && !key.getModifiers().isAnyModifierKeyDown()) {
                triggerClick();
                return true;
            }
            return juce::TextButton::keyPressed(key);
        }
    };
    struct SlotRow {
        juce::Label index,name,tag;
        KeyButton add,bypass,up,down,remove,inspect;
    };
    static juce::String t(const char* utf8) { return juce::String::fromUTF8(utf8); }
    class SlotIdentityView final : public juce::Component {
    public:
        SlotIdentityView(int width,const juce::String& reason,const rackScene::PluginKey& key) {
            caption_.setComponentID("rackscene.slot-identity-reason");
            caption_.setText(reason,juce::dontSendNotification);
            caption_.setMinimumHorizontalScale(.85f);
            addAndMakeVisible(caption_);
            value_.setComponentID("rackscene.slot-identity-value");
            value_.setTitle(t("此槽的 UID 和 SHA-256，可选中复制"));
            value_.setReadOnly(true);
            value_.setMultiLine(true,true);
            value_.setScrollbarsShown(false);
            value_.setFont(juce::Font(juce::FontOptions(12.f)));
            value_.setText(plugin_labels::exactIdentity(key),false);
            addAndMakeVisible(value_);
            setSize(width,108);
        }
        void resized() override {
            auto r=getLocalBounds().reduced(4);
            caption_.setBounds(r.removeFromTop(27));
            value_.setBounds(r);
        }
    private:
        juce::Label caption_;
        juce::TextEditor value_;
    };
    void dismissSlotInfo() {
        if (slotInfo_) {
            slotInfo_->dismiss();
            slotInfo_=nullptr;
        }
    }
    void inspectSlot(std::size_t i) {
        if (!isShowing() || !isEnabled() || !mutableNow()) return;
        const auto& slot=editor_.snapshot().current.slots[i];
        if (!slot) return;
        const auto [code,name]=lookup(slot->key);
        const auto reason=t("槽 ")+juce::String(static_cast<int>(i+1))+t(" · ")+
            (code==Error::ok?t("精确身份已核验 · 未加载"):name);
        dismissSlotInfo();
        auto content=std::make_unique<SlotIdentityView>(juce::jlimit(280,510,getWidth()-44),reason,slot->key);
        slotInfo_=&juce::CallOutBox::launchAsynchronously(std::move(content),rows_[i].inspect.getBounds(),this);
        slotInfo_->setComponentID("rackscene.slot-identity");
    }
    static juce::String label(const std::u8string& s) { return t(reinterpret_cast<const char*>(s.c_str())); }
    static std::u8string u8(const juce::String& s) {
        return {reinterpret_cast<const char8_t*>(s.toRawUTF8())};
    }
    void listen(juce::Label& dest,const juce::String& text,juce::Colour colour,float size,bool bold=false) {
        addAndMakeVisible(dest);
        dest.setText(text,juce::dontSendNotification);
        dest.setColour(juce::Label::textColourId,colour);
        dest.setFont(juce::Font(juce::FontOptions(size,bold?juce::Font::bold:juce::Font::plain)));
        dest.setMinimumHorizontalScale(.84f);
        dest.setJustificationType(juce::Justification::centredLeft);
    }
    void button(juce::TextButton& b,const juce::String& text,const juce::String& title,
                const juce::String& id,std::function<void()> handler) {
        addAndMakeVisible(b);
        b.setButtonText(text);
        b.setTitle(title);
        b.setTooltip(title);
        b.setComponentID(id);
        b.setExplicitFocusOrder(++focus_);
        b.setColour(juce::TextButton::buttonColourId,well_);
        b.setColour(juce::TextButton::buttonOnColourId,accent_.withAlpha(.24f));
        b.setColour(juce::TextButton::textColourOffId,paper_);
        b.setColour(juce::TextButton::textColourOnId,accent_);
        b.setMouseClickGrabsKeyboardFocus(true);
        b.onClick=std::move(handler);
    }
    // Check by full class UID and binary fingerprint. Same display name or
    // class with a different fingerprint is not a substitute.
    std::pair<Error,juce::String> lookup(const rackScene::PluginKey& key) const {
        const Known* matched=nullptr;
        for (const auto& c:known_) {
            if (!(c.candidate.key==key)) continue;
            if (matched) return {Error::ambiguous,t("插件身份冲突")};
            matched=&c;
        }
        if (!matched) return {Error::missing,t("精确版本未核验")};
        if (!matched->candidate.allowed) return {Error::blocked,t("未批准用于配置")};
        return {Error::ok,matched->displayName.isEmpty()?t("未命名插件"):matched->displayName};
    }
    bool mutableNow() const { return !editor_.locked(); }
    void refresh() {
        const auto locked=!mutableNow();
        lastLocked_=locked;
        const auto& now=editor_.snapshot().current;
        bool canAdd=false;
        for (const auto& k:known_) canAdd|=lookup(k.candidate.key).first==Error::ok;
        std::size_t occupied=0;
        for (std::size_t i=0;i<rows_.size();++i) {
            auto& row=rows_[i];
            auto selected=bool(now.slots[i]);
            occupied+=selected;
            row.add.setVisible(!selected);
            row.bypass.setVisible(selected);
            row.add.setEnabled(!locked && !selected && canAdd);
            row.remove.setEnabled(!locked && selected);
            row.inspect.setVisible(selected);
            row.inspect.setEnabled(!locked && selected);
            row.up.setEnabled(!locked && selected && i>0);
            row.down.setEnabled(!locked && selected && i+1<rows_.size());
            row.bypass.setEnabled(!locked && selected);
            row.bypass.setToggleState(selected && now.slots[i]->bypass,juce::dontSendNotification);
            if (selected) {
                const auto [code,name]=lookup(now.slots[i]->key);
                row.name.setText(name,juce::dontSendNotification);
                row.name.setTooltip(name); // full name remains available when the slot is narrow
                row.name.setTitle(name);
                row.tag.setText(code==Error::ok ? (now.slots[i]->bypass?t("旁通配置"):t("未加载")):t("不可用"),
                                juce::dontSendNotification);
                row.tag.setColour(juce::Label::textColourId,code==Error::ok?muted_:warn_);
            } else {
                row.name.setText(t("空槽"),juce::dontSendNotification);
                row.name.setTooltip({});
                row.name.setTitle(t("空槽"));
                row.tag.setText({},juce::dontSendNotification);
            }
        }
        current_.setText(active_+"  ·  "+juce::String(static_cast<int>(occupied))+"/4",juce::dontSendNotification);
        recall_.setEnabled(!locked && scene_.getSelectedId()>0);
        erase_.setEnabled(!locked && scene_.getSelectedId()>4);
        bool unavailable=false;
        if (const auto index=selectedUser(); index && onRepairUser)
            for (const auto& slot:editor_.snapshot().users[*index].scene.slots)
                if (slot && rackScene::resolveKey(slot->key,inventory_)!=Error::ok) { unavailable=true; break; }
        if (unavailable!=recover_.isVisible()) {
            recover_.setVisible(unavailable);
            resized();
        }
        recover_.setEnabled(!locked && unavailable);
        name_.setEnabled(!locked);
        const auto draftName=name_.getText();
        const bool tooLong=draftName.getNumBytesAsUTF8()>rackScene::maxNameBytes;
        save_.setEnabled(!locked && !tooLong && rackScene::detail::validName(u8(draftName)));
        if (locked) {
            status_.setText(t("配置已锁定：录音／推流进行中或状态未知"),juce::dontSendNotification);
            status_.setColour(juce::Label::textColourId,warn_);
        } else if (tooLong) {
            status_.setText(t("场景名过长，最多 ")+juce::String(static_cast<int>(rackScene::maxNameBytes))+
                            t(" 个 UTF-8 字节"),juce::dontSendNotification);
            status_.setColour(juce::Label::textColourId,warn_);
        } else {
            status_.setText(note_.isEmpty()?t("场景只改配置，不启动声音"):note_,juce::dontSendNotification);
            status_.setColour(juce::Label::textColourId,fault_?warn_:muted_);
        }
    }
    void note(const juce::String& text,bool fault) {
        note_=text; fault_=fault; refresh();
    }
    void describe(Result r) {
        juce::String why;
        switch (r.error) {
            case Error::missing: why=t("当前会话未核验到精确版本"); break;
            case Error::ambiguous: why=t("插件身份冲突"); break;
            case Error::blocked: why=t("插件被禁止"); break;
            case Error::locked: why=t("传输状态锁定"); break;
            case Error::duplicateName: why=t("场景名已存在"); break;
            case Error::tooLarge: why=t("场景数量或参数超限"); break;
            case Error::notFound: why=t("场景不存在"); break;
            default: why=t("配置无效"); break;
        }
        if (r.slot<rows_.size()) why=t("槽 ")+juce::String(static_cast<int>(r.slot+1))+": "+why;
        note(why+t("，原配置不变"),true);
    }
    void rebuildScenes(int choose) {
        ++selectionEpoch_;
        scene_.clear(juce::dontSendNotification);
        int index=1;
        for (const auto& p:factory_) scene_.addItem(label(p.name)+t(" · 内建"),index++);
        if (!editor_.snapshot().users.empty()) scene_.addSeparator();
        for (const auto& p:editor_.snapshot().users) scene_.addItem(label(p.name),index++);
        scene_.setSelectedId(choose,juce::dontSendNotification);
    }
    void recall() {
        const auto id=scene_.getSelectedId();
        if (id<=0) return;
        if (id<=4) apply(factory_[static_cast<std::size_t>(id-1)],true);
        else {
            const auto& all=editor_.snapshot().users;
            const auto i=static_cast<std::size_t>(id-5);
            if (i<all.size()) apply(all[i],false);
        }
    }
    void apply(const rackScene::NamedScene& scene,bool builtin) {
        const auto next=builtin?label(scene.name)+t(" · 内建"):label(scene.name);
        // Names are unique within the user bank. Never infer origin from the
        // displayed label: a user can name a copy like a built-in entry.
        auto user=builtin?std::optional<std::u8string>{}:std::optional{scene.name};
        const auto r=editor_.replace(scene.scene,inventory_);
        if (!r) return describe(r);
        invalidateInteraction();
        active_=next;
        recalledUser_=std::move(user);
        note(t("已召回配置"),false);
    }
    void save() {
        const auto text=u8(name_.getText());
        const auto r=editor_.saveAs(text);
        if (!r) return describe(r);
        name_.setText({},false);
        rebuildScenes(4+static_cast<int>(editor_.snapshot().users.size()));
        note(t("已保存副本 · 仅本会话"),false);
        if (recall_.isShowing() && recall_.isEnabled()) recall_.grabKeyboardFocus();
    }
    void eraseScene() {
        const auto id=scene_.getSelectedId();
        if (id<=4) return;
        const auto& all=editor_.snapshot().users;
        const auto i=static_cast<std::size_t>(id-5);
        if (i>=all.size()) return;
        const std::u8string name=all[i].name;
        if (auto r=editor_.erase(name); !r) return describe(r);
        if (recalledUser_==name) clearRecall();
        rebuildScenes(1);
        note(t("已移除副本 · 当前配置保留"),false);
        if (scene_.isShowing()) scene_.grabKeyboardFocus();
    }
    void clearRecall() {
        active_=t("工作配置");
        recalledUser_.reset();
    }
    void changed() {
        invalidateInteraction();
        clearRecall();
        note(t("机架配置已更新"),false);
    }
    bool commit(rackScene::Scene draft) {
        if (auto result=editor_.replace(draft,inventory_); !result) {
            describe(result);
            return false;
        }
        changed();
        return true;
    }
    void bypass(std::size_t i) {
        auto draft=editor_.snapshot().current;
        if (!draft.slots[i]) return;
        draft.slots[i]->bypass=!draft.slots[i]->bypass;
        commit(std::move(draft));
    }
    void remove(std::size_t i) {
        if (auto result=editor_.removeSlot(i); !result) return describe(result);
        changed();
        if (scene_.isShowing()) scene_.grabKeyboardFocus();
    }
    void move(std::size_t i,int delta) {
        auto draft=editor_.snapshot().current;
        const auto target=static_cast<std::size_t>(static_cast<int>(i)+delta);
        if (!draft.slots[i] || !draft.move(i,target)) return;
        if (commit(std::move(draft)) && rows_[target].bypass.isShowing())
            rows_[target].bypass.grabKeyboardFocus();
    }
    void pick(std::size_t i) {
        if (!mutableNow() || editor_.snapshot().current.slots[i]) return;
        juce::PopupMenu menu;
        std::vector<rackScene::PluginKey> keys;
        for (const auto& item:known_) {
            const auto [state,name]=lookup(item.candidate.key);
            if (state!=Error::ok) continue;
            keys.push_back(item.candidate.key);
            menu.addItem(static_cast<int>(keys.size()),name);
        }
        menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(rows_[i].add),
            [safe=juce::Component::SafePointer<SceneRackPanel>(this),i,keys=std::move(keys),epoch=inventoryEpoch_](int choice) {
                if (!safe || choice<=0 || epoch!=safe->inventoryEpoch_ || !safe->isShowing() ||
                    !safe->isEnabled() || !safe->mutableNow()) return;
                const auto at=static_cast<std::size_t>(choice-1);
                if (at>=keys.size() || safe->lookup(keys[at]).first!=Error::ok) return;
                auto draft=safe->editor_.snapshot().current;
                if (draft.slots[i]) return;
                draft.slots[i]=rackScene::Insert{keys[at],false,{}};
                if (safe->commit(std::move(draft)) && safe->rows_[i].bypass.isShowing())
                    safe->rows_[i].bypass.grabKeyboardFocus();
            });
    }

    rackScene::Editor& editor_;
    const std::array<rackScene::NamedScene,4> factory_=rackScene::factory();
    std::vector<Known> known_;
    std::vector<rackScene::Candidate> inventory_;
    std::array<SlotRow,rackScene::slotCount> rows_;
    juce::Component::SafePointer<juce::CallOutBox> slotInfo_;
    std::array<juce::Rectangle<int>,rackScene::slotCount> rails_;
    juce::ComboBox scene_;
    juce::TextEditor name_;
    KeyButton recall_,erase_,save_,recover_,nativeEditor_;
    juce::Label title_,scope_,current_,status_;
    juce::String active_=t("工作配置"),note_;
    std::optional<std::u8string> recalledUser_;
    std::uint64_t inventoryEpoch_{},selectionEpoch_{};
    int focus_{};
    bool fault_{},lastLocked_{};
    inline static const auto dark_=juce::Colour::fromRGB(15,25,28), face_=juce::Colour::fromRGB(20,32,35),
        well_=juce::Colour::fromRGB(11,22,25), rail_=juce::Colour::fromRGB(53,72,75),
        paper_=juce::Colour::fromRGB(225,236,231), muted_=juce::Colour::fromRGB(156,175,174),
        warn_=juce::Colour::fromRGB(247,199,116), accent_=juce::Colour::fromRGB(177,246,161);
};
}
