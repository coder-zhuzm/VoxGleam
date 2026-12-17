#include "core/recording/windows_capture_selector.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.devices.enumeration.h>
#include <windows.media.devices.h>
#include <chrono>
#include <thread>

namespace voxgleam::recording::windows_capture_selector {
namespace {
namespace de=ABI::Windows::Devices::Enumeration;
namespace md=ABI::Windows::Media::Devices;
namespace wf=ABI::Windows::Foundation;
using Async=wf::IAsyncOperation<de::DeviceInformationCollection*>;
using Rows=wf::Collections::IVectorView<de::DeviceInformation*>;
struct Release {void operator()(IUnknown* value) const noexcept {if (value) value->Release();}};
template<class T> using Com=std::unique_ptr<T,Release>;
struct Runtime {
    const HRESULT status=RoInitialize(RO_INIT_MULTITHREADED);
    ~Runtime(){if (SUCCEEDED(status)) RoUninitialize();}
};
struct Text {
    HSTRING value{};
    ~Text(){WindowsDeleteString(value);}
    [[nodiscard]] std::wstring_view read() const noexcept {
        UINT32 units{};
        const auto raw=WindowsGetStringRawBuffer(value,&units);
        return raw?std::wstring_view(raw,units):std::wstring_view{};
    }
};
struct TerminalOp {
    IAsyncInfo& info;
    bool completed{};
    ~TerminalOp(){if (completed) (void)info.Close(); else (void)info.Cancel();}
};
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;

[[nodiscard]] Read failed(HRESULT what) {
    Status kind=Status::failed;
    if (what==E_ACCESSDENIED) kind=Status::denied;
    else if (what==REGDB_E_CLASSNOTREG || what==E_NOINTERFACE || what==E_NOTIMPL ||
             what==HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE))
        kind=Status::unsupported;
    else if (what==E_ABORT || what==HRESULT_FROM_WIN32(ERROR_CANCELLED)) kind=Status::cancelled;
    return {kind,{},static_cast<std::uint32_t>(what)};
}
template<class T,std::size_t N>
[[nodiscard]] HRESULT factory(const wchar_t (&name)[N],Com<T>& value) noexcept {
    Text type;
    auto result=WindowsCreateString(name,static_cast<UINT32>(N-1),&type.value);
    if (FAILED(result)) return result;
    void* raw{};
    result=RoGetActivationFactory(type.value,__uuidof(T),&raw);
    value.reset(static_cast<T*>(raw));
    return SUCCEEDED(result) && !value?E_UNEXPECTED:result;
}
}

Read readNativeAfterRefresh(const Refresh& refresh,std::stop_token stop) noexcept {
    const auto cancelled=[&] {return stop.stop_requested() || !refresh.active();};
    if (cancelled() || !refresh.claim()) return {Status::cancelled,{},{}};
    try {
        const Runtime runtime;
        if (FAILED(runtime.status)) return failed(runtime.status);
        Com<md::IMediaDeviceStatics> media;
        auto hr=factory(L"Windows.Media.Devices.MediaDevice",media);
        if (FAILED(hr)) return failed(hr);
        Text selector;
        hr=media->GetAudioCaptureSelector(&selector.value);
        if (FAILED(hr)) return failed(hr);
        if (selector.read().empty() || selector.read().size()>maxIdUnits) return failed(E_UNEXPECTED);
        if (cancelled()) return {Status::cancelled,{},{}};
        Com<de::IDeviceInformationStatics> devices;
        hr=factory(L"Windows.Devices.Enumeration.DeviceInformation",devices);
        if (FAILED(hr)) return failed(hr);

        // This AQS overload defaults to DeviceInterface: its Id is the
        // documented exact activation path, not the MMDevice endpoint ID.
        Async* rawOp{};
        hr=devices->FindAllAsyncAqsFilter(selector.value,&rawOp);
        const Com<Async> operation(rawOp);
        if (FAILED(hr) || !operation) return failed(FAILED(hr)?hr:E_UNEXPECTED);
        void* rawInfo{};
        hr=operation->QueryInterface(__uuidof(IAsyncInfo),&rawInfo);
        const Com<IAsyncInfo> info(static_cast<IAsyncInfo*>(rawInfo));
        if (FAILED(hr) || !info) return failed(FAILED(hr)?hr:E_UNEXPECTED);
        TerminalOp async{*info};

        const auto deadline=Clock::now()+5s;
        for (;;) {
            if (cancelled()) return {Status::cancelled,{},{}};
            AsyncStatus status{};
            hr=info->get_Status(&status);
            if (FAILED(hr)) return failed(hr);
            if (status==AsyncStatus::Completed) { async.completed=true; break; }
            if (status==AsyncStatus::Canceled) {async.completed=true; return {Status::cancelled,{},{}};}
            if (status==AsyncStatus::Error) {
                async.completed=true;
                HRESULT reason{};
                hr=info->get_ErrorCode(&reason);
                return failed(FAILED(hr)?hr:FAILED(reason)?reason:E_FAIL);
            }
            if (status!=AsyncStatus::Started) return failed(E_UNEXPECTED);
            if (Clock::now()>=deadline) return {Status::timedOut,{},{}};
            std::this_thread::sleep_for(20ms);
        }
        Rows* rawRows{};
        hr=operation->GetResults(&rawRows);
        const Com<Rows> rows(rawRows);
        if (FAILED(hr) || !rows) return failed(FAILED(hr)?hr:E_UNEXPECTED);
        UINT32 count{};
        hr=rows->get_Size(&count);
        if (FAILED(hr) || count>maxCaptureInterfaces) return failed(FAILED(hr)?hr:E_UNEXPECTED);

        Read result{Status::listed,{},{}};
        result.rows.reserve(count);
        for (UINT32 index=0;index<count;++index) {
            if (cancelled()) return {Status::cancelled,{},{}};
            de::IDeviceInformation* rawItem{};
            hr=rows->GetAt(index,&rawItem);
            const Com<de::IDeviceInformation> item(rawItem);
            if (FAILED(hr) || !item) return failed(FAILED(hr)?hr:E_UNEXPECTED);
            Text id;
            hr=item->get_Id(&id.value);
            if (FAILED(hr)) return failed(hr);
            const auto path=id.read();
            if (path.empty() || path.size()>maxIdUnits) return failed(E_UNEXPECTED);
            boolean enabled{};
            hr=item->get_IsEnabled(&enabled);
            if (FAILED(hr)) return failed(hr);
            Text name;
            if (enabled) (void)item->get_Name(&name.value);
            const auto friendly=name.read();
            const auto label=friendly.find(path)==std::wstring_view::npos?friendly.substr(0,96):std::wstring_view{};
            result.rows.push_back({std::wstring(path),std::wstring(label),enabled!=0,true});
        }
        if (cancelled()) return {Status::cancelled,{},{}};
        return result;
    } catch(...) {return failed(E_FAIL);}
}
}
#endif
