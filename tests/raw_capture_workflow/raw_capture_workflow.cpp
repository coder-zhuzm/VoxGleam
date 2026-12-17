#include "core/recording/raw_capture_workflow.hpp"
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>

namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace ui=rec::capture_workflow;
namespace fs=std::filesystem;

int main() try {
    const auto check=[](bool yes,const char* label){if(!yes) throw std::runtime_error(label);};
    struct Temp {
        fs::path path;
        ~Temp(){if(!path.empty()) {std::error_code error; fs::remove_all(path,error);}}
    } temp;
    auto unique=fs::canonical(fs::temp_directory_path())/("vg-raw-ui-"+std::to_string(std::random_device{}()));
    check(fs::create_directory(unique),"isolated directory");
    temp.path=std::move(unique);
    const auto parent=temp.path/fs::path(u8"录音 文件");
    check(fs::create_directory(parent),"chosen local directory");

    const raw::Choice mic{48,2,1,48000,1,0};
    const raw::Observation good{mic,true,true,true};
    const ui::Permission undetermined{1,ui::Access::notDetermined}, granted{2,ui::Access::granted};
    ui::Workflow defaultOff(ui::Platform::mac);
    defaultOff.appear();
    check(defaultOff.view().next==ui::Need::hidden &&
          !defaultOff.askPermission(defaultOff.view().version,true),"default is inert");

    ui::Workflow mac(ui::Platform::mac,true);
    mac.appear();
    check(!mac.observePermission(undetermined),"permission read is not capture");
    check(mac.view().permission==ui::PermissionAction::askSystem &&
          !mac.record(mac.view().version,true,good,granted),"no implicit access or start");
    const auto p=mac.askPermission(mac.view().version,true);
    const auto publishedBefore=std::distance(fs::directory_iterator(parent),fs::directory_iterator{});
    check(p && mac.view().permission==ui::PermissionAction::waiting &&
          !mac.askPermission(mac.view().version,true) && !mac.record(mac.view().version,true,good,granted),
          "no second prompt or native open while awaiting permission");
    check(mac.finishPermission(p,granted) && mac.view().next==ui::Need::input &&
          mac.view().stage==ui::Stage::idle && !mac.view().mayStart &&
          std::distance(fs::directory_iterator(parent),fs::directory_iterator{})==publishedBefore,
          "grant callback only updates permission");
    check(!mac.finishPermission(p,{3,ui::Access::granted}),"old popup not replayed");

    check(mac.chooseInput(mac.view().version,good) && mac.view().next==ui::Need::destination,
          "input independent from destination");
    const auto f=mac.chooseFolder(mac.view().version,true);
    check(f && !mac.record(mac.view().version,true,good,granted) &&
          mac.finishFolder(f,parent,true,true) && mac.view().folder==parent && mac.view().mayStart &&
          mac.view().stage==ui::Stage::idle,"chooser supplies exact local root, does not start");
    const auto confirm=mac.view().version;
    auto staleInput=good; ++staleInput.input.incarnation;
    check(!mac.record(confirm,false,good,granted) && !mac.record(confirm,true,staleInput,granted) &&
          !mac.record(confirm,true,good,{1,ui::Access::granted}) &&
          !mac.record(confirm,true,good,{3,ui::Access::unknown}),"requires a real gesture, fresh validated input and OS grant");
    const auto start=mac.record(confirm,true,good,granted);
    check(start && start->parent==parent && start->input==mic && !mac.started(start->intent+1) &&
          !mac.record(confirm,true,good,granted),"stale/duplicate start");

    // Fake platform side: no native handles or permission prompts. The
    // accepted Start enters the actual recorder and writes actual PCM24.
    raw::Take recorder;
    const auto lease=recorder.reserve(start->input,good,true);
    const auto dest=start->parent/"Take-example";
    check(lease && recorder.prepared(lease,good) && recorder.start(lease,dest,good) && mac.started(start->intent),
          "start raw writer");
    const std::array<float,4> input{.5f,-.5f,0.f,.5f};
    const std::array<rec::Samples,1> plane{input};
    check(recorder.feed(lease,{mic.input,mic.incarnation,200,plane,true,false})==raw::Feed::queued,
          "first callback");
    const auto stop=mac.stop(mac.view().version,true);
    check(stop==start->intent && recorder.stop(lease) &&
          recorder.feed(lease,{mic.input,mic.incarnation,204,plane,true,false})==raw::Feed::stopBoundary &&
          !mac.closed(stop,raw::Drain::unknown,{},dest) && mac.view().publishedRaw.empty(),
          "confirmed stop boundary does not mean published before drain");
    const auto finished=recorder.close(lease,raw::Drain::closedAndDrained);
    check(finished && mac.closed(stop,raw::Drain::closedAndDrained,*finished,dest) &&
          mac.view().publishedRaw==dest/"raw.wav" && fs::file_size(dest/"raw.wav")==56,
          "app receipt points to actual mono PCM24");
    std::ifstream wav(dest/"raw.wav",std::ios::binary);
    const std::vector<unsigned char> samples{std::istreambuf_iterator<char>(wav),{}};
    check(samples.at(22)==1 && samples.at(34)==24 && samples.at(46)==0x40 &&
          samples.at(49)==0xC0,"exact recorded dry samples");

    const auto active=mac.record(mac.view().version,true,good,{3,ui::Access::granted});
    check(active && mac.view().publishedRaw.empty() &&
          !mac.observePermission({2,ui::Access::denied}) && mac.started(active->intent),
          "new take hid old receipt; stale OS observation ignored");
    const auto revoked=mac.observePermission({4,ui::Access::denied});
    check(revoked && revoked->intent==active->intent && mac.view().stage==ui::Stage::aborting &&
          !mac.started(active->intent) &&
          !mac.record(mac.view().version,true,good,{5,ui::Access::granted}),"permission revoked during capture");
    check(mac.closed(active->intent,raw::Drain::closedAndDrained,*finished,parent/"stale-output") &&
          mac.view().publishedRaw.empty() && mac.view().stage==ui::Stage::failed,
          "late successful payload cannot override revocation");

    ui::Workflow portable(ui::Platform::mac,true);
    portable.appear();
    (void)portable.observePermission(undetermined);
    const auto permissionTicket=portable.askPermission(portable.view().version,true);
    const auto chooserTicket=portable.chooseFolder(portable.view().version,true);
    check(permissionTicket && chooserTicket && !portable.disappear(),"leave an idle view");
    portable.appear();
    check(!portable.finishPermission(permissionTicket,granted) &&
          !portable.finishFolder(chooserTicket,parent,true,true) &&
          portable.view().folder.empty(),"reject callbacks from previous view");

    ui::Workflow win(ui::Platform::windows,true);
    win.appear();
    (void)win.observePermission({7,ui::Access::unknown});
    check(win.view().next==ui::Need::permission && win.view().permission==ui::PermissionAction::showSystemSettings &&
          !win.askPermission(win.view().version,true) && !win.record(win.view().version,true,good,granted),
          "Windows unknown permission means settings only, no capture");
    check(win.chooseInput(win.view().version,good) &&
          win.finishFolder(win.chooseFolder(win.view().version,true),parent,true,true),
          "can choose input and folder without microphone access");
    check(!win.view().mayStart && !win.record(win.view().version,true,good,{7,ui::Access::unknown}),
          "Windows explicit choice or app checkbox not OS permission");
    (void)win.observePermission({8,ui::Access::granted});
    const auto gate=win.record(win.view().version,true,good,{8,ui::Access::granted});
    check(gate && win.forgetInput(mic).has_value() && !win.started(gate->intent),
          "unplug during opening never falls back to another source");
    std::cout<<"PASS workflow: opt-in default, separate grant / choose path / record, exact PCM24, stale callbacks, revoke, Windows Settings only when unknown\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
