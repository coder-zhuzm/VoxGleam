#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propidl.h>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace {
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
struct Entry { std::wstring endpoint; GUID group{}; bool physicalGroup{}; };

bool realGroup(GUID group) {
    // Refuse NULL and system/container sentinel values. Only an assigned PnP
    // container with its own GUID can be used to associate endpoints.
    return group.Data1 != 0 || group.Data2 != 0 || group.Data3 != 0;
}

HRESULT inventory(IMMDeviceEnumerator& enumerator, EDataFlow kind, std::vector<Entry>& out) {
    IMMDeviceCollection* itemsRaw{};
    const auto start = enumerator.EnumAudioEndpoints(kind, DEVICE_STATE_ACTIVE, &itemsRaw);
    Com<IMMDeviceCollection> items(itemsRaw);
    if (FAILED(start) || !items) return FAILED(start) ? start : E_UNEXPECTED;
    UINT count{};
    const auto size = items->GetCount(&count);
    if (FAILED(size)) return size;
    for (UINT i=0; i<count; ++i) {
        IMMDevice* raw{};
        const auto fetched = items->Item(i,&raw);
        Com<IMMDevice> device(raw);
        if (FAILED(fetched) || !device) return FAILED(fetched) ? fetched : E_UNEXPECTED;
        LPWSTR text{};
        const auto extracted = device->GetId(&text);
        std::unique_ptr<wchar_t,Free> id(text);
        if (FAILED(extracted) || !id || !*id) return FAILED(extracted) ? extracted : E_UNEXPECTED;
        Entry entry{id.get()};
        IPropertyStore* propertiesRaw{};
        const auto status = device->OpenPropertyStore(STGM_READ,&propertiesRaw);
        Com<IPropertyStore> properties(propertiesRaw);
        if (SUCCEEDED(status) && properties) {
            Prop prop;
            if (SUCCEEDED(properties->GetValue(PKEY_Device_ContainerId,&prop.value))) {
                if (prop.value.vt == VT_CLSID && prop.value.puuid) entry.group = *prop.value.puuid;
                else if (prop.value.vt == VT_LPWSTR && prop.value.pwszVal) {
                    GUID parsed{};
                    if (SUCCEEDED(CLSIDFromString(prop.value.pwszVal,&parsed))) entry.group = parsed;
                }
                entry.physicalGroup = realGroup(entry.group);
            }
        }
        out.push_back(std::move(entry));
    }
    return S_OK;
}
int fail(const char* phase, HRESULT error) {
    std::fprintf(stderr,"Windows rack inventory failed (%s, HRESULT 0x%08lX)\n", phase, static_cast<unsigned long>(error));
    return 1;
}
}

int main() {
    const Apartment apartment;
    if (FAILED(apartment.result)) return fail("COM",apartment.result);
    void* raw{};
    auto status = CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,__uuidof(IMMDeviceEnumerator),&raw);
    Com<IMMDeviceEnumerator> enumerator(static_cast<IMMDeviceEnumerator*>(raw));
    if (FAILED(status) || !enumerator) return fail("enumerator", FAILED(status) ? status : E_UNEXPECTED);
    std::vector<Entry> inputs, outputs;
    status = inventory(*enumerator,eCapture,inputs);
    if (FAILED(status)) return fail("capture enumeration",status);
    status = inventory(*enumerator,eRender,outputs);
    if (FAILED(status)) return fail("render enumeration",status);
    std::size_t pairs{};
    for (const auto& in : inputs) {
        if (!in.physicalGroup) continue;
        pairs += static_cast<std::size_t>(std::count_if(outputs.begin(),outputs.end(),[&](const Entry& out) {
            return out.physicalGroup && out.endpoint != in.endpoint && IsEqualGUID(in.group,out.group);
        }));
    }
    // Nothing identifying leaves this process. These are candidate pairs only,
    // not permission to open any device or use a default endpoint.
    std::printf("PASS native endpoint inventory: %zu capture, %zu playback, %zu same-container candidates; no audio stream opened\n",
                inputs.size(),outputs.size(),pairs);
}
