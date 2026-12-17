#include "wasapi_catalog.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propidl.h>

namespace {
using namespace voxgleam::rack;
namespace ws=wasapi;

struct Release { template<class T> void operator()(T* x) const noexcept { if (x) x->Release(); } };
template<class T> using Com = std::unique_ptr<T, Release>;
struct Free { void operator()(wchar_t* s) const noexcept { CoTaskMemFree(s); } };
struct Apartment {
    HRESULT result{CoInitializeEx(nullptr, COINIT_MULTITHREADED)};
    ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};
struct Prop {
    PROPVARIANT value{};
    ~Prop() { PropVariantClear(&value); }
};

// Windows SDK mmdeviceapi.h, PKEY_AudioEndpoint_StableId. A local constant lets
// older build SDKs query the optional property without any runtime dependency
// on a newer import library; an older OS simply may not supply this key.
constexpr PROPERTYKEY stableKey{{0x1da5d803,0xd492,0x4edd,{0x8c,0x23,0xe0,0xc0,0xff,0xee,0x7f,0x0e}},12};

std::wstring boundedText(const wchar_t* str,std::size_t limit) {
    if(!str) return {};
    std::size_t length=0;
    while(length<=limit && str[length]) ++length;
    return length<=limit?std::wstring(str,length):std::wstring{};
}
ws::ContainerId nativeContainer(GUID g) {
    ws::ContainerId id{g.Data1,g.Data2,g.Data3,{}};
    std::copy_n(g.Data4,id.tail.size(),id.tail.begin());
    return id;
}
ws::EndpointKind readKind(IPropertyStore& props) {
    Prop value;
    if (FAILED(props.GetValue(PKEY_AudioEndpoint_FormFactor,&value.value)) || value.value.vt!=VT_UI4)
        return ws::EndpointKind::unknown;
    switch (value.value.ulVal) {
        case Microphone: return ws::EndpointKind::microphone;
        case Speakers: return ws::EndpointKind::speakers;
        case Headphones: return ws::EndpointKind::headphones;
        case Headset: return ws::EndpointKind::headset;
        case DigitalAudioDisplayDevice: case SPDIF: case UnknownDigitalPassthrough:
            return ws::EndpointKind::digital;
        case LineLevel: return ws::EndpointKind::line;
        default: return ws::EndpointKind::unknown;
    }
}
void readProperties(IPropertyStore& props,ws::RegistryEndpoint& entry) {
    entry.kind=readKind(props);
    Prop group;
    if(SUCCEEDED(props.GetValue(PKEY_Device_ContainerId,&group.value))) {
        if(group.value.vt==VT_CLSID && group.value.puuid)
            entry.container=nativeContainer(*group.value.puuid);
        else if(group.value.vt==VT_LPWSTR && group.value.pwszVal) {
            const auto raw=boundedText(group.value.pwszVal,40);
            GUID guid{};
            if(raw.size()==38 && raw.front()==L'{' && raw.back()==L'}' && SUCCEEDED(CLSIDFromString(raw.c_str(),&guid))) entry.container=nativeContainer(guid);
        }
    }
    Prop name;
    if(SUCCEEDED(props.GetValue(PKEY_Device_FriendlyName,&name.value)) && name.value.vt==VT_LPWSTR)
        entry.friendlyName=boundedText(name.value.pwszVal,1024);
    Prop stable;
    if(SUCCEEDED(props.GetValue(stableKey,&stable.value))) {
        if(stable.value.vt==VT_LPWSTR) {
            entry.stableId=boundedText(stable.value.pwszVal,ws::EndpointCatalog::maxIdentityLength);
            entry.malformedStableId=entry.stableId.empty();
        } else if(stable.value.vt!=VT_EMPTY) entry.malformedStableId=true;
    }
}

HRESULT inventory(IMMDeviceEnumerator& enumerator,EDataFlow kind,std::vector<ws::RegistryEndpoint>& out,
                  std::stop_token stop) {
    IMMDeviceCollection* itemsRaw{};
    const auto start=enumerator.EnumAudioEndpoints(kind,DEVICE_STATE_ACTIVE,&itemsRaw);
    Com<IMMDeviceCollection> items(itemsRaw);
    if(FAILED(start)||!items) return FAILED(start)?start:E_UNEXPECTED;
    UINT count{};
    const auto size=items->GetCount(&count);
    if(FAILED(size)) return size;
    if(count>ws::EndpointCatalog::maxRecords/2) return E_UNEXPECTED;
    for(UINT i=0;i<count;++i) {
        if(stop.stop_requested()) return E_ABORT;
        IMMDevice* raw{};
        const auto fetched=items->Item(i,&raw);
        Com<IMMDevice> device(raw);
        if(FAILED(fetched)||!device) return FAILED(fetched)?fetched:E_UNEXPECTED;
        ws::RegistryEndpoint entry;
        entry.flow=kind==eCapture?ws::Flow::capture:ws::Flow::playback;
        DWORD state{};
        if(FAILED(device->GetState(&state)) || state!=DEVICE_STATE_ACTIVE) continue;
        entry.active=true;
        LPWSTR text{};
        const auto status=device->GetId(&text);
        std::unique_ptr<wchar_t,Free> id(text);
        if(FAILED(status)) return status;
        entry.currentId=boundedText(id.get(),ws::EndpointCatalog::maxIdentityLength);
        if(entry.currentId.empty()) return E_UNEXPECTED;
        void* roleRaw{};
        const auto queried=device->QueryInterface(__uuidof(IMMEndpoint),&roleRaw);
        Com<IMMEndpoint> endpoint(static_cast<IMMEndpoint*>(roleRaw));
        EDataFlow flow{};
        if(FAILED(queried)||!endpoint||FAILED(endpoint->GetDataFlow(&flow))||flow!=kind)
            return FAILED(queried)?queried:E_UNEXPECTED;
        IPropertyStore* storeRaw{};
        const auto exposed=device->OpenPropertyStore(STGM_READ,&storeRaw);
        Com<IPropertyStore> store(storeRaw);
        if(SUCCEEDED(exposed)&&store) readProperties(*store,entry);
        if(FAILED(device->GetState(&state)) || state!=DEVICE_STATE_ACTIVE) continue;
        out.push_back(std::move(entry));
    }
    return S_OK;
}
}

