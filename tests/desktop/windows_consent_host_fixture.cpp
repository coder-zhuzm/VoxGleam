// Exact device-page/gesture controls, fake identity, fake inventory and fake
// permission port. This binary cannot link or call the native capability port.
#include "apps/desktop/win_device_picker_panel.hpp"
#include <chrono>
#include <cstdio>
#include <stdexcept>
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
#include <filesystem>
#include <random>
#endif

namespace wa=voxgleam::rack::wasapi;
namespace c=voxgleam::recording::windows_mic_consent;
namespace {
void need(bool v,const char* what){if (!v) throw std::runtime_error(what);}
struct Counts { unsigned made{},started{},checked{},polls{}; bool done{},live{true}; std::function<void()> duringStart; };
struct Fake final : c::Port {
    explicit Fake(std::shared_ptr<Counts> c):counts(std::move(c)){}
    c::Launch start(const c::StartWindow& w) noexcept override {
        ++counts->started;
        if (!w.claim()) return c::Launch::notStarted;
        if (counts->duringStart) counts->duringStart();
        return c::Launch::pending;
    }
    std::optional<c::Terminal> poll() noexcept override {
        ++counts->polls;
        if (counts->done) return c::Terminal{c::Access::allowed};
        return {};
    }
    bool monitorCurrent() const noexcept override {return counts->live;}
    c::Access check() noexcept override {++counts->checked;return c::Access::allowed;}
    std::shared_ptr<Counts> counts;
};
template<class T>
T& get(juce::Component& root,const char* id) {
    if (auto* item=root.findChildWithID(id)) if (auto* ctl=dynamic_cast<T*>(item)) return *ctl;
    for (auto* child:root.getChildren())
        if (auto* item=child->findChildWithID(id)) if (auto* ctl=dynamic_cast<T*>(item)) return *ctl;
    throw std::runtime_error(id);
}
void pump(int ms=260) {juce::MessageManager::getInstance()->runDispatchLoopUntil(ms);}
template<class P> void until(P predicate,const char* fail) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(4);
    while(!predicate() && std::chrono::steady_clock::now()<end)pump(12);
    need(predicate(),fail);
}
// A deterministic JUCE pointer event is delivered solely to the fixture's
// injected port; a system mouse or microphone prompt is never exercised.
void pointer(juce::Button& b,bool down) {
    auto time=juce::Time::getCurrentTime();
    const juce::Point<float> point{8,8};
    juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(),point,
        juce::ModifierKeys(down?juce::ModifierKeys::leftButtonModifier:0),
        0,0,0,0,0,&b,&b,time,point,time,1,false);
    auto& target=static_cast<juce::Component&>(b);
    if(down)target.mouseDown(e);else target.mouseUp(e);
}
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
namespace cap=voxgleam::recording::windows_capture;
namespace sel=voxgleam::recording::windows_capture_selector;
struct ExactFake final : cap::RefreshReader {
    std::atomic_uint reads{};
    sel::Read read(const sel::Refresh& ticket) override {
        if (!ticket.claim()) return {};
        ++reads;
        return {sel::Status::listed,{{L"opaque-a",L"Mic",true,true},{L"opaque-b",L"Mic",true,true},{L"not-capture",L"Mic",true,false}},0};
    }
};
#endif
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
namespace pairUi=desktop::win_reviewed_pair_presenter;
namespace published=voxgleam::recording::windows_pair_publication;
struct PairDisplayFake final:pairUi::Port {
    pairUi::Fresh observe(const pairUi::Ticket& ticket) noexcept override {
        const auto& r=*ticket->reviewed;
        return {ticket,r.app,pairUi::consent::Access::allowed,pairUi::PermissionProof::freshAwaitedSameApp,
                r.input,r.format.format,r.folder,true,true};
    }
    pairUi::Submit submit(const pairUi::Ticket& shown) noexcept override {
        ticket=shown;
        return pairUi::Submit::accepted;
    }
    void revoke(const pairUi::Ticket&) noexcept override {}
    pairUi::Ticket ticket;
};
#endif
void run() {
    auto counts=std::make_shared<Counts>();unsigned identityQueries{};
    std::atomic_uint reads{};
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
    namespace fs=std::filesystem;
    struct Temp {
        fs::path root;
        Temp() {
            const auto where=fs::canonical(fs::temp_directory_path());
            std::random_device random;
            for(unsigned i=0;i<12;++i) {
                auto p=where/("vg-win-destination-review-"+std::to_string(random()));
                if(fs::create_directory(p)){root=std::move(p);return;}
            }
            throw std::runtime_error("could not acquire a distinct disposable directory");
        }
        ~Temp(){std::error_code ignored;fs::remove_all(root,ignored);}
    } temp;
    const auto folder=temp.root/"folder-A", moved=temp.root/"observed-move";
    need(fs::create_directory(folder),"fixture folder");
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
    const auto folderB=temp.root/"folder-B";
    need(fs::create_directory(folderB),"separate fixture folder B");
#endif
    const juce::File chosen(juce::String(folder.c_str()));
    desktop::WinDestinationReadReview::Complete pendingFolder;
    unsigned folderRequests{};
#endif
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
    auto exact=std::make_shared<ExactFake>();
#endif
    auto pageOwner=std::make_unique<desktop::WinDevicePickerPanel>(desktop::WinDevicePickerPanel::Readers{
        [&](std::stop_token) {
            ++reads;
            constexpr wa::ContainerId container{1,2,3,{4}};
            const std::array rows{
                wa::RegistryEndpoint{wa::Flow::capture,true,L"fake-target",{},L"Mic",container,false,wa::EndpointKind::microphone},
                wa::RegistryEndpoint{wa::Flow::playback,true,L"fake-output",{},L"Speaker",container,false,wa::EndpointKind::speakers}};
            return wa::CatalogRead{{voxgleam::rack::InventoryStatus::ok},wa::EndpointCatalog::fromRegistry(rows)};
        },{},
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
        {exact,cap::systemRefreshExecutor()},
#else
        {},
#endif
        {
          [&](void* h){++identityQueries;return desktop::ConsentIdentity{3,5,h?7u:0u};},
          [counts](void*) {++counts->made;return std::make_unique<Fake>(counts);}
        }
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
        , [&](auto complete){++folderRequests;pendingFolder=std::move(complete);}
#endif
        });
    auto& page=*pageOwner;
    page.setBounds(50,50,670,310);page.addToDesktop(juce::ComponentPeer::windowHasTitleBar);page.setVisible(true);
    auto& ask=get<juce::Button>(page,"winConsent.request");
    auto& status=get<juce::Label>(page,"winConsent.result");
    auto& refresh=get<juce::Button>(page,"winDevice.refresh");
    auto& input=get<juce::ComboBox>(page,"winDevice.input");
    auto& output=get<juce::ComboBox>(page,"winDevice.output");
    need(!ask.isEnabled() && !reads && !identityQueries && !counts->made,"startup queried Windows");
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
    auto& folderChoose=get<juce::Button>(page,"winFolderRead.choose");
    auto& folderConfirm=get<juce::Button>(page,"winFolderRead.confirm");
    auto& folderStatus=get<juce::Label>(page,"winFolderRead.status");
    need(!folderChoose.isEnabled() && !folderConfirm.isEnabled() && !folderRequests,
         "destination card chose or read without exact row and explicit action");
#endif
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
    page.toFront(true); // fixture window only; verify real keyboard focus handoff
    auto& openPair=get<juce::Button>(page,"winPairedPreview.open");
    auto& pairPane=get<desktop::WinPairedRecordingPreview>(page,"winPairedPreview.pane");
    auto& pairStart=get<juce::Button>(page,"winPairedPreview.start");
    auto& pairBack=get<juce::Button>(page,"winPairedPreview.back");
    auto& pairLabel=get<juce::Label>(page,"winPairedPreview.receipt");
    need(openPair.isShowing() && !pairPane.isShowing(),"paired trial entry only, no mounted pane on launch");
    openPair.onClick();
    need(pairPane.isShowing() && pairPane.getPeer()==page.getPeer() &&
         !pairStart.isEnabled() && !pairStart.onClick &&
         !identityQueries && !folderRequests && !reads && !counts->made && !exact->reads,
         "opening private pair pane never asks Windows, chooses a folder, or scans");
    for(auto* control:{&refresh,&ask,&folderChoose,&folderConfirm,&openPair})
        need(!control->isShowing() && !control->isEnabled() && !control->isAccessible(),
             "covered permission/chooser/refresh controls leave focus and accessibility trees");
    pairStart.triggerClick();refresh.triggerClick();folderChoose.triggerClick();ask.triggerClick();pump();
    need(!identityQueries && !counts->made && !counts->started && !folderRequests && !reads && !exact->reads,
         "queued covered controls and disabled Start cannot reach a backend");
    pairBack.onClick();
    need(!pairPane.isShowing() && openPair.isShowing() && openPair.isEnabled() && openPair.isAccessible() &&
         refresh.isShowing() && refresh.isEnabled() && refresh.isAccessible() &&
         !identityQueries && !counts->made && !folderRequests && !reads && !exact->reads,
         "Back restores ordinary controls with no permission, directory or enumeration side effects");
    until([&]{return openPair.hasKeyboardFocus(false);},"explicit Back did not restore focus to the opener");
#endif
    auto select=[&] {
        refresh.onClick();until([&]{return input.getNumItems()!=0;},"no synthetic catalog");
        input.setSelectedId(input.getItemId(0),juce::sendNotificationSync);
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
        need(!ask.isEnabled()&&!output.getSelectedId(),"generic endpoint unlocked permission");
        auto& exactRefresh=get<juce::Button>(page,"winCapturePreview.refresh");
        auto& list=get<juce::ComboBox>(page,"winCapturePreview.list");
        exactRefresh.onClick();
        until([&]{return list.getNumItems()==2;},"capture enumeration did not filter to exact rows");
        need(!ask.isEnabled() && !list.getSelectedId(),"new catalog automatically selected or requested");
        list.setSelectedId(list.getItemId(1),juce::sendNotificationSync);
        until([&]{return ask.isEnabled();},"explicit WinRT row failed to scope control");
#else
        need(ask.isEnabled()&&!output.getSelectedId(),"selecting input opened or selected output");
#endif
    };
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
    need(!exact->reads,"showing view enumerated exact devices");
#endif
    select();
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
    auto& list=get<juce::ComboBox>(page,"winCapturePreview.list");
    need(!list.getItemText(0).contains("opaque") && !list.getItemText(1).contains("opaque"),"raw interface ID shown");
    auto& clear=get<juce::Button>(page,"winCapturePreview.clear");
    const auto exactReads=exact->reads.load(), genericReads=reads.load();
    const auto previous=list.getSelectedId();
    need(clear.isShowing() && clear.isEnabled() && previous!=0,"no clear action for selected microphone");
    pointer(ask,true);clear.onClick();pointer(ask,false);
    until([&]{return !ask.isEnabled();},"cleared input still eligible for permission check");
    need(!counts->made && !counts->started && list.getNumItems()==2 && !list.getSelectedId() &&
         !clear.isShowing() && !output.getSelectedId(),"clearing lost catalog, chose default or requested permission");
    list.setSelectedId(previous,juce::sendNotificationSync);
    until([&]{return ask.isEnabled();},"same microphone could not be explicitly reselected");
    pointer(ask,true);clear.onClick();
    list.setSelectedId(previous,juce::sendNotificationSync);pointer(ask,false);
    need(!counts->made && !counts->started && exact->reads==exactReads && reads==genericReads &&
         clear.isShowing(),"clear/reselect reused a stale press or enumerated devices");
    pointer(ask,true);
    list.setSelectedId(list.getItemId(0),juce::sendNotificationSync);
    list.setSelectedId(list.getItemId(1),juce::sendNotificationSync);
    pointer(ask,false);
    need(!counts->made && !counts->started,"A-B-A exact-row change reused stale gesture");
#endif
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
    need(folderChoose.isEnabled() && !folderConfirm.isEnabled() && !folderRequests,
         "exact row did not merely enable manual folder selection");
    folderChoose.onClick();
    need(folderRequests==1 && pendingFolder && !folderConfirm.isEnabled(),"folder path was defaulted");
    auto old=std::exchange(pendingFolder,{});
    list.setSelectedId(list.getItemId(0),juce::sendNotificationSync);
    list.setSelectedId(list.getItemId(1),juce::sendNotificationSync);
    old(chosen);
    need(!folderConfirm.isEnabled(),"late folder reply reached A-B-A scope");
    folderChoose.onClick();
    need(pendingFolder && folderRequests==2,"fresh manual folder visit did not arrive");
    std::exchange(pendingFolder,{})(juce::File{});
    need(!folderConfirm.isEnabled(),"cancelled folder could be read");
    folderChoose.onClick();
    need(pendingFolder && folderRequests==3,"new folder visit");
    std::exchange(pendingFolder,{})(chosen);
    need(folderConfirm.isEnabled() &&
         MoveFileExW(folder.c_str(),moved.c_str(),0) && MoveFileExW(moved.c_str(),folder.c_str(),0),
         "folder was pinned before manual confirmation");
    folderConfirm.onClick();
    const auto blockedMove=MoveFileExW(folder.c_str(),moved.c_str(),0);
    const auto moveStatus=GetLastError();
    need(!blockedMove && (moveStatus==ERROR_ACCESS_DENIED || moveStatus==ERROR_SHARING_VIOLATION) &&
         !folderConfirm.isEnabled() && folderStatus.getText().contains(juce::String::fromUTF8("已固定目录")) &&
         !counts->made && !counts->started && fs::is_empty(folder),
         "confirmed object not retained or folder action altered consent or disk");
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
    openPair.onClick();
    const auto pairedScope=pairPane.currentReviewScope();
    const auto& pairedFolder=get<juce::Label>(page,"winPairedPreview.folder");
    need(pairPane.isShowing() && pairedScope && pairedScope.folderVisit && pairedScope.fixtureVolume &&
         !pairStart.isEnabled() && pairedFolder.getText().contains(juce::String::fromUTF8("只读观察")),
         "mounted real profile shows exact NTFS review, not writable grant or Start");
    folderChoose.onClick(); // direct callback bypasses disabled button: view guard must still deny it.
    need(folderRequests==3 && !pendingFolder,"covered directory cannot open a new picker even with a queued callback");
    PairDisplayFake receiptFixture;
    auto presenter=std::make_shared<pairUi::Presenter>(receiptFixture,true);
    // Distinct clock domains: these synthetic app/device/create IDs are
    // not obtained by treating the real page's display visit as authority.
    const pairUi::Review synthetic{{17,21,4,313,pairedScope.catalog,91,11},
         {pairedScope.row,91,pairedScope.catalog,48000,2,1},{6,313,{48000,2,3}},
         {313,12,23,14,pairedScope.fixtureVolume,pairedScope.fixtureFile,L"synthetic-a"}};
    const desktop::WinPairedRecordingPreview::FixtureJoin joinedA{pairedScope,synthetic};
    const auto armed=presenter->offer(synthetic);
    need(presenter->start(armed,true) && pairPane.attachFixtureReceiptOwner(joinedA,presenter,armed),
         "test-only exact joined app/device/folder projects typed writer evidence without a real host route");
    need(desktop::presentWindowsPairWriterReceipt(*presenter,receiptFixture.ticket,
             {published::Outcome::admittedUnverified,0},true),"inject typed admitted native-writer outcome");
    until([&]{return pairLabel.getText().contains(juce::String::fromUTF8("不要重复保存"));},
          "true receipt category not rendered by the mounted pane");
    need(!desktop::presentWindowsPairWriterReceipt(*presenter,receiptFixture.ticket,
              {published::Outcome::confirmedNoRename,0},true) && !pairStart.isEnabled(),
         "contradictory native receipt cannot unlock mounted Start");
    need(desktop::presentWindowsPairWriterReceipt(*presenter,receiptFixture.ticket,
             {published::Outcome::verifiedPair,20},true),"matching terminal writer receipt");
    until([&]{return pairLabel.getText().contains("raw.wav") && pairLabel.getText().contains("wet.wav");},
         "paired readback not displayed");
    pairBack.onClick();
    need(!pairPane.isShowing() && !pairLabel.getText().contains("raw.wav") && folderChoose.isEnabled(),
         "leaving mounted preview retires the displayed owner, not the read-only Device review");
#endif
    clear.onClick();
    need(!folderChoose.isEnabled() && !folderConfirm.isEnabled() &&
         MoveFileExW(folder.c_str(),moved.c_str(),0) && MoveFileExW(moved.c_str(),folder.c_str(),0),
         "clearing input did not retire its read-only pin");
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
    list.setSelectedId(list.getItemId(0),juce::sendNotificationSync);
    until([&]{return folderChoose.isEnabled();},"fresh B row was not selectable after Back");
    folderChoose.onClick();
    need(folderRequests==4 && pendingFolder,"new B scope requires a new explicit folder choice");
    std::exchange(pendingFolder,{})(juce::File(juce::String(folderB.c_str())));
    folderConfirm.onClick();
    openPair.onClick();
    const auto previewB=pairPane.currentReviewScope();
    need(previewB && previewB.fixtureFile!=pairedScope.fixtureFile && previewB.row!=pairedScope.row,
         "B uses actual separate disposable NTFS object and selected row");
    PairDisplayFake fakeB;
    auto ownerB=std::make_shared<pairUi::Presenter>(fakeB,true);
    auto verifiedB=synthetic;
    verifiedB.app.view=414;verifiedB.app.incarnation=92;verifiedB.app.policy=12;
    verifiedB.app.catalog=previewB.catalog;verifiedB.input.catalog=previewB.catalog;
    verifiedB.input.input=previewB.row;verifiedB.input.incarnation=92;verifiedB.format.view=414;
    verifiedB.folder.view=414;verifiedB.folder.volume=previewB.fixtureVolume;
    verifiedB.folder.file=previewB.fixtureFile;verifiedB.folder.leaf=L"synthetic-b";
    const desktop::WinPairedRecordingPreview::FixtureJoin joinedB{previewB,verifiedB};
    const auto armedB=ownerB->offer(verifiedB);
    auto relabelledA=joinedA;
    relabelledA.mounted=previewB;
    need(!pairPane.attachFixtureReceiptOwner(joinedB,presenter,armed) &&
         !pairPane.attachFixtureReceiptOwner(joinedA,presenter,armed) &&
         !pairPane.attachFixtureReceiptOwner(relabelledA,presenter,armed) &&
         pairLabel.getText().contains(juce::String::fromUTF8("当前没有可核对的保存回执")),
         "live Presenter A and its accurate Review A cannot attach to mounted B, even with Scope B supplied");
    auto wrongRow=joinedB;wrongRow.reviewed.input.input=pairedScope.row;
    auto wrongRowOwner=std::make_shared<pairUi::Presenter>(fakeB,true);
    auto wrongRowReview=wrongRowOwner->offer(wrongRow.reviewed);
    need(!pairPane.attachFixtureReceiptOwner(wrongRow,wrongRowOwner,wrongRowReview),
         "even matching app and folder cannot override independently selected B row");
    auto wrongFolder=joinedB;wrongFolder.reviewed.folder.file=pairedScope.fixtureFile;
    auto wrongOwner=std::make_shared<pairUi::Presenter>(fakeB,true);
    auto wrongReview=wrongOwner->offer(wrongFolder.reviewed);
    need(!pairPane.attachFixtureReceiptOwner(wrongFolder,wrongOwner,wrongReview) &&
         pairPane.attachFixtureReceiptOwner(joinedB,ownerB,armedB),
         "a matching presenter cannot substitute actual pinned folder; exact B still binds");
    auto newer=verifiedB;++newer.app.view;++newer.format.view;++newer.folder.view;
    need(bool(ownerB->offer(newer)) && !pairPane.attachFixtureReceiptOwner(joinedB,ownerB,armedB),
         "new presenter review cannot reuse its old UI receipt binding");
    pairBack.onClick();
    need(!pairStart.isEnabled() && !counts->made && !counts->started &&
         fs::is_empty(folder) && fs::is_empty(folderB),"neither reviewed folder was written or prompted");
    std::puts("PASS native private Workbench paired preview mount: explicit entry, typed receipt, retired selection, Start blocked; fake ports only");
    std::puts("PASS private Workbench preview isolation: keyboard/accessibility removed underlay, Back restores focus, crossed A/B review denied");
#endif
    list.setSelectedId(list.getItemId(1),juce::sendNotificationSync);
    until([&]{return ask.isEnabled() && folderChoose.isEnabled();},"electing again did not reset scope");
    std::puts("PASS real opt-in device page: manual fixed-folder read confirmation, stale A-B-A/cancel ignored, "
              "no chmod/WAV/consent start, verified native pin released on clear");
#endif
    ask.triggerClick();pump();
    need(!counts->made&&!counts->started,"programmatic click issued request");
    pointer(ask,true);page.invalidateDeviceInventory();select();pointer(ask,false);
    need(!counts->made&&!counts->started,"stale press crossed catalog");
    pointer(ask,true);pointer(ask,false);
    need(counts->made==1 && counts->started==1 && !ask.isEnabled(),"fresh action did not issue exactly once");
    counts->done=true;
    until([&]{return counts->checked>0;},"no same-port current observation");
    need(status.getText().contains(juce::String::fromUTF8("本次复查允许")),"false negative fake observation");
    counts->live=false;
    until([&]{return !status.getText().contains(juce::String::fromUTF8("本次复查允许"));},"stale observation on screen");
    counts->done=false;counts->live=true;
    pointer(ask,true);pointer(ask,false);need(counts->started==2,"explicit second action not admitted");
    const auto checked=counts->checked;
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
    // A prior request may have genuinely started in the OS. Clearing the
    // view cannot undo that request, but must retire its result even when
    // the same still-listed row is selected again before its completion.
    const auto duringPending=list.getSelectedId();
    clear.onClick();
    list.setSelectedId(duringPending,juce::sendNotificationSync);
    counts->done=true;pump(600);
    need(counts->started==2 && counts->checked==checked && !status.getText().contains(juce::String::fromUTF8("本次复查允许")),
         "old pending result attached to the cleared/reselected row");
#endif
    page.leave();page.setVisible(false);counts->done=true;pump();page.entered();page.setVisible(true);
    need(!ask.isEnabled() && counts->checked==checked && !output.getSelectedId(),"late grant carried into new view");
    need(counts->made==2 && counts->started==2,"navigation automatically requested consent");
    // The native start can pump the STA and synchronously close the window.
    // The ledger stays alive only through that stack, with no result delivered.
    select();counts->done=false;
    counts->duringStart=[&pageOwner]{pageOwner.reset();};
    const auto beforeShutdown=counts->checked;
    pointer(ask,true);pointer(ask,false);pump();
    need(!pageOwner && counts->started==3 && counts->checked==beforeShutdown,"reentrant shutdown accepted or replayed");
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
    std::puts("PASS exact WinRT input row / fake-only foreground host: generic MMDevice cannot unlock; duplicate labels, A-B-A during gesture, stale catalog, departure, implicit requests blocked");
#endif
    std::puts("PASS actual picker / foreground-check control (fake): no automatic or triggerClick request; stale press, explicit click, same-object check, revocation, late leave and reentrant shutdown; no device or native permission API");
}
}
int main() try {
    juce::ScopedJuceInitialiser_GUI gui;run();return 0;
} catch (const std::exception& e) { std::fprintf(stderr,"FAIL %s\n",e.what());return 1; }
