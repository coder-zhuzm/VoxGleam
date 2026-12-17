#include "apps/desktop/raw_capture_host.hpp"
#include "core/recording/mac_capture_bridge.hpp"
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

namespace view=desktop::raw_capture_panel;
namespace mac=voxgleam::recording::mac_capture;
namespace controls=desktop::raw_capture_host;
namespace fs=std::filesystem;
namespace cw=mac::ui;
using view::Action;

namespace {
void check(bool yes,const char* why) {if(!yes) throw std::runtime_error(why);}
using Host=controls::Host<mac::Bridge>;
struct Mock final : mac::Backend {
    using Selected=voxgleam::recording::mac_raw::Selected;
    mac::endpoints::Snapshot inputs{true,{
        {"builtin",100,"Built-in Mic",{2},{},mac::endpoints::Transport::builtIn,48000},
        {"headphones",101,"Headphone Mic",{1},{},mac::endpoints::Transport::usb,48000}}};
    cw::Access granted{cw::Access::notDetermined};
    std::weak_ptr<mac::Prompt> permissionReply;
    unsigned starts{}, reveals{}, aborts{}, stops{}, enumerations{};
    bool active{},holdDrain{};
    fs::path planned;
    Selected picked;

    cw::Access access() noexcept override {return granted;}
    bool request(std::weak_ptr<mac::Prompt> w) noexcept override {
        ++reveals; permissionReply=std::move(w); return true;
    }
    mac::endpoints::Snapshot readInputs() noexcept override {++enumerations;return inputs;}
    bool supported(const Selected& s) noexcept override {return s.input.channels>0;}
    // Records the request only. Doesn't create a recorder or perform I/O.
    Open open(cw::Id,const Selected& s,const fs::path& p) noexcept override {
        active=true; ++starts; planned=p; picked=s; return Open::entered;
    }
    bool stop() noexcept override {++stops; return active;}
    void abort() noexcept override {++aborts; if(!holdDrain) active=false;}
    void service() noexcept override {}
    bool drained() const noexcept override {return !active;}
    std::optional<Result> result() noexcept override {return {};}
};
struct TestLease final : mac::Bridge::TransportLease {
    bool ok{};
    bool current() const noexcept override {return ok;}
};
struct Presenter {
    Host::Services::FolderComplete folder;
    Host::Services::InputComplete input;
    std::vector<mac::InputRow> rows;
    std::shared_ptr<TestLease> lease;
    std::function<void()> onAcquire;
    unsigned settings{},inputSheets{},folderSheets{},acquisitions{};

