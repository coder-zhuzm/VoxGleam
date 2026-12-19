#include "core/recording/mac_capture_bridge.hpp"
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
#include "core/rack/mac_endpoint_inventory.hpp"
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#include <CoreAudio/CoreAudio.h>

namespace voxgleam::recording::mac_capture {
namespace {
bool declaresPurpose() noexcept {
    const id purpose=[[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSMicrophoneUsageDescription"];
    return [purpose isKindOfClass:[NSString class]] &&
        [[(NSString*)purpose stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]] length]>0;
}
ui::Access readAccess() noexcept {
    @autoreleasepool {
        if (!declaresPurpose()) return ui::Access::unknown;
        switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]) {
            case AVAuthorizationStatusNotDetermined: return ui::Access::notDetermined;
            case AVAuthorizationStatusRestricted: return ui::Access::restricted;
            case AVAuthorizationStatusDenied: return ui::Access::denied;
            case AVAuthorizationStatusAuthorized: return ui::Access::granted;
        }
        return ui::Access::unknown;
    }
}
constinit std::atomic_bool asking{};
class Native final : public Backend {
public:
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    explicit Native(ReviewedPrivateFolderProvider review,PrintedVocalProvider print
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
                    ,LinkedCatalogProvider linked
#endif
                    )
        :reviewPrivateFolder_(std::move(review)),printVocal_(std::move(print))
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        ,linkedCatalog_(std::move(linked))
#endif
        {}
    [[nodiscard]] raw_input::RecordingKind recordingKind() const noexcept override {
        return printVocal_?raw_input::RecordingKind::rawAndPrintedVocal:raw_input::RecordingKind::rawOnly;
    }
#else
    explicit Native(ReviewedPrivateFolderProvider review):reviewPrivateFolder_(std::move(review)) {}
#endif
    ui::Access access() noexcept override { return readAccess(); }
    bool request(std::weak_ptr<Prompt> target) noexcept override {
        @autoreleasepool {
            if (![NSThread isMainThread] || target.expired() || readAccess()!=ui::Access::notDetermined ||
                asking.exchange(true,std::memory_order_acq_rel)) return false;
            // Only Bridge::askPermission calls this, on a fresh explicit click.
            // Never retain a view, raw writer, continuation or route in TCC.
            [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                completionHandler:^(BOOL granted) {
                    (void)granted;
                    if (auto completed=target.lock()) completed->finish();
                    asking.store(false,std::memory_order_release);
                }];
            return true;
        }
    }
    endpoints::Snapshot readInputs() noexcept override { return endpoints::readSnapshot({}); }
    bool supported(const mac_raw::Selected& input) noexcept override {
        return inspectInput(input)==InputStatus::selectable;
    }
    InputStatus inspectInput(const mac_raw::Selected& selected) noexcept override try {
        using namespace endpoints::hal;
        const auto& c=selected.input;
        if (!c.input || c.input>std::numeric_limits<AudioDeviceID>::max() || selected.uid.empty())
            return InputStatus::identity;
        if (!c.channels || c.channels>32 || c.monoChannel>=c.channels) return InputStatus::channelCount;
        if (c.rate!=44100 && c.rate!=48000) return InputStatus::unsupportedRate;
        const auto device=static_cast<AudioDeviceID>(c.input);
        if (stringProperty(device,kAudioDevicePropertyDeviceUID)!=selected.uid) return InputStatus::identity;
        UInt32 alive{},period{},bytes{};
        Float64 nominal{};
        const auto streams=property(kAudioDevicePropertyStreams,kAudioDevicePropertyScopeInput);
        if (!get(device,property(kAudioDevicePropertyDeviceIsAlive),alive) || !alive ||
            AudioObjectGetPropertyDataSize(device,&streams,0,nullptr,&bytes)!=noErr ||
            !get(device,property(kAudioDevicePropertyBufferFrameSize),period) ||
            !get(device,property(kAudioDevicePropertyNominalSampleRate),nominal))
            return InputStatus::unreadable;
        if (bytes!=sizeof(AudioStreamID)) return InputStatus::streamLayout;
        AudioStreamID stream{};
        AudioStreamBasicDescription format{};
        if (!get(device,streams,stream) || !stream || !get(stream,property(kAudioStreamPropertyVirtualFormat),format))
            return InputStatus::unreadable;
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        if (printVocal_ && !mac_printed_vocal::acceptablePeriod(c.rate,period))
            return InputStatus::capturePeriod;
#endif
        return assessStream({period,nominal,format.mSampleRate,format.mChannelsPerFrame,format.mFramesPerPacket,
                             format.mBytesPerFrame,format.mBitsPerChannel,format.mFormatID==kAudioFormatLinearPCM},
                            c.rate,c.channels);
    } catch (...) { return InputStatus::unreadable; }
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
    Open open(Id intent,const mac_raw::Selected& input,const fs::path& destination) noexcept override {
        return openWithLongWetOrigin(intent,input,destination,{});
    }
    Open openWithLongWetOrigin(Id intent,const mac_raw::Selected& input,const fs::path& destination,
                              Opening archiveKey) noexcept override try {
#else
    Open open(Id intent,const mac_raw::Selected& input,const fs::path& destination) noexcept override try {
#endif
        if (!intent || recorder_ || readAccess()!=ui::Access::granted) return Open::notOpened;
        // Construction is deferred until here, not on start-up, enumeration,
        // selection or a permission reply. Native adapter revalidates all
        // input shape, authorization and no-output-bus gates after configure.
        std::optional<native_raw_identity::FolderGrant> reviewed;
        if(reviewPrivateFolder_) {
            reviewed=reviewPrivateFolder_(destination.parent_path());
            if(!reviewed || !reviewed->explicitlyChosen) return Open::notOpened;
        }
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        std::optional<mac_printed_vocal::Settings> printed;
        if (printVocal_) {
            if (!reviewed || !(printed=printVocal_())) return Open::notOpened;
        }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        std::optional<mac_linked_catalog::Context> linked;
        if(linkedCatalog_) {
            if(!reviewed || !printed) return Open::notOpened;
            linked=linkedCatalog_(intent,destination.parent_path(),*reviewed);
            if(!linked || linked->intent!=intent || !linked->current()) return Open::notOpened;
        }
#endif
        recorder_=std::make_unique<mac_raw::Recorder>();
        intent_=intent;
        const auto started=recorder_->start(input,destination,true,true,reviewed
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
                                            ,std::move(printed)
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
                                            ,std::move(archiveKey),intent
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
                                            ,std::move(linked)
#endif
#endif
        );
        if (started==mac_raw::Recorder::Start::started) return Open::entered;
        return drained()?Open::notOpened:Open::mayOwn;
    } catch (...) { return drained()?Open::notOpened:Open::mayOwn; }
    bool stop() noexcept override { return recorder_ && recorder_->stop(); }
    void abort() noexcept override { if (recorder_) recorder_->cancel(); }
    void service() noexcept override { if (recorder_) recorder_->service(); }
    bool drained() const noexcept override { return !recorder_ || recorder_->phase()==raw_input::Phase::idle; }
    std::optional<Result> result() noexcept override {
        if (!recorder_ || !drained()) return {};
        auto result=recorder_->takeFinishedWithIdentity();
        recorder_.reset();
        const auto intent=std::exchange(intent_,0);
        if (!result) return {};
        Result receipt{intent,result->finished};
        if(result->identity) {
            try { receipt.identity=std::make_shared<const native_raw_identity::Evidence>(std::move(*result->identity)); }
            catch(...) {} // file saved even if optional handoff cannot be retained
        }
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        if(result->vocalPair) {
            try { receipt.vocalPair=std::make_shared<const native_printed_vocal_destination::Evidence>(std::move(*result->vocalPair)); }
            catch(...) {} // committed files are valid even if optional review cannot be retained
        }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        receipt.wetArchive=std::move(result->wetArchive);
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        if(result->linkedCatalog) receipt.linkedCatalog.emplace(std::move(*result->linkedCatalog));
#endif
        return receipt;
    }
private:
    std::unique_ptr<mac_raw::Recorder> recorder_;
    Id intent_{};
    ReviewedPrivateFolderProvider reviewPrivateFolder_;
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    PrintedVocalProvider printVocal_;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    LinkedCatalogProvider linkedCatalog_;
#endif
#endif
};
}
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
std::unique_ptr<Backend> makeNativeBackend(ReviewedPrivateFolderProvider review,PrintedVocalProvider print
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
                                           ,LinkedCatalogProvider linked
#endif
                                           ) {
    return std::make_unique<Native>(std::move(review),std::move(print)
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
                                    ,std::move(linked)
#endif
                                    );
}
#else
std::unique_ptr<Backend> makeNativeBackend(ReviewedPrivateFolderProvider review) {
    return std::make_unique<Native>(std::move(review));
}
#endif
}
#endif
