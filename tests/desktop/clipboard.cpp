#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/session.hpp"
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#include "apps/desktop/main.cpp"
namespace desktop {
struct ProjectOpenFixture : private Timer {
    explicit ProjectOpenFixture(File root) : r(std::move(root)) {
        w.session=r; w.clipsReady=clips(r,{}); w.update();
        req(locator().isEnabled(),"explicit external locator available without device");
        req(w.clipsReady && w.clipsReady->count>=2 && w.clipsReady->count<=4 && !w.output.opened(),"real rendered clips, no hardware");
        SystemClipboard::copyTextToClipboard("first-owned-sentinel");
        startTimer(10);
    }
    int rc=1;
private:
    static void req(bool b,const char* message){if(!b) throw std::runtime_error(message);}
    static void pass(const char* message){std::cout<<"PASS "<<message<<std::endl;}
    unsigned children() const {
        unsigned count=0;
        for(const auto& e:fs::directory_iterator(nativePath(r))) if(e.path().filename().string().starts_with("Listen-")) ++count;
        return count;
    }
    auto& locator() {
#if JUCE_WINDOWS
        return w.copyListen;
#else
        return w.refresh;
#endif
    }
    void clickAndJoin(){
        locator().onClick(); req(w.listenPending&&w.busy&&w.worker.joinable(),"started worker");
        w.worker.join();
    }
    void timerCallback() override {
        try {
            req(++ticks<1000,"worker timed out");
            if(w.busy) return;
            switch(step) {
            case 0:
                clickAndJoin(); w.cancel.onClick(); break;
            case 1:
                cached=w.listenFolder;
                req(cached.isDirectory()&&children()==1&&cached.getParentDirectory()==r&&
                    SystemClipboard::getTextFromClipboard()=="first-owned-sentinel","late cancel leaves committed folder but no clipboard action");
                for(char n='A';n<'A'+w.clipsReady->count;++n) {
                    auto filename=String::charToString(static_cast<juce_wchar>(n))+".wav";
                    req(cached.getChildFile(filename).existsAsFile(),"all anonymous lanes copied");
                }
                req(cached.getNumberOfChildFiles(File::findFilesAndDirectories)==w.clipsReady->count &&
                    r.getChildFile("reveal.json").existsAsFile() && w.clipsReady && !w.revealed && !w.chosen,
                    "only anonymous WAVs, original reveal retained, no vote");
                pass("worker completed before cancel: no late clipboard, directory retained");
                locator().onClick(); break;
            case 2:
                req(SystemClipboard::getTextFromClipboard()==cached.getFullPathName() &&
                    w.listenFolder==cached && children()==1,"cache reuses exact anonymous child");
                pass("explicit repeat reuses one exact cache");
                SystemClipboard::copyTextToClipboard("rack-owned-sentinel");
                clickAndJoin(); w.applyRackVisibility(true); w.applyRackVisibility(false); break;
            case 3:
                req(SystemClipboard::getTextFromClipboard()=="rack-owned-sentinel" &&
                    w.listenFolder==cached && children()==1 && !w.rackVisible,"rack roundtrip blocks queued clipboard");
                pass("rack roundtrip suppresses stale result");
                req(cached.getChildFile("reveal.json").replaceWithText("synthetic extra"),"induce unexpected cache metadata");
                locator().onClick(); break;
            case 4:
                req(SystemClipboard::getTextFromClipboard()=="rack-owned-sentinel" && children()==1 &&
                    cached.getChildFile("reveal.json").existsAsFile() && w.clipsReady && !w.chosen,
                    "cache refuses extra metadata and never overwrites/deletes");
                pass("cache tampering fails closed");
                w.invalidate();
                req(w.listenFolder==File() && cached.isDirectory() && !w.clipsReady &&
                    SystemClipboard::getTextFromClipboard()=="rack-owned-sentinel","invalidation clears handle only");
                w.update();
                req(!locator().isEnabled(),"locator disabled after invalidation");
                locator().onClick();
                req(!w.listenPending&&children()==1,"invalidated path no-op");
                pass("generation invalidation clears cache but retains local files");
                stopTimer(); rc=0; MessageManager::getInstance()->stopDispatchLoop(); return;
            }
            ++step;
        } catch(const std::exception& e) {
            std::cerr<<"FAIL step "<<step<<": "<<e.what()<<std::endl;
            stopTimer(); MessageManager::getInstance()->stopDispatchLoop();
        }
    }
    File r,cached;
    Workbench w;
    int ticks=0,step=0;
};
}
int main(int argc,char** argv) try {
    if(argc!=2) return 2;
    juce::ScopedJuceInitialiser_GUI init;
    desktop::ProjectOpenFixture fixture{juce::File(juce::String::fromUTF8(argv[1]))};
    juce::MessageManager::getInstance()->runDispatchLoop();
    return fixture.rc;
} catch(const std::exception& e) {
    std::cerr << "FAIL setup: " << e.what() << std::endl;
    return 1;
}
