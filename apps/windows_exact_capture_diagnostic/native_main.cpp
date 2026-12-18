#include "diagnostic_view.hpp"
#include "apps/desktop/win_mic_consent_check.hpp"
#include <windows.h>
#include <roapi.h>

namespace voxgleam_capture_diagnostic_app {
class NativeActions final : public Actions {
public:
    explicit NativeActions(bool sta):staReady_(sta),ports_(desktop::nativeConsentHostPorts()) {}
    bool available() const noexcept override {return staReady_;}
    bool foreground(void* window) const noexcept override {return identity(window).has_value();}
    bool refresh() noexcept override {
        if(!staReady_ || watch_ || trial_.hasOutstanding()) return false;
        watch_=inv::NativeWatch::start(inv::Action::explicitRefresh);
        return bool(watch_);
    }
    inv::Phase phase() const noexcept override {return watch_?watch_->phase():inv::Phase::revoked;}
    std::vector<inv::Row> rows() const override {return watch_?watch_->rows():std::vector<inv::Row>{};}
    bool select(const inv::Row& row,void* hwnd,Id visit,Id catalog,Id slot) noexcept override try {
        const auto before=identity(hwnd);
        if(!watch_ || !before || !visit || !catalog || !slot || trial_.hasOutstanding()) return false;
        auto exact=watch_->choose(row);
        const auto after=identity(hwnd);
        if(!exact || !after || !same(*before,*after) || !exact->live()) return false;
        // visit/catalog/slot are diagnostic revisions, not OS-issued rights.
        const diag::consent::Context scope{after->process,after->user,after->window,visit,catalog,slot,visit};
        selected_=after;
        trial_.present(diag::NativeTrial::Visit{scope,visit,std::move(*exact)});
        return true;
    } catch(...) {return false;}
    void leave(bool dropWatch) noexcept override {
        selected_.reset();
        auto old=dropWatch?std::move(watch_):nullptr;
        trial_.present(std::nullopt);
    }
    bool requestApp(void* hwnd) noexcept override try {
        if(!sameSelected(hwnd)) return false;
        const auto click=trial_.beginAppRequest(true);
        return click && sameSelected(hwnd) && trial_.submitAppRequest(*click,hwnd);
    } catch(...) {return false;}
    bool testSelected() noexcept override {
        if(!selected_) return false;
        const auto hwnd=reinterpret_cast<void*>(static_cast<std::uintptr_t>(selected_->window));
        return sameSelected(hwnd) && trial_.testSelectedOnExplicitAction(true);
    }
    bool pending() const noexcept override {return trial_.hasOutstanding();}
    bool canTest() const noexcept override {return trial_.canTestSelected();}
    std::optional<diag::Result> poll() noexcept override {return trial_.poll();}
private:
    std::optional<desktop::ConsentIdentity> identity(void* window) const noexcept try {
        if(!staReady_ || !window || !ports_.identity ||
           GetForegroundWindow()!=static_cast<HWND>(window)) return {};
        const auto ctx=ports_.identity(window);
        if(!ctx.process || !ctx.user || !ctx.window) return {};
        return ctx;
    } catch(...) {return {};}
    static bool same(const desktop::ConsentIdentity& a,const desktop::ConsentIdentity& b) noexcept {
        return a.process==b.process && a.user==b.user && a.window==b.window;
    }
    bool sameSelected(void* hwnd) const noexcept {
        const auto actual=identity(hwnd);
        return actual && selected_ && same(*actual,*selected_);
    }
    const bool staReady_;
    const desktop::ConsentHostPorts ports_;
    std::unique_ptr<inv::NativeWatch> watch_;
    diag::NativeTrial trial_;
    std::optional<desktop::ConsentIdentity> selected_;
};

class MainWindow final : public ju::DocumentWindow {
public:
    explicit MainWindow(bool sta)
        :DocumentWindow(tr("Windows exact microphone diagnostic (工程验证)"),ju::Colours::black,
                        ju::DocumentWindow::closeButton),
         view_(std::make_unique<Screen>(std::make_unique<NativeActions>(sta))) {
        setUsingNativeTitleBar(true);
        setContentNonOwned(view_.get(),false);
        centreWithSize(790,345);
        view_->readyToClose=[] {
            ju::MessageManager::callAsync([]{
                if(auto* app=ju::JUCEApplication::getInstance()) app->quit();
            });
        };
        setVisible(true);
    }
    ~MainWindow() override { clearContentComponent(); }
    void closeButtonPressed() override {view_->beginClose();}
    void activeWindowStatusChanged() override {
        ju::DocumentWindow::activeWindowStatusChanged();
        if(view_) view_->focusChanged();
    }
private:
    std::unique_ptr<Screen> view_;
};

class Application final : public ju::JUCEApplication {
public:
    const ju::String getApplicationName() override {return "VoxGleam Windows exact input diagnostic";}
    const ju::String getApplicationVersion() override {return "0.1";}
    bool moreThanOneInstanceAllowed() override {return false;}
    void anotherInstanceStarted(const ju::String&) override {}
    void initialise(const ju::String&) override {
        // Fail closed if the owner GUI thread cannot be a WinRT STA.
        sta_=SUCCEEDED(RoInitialize(RO_INIT_SINGLETHREADED));
        window_=std::make_unique<MainWindow>(sta_);
    }
    void systemRequestedQuit() override {
        if(window_) window_->closeButtonPressed();
        else quit();
    }
    void shutdown() override {
        window_.reset();
        if(sta_) RoUninitialize();
    }
private:
    bool sta_{};
    std::unique_ptr<MainWindow> window_;
};
}
START_JUCE_APPLICATION(voxgleam_capture_diagnostic_app::Application)
