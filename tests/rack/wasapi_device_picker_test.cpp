// Platform-data fixture. No native enumerator, actual endpoint, system
// permission prompt or audio stream is linked or invoked.
#include "core/rack/wasapi_device_picker.hpp"
#include <iostream>
#include <stdexcept>

using namespace voxgleam::rack;
using namespace voxgleam::rack::wasapi;
namespace {
constexpr auto ok=Inventory{InventoryStatus::ok};
constexpr ContainerId internal{1,2,3,{4}},headset{5,6,7,{8}},speakers{9,10,11,{12}},usb{13,14,15,{16}};
RegistryEndpoint endpoint(Flow flow,const wchar_t* id,const wchar_t* label,EndpointKind kind,ContainerId container) {
    return {flow,true,id,{},label,container,false,kind};
}
void check(bool b,const char* why) { if(!b) throw std::runtime_error(why); }
std::size_t row(const DevicePicker& picker,Flow flow,std::wstring_view name) {
    std::size_t ordinal=0;
    for (const auto& ep:picker.rows()) {
        ++ordinal;
        if (ep.flow()==flow && ep.label().starts_with(name)) return ordinal;
    }
    throw std::runtime_error("synthetic choice missing");
}
}

int main() try {
    using State=DevicePicker::State;
    using Access=DevicePicker::MicrophoneAccess;
    const auto array=endpoint(Flow::capture,L"{fixture-array}",L"Microphone Array",EndpointKind::microphone,internal);
    const auto mic=endpoint(Flow::capture,L"{fixture-headset-in}",L"Bluetooth Headset Microphone",EndpointKind::headset,headset);
    const auto phone=endpoint(Flow::playback,L"{fixture-headset-out}",L"Headphones",EndpointKind::headphones,headset);
    const auto out=endpoint(Flow::playback,L"{fixture-speakers}",L"Speakers",EndpointKind::speakers,internal);
    const auto external=endpoint(Flow::playback,L"{fixture-output}",L"External Speakers",EndpointKind::speakers,speakers);
    const auto usbIn=endpoint(Flow::capture,L"{fixture-usb-in}",L"USB Interface",EndpointKind::line,usb);
    const auto usbOut=endpoint(Flow::playback,L"{fixture-usb-out}",L"USB Interface",EndpointKind::line,usb);
    const auto unknown=endpoint(Flow::playback,L"{fixture-hdmi}",L"HDMI",EndpointKind::digital,{});
    auto disabled=unknown;
    disabled.active=false; disabled.currentId=L"{fixture-disabled}"; disabled.friendlyName=L"Disconnected";
    auto duplicate=unknown;
    duplicate.currentId=L"{fixture-duplicate}"; duplicate.friendlyName=L"External Speakers"; duplicate.container=speakers;
    const std::array endpoints{array,mic,phone,out,external,unknown,disabled,duplicate,usbIn,usbOut};
    DevicePicker picker;
    check(picker.state()==State::idle && !picker.selected(Flow::capture) && !picker.selected(Flow::playback) &&
          !DevicePicker::opensAudio(),"startup must not auto-select or open");
    auto rev=picker.beginRefresh();
    check(picker.accept(rev,ok,EndpointCatalog::fromRegistry(endpoints)) &&
          picker.rows().size()==9 && picker.state()==State::listed,"missing independent endpoints");
    const auto in=row(picker,Flow::capture,L"Microphone Array");
    const auto headsetIn=row(picker,Flow::capture,L"Bluetooth Headset Microphone");
    const auto headsetOut=row(picker,Flow::playback,L"Headphones");
    const auto builtinOut=row(picker,Flow::playback,L"Speakers");
    const auto externalOut=row(picker,Flow::playback,L"External Speakers");
    const auto usbCapture=row(picker,Flow::capture,L"USB Interface");
    const auto usbPlayback=row(picker,Flow::playback,L"USB Interface");
    const auto hdmi=row(picker,Flow::playback,L"HDMI");
    check(picker.rows()[in-1].kind()==EndpointKind::microphone &&
          picker.rows()[headsetIn-1].kind()==EndpointKind::headset &&
          picker.rows()[hdmi-1].kind()==EndpointKind::digital,"OS device category hints");
    check(std::count_if(picker.rows().begin(),picker.rows().end(),[](const auto& ep){
            return ep.label().starts_with(L"External Speakers");
          })==2 &&
          std::none_of(picker.rows().begin(),picker.rows().end(),[](const auto& ep){
            return ep.label().find(L"fixture-")!=std::wstring::npos;
          }),"duplicate label or leaked endpoint binding");
    check(!picker.select(rev,Flow::capture,headsetOut) && !picker.select(rev,Flow::playback,99) &&
          picker.select(rev,Flow::capture,in) && picker.select(rev,Flow::playback,builtinOut) &&
          picker.containerHint()==ContainerRelation::same,"exact directional pick");
    check(picker.select(rev,Flow::capture,headsetIn) && picker.select(rev,Flow::playback,headsetOut) &&
          picker.containerHint()==ContainerRelation::same,"headset pick");
    check(picker.select(rev,Flow::capture,usbCapture) && picker.select(rev,Flow::playback,usbPlayback) &&
          picker.containerHint()==ContainerRelation::same,"USB interface choices without aliasing");
    check(picker.select(rev,Flow::capture,in) && picker.select(rev,Flow::playback,externalOut) &&
          picker.containerHint()==ContainerRelation::different && !DevicePicker::opensAudio(),"different output route not approved");
    check(picker.select(rev,Flow::playback,hdmi) && picker.containerHint()==ContainerRelation::unknown,
          "absent container must remain selectable but unverified");
    check(!picker.accept(rev,ok,{}),"second async reply not permitted");
    check(picker.microphoneAccess()==Access::notChecked,"enumeration granted permission");
    picker.setMicrophoneAccess(Access::denied);
    check(picker.microphoneAccess()==Access::denied && !DevicePicker::opensAudio(),"privacy denied behavior");
    picker.invalidate();
    check(picker.state()==State::expired && picker.rows().empty() && !picker.selected(Flow::playback) &&
          !picker.select(rev,Flow::capture,in),"disconnection left stale operation");
    const auto old=picker.beginRefresh();
    rev=picker.beginRefresh();
    check(!picker.accept(old,ok,EndpointCatalog::fromRegistry(endpoints)) &&
          picker.accept(rev,{InventoryStatus::failed,0,0,0,"fixture",DevicePicker::deniedCode},{}) &&
          picker.state()==State::denied && !picker.select(rev,Flow::playback,1),"late result or permission failure");
    rev=picker.beginRefresh();
    check(picker.accept(rev,ok,EndpointCatalog::fromRegistry(std::array{array,mic,out,external})) &&
          picker.rows().size()==4 && !picker.selected(Flow::capture) && !picker.selected(Flow::playback) &&
          picker.microphoneAccess()==Access::notChecked,"lost headset fell back or stale permission persisted");
    CatalogSession lab;
    const auto legacy=EndpointCatalog::fromRegistry(endpoints,lab.lease());
    auto bad=external;
    bad.currentId=phone.currentId;
    const auto poisoned=EndpointCatalog::fromRegistry(std::array{array,phone,bad});
    check(legacy.choices().size()==6 && legacy.previewRows().size()==9 &&
          poisoned.previewRows().size()==1 && poisoned.choices().empty(),"legacy lab gate or duplicated IDs");
    lab.revoke();
    check(legacy.previewRows().empty() && legacy.choices().empty(),"revoked catalog still visible");
    std::cout<<"PASS WASAPI picker: independent built-in/Bluetooth/headphones/external/USB/HDMI choices; flow, permission, lost/late, lab gates unchanged\n";
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;
}