    Host::Services services() {
        return {
          [this](auto shown,auto complete) {
              ++inputSheets; rows=std::move(shown); input=std::move(complete);
          },
          [this](auto complete) {++folderSheets; folder=std::move(complete);},
          [this]{++settings;},
          [this]() -> mac::Bridge::Lease {++acquisitions;if(onAcquire) onAcquire();return lease;}
        };
    }
    Host::Input row(unsigned index=0,unsigned channel=0) const {
        const auto& r=rows.at(index);
        return {r.catalog,r.object,channel};
    }
};
}
int main() try {
    // JUCE message thread only. No window, system authorization or local chooser.
    juce::ScopedJuceInitialiser_GUI init;
    Presenter present;
    auto fake=std::make_unique<Mock>();
    auto& native=*fake;
    auto bridge=std::make_shared<mac::Bridge>(std::move(fake));
    auto host=Host::create(bridge,present.services());
    const auto press=[&](Action a) {host->request(a,host->snapshot().state.version);};
    host->mount();
    check(!native.starts && !native.reveals && !native.enumerations,"inert mount");
    press(Action::start);
    check(!present.acquisitions,"unready action called transport");
    press(Action::authorize);
    auto oldPrompt=native.permissionReply.lock();
    check(oldPrompt && native.reveals==1 && !native.starts,"only explicit permission command");
    oldPrompt->finish();
    host->tick();
    check(!native.starts && host->snapshot().state.access==cw::Access::notDetermined,
          "OS completion without grant treated as ready");

    press(Action::chooseInput);
    const auto obsolete=present.input;
    const auto stale=present.row();
    native.granted=cw::Access::granted;
    host->tick();
    obsolete(stale); // permission changed view while chooser was open
    check(!host->snapshot().state.input.input && !native.starts,"stale selection");
    press(Action::chooseInput);
    obsolete(stale);
    check(!host->snapshot().state.input.input,"old picker superseded new chooser");
    auto invalid=present.row();++invalid.catalog;
    present.input(invalid);
    check(!host->snapshot().state.input.input && !native.starts,"not an offered row");
    press(Action::chooseInput);
    native.inputs.rows.front().uid="changed-same-object";
    present.input(present.row());
    check(!host->snapshot().state.input.input && !native.starts,"bridge did not recheck UID");
    press(Action::chooseInput);
    present.input(present.row(0,1));
    check(host->snapshot().state.input.monoChannel==1 &&
          host->snapshot().inputName=="Built-in Mic" && !native.starts,"exact selected channel");

    press(Action::chooseFolder);
    const auto staleFolder=present.folder;
    native.granted=cw::Access::denied;
    host->tick();
    staleFolder({fs::path(u8"old/path"),true,true});
    check(host->snapshot().state.folder.empty() && host->snapshot().state.mayChooseFolder &&
          !native.starts,"stale result failed to close the picker");
    press(Action::settings);
    check(present.settings==1 && !native.starts,"settings was not recording");
    native.granted=cw::Access::granted;
    host->tick();
    press(Action::chooseFolder);
    bool sentOnWorker=false;
    std::thread other([&] {present.folder({fs::path(u8"wrong-thread"),true,true});sentOnWorker=true;});
    other.join();
    check(sentOnWorker && !host->snapshot().state.mayChooseFolder,"off-thread completion reached owner");
    present.folder({fs::path(u8"relative/unsafe"),true,true});
    check(host->snapshot().state.folder.empty(),"relative directory accepted");
    // Test infrastructure, not a picker or UI port. No directory is read or
    // created by Host. The fake explicit chooser later supplies this sandbox.
    struct Temp {
        fs::path path;
        ~Temp(){if(!path.empty()) {std::error_code e;fs::remove_all(path,e);}}
    } temp;
    auto d=fs::canonical(fs::temp_directory_path())/("vg-test-host-"+std::to_string(std::random_device{}()));
    check(fs::create_directory(d),"isolated fixture directory");
    temp.path=std::move(d);
    press(Action::chooseFolder);
    present.folder({temp.path,true,false});
    check(host->snapshot().state.folder.empty(),"local identity missing");
    press(Action::chooseFolder);
    present.folder({temp.path,true,true});
    check(host->snapshot().state.folder==temp.path && host->snapshot().state.mayStart && !native.starts,
          "directory chooser implicitly started");
    const auto latest=host->snapshot().state.version;
    host->request(Action::start,latest-1);
    check(!native.starts && !present.acquisitions,"stale gesture opened");
    press(Action::start); // bridge authority does not exist
    check(!native.starts && present.acquisitions==1,"no lease must not open");
    present.lease=std::make_shared<TestLease>();
    press(Action::start); // known revoked lease
    check(!native.starts && present.acquisitions==2,"revoked lease allowed");
    present.lease->ok=true;
    present.onAcquire=[&]{native.granted=cw::Access::denied;host->tick();};
    press(Action::start);
    check(!native.starts && present.acquisitions==3,"permission changed while obtaining ownership");
    present.onAcquire={};
    native.granted=cw::Access::granted;
    host->tick();
    check(!native.starts,"permission restoration automatically started");
    press(Action::start);
    check(native.starts==1 && native.picked.input.monoChannel==1 &&
          native.planned.parent_path()==temp.path && !fs::exists(native.planned) &&
          host->snapshot().state.stage==cw::Stage::recording,"one requested capture action on fake");
    native.holdDrain=true;
    host->unmount();
    check(!host->mayRelease() && host->snapshot().state.publishedRaw.empty() &&
          host->snapshot().state.next==cw::Need::hidden && native.aborts,"unmount released unknown transport");
    host->mount();
    check(host->snapshot().state.next==cw::Need::hidden && native.starts==1,"remount while unconfirmed drain");
    native.holdDrain=false;
    host->tick();
    check(host->mayRelease(),"drained host could not release");
    oldPrompt->finish();
    host->mount();
    host->tick();
    check(!host->snapshot().state.mayStart && native.starts==1,"old grant restored selection or take");

    press(Action::chooseFolder);
    const auto dead=present.folder;
    const std::weak_ptr<Host> weak=host;
    host.reset();
    dead({temp.path,true,true});
    check(weak.expired() && bridge->view().folder.empty() && native.starts==1,"callback outlived host");
    std::cout<<"PASS JUCE host + exact Mac bridge: no implicit commands, stale pickers and revision, truthful permission and lease, "
                "weak callback expiry, confirmed close and no live device\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n'; return 1;
}
