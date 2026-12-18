// Actual Workbench and its asynchronous workers, unpeered on Linux; inject
// native dialog answers, not the state transitions they drive.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/session.hpp"
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#include "apps/desktop/main.cpp"
#include <cstdio>
#include <stdexcept>

namespace desktop {
struct ProjectOpenFixture : private Timer {
    explicit ProjectOpenFixture(const File& dir, bool pathOnly)
        : root(dir),a(dir.getChildFile("a.vgproject")),b(dir.getChildFile("b.vgproject")),
          copy(dir.getChildFile("saved-copy.vgproject")),bad(dir.getChildFile("bad.vgproject")) {
        require(root.isDirectory()&&!a.exists()&&!b.exists()&&!copy.exists()&&!bad.exists(),"fresh fixture directory");
        const auto wav=root.getChildFile("fixture.wav");
        const auto info=api::inspectWav(nativePath(wav));
        project::Project first;
        first.dryPath="fixture.wav"; first.dryRevision=project::token(info.revision);
        first.range={0,info.totalFrames};
        project::save(a,first);
        second=first;
        second.range.startFrame=2400; second.range.frameCount-=2400; second.goal="clarity";
        project::save(b,second);
        write(bad,"x");
        fs::create_directory_symlink(nativePath(root),nativePath(root.getChildFile("alias")));
        const auto soundBytes=wav.getSize();
        require(first.range.frameCount>=48000 && soundBytes>48000,"one-second synthetic fixture");
        aliasOfA=root.getChildFile("alias/a.vgproject");
        work=std::make_unique<Workbench>();
        work->reviewForFixture=[this](auto answer) { respond=std::move(answer); ++reviews; };
        work->saveForFixture=[this](const auto& pending) {
            if (saveMode==0) work->finishSwitch(pending,tr("已取消切换。"));
            else require(work->saveProjectTo(saveMode==1?a:copy,pending),"requested save continuation was accepted");
        };
        if (pathOnly) {
            require(nativePath(root)!=fs::canonical(nativePath(root)),
                    "fixture must enter through a native system directory alias");
            work->openLocalFile(wav);
            step=16;
        } else {
            work->openLocalFile(a);
        }
        startTimer(5);
    }
    int status=1;
    bool done=false;
private:
    static void require(bool condition,const char* evidence) {
        if (!condition) throw std::runtime_error(evidence);
    }
    void checkProjectFolderAlias(const File& wav,project::Project sample) {
        const auto lab=nativePath(root);
        const auto base=lab/"physical"/"project";
        const auto alias=lab/"logical";
        fs::create_directories(base/"audio");
        fs::copy_file(nativePath(wav),base/"audio"/"dry.wav");
        fs::copy_file(nativePath(wav),base/"audio"/"room.wav");
        fs::create_directory_symlink(lab/"physical",alias);
        const auto manifest=asFile(base/"take.vgproject");
        const auto fromPicker=[&](const fs::path& tail) {
            return asFile(alias/"project"/tail);
        };
        sample.dryPath=project::relative(manifest,fromPicker("audio/dry.wav"));
        sample.roomPath=project::relative(manifest,fromPicker("audio/room.wav"));
        require(sample.dryPath=="audio/dry.wav" && sample.roomPath=="audio/room.wav",
                "directory alias above project must not leak into portable paths");
        sample.dryRevision=project::token(api::inspectWav(base/"audio"/"dry.wav").revision);
        sample.roomRevision=project::token(api::inspectWav(base/"audio"/"room.wav").revision);
        project::save(manifest,sample);
        const auto reopened=project::inspect(fromPicker("take.vgproject"),{});
        require(reopened.manifest.dryPath==sample.dryPath && reopened.manifest.roomPath==sample.roomPath &&
                fs::equivalent(nativePath(reopened.files.dry),base/"audio"/"dry.wav") &&
                fs::equivalent(nativePath(reopened.files.room),base/"audio"/"room.wav"),
                "reopened alias-based project must bind to its original sources");
        fs::create_symlink(nativePath(wav),base/"outside.wav");
        fs::create_directory_symlink(base/"audio",base/"linked-audio");
        fs::create_directory_symlink(base,base/"nested-root");
        const auto refused=[&](const File& f) {
            try { (void)project::relative(manifest,f); } catch (const project::Invalid&) { return true; }
            return false;
        };
        require(refused(fromPicker("outside.wav")) && refused(fromPicker("linked-audio/dry.wav")) &&
                refused(fromPicker("nested-root/audio/dry.wav")) && refused(wav),
                "aliases above project may not legalise in-project links or outside audio");
    }
    static void write(const File& file,const String& data) {
        std::ofstream f(nativePath(file),std::ios::binary|std::ios::trunc);
        f.exceptions(std::ios::badbit|std::ios::failbit);
        f.write(data.toRawUTF8(),static_cast<std::streamsize>(data.getNumBytesAsUTF8()));
        f.close();
    }
    void assertA() const {
        require(project::sameManifestPath(work->activeProject,project::normalizedManifestPath(a)) &&
                work->projectDirty() && work->start==7200 && work->goal.getSelectedId()==3 &&
                work->clipsReady.get()==preview && work->selected==1 && work->pendingSeek==4321 &&
                work->loop.getToggleState() && work->chosen && work->chosen->id=="warm" &&
                work->devices.getSelectedId()==0 && !work->output.opened(),
                "same/cancel/failed route preserves dirty edit, A/B lane, loop, cursor and disconnected output");
    }
    void reOpenB() {
        auto paths=StringArray{b.getFullPathName()};
        require(work->isInterestedInFileDrag(paths),"real desktop drop accepts project");
        work->filesDropped(paths,14,23);
    }
    void timerCallback() override {
        try {
            if (++ticks>2200) throw std::runtime_error("timeout waiting for asynchronous Workbench states");
            const auto idle=work && !work->interactionsLocked();
            switch (step) {
            case 0:
                if (!idle) return;
                require(!work->projectDirty() && work->start==0 && work->source.has_value() && !work->output.opened(),
                        "single-local-file entry uses project loader with no endpoint");
                work->clipsReady=std::make_unique<ClipSet>();
                preview=work->clipsReady.get();
                preview->count=2; preview->length=12000; preview->rate=48000.;
                work->start=7200;
                work->goal.setSelectedId(3,dontSendNotification);
                work->chosen=Workbench::Choice{1,"warm",{}};
                work->revealed=true; work->selected=1; work->pendingSeek=4321;
                work->loop.setToggleState(true,dontSendNotification);
                work->filesDropped({aliasOfA.getFullPathName()},0,0);
                break;
            case 1:
                if (!idle) return;
                require(reviews==0,"same project alias does not request discard");
                assertA();
                work->restoreProject(bad);
                break;
            case 2:
                if (!idle) return;
                assertA();
                require(reviews==0,"invalid manifest never requests switching");
                work->restoreProject(b);  // same handoff as file chooser
                break;
            case 3:
                if (reviews!=1) return;
                assertA();
                require(!work->isInterestedInFileDrag({a.getFullPathName()}),"modal switch blocks overlapping drag");
                stale=respond; respond(0);
                require(!work->projectSwitch,"explicit cancellation finishes owner");
                reOpenB();
                break;
            case 4:
                if (reviews!=2) return;
                stale(1);
                require(work->projectSwitch && work->projectSwitch->phase==Workbench::ProjectPhase::review,
                        "late discard from old review cannot switch newer review");
                respond(2); // save destination cancelled
                require(!work->projectSwitch,"save dialog cancellation leaves owner");
                assertA(); reOpenB();
                break;
            case 5:
                if (reviews!=3) return;
                saveMode=1; respond(2);
                break;
            case 6:
                if (!idle) return;
                assertA();
                require(project::read(a).range.startFrame==0 && !copy.exists(),"no overwrite; failed save never switches");
                reOpenB();
                break;
            case 7:
                if (reviews!=4) return;
                second.goal="warmth"; write(b,project::serialise(second));
                respond(1);
                break;
            case 8:
                if (!idle) return;
                assertA();
                require(work->status.getText().contains("changed while opening"),"changed destination after user decision was refused");
                reOpenB();
                break;
            case 9:
                if (reviews!=5) return;
                respond(1);
                require(work->worker.joinable(),"explicit switch started final worker");
                work->worker.join(); // result is already queued, but not received
                work->cancel.onClick();
                break;
            case 10:
                if (!idle) return;
                assertA();
                require(work->status.getText()==tr("已取消打开工程。"),"late cancellation wins over queued success");
                reOpenB();
                break;
            case 11:
                if (reviews!=6) return;
                saveMode=2; respond(2);
                break;
            case 12:
                if (!idle) return;
                require(project::sameManifestPath(work->activeProject,project::normalizedManifestPath(b)) &&
                        !work->projectDirty() && work->start==2400 && !work->clipsReady && !work->output.opened(),
                        "switch committed only after saving; no old A/B or endpoint restored on different project");
                require(project::read(copy).range.startFrame==7200 && project::read(copy).history=="warm" &&
                        project::read(a).range.startFrame==0,"copy stored old edits and preserved original");
                work->clipsReady=std::make_unique<ClipSet>(); work->clipsReady->count=2;
                work->restoreProject(a);
                break;
            case 13:
                if (reviews!=7) return;
                respond(2); // Save is not offered for clean project/preview-only; fail closed.
                require(work->start==2400 && work->clipsReady && !work->projectSwitch,
                        "clean project with current audition still requires confirmation");
                work->clipsReady.reset(); work->restoreProject(a);
                break;
            case 14:
                if (!idle) return;
                require(work->start==0 && reviews==7 && !work->projectDirty(),"clean different project opens without needless modal");
                work->goal.setSelectedId(3,dontSendNotification);
                reOpenB();
                break;
            case 15:
                if (reviews!=8) return;
                work.reset();
                respond(1); stale(1);
                std::puts("PASS: actual Workbench: local entry, aliased same project preserves A/B, invalid target, "
                          "guarded drag, cancel, old review, no-overwrite failure, changed target, queued cancellation, "
                          "save then switch, preview-only confirmation, clean switch and destroyed owner; output unopened");
                work=std::make_unique<Workbench>();
                require(nativePath(root)!=fs::canonical(nativePath(root)),
                        "fixture must enter through a native system directory alias");
                work->openLocalFile(root.getChildFile("fixture.wav"));
                break;
            case 16:
                if (!idle) return;
                require(work->source && work->dry==root.getChildFile("fixture.wav"),
                        "real offline entry retained the picker spelling");
                require(work->saveProjectTo(asFile(fs::canonical(nativePath(root))/"mac-save.vgproject")),
                        "macOS alias save request was not accepted");
                break;
            case 17: {
                if (!idle) return;
                const auto target=root.getChildFile("mac-save.vgproject");
                if (!target.existsAsFile())
                    throw std::runtime_error("macOS native alias save failed: "+work->status.getText().toStdString());
                require(!work->projectDirty() && project::read(target).dryPath=="fixture.wav" &&
                        !work->output.opened(),"desktop save wrote exact relative dry WAV without opening output");
                work=std::make_unique<Workbench>();
                work->openLocalFile(target);
                break;
            }
            case 18:
                if (!idle) return;
                require(!work->projectDirty() && work->source && !work->output.opened() &&
                        fs::equivalent(nativePath(work->dry),nativePath(root.getChildFile("fixture.wav"))),
                        "desktop reopened native alias save and bound the exact original WAV");
                checkProjectFolderAlias(root.getChildFile("fixture.wav"),project::read(a));
                std::puts("PASS: actual Workbench saved and reopened a source selected through macOS /tmp; "
                          "paired WAV paths portable; internal file/directory/root links and outside sources refused");
                status=0;
                done=true;
                stopTimer(); return;
            default: throw std::runtime_error("unexpected fixture step");
            }
            ++step;
        } catch (const std::exception& error) {
            std::fprintf(stderr,"FAIL project open step %u: %s\n",step,error.what());
            done=true;
            stopTimer();
        }
    }
    const File root,a,b,copy,bad;
    project::Project second;
    File aliasOfA;
    std::unique_ptr<Workbench> work;
    ClipSet* preview{};
    std::function<void(int)> respond,stale;
    unsigned step{},ticks{},reviews{},saveMode{};
};
}
int main(int argc,char** argv) try {
    if (argc!=2 && !(argc==3 && std::string_view(argv[2])=="--path-only")) return 2;
    juce::ScopedJuceInitialiser_GUI gui;
    desktop::ProjectOpenFixture fixture(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]),argc==3);
    // This is an unpeered JUCE fixture, not a standalone NSApplication.
    // On macOS the blocking runDispatchLoop sends -run to NSApp; it can
    // return without dispatching any callbacks in this test host.
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while (!fixture.done && std::chrono::steady_clock::now()<until)
        if (!juce::MessageManager::getInstance()->runDispatchLoopUntil(25)) break;
    if (!fixture.done) {
        std::fprintf(stderr,"FAIL proof host did not dispatch the Workbench to completion\n");
        return 3;
    }
    return fixture.status;
} catch (const std::exception& error) {
    std::fprintf(stderr,"FAIL fixture setup: %s\n",error.what());
    return 2;
}