namespace voxgleam::rack::wasapi {
CatalogRead readEndpointCatalog(CatalogSession::Lease session,std::stop_token stop) noexcept {
    constexpr auto failure=[](const char* phase,HRESULT error) {
        return CatalogRead{{InventoryStatus::failed,0,0,0,phase,static_cast<std::uint32_t>(error)},{}};
    };
    try {
        if(stop.stop_requested()) return {{InventoryStatus::cancelled},{}};
        const Apartment apartment;
        if(FAILED(apartment.result)) return failure("COM",apartment.result);
        void* raw{};
        auto status=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,
                                     __uuidof(IMMDeviceEnumerator),&raw);
        Com<IMMDeviceEnumerator> enumerator(static_cast<IMMDeviceEnumerator*>(raw));
        if(FAILED(status)||!enumerator) return failure("enumerator",FAILED(status)?status:E_UNEXPECTED);
        std::vector<RegistryEndpoint> rows;
        status=inventory(*enumerator,eCapture,rows,stop);
        if(status==E_ABORT) return {{InventoryStatus::cancelled},{}};
        if(FAILED(status)) return failure("capture enumeration",status);
        status=inventory(*enumerator,eRender,rows,stop);
        if(status==E_ABORT) return {{InventoryStatus::cancelled},{}};
        if(FAILED(status)) return failure("render enumeration",status);
        auto catalog=EndpointCatalog::fromRegistry(rows,std::move(session));
        if(stop.stop_requested()) return {{InventoryStatus::cancelled},{}};
        const auto counts=catalog.counts();
        return {{InventoryStatus::ok,counts.capture,counts.playback,counts.sameContainerPairs},std::move(catalog)};
    } catch(...) {
        return failure("inventory",E_FAIL);
    }
}
std::optional<MetadataBinding> revalidateSelection(const PairChoice& choice,CatalogSession::Lease session,
                                                  std::stop_token stop) noexcept {
    try {
        auto snapshot=readEndpointCatalog(std::move(session),stop);
        if(snapshot.inventory.status!=InventoryStatus::ok || stop.stop_requested()) return {};
        return snapshot.catalog.validateMetadataOnly(choice);
    } catch(...) {
        return {};
    }
}
}
namespace voxgleam::rack {
Inventory readEndpointInventory(std::stop_token stop) noexcept {
    return wasapi::readEndpointCatalog({},stop).inventory;
}
}
