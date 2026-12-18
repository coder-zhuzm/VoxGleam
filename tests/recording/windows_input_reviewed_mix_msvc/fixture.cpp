// Native ABI fixture. No endpoint discovery, native activation, permission
// check or actual audio service. Every audio COM method is a stack fake.
#define NOMINMAX
#include "core/recording/windows_input_transport_windows.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace in=voxgleam::recording::windows_input_transport;
namespace act=in::act;
namespace raw=in::raw;
namespace wf=in::wf;
namespace {
constexpr in::ReviewedMixDescriptor exact{48000,2,3,32,8,37,41,43};
const std::array rows{act::InterfaceRow{L"synthetic-native-input",act::Source::exactActiveCaptureInterface}};
void need(bool ok,const char* why) {if (!ok) throw std::runtime_error(why);}
class FakeCapture final : public IAudioCaptureClient {
public:
    unsigned releases{};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID,void**) noexcept override {return E_FAIL;}
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {return 1;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {++releases; return 1;}
    HRESULT STDMETHODCALLTYPE GetBuffer(BYTE**,UINT32*,DWORD*,UINT64*,UINT64*) noexcept override {return E_FAIL;}
    HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32) noexcept override {return E_FAIL;}
    HRESULT STDMETHODCALLTYPE GetNextPacketSize(UINT32*) noexcept override {return E_FAIL;}
};
enum class Note { none, revoked, stopped, permission, unplugged };
class FakeClient final : public IAudioClient {
public:
    unsigned reads{},inits{},events{},services{},starts{},resets{},releases{},unexpected{};
    std::uint32_t firstMask{3},secondMask{3};
    WORD secondBits{32},secondAlign{8},submittedTag{};
    bool secondPlain{},usedSecond{},captureOnly{};
    HRESULT nextReadResult{S_OK},initializeResult{S_OK};
    Note duringSecond{};
    in::Control* control{};
    std::atomic<wf::Access>* access{};
    act::InterfaceDirectory* directory{};
    FakeCapture capture;
    const WAVEFORMATEX* lastRead{};
    HRESULT forbidden() noexcept {++unexpected; return E_UNEXPECTED;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID,void**) noexcept override {return forbidden();}
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {++unexpected; return 1;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {++releases; return 1;}
    HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE mode,DWORD flags,REFERENCE_TIME duration,
                      REFERENCE_TIME periodic,const WAVEFORMATEX* buffer,LPCGUID session) noexcept override {
        ++inits;
        usedSecond=reads==2 && buffer==lastRead;
        submittedTag=buffer?buffer->wFormatTag:0;
        captureOnly=mode==AUDCLNT_SHAREMODE_SHARED && flags==AUDCLNT_STREAMFLAGS_EVENTCALLBACK &&
                    !duration && !periodic && !session;
        return buffer && buffer==lastRead && captureOnly?initializeResult:E_UNEXPECTED;
    }
    HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32*) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE GetStreamLatency(REFERENCE_TIME*) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32*) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE IsFormatSupported(AUDCLNT_SHAREMODE,const WAVEFORMATEX*,WAVEFORMATEX**) noexcept override {
        return forbidden();
    }
    HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX** result) noexcept override {
        if (!result) return E_POINTER;
        const bool second=++reads>1;
        const bool plain=second && secondPlain;
        *result=nullptr;
        auto* f=static_cast<WAVEFORMATEXTENSIBLE*>(CoTaskMemAlloc(sizeof(WAVEFORMATEXTENSIBLE)));
        if (!f) return E_OUTOFMEMORY;
        const auto bits=second?secondBits:static_cast<WORD>(32);
        const auto align=second?secondAlign:static_cast<WORD>(8);
        *f={};
        f->Format=WAVEFORMATEX{static_cast<WORD>(plain?WAVE_FORMAT_IEEE_FLOAT:WAVE_FORMAT_EXTENSIBLE),
            2,48000,static_cast<DWORD>(48000u*align),align,bits,
            static_cast<WORD>(plain?0:sizeof(WAVEFORMATEXTENSIBLE)-sizeof(WAVEFORMATEX))};
        f->Samples.wValidBitsPerSample=bits;
        f->dwChannelMask=second?secondMask:firstMask;
        constexpr GUID fp32{WAVE_FORMAT_IEEE_FLOAT,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71}};
        f->SubFormat=fp32;
        lastRead=*result=&f->Format;
        if (second) {
            switch (duringSecond) {
                case Note::revoked: control->revoke(); break;
                case Note::stopped: control->stop(); break;
                case Note::permission: access->store(wf::Access::denied); break;
                case Note::unplugged: directory->revoke(); break;
                default: break;
            }
        }
        return second?nextReadResult:S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME*,REFERENCE_TIME*) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE Start() noexcept override {++starts; return E_UNEXPECTED;}
    HRESULT STDMETHODCALLTYPE Stop() noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE Reset() noexcept override {++resets; return S_OK;}
    HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE h) noexcept override {++events; return h?S_OK:E_POINTER;}
    HRESULT STDMETHODCALLTYPE GetService(REFIID iid,void** out) noexcept override {
        ++services;
        if (!out || !IsEqualIID(iid,__uuidof(IAudioCaptureClient))) return E_NOINTERFACE;
        *out=&capture;
        return S_OK;
    }
};
struct Case {
    FakeClient client;
    act::InterfaceDirectory directory{rows};
    in::Control control;
    std::atomic<wf::Access> access{wf::Access::allowed};
    std::unique_ptr<in::Port> port;
    Case() {
        auto target=directory.choose(1);
        need(target.has_value(),"fixture target");
        const in::AuthorizedIdentity authority{target->pathForActivation(),exact.authorizationGeneration,
            exact.catalog,exact.incarnation,true,true};
        client.control=&control;
        client.access=&access;
        client.directory=&directory;
        port=in::adoptAuthorizedClient(in::ExactClient(&client),*target,authority,access);
        need(port && !client.reads && !client.inits,"adopting exact object touched audio");
    }
    void inspect() {
        need(in::bindExpectedMix(*port,exact,control) && !in::verifiedMixSnapshot(*port) &&
             !client.reads,"binding queried the client or returned an uninspected snapshot");
        const auto view=port->inspect();
        const auto reviewed=in::reviewedMixAfterInspect(*port);
        need(view.sharedFloat32 && reviewed==exact && client.reads==1 && !client.inits,
             "inspect lost full normalized mix or initialized");
    }
    void close() {
        need(port->closeAndDrain()==raw::Drain::closedAndDrained &&
             !in::verifiedMixSnapshot(*port) && client.releases==1 && !client.unexpected &&
             !client.starts,"owner did not close fake capture or attempted unapproved audio");
    }
    void notOpened(in::Traffic reason) {
        need(port->prepare()==reason && !client.inits && !client.events && !client.services &&
             !in::verifiedMixSnapshot(*port),"bad descriptor/start crossed the native Initialize gate");
        close();
    }
};
}
int main() try {
    if (FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) return 1;
    struct Com {~Com(){CoUninitialize();}} com;
    {
        // Actual Driver/Transport, only a stack fake IAudioClient. The old
        // code reached GetMixFormat and Initialize despite lacking a
        // destination handle; make Initialize fail so baseline writes no WAV.
        Case c;
        c.client.initializeResult=E_ACCESSDENIED;
        auto target=c.directory.choose(1);
        need(target.has_value(),"destination fixture target");
        const auto destination=std::filesystem::canonical(std::filesystem::current_path())/
            ("vg-native-unpinned-"+std::to_string(GetCurrentProcessId()));
        need(in::detail::freshDestination(destination),"expected a fresh test destination");
        raw::Take writer;
        in::Transport transport(true);
        const auto result=transport.run({*target,{51,exact.incarnation,exact.catalog,48000,2,0},
            destination,exact.authorizationGeneration,true},c.control,*c.port,writer);
        need(!c.client.reads && !c.client.inits && !c.client.starts && !result.file &&
             !std::filesystem::exists(destination),"native Start reached Inspect without an anchored writer");
#ifndef VG_DESTINATION_BASELINE_PROOF
        need(result.status==in::Status::destinationUnverified,"native Start gave the wrong stop status");
#endif
        c.close();
        std::puts("PASS native path-only Start fails before Inspect, Initialize, Start or file write");
    }
    {
        Case c;
        c.inspect();
        c.client.secondPlain=true; // same normalized layout, distinctly different actual descriptor
        need(c.port->prepare()==in::Traffic::ready && c.client.reads==2 && c.client.inits==1 &&
             c.client.usedSecond && c.client.captureOnly && c.client.submittedTag==WAVE_FORMAT_IEEE_FLOAT,
             "Initialize did not consume the exact fresh compatible Windows buffer");
        const auto used=in::verifiedMixSnapshot(*c.port);
        need(used && used->descriptor==exact && used->checkpoint==in::MixCheckpoint::initialized &&
             !in::reviewedMixAfterInspect(*c.port),"prepared/inspected descriptor was confused");
        c.close();
        need(c.client.resets==1 && c.client.capture.releases==1,"fake acquired service was not retired");
    }
    {
        Case c;
        c.inspect();
        c.client.secondMask=0x30; // exactly the same rate, channel count, bits and block alignment
        c.notOpened(in::Traffic::faulty);
        need(c.client.reads==2,"mask-only change did not use the immediate verification");
    }
    {
        Case c;
        c.inspect();
        c.client.secondAlign=16;
        c.notOpened(in::Traffic::faulty);
    }
    {
        Case c;
        c.inspect();
        c.client.secondBits=16;
        c.notOpened(in::Traffic::faulty);
    }
    {
        Case c;
        c.client.firstMask=0x30;
        need(in::bindExpectedMix(*c.port,exact,c.control) && !c.port->inspect().sharedFloat32,
             "initial full-layout mismatch admitted");
        c.notOpened(in::Traffic::faulty);
    }
    for(const auto note:{Note::revoked,Note::stopped,Note::permission,Note::unplugged}) {
        Case c;
        c.inspect();
        c.client.duringSecond=note;
        c.notOpened(note==Note::unplugged?in::Traffic::deviceLost:in::Traffic::denied);
    }
    {
        Case c;
        c.inspect();
        c.client.nextReadResult=AUDCLNT_E_DEVICE_INVALIDATED;
        c.notOpened(in::Traffic::deviceLost);
    }
    {
        Case c;
        c.inspect();
        c.client.nextReadResult=S_FALSE; // even a returned buffer is not success
        c.notOpened(in::Traffic::faulty);
    }
    {
        Case c;
        c.inspect();
        c.client.initializeResult=AUDCLNT_E_DEVICE_INVALIDATED;
        need(c.port->prepare()==in::Traffic::deviceLost && c.client.inits==1 && c.client.usedSecond &&
             !c.client.events && !c.client.services && !in::verifiedMixSnapshot(*c.port),
             "Initialize failure wrongly treated a reviewed snapshot as an OS lock");
        c.close();
    }
    {
        Case c;
        auto stale=exact;
        ++stale.authorizationGeneration;
        need(!in::bindExpectedMix(*c.port,stale,c.control) && !c.port->inspect().sharedFloat32 &&
             !in::bindExpectedMix(*c.port,exact,c.control) && !c.client.reads,
             "rejected generation fell back to legacy or rebind");
        c.notOpened(in::Traffic::faulty);
    }
    {
        Case c;
        c.inspect();
        bool wrong=false;
        std::jthread other([&] {wrong=bool(in::verifiedMixSnapshot(*c.port)) ||
            in::bindExpectedMix(*c.port,exact,c.control) || c.port->inspect().sharedFloat32;});
        other.join();
        need(!wrong && c.client.reads==1,"wrong thread read or rebound the native client");
        c.control.revoke();
        c.notOpened(in::Traffic::denied);
    }
    {
        Case c; // unbound original native contract: only one GetMixFormat
        need(c.port->inspect().sharedFloat32 && c.port->prepare()==in::Traffic::ready &&
             c.client.reads==1 && c.client.inits==1 && !in::verifiedMixSnapshot(*c.port),
             "default legacy native transport changed");
        c.close();
    }
    std::puts("PASS exact Windows descriptor: same-client fresh Initialize bytes, full mask/Float32 alignment, revoked/stopped/denied/unplugged fail-closed, scoped snapshots, wrong thread, legacy unchanged; fake SDK only");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
