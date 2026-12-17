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
    bool supported(const mac_raw::Selected& selected) noexcept override try {
        using namespace endpoints::hal;
        const auto& c=selected.input;
        if (!c.input || c.input>std::numeric_limits<AudioDeviceID>::max() ||
            (c.rate!=44100 && c.rate!=48000) || !c.channels || c.channels>32 || c.monoChannel>=c.channels)
            return false;
        const auto device=static_cast<AudioDeviceID>(c.input);
        if (stringProperty(device,kAudioDevicePropertyDeviceUID)!=selected.uid || selected.uid.empty()) return false;
        UInt32 alive{},period{};
        AudioStreamID stream{};
        AudioStreamBasicDescription format{};
        return get(device,property(kAudioDevicePropertyDeviceIsAlive),alive) && alive &&
               get(device,property(kAudioDevicePropertyBufferFrameSize),period) && period &&
               period<=StemTake::maxFrames &&
               get(device,property(kAudioDevicePropertyStreams,kAudioObjectPropertyScopeInput),stream) && stream &&
               get(stream,property(kAudioStreamPropertyVirtualFormat),format) &&
               format.mSampleRate==c.rate && format.mChannelsPerFrame==c.channels &&
               format.mFormatID==kAudioFormatLinearPCM && format.mFramesPerPacket==1 &&
               format.mBytesPerFrame && format.mBitsPerChannel;
    } catch (...) { return false; }
    Open open(Id intent,const mac_raw::Selected& input,const fs::path& destination) noexcept override try {
        if (!intent || recorder_ || readAccess()!=ui::Access::granted) return Open::notOpened;
        // Construction is deferred until here, not on start-up, enumeration,
        // selection or a permission reply. Native adapter revalidates all
        // input shape, authorization and no-output-bus gates after configure.
        recorder_=std::make_unique<mac_raw::Recorder>();
        intent_=intent;
        const auto started=recorder_->start(input,destination,true,true);
        if (started==mac_raw::Recorder::Start::started) return Open::entered;
        return drained()?Open::notOpened:Open::mayOwn;
    } catch (...) { return drained()?Open::notOpened:Open::mayOwn; }
    bool stop() noexcept override { return recorder_ && recorder_->stop(); }
    void abort() noexcept override { if (recorder_) recorder_->cancel(); }
    void service() noexcept override { if (recorder_) recorder_->service(); }
    bool drained() const noexcept override { return !recorder_ || recorder_->phase()==raw_input::Phase::idle; }
    std::optional<Result> result() noexcept override {
        if (!recorder_ || !drained()) return {};
        auto result=recorder_->takeFinished();
        recorder_.reset();
        const auto intent=std::exchange(intent_,0);
        if (!result) return {};
        return Result{intent,*result};
    }
private:
    std::unique_ptr<mac_raw::Recorder> recorder_;
    Id intent_{};
};
}
std::unique_ptr<Backend> makeNativeBackend() { return std::make_unique<Native>(); }
}
#endif
